#include "ride_legs.hpp"
#include "downhill.hpp"
#include "replay_animation.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace boarder;

void word(std::ostream& out, unsigned value) {
    for (unsigned shift = 0; shift < 32; shift += 8) out.put(char(value >> shift));
}

struct Course {
    fs::path root = fs::temp_directory_path() / ("boarderzone-legs-" + std::to_string(std::random_device{}()));
    Course() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create leg fixture");
    }
    ~Course() { std::error_code ec; fs::remove_all(root, ec); }

    void write() const {
        fs::create_directories(root / "data/characters");
        std::ofstream(root / "data/characters/plrgencnf.txt") << "foot_offset = 0.125;";
        std::ofstream(root / "course.txt") << R"(
            binary_map_file = "base.bin"; binary_map_scale = 1; height_map_pixel_size = 1;
            height_map_delta_file = "delta.bin"; material_map_scale = {2,2,0};
            material_binary_map = "tiles.bin"; materials_file = "layers.txt";
        )";
        for (const auto* file : {"base.bin", "delta.bin"}) {
            std::ofstream out(root / file, std::ios::binary);
            word(out, 8); word(out, 8);
            for (int i = 0; i < 64; ++i) word(out, 0);
        }
        std::ofstream(root / "layers.txt") << R"(
            Material_Entry { Config_Entry { material_file = "snow.txt"; }; };
        )";
        std::ofstream(root / "snow.txt") << R"(
            material_name = "snow"; friction_factor = 1; fluid_friction_factor = 1;
            direction_friction_factor = 1; snow_depth = 1; snow_depth_player = 0.3; snow_solidity = 1;
        )";
        // Independent weights total 170, giving 0.2 player depth, not 0.3.
        std::ofstream out(root / "tiles.bin", std::ios::binary);
        word(out, 1); word(out, 1); word(out, 1);
        out.put(120); out.put(50); out.put(0); out.put(0);
    }
};

void exercise(const Installation& game) {
    const RideSurface surface(game, "course.txt");
    RideLegs legs(game);
    std::uint32_t seed = 1;
    ReplayAnimation frame{};
    DownhillResult result{};
    DownhillState ride{};
    ride.body.position = {4, .025f, 4};
    ride.body.rotation = {1,0,0, 0,1,0, 0,0,1};
    ride.motion.published_velocity = {0,0,20};
    ride.motion.no_contact = false;
    RideLegPose pose{{0,0,.25f}, {0,0,-.25f}, {0,0,1}, {0,0,-1}, {1,0,0}};
    const auto tick = [&](bool probe_feet, float shift, float left, float right, const char* reason) {
        const auto actual = legs.step(frame, probe_feet, pose, .03f, surface, ride, result, seed);
        const auto close = [](float a, float b) { return std::abs(a - b) < .00001f; };
        if (!close(actual, ride.body.position.y - shift) || !close(frame.left_leg_adjustment, left) ||
            !close(frame.right_leg_adjustment, right)) throw std::logic_error(reason);
    };
    tick(true, .04f, .03f, -.03f, "Forward snow relief or foot offset");
    frame.flip_output_z = true;
    tick(true, .04f, .03f, -.03f, "Even tick must hold both legs");
    tick(true, .04f, -.03f, .03f, "Reversed crouch must swap snow relief");
    ride.motion.published_velocity.z = -20;
    legs.reset();
    tick(true, .04f, .03f, -.03f, "Backwards stance after reset");
    tick(false, .04f, .03f, -.03f, "Transition must not change sample parity");
    tick(false, .0475f, .0025f, -.0025f, "Inactive state must approach neutral independently");
    legs.reset();
    ride.motion.no_contact = true;
    tick(true, .035f, 0, 0, "Airborne tick must use the slower neutral ramp");
    result.falling = true;
    tick(false, .045f, 0, 0, "Fall shift must advance on a held airborne tick");
    tick(false, .07f, 0, 0, "Fall shift must not enter the leg filters");
    result.falling = false;
    tick(true, .06f, 0, 0, "Fall shift must decay rather than snap to zero");

    // The first subtraction rounds at pose +30, before the fall lift.
    legs.reset();
    ride.body.position.y = -100;
    result.falling = true;
    if (legs.step(frame, false, pose, .03f, surface, ride, result, seed) != -100.04500579833984f)
        throw std::logic_error("Fall and leg adjustments were combined before rounding");
    result.falling = false;
    ride.motion.no_contact = false;
    ride.motion.published_velocity.z = 0;
    ride.body.position.y = -.25f;
    legs.reset();
    tick(true, -.07f, 0, 0, "Missing terrain penetration must contribute zero");
    tick(true, -.07f, 0, 0, "Negative held displacement");
    tick(true, -.1f, -.04f, -.04f, "Clamp only the common shift, not each leg");
    legs.reset();
    result.scenery[1].depth = .5f;
    tick(true, 0, .07f, -.07f, "Raw positive-Z scenery depth must drive only the left leg");
    result.scenery = {};
    legs.reset();
    ride.body.position.y = .075f;
    pose.triangle = {0,1,0};
    tick(true, .03f, 0, 0, "Vertical board must add its half width to both probes");

    // During a stance change the rider can slide nearly sideways. Only the
    // -0.5 m/s along local Z sets the relief, not the larger downhill speed.
    legs.reset();
    pose.triangle = {1,0,0};
    ride.body.rotation = {0,0,1, 0,1,0, -1,0,0};
    ride.motion.published_velocity = {-.5f,0,2};
    frame.flip_output_z = false;
    tick(true, .00375f, -.00125f, .00125f, "Slow stance slide used the wrong leading foot or speed");
    frame.flip_output_z = true;
    ride.body.position.y += .01f;
    tick(true, .00375f, -.00125f, .00125f, "Stance flip resampled the held lift or exchanged the legs");
    tick(true, .01375f, .00125f, -.00125f, "First fresh sample missed the reversed relief or new height");
}

void vibration(const Installation& game) {
    const RideSurface surface(game, "course.txt");
    DownhillState ride{};
    ride.body.position.y = 100;
    ride.motion.no_contact = false;
    ride.motion.speed = 25;
    ride.motion.acceleration = 15;
    DownhillResult result{};
    ReplayAnimation frame{};
    std::uint32_t seed = 1;
    const auto check = [&](RideLegs& legs, float adjustment, float lift = .05f) {
        // State 4 does not query terrain but still vibrates on contact.
        const float height = legs.step(frame, false, {}, .03f, surface, ride, result, seed);
        if (frame.left_leg_adjustment != adjustment || frame.right_leg_adjustment != adjustment ||
            height != (100.f - lift) - (result.falling ? .01f : 0.f))
            throw std::logic_error("Unexpected leg vibration or displaced rider origin");
    };
    // Original G 1008e9d0, 25 m/s, default gains. At exactly phase 1
    // neither rider consumes a draw. At 1.25 they take successive draws.
    RideLegs first(game), second(game);
    for (int tick = 0; tick < 5; ++tick) {
        check(first, 0, tick < 2 ? .035f : .05f);
        check(second, 0, tick < 2 ? .035f : .05f);
    }
    if (seed != 1) throw std::logic_error("Leg cycle wrapped at or before one");
    ride.motion.no_contact = true;
    check(first, 0);
    ride.motion.no_contact = false;
    result.falling = true;
    check(first, 0);
    result.falling = false;
    check(first, 0);
    check(second, 0);
    check(first, .010157225653529167f);
    check(second, .010092642158269882f);
    check(first, 0);
    check(first, -.010157225653529167f);
    first.reset();
    check(first, 0, .035f);
    if (seed != 3357800067u) throw std::logic_error("Suspended vibration advanced the shared stream");

    const auto settings = game.require("data/characters/plrgencnf.txt");
    const auto configured = [&](std::string_view values) {
        std::ofstream(settings) << values;
        seed = 1;
        RideLegs legs(game);
        for (int i = 0; i < 6; ++i) check(legs, 0, i < 2 ? .035f : .05f);
        return legs;
    };
    auto reversed = configured("tremor_max_amplitude=.04; tremor_damp_start_speed=5; tremor_damp_end_speed=30;"
                               "tremor_damp_start_acc=20; tremor_damp_end_acc=10; tremor_damp_rel_min_acc=.25;");
    check(reversed, .008000976406037807f);
    ride.motion.acceleration = 50;
    check(reversed, 0);
    ride.motion.acceleration = 5;
    check(reversed, -.012801563367247581f);
    ride.motion.acceleration = 15;
    auto capped = configured("tremor_max_amplitude=.02; tremor_min_amplitude=.04; tremor_damp_start_speed=30;"
                             "tremor_damp_end_speed=5; tremor_damp_rel_min_acc=1;");
    check(capped, .00400000112131238f);
    auto disabled = configured("tremor_max_amplitude=.04; tremor_max_amplitude=0; TREMOR_MAX_AMPLITUDE=.09;"
                               "tremor_min_amplitude=0;");
    check(disabled, 0);
    if (seed != 2745024u) throw std::logic_error("Muted vibration changed the next random choice");
    for (auto invalid : {"tremor_damp_end_acc=10;", "tremor_damp_start_speed=28;", "tremor_relative_freq=-1;"}) {
        std::ofstream(settings) << invalid;
        try { RideLegs rejected(game); }
        catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Invalid vibration configuration accepted");
    }
}
} // namespace

int main() try {
    Course course;
    course.write();
    const Installation game(course.root);
    exercise(game);
    vibration(game);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

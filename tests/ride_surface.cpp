#include "ride_surface.hpp"
#include "downhill.hpp"
#include "ride_dispatch.hpp"
#include "ride_forces.hpp"
#include "motion_trace.hpp"

#include <bit>
#include <cmath>
#include <fstream>
#include <glm/geometric.hpp>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
using namespace boarder;

void check(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}

void reject(auto&& operation, std::string_view reason) {
    try { operation(); }
    catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::logic_error("Expected error: " + std::string(reason));
}

void word(std::ostream& out, std::uint32_t n) {
    for (unsigned shift = 0; shift < 32; shift += 8) out.put(char(n >> shift));
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-ride-" + std::to_string(std::random_device{}()));
    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create ride fixture");
    }
    ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }

    void map(unsigned second_id, unsigned second_weight) const {
        std::ofstream out(root / "Tiles.bin", std::ios::binary);
        word(out, 2); word(out, 1);
        word(out, 2); out.put(0); out.put(1);
        for (int k = 0; k < 256; ++k) out.put(char(k));
        word(out, 1); out.put(64); out.put(char(second_weight)); out.put(1); out.put(char(second_id));
    }

    void populate(bool flat = false) const {
        std::ofstream(root / "Course.txt") << R"(
            binary_map_file = "base.bin"; binary_map_scale = 1; height_map_pixel_size = 2;
            height_map_delta_file = "delta.bin"; material_map_scale = {4,2,0};
            material_binary_map = "tiles.bin"; materials_file = "layers.txt";
        )";
        std::ofstream(root / "Layers.txt") << R"(
            Material_Entry { Config_Entry { material_file = "A.txt"; }; };
            Material_Entry { Config_Entry { material_file = "B.txt"; }; };
        )";
        std::ofstream(root / "A.txt") << R"(
            material_name = "A"; friction_factor = 1; fluid_friction_factor = 2;
            direction_friction_factor = 3; snow_depth = 0; snow_solidity = 1;
        )";
        std::ofstream(root / "B.txt") << R"(
            material_name = "B"; friction_factor = 4; fluid_friction_factor = 6;
            direction_friction_factor = 8; player_fall = 1; snow_depth_player = 0.25;
            snow_depth = 1; snow_solidity = 0.05;
        )";
        for (bool delta : {false, true}) {
            std::ofstream out(root / (delta ? "Delta.bin" : "Base.bin"), std::ios::binary);
            word(out, 8); word(out, 8);
            for (int z = 0; z < 8; ++z)
                for (int x = 0; x < 8; ++x)
                    word(out, std::bit_cast<std::uint32_t>(delta || flat ? 0.f : float(x * x + 3 * z)));
        }
        map(0, 32);
    }
};

void contact_reactions() {
    Fixture fixture;
    fixture.populate(true);
    const Installation game(fixture.root);
    const RideSurface surface(game, "course.txt");
    constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};
    const DownhillSettings settings{
        {50, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0, {10, 20, .5f}}, {1, 1},
        {10, 0, 16, 0, .5f, 2, .25f, 8, 3, 6, .5f, 700, 200}, {{}, 50, 0, 0, 0}, {}};
    const auto land = [&](float down, bool reversed, int pending = 12) {
        DownhillState rider{};
        const glm::vec3 velocity(0, down, 1);
        rider.body = {{6, -1, 6}, velocity * 50.f, {}, identity, identity, .02f};
        rider.velocity.linear = velocity;
        rider.inertia = identity;
        rider.motion.no_contact = true;
        RideAnimation pose{};
        pose.state = pose.entry_state = 1;
        pose.reversed = reversed;
        pose.pending_state = pending;
        pose.heights = {1, 1, 1};
        const auto step = step_downhill(rider, settings, surface, {}, pose, {});
        check(!step.contact.no_contact && !step.response.started_fall, "Did not land on the board");
        RideDispatch dispatch{};
        dispatch.pending_state = pending;
        dispatch.accept(step);
        return dispatch;
    };
    const auto hard = land(15, false);
    check(hard.falling && hard.pending_state == 2 && hard.recovery_state == 11 && hard.direction == 0,
          "Hard landing did not queue a forward fall");
    const auto softer = land(5, true);
    check(!softer.falling && softer.pending_state == 2 && softer.recovery_state == 1 && softer.direction == 1,
          "Reversed landing lost the tumble or used the wrong axis sign");
    check(!land(15, false, 2).falling, "Another impact replaced a queued tumble");

    DownhillState rider{};
    rider.body = {{6, -3, 6}, {0, 0, 650}, {}, identity, identity, .02f};
    rider.velocity.linear = {0, 0, 13};
    rider.inertia = identity;
    rider.motion.no_contact = true;
    RideAnimation pose{};
    pose.state = pose.entry_state = 1;
    pose.pending_state = 12;
    pose.heights = {1, 1, 1};
    const SweepHit walls[]{{.25f, {0, 0, -1}, {0, .8f, 0}, {"front.au"}},
                           {.75f, {-1, 0, 1}, {}, {"rear.au"}}};
    const auto hit = step_downhill(rider, settings, surface, {}, pose, {{walls, 2}, {}, {}, {}});
    check(hit.collision_sound.file == "front.au" && hit.integrated_seconds == .012f &&
          rider.motion.speed < 2 && rider.motion.published_velocity.x == 0 && rider.motion.published_velocity.z < 0,
          "The residual step re-swept into the rear wall instead of publishing the front-wall rebound");
    check(rider.body.angular_momentum.x < 0 && hit.falling && !hit.response.started_fall,
          "The sweep fall must retain the vertical lever before any terrain contact");
    RideDispatch dispatch;
    dispatch.accept(hit);
    const auto next = dispatch_ride(dispatch, {}, settings, rider, {}, 1, false);
    check(next.entry_state == 2 && next.state == 2 && next.falling && dispatch.recovery_state == 11,
          "The sweep must queue the impact animation for the next dispatch");
    pose.entry_state = next.entry_state;
    pose.state = next.state;
    pose.pending_state = next.pending_state;
    pose.falling = next.falling;
    const auto release = step_downhill(rider, settings, surface, {}, pose, {{walls, 1}, {}, {}, {}});
    check(release.collision_sound.file.empty() && !release.reaction && release.falling,
          "A receding wall must release without replacing the fall");
}
void trace_roundtrip() {
    using nlohmann::json;
    Fixture fixture;
    fixture.populate();
    std::ofstream(fixture.root / "Rider.txt") << "mass = 1;";
    const Installation game(fixture.root);
    const auto trace = fixture.root / "physics.jsonl";
    const auto controls = fixture.root / "input.jsonl";
    const json header{{"version", 1}, {"host", "b1e4fff8a9095b921c8e41ea3976026ca6e2cb4137868b3464a6fbd1b730fc7d"},
                      {"game", "aa8ad500f5eb12f3b1eeca33a6c103ddfe16cacf7ad4a64bba190312ec278c9e"}};
    const json opposite{{"turn", 1}, {"raw", {-1, 0}}, {"keys", {0, 0, 0, 0, 0}}, {"steering", .03}};
    const json ground{{"point", {7.25, 0, 7.5}}, {"tile", 0x0100718e}};
    const json identity = {1,0,0, 0,1,0, 0,0,1};
    const json rest = {0,0,0};
    json step{{"position", rest}, {"momentum", rest}, {"angular_momentum", rest},
              {"rotation", identity}, {"inverse_inertia", identity}, {"inverse_mass", 1},
              {"forces", {{0,-9.81,0}, {0,9.81,0}}}, {"dt", .01}, {"fpu", 639},
              {"velocity", rest}, {"next_position", rest}, {"next_momentum", rest},
              {"angular_velocity", rest}, {"next_rotation", identity}};
    auto save = [&] {
        std::ofstream(trace) << header << '\n' << opposite << '\n' << ground << '\n' << step << '\n';
    };
    save();
    const auto result = verify_motion(game, "course.txt", "rider.txt", trace, controls);
    check(result.at("status") == "PASS" && play_recorded_input(controls).at("both_horizontal") == 1,
          "Recorded opposite arrows lost a direction");
    step["next_position"][1] = 1;
    save();
    const auto changed = verify_motion(game, "course.txt", "rider.txt", trace);
    check(changed.at("status") == "FAIL" && changed.at("integration").at("position").at("first_error_line") == 4,
          "Wrong integration accepted");
    reject([&] { verify_motion(game, "course.txt", "rider.txt", trace, controls); }, "new input filename");
    std::ofstream(controls, std::ios::app) << opposite << '\n';
    reject([&] { play_recorded_input(controls); }, "length mismatch");
    step["fpu"] = 0;
    save();
    reject([&] { verify_motion(game, "course.txt", "rider.txt", trace); }, "floating-point mode");
    std::ofstream(trace) << header << '\n' << ground;
    reject([&] { verify_motion(game, "course.txt", "rider.txt", trace); }, "incomplete");
}

void material_scale_defaults() {
    Fixture fixture;
    fixture.populate();
    constexpr auto course = R"(
        binary_map_file = "base.bin"; height_map_delta_file = "";
        material_binary_map = "tiles.bin"; materials_file = "layers.txt";
    )";
    std::ofstream(fixture.root / "Course.txt") << course;
    {
        std::ofstream out(fixture.root / "Tiles.bin", std::ios::binary);
        word(out, 1); word(out, 1); word(out, 0);
    }
    const Installation game(fixture.root);
    const auto sample = RideSurface(game, "course.txt").sample(12, 20);
    check(sample.column == 6 && sample.row == 10, "Missing map scale did not give two samples per control");
    for (const auto* scale : {"{2,2}", "{2,2,nan}"}) {
        std::ofstream(fixture.root / "Course.txt") << course << "material_map_scale = " << scale << ";";
        reject([&] { RideSurface(game, "course.txt"); }, "Invalid numeric value for material_map_scale");
    }
}

void material_defaults() {
    Fixture fixture;
    fixture.populate();
    std::ofstream(fixture.root / "Layers.txt") << R"(
        Material_Entry { Config_Entry { material_file = "old.txt"; material_file = "A.txt"; }; };
        Material_Entry { Config_Entry { material_file = "B.txt"; }; };
    )";
    std::ofstream(fixture.root / "A.txt") << R"(
        material_name = "old"; friction_factor = 2; snow_depth = 1;
        material_name = "ice"; friction_factor = 0; snow_depth = 0;
    )";
    std::ofstream(fixture.root / "B.txt") << "Friction_Factor = 9;";
    const Installation game(fixture.root);
    const RideSurface surface(game, "course.txt");
    const auto& ice = surface.material(0);
    check(ice.name == "ice" && ice.factors.friction_factor == 0 && ice.snow_depth == 0 &&
          ice.factors.fluid_friction_factor == 1 && ice.factors.direction_friction_factor == 1,
          "Repeated assignments or explicit zeros lost in a partial material");
    const auto& fallback = surface.material(1);
    check(fallback.name == "default" && fallback.factors.friction_factor == 1 &&
          fallback.factors.fluid_friction_factor == 1 && fallback.factors.direction_friction_factor == 1 &&
          fallback.factors.player_fall == 0 && fallback.snow_depth_player == 0 &&
          fallback.snow_depth == .4f && fallback.snow_solidity == .1f,
          "Missing material fields must start fresh and match exact identifiers");

    std::ofstream(fixture.root / "B.txt") << "fluid_friction_factor = nan; fluid_friction_factor = 1;";
    reject([&] { RideSurface(game, "course.txt"); }, "Invalid numeric value for fluid_friction_factor");
    std::ofstream(fixture.root / "B.txt") << R"(material_name = "valid"; material_name = invalid;)";
    reject([&] { RideSurface(game, "course.txt"); }, "Expected a quoted value: material_name");
}

void synthetic() {
    // A ridge along X isolates the first downhill derivative weight. The
    // combined board probe and the normal-only reprojection differ by one ULP.
    HeightField ridge{8, 8, 1, std::vector<float>(64, 0)};
    for (int x = 0; x < 8; ++x) ridge.heights[8 + x] = 1;
    const auto probe = ride_surface_point(ridge, 3, 3.51f);
    const auto projected = ride_surface_normal(ridge, 3, 3.51f);
    check(probe.normal.z == -.1191941574215889f && projected.z == -.1191941648721695f,
          "Combined contact and reprojection lost their distinct downhill slopes");

    // The height-only spline returns the live final sum, even when the
    // combined point query stores the same plateau as exactly one cell.
    const HeightField plateau{4, 4, 3, std::vector<float>(16, 3.f)};
    const double cell = ride_surface_cell_height(plateau, 2, 2);
    check(cell > 1 && float(cell) == 1 && ride_surface_height(plateau, 6, 6) == 3 * cell &&
          ride_surface_point(plateau, 6, 6).height == 3,
          "Cell probe rounded its final sum or applied world spacing twice");

    Fixture fixture;
    fixture.populate();
    const Installation game(fixture.root);
    const RideSurface surface(game, "course.txt");
    const auto origin = surface.sample(-4, 0);
    // Tile selection clamps, but negative spline taps reach the last control.
    check(origin.column == 0 && origin.row == 0 && origin.packed_word() == 0x000100ff &&
          std::abs(origin.height - 133) < 2e-5 &&
          glm::length(origin.normal - glm::normalize(glm::dvec3(0, -1, -10.5))) < 1e-5,
          "Material clamp and unsigned contact border were not independent");
    // Each world unit spans two material columns. The largest in-range
    // float clamps to the right edge; overflowing the signed index wraps to zero.
    check(surface.sample(std::nextafter(0x1p30f, 0.f), 8).column == 31 &&
          surface.sample(0x1p30f, 8).column == 0 && surface.sample(8, 0x1p31f).row == 0,
          "Out-of-range material conversion bypassed the signed lower clamp");
    const auto low = surface.sample(7.25, 7.5);
    check(low.column == 14 && low.row == 8 && low.packed_word() == 0x0100718e,
          "Nearest-even index or row-major tile addressing is wrong");
    // Bytes 142 and 113 expose both rounding boundaries: store each
    // scaled weight as a float, but keep the two-factor sum in the register.
    check(low.blended.friction_factor == 2.3294119238853455 &&
          low.blended.direction_friction_factor == 5.215686619281769,
          "Rider grip did not use the cached material weights");
    // The i² + 3j spline adds variance 1/3. Its four float row stores
    // are 10.223958969116211 + 3k, before the final Z blend and scaling.
    const double i = 7.25 / 2 - 1;
    const double length = std::sqrt(4 * i * i + 1 + 9);
    check(low.height == 30.947919845581055f &&
          glm::length(low.normal - glm::dvec3(2 * i, -1, 3) / length) < 1e-6,
          "Incorrect contact spline height or slope");
    const auto high = surface.sample(7.75, 8.5);
    check(high.column == 16 && high.row == 8 && high.packed_word() == 0x00012040,
          "Half-sample tie did not cross the tile seam");
    const auto f = high.blended;
    check(std::abs(f.friction_factor - 288. / 255) < 1e-6 && std::abs(f.fluid_friction_factor - 448. / 255) < 1e-6 &&
          std::abs(f.direction_friction_factor - 608. / 255) < 1e-6 && std::abs(f.player_fall - 64. / 255) < 1e-6,
          "Independent weight bytes or material coefficients were mixed incorrectly");
    // A non-unit deck exposes the extra rounding that unit boards hide.
    // Directional blend = 8 * (64/255f) + 3 * (32/255f); rounding it
    // before applying 0.4f would give -9.53725528717041 instead.
    const RideForceTuning grip{1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0, {10, 20, .5f}};
    const GroundControls standing{false, false, 1, 0, 0, 0, 0, false, 1};
    const auto forces = ride_ground_forces(grip, {1, .4f}, f, standing, {1,0,0, 0,1,0, 0,0,1}, {10,0,0}, 10);
    check(forces.direction == glm::vec3(-9.537256240844727f, 0, 0), "Rounded material grip before the board multiplier");
    const auto report = inspect_ride_surface(game, "COURSE.TXT", 17, 20);
    check(report.at("column") == 31 && report.at("row") == 15 && report.at("tile_index") == 255 &&
          report.at("materials").at(0).at("snow_depth_player") == 0.25 &&
          report.at("materials").at(1).at("name") == "A", "Wrong upper edge or material in surface report");
    reject([&] { surface.sample(std::numeric_limits<double>::quiet_NaN(), 0); }, "Non-finite");
    fixture.map(2, 0);
    reject([&] { RideSurface(game, "course.txt").sample(9, 0); }, "Unknown ground material ID");
}

void installed(const fs::path& root) {
    const Installation game(root);
    const RideSurface village(game, "data/levels/village/tracks/easy/resource_config.txt");
    const auto center = village.sample(448, 1536);
    check(std::abs(center.height - 120.00297) < 0.001 && center.packed_word() == 0x03005da2 &&
          std::abs(center.blended.friction_factor - 441. / 255) < 1e-6, "Village snow and powder disagree");
    const auto rock = village.sample(384, 192);
    check(rock.packed_word() == 0x00017887 && std::abs(rock.blended.player_fall - 135. / 255) < 1e-6,
          "Village rock sample disagrees");
}
} // namespace

int main(int argc, char** argv) {
    try {
        synthetic();
        material_defaults();
        material_scale_defaults();
        contact_reactions();
        trace_roundtrip();
        for (int i = 1; i < argc; ++i) installed(argv[i]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

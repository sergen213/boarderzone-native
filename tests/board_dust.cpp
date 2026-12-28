#include "board_dust.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
using glm::vec3;

void require(bool condition, const char* why) {
    if (!condition) throw std::runtime_error(why);
}

DustTrail::Probe dispatch(DustTrail& trail, bool airborne = false, bool emitting = true, float time = .01f) {
    const float dt = trail.begin_dispatch(time);
    return dt != 0 ? trail.schedule(dt, airborne, emitting) : DustTrail::Probe{};
}

void emission_clock() {
    const auto emitter = DustEmitter::load(parse_settings("dust", R"(
        emit_time=.04; min_distance=.25; constant_material_flow=.05;
        snow_color={1,0,.5}; snow_lightning_percentage=.25;
        number_of_positions=2; minimum_position_speed_coefficient=0; maximum_position_speed_coefficient=1;
        board_side_normal_amount=1; speed_coefficient=1; canting_stream_percentage=0;
    )"));
    DustTrail trail(emitter, StreamConfig::load(parse_settings("stream", "max_distance=.05;")));
    require(trail.tint({0,1,1}) == vec3(.75f,.25f,.625f), "Birth tint must mix light with snow color");
    SnowCover snow;
    snow.spray[0].dust = 1;
    const auto tick = [&](float x, bool airborne = false) -> std::optional<DustLaunch> {
        const auto action = dispatch(trail, airborne);
        auto birth = action ? trail.refresh(action, {{x,0,1},{0,0,16},{1,0,0},{},{},0,0,false}, snow) :
                              std::nullopt;
        trail.present();
        return birth;
    };
    for (int repeat = 0; repeat < 2; ++repeat) {
        for (int i = 0; i < 5; ++i) require(!tick(1), "Emission during warmup or before the interval");
        const auto first = tick(1);
        require(first && first->velocity.x == 2, "First emission or reset phase");
        for (int i = 0; i < 8; ++i) require(!tick(1), "Standing still consumed the distance gate");
        // min_distance=.25 is a squared threshold. Let the stream refresh
        // the cached position at least once inside the half-unit radius.
        for (int i = 0; i < 6; ++i) require(!tick(1.25f), "Linear distance triggered a burst");
        int delay = 0;
        while (delay < 7 && !tick(1.5f)) ++delay;
        require(delay > 0 && delay <= 6, "Missing shared probe update or inclusive distance gate");
        for (int i = 0; i < 12; ++i) require(!tick(4, true), "Emission during flight");
        const auto landing = tick(4);
        require(landing && landing->velocity.x == 2, "Air must arm the next grounded tick");
        require(!tick(4), "Landing left a second full interval");
        trail.reset();
    }
}

void interval_boundary() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.16; min_distance=0;"));
    DustTrail trail(emitter, {});
    // After priming and the first paint, the sixteenth sum rounds up to
    // .16f but the comparison still sees a value below the interval.
    for (int i = 0; i < 18; ++i) {
        require(!dispatch(trail).dust, "Rounded clock fired early");
        trail.present();
    }
    require(dispatch(trail).dust, "Clock lost a nearly complete interval");
}

void first_presentation() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.02; min_distance=0;"));
    DustTrail trail(emitter, {});
    dispatch(trail, false, true, 0);
    trail.present();
    for (int i = 0; i < 4; ++i)
        require(!dispatch(trail, false, i < 2).dust, "An empty paint armed powder before a sampled paint");
    trail.present(); // The actor can be hidden at the first nonempty paint.
    require(!dispatch(trail).dust && dispatch(trail).dust,
            "The first sampled paint did not arm powder or pre-paint dispatches spent its interval");

    trail.reposition();
    trail.present();
    require(!dispatch(trail, false, true, .03f).dust && !dispatch(trail, false, true, .03f).dust,
            "Recovery retained presentation credit or launched during priming");
    trail.present();
    require(dispatch(trail, false, true, .02f).dust, "Recovery failed to make the sampled paint ready");
}

void distance_boundary() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.01; min_distance=.25;"));
    DustTrail trail(emitter, StreamConfig::load(parse_settings("stream", "max_distance=.01;")));
    SnowCover cover;
    dispatch(trail);
    dispatch(trail);
    trail.present();
    const auto first = dispatch(trail);
    require(first.stream && !first.dust, "The stream must establish the initial probe");
    // Squared distance rounds to .25f but is still below .25 in the gate.
    DustSource source{};
    source.position = {0x1.fffffep-2f, 0, .00015f};
    trail.refresh(first, source, cover);
    const auto inside = dispatch(trail);
    require(inside.stream && !inside.dust, "Rounding the squared separation admitted an interior probe");
    source.position = {.5f, 0, 0};
    trail.refresh(inside, source, cover);
    require(dispatch(trail).dust, "A probe exactly on the distance boundary must emit");
}

void tint_boundary() {
    const auto emitter = DustEmitter::load(parse_settings("dust",
        "snow_color={.07,.48,0}; snow_lightning_percentage=.04;"));
    DustTrail trail(emitter, {});
    DustPool pool(1, 0, 0);
    const DustLaunch puff{{}, {}, 1, 0, 255, 0};
    pool.accumulate(.01f);
    pool.admit(puff, trail.tint({.82f,.98f,0}));
    pool.present();
    require(pool.particles().front().rgba == 0xff007f1a,
            "Spilling the snow product before adding light changed two packed channels");
}

void shared_probe() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.02; min_distance=0;"));
    DustTrail trail(emitter, StreamConfig::load(parse_settings("stream", "max_distance=.01;")));
    SnowCover cover;
    cover.spray[0] = {0, 1};
    for (int i = 0; i < 6; ++i) {
        const auto action = dispatch(trail);
        if (i < 2) {
            require(!action, "Early shared probe");
            trail.present();
            continue;
        }
        require(action.stream && action.dust == (i % 2 == 1), "Coincident probe suppressed one emitter");
        const auto puff = trail.refresh(action, {{float(i),0,0},{0,0,16},{1,0,0},{0,0,1},{0,-1,0},0,1,false}, cover);
        require(!puff || puff->alpha == 0, "Stream material leaked into dust opacity");
        trail.present();
    }
    unsigned columns = 0;
    trail.stream()->visit([&](bool, unsigned, const StreamOpacity&, std::span<const StreamPoint>) { ++columns; });
    require(columns == 4, "Dust launch displaced a stream column");
}

void hidden_rider() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.04; min_distance=0;"));
    const auto config = StreamConfig::load(parse_settings("stream", "max_distance=.01;"));
    DustTrail hidden(emitter, config), visible(emitter, config);
    SnowCover cover;
    cover.spray[0] = {1, 1};
    const auto emit = [&](DustTrail& trail, float x) {
        const auto action = dispatch(trail);
        if (action) trail.refresh(action, {{x,0,0},{0,0,16},{1,0,0},{0,0,1},{0,-1,0},0,1,false}, cover);
        trail.present();
        return action.dust;
    };
    for (int i = 0; i < 4; ++i) {
        emit(hidden, i);
        emit(visible, i);
    }
    for (int i = 0; i < 2; ++i) {
        require(!dispatch(hidden, false, false), "Hidden rider requested a new probe");
        hidden.present();
        require(emit(visible, 4+i) == (i == 1), "A hidden rival stopped another emitter");
    }
    require(!emit(hidden, 12) && emit(hidden, 13), "Hidden ticks spent the dust interval");
    unsigned strips = 0;
    hidden.stream()->visit([&](bool first, unsigned, const StreamOpacity&, std::span<const StreamPoint>) {
        strips += first;
    });
    require(strips == 2, "Hidden rider erased a live ribbon or bridged the hidden span");
}

void recovery_cadence() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.02; min_distance=.25;"));
    DustTrail trail(emitter, StreamConfig::load(parse_settings("stream", "max_distance=.01;")));
    SnowCover cover;
    cover.spray[0] = {1, 1};
    const auto tick = [&](float x, bool emitting = true) -> std::optional<DustLaunch> {
        const auto action = dispatch(trail, false, emitting);
        auto birth = action ? trail.refresh(action, {{x,0,1},{0,0,16},{1,0,0},{0,0,1},{0,-1,0},0,1,false}, cover) :
                              std::nullopt;
        trail.present();
        return birth;
    };

    for (int i = 0; i < 3; ++i) require(!tick(16), "Dust launched before the first interval");
    const auto first = tick(16);
    require(first && first->alpha > 0, "Expected first visible puff on snow");

    trail.reposition();
    for (int i = 0; i < 2; ++i) require(!tick(16, false), "Hidden recovery launched powder");
    for (int i = 0; i < 4; ++i) require(!tick(16), "Stationary recovery created a false distance burst");
    require(!tick(16.5f), "Recovery used the new probe before sampling it");
    const auto moved = tick(16.5f);
    require(moved && moved->alpha > 0 && moved->velocity == first->velocity,
            "Recovery did not rearm the initial launch lane after moving");

    trail.reset();
    for (int i = 0; i < 3; ++i) require(!tick(16), "Rewind kept the later emission cadence");
    const auto rewound = tick(16);
    require(rewound && rewound->alpha == first->alpha && rewound->velocity == first->velocity,
            "Rewind did not restore independent startup powder");
}

void pool_motion() {
    DustPool pool(1, 8, .5f);
    DustLaunch puff{{0,2,0},{4,-8,0},1,2,8,100};
    pool.accumulate(.01f);
    pool.admit(puff, {});
    require(pool.particles().empty(), "Spawn must be strictly above minimum alpha");
    puff.alpha = 9;
    pool.admit(puff, {1,.5f,0});
    puff.position.x = 50;
    pool.admit(puff, {});
    pool.present();
    require(pool.particles().size() == 1, "A pending birth must occupy capacity");
    const auto& newborn = pool.particles().front();
    require(newborn.rgba == 0x090080ff && newborn.motion.position == vec3(0,2,0) && newborn.motion.size == 1,
            "Birth offset or RGBA rounding");

    pool.accumulate(.01f);
    pool.present();
    const auto& old = pool.particles().front();
    require(old.rgba == 0x080080ff && old.motion.size == 1.02f && old.motion.velocity == puff.velocity &&
            std::abs(old.motion.position.x - .05f) < 1e-6f && std::abs(old.motion.position.y - 1.9f) < 1e-6f,
            "Travel, growth or survival at equal alpha");
    pool.accumulate(.01f);
    pool.admit(puff, {});
    pool.present();
    require(pool.particles().empty(), "Capacity must be checked before expiration, without eviction");

    pool.accumulate(.01f);
    puff.fade_rate = 100.00003f;
    pool.admit(puff, {});
    pool.present();
    pool.accumulate(.01f);
    pool.present();
    require(pool.particles().empty(), "Rounding the fade before subtraction kept expired dust alive");
}

void birth_offsets() {
    DustPool pool(4, 8, 0);
    DustLaunch puff{{0,0,0},{4,-8,2},1,2,20,8};
    pool.accumulate(.125f);
    pool.admit(puff, {});
    pool.accumulate(.125f);
    pool.admit(puff, {});
    pool.accumulate(.25f);
    pool.admit(puff, {});
    pool.present();

    const auto particles = pool.particles();
    require(particles.size() == 3, "Presentation dropped a pending puff");
    require(particles[0].motion.position == vec3(1.5f,-3,.75f) && particles[0].motion.alpha == 17 &&
            particles[0].motion.size == 1.75f && particles[1].motion.position == vec3(1,-2,.5f) &&
            particles[1].motion.alpha == 18 && particles[1].motion.size == 1.5f &&
            particles[2].motion.position == puff.position && particles[2].motion.alpha == 20 &&
            particles[2].motion.size == 1, "Puffs from one batch must retain their different birth ages");

    pool.accumulate(.125f);
    pool.accumulate(.125f);
    require(particles[0].motion.alpha == 17, "Dispatch without presentation advanced visible dust");
    pool.present();
    pool.present();
    require(particles[0].motion.position == vec3(2.5f,-5,1.25f) && particles[0].motion.alpha == 15 &&
            particles[2].motion.position == vec3(1,-2,.5f) && particles[2].motion.alpha == 18,
            "An emission-free batch was discarded or presented twice");

    pool.accumulate(.125f);
    pool.admit(puff, {});
    pool.reset();
    pool.accumulate(.125f);
    pool.admit(puff, {});
    pool.accumulate(.125f);
    pool.present();
    require(pool.particles().size() == 1 && pool.particles().front().motion.position == vec3(.5f,-1,.25f),
            "Reset kept old or pending dust, or aged a new ride's puff as an old one");

    DustPool rounding(2, 0, 0x1p-23f);
    const DustLaunch drift{{0,0,-1.5f},{1.5f,0,1.5f},1,0,20,0};
    rounding.accumulate(1.f);
    rounding.admit(drift, {});
    rounding.present();
    rounding.accumulate(1.f);
    rounding.admit(drift, {});
    rounding.accumulate(1.f);
    rounding.present();
    const auto motion = rounding.particles();
    require(motion[0].motion.position == vec3(3,0,1.5f) &&
            motion[1].motion.position == vec3(0x1.800002p0f,0,0x1.8p-24f),
            "Old travel must spill the scale; newborn travel keeps it wide and spills only X/Y deltas");
}

void removal() {
    DustPool pool(5, 8, 0);
    DustLaunch puff{{0,0,0},{0,0,4},1,0,9,16};
    pool.accumulate(.125f);
    pool.admit(puff, {1,0,0});
    puff.alpha = 40;
    pool.admit(puff, {0,1,0});
    pool.present();
    pool.accumulate(.125f);
    pool.present();
    require(pool.particles().size() == 1, "Expired dust remained in the draw list");
    const auto& moved = pool.particles().front();
    require(moved.rgba == 0x260000ff && moved.motion.position.z == .5f,
            "The old replacement must move once while retaining destination RGB");

    pool.reset();
    pool.accumulate(.125f);
    puff.alpha = 9;
    pool.admit(puff, {1,0,0});
    puff.alpha = 40;
    pool.admit(puff, {0,1,0});
    pool.present();
    pool.accumulate(.125f);
    puff.alpha = 9;
    pool.admit(puff, {0,0,1});
    pool.accumulate(.125f);
    puff.alpha = 50;
    pool.admit(puff, {1,1,0});
    pool.accumulate(.125f);
    puff.alpha = 60;
    pool.admit(puff, {0,1,1});
    pool.accumulate(.125f);
    pool.present();

    const auto particles = pool.particles();
    require(particles.size() == 3, "Mixed newborn and old expiry removed the wrong number of puffs");
    require(particles[2].motion.position.z == 1.5f && particles[2].rgba == 0x36ff0000,
            "Replacing a newborn must reuse the expired slot's offset and RGB");
    require(particles[0].motion.position.z == 1.f && particles[0].motion.alpha == 46 &&
            particles[0].rgba == 0x090000ff, "An already aged newborn must not age again in an old slot");
    require(particles[1].motion.position.z == 0 && particles[1].motion.alpha == 40,
            "Old expiry must shrink the scan bound when a newborn fills the slot");
}
} // namespace

int main() {
    try {
        emission_clock(); interval_boundary(); first_presentation(); distance_boundary(); tint_boundary();
        shared_probe(); hidden_rider(); recovery_cadence(); pool_motion(); birth_offsets(); removal();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

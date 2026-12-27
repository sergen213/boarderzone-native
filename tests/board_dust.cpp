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
        const auto action = trail.step(airborne);
        if (!action) return std::nullopt;
        return trail.refresh(action, {{x,0,1},{0,0,16},{1,0,0},{},{},0,0,false}, snow);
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
    // After warmup the sixteenth sum rounds up to .16f, but the comparison
    // still sees a value below the interval. The next tick must fire.
    for (int i = 0; i < 18; ++i) require(!trail.step(false).dust, "Rounded clock fired early");
    require(trail.step(false).dust, "Clock lost a nearly complete interval");
}

void distance_boundary() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.01; min_distance=.25;"));
    DustTrail trail(emitter, StreamConfig::load(parse_settings("stream", "max_distance=.01;")));
    SnowCover cover;
    trail.step(false);
    trail.step(false);
    const auto first = trail.step(false);
    require(first.stream && !first.dust, "The stream must establish the initial probe");
    // Squared distance rounds to .25f but is still below .25 in the gate.
    DustSource source{};
    source.position = {0x1.fffffep-2f, 0, .00015f};
    trail.refresh(first, source, cover);
    const auto inside = trail.step(false);
    require(inside.stream && !inside.dust, "Rounding the squared separation admitted an interior probe");
    source.position = {.5f, 0, 0};
    trail.refresh(inside, source, cover);
    require(trail.step(false).dust, "A probe exactly on the distance boundary must emit");
}

void tint_boundary() {
    const auto emitter = DustEmitter::load(parse_settings("dust",
        "snow_color={.07,.48,0}; snow_lightning_percentage=.04;"));
    DustTrail trail(emitter, {});
    DustPool pool(1, 0, 0);
    const DustLaunch puff{{}, {}, 1, 0, 255, 0};
    pool.step(&puff, trail.tint({.82f,.98f,0}));
    require(pool.particles().front().rgba == 0xff007f1a,
            "Spilling the snow product before adding light changed two packed channels");
}

void shared_probe() {
    const auto emitter = DustEmitter::load(parse_settings("dust", "emit_time=.02; min_distance=0;"));
    DustTrail trail(emitter, StreamConfig::load(parse_settings("stream", "max_distance=.01;")));
    SnowCover cover;
    cover.spray[0] = {0, 1};
    for (int i = 0; i < 6; ++i) {
        const auto action = trail.step(false);
        if (i < 2) { require(!action, "Early shared probe"); continue; }
        require(action.stream && action.dust == (i % 2 == 1), "Coincident probe suppressed one emitter");
        const auto puff = trail.refresh(action, {{float(i),0,0},{0,0,16},{1,0,0},{0,0,1},{0,-1,0},0,1,false}, cover);
        require(!puff || puff->alpha == 0, "Stream material leaked into dust opacity");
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
        auto action = trail.step(false);
        if (action) trail.refresh(action, {{x,0,0},{0,0,16},{1,0,0},{0,0,1},{0,-1,0},0,1,false}, cover);
        return action.dust;
    };
    for (int i = 0; i < 4; ++i) {
        emit(hidden, i);
        emit(visible, i);
    }
    for (int i = 0; i < 2; ++i) {
        require(!hidden.step(false, false), "Hidden rider requested a new probe");
        require(emit(visible, 4+i) == (i == 1), "A hidden rival stopped another emitter");
    }
    require(!emit(hidden, 12) && emit(hidden, 13), "Hidden ticks spent the dust interval");
    unsigned strips = 0;
    hidden.stream()->visit([&](bool first, unsigned, const StreamOpacity&, std::span<const StreamPoint>) {
        strips += first;
    });
    require(strips == 2, "Hidden rider erased a live ribbon or bridged the hidden span");
}

void pool_motion() {
    DustPool pool(1, 8, .5f);
    DustLaunch puff{{0,2,0},{4,-8,0},1,2,8,100};
    pool.step(&puff);
    require(pool.particles().empty(), "Spawn must be strictly above minimum alpha");
    puff.alpha = 9;
    pool.step(&puff, {1,.5f,0});
    const auto& newborn = pool.particles().front();
    require(newborn.rgba == 0x090080ff && newborn.motion.position == puff.position && newborn.motion.size == 1,
            "Birth offset or RGBA rounding");
    puff.position.x = 50;
    pool.step(&puff);
    const auto& old = pool.particles().front();
    require(old.rgba == 0x080080ff && old.motion.size == 1.02f && old.motion.velocity == puff.velocity &&
            std::abs(old.motion.position.x - .05f) < 1e-6f && std::abs(old.motion.position.y - 1.9f) < 1e-6f,
            "Travel, growth or survival at equal alpha");
    pool.step(&puff);
    require(pool.particles().empty(), "Capacity must be checked before expiration, without eviction");
    pool.step(&puff);
    pool.reset();
    require(pool.particles().empty(), "Reset left dust from the previous ride");
    puff.fade_rate = 100.00003f;
    pool.step(&puff);
    pool.step();
    require(pool.particles().empty(), "Rounding the fade before subtraction kept expired dust alive");
}

void removal() {
    DustPool pool(3, 8, 0);
    DustLaunch puff{{0,0,0},{0,0,10},1,0,9,100};
    pool.step(&puff, {1,0,0});
    puff.alpha = 40;
    pool.step(&puff, {0,1,0});
    pool.step();
    require(pool.particles().size() == 1, "Expired dust remained in the draw list");
    const auto& moved = pool.particles().front();
    require(moved.rgba == 0x270000ff && std::abs(moved.motion.position.z - .1f) < 1e-6f,
            "A replacement must move once, retaining the destination slot's RGB");
    pool.reset();
    puff.alpha = 8.5f;
    pool.step(&puff);
    puff.alpha = 50;
    pool.step(&puff);
    require(pool.particles().size() == 1 && pool.particles()[0].motion.alpha == 50 &&
            pool.particles()[0].motion.position == puff.position, "Replacement newborn advanced twice");
}
} // namespace

int main() {
    try {
        emission_clock(); interval_boundary(); distance_boundary(); tint_boundary();
        shared_probe(); hidden_rider(); pool_motion(); removal();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

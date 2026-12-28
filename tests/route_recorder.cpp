#include "route_recorder.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

bool point(const AiRoutePoint& sample, unsigned tag, float x, float z, float parameter) {
    return sample.tag == tag && sample.x == x && sample.z == z && sample.parameter == parameter;
}

void cadence() {
    RouteRecorder route;
    route.sample(1, 2, std::numeric_limits<float>::quiet_NaN(), std::nullopt);
    for (int i = 2; i < 50; ++i) route.sample(1, 2, -0.f, std::nullopt);
    check(route.points().empty(), "Recorded before the first 50 ticks");
    route.sample(3, -4, 0.f, std::nullopt);
    check(route.points().size() == 1 && point(route.points()[0], 1, 3, -4, 0.f) &&
          !std::signbit(route.points()[0].parameter), "Ordinary point did not use current X/Z and positive zero");
    route.sample(5, -6, -.75f, std::nullopt);
    route.sample(7, -8, -.75f, std::nullopt);
    for (int i = 53; i < 100; ++i) route.sample(1, 2, 0.f, std::nullopt);
    check(route.points().size() == 3 && point(route.points()[1], 2, 5, -6, -.75f) &&
          point(route.points()[2], 2, 7, -8, -.75f), "Jump pulse was delayed, coalesced or lost its sign");
    route.sample(9, -10, 0.f, std::nullopt);
    check(route.points().size() == 4 && point(route.points().back(), 1, 9, -10, 0.f),
          "Jump pulse moved the next ordinary sample");
}

void simultaneous() {
    struct Case { int contacts; std::optional<float> final_radius; unsigned tag; };
    for (const Case test : {Case{24, 6.f, 2}, Case{25, 6.f, 3},
                            Case{25, 5.f, 2}, Case{25, std::nullopt, 2}}) {
        RouteRecorder route;
        for (int tick = 1; tick < 50; ++tick) {
            // Count selected contacts even if they are small; use only the last radius for the threshold.
            auto radius = tick <= test.contacts - int(test.final_radius.has_value()) ? std::optional{2.f} : std::nullopt;
            route.sample(1, 2, 0.f, radius);
        }
        route.sample(-3, 4, .625f, test.final_radius);
        const auto samples = route.points();
        check(samples.size() == 2 && point(samples[0], test.tag, -3, 4, .625f) && point(samples[1], 1, -3, 4, 0.f),
              "Periodic tick used the wrong contact threshold, tag order or jump payload");
    }
}

void contact_carry() {
    RouteRecorder route;
    for (int tick = 1; tick <= 50; ++tick)
        route.sample(1, -2, 0.f, tick >= 26 ? std::optional{6.f} : std::nullopt);
    check(route.points().size() == 1 && route.points()[0].tag == 1, "Retagged with no preceding point");
    for (int tick = 51; tick <= 100; ++tick)
        route.sample(3, -4, 0.f, tick == 100 ? std::optional{5.f} : std::nullopt);
    check(route.points().size() == 2 && route.points()[0].tag == 1, "Retagged at the exact radius cutoff");
    for (int tick = 101; tick <= 150; ++tick)
        route.sample(5, -6, 0.f, tick == 150 ? std::optional{6.f} : std::nullopt);
    check(route.points().size() == 3 && point(route.points()[0], 1, 1, -2, 0.f) &&
          point(route.points()[1], 3, 3, -4, 0.f) && point(route.points()[2], 1, 5, -6, 0.f),
          "Failed periodic tests lost contact history or retagged a point other than the last");
    for (int tick = 151; tick <= 200; ++tick)
        route.sample(7, -8, 0.f, tick == 200 ? std::optional{6.f} : std::nullopt);
    check(route.points().size() == 4 && route.points()[2].tag == 1, "Successful retag did not clear the contact count");
}

void finish() {
    RouteRecorder route;
    for (int i = 0; i < 9; ++i) route.sample(1, 2, .5f, std::nullopt);
    check(!route.finish(), "Submitted nine points");
    route.sample(1, 2, .5f, 10.f);
    check(route.points().size() == 9 && !route.finish(), "A short finish left the recorder armed");

    route = RouteRecorder{};
    for (int i = 0; i < 10; ++i) route.sample(1, 2, .5f, std::nullopt);
    check(route.points().size() == 10 && route.finish(), "Fresh attempt did not submit exactly ten points");
    route.sample(1, 2, .5f, 10.f);
    check(route.points().size() == 10 && !route.finish(), "Finished route changed or submitted again");
}

void limit() {
    RouteRecorder route;
    constexpr auto periods = max_ai_route_points / 50;
    constexpr auto jump_ticks = max_ai_route_points - periods;
    for (std::size_t tick = 1; tick < periods * 50; ++tick)
        route.sample(1, 2, tick <= jump_ticks ? .5f : 0.f, std::nullopt);
    bool rejected = false;
    try { route.sample(1, 2, .5f, std::nullopt); }
    catch (const std::length_error&) { rejected = true; }
    check(rejected && route.points().size() == max_ai_route_points - 1,
          "DAT limit accepted a two-point tick or partially kept it");
    route.sample(3, 4, 0.f, std::nullopt);
    check(route.points().size() == max_ai_route_points && point(route.points().back(), 1, 3, 4, 0.f),
          "DAT limit rejected the last valid point");
}
} // namespace

int main() {
    try { cadence(); simultaneous(); contact_carry(); finish(); limit(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

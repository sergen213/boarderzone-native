#include "menu_art.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using boarder::MenuPose;
using boarder::MenuTransition;
using Phase = MenuTransition::Phase;

void invalid(const boarder::Settings& animation) {
    try { MenuTransition(animation, 66); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted invalid menu transition settings");
}
} // namespace

int main() try {
    MenuTransition stock({{"last_fade_in_frame", "49", {}}, {"last_fade_out_frame", "65", {}},
                          {"still_frame", "50", {}}, {"reverse_fade_out", "0", {}},
                          {"fade_in_time", "1", {}}, {"fade_out_time", "1", {}}}, 66);
    const MenuPose crossing{49, 50, float(double(50.f / 66.f) * 65 - 49)};
    for (const auto phase : {Phase::entrance, Phase::exit}) {
        stock.start(phase);
        stock.advance(.5f);
        if (stock.pose() != (phase == Phase::exit ? MenuPose{32, 33, .5f} : MenuPose{24, 25, .5f}))
            throw std::logic_error("Incorrect halfway template pose");
        stock.advance(.5f);
        const int endpoint = phase == Phase::exit ? 65 : 49;
        if (stock.phase() != phase || stock.pose() != MenuPose{endpoint, endpoint, 0})
            throw std::logic_error("Skipped the transition endpoint at equality");
        stock.advance(.01f);
        if (stock.phase() != Phase::idle || stock.pose() != crossing)
            throw std::logic_error("Overrun must sample the normalized still pose on the exit track once");
        stock.advance(.01f);
        if (stock.pose() != MenuPose{49, 49, 0})
            throw std::logic_error("The idle tick did not return to the entrance endpoint");
    }

    MenuTransition shifted({{"first_fade_in_frame", "5", {}}, {"last_fade_in_frame", "20", {}},
                            {"first_fade_out_frame", "1", {}}, {"last_fade_out_frame", "5", {}},
                            {"fade_in_time", "2", {}}, {"fade_out_time", "2", {}}}, 66);
    shifted.start(Phase::entrance);
    shifted.advance(.5f);
    if (shifted.pose() != MenuPose{3, 4, .75f})
        throw std::logic_error("Added the nonzero entrance start to the scaled pose");
    shifted.start(Phase::exit);
    shifted.advance(.5f);
    if (shifted.pose() != MenuPose{-3, -3, .75f})
        throw std::logic_error("Reverse exit did not swap the resolved entrance bounds");
    shifted.start(Phase::idle);
    if (shifted.pose() != MenuPose{15, 16, 0})
        throw std::logic_error("Reduced motion must show the idle sample immediately");

    MenuTransition signed_bounds({{"first_fade_in_frame", "-4", {}}, {"last_fade_in_frame", "-2", {}},
                                  {"reverse_fade_out", "0", {}}, {"last_fade_out_frame", "-2", {}},
                                  {"fade_in_time", "1", {}}, {"fade_out_time", "1", {}}}, 66);
    signed_bounds.start(Phase::entrance);
    signed_bounds.advance(.5f);
    if (signed_bounds.pose() != MenuPose{2, 0, 0})
        throw std::logic_error("Entrance end clamp must not change the signed start or clamp the first sample index");
    signed_bounds.start(Phase::exit);
    signed_bounds.advance(.75f);
    if (signed_bounds.pose() != MenuPose{-1, -1, .5f})
        throw std::logic_error("Explicit negative exit end was clamped as if it were an entrance end");

    MenuTransition defaults({}, 9);
    defaults.start(Phase::entrance);
    defaults.advance(.15f);
    if (defaults.pose() != MenuPose{4, 5, 0})
        throw std::logic_error("Missing bounds and duration did not resolve to the template defaults");
    defaults.advance(.16f);
    if (defaults.pose() != MenuPose{0, 0, 0})
        throw std::logic_error("Missing still numerator did not default to zero");

    MenuTransition instant({{"fade_in_time", "0", {}}, {"reverse_fade_out", "0", {}}}, 9);
    instant.start(Phase::entrance);
    instant.advance(0);
    if (instant.phase() != Phase::entrance)
        throw std::logic_error("Zero duration completed without a strict overrun");
    instant.advance(.01f);
    if (instant.phase() != Phase::idle || instant.pose() != MenuPose{0, 1, 0})
        throw std::logic_error("Zero duration did not cross on the first positive tick");

    invalid({{"last_fade_in_frame", "49.5", {}}});
    invalid({{"fade_out_time", "-0.1", {}}});
    invalid({{"fade_in_time", "nan", {}}});
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

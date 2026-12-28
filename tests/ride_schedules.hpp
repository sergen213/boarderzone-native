#pragma once

#include "live_ride.hpp"

#include <functional>
#include <nlohmann/json.hpp>

namespace boarder::schedules {
inline constexpr auto easy = "data/levels/village/tracks/easy/resource_config.txt";
inline constexpr auto akiko = "data/characters/akiko/plrcnf.txt";
inline constexpr auto board = "data/boards/board_1/boardcnf.txt";

struct Command {
    RideActions actions{};
    bool recover = false;
};
using Control = std::function<Command(unsigned dispatch, const LiveRide& ride)>;
using Observe = std::function<void(unsigned dispatch, const LiveRide& ride)>;

// Drive once from controls alone, then replay the resulting commands at each
// cadence. Control runs before, Observe after, each zero-based reference step.
// Stop at the limit or after the requested number of post-finish dispatches.
nlohmann::json compare(std::string_view label, LiveRide& ride, unsigned limit,
                       Control control, Observe observe = {}, unsigned runout = 0);

nlohmann::json route(const Installation& game, const fs::path& reference_actions);
nlohmann::json braking(const Installation& game);
nlohmann::json air(const Installation& game);
nlohmann::json recovery(const Installation& game);
} // namespace boarder::schedules

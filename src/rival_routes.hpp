#pragma once
#include "path_summary.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace boarder {
class Installation;

struct RivalRoute {
    unsigned number; // AI_Path_N.dat
    float bucket;    // shared path value used by the race speed adjustment
    PathStatistics initial{};
    bool operator==(const RivalRoute& other) const {
        return number == other.number && bucket == other.bucket &&
               initial.seconds == other.initial.seconds && initial.teleports == other.initial.teleports;
    }
};

// One rating per CPU entry, in starting grid order. The seed controls route draws only.
// An empty route pool leaves every CPU entry unspawned and consumes no draws.
std::vector<RivalRoute> rival_routes(const Installation& game, std::string_view downhill_config,
                                     std::span<const float> ratings, std::uint32_t& seed);
} // namespace boarder

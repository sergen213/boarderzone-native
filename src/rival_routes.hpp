#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace boarder {
class Installation;

struct RivalRoute {
    unsigned number; // AI_Path_N.dat
    float bucket;    // shared path value used by the race speed adjustment
    bool operator==(const RivalRoute&) const = default;
};

// One rating per CPU entry, in starting grid order. The seed controls route draws only.
std::vector<RivalRoute> rival_routes(const Installation& game, std::string_view downhill_config,
                                     std::span<const float> ratings, std::uint32_t& seed);
} // namespace boarder

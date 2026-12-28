#include "new_downhill.hpp"
#include "trajectory.hpp"

#include <array>
#include <utility>

namespace boarder {
namespace {
constexpr int sample_spacing = 16;
constexpr int initial_lookahead = 2 * sample_spacing;
constexpr int runout = 128;
constexpr float speed_limit = 45.f;

// Summary.lst times are authored ranking weights, not timing measurements.
// Give default Arcade's five opponents consecutive, non-overlapping draw
// ranges. The grid skips the first marker; Akiko uses lane 1, then the CPUs
// use lanes 2–6. In menu order, Mike wraps to player_0.
constexpr std::array route_buckets{72, 86, 0, 14, 28, 42, 56, 100};
constexpr std::array rated_routes{6, 2, 3, 4, 5};

void append_sample(std::string& bytes, float x, float z) {
    // Tag 1 with a fixed, high speed limit allows a squat without asking
    // the pilot to learn (and share) speed limits or charge a jump.
    append_ai_route_point(bytes, {1, x, z, speed_limit});
}
} // namespace

void add_downhill_routes(DownhillFiles& files, const DownhillDesign& design) {
    std::string summary;
    const int end = design.finish() + runout;
    const int first_target = design.grid + initial_lookahead;
    const float base_seconds = static_cast<float>(design.length) / 20.f;
    for (std::size_t lane = 0; lane < route_buckets.size(); ++lane) {
        std::string bytes;
        bytes.reserve(sizeof(AiRoutePoint) * (2 + (end - first_target) / sample_spacing));
        const float x = static_cast<float>(design.center + 7 - 2 * static_cast<int>(lane));
        // Start at the grid, before the start plane. The longer first step
        // softens steering for a rival drawn into a different lane. Keep
        // several samples past the finish; the pilot coasts on the last three.
        append_sample(bytes, x, static_cast<float>(design.grid));
        for (int z = first_target; z <= end; z += sample_spacing)
            append_sample(bytes, x, static_cast<float>(z));
        const auto number = std::to_string(lane);
        files.push_back({"ai_paths/ai_path_" + number + ".dat", std::move(bytes)});
        // A binary fraction keeps the 0–100 bucket boundaries exact.
        summary += number + ' ' + std::to_string(base_seconds + route_buckets[lane] / 16.f) + " 0\n";
    }
    files.push_back({"ai_paths/summary.lst", std::move(summary)});

    std::string ratings;
    for (std::size_t player = 0; player < rated_routes.size(); ++player) {
        // The draw adds -7…+6 to 100 * (1 - rating) and truncates. Bias
        // inside the integer boundary to survive rounding in both readers.
        const float rating = .999f - .01f * route_buckets[rated_routes[player]];
        ratings += "player_" + std::to_string(player) + " = " + std::to_string(rating) + ";\n";
    }
    files.push_back({"ai_ratings.txt", std::move(ratings)});
}
} // namespace boarder

#include "rival_routes.hpp"
#include "career.hpp"
#include "installation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>

namespace boarder {
namespace {
using Buckets = std::array<std::vector<unsigned>, 101>;

std::uint32_t bucket_index(float seconds, float fastest, float range) {
    // G 101282ca..e3 uses only EAX from _ftol (disc MSVCRT 780020f6..fc:
    // truncate to a signed qword, then load its low 32 bits). A zero range
    // produces NaN or infinity; like overflow, its integer indefinite ends in zero.
    if (range == 0) return 0;
    const long double scaled = (static_cast<long double>(seconds) - fastest) * 100 / range;
    if (scaled < -0x1p63L || scaled >= 0x1p63L) return 0;
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(scaled));
}

Buckets group_paths(std::span<const PathStatistics> records, unsigned count) {
    // Only a prefix is overwritten by Summary.lst. Every remaining slot
    // contributes the same 600-second time, even when the file didn't open.
    constexpr float default_time = PathStatistics{}.seconds;
    const auto missing = count - static_cast<unsigned>(records.size());
    float fastest = missing ? default_time : 1500.f, slowest = 0;
    for (const auto& row : records) {
        fastest = std::min(fastest, row.seconds);
        // US 10128171 / EU 101280d1: only the upper end of the scale
        // excludes times >= 598. This is not the solo 600-second test.
        if (row.seconds < 598) slowest = std::max(slowest, row.seconds);
    }
    Buckets buckets;
    const float range = slowest - fastest;
    // G 101282e0..10128347 increments the stored path number only on
    // insertion. Reject negative indices rather than indexing before the pool.
    unsigned number = 0;
    const auto append = [&](float seconds, unsigned copies) {
        const auto bucket = bucket_index(seconds, fastest, range);
        if (bucket >= buckets.size()) return;
        auto& choices = buckets[bucket];
        if (copies > 1) choices.reserve(choices.size() + copies);
        for (unsigned i = 0; i < copies; ++i) choices.push_back(number++);
    };
    for (const auto& row : records) append(row.seconds, 1);
    if (missing) append(default_time, missing);
    return buckets;
}

int nearest(const Buckets& buckets, int target) {
    // G 10127b16 tests the higher bucket first and checks distance >20
    // after both probes. Never follow the original's unchecked negative index.
    if (!buckets[target].empty()) return target;
    for (int distance = 1; distance <= 21; ++distance) {
        const int higher = target + distance, lower = target - distance;
        if (higher <= 100 && !buckets[higher].empty()) return higher;
        if (lower >= 0 && !buckets[lower].empty()) return lower;
    }
    return -1;
}
} // namespace

std::vector<RivalRoute> rival_routes(const Installation& game, std::string_view downhill_config,
                                     std::span<const float> ratings, std::uint32_t& seed,
                                     RivalRouteHistory* history) {
    // Supreme::Enter appends /AI_Paths/ to the course directory (US
    // 1013f15d, EU 1013f0bd). Use the same resource key as RivalPilot.
    const auto config = resource_key(downhill_config);
    if (course_mode(config) != CourseMode::Downhill)
        throw std::invalid_argument("Rival routes require a downhill course");
    if (ratings.empty()) return {};
    for (float rating : ratings)
        if (!std::isfinite(rating)) throw std::invalid_argument("Non-finite rival rating");

    // US 10126375 / EU 101262d5 probe the live stream, not just the
    // directory entry. Do not read point records until a route is chosen.
    const auto directory = course_content_directory(config) + "ai_paths/";
    unsigned count = 0;
    for (;; ++count) {
        const auto path = game.files().find(directory + "ai_path_" + std::to_string(count) + ".dat");
        if (path == game.files().end()) break;
        const auto status = fs::symlink_status(path->second);
        if (status.type() == fs::file_type::not_found) break;
        if (!fs::is_regular_file(status))
            throw std::runtime_error("Not a regular rival path: " + path->second.string());
        if (!std::ifstream(path->second, std::ios::binary)) break;
    }
    if (!count) return {};
    const auto summary = game.files().find(directory + "summary.lst");
    const auto records = summary == game.files().end() ? std::vector<PathStatistics>{}
        : read_path_summary(summary->second, count, PathSummaryUse::Race);
    const auto buckets = group_paths(records, count);

    std::vector<RivalRoute> result;
    result.reserve(ratings.size());
    std::vector<float> cached(count);
    // G 10125cb2 initializes the guard once; 10125e80 reloads slots without clearing it.
    RivalRouteHistory fresh_history;
    auto& last_unranked = (history ? *history : fresh_history).last_unranked;
    for (float rating : ratings) {
        // G 1007a265..1007a370: two float stores before the final _ftol.
        const float base = static_cast<float>(100 - 100.L * rating - 7);
        const float target = base + static_cast<float>(career_random(seed) % 14);
        const int bucket = nearest(buckets, static_cast<int>(std::clamp(target, 0.f, 100.f)));
        unsigned number;
        if (bucket >= 0) {
            // Both exact and nearby hits consume rand(), even for a singleton.
            const auto& choices = buckets[bucket];
            number = choices[career_random(seed) % choices.size()];
            cached[number] = static_cast<float>(bucket);
        } else {
            // G 1007a446 -> 101272b0, independent of the last ranked draw.
            do {
                number = (career_random(seed) >> 6) % count;
            } while (count > 2 && number == last_unranked);
            last_unranked = number;
        }
        // US 1012761f / EU 1012757f load the selected file's own row,
        // even if a skipped finish shifted the insertion ordinal.
        result.push_back({number, 0, number < records.size() ? records[number] : PathStatistics{}});
    }
    // G 10127431 reuses loaded paths. Unranked draws leave the initial zero
    // (1012cbe5) or the shared value read at race time (1012a2fe) untouched.
    for (auto& route : result) route.bucket = cached[route.number];
    return result;
}
} // namespace boarder

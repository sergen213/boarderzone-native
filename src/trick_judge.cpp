#include "trick_judge.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace boarder {
namespace {
TrickWeights weights(const Settings& settings) {
    TrickWeights w;
    w.p180 = number(settings, "p180", w.p180);
    w.alley_oop = number(settings, "alley_oop", w.alley_oop);
    w.flip = number(settings, "flip", w.flip);
    w.grab = number(settings, "grab", w.grab);
    w.to_fakie = number(settings, "to_fakie", w.to_fakie);
    w.offset = number(settings, "offset", w.offset);
    w.landing = number(settings, "landing", w.landing);
    w.clamp = number(settings, "clamp", w.clamp);
    return w;
}

unsigned minimum_hits(const Settings& misc, std::string_view name, unsigned fallback) {
    const auto* setting = find_setting(misc, name);
    if (!setting) return fallback;
    // G 100a9a50 registers unsigned integers, not floating-point weights.
    const auto& value = setting->value;
    const auto* end = value.data() + value.size();
    unsigned count;
    const auto result = std::from_chars(value.data(), end, count);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::runtime_error("Invalid judge hit count: " + std::string(name));
    return count;
}

// The US judge ran with x87 control word 0x027f (53-bit significand).
// Round the grade after the fall penalty and amplitude on adding it to the sum.
double amplitude(const TrickJudge& judge, const TrickHit& hit) {
    const double height = double(hit.height) + judge.height_offset;
    return std::clamp(height / judge.max_height, 0., 1.) * judge.height_max_points;
}

unsigned magnitude(int turns) {
    const auto bits = static_cast<unsigned>(turns);
    return turns < 0 ? 0u - bits : bits;
}

double grade(const TrickWeights& w, const TrickHit& hit, float penalty) {
    double points = double(magnitude(hit.flips)) * w.flip + double(magnitude(hit.half_turns)) * w.p180
                  + double(hit.grab_ratio) * w.grab + double(hit.landing) * w.landing + w.offset;
    if (hit.alley_oop) points += w.alley_oop;
    if (hit.fakie) points += w.to_fakie;
    return std::min(points, double(w.clamp)) * penalty;
}

TrickScore big_air(const TrickJudge& judge, std::span<const TrickHit> hits) {
    if (hits.empty()) return {};
    // Longest flight, not the best grade. Keep the first on equal durations.
    const auto& hit = *std::ranges::max_element(hits, {}, &TrickHit::samples);
    const float penalty = hit.fell ? judge.fall_factor : 1;
    const float height = static_cast<float>(amplitude(judge, hit) * penalty);
    const float trick = static_cast<float>(grade(judge.bigair, hit, penalty));
    return {{height, 0, 0, trick}, height + trick};
}

float mean(float sum, double count) {
    return count > 0 ? float(sum / count) : 0;
}
} // namespace

TrickJudge read_trick_judge(const Installation& game, std::string_view course_config) {
    const auto config = resource_key(course_config);
    const auto mode = course_mode(config);
    if (mode == CourseMode::Downhill || mode == CourseMode::Preview)
        throw std::runtime_error("Not a trick venue: " + config);
    const auto directory = course_content_directory(config);
    const auto settings = read_settings(game.require(directory + "judge.txt"));
    TrickJudge judge;
    judge.halfpipe = mode == CourseMode::Halfpipe;
    const auto& heights = block(settings, mode == CourseMode::BigAir ? "Bigair_Amplitude" : "Pipe_Amplitude");
    judge.max_height = number(heights, "max_height", judge.max_height);
    if (judge.max_height <= 0) throw std::runtime_error("Invalid judge max_height in " + directory);
    judge.height_offset = number(heights, "height_offset", judge.height_offset);
    judge.height_max_points = number(heights, "height_max_points", judge.height_max_points);
    // Practice uses wall amplitude for landing speech, but has no final grade.
    if (mode == CourseMode::Practice) return judge;
    const auto& misc = block(settings, "Misc");
    // Only event-specific fall factors are registered, not the generic key in the shipped files.
    judge.fall_factor = number(misc, judge.halfpipe ? "pipe_fall_point_factor" : "bigair_fall_point_factor",
                               judge.fall_factor);
    if (judge.halfpipe) {
        judge.rotation = weights(block(settings, "Rotation"));
        judge.non_rotation = weights(block(settings, "Non_Rotation"));
        judge.min_rot_hits = minimum_hits(misc, "min_rot_hits", judge.min_rot_hits);
        judge.min_non_rot_hits = minimum_hits(misc, "min_non_rot_hits", judge.min_non_rot_hits);
    } else {
        judge.bigair = weights(block(settings, "Bigair"));
    }
    return judge;
}

TrickScore judge_tricks(const TrickJudge& judge, std::span<const TrickHit> hits) {
    if (!judge.halfpipe) return big_air(judge, hits);

    TrickScore score;
    auto& [height, non_rotation, rotation, technical] = score.components;
    unsigned walls = 0, straight = 0, spinning = 0;
    for (const auto& hit : hits) {
        if (!hit.side) continue;
        ++walls;
        const float penalty = hit.fell ? judge.fall_factor : 1;
        height = static_cast<float>(height + amplitude(judge, hit) * penalty);
        // G 100a95c6 compares the magnitude as signed; the grade uses it unsigned.
        const bool rotates = hit.flips || static_cast<int>(magnitude(hit.half_turns)) > 1;
        const double raw = grade(rotates ? judge.rotation : judge.non_rotation, hit, penalty);
        const float points = static_cast<float>(raw);
        (rotates ? rotation : non_rotation) += points;
        // G 100ac6cb tests rotations on the x87 stack, straights after reloading
        // the rounded grade. Negative points affect only the category sum.
        if (rotates ? raw > 0 : points > 0) {
            ++(rotates ? spinning : straight);
            technical += points;
        }
    }
    height = mean(height, walls);
    non_rotation = mean(non_rotation, straight);
    rotation = mean(rotation, spinning);
    // G 100ac7ad/bd: both maxima are unsigned, then FILD qword + FIADD dword.
    technical = mean(technical, double(std::max(spinning, judge.min_rot_hits))
                              + static_cast<int>(std::max(straight, judge.min_non_rot_hits)));
    score.total = float(double(technical) + rotation + non_rotation + height);
    return score;
}
} // namespace boarder

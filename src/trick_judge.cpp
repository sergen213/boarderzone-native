#include "trick_judge.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
const Settings& fields(const Setting& section) {
    if (!section.value.empty()) throw std::runtime_error("Expected a judge block: " + section.name);
    return section.children;
}

// HTL 10001940 dispatches formatted input to G 1000bec0 (float) or
// 10015270 (unsigned). Both accept a leading plus, unlike from_chars.
template<class T>
void read_value(const Setting& field, T& destination) {
    std::string_view value = field.value;
    if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
    const auto* end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, destination);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(destination))
        throw std::runtime_error("Invalid judge value: " + field.name);
}

void read_weights(TrickWeights& w, const Setting& section) {
    for (const auto& field : fields(section)) {
        if (field.name == "p180") read_value(field, w.p180);
        else if (field.name == "alley_oop") read_value(field, w.alley_oop);
        else if (field.name == "flip") read_value(field, w.flip);
        else if (field.name == "grab") read_value(field, w.grab);
        else if (field.name == "to_fakie") read_value(field, w.to_fakie);
        else if (field.name == "offset") read_value(field, w.offset);
        else if (field.name == "landing") read_value(field, w.landing);
        else if (field.name == "clamp") read_value(field, w.clamp);
    }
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
    // G 100a9e50 and HTL 10001950 apply exact names in file order to
    // already initialized rules. Missing blocks keep their defaults.
    const auto heights = mode == CourseMode::BigAir ? "Bigair_Amplitude" : "Pipe_Amplitude";
    const auto fall_factor = judge.halfpipe ? "pipe_fall_point_factor" : "bigair_fall_point_factor";
    for (const auto& section : settings) {
        if (section.name == heights) {
            for (const auto& field : fields(section)) {
                if (field.name == "max_height") read_value(field, judge.max_height);
                else if (field.name == "height_offset") read_value(field, judge.height_offset);
                else if (field.name == "height_max_points") read_value(field, judge.height_max_points);
            }
        } else if (mode == CourseMode::Practice) {
            // Practice uses wall amplitude for landing speech, but has no final grade.
            continue;
        } else if (section.name == "Misc") {
            for (const auto& field : fields(section)) {
                if (field.name == fall_factor) read_value(field, judge.fall_factor);
                else if (judge.halfpipe && field.name == "min_rot_hits") read_value(field, judge.min_rot_hits);
                else if (judge.halfpipe && field.name == "min_non_rot_hits") read_value(field, judge.min_non_rot_hits);
            }
        } else if (judge.halfpipe && section.name == "Rotation") {
            read_weights(judge.rotation, section);
        } else if (judge.halfpipe && section.name == "Non_Rotation") {
            read_weights(judge.non_rotation, section);
        } else if (!judge.halfpipe && section.name == "Bigair") {
            read_weights(judge.bigair, section);
        }
    }
    if (judge.max_height <= 0) throw std::runtime_error("Invalid judge max_height in " + directory);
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

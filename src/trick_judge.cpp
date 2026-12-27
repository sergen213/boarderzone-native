#include "trick_judge.hpp"
#include "installation.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace boarder {
namespace {
bool identifier_start(char c) {
    return c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool identifier_char(char c) {
    return identifier_start(c) || (c >= '0' && c <= '9');
}

// Legacy 10001000 consumes the delimiter after a word. 10001440 then
// searches for '{' or ';' and gives HTL just the contents of the braces.
// Unlike a general settings file, a slash skips a line only OUTSIDE a block.
struct JudgeSection {
    std::string_view name, body;
};

JudgeSection next_section(std::string_view& text) {
    while (!text.empty() && !identifier_char(text.front())) {
        if (text.front() == '/') text.remove_prefix(std::min(text.size(), text.find('\n')));
        else text.remove_prefix(1);
    }
    const auto name_end = std::ranges::find_if_not(text, identifier_char) - text.begin();
    const auto name = text.substr(0, name_end);
    if (name.size() == text.size()) {
        text = {};
        return {};
    }
    text.remove_prefix(name.size() + 1);
    const auto open = text.find_first_of("{;");
    if (open == text.npos) {
        text = {};
        return {};
    }
    const bool empty = text[open] == ';';
    text.remove_prefix(open + 1);
    if (empty) return {name, {}};

    unsigned depth = 1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '{') ++depth;
        if (text[i] != '}' || --depth) continue;
        const auto body = text.substr(0, i);
        const auto end = text.find(';', i + 1);
        text = end == text.npos ? std::string_view{} : text.substr(end + 1);
        return {name, body};
    }
    throw std::runtime_error("Unterminated judge section: " + std::string(name));
}

struct JudgeField {
    std::string_view name, value;
};

// HTL 1000a780 fails the segment stream on a bad initial character.
// After a valid identifier, 10001950 instead requires '=' and then ';'.
bool next_field(std::string_view& body, JudgeField& field) {
    constexpr std::string_view space = " \r\n\t\v\f";
    auto skip_space = [&] { body.remove_prefix(std::min(body.size(), body.find_first_not_of(space))); };
    skip_space();
    if (body.empty() || !identifier_start(body.front())) return false;
    field.name = body.substr(0, std::ranges::find_if_not(body, identifier_char) - body.begin());
    body.remove_prefix(field.name.size());
    skip_space();
    if (!body.starts_with('=')) throw std::runtime_error("Expected '=' after " + std::string(field.name));
    body.remove_prefix(1);
    skip_space();
    const auto end = body.find(';');
    if (end == body.npos) throw std::runtime_error("Expected ';' after " + std::string(field.name));
    field.value = body.substr(0, end);
    field.value = field.value.substr(0, field.value.find_last_not_of(space) + 1);
    body.remove_prefix(end + 1);
    return true;
}

// HTL 10001940 dispatches formatted input to G 1000bec0 (float) or
// 10015270 (unsigned). Both accept a leading plus, unlike from_chars.
template<class T>
void read_value(const JudgeField& field, T& destination, bool active = true) {
    std::string_view value = field.value;
    if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
    const auto* end = value.data() + value.size();
    T parsed;
    const auto result = std::from_chars(value.data(), end, parsed);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(parsed))
        throw std::runtime_error("Invalid judge value: " + std::string(field.name));
    if (active) destination = parsed;
}

void read_weights(TrickWeights& w, std::string_view body) {
    JudgeField field;
    while (next_field(body, field)) {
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
    // G 100ab025 and 100acb1c clamp an unordered quotient to zero.
    // Reproduce masked x87 division by either sign of zero without dividing.
    if (judge.max_height == 0) {
        const bool full = std::signbit(judge.max_height) ? height < 0 : height > 0;
        return full ? judge.height_max_points : 0.;
    }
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
    const auto& file = game.require(directory + "judge.txt");
    const auto length = fs::file_size(file);
    if (length > 16 * 1024 * 1024) throw std::runtime_error("Judge file too large: " + directory);
    std::string bytes(length, '\0');
    std::ifstream input(file, std::ios::binary);
    if (!input.read(bytes.data(), length) || bytes.contains('\0'))
        throw std::runtime_error("Cannot read judge file: " + directory);

    TrickJudge judge;
    judge.halfpipe = mode == CourseMode::Halfpipe;
    // G 100a9e50 reads all six sections before the event is scored. Keep
    // only the active amplitude and discount; Practice uses wall amplitude.
    const bool big_air = mode == CourseMode::BigAir;
    std::string_view text = bytes;
    while (!text.empty()) {
        auto [name, body] = next_section(text);
        JudgeField field;
        if (name == "Bigair_Amplitude" || name == "Pipe_Amplitude") {
            const bool active = (name == "Bigair_Amplitude") == big_air;
            while (next_field(body, field)) {
                if (field.name == "max_height") read_value(field, judge.max_height, active);
                else if (field.name == "height_offset") read_value(field, judge.height_offset, active);
                else if (field.name == "height_max_points") read_value(field, judge.height_max_points, active);
            }
        } else if (name == "Misc") {
            while (next_field(body, field)) {
                if (field.name == "pipe_fall_point_factor") read_value(field, judge.fall_factor, !big_air);
                else if (field.name == "bigair_fall_point_factor") read_value(field, judge.fall_factor, big_air);
                else if (field.name == "min_rot_hits") read_value(field, judge.min_rot_hits);
                else if (field.name == "min_non_rot_hits") read_value(field, judge.min_non_rot_hits);
            }
        } else if (name == "Rotation") read_weights(judge.rotation, body);
        else if (name == "Non_Rotation") read_weights(judge.non_rotation, body);
        else if (name == "Bigair") read_weights(judge.bigair, body);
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

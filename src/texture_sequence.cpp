#include "texture_sequence.hpp"
#include "career.hpp"

#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string_view>

namespace boarder {
namespace {
float frame_delta(std::string_view value) {
    // G 1000bec0 uses formatted float input, which accepts a leading plus.
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first != value.npos) value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
    const auto* end = value.data() + value.size();
    float rate;
    const auto parsed = std::from_chars(value.data(), end, rate);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(rate))
        throw std::runtime_error("Invalid numeric value for texture_animation_frame_delta");
    return rate;
}
} // namespace

TextureSequence::TextureSequence(const Settings& spec) : delta_(0) {
    // HTL 10001950 dispatches each exact key in order. G 10011200
    // assigns the quoted string; only the final list is split at load.
    std::string_view remaining;
    for (const auto& field : spec) {
        if (field.name == "texture_animation_file_list") {
            const std::string_view value = field.value;
            if (value.size() < 2 || value.front() != '"' || value.find('"', 1) != value.size() - 1)
                throw std::runtime_error("Expected a quoted value: " + field.name);
            remaining = value.substr(1, value.size() - 2);
        } else if (field.name == "texture_animation_frame_delta") {
            delta_ = frame_delta(field.value);
        }
    }
    // G 100d5b29: only commas separate names. Spaces belong to the path;
    // 100d5bd1 skips an empty tail after the last comma.
    while (!remaining.empty()) {
        const auto comma = remaining.find(',');
        const auto name = remaining.substr(0, comma);
        if (name.find_first_not_of(" \t\r\n") == name.npos || name.contains('\0'))
            throw std::runtime_error("Invalid filename in texture_animation_file_list");
        // Bound the number of resources a mod can request from a single list.
        if (files.size() == 65536) throw std::runtime_error("Too many animated textures");
        files.emplace_back(name);
        if (comma == remaining.npos) break;
        remaining.remove_prefix(comma + 1);
    }
}

float TextureSequence::start(std::uint32_t& seed) const {
    // G 1004ca20 draws once per nonempty placement, even for zero delta.
    return files.empty() ? 0.f : float(career_random(seed) % files.size());
}

float TextureSequence::advance(float phase, double cycles) const {
    if (files.empty()) return 0;
    // G 1004cab6: the latched cycle count is a float. Store the sum before testing bounds.
    const float count = float(files.size());
    float next = float(phase + double(float(cycles)) * delta_);
    // G 1004caf4/1004cb1c: correct once and check only the bound just crossed.
    // A small negative overshoot can round up to count in the float store.
    if (next < 0) {
        next += count;
        return next < 0 ? 0 : next;
    }
    if (next >= count) next -= count;
    return next < count ? next : 0;
}

float TextureSequence::phase_at(float initial, double ticks) const {
    if (files.empty()) return 0;
    const double count = double(files.size());
    const double phase = std::fmod(initial + ticks * delta_, count);
    // As in advance(), a reverse correction can round to count. Keep that
    // endpoint for index() rather than treating it as a forward wrap.
    if (phase < 0) return float(phase + count);
    const float sample = float(phase);
    return sample < count ? sample : 0;
}

std::size_t TextureSequence::index(float phase) const {
    if (!(phase >= 0 && phase <= float(files.size()))) return 0;
    // G 1004cb47: FISTP(phase - .5f), nearest-even. BoarderZ 462364
    // sets precision only. Exact odd integers tie down; zero ties to zero.
    auto frame = std::size_t(phase);
    if (phase == float(frame) && (frame & 1)) --frame;
    // At a rounded-up reverse wrap an odd count ties to the last frame.
    // For an even count the original would index past the end.
    return frame < files.size() ? frame : 0;
}
} // namespace boarder

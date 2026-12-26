#include "texture_sequence.hpp"
#include "career.hpp"

#include <cmath>
#include <stdexcept>
#include <string_view>

namespace boarder {
TextureSequence::TextureSequence(const Settings& spec)
    : delta_(number(spec, "texture_animation_frame_delta", 0)) {
    const auto list = text(spec, "texture_animation_file_list", "");
    std::string_view remaining(list);
    // G 100d5bd1 only appends a nonempty tail after the last comma.
    while (!remaining.empty()) {
        const auto comma = remaining.find(',');
        auto name = remaining.substr(0, comma);
        constexpr std::string_view space = " \t\r\n";
        const auto first = name.find_first_not_of(space);
        if (first == name.npos || name.find('\0') != name.npos || name.find('"') != name.npos)
            throw std::runtime_error("Invalid filename in texture_animation_file_list");
        // Bound the number of resources a mod can request from a single list.
        if (files.size() == 65536) throw std::runtime_error("Too many animated textures");
        files.emplace_back(name.substr(first, name.find_last_not_of(space) - first + 1));
        if (comma == remaining.npos) break;
        remaining.remove_prefix(comma + 1);
    }
}

float TextureSequence::start(std::uint32_t& seed) const {
    // G 1004ca20 draws once per nonempty placement, even for zero delta.
    return files.empty() ? 0.f : float(career_random(seed) % files.size());
}

float TextureSequence::advance(float phase, double ticks) const {
    if (files.empty()) return 0;
    // G 1004cab6: elapsed ticks are a float. Store the sum before testing bounds.
    const float count = float(files.size());
    float next = float(phase + double(float(ticks)) * delta_);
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
    double phase = std::fmod(initial + ticks * delta_, count);
    if (phase < 0) phase += count;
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

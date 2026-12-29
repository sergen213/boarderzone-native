#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <glm/vec3.hpp>

namespace boarder {

// The cloud carries two noise coordinates in course metres (+Y down).
// Three side-by-side RGBA8 panels store (Ax, Ay), (Az, Bx), (By, Bz).
// Decode the signed offsets before interpolation in scene.frag: filtering
// the separate bytes at texture precision loses motion at byte boundaries.
inline void pack_powder_stretch(std::span<std::uint8_t> sheet, unsigned width,
                                std::size_t cell, glm::vec3 a, glm::vec3 b) {
    auto* pixel = sheet.data() + 4 * (cell + 2 * width * (cell / width));
    const auto store = [](std::uint8_t* target, float displacement) {
        const float scaled = std::clamp(displacement * 4096.f, -32768.f, 32767.f);
        // Add the half in double so the float just below a tie does not
        // round to an integer before truncation. The signed half breaks ties away from zero.
        const auto value = static_cast<unsigned>(32768 + static_cast<int>(
            double(scaled) + std::copysign(.5, double(scaled))));
        target[0] = static_cast<std::uint8_t>(value);
        target[1] = static_cast<std::uint8_t>(value >> 8);
    };
    store(pixel, a.x);
    store(pixel + 2, a.y);
    store(pixel + 4 * width, a.z);
    store(pixel + 4 * width + 2, b.x);
    store(pixel + 8 * width, b.y);
    store(pixel + 8 * width + 2, b.z);
}

} // namespace boarder

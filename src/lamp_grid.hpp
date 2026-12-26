#pragma once

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace boarder {
// Candidate lists retain placement order. The exact 3D range test belongs
// to the receiver: model sphere, ground sample or airborne particle.
class LampGrid {
public:
    struct Lamp { float x, z, range; };
    LampGrid() = default;
    explicit LampGrid(std::span<const Lamp> lamps);
    std::span<const std::uint32_t> at(float x, float z) const;

private:
    struct Row {
        float left = std::numeric_limits<float>::max(), right = std::numeric_limits<float>::lowest();
        unsigned first = 0, count = 0;
    };
    float front_ = 0, back_ = 0;
    std::vector<Row> rows_;
    std::vector<std::uint32_t> offsets_, indices_;
};
} // namespace boarder

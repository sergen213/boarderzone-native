#pragma once

#include "surface.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <cmath>

namespace boarder {
// G 100b1430, 100b15b0, 100b3750. The current row is the higher-Z
// edge. Mixed runs retain their pair, even when the previous row differs.
struct GroundPair {
    unsigned base, overlay;

    static GroundPair choose(MaterialBlend current, MaterialBlend next,
                             MaterialBlend previous, MaterialBlend previous_next) {
        // Only a zero secondary weight marks a solid sample. A 0/255 sample
        // still supplies its ordered pair; an unused secondary ID may be invalid.
        const unsigned base = current.first;
        if (current.second_weight) return {base, current.second};
        const auto partner = [base](MaterialBlend sample) {
            if (!sample.second_weight) return base;
            if (sample.first == base) return sample.second;
            if (sample.second == base) return sample.first;
            return sample.second_weight >= 128 ? sample.second : sample.first;
        };
        // G 100b1690..177c: a mixed right corner blocks the diagonal even
        // if both IDs equal the base. In that case try the previous left.
        const unsigned overlay = partner(next.second_weight ? next : previous_next);
        return {base, overlay == base ? partner(previous) : overlay};
    }

    // G 100b3020. If only the overlay occurs at the corner, don't invent
    // coverage for the other material. The solid path copies RGB unchanged.
    std::array<unsigned, 2> weights(MaterialBlend sample) const {
        if (base == overlay) return {256, 0};
        if (sample.first == base) return {sample.first_weight, 255 - sample.first_weight};
        if (sample.second == base) return {sample.second_weight, 255 - sample.second_weight};
        if (sample.first == overlay) return {0, sample.first_weight};
        if (sample.second == overlay) return {0, sample.second_weight};
        return {0, 0};
    }
};

// G 100b31bd, 100b33e1: multiply the packed, prelit channels before
// interpolation. Even a saturated corner of a mixed strip divides by 256.
inline std::uint32_t ground_tint(std::uint32_t color, unsigned weight) {
    const auto rb = ((color & 0xff00ffu) * weight >> 8) & 0xff00ffu;
    const auto green = ((color & 0xff00u) * weight >> 8) & 0xff00u;
    return 0xff000000u | rb | green;
}

// G 100b5db0: the world counter is a word. Fractional DAT samples
// between two updates must not depend on how often the frame was drawn.
inline glm::vec2 ground_scroll(glm::vec2 velocity, double ticks) {
    const float seconds = float(std::fmod(std::floor(ticks), 65536.)) * .01f;
    return {std::fmod(velocity.x * seconds, 1.f), std::fmod(velocity.y * seconds, 1.f)};
}

struct GroundDetail {
    float middle = 0, far = 0;
    unsigned quality = 4;

    unsigned levels() const { return quality == 4 ? 1u : 3u; }

    // G 100b41b3, 100b56f5. The leading underscores in these keys matter.
    static GroundDetail read(const Settings& mesh, unsigned quality) {
        if (quality == 4) return {};
        const float distances[]{number(mesh, "_distance_1__", 20), number(mesh, "_distance_2__", 40),
                                number(mesh, "_distance_3__", 60), number(mesh, "_distance_4__", 90),
                                number(mesh, "_distance_5__", 110)};
        return {distances[quality - 1], distances[quality + 1], quality};
    }
};
} // namespace boarder

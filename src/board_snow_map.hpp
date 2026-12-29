#pragma once

#include <array>
#include <glm/vec2.hpp>

namespace boarder {
struct BoardCoatingTick;

struct BoardSnowMap {
    static constexpr unsigned width = 12, height = 64;
    static constexpr float max_amount = 2.6f;

    // Board-local +X across, +Z along, with samples at cell centres.
    // .x is deck, .y is sole. Step owns updates so the cached peak stays in sync.
    std::array<glm::vec2, width * height> cells{};
    float amount() const { return peak_; }
    void step(const BoardCoatingTick& tick, bool landing);

private:
    friend class BoardCoating;
    using ContactSamples = std::array<float, 9>; // 3 rows along Z, each across X
    void step(const BoardCoatingTick& tick, bool landing, const ContactSamples* contact);
    float peak_ = 0.f;
};
} // namespace boarder

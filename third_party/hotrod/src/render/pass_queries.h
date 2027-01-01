#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace hr::render {

enum class GpuPass : std::uint8_t { shadow, scene, sprites, compute };

// One per in-flight frame. Slots 0 and 1 are always the whole-frame pair.
// Scene, canvas and compute changes may flush each pass more than once. If a
// frame exhausts the pool, retain the total but never publish partial pass sums.
class PassQueries {
    static constexpr unsigned capacity = 16;
    std::array<GpuPass, capacity> passes_{};
    unsigned count_ = 0;
    bool overflow_ = false;

public:
    static constexpr unsigned maxQueries = 2 + 2 * capacity;

    void reset() { count_ = 0; overflow_ = false; }
    unsigned queryCount() const { return 2 + 2 * count_; }

    unsigned reserve(GpuPass pass) {
        if (count_ == capacity) {
            overflow_ = true;
            return 0;
        }
        const auto first = queryCount();
        passes_[count_++] = pass;
        return first;
    }

    std::array<double, 4> durations(std::span<const std::uint64_t> stamps, double msPerTick) const {
        constexpr std::array<double, 4> missing{-1, -1, -1, -1};
        if (overflow_ || stamps.size() < queryCount() || stamps[1] < stamps[0]) return missing;
        std::array<double, 4> sums{};
        for (unsigned i = 0; i < count_; ++i) {
            const auto begin = stamps[2 + 2 * i], end = stamps[3 + 2 * i];
            if (begin < stamps[0] || end < begin || end > stamps[1]) return missing;
            sums[static_cast<unsigned>(passes_[i])] += double(end - begin) * msPerTick;
        }
        return sums;
    }
};

} // namespace hr::render

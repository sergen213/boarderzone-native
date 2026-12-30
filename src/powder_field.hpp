#pragma once

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace boarder {
struct SnowStroke {
    glm::vec2 from, to; // World XZ, in metres.
    float half_width; // Metres.
    float pressure, edge, impact; // Edge [-1,1] loads (-dz,dx); others [0,1].
    double tick; // Absolute 100 Hz game time.
    // Projected centre-to-nose spines, excluding the rounded ends. Edge
    // follows the spine, or the path for a line stroke (both axes zero).
    glm::vec2 from_axis{0}, to_axis{0};
};

// Wobble FX's dimensionless deposition amount per second at normal time.
float powder_refill_rate(float wind, float snowfall);

class PowderField {
public:
    static constexpr unsigned size = 256;
    static constexpr float extent = 16.f;
    static constexpr double max_age_ticks = 12000.0;

    PowderField();
    // Start a tile at the presentation tick; queue contacts through that tick.
    // Different rider streams may interleave; equal-tick contacts keep input order.
    void clear(glm::vec2 low, double tick, float wind, float snowfall);
    void press(const SnowStroke& stroke);
    // RGBA8: height [-.20, +.20] m with 128 neutral, packed snow,
    // loose snow, disturbance. Rows advance from low toward positive world Z.
    std::span<const std::uint8_t> pixels();
    // Texel footprint and count of visible effects at the last pixels() call.
    glm::vec4 bounds() const { return bounds_; }
    unsigned active() const { return active_; }

private:
    struct Snow { float rise = 0, pack = 0, loose = 0; };
    struct Contact {
        double tick = 0;
        Snow snow;
        float coarse = 0, grains = 0;
        bool used = false;
    };
    struct Sample { Snow snow; float settle = 0, bury = 0, gain = 0; };
    struct Blade { glm::vec2 center, forward; float reach; };

    void clear_pixels();
    void discard_raster();
    void rasterize(const SnowStroke& stroke);
    void sweep_board(const SnowStroke& stroke, float travel);
    Contact& touch(std::uint16_t cell);
    void displace(std::uint16_t cell, double tick, float floor, float pushed);
    Snow aged(Snow snow, float seconds, std::uint16_t cell) const;
    float shelter(std::uint16_t cell, float rise) const;
    void slump();
    void spread_refill();

    std::vector<Blade> blades_;
    std::vector<SnowStroke> strokes_;
    // Normally contacts_ covers this many strokes in the current queue.
    // After clear() on the same tile, they cover previous_strokes_ until the
    // new collection can be compared with that sequence.
    std::optional<std::size_t> rasterized_ = 0;
    std::vector<SnowStroke> previous_strokes_;
    std::vector<Contact> contacts_;
    std::vector<Sample> samples_;
    std::vector<std::uint16_t> touched_;
    std::array<std::uint8_t, size * size * 4> rgba_{};
    glm::vec2 low_{0};
    glm::vec4 bounds_{0};
    std::uint32_t world_x_ = 0, world_z_ = 0;
    unsigned active_ = 0;
    double tick_ = 0;
    float rate_ = .0014f, wind_ = 1.f;
    bool dirty_ = false, sorted_ = true;
};
} // namespace boarder

#pragma once

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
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

// A capsule lying or sliding in the snow: its axis from a to b, projected on
// world XZ, at the start and at the end of a tick (or of a merged run of ticks).
struct BodyStroke {
    glm::vec2 from_a, from_b, to_a, to_b; // Metres.
    float half_width; // Metres, where the capsule crosses the surface.
    float depth; // Metres below the surface at the deepest point; the field holds .20.
    float impact; // Metres per second into the snow on first touch, else 0.
    double tick; // Absolute 100 Hz game time.
    // Equal for one part of one rider throughout, different between them: the
    // field merges a stream's small steps.
    std::uint32_t stream;
};

// Wobble FX's dimensionless deposition amount per second at normal time.
float powder_refill_rate(float wind, float snowfall);

class PowderField {
public:
    static constexpr unsigned size = 256;
    static constexpr float extent = 16.f;
    static constexpr double max_age_ticks = 12000.0;

    using Stroke = std::variant<SnowStroke, BodyStroke>;

    PowderField();
    // Start a tile at the presentation tick; queue contacts through that tick.
    // Different rider streams may interleave; equal-tick contacts keep input order.
    void clear(glm::vec2 low, double tick, float wind, float snowfall);
    void press(const SnowStroke& stroke);
    // Interleaves with board strokes by tick; equal ticks keep input order.
    void press(const BodyStroke& stroke);
    // While a list is given, press() only notes the strokes down in it, for
    // replay() to press into this and other fields later.
    void note(std::vector<Stroke>* list) { noted_ = list; }
    void replay(std::span<const Stroke> strokes);
    // Bring the cells up to date with the queued contacts. pixels() does this
    // itself; a field prepared ahead of its window needs only this part.
    void rasterize_queued();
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
        // Terrain noise of this cell and the values it fixes for good.
        float coarse = 0, rough = 0, ragged = 0;
        // Upwind shelter of the stored surface, kept until a stroke lands near.
        float lee = unsheltered;
        bool used = false;
        // Bed or fresh rim of a body, which leaves it at repose already.
        bool lain = false;
    };
    struct Blade { glm::vec2 center, forward; float reach; };
    static constexpr float unsheltered = -1; // Not yet searched.
    // Where a body stream was last pressed, and where it has got to since.
    struct Run {
        std::uint32_t stream;
        glm::vec2 a, b, seen_a, seen_b;
        float depth;
        double tick, seen_tick;
    };

    static double tick_of(const Stroke& stroke) {
        return std::visit([](const auto& queued) { return queued.tick; }, stroke);
    }
    static bool same_stroke(const Stroke& a, const Stroke& b);
    void queue(const Stroke& stroke);
    void clear_pixels();
    void discard_raster();
    void rasterize(const SnowStroke& stroke);
    void rasterize(const BodyStroke& sweep);
    // The sweep a body stroke adds to the queue, if its stream is due one.
    std::optional<BodyStroke> merged(const BodyStroke& stroke);
    void sweep_board(const SnowStroke& stroke, float travel);
    Contact& touch(std::uint16_t cell);
    void displace(std::uint16_t cell, double tick, float floor, float pushed, bool body);
    Snow aged(Snow snow, float seconds, std::uint16_t cell, float* lee) const;
    float shelter(std::uint16_t cell, float rise) const;
    void forget_shelter(int x0, int x1, int z0, int z1);
    void age_surface();
    void slump();

    std::vector<Stroke>* noted_ = nullptr;
    std::vector<Blade> blades_;
    std::vector<Run> runs_; // Body streams since clear().
    std::size_t next_run_ = 0; // The run expected to match the next body stroke.
    std::vector<Stroke> strokes_;
    // Normally contacts_ covers this many strokes in the current queue.
    // After clear() on the same tile, they cover previous_strokes_ until the
    // new collection can be compared with that sequence.
    std::optional<std::size_t> rasterized_ = 0;
    std::vector<Stroke> previous_strokes_;
    std::vector<Contact> contacts_;
    // The aged surface of one pixels() call, one grid per value. Heights have
    // a NaN rim, so that no neighbour needs a bounds test: NaN also marks
    // untouched cells and never compares as a slope. The others are 0 there.
    std::vector<float> rise_, pack_, loose_, settle_, bury_, gain_;
    // Slump pairs found, by position in touched_, so that the transfers can
    // walk the marked cells alone and still add up in that order.
    std::vector<std::uint16_t> slot_; // Position in touched_, per rise_ entry.
    std::vector<std::uint8_t> steep_; // Directions, per position.
    std::vector<std::uint64_t> marked_; // Positions with directions, one bit each.
    // Columns of the touched cells of each row, which the slope search covers.
    std::array<std::uint16_t, size> row_first_{}, row_end_{};
    std::vector<std::uint16_t> touched_, slid_; // slid_: ends of this sweep's transfers.
    // Cells the slump leaves alone and, while it runs, their heights.
    std::vector<std::pair<std::uint16_t, float>> lain_;
    std::array<std::uint8_t, size * size * 4> rgba_{};
    glm::vec2 low_{0};
    glm::vec4 bounds_{0};
    std::uint32_t world_x_ = 0, world_z_ = 0;
    unsigned active_ = 0;
    double tick_ = 0;
    float rate_ = .0014f, wind_ = 1.f;
    mutable float decayed_ = 0, decay_ = 1; // Last exp(-.55 amount) of a rim.
    bool dirty_ = false, sorted_ = true;
};
} // namespace boarder

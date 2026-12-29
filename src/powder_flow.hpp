#pragma once

#include "powder_plume.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace boarder {

struct HeightField;
class PowderWorkers;

// Half-open row interval in a flattened volume. All other rows are neutral.
struct PowderRows {
    unsigned begin = 0, end = 0;
};

// Visual replay of the snowboard's powder deposits. Ticks are supplied in order
// (including quiet ticks); reset before replaying a backwards seek.
template<bool Desktop>
class PowderFlowGrid {
public:
    static constexpr int width = Desktop ? 120 : 64;
    static constexpr int height = Desktop ? 51 : 26;
    static constexpr int depth = width;
    static constexpr float cell = Desktop ? .055f : .10f;

    void reset();
    // Discard the solved volume, but keep the input window for a later refold.
    void release();
    void push(unsigned tick, std::span<const PowderPlume::Deposit> deposits);
    bool active() const; // Recent inputs; valid before solving for frustum culling.
    bool solve(float wind, glm::vec3 toward_sun, const HeightField* terrain = nullptr);
    glm::vec3 low() const { return glm::vec3(corner_) / cells_per_metre; }
    // Exact occupied density texels in local cells, without a filtering halo.
    // The end is exclusive; both bounds are zero when pixels() is empty.
    glm::ivec3 visible_begin() const;
    glm::ivec3 visible_end() const;
    // When solved and nonempty: RGBA8, sqrt(density / 4) and linear direct/sky
    // transmissions, followed by a zero byte. x is the column; y + height * z is the row.
    std::span<const std::uint8_t> pixels() const;
    // Two advected noise offsets in a three-panel RGBA8 sheet (powder_stretch.hpp).
    std::span<const std::uint8_t> stretch() const;
    PowderRows density_rows() const;
    PowderRows stretch_rows() const;
    unsigned stretch_ticks() const; // Inclusive age of the current wake in 100 Hz ticks.

private:
    static constexpr float cells_per_metre = 1.f / cell;
    static constexpr unsigned ticks_per_batch = 5, batch_count = 25;
    static constexpr unsigned pushes_per_batch = 64;
    static constexpr int row = width + 2, slice = row * (height + 2);
    static constexpr int padded_cells = slice * (depth + 2);
    static constexpr int padded_columns = row * (depth + 2);
    template<class T> using Grid = std::array<T, padded_cells>;

    struct Source {
        PowderPlume::Deposit deposit;
        float mass, tick; // Gaussian volume (up to a constant) and tick offset in the batch.
        unsigned kicks;
        glm::vec3 motion;
        void update_motion();
        float age(unsigned ticks) const;
        glm::vec3 position(unsigned ticks) const;
    };
    struct Batch {
        unsigned ordinal = 0, count = 0, anchor_mask = 0;
        std::array<Source, pushes_per_batch> sources;
        std::array<std::uint8_t, pushes_per_batch> order;
        std::array<glm::vec3, ticks_per_batch> anchors;
    };
    struct Bounds {
        glm::ivec3 from{width, height, depth}, to{0}; // Half open.
        static Bounds around(glm::vec3 p, float radius);
        bool empty() const;
        void include(Bounds other);
        Bounds intersect(Bounds other) const;
        PowderRows rows() const {
            return {unsigned(from.y + height * from.z), unsigned(to.y + height * (to.z - 1))};
        }
        template<class F> void each(F f) const;
        template<class F> void each_air(const std::array<std::uint8_t, padded_columns>& air_end, F f) const;
    };
    static_assert(width <= UINT8_MAX && height <= UINT8_MAX && depth <= UINT8_MAX);
    struct AirRun {
        std::uint8_t begin_x, end_x, y, z;
    };
    // State after all whole batches before next. A partial step writes only
    // the other side of the ping-pong fields, so this state stays available.
    struct Prefix {
        glm::ivec3 corner, from, to;
        unsigned begin, next, buffer;
        bool valid = false;
    };
    struct StretchFields {
        std::array<Grid<glm::vec3>, 2> offsets[2]; // Same ping-pong index as density.
        unsigned valid_channels[2];
        std::array<std::uint8_t, 3 * width * height * depth * 4> sheet;
    };

    // The full grids and atlases are needed only when a visible volume is solved.
    struct Storage {
        Storage();

        Bounds window, lit;
        std::array<Bounds, 2> light_projections;
        std::array<std::uint8_t, padded_columns> air_end;
        std::array<float, padded_columns> floor;
        std::array<glm::vec3, padded_columns> floor_normal;
        // In the worst case, one-cell runs alternate with solid cells in a row.
        std::array<AirRun, ((width + 1) / 2) * height * depth> air_runs;
        unsigned air_run_count = 0, air_cells = 0;
        Grid<std::uint8_t> wall_faces;
        Grid<glm::vec3> wind[2], carried, swirl;
        Grid<float> spin, pressure[2], relaxed, density[2], forward;
        std::array<std::uint8_t, width * height * depth * 4> pixels;
        StretchFields stretch;
    };

    void recenter();
    glm::vec3 cell_position(glm::vec3 world) const;
    bool prepare_floor(Bounds& bounds, const HeightField* terrain, bool compare);
    void clear_window();
    template<class F> void each_air(unsigned first, unsigned end, F f) const;
    template<class F> void each_air(PowderWorkers* workers, F f) const;
    void integrate(const Batch& batch, unsigned ordinal, unsigned ticks, float wind, bool seeded,
                   const std::array<unsigned, 2>& latest_turn, PowderWorkers* workers);
    void advect_stretch(unsigned ordinal, unsigned ticks, const std::array<unsigned, 2>& latest_turn, PowderWorkers* workers);
    void pack_stretch(PowderWorkers* workers);
    void light(glm::vec3 toward_sun, bool new_density, PowderWorkers* workers);
    static constexpr int index(int x, int y, int z) { return x + 1 + row * (y + 1) + slice * (z + 1); }
    static constexpr int column(int x, int z) { return x + 1 + row * (z + 1); }
    struct SamplePoint {
        explicit SamplePoint(glm::vec3 p);
        int i, x, y, z;
        glm::vec3 f;
        template<class T, class F> T read(const Grid<T>& field, F inspect) const;
        template<class T> T read(const Grid<T>& field) const;
    };

    std::array<Batch, batch_count> history_;
    unsigned tick_ = 0, first_emission_ = 0, last_emission_ = 0;
    bool has_emission_ = false, dirty_ = true, visible_ = false;
    glm::ivec3 corner_{0}; // Integer world-cell origin; only low() converts it to metres.
    float solved_wind_ = 0.f;
    glm::vec3 solved_sun_{};
    const HeightField* solved_terrain_ = nullptr;
    Prefix prefix_;
    unsigned dust_ = 0;
    std::unique_ptr<Storage> storage_;
};

using PowderFlow = PowderFlowGrid<false>;
using DesktopPowderFlow = PowderFlowGrid<true>;

extern template class PowderFlowGrid<false>;
extern template class PowderFlowGrid<true>;

} // namespace boarder

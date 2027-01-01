#pragma once

#include "powder_plume.hpp"
#include "rider_body.hpp"
#include "render/renderer.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace boarder {

struct HeightField;

// Half-open row interval in a flattened volume.
struct PowderRows {
    unsigned begin = 0, end = 0;
};

// What a solve rewrote: relighting changes the density atlas only.
enum class PowderUpdate { none, relit, advanced };

// Half-open cells of a volume. Empty when any axis is.
struct PowderCells {
    glm::ivec3 from{0}, to{0};
    bool empty() const { return glm::any(glm::greaterThanEqual(from, to)); }
};

// Visual replay of the snowboard's powder deposits, with the rider's body as a
// moving solid in the air. The CPU keeps the deposits, the body's sweep, the box
// and the bounds of the dust; the fields live on the GPU
// (kernels/powder_step.comp and powder_show.comp).
//
// Deposits arrive in tick order, quiet ticks included; reset before replaying a
// backwards seek. The fields after all whole 5-tick batches persist, and
// advance() runs each batch once, drawn or not. The unfinished batch is solved
// from them into the other side of the ping-pong and never fed back, so a
// picture depends only on the ticks.
template<bool Desktop>
class PowderFlowGrid {
public:
    static constexpr int width = Desktop ? 120 : 64;
    static constexpr int height = Desktop ? 51 : 26;
    static constexpr int depth = width;
    static constexpr float cell = Desktop ? .055f : .10f;
    // RGBA8 texels of dust-free, fully lit air and of unmoved noise.
    static constexpr std::uint32_t clear_density = 0x00ffff00u, clear_stretch = 0x80008000u;

    PowderFlowGrid();
    ~PowderFlowGrid(); // The renderer of the last solve() must still be alive.
    PowderFlowGrid(const PowderFlowGrid&) = delete;
    PowderFlowGrid& operator=(const PowderFlowGrid&) = delete;

    void reset();
    // Create the GPU buffers and build the kernels ahead of the first step.
    void allocate(hr::render::Compute& compute);
    // Free the GPU buffers; the next advance rebuilds from the retained deposits.
    void release();
    // The rider's capsules of this tick; null while there is no body.
    void push(unsigned tick, std::span<const PowderPlume::Deposit> deposits, const RiderBodyTick* body = nullptr);
    // Dust may still hang: the last emission is under 9 s old (flow.mjs `quiet`).
    bool active() const;
    // Run the whole batches completed since the last call into the persisted
    // fields, over this course. Call before beginFrame, every frame, seen or not.
    // Live play passes a limit and goes on in later calls; until then the newest
    // solved batch is what gets drawn. Recordings, seeks and captures pass none.
    // The terrain's heights must not change while the same HeightField is passed.
    void advance(hr::render::Compute& compute, float wind, const HeightField* terrain = nullptr,
                 unsigned batches = ~0u);
    // Box and dust bounds of the drawn tick, after advance(). False when nothing
    // can be airborne.
    bool place();
    glm::vec3 low() const { return glm::vec3(behind_ ? state_.window.corner : corner_) / cells_per_metre; }
    // Cells the placed tick's dust can be in, end exclusive. Both zero before
    // place() and when nothing can be airborne.
    glm::ivec3 visible_begin() const;
    glm::ivec3 visible_end() const;
    unsigned stretch_ticks() const; // Inclusive age of the current wake at the drawn tick, in 100 Hz ticks.

    // Finish the drawn tick's unfinished batch and light it; only relights when
    // just the sun changed. Call after place() returned true, before beginFrame.
    PowderUpdate solve(glm::vec3 toward_sun);
    // After solve(): the RGBA8 atlas, x the column and y + height * z the row,
    // holding sqrt(density / 4), sun and sky transmission and zero. Rows outside
    // density_rows() are clear_density.
    hr::render::BufferHandle density_atlas() const { return buffers_.atlas; }
    PowderRows density_rows() const;
    // After solve(): two advected noise offsets in a three-panel RGBA8 sheet,
    // packed on first request. Rows outside stretch_rows() are clear_stretch.
    hr::render::BufferHandle stretch_atlas();
    PowderRows stretch_rows() const;
    std::uint64_t steps() const { return steps_; } // Solver steps run so far.

private:
    static constexpr float cells_per_metre = 1.f / cell;
    static constexpr unsigned ticks_per_batch = 5;
    static constexpr unsigned lifetime_ticks = 900;
    static constexpr unsigned lifetime_batches = lifetime_ticks / ticks_per_batch;
    static constexpr unsigned pushes_per_batch = 64;
    static constexpr int columns_count = (width + 2) * (depth + 2);
    // Cubes of 8^3 cells: where a light sample can find dust (powder_show.comp)
    // and which sources reach a cell (powder_step.comp).
    static constexpr int bricks = (width + 7) / 8 * ((height + 7) / 8) * ((depth + 7) / 8);
    static constexpr int column(int x, int z) { return x + 1 + (width + 2) * (z + 1); }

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
        unsigned ordinal = ~0u, count = 0, anchor_mask = 0;
        int restart = -1; // Tick in the batch at which a new wake centres the box.
        glm::ivec3 base{0}, corner{0}; // Box before and after this batch's anchors.
        glm::dvec3 reach_low{0.}, reach_high{0.}; // World cells its dust starts in.
        std::array<Source, pushes_per_batch> sources;
        std::array<std::uint8_t, pushes_per_batch> order; // Thickest first.
        std::array<glm::vec3, ticks_per_batch> anchors;
        // The body at the start and, so far, the end of the batch, with the
        // times of the two poses in ticks. A cut or a respawn starts over.
        bool body = false;
        unsigned body_since = 0, body_until = 0;
        BodyCapsules body_from{}, body_to{};
    };
    // powder_step.comp's body buffer.
    struct BodyRecords {
        struct Capsule {
            glm::vec4 from_a, from_b, to_a, to_b, speed_a, speed_b;
        };
        std::array<Capsule, body_parts> capsules;
        std::array<std::uint32_t, bricks> near;
    };
    // Half-open cells of the box at `corner`, integer world cells.
    struct Window {
        glm::ivec3 corner{0}, from{0}, to{0};
        bool empty() const { return glm::any(glm::greaterThanEqual(from, to)); }
        bool operator==(const Window&) const = default;
    };
    struct Buffers {
        std::array<hr::render::BufferHandle, 2> velocity, pressure, stretch; // Ping-pong sides.
        hr::render::BufferHandle carried, swirl, divergence, relaxed, forward, limits, floor, sources, corners, bricks, reached, body;
        hr::render::BufferHandle atlas, sheet;
    };

    const Batch* find(unsigned ordinal) const;
    void open(unsigned ordinal);
    void follow(Batch& batch);
    static void measure(Batch& batch);
    unsigned oldest(unsigned ordinal) const;
    unsigned drawn_tick() const { return behind_ ? state_.next * ticks_per_batch - 1 : tick_; }
    Window dust_bounds(unsigned ordinal, unsigned ticks) const;
    void survey(glm::ivec3 corner);
    void clip_to_ground(Window& window);
    Window volume(unsigned ordinal);
    // Records the batch's swept capsules for the window: the cells they may
    // cover, empty when none is in it.
    PowderCells sweep_body(const Batch& batch, const Window& window);
    void step(unsigned ordinal, unsigned ticks, const Window& window, unsigned side);
    void light(glm::vec3 toward_sun);

    std::vector<Batch> history_;
    unsigned tick_ = 0, newest_ = 0, first_emission_ = 0, last_emission_ = 0, wake_ = 0;
    bool opened_ = false, has_emission_ = false, dirty_ = true, placed_ = false;
    glm::ivec3 corner_{0}; // Integer world-cell origin; only low() converts it to metres.
    float wind_ = 0.f;
    const HeightField* terrain_ = nullptr;
    Window shown_; // Dust bounds of the placed tick.
    glm::vec3 lit_sun_{};

    // Fields after all whole batches before `next`, on side `side`.
    struct State {
        bool valid = false;
        unsigned next = 0, wake = 0, side = 0;
        Window window;
    } state_;
    unsigned shown_side_ = 0;
    bool behind_ = false; // advance() stopped at its limit: the drawn tick is the state's.

    // Ground heights of the box's world columns, moved along with the box.
    std::vector<double> ground_, moved_ground_;
    glm::ivec2 ground_corner_{0};
    std::vector<float> plane_; // Ground in cells below the box's top.
    std::vector<glm::vec4> floor_; // Normal and first solid row, with a halo.
    glm::ivec3 floor_corner_{0}; // Box floor_ describes.
    bool floor_valid_ = false, upload_valid_ = false; // Whether it, and its buffer, are current.

    hr::render::Compute* compute_ = nullptr;
    Buffers buffers_{};
    struct Kernels {
        hr::render::KernelHandle carry, swirl, push, diverge, relax, project, dust;
        hr::render::KernelHandle body, diverge_body, project_body, dust_body;
        hr::render::KernelHandle corners, light, sheet;
    } kernels_{};
    std::vector<float> staging_; // Per-step source records and Gaussian weights.
    std::vector<glm::uvec2> reached_; // Per brick, the sources that reach it.
    BodyRecords body_{};
    PowderCells density_box_, sheet_box_; // Cells of each atlas that are not clear.
    bool sheet_stale_ = true;
    std::uint64_t steps_ = 0;
};

using PowderFlow = PowderFlowGrid<false>;
using DesktopPowderFlow = PowderFlowGrid<true>;

extern template class PowderFlowGrid<false>;
extern template class PowderFlowGrid<true>;

} // namespace boarder

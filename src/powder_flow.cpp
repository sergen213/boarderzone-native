#include "powder_flow.hpp"
#include "ride_surface.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>

namespace boarder {
namespace {
namespace render = hr::render;

// Adapted from dxu/wobble-fx (MIT), 23a6b012, snow/docs/powder/{flow,cloud}.mjs.
// The kernels hold the solver; this file keeps its inputs and orders its passes.
// The native world has positive Y pointing down.
constexpr glm::vec3 breeze{.93f, 0.f, .37f};
constexpr glm::vec3 down{0.f, 1.f, 0.f};
constexpr float fall = .16f, tick_seconds = .01f;
constexpr unsigned stretch_period = 75, second_turn = (stretch_period + 1) / 2;
constexpr float push_reach = 1.6f, dust_reach = 2.f;
constexpr float push_shape = 2.2f, dust_shape = 2.6f;
constexpr float push_strength = .92f;
constexpr float sun_range = 4.f, sky_range = 2.f;
// flow.mjs `solids`: air sees the donor's ball at 94 % of its radius.
constexpr float body_skin = .94f;
// What a moving limb may give the air; riders move far faster, and would blow the cloud apart.
constexpr float wall_speed = 4.f;
constexpr int body_samples = 24; // Along a sweep: 25 m/s over one batch at the thinnest limb.

float cube(float x) { return x * x * x; }

float voxel_reach(float radius, float reach) {
    return radius * reach + .5f; // Include cells whose faces, not just centres, reach the source.
}

// Successive lerps to one velocity multiply the unmoved fraction. This keeps
// coalescing sources for dust from also collapsing their air kicks.
float overlapping_kicks(float weight, unsigned kicks) {
    if (kicks == 1) return weight;
    float unmoved = 1.f;
    for (float rest = 1.f - weight; kicks; kicks >>= 1, rest *= rest)
        if (kicks & 1u) unmoved *= rest;
    return 1.f - unmoved;
}

// Cells with centres in [low, high], clipped to the volume.
PowderCells clipped(glm::vec3 low, glm::vec3 high, glm::ivec3 size) {
    return {glm::ivec3(glm::clamp(glm::ceil(low), glm::vec3(0), glm::vec3(size))),
            glm::ivec3(glm::clamp(glm::floor(high) + 1.f, glm::vec3(0), glm::vec3(size)))};
}

PowderCells merged(PowderCells a, PowderCells b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return {glm::min(a.from, b.from), glm::max(a.to, b.to)};
}

// The kernels' workgroup sizes: rows of cells, pressure tiles, and blocks of rays.
constexpr glm::ivec3 row_group{8, 8, 1}, tile_group{8, 8, 4}, block_group{4};

// In cell coordinates the integration volume is one: this averages the guide's
// Gaussian, preserving world-space mass as pitch changes or a narrow carrier
// crosses a voxel corner.
float* integrate_axis(float* weights, float center, int begin, int end, float scale) {
    const float integral = .5f * std::sqrt(std::numbers::pi_v<float>) / scale;
    float prev = std::erf((begin - .5f - center) * scale);
    for (int i = begin; i < end; ++i) {
        const float next = std::erf((i + .5f - center) * scale);
        *weights++ = (next - prev) * integral;
        prev = next;
    }
    return weights;
}

// powder_step.comp's source record; weight offsets travel in push_from.w and dust_from.w.
struct SourceRecord {
    glm::vec4 at{0.f}, velocity{0.f}, factors{0.f};
    glm::ivec4 push_from{0}, push_to{0}, dust_from{0}, dust_to{0};
};
constexpr std::size_t header_floats = 64 * sizeof(SourceRecord) / sizeof(float);

struct StepConstants {
    glm::ivec4 lo, hi, old_lo, old_hi, shift;
    glm::vec4 time, drift, turns;
};
struct ShowConstants {
    glm::ivec4 lo{0}, hi{0}, sun_lo{0}, sun_hi{0}, sky_lo{0}, sky_hi{0}, from{0};
    glm::vec4 sun{0.f};
};
static_assert(sizeof(SourceRecord) == 112 && sizeof(StepConstants) == 128 && sizeof(ShowConstants) == 128);

template<class Constants>
void run(render::Compute& compute, render::KernelHandle kernel, std::initializer_list<render::BufferHandle> buffers,
         const Constants& constants, glm::ivec3 cells, glm::ivec3 group = row_group) {
    compute.dispatch(kernel, std::span(buffers.begin(), buffers.size()), {},
                     std::as_bytes(std::span(&constants, 1)), glm::uvec3((cells + group - 1) / group));
    compute.barrier();
}
} // namespace

template<bool Desktop>
float PowderFlowGrid<Desktop>::Source::age(unsigned ticks) const {
    return (float(ticks - 1) - tick) * tick_seconds;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::Source::update_motion() {
    // Merged carriers still pull the air repeatedly before the next grid step.
    motion = overlapping_kicks(push_strength, kicks) * deposit.velocity + fall * down;
}

template<bool Desktop>
glm::vec3 PowderFlowGrid<Desktop>::Source::position(unsigned ticks) const {
    return deposit.position + age(ticks) * motion;
}

template<bool Desktop>
PowderFlowGrid<Desktop>::PowderFlowGrid()
    : history_(lifetime_batches), ground_(width * depth, std::numeric_limits<double>::quiet_NaN()),
      moved_ground_(width * depth), plane_(columns_count), floor_(columns_count, glm::vec4(0.f, 0.f, 0.f, height)),
      staging_(header_floats + pushes_per_batch * 2 * (width + height + depth)), reached_(bricks) {}

template<bool Desktop>
PowderFlowGrid<Desktop>::~PowderFlowGrid() { release(); }

template<bool Desktop>
void PowderFlowGrid<Desktop>::reset() {
    for (auto& batch : history_) {
        batch.ordinal = ~0u;
        batch.count = batch.anchor_mask = 0;
        batch.body = false;
    }
    tick_ = newest_ = first_emission_ = last_emission_ = wake_ = 0;
    opened_ = has_emission_ = placed_ = false;
    dirty_ = true;
    state_.valid = behind_ = false;
    corner_ = glm::ivec3(0);
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::release() {
    if (!compute_) return;
    for (const auto* sides : {&buffers_.velocity, &buffers_.pressure, &buffers_.stretch})
        for (const auto buffer : *sides) compute_->destroyBuffer(buffer);
    for (const auto buffer : {buffers_.carried, buffers_.swirl, buffers_.divergence, buffers_.relaxed,
                              buffers_.forward, buffers_.limits, buffers_.floor, buffers_.sources,
                              buffers_.corners, buffers_.bricks, buffers_.reached, buffers_.body, buffers_.atlas,
                              buffers_.sheet})
        compute_->destroyBuffer(buffer);
    buffers_ = {};
    compute_ = nullptr;
    state_.valid = behind_ = upload_valid_ = false;
    dirty_ = sheet_stale_ = true;
    density_box_ = sheet_box_ = {};
}

template<bool Desktop>
auto PowderFlowGrid<Desktop>::find(unsigned ordinal) const -> const Batch* {
    const auto& batch = history_[ordinal % lifetime_batches];
    return batch.ordinal == ordinal ? &batch : nullptr;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::open(unsigned ordinal) {
    if (opened_ && ordinal <= newest_) return;
    unsigned next = opened_ ? newest_ + 1 : ordinal;
    if (ordinal - next >= lifetime_batches) next = ordinal - lifetime_batches + 1;
    for (; next <= ordinal; ++next) {
        auto& batch = history_[next % lifetime_batches];
        batch.ordinal = next;
        batch.count = batch.anchor_mask = 0;
        batch.body = false;
        batch.restart = -1;
        batch.base = batch.corner = corner_;
    }
    newest_ = ordinal;
    opened_ = true;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::follow(Batch& batch) {
    // flow.mjs `center`: move by whole cells, and only as far as keeps the
    // latest contact inside the margins, so the trail behind it stays.
    constexpr glm::ivec3 initial_offset{width / 2, height - int(.5f * cells_per_metre), depth / 2};
    constexpr glm::vec3 margin = glm::vec3(1.1f, .4f, 1.1f) * cells_per_metre;
    constexpr glm::vec3 size{width, height, depth};
    glm::ivec3 corner = batch.base;
    for (unsigned mask = batch.anchor_mask; mask; mask &= mask - 1) {
        const int tick = std::countr_zero(mask);
        const auto& anchor = batch.anchors[tick];
        if (tick == batch.restart) {
            corner = glm::ivec3(glm::floor(anchor)) - initial_offset;
        } else {
            corner = glm::clamp(corner, glm::ivec3(glm::ceil(anchor - (size - margin))),
                                glm::ivec3(glm::floor(anchor - margin)));
        }
    }
    batch.corner = corner_ = corner;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::measure(Batch& batch) {
    batch.reach_low = glm::dvec3(std::numeric_limits<double>::max());
    batch.reach_high = -batch.reach_low;
    for (const auto& source : std::span(batch.sources).first(batch.count)) {
        const auto at = glm::dvec3(source.position(ticks_per_batch)) * double(cells_per_metre);
        const double radius = voxel_reach(source.deposit.radius * cells_per_metre, dust_reach);
        batch.reach_low = glm::min(batch.reach_low, at - radius);
        batch.reach_high = glm::max(batch.reach_high, at + radius);
    }
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::push(unsigned tick, std::span<const PowderPlume::Deposit> deposits,
                                   const RiderBodyTick* body) {
    const unsigned ordinal = tick / ticks_per_batch;
    if (tick != tick_ || !deposits.empty()) {
        dirty_ = true;
        placed_ = false;
    }
    open(ordinal);
    tick_ = tick;
    auto& batch = history_[ordinal % lifetime_batches];
    // A tick's pose is the one at its end; `before` belongs to its start.
    if (body) {
        if (!batch.body || !body->continuous) {
            batch.body_from = body->continuous ? body->before : body->now;
            batch.body_since = body->continuous ? tick : tick + 1;
        }
        batch.body_to = body->now;
        batch.body_until = tick + 1;
    }
    batch.body = body != nullptr;
    if (deposits.empty()) return;

    if (state_.valid && ordinal < state_.next) state_.valid = behind_ = false;
    const PowderPlume::Deposit* anchor = nullptr;
    float anchor_mass = 0.f;
    const unsigned tick_in_batch = tick % ticks_per_batch;
    for (const auto& deposit : deposits) {
        if (deposit.amount <= 0.f || deposit.radius <= 0.f) continue;
        // Peak density alone ranks a tiny carrier above a broad contact splash.
        const float mass = deposit.amount * cube(deposit.radius);
        if (mass > anchor_mass) {
            anchor = &deposit;
            anchor_mass = mass;
        }

        auto entries = std::span(batch.sources).first(batch.count);
        const auto close = std::find_if(entries.begin(), entries.end(), [&](const auto& source) {
            const auto& old = source.deposit;
            const glm::vec3 d = old.position - deposit.position;
            return glm::dot(d, d) < cell * cell * .25f &&
                   std::max(old.radius, deposit.radius) < 1.5f * std::min(old.radius, deposit.radius);
        });
        if (close != entries.end()) {
            // Match the volume, centroid and radial variance of overlapping
            // Gaussians, rather than raising the peak at an averaged radius.
            auto& old = close->deposit;
            close->mass += mass;
            ++close->kicks;
            const float share = mass / close->mass;
            const glm::vec3 d = old.position - deposit.position;
            const float spread = share * (1.f - share) * glm::dot(d, d);
            old.radius = std::sqrt(glm::mix(old.radius * old.radius, deposit.radius * deposit.radius, share) +
                                   (2.f * dust_shape / 3.f) * spread);
            old.position = glm::mix(old.position, deposit.position, share);
            old.velocity = glm::mix(old.velocity, deposit.velocity, share);
            old.out = glm::mix(old.out, deposit.out, share);
            old.amount = close->mass / cube(old.radius);
            close->tick = glm::mix(close->tick, float(tick_in_batch), share);
            close->update_motion();
        } else {
            Source* slot = nullptr;
            if (batch.count < pushes_per_batch) {
                slot = &batch.sources[batch.count++];
            } else {
                const auto weakest = std::min_element(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                    return a.mass < b.mass;
                });
                if (mass > weakest->mass) slot = &*weakest;
            }
            if (slot) {
                *slot = {deposit, mass, float(tick_in_batch), 1, glm::vec3(0)};
                slot->update_motion();
            }
        }
    }
    for (unsigned i = 0; i < batch.count; ++i) batch.order[i] = i;
    std::sort(batch.order.begin(), batch.order.begin() + batch.count, [&](unsigned a, unsigned b) {
        const float first = batch.sources[a].deposit.amount, second = batch.sources[b].deposit.amount;
        return first == second ? a < b : first > second;
    });
    measure(batch);
    if (!anchor) return;
    batch.anchors[tick_in_batch] = anchor->position * cells_per_metre;
    batch.anchor_mask |= 1u << tick_in_batch;
    if (!has_emission_ || tick - last_emission_ >= lifetime_ticks) {
        // The air has been quiet long enough to have cleared: a new wake starts
        // with a fresh box, empty fields and a new noise clock.
        first_emission_ = tick;
        wake_ = ordinal;
        batch.restart = int(tick_in_batch);
    }
    has_emission_ = true;
    last_emission_ = tick;
    follow(batch);
}

template<bool Desktop>
bool PowderFlowGrid<Desktop>::active() const {
    return has_emission_ && tick_ - last_emission_ < lifetime_ticks;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::advance(render::Compute& compute, float wind, const HeightField* terrain,
                                      unsigned batches) {
    allocate(compute);
    if (terrain != terrain_ || std::bit_cast<std::uint32_t>(wind) != std::bit_cast<std::uint32_t>(wind_)) {
        if (terrain != terrain_) {
            std::ranges::fill(ground_, std::numeric_limits<double>::quiet_NaN());
            floor_valid_ = upload_valid_ = false;
        }
        wind_ = wind;
        terrain_ = terrain;
        state_.valid = behind_ = placed_ = false;
        dirty_ = true;
    }
    if (!active()) return;
    const unsigned last = tick_ / ticks_per_batch;
    const unsigned whole_end = (tick_ + 1) / ticks_per_batch;
    // The persisted state continues however long it was not drawn, so the picture
    // does not depend on the frame rate. A reset or seek, or a gap longer than
    // the lifetime, rebuilds from empty air: at most one lifetime of steps.
    const unsigned begin = oldest(last);
    if (!state_.valid || state_.wake != wake_ || state_.next > whole_end || state_.next < begin)
        state_ = {.valid = true, .next = begin, .wake = wake_, .window = {}};
    for (; batches && state_.next < whole_end; --batches, ++state_.next) {
        const Window whole = volume(state_.next);
        step(state_.next, ticks_per_batch, whole, state_.side);
        state_.side ^= 1;
        state_.window = whole;
        dirty_ = true;
        placed_ = false;
    }
    behind_ = state_.next < whole_end;
}

template<bool Desktop>
bool PowderFlowGrid<Desktop>::place() {
    if (!active()) {
        placed_ = false;
        return false;
    }
    if (!placed_) {
        const unsigned tick = drawn_tick();
        shown_ = dust_bounds(tick / ticks_per_batch, tick % ticks_per_batch + 1);
        clip_to_ground(shown_);
        placed_ = true;
    }
    return !shown_.empty();
}

template<bool Desktop>
glm::ivec3 PowderFlowGrid<Desktop>::visible_begin() const {
    return placed_ && !shown_.empty() ? shown_.from : glm::ivec3(0);
}

template<bool Desktop>
glm::ivec3 PowderFlowGrid<Desktop>::visible_end() const {
    return placed_ && !shown_.empty() ? shown_.to : glm::ivec3(0);
}

template<bool Desktop>
unsigned PowderFlowGrid<Desktop>::stretch_ticks() const {
    return has_emission_ ? drawn_tick() - first_emission_ + 1 : 0;
}

// The oldest batch of the current wake within the nine second lifetime: where
// the retained dust starts, and where a rebuild begins. Later pushes carry old
// dust along, so no batch in the lifetime can be skipped by where it started.
template<bool Desktop>
unsigned PowderFlowGrid<Desktop>::oldest(unsigned ordinal) const {
    return std::max(wake_, ordinal >= lifetime_batches - 1 ? ordinal - (lifetime_batches - 1) : 0u);
}

// The cells the dust of the lifetime can be in: what the slices, the lighting
// and the copies cover. Each batch's dust is bounded by its deposits, spread,
// drifted with the wind and sunk with age; measured dust stays well inside.
// The solver itself runs the whole box, as upstream does.
template<bool Desktop>
auto PowderFlowGrid<Desktop>::dust_bounds(unsigned ordinal, unsigned ticks) const -> Window {
    Window result{find(ordinal)->corner, {width, height, depth}, glm::ivec3(0)};
    const auto origin = glm::dvec3(result.corner) + .5;
    for (unsigned n = oldest(ordinal); n <= ordinal; ++n) {
        const auto* batch = find(n);
        if (!batch || !batch->count) continue;
        auto low = batch->reach_low, high = batch->reach_high;
        if (n == ordinal && ticks < ticks_per_batch) {
            low = glm::dvec3(std::numeric_limits<double>::max());
            high = -low;
            for (const auto& source : std::span(batch->sources).first(batch->count)) {
                const auto at = glm::dvec3(source.position(ticks)) * double(cells_per_metre);
                const double radius = voxel_reach(source.deposit.radius * cells_per_metre, dust_reach);
                low = glm::min(low, at - radius);
                high = glm::max(high, at + radius);
            }
        }
        const float age = float((ordinal - n) * ticks_per_batch) * tick_seconds;
        const float spread = (.5f + .5f * std::min(age, 2.f)) * cells_per_metre;
        const glm::vec3 drift = breeze * (wind_ * .8f * age * cells_per_metre);
        const glm::vec3 sink = down * (fall * age * cells_per_metre);
        const auto cells = clipped(glm::vec3(low - origin) - spread + glm::min(drift, 0.f),
                                   glm::vec3(high - origin) + spread + glm::max(drift, 0.f) + sink,
                                   {width, height, depth});
        if (cells.empty()) continue;
        result.from = glm::min(result.from, cells.from);
        result.to = glm::max(result.to, cells.to);
    }
    return result;
}

// Sample the course under the box's columns and their halo. Heights are kept
// per world column, so a moved box only samples the columns that came in.
template<bool Desktop>
void PowderFlowGrid<Desktop>::survey(glm::ivec3 corner) {
    if (floor_valid_ && corner == floor_corner_) return;
    const glm::ivec2 flat{corner.x, corner.z};
    if (flat != ground_corner_) {
        const glm::ivec2 shift = flat - ground_corner_;
        for (int z = 0, i = 0; z < depth; ++z)
            for (int x = 0; x < width; ++x, ++i) {
                const int old_x = x + shift.x, old_z = z + shift.y;
                moved_ground_[i] = old_x >= 0 && old_x < width && old_z >= 0 && old_z < depth
                    ? ground_[old_x + width * old_z] : std::numeric_limits<double>::quiet_NaN();
            }
        ground_.swap(moved_ground_);
        ground_corner_ = flat;
    }

    const auto centre = [](int i) { return (float(i) + .5f) / cells_per_metre; };
    // The halo around the columns stays open (the constructor's height).
    if (terrain_) {
        const RideHeightSampler sampler(*terrain_);
        for (int z = 0; z < depth; ++z) {
            double* const grounds = ground_.data() + width * z;
            std::optional<RideHeightSampler::Rows> rows;
            for (int x = 0; x < width; ++x) {
                double& ground = grounds[x];
                if (std::isnan(ground)) {
                    if (!rows) rows = sampler.prepare_rows(centre(corner.z + z));
                    ground = sampler.height(centre(corner.x + x), *rows);
                }
                const double plane = ground * cells_per_metre - corner.y - .5;
                plane_[column(x, z)] = float(std::clamp(plane, -double(height), 2. * height));
                // Truncating the clamped value floors it, without a libm call per column.
                int end = static_cast<int>(std::clamp(plane, 0., double(height)));
                // A centre represented by the same world float as the
                // ground is solid, even if converting to cells rounded up.
                if (end < height && centre(corner.y + end) < float(ground)) ++end;
                floor_[column(x, z)].w = float(end);
            }
        }
    }
    constexpr int stride = width + 2;
    for (int z = 0; z < depth; ++z) {
        const int first = column(0, z);
        const float* const plane = plane_.data() + first;
        const int north = z > 0 ? -stride : 0, south = z < depth - 1 ? stride : 0;
        const float along = north && south ? .5f : 1.f;
        for (int x = 0; x < width; ++x) {
            glm::vec3 normal = -down;
            float end = float(height);
            if (terrain_) {
                end = floor_[first + x].w;
                if (plane[x] < height) {
                    const int west = x > 0 ? -1 : 0, east = x < width - 1 ? 1 : 0;
                    const float dx = (plane[x + east] - plane[x + west]) * (east - west == 2 ? .5f : 1.f);
                    const float dz = (plane[x + south] - plane[x + north]) * along;
                    normal = glm::normalize(glm::vec3(dx, -1.f, dz));
                }
            }
            floor_[first + x] = glm::vec4(normal, end);
        }
    }
    floor_corner_ = corner;
    floor_valid_ = true;
    upload_valid_ = false;
}

// Cut cells below the deepest floor under them.
template<bool Desktop>
void PowderFlowGrid<Desktop>::clip_to_ground(Window& window) {
    if (window.empty()) return;
    survey(window.corner);
    int deepest = 0;
    for (int z = window.from.z; z < window.to.z; ++z)
        for (int x = window.from.x; x < window.to.x; ++x)
            deepest = std::max(deepest, int(floor_[column(x, z)].w));
    window.to.y = std::min(window.to.y, deepest);
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::allocate(render::Compute& compute) {
    if (compute_) return;
    constexpr std::size_t cells = std::size_t(width) * height * depth;
    const auto buffer = [&](std::size_t bytes, const char* name, std::span<const std::byte> data = {}) {
        const auto handle = compute.createBuffer({.bytes = bytes, .data = data, .debugName = name});
        if (!handle) throw std::runtime_error(std::string("Cannot create the ") + name);
        return handle;
    };
    for (auto& side : buffers_.velocity) side = buffer(cells * sizeof(glm::vec4), "powder wind and dust");
    for (auto& side : buffers_.pressure) side = buffer(cells * sizeof(float), "powder pressure");
    for (auto& side : buffers_.stretch) side = buffer(cells * 2 * sizeof(glm::vec4), "powder noise offsets");
    buffers_.carried = buffer(cells * sizeof(glm::vec4), "powder carried wind");
    buffers_.swirl = buffer(cells * sizeof(glm::vec4), "powder swirl");
    buffers_.divergence = buffer(cells * sizeof(glm::vec2), "powder divergence and walls");
    buffers_.relaxed = buffer(cells * sizeof(float), "powder relaxed pressure");
    buffers_.forward = buffer(cells * sizeof(float), "powder carried dust");
    buffers_.limits = buffer(cells * sizeof(glm::vec4), "powder dust limits");
    buffers_.floor = buffer(columns_count * sizeof(glm::vec4), "powder floor");
    buffers_.sources = buffer(staging_.size() * sizeof(float), "powder sources");
    buffers_.corners = buffer(cells * sizeof(glm::vec4), "powder light samples");
    buffers_.bricks = buffer(bricks * sizeof(std::uint32_t), "powder occupied bricks");
    buffers_.reached = buffer(bricks * sizeof(glm::uvec2), "powder source masks");
    buffers_.body = buffer(sizeof(BodyRecords), "powder body");
    const std::vector<std::uint32_t> clear_atlas(cells, clear_density), clear_sheet(3 * cells, clear_stretch);
    buffers_.atlas = buffer(cells * 4, "powder atlas", std::as_bytes(std::span(clear_atlas)));
    buffers_.sheet = buffer(cells * 12, "powder stretch sheet", std::as_bytes(std::span(clear_sheet)));

    const auto kernel = [&](const char* name) {
        const auto handle = compute.kernel(name);
        if (!handle) throw std::runtime_error(std::string("Cannot build the kernel ") + name);
        return handle;
    };
    kernels_ = {kernel("powder_step:CARRY"),   kernel("powder_step:SWIRL"), kernel("powder_step:PUSH"),
                kernel("powder_step:DIVERGE"), kernel("powder_step:RELAX"), kernel("powder_step:PROJECT"),
                kernel("powder_step:DUST"),    kernel("powder_step:BODY"),    kernel("powder_step:DIVERGE_BODY"),
                kernel("powder_step:PROJECT_BODY"), kernel("powder_step:DUST_BODY"),
                kernel("powder_show:CORNERS"), kernel("powder_show:LIGHT"), kernel("powder_show:SHEET")};
    compute_ = &compute;
    state_.valid = upload_valid_ = false;
}

// The whole box down to the deepest floor, in the box of batch `ordinal`.
template<bool Desktop>
auto PowderFlowGrid<Desktop>::volume(unsigned ordinal) -> Window {
    Window result{find(ordinal)->corner, glm::ivec3(0), {width, height, depth}};
    clip_to_ground(result);
    return result;
}

template<bool Desktop>
PowderCells PowderFlowGrid<Desktop>::sweep_body(const Batch& batch, const Window& window) {
    if (!batch.body) return {};
    constexpr glm::ivec3 size{width, height, depth};
    const float span = float(batch.body_until - batch.body_since) * tick_seconds;
    const auto origin = glm::dvec3(window.corner) + .5;
    const auto cell_of = [&](glm::vec3 point) {
        return glm::vec3(glm::dvec3(point) * double(cells_per_metre) - origin);
    };
    const auto wall = [&](glm::vec3 moved) {
        if (span <= 0.f) return glm::vec4(0.f);
        const glm::vec3 velocity = moved / span;
        const float speed = glm::length(velocity);
        return glm::vec4(speed > wall_speed ? velocity * (wall_speed / speed) : velocity, 0.f);
    };
    body_.near.fill(0);
    PowderCells swept;
    for (unsigned n = 0; n < body_parts; ++n) {
        const auto& from = batch.body_from[n];
        const auto& to = batch.body_to[n];
        const float radius = body_skin * to.radius * cells_per_metre;
        if (radius <= 0.f) continue;
        const glm::vec3 a = cell_of(from.from), b = cell_of(from.to), c = cell_of(to.from), d = cell_of(to.to);
        // Half a cell of soft edge and one more: every cell beside a body cell.
        PowderCells cells = clipped(glm::min(glm::min(a, b), glm::min(c, d)) - (radius + 1.5f),
                                    glm::max(glm::max(a, b), glm::max(c, d)) + (radius + 1.5f), size);
        cells.from = glm::max(cells.from, window.from);
        cells.to = glm::min(cells.to, window.to);
        if (cells.empty()) continue;
        const float moved = std::max(glm::distance(a, c), glm::distance(b, d));
        const int samples = std::clamp(int(std::ceil(moved / radius)), 1, body_samples);
        body_.capsules[n] = {glm::vec4(a, radius), glm::vec4(b, float(samples)), glm::vec4(c, 0.f),
                             glm::vec4(d, 0.f), wall(to.from - from.from), wall(to.to - from.to)};
        for (int z = cells.from.z >> 3; z <= (cells.to.z - 1) >> 3; ++z)
            for (int y = cells.from.y >> 3; y <= (cells.to.y - 1) >> 3; ++y)
                for (int x = cells.from.x >> 3; x <= (cells.to.x - 1) >> 3; ++x)
                    body_.near[x + (width + 7) / 8 * (y + (height + 7) / 8 * z)] |= 1u << n;
        swept = merged(swept, cells);
    }
    return swept;
}

// One step from side `side` (the state) into the other side.
template<bool Desktop>
void PowderFlowGrid<Desktop>::step(unsigned ordinal, unsigned ticks, const Window& window, unsigned side) {
    if (window.empty()) return;
    survey(window.corner);
    if (!upload_valid_) {
        compute_->updateBuffer(buffers_.floor, 0, std::as_bytes(std::span(floor_)));
        compute_->barrier();
        upload_valid_ = true;
    }

    const Batch& batch = *find(ordinal);
    const float dt = ticks * tick_seconds;
    const float gust = std::abs(wind_);
    const float thin_rate = .38f * (1.f + .35f * gust);
    constexpr glm::ivec3 size{width, height, depth};
    float* const weights = staging_.data() + header_floats;
    float* next_weight = weights;
    std::ranges::fill(reached_, glm::uvec2(0));
    for (unsigned n = 0; n < batch.count; ++n) {
        const auto& source = batch.sources[batch.order[n]];
        const auto& push = source.deposit;
        // Convert before subtracting the integer origin, without rounding a large
        // world-space cell index to float and losing the deposit's subcell offset.
        const glm::vec3 at(glm::dvec3(source.position(ticks)) * double(cells_per_metre) -
                           glm::dvec3(window.corner) - .5);
        const float radius = push.radius * cells_per_metre;
        // The common thinning pass covers the whole interval; remove the
        // portion before this source was born, even in a partial interval.
        SourceRecord record{
            .at = glm::vec4(at, 0.f),
            .velocity = glm::vec4(push.velocity, push.out),
            .factors = {push_strength * std::exp(-source.age(ticks) * .35f), float(source.kicks),
                        push.amount * std::exp(source.tick * tick_seconds * thin_rate), 0.f},
        };
        const auto support = [&](float reach, float shape, glm::ivec4& from, glm::ivec4& to) {
            PowderCells cells = clipped(at - voxel_reach(radius, reach), at + voxel_reach(radius, reach), size);
            cells.from = glm::max(cells.from, window.from);
            cells.to = glm::min(cells.to, window.to);
            from = glm::ivec4(cells.from, int(next_weight - weights));
            to = glm::ivec4(cells.to, 0);
            if (cells.empty()) return;
            const float scale = std::sqrt(shape) / radius;
            for (int axis = 0; axis < 3; ++axis)
                next_weight = integrate_axis(next_weight, at[axis], cells.from[axis], cells.to[axis], scale);
        };
        support(push_reach, push_shape, record.push_from, record.push_to);
        support(dust_reach, dust_shape, record.dust_from, record.dust_to);
        // The dust support encloses the push support.
        const PowderCells dust{glm::ivec3(record.dust_from), glm::ivec3(record.dust_to)};
        if (!dust.empty())
            for (int z = dust.from.z >> 3; z <= (dust.to.z - 1) >> 3; ++z)
                for (int y = dust.from.y >> 3; y <= (dust.to.y - 1) >> 3; ++y)
                    for (int x = dust.from.x >> 3; x <= (dust.to.x - 1) >> 3; ++x)
                        reached_[x + (width + 7) / 8 * (y + (height + 7) / 8 * z)][n / 32] |= 1u << (n % 32);
        std::memcpy(staging_.data() + n * sizeof(SourceRecord) / sizeof(float), &record, sizeof(record));
    }
    if (batch.count)
        compute_->updateBuffer(buffers_.sources, 0, std::as_bytes(std::span(staging_.data(), next_weight)));
    compute_->updateBuffer(buffers_.reached, 0, std::as_bytes(std::span(reached_)));
    const PowderCells body = sweep_body(batch, window);
    if (!body.empty())
        compute_->updateBuffer(buffers_.body, 0, std::as_bytes(std::span(&body_, 1)));
    compute_->barrier();

    const Window& old = state_.window;
    const glm::ivec3 shift = window.corner - old.corner;
    // The noise turns restart each offset in turn; history older than the latest
    // restart is dropped, and only the ticks after it move the field.
    const unsigned end = ordinal * ticks_per_batch + (ticks - 1);
    const unsigned age = end >= first_emission_ ? end - first_emission_ + 1 : 0;
    const unsigned before = age - std::min(age, ticks);
    const std::array latest_turn{age - age % stretch_period,
                                 age < second_turn ? 0u : age - (age - second_turn) % stretch_period};
    const auto duration = [&](unsigned turn) { return age > turn ? std::min(ticks, age - turn) * tick_seconds : 0.f; };
    const float move = dt * cells_per_metre; // Wind and fall are in metres per second.
    StepConstants constants{
        .lo = glm::ivec4(window.from, width),
        .hi = glm::ivec4(window.to, height),
        .old_lo = glm::ivec4(old.from - shift, 0),
        .old_hi = glm::ivec4(old.to - shift, 0),
        .shift = glm::ivec4(shift, 0),
        .time = {dt, move, std::exp(-dt * .35f), 1.f - std::exp(-dt * (.4f + .25f * gust))},
        .drift = glm::vec4(breeze * (wind_ * .8f), std::exp(-dt * thin_rate)),
        .turns = {duration(latest_turn[0]), duration(latest_turn[1]),
                  before >= latest_turn[0] ? 1.f : 0.f, before >= latest_turn[1] ? 1.f : 0.f},
    };

    const unsigned next = side ^ 1;
    const auto& b = buffers_;
    const glm::ivec3 cells = window.to - window.from;
    const auto pass = [&](render::KernelHandle kernel, std::initializer_list<render::BufferHandle> buffers) {
        run(*compute_, kernel, buffers, constants, cells);
    };
    pass(kernels_.carry, {b.floor, b.velocity[side], b.carried});
    pass(kernels_.swirl, {b.floor, b.carried, b.swirl});
    pass(kernels_.push, {b.floor, b.velocity[side], b.carried, b.swirl, b.sources, b.velocity[next], b.reached});
    // PUSH read the carried wind last; BODY leaves the walls in its place.
    if (body.empty()) {
        pass(kernels_.diverge, {b.floor, b.velocity[next], b.divergence});
    } else {
        StepConstants swept = constants;
        swept.lo = glm::ivec4(body.from, width);
        swept.hi = glm::ivec4(body.to, height);
        run(*compute_, kernels_.body, {b.floor, b.velocity[next], b.carried, b.body}, swept, body.to - body.from);
        pass(kernels_.diverge_body, {b.floor, b.velocity[next], b.divergence, b.carried, b.body});
    }
    constexpr int pressure_rounds = Desktop ? 18 : 8;
    constexpr int dispatches = pressure_rounds / 2; // Two rounds each.
    auto from = b.pressure[side];
    for (int i = 0; i < dispatches; ++i) {
        constants.old_hi.w = i == 0;
        const auto to = (dispatches - i) % 2 ? b.pressure[next] : b.relaxed;
        run(*compute_, kernels_.relax, {b.floor, from, to, b.divergence}, constants, cells, tile_group);
        from = to;
    }
    if (body.empty()) {
        pass(kernels_.project, {b.floor, b.pressure[next], b.velocity[next], b.velocity[side], b.forward, b.limits});
        pass(kernels_.dust, {b.floor, b.velocity[side], b.velocity[next], b.forward, b.limits, b.sources,
                             b.stretch[side], b.stretch[next], b.reached});
    } else {
        pass(kernels_.project_body, {b.floor, b.pressure[next], b.velocity[next], b.velocity[side], b.forward,
                                     b.limits, b.carried, b.body});
        pass(kernels_.dust_body, {b.floor, b.velocity[side], b.velocity[next], b.forward, b.limits, b.sources,
                                  b.stretch[side], b.stretch[next], b.reached, b.carried, b.body});
    }
    ++steps_;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::light(glm::vec3 toward_sun) {
    constexpr glm::ivec3 size{width, height, depth};
    const float length = glm::length(toward_sun);
    const glm::vec3 sun = length > 0.f ? toward_sun / length : -down;
    // Trilinear support extends a cell beyond the dust bounds. Shade their projection
    // through clear air and solid receiver cells, not only the dust.
    const glm::vec3 low = glm::vec3(shown_.from) - 1.f, high = glm::vec3(shown_.to);
    const auto projected = [&](glm::vec3 way, float range) {
        const glm::vec3 shift = -way * (range * cells_per_metre);
        return clipped(low + glm::min(glm::vec3(0), shift), high + glm::max(glm::vec3(0), shift), size);
    };
    const PowderCells direct = projected(sun, sun_range), sky = projected(-down, sky_range);

    ShowConstants constants{
        .lo = glm::ivec4(shown_.from, width),
        .hi = glm::ivec4(shown_.to, height),
        .sun_lo = glm::ivec4(direct.from, 0),
        .sun_hi = glm::ivec4(direct.to, 0),
        .sky_lo = glm::ivec4(sky.from, 0),
        .sky_hi = glm::ivec4(sky.to, 0),
        .sun = glm::vec4(sun, 0.f),
    };
    // Rays end a cell past the bounds; rounding can reach one cell further.
    const glm::ivec3 from = glm::max(shown_.from - 2, glm::ivec3(0)), to = glm::min(shown_.to + 2, size);
    constants.from = glm::ivec4(from, 0);
    const std::array<std::uint32_t, bricks> empty{};
    compute_->updateBuffer(buffers_.bricks, 0, std::as_bytes(std::span(empty)));
    compute_->barrier();
    run(*compute_, kernels_.corners, {buffers_.velocity[shown_side_], buffers_.corners, buffers_.bricks}, constants,
        to - from, block_group);

    // Also rewrite what the last solve lit, so it becomes clear again.
    const PowderCells lit = merged(merged({shown_.from, shown_.to}, direct), sky);
    const PowderCells written = merged(density_box_, lit);
    density_box_ = lit;
    constants.from = glm::ivec4(written.from, 0);
    run(*compute_, kernels_.light,
        {buffers_.corners, buffers_.velocity[shown_side_], buffers_.atlas, buffers_.bricks}, constants,
        written.to - written.from, block_group);
    lit_sun_ = toward_sun;
}

template<bool Desktop>
PowderUpdate PowderFlowGrid<Desktop>::solve(glm::vec3 toward_sun) {
    if (!dirty_) {
        if (toward_sun == lit_sun_) return PowderUpdate::none;
        light(toward_sun);
        return PowderUpdate::relit;
    }
    const unsigned last = tick_ / ticks_per_batch;
    const unsigned partial = tick_ % ticks_per_batch + 1;
    shown_side_ = state_.side;
    if (!behind_ && partial < ticks_per_batch) {
        step(last, partial, volume(last), state_.side);
        shown_side_ ^= 1;
    }
    dirty_ = false;
    sheet_stale_ = true;
    light(toward_sun);
    return PowderUpdate::advanced;
}

template<bool Desktop>
PowderRows PowderFlowGrid<Desktop>::density_rows() const {
    return {unsigned(height * density_box_.from.z), unsigned(height * density_box_.to.z)};
}

template<bool Desktop>
render::BufferHandle PowderFlowGrid<Desktop>::stretch_atlas() {
    if (!sheet_stale_) return buffers_.sheet;
    const PowderCells dust{shown_.from, shown_.to};
    const PowderCells written = merged(sheet_box_, dust);
    sheet_box_ = dust;
    const ShowConstants constants{
        .lo = glm::ivec4(shown_.from, width),
        .hi = glm::ivec4(shown_.to, height),
        .from = glm::ivec4(written.from, 0),
    };
    run(*compute_, kernels_.sheet, {buffers_.stretch[shown_side_], buffers_.sheet}, constants,
        written.to - written.from, block_group);
    sheet_stale_ = false;
    return buffers_.sheet;
}

template<bool Desktop>
PowderRows PowderFlowGrid<Desktop>::stretch_rows() const {
    return {unsigned(height * sheet_box_.from.z), unsigned(height * sheet_box_.to.z)};
}

template class PowderFlowGrid<false>;
template class PowderFlowGrid<true>;

} // namespace boarder

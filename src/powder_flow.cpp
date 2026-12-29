#include "powder_flow.hpp"
#include "powder_stretch.hpp"
#include "ride_surface.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace boarder {
namespace {
// Adapted from dxu/wobble-fx (MIT), 23a6b012, snow/docs/powder/{flow,cloud}.mjs.
// Stam's semi-Lagrangian flow, Fedkiw/Stam/Jensen curl confinement, and limited
// MacCormack dust transport. The native world has positive Y pointing down.
template<bool Desktop>
constexpr glm::vec3 dimensions{PowderFlowGrid<Desktop>::width, PowderFlowGrid<Desktop>::height,
                               PowderFlowGrid<Desktop>::depth};
constexpr glm::vec3 breeze{.93f, 0.f, .37f};
constexpr glm::vec3 down{0.f, 1.f, 0.f};
constexpr float fall = .16f, tick_seconds = .01f;
constexpr unsigned stretch_period = 75, second_turn = (stretch_period + 1) / 2;
constexpr unsigned wake_gap = 900;
constexpr float push_reach = 1.6f, dust_reach = 2.f;
constexpr float push_shape = 2.2f, dust_shape = 2.6f;
constexpr float push_strength = .92f;
constexpr float max_density = 4.f;
template<bool Desktop>
constexpr int atlas_row_bytes = 4 * PowderFlowGrid<Desktop>::width;
template<bool Desktop>
constexpr auto neutral_stretch_row = [] {
    std::array<std::uint8_t, atlas_row_bytes<Desktop>> row{};
    for (int i = 1; i < atlas_row_bytes<Desktop>; i += 2) row[i] = 128;
    return row;
}();

float cube(float x) { return x * x * x; }

float voxel_reach(float radius, float reach) {
    return radius * reach + .5f; // Include cells whose faces, not just centres, reach the source.
}

template<bool Desktop>
struct VoxelGaussian {
    using Flow = PowderFlowGrid<Desktop>;
    std::array<float, Flow::width> x;
    std::array<float, Flow::height> y;
    std::array<float, Flow::depth> z;

    VoxelGaussian(glm::vec3 at, glm::ivec3 from, glm::ivec3 to, float radius, float shape) {
        const float scale = std::sqrt(shape) / radius;
        const float integral = .5f * std::sqrt(std::numbers::pi_v<float>) / scale;
        // In cell coordinates the integration volume is one: this averages
        // the guide's Gaussian, preserving world-space mass as pitch changes
        // or a narrow carrier crosses a voxel corner.
        const auto weights = [&](auto& axis, float center, int begin, int end) {
            float prev = std::erf((begin - .5f - center) * scale);
            for (int i = begin; i < end; ++i) {
                const float next = std::erf((i + .5f - center) * scale);
                axis[i] = (next - prev) * integral;
                prev = next;
            }
        };
        weights(x, at.x, from.x, to.x);
        weights(y, at.y, from.y, to.y);
        weights(z, at.z, from.z, to.z);
    }

    float at(int i, int j, int k) const { return x[i] * y[j] * z[k]; }
};

float overlapping_kicks(float weight, unsigned kicks) {
    if (kicks == 1) return weight;
    // Successive lerps to one velocity multiply the unmoved fraction. This
    // keeps coalescing sources for dust from also collapsing their air kicks.
    float unmoved = 1.f;
    for (float rest = 1.f - weight; kicks; kicks >>= 1, rest *= rest)
        if (kicks & 1u) unmoved *= rest;
    return 1.f - unmoved;
}

enum Wall : unsigned { below = 1, left = 2, right = 4, back = 8, front = 16 };
constexpr unsigned face_mask = below | left | right | back | front;
constexpr unsigned face_count_shift = 5;

// The last entry is the saturated interior, shared by every deeper cell.
constexpr float edge_metres = .4f;
template<bool Desktop>
constexpr int edge_cells = int(edge_metres / PowderFlowGrid<Desktop>::cell + .5f);
template<bool Desktop>
constexpr auto edge_fade = [] {
    std::array<float, edge_cells<Desktop> + 1> fade{};
    for (int i = 0; i <= edge_cells<Desktop>; ++i) {
        const float t = std::clamp(((i + .5f) * PowderFlowGrid<Desktop>::cell) / edge_metres, 0.f, 1.f);
        fade[i] = t * t * (3.f - 2.f * t);
    }
    return fade;
}();

template<bool Desktop>
float inward(int x, int y, int z) {
    using Flow = PowderFlowGrid<Desktop>;
    const int side = std::min({x, Flow::width - 1 - x, z, Flow::depth - 1 - z, edge_cells<Desktop>});
    return edge_fade<Desktop>[side] * edge_fade<Desktop>[std::min(y, edge_cells<Desktop>)];
}

std::uint8_t byte(float x) {
    return static_cast<std::uint8_t>(std::clamp(x, 0.f, 1.f) * 255.f + .5f);
}
} // namespace

template<bool Desktop>
auto PowderFlowGrid<Desktop>::Bounds::around(glm::vec3 p, float radius) -> Bounds {
    return {glm::ivec3(glm::clamp(glm::ceil(p - radius), glm::vec3(0), dimensions<Desktop>)),
            glm::ivec3(glm::clamp(glm::floor(p + radius) + 1.f, glm::vec3(0), dimensions<Desktop>))};
}

template<bool Desktop>
bool PowderFlowGrid<Desktop>::Bounds::empty() const { return glm::any(glm::greaterThanEqual(from, to)); }

template<bool Desktop>
void PowderFlowGrid<Desktop>::Bounds::include(Bounds other) {
    if (other.empty()) return;
    from = glm::min(from, other.from);
    to = glm::max(to, other.to);
}

template<bool Desktop>
auto PowderFlowGrid<Desktop>::Bounds::intersect(Bounds other) const -> Bounds {
    return {glm::max(from, other.from), glm::min(to, other.to)};
}

template<bool Desktop>
template<class F>
void PowderFlowGrid<Desktop>::Bounds::each(F f) const {
    for (int z = from.z; z < to.z; ++z)
        for (int y = from.y; y < to.y; ++y)
            for (int x = from.x; x < to.x; ++x)
                f(x, y, z);
}

template<bool Desktop>
template<class F>
void PowderFlowGrid<Desktop>::Bounds::each_air(const std::array<std::uint8_t, padded_columns>& air_end, F f) const {
    for (int z = from.z; z < to.z; ++z) {
        for (int y = from.y; y < to.y; ++y) {
            for (int x = from.x, i = index(x, y, z), c = column(x, z); x < to.x; ++x, ++i, ++c) {
                if (y < air_end[c]) f(x, y, z, i, c);
            }
        }
    }
}

template<bool Desktop>
float PowderFlowGrid<Desktop>::Source::age(unsigned ticks) const {
    return (float(ticks - 1) - tick) * tick_seconds;
}

template<bool Desktop>
glm::vec3 PowderFlowGrid<Desktop>::Source::position(unsigned ticks) const {
    // Approximate motion since birth with the peak air kick: merged carriers
    // still pull the air repeatedly before the next projected grid step.
    const float coupling = overlapping_kicks(push_strength, kicks);
    return deposit.position + age(ticks) * (coupling * deposit.velocity + fall * down);
}

template<bool Desktop>
PowderFlowGrid<Desktop>::Storage::Storage() {
    // Establish zero stencil halos once; refolds clear only the previous runs.
    wind.fill(glm::vec3(0));
    carried.fill(glm::vec3(0));
    spin.fill(0.f);
    pressure.fill(0.f);
    relaxed.fill(0.f);
    density[0].fill(0.f);
    density[1].fill(0.f);
    forward.fill(0.f);
    for (auto& buffer : stretch.offsets)
        for (auto& field : buffer) field.fill(glm::vec3(0));
    for (std::size_t i = 0; i < stretch.sheet.size(); i += atlas_row_bytes<Desktop>)
        std::copy(neutral_stretch_row<Desktop>.begin(), neutral_stretch_row<Desktop>.end(), stretch.sheet.data() + i);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i] = pixels[i + 3] = 0;
        pixels[i + 1] = pixels[i + 2] = 255;
    }
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::reset() {
    for (auto& batch : history_) batch.count = batch.anchor_mask = 0;
    tick_ = first_emission_ = last_emission_ = 0;
    has_emission_ = visible_ = false;
    dirty_ = true;
    prefix_.valid = false;
    corner_ = glm::ivec3(0);
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::release() {
    storage_.reset();
    visible_ = prefix_.valid = false;
    dirty_ = true;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::push(unsigned tick, std::span<const PowderPlume::Deposit> deposits) {
    const unsigned ordinal = tick / ticks_per_batch;
    const bool new_batch = ordinal != tick_ / ticks_per_batch;
    dirty_ |= tick != tick_ || !deposits.empty();
    tick_ = tick;
    if (deposits.empty()) {
        if (new_batch) recenter();
        return;
    }

    if (prefix_.valid && ordinal != prefix_.last) prefix_.valid = false;
    auto& batch = history_[ordinal % batch_count];
    if (batch.ordinal != ordinal) {
        batch.ordinal = ordinal;
        batch.count = batch.anchor_mask = 0;
    }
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
        } else if (batch.count < pushes_per_batch) {
            batch.sources[batch.count++] = {deposit, mass, float(tick_in_batch), 1};
        } else {
            const auto weakest = std::min_element(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                return a.mass < b.mass;
            });
            if (mass > weakest->mass) *weakest = {deposit, mass, float(tick_in_batch), 1};
        }
    }
    if (anchor) {
        batch.anchors[tick_in_batch] = anchor->position * cells_per_metre;
        batch.anchor_mask |= 1u << tick_in_batch;
        if (!has_emission_ || tick - last_emission_ >= wake_gap) first_emission_ = tick;
        has_emission_ = true;
        last_emission_ = tick;
    }
    if (anchor || new_batch) recenter();
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::recenter() {
    corner_ = glm::ivec3(0);
    if (!active()) return;

    // Replay the donor's minimum whole-cell shifts over the same finite window
    // as the dust, so a seek need not know which way the old box approached.
    constexpr glm::ivec3 initial_offset{width / 2, height - int(.5f * cells_per_metre), depth / 2};
    constexpr glm::vec3 margin = glm::vec3(1.1f, .4f, 1.1f) * cells_per_metre;
    const unsigned last = tick_ / ticks_per_batch;
    const unsigned first = last >= batch_count - 1 ? last - (batch_count - 1) : 0;
    bool centered = false;
    for (unsigned ordinal = first; ordinal <= last; ++ordinal) {
        const auto& batch = history_[ordinal % batch_count];
        if (batch.ordinal != ordinal) continue;
        for (unsigned mask = batch.anchor_mask; mask; mask &= mask - 1) {
            const auto& anchor = batch.anchors[std::countr_zero(mask)];
            if (!centered) {
                corner_ = glm::ivec3(glm::floor(anchor)) - initial_offset;
                centered = true;
            } else {
                const glm::ivec3 least(glm::ceil(anchor - (dimensions<Desktop> - margin)));
                const glm::ivec3 most(glm::floor(anchor - margin));
                corner_ = glm::clamp(corner_, least, most);
            }
        }
    }
}

template<bool Desktop>
glm::vec3 PowderFlowGrid<Desktop>::cell_position(glm::vec3 world) const {
    // Convert before subtracting the integer origin, without rounding a large
    // world-space cell index to float and losing the deposit's subcell offset.
    return glm::vec3(glm::dvec3(world) * double(cells_per_metre) - glm::dvec3(corner_) - .5);
}

template<bool Desktop>
bool PowderFlowGrid<Desktop>::active() const {
    return has_emission_ && tick_ / ticks_per_batch - last_emission_ / ticks_per_batch < batch_count;
}

template<bool Desktop>
glm::ivec3 PowderFlowGrid<Desktop>::visible_begin() const {
    return !dirty_ && visible_ ? storage_->lit.from : glm::ivec3(0);
}

template<bool Desktop>
glm::ivec3 PowderFlowGrid<Desktop>::visible_end() const {
    return !dirty_ && visible_ ? storage_->lit.to : glm::ivec3(0);
}

template<bool Desktop>
std::span<const std::uint8_t> PowderFlowGrid<Desktop>::pixels() const {
    if (!dirty_ && visible_) return storage_->pixels;
    return {};
}

template<bool Desktop>
std::span<const std::uint8_t> PowderFlowGrid<Desktop>::stretch() const {
    if (!dirty_ && visible_) return storage_->stretch.sheet;
    return {};
}

template<bool Desktop>
PowderRows PowderFlowGrid<Desktop>::density_rows() const {
    if (dirty_ || !visible_) return {};
    auto bounds = storage_->lit;
    for (const auto& projection : storage_->light_projections) bounds.include(projection);
    return bounds.rows();
}

template<bool Desktop>
PowderRows PowderFlowGrid<Desktop>::stretch_rows() const {
    return !dirty_ && visible_ ? storage_->window.rows() : PowderRows{};
}

template<bool Desktop>
unsigned PowderFlowGrid<Desktop>::stretch_ticks() const {
    return has_emission_ ? tick_ - first_emission_ + 1 : 0;
}

template<bool Desktop>
template<class T, class F>
T PowderFlowGrid<Desktop>::sample(const Grid<T>& field, glm::vec3 p, F inspect) {
    p = glm::clamp(p, glm::vec3(0), dimensions<Desktop> - 1.f);
    const glm::ivec3 at = glm::ivec3(p);
    const glm::vec3 f = p - glm::vec3(at);
    const int i = index(at.x, at.y, at.z);
    const int x = at.x == width - 1 ? 0 : 1;
    const int y = at.y == height - 1 ? 0 : row;
    const int z = at.z == depth - 1 ? 0 : slice;
    const auto& a = field[i];
    const auto& b = field[i+x];
    const auto& c = field[i+y];
    const auto& d = field[i+y+x];
    const auto& e = field[i+z];
    const auto& g = field[i+z+x];
    const auto& h = field[i+z+y];
    const auto& j = field[i+z+y+x];
    const T value = glm::mix(glm::mix(glm::mix(a, b, f.x), glm::mix(c, d, f.x), f.y),
                             glm::mix(glm::mix(e, g, f.x), glm::mix(h, j, f.x), f.y), f.z);
    inspect(value, a, b, c, d, e, g, h, j);
    return value;
}

template<bool Desktop>
template<class T>
T PowderFlowGrid<Desktop>::sample(const Grid<T>& field, glm::vec3 p) {
    return sample(field, p, [](const auto&...) {});
}

template<bool Desktop>
bool PowderFlowGrid<Desktop>::prepare_floor(Bounds& bounds, const HeightField* terrain, bool compare) {
    // Sample the original course slope once per active XZ column and its
    // one-cell halo, not inside the level-set, transport or pressure loops.
    // A caller may change terrain in place between ticks.
    if (!terrain && compare) return true;
    bool same = compare;
    auto& grid = *storage_;
    auto& floor = grid.floor;
    int shallowest = height;
    const auto centre = [](int i) { return (float(i) + .5f) / cells_per_metre; };
    for (int z = bounds.from.z - 1; z <= bounds.to.z; ++z) {
        const int begin = bounds.from.x - 1;
        if (!terrain || z < 0 || z >= depth) {
            std::fill_n(grid.air_end.data() + column(begin, z), bounds.to.x - begin + 1, height);
            continue;
        }
        const float world_z = centre(corner_.z + z);
        for (int x = begin, c = column(begin, z); x <= bounds.to.x; ++x, ++c) {
            int end = height; // The padded side of the domain is open.
            if (x >= 0 && x < width) {
                const float world_x = centre(corner_.x + x);
                const double ground = ride_surface_height(*terrain, world_x, world_z);
                const double plane = ground * cells_per_metre - corner_.y - .5;
                floor[c] = float(std::clamp(plane, -double(height), 2. * height));
                end = static_cast<int>(std::clamp(std::floor(plane), 0., double(height)));
                // A centre represented by the same world float as the
                // ground is solid, even if converting to cells rounded up.
                if (end < height && centre(corner_.y + end) < float(ground)) ++end;
            }
            shallowest = std::min(shallowest, end);
            same = same && end == grid.air_end[c];
            grid.air_end[c] = static_cast<std::uint8_t>(end);
        }
    }

    int deepest = 0;
    for (int z = bounds.from.z; z < bounds.to.z; ++z) {
        for (int x = bounds.from.x; x < bounds.to.x; ++x) {
            const int c = column(x, z);
            deepest = std::max(deepest, int(grid.air_end[c]));
            glm::vec3 normal = -down;
            if (terrain && floor[c] < height) {
                const int west = std::max(x - 1, 0), east = std::min(x + 1, width - 1);
                const int north = std::max(z - 1, 0), south = std::min(z + 1, depth - 1);
                const float dx = (floor[column(east, z)] - floor[column(west, z)]) / float(east - west);
                const float dz = (floor[column(x, south)] - floor[column(x, north)]) / float(south - north);
                normal = glm::normalize(glm::vec3(dx, -1.f, dz));
            }
            if (same) {
                for (int axis = 0; axis < 3; ++axis)
                    same = same && std::bit_cast<std::uint32_t>(normal[axis]) ==
                                       std::bit_cast<std::uint32_t>(grid.floor_normal[c][axis]);
            }
            grid.floor_normal[c] = normal;
        }
    }
    bounds.to.y = std::min(bounds.to.y, deepest);
    if (same) return true;
    // Only the previous runs may have written fields sampled by a stencil.
    // Clear them before replacing the runs, including cells that became solid.
    clear_window();
    grid.window = bounds;
    // Every substep uses the same air cells. Walk their contiguous runs instead
    // of checking the terrain again on every full-grid pass.
    grid.air_run_count = 0;
    for (int z = bounds.from.z; z < bounds.to.z; ++z) {
        for (int y = bounds.from.y; y < bounds.to.y; ++y) {
            int x = bounds.from.x, i = index(x, y, z), c = column(x, z);
            if (y + 1 < shallowest) {
                // Above even the shallowest floor in the halo, this whole row is open.
                std::fill_n(grid.wall_faces.data() + i, bounds.to.x - x, std::uint8_t(0));
                grid.air_runs[grid.air_run_count++] = {static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(bounds.to.x),
                                              static_cast<std::uint8_t>(y), static_cast<std::uint8_t>(z)};
                continue;
            }
            while (x < bounds.to.x) {
                if (y >= grid.air_end[c]) {
                    ++x;
                    ++i;
                    ++c;
                    continue;
                }
                const int begin_x = x;
                do {
                    unsigned faces = 0;
                    if (y + 1 == grid.air_end[c]) faces |= below;
                    if (y >= grid.air_end[c-1]) faces |= left;
                    if (y >= grid.air_end[c+1]) faces |= right;
                    if (y >= grid.air_end[c-row]) faces |= back;
                    if (y >= grid.air_end[c+row]) faces |= front;
                    grid.wall_faces[i] = static_cast<std::uint8_t>(faces | (std::popcount(faces) << face_count_shift));
                    ++x;
                    ++i;
                    ++c;
                } while (x < bounds.to.x && y < grid.air_end[c]);
                grid.air_runs[grid.air_run_count++] = {static_cast<std::uint8_t>(begin_x), static_cast<std::uint8_t>(x),
                                              static_cast<std::uint8_t>(y), static_cast<std::uint8_t>(z)};
            }
        }
    }
    return false;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::clear_window() {
    auto& grid = *storage_;
    for (const auto& run : std::span(grid.air_runs).first(grid.air_run_count)) {
        const int i = index(run.begin_x, run.y, run.z);
        const int count = run.end_x - run.begin_x;
        const auto clear = [i, count]<class T>(Grid<T>& field, T zero) {
            std::fill_n(field.data() + i, count, zero);
        };
        clear(grid.wind, glm::vec3(0));
        clear(grid.carried, glm::vec3(0));
        clear(grid.spin, 0.f);
        clear(grid.pressure, 0.f);
        clear(grid.relaxed, 0.f);
        clear(grid.density[0], 0.f);
        clear(grid.density[1], 0.f);
        clear(grid.forward, 0.f);
        for (auto& buffer : grid.stretch.offsets)
            for (auto& field : buffer) clear(field, glm::vec3(0));

        // Cells outside the next set of runs must show zero displacement.
        auto* pixel = grid.stretch.sheet.data() + 3 * atlas_row_bytes<Desktop> * (run.y + height * run.z) + 4 * run.begin_x;
        for (int panel = 0; panel < 3; ++panel)
            std::copy_n(neutral_stretch_row<Desktop>.data(), 4 * count, pixel + panel * atlas_row_bytes<Desktop>);
    }
}

template<bool Desktop>
template<class F>
void PowderFlowGrid<Desktop>::each_air(F f) const {
    const auto& grid = *storage_;
    for (const auto& run : std::span(grid.air_runs).first(grid.air_run_count)) {
        const int y = run.y, z = run.z;
        for (int x = run.begin_x, i = index(x, y, z), c = column(x, z); x < run.end_x; ++x, ++i, ++c)
            f(x, y, z, i, c);
    }
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::copy_prefix(bool save) {
    auto& grid = *storage_;
    for (const auto& run : std::span(grid.air_runs).first(grid.air_run_count)) {
        const int i = index(run.begin_x, run.y, run.z);
        const int count = run.end_x - run.begin_x;
        if (save) {
            std::copy_n(grid.wind.data() + i, count, grid.prefix_wind.data() + i);
            std::copy_n(grid.pressure.data() + i, count, grid.prefix_pressure.data() + i);
        } else {
            std::copy_n(grid.prefix_wind.data() + i, count, grid.wind.data() + i);
            std::copy_n(grid.prefix_pressure.data() + i, count, grid.pressure.data() + i);
        }
    }
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::integrate(const Batch& batch, unsigned ordinal, unsigned ticks, float wind, bool seeded,
                           const std::array<unsigned, 2>& latest_turn) {
    auto& grid = *storage_;
    const auto& density = grid.density[dust_];
    auto& next = grid.density[dust_ ^ 1];
    const float dt = ticks * tick_seconds;
    const float move = dt * cells_per_metre; // Wind and fall are in metres per second.
    const float air_drag = std::exp(-dt * .35f);
    const float gust = std::abs(wind);
    const float thin_rate = .38f * (1.f + .35f * gust);
    const float thinning = std::exp(-dt * thin_rate);
    const float wind_mix = 1.f - std::exp(-dt * (.4f + .25f * gust));
    const glm::vec3 drift = breeze * (wind * .8f);
    const auto slide = [&](glm::vec3 velocity, int i, int c) {
        if (!(grid.wall_faces[i] & face_mask)) return velocity;
        const auto& normal = grid.floor_normal[c];
        return velocity - std::min(0.f, glm::dot(velocity, normal)) * normal;
    };

    if (seeded) {
        each_air([&](int x, int y, int z, int i, int) {
            grid.carried[i] = sample(grid.wind, glm::vec3(x, y, z) - grid.wind[i] * move);
        });
        each_air([&](int, int, int, int i, int) {
            const glm::vec3 dx = grid.carried[i+1] - grid.carried[i-1];
            const glm::vec3 dy = grid.carried[i+row] - grid.carried[i-row];
            const glm::vec3 dz = grid.carried[i+slice] - grid.carried[i-slice];
            grid.swirl[i] = glm::vec3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x) * (.5f / cell);
            grid.spin[i] = glm::length(grid.swirl[i]);
        });
        each_air([&](int, int, int, int i, int) {
            glm::vec3 v = grid.carried[i];
            v.y += dt * .9f * std::min(2.f, density[i]);
            const glm::vec3 toward{grid.spin[i+1] - grid.spin[i-1], grid.spin[i+row] - grid.spin[i-row], grid.spin[i+slice] - grid.spin[i-slice]};
            v += dt * 16.f * cell * glm::cross(toward / (glm::length(toward) + 1e-3f), grid.swirl[i]);
            v.x += (drift.x - v.x) * wind_mix;
            v.z += (drift.z - v.z) * wind_mix;
            grid.wind[i] = v;
        });
    } else {
        const glm::vec3 fresh_wind = drift * wind_mix;
        each_air([&](int, int, int, int i, int) { grid.wind[i] = fresh_wind; });
    }

    // Push the air from thickest to thinnest, as upstream does. Scatter only
    // within each Gaussian's support rather than testing every source per cell.
    std::array<unsigned, pushes_per_batch> order;
    for (unsigned i = 0; i < batch.count; ++i) order[i] = i;
    std::sort(order.begin(), order.begin() + batch.count, [&](unsigned a, unsigned b) {
        const float first = batch.sources[a].deposit.amount, second = batch.sources[b].deposit.amount;
        return first == second ? a < b : first > second;
    });
    std::array<glm::vec3, pushes_per_batch> centers;
    for (unsigned n = 0; n < batch.count; ++n) {
        const auto& source = batch.sources[order[n]];
        const auto& push = source.deposit;
        const glm::vec3 at = centers[n] = cell_position(source.position(ticks));
        const float radius = push.radius * cells_per_metre;
        const Bounds support = Bounds::around(at, voxel_reach(radius, push_reach)).intersect(grid.window);
        if (support.empty()) continue;
        const VoxelGaussian<Desktop> coverage(at, support.from, support.to, radius, push_shape);
        const float strength = push_strength * std::exp(-source.age(ticks) * .35f);
        support.each_air(grid.air_end, [&](int x, int y, int z, int i, int) {
            const glm::vec3 away = glm::vec3(x, y, z) - at;
            const glm::vec3 velocity = push.velocity + away * (push.out / (glm::length(away) + .01f * cells_per_metre));
            grid.wind[i] = glm::mix(grid.wind[i], velocity, overlapping_kicks(coverage.at(x, y, z) * strength, source.kicks));
        });
    }
    each_air([&](int x, int y, int z, int i, int c) {
        grid.wind[i] = slide(grid.wind[i], i, c) * (air_drag * (.9f + .1f * inward<Desktop>(x, y, z)));
    });

    // Reuse spin's storage for divergence once confinement has consumed it.
    // Both projection differences use cell units: the pressure unknown
    // absorbs the pitch, as in the donor.
    each_air([&](int, int, int, int i, int) {
        grid.spin[i] = .5f * (grid.wind[i+1].x - grid.wind[i-1].x + grid.wind[i+row].y - grid.wind[i-row].y +
                         grid.wind[i+slice].z - grid.wind[i-slice].z);
    });
    // Open edges read zero; terrain faces read the air cell's own pressure
    // (zero gradient). The pressure at solid cells themselves stays zero.
    const auto relax = [&](const Grid<float>& p, Grid<float>& out) {
        each_air([&](int, int, int, int i, int) {
            const auto faces = grid.wall_faces[i] >> face_count_shift;
            out[i] = (p[i+1] + p[i-1] + p[i+row] + p[i-row] + p[i+slice] + p[i-slice] + faces * p[i] - grid.spin[i]) / 6.f;
        });
    };
    constexpr int pressure_rounds = Desktop ? 18 : 8;
    static_assert(pressure_rounds % 2 == 0);
    for (int pair = 0; pair < pressure_rounds / 2; ++pair) {
        relax(grid.pressure, grid.relaxed);
        relax(grid.relaxed, grid.pressure);
    }
    const auto project = [&](int i, int c) {
        const auto walls = grid.wall_faces[i];
        const auto pressure_at = [&](int delta, Wall wall) { return grid.pressure[i + ((walls & wall) ? 0 : delta)]; };
        const glm::vec3 slope(pressure_at(1, right) - pressure_at(-1, left),
                              pressure_at(row, below) - grid.pressure[i-row],
                              pressure_at(slice, front) - pressure_at(-slice, back));
        return slide(grid.wind[i] - .5f * slope, i, c);
    };

    if (seeded) {
        each_air([&](int x, int y, int z, int i, int c) {
            grid.wind[i] = project(i, c);
            const glm::vec3 at{x, y, z};
            const auto step = slide(grid.wind[i] + down * fall, i, c) * move;
            grid.forward[i] = sample(density, at - step, [&](float value, const auto&... stencil) {
                if (value == 0.f && density[i] == 0.f) return;
                // Reuse the departure stencil for the limiter and dead
                // scratch storage for the return trip.
                grid.carried[i] = at + step;
                grid.spin[i] = std::min({stencil...});
                grid.relaxed[i] = std::max({stencil...});
            });
        });
        each_air([&](int, int, int, int i, int) {
            if (grid.forward[i] == 0.f && density[i] == 0.f) {
                // An empty departure stencil cannot gain dust from the
                // round-trip correction, which can only subtract here.
                next[i] = 0.f;
                return;
            }
            const float back = sample(grid.forward, grid.carried[i]);
            next[i] = std::clamp(grid.forward[i] + .5f * (density[i] - back), grid.spin[i], grid.relaxed[i]);
        });
    } else {
        each_air([&](int, int, int, int i, int c) { grid.wind[i] = project(i, c); });
    }
    for (unsigned n = 0; n < batch.count; ++n) {
        const auto& source = batch.sources[order[n]];
        const glm::vec3 at = centers[n];
        const float radius = source.deposit.radius * cells_per_metre;
        const Bounds support = Bounds::around(at, voxel_reach(radius, dust_reach)).intersect(grid.window);
        if (support.empty()) continue;
        const VoxelGaussian<Desktop> coverage(at, support.from, support.to, radius, dust_shape);
        // The common thinning pass covers the whole interval; remove the
        // portion before this source was born, even in a partial interval.
        const float amount = source.deposit.amount * std::exp(source.tick * tick_seconds * thin_rate);
        support.each_air(grid.air_end, [&](int x, int y, int z, int i, int) {
            next[i] += amount * coverage.at(x, y, z);
        });
    }
    each_air([&](int x, int y, int z, int i, int) {
        next[i] = std::min(max_density, std::max(0.f, next[i] * thinning - dt * .012f)) * (.92f + .08f * inward<Desktop>(x, y, z));
    });
    advect_stretch(ordinal, ticks, latest_turn);
    dust_ ^= 1;
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::advect_stretch(unsigned ordinal, unsigned ticks, const std::array<unsigned, 2>& latest_turn) {
    const unsigned end = ordinal * ticks_per_batch + (ticks - 1);
    const unsigned age = end >= first_emission_ ? end - first_emission_ + 1 : 0;
    const unsigned before = age - std::min(age, ticks);
    auto& grid = *storage_;
    auto& fields = grid.stretch;
    // Stop reading history at each channel's latest reset. When it falls
    // inside this batch, only move for the ticks after the crossing; when
    // earlier than the first wake, don't count the inactive ticks either.
    const auto duration = [&](unsigned turn) { return age > turn ? std::min(ticks, age - turn) : 0u; };
    const unsigned a_ticks = duration(latest_turn[0]), b_ticks = duration(latest_turn[1]);
    const unsigned advance = (a_ticks ? 1u : 0u) | (b_ticks ? 2u : 0u);
    const unsigned keep = (before >= latest_turn[0] ? 1u : 0u) | (before >= latest_turn[1] ? 2u : 0u);
    const unsigned carry = advance & keep & fields.valid_channels[dust_];
    fields.valid_channels[dust_ ^ 1] = advance;
    if (!advance) return;

    const float a_dt = a_ticks * tick_seconds, b_dt = b_ticks * tick_seconds;
    const auto& prev = fields.offsets[dust_];
    auto& next = fields.offsets[dust_ ^ 1];
    each_air([&](int x, int y, int z, int i, int) {
        // Unlike dust, the noise follows projected wind without settling.
        const glm::vec3 at{x, y, z};
        if (advance & 1u) {
            const glm::vec3 move = a_dt * grid.wind[i];
            next[0][i] = ((carry & 1u) ? sample(prev[0], at - move * cells_per_metre) : glm::vec3(0)) - move;
        }
        if (advance & 2u) {
            const glm::vec3 move = b_dt * grid.wind[i];
            next[1][i] = ((carry & 2u) ? sample(prev[1], at - move * cells_per_metre) : glm::vec3(0)) - move;
        }
    });
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::pack_stretch() {
    auto& fields = storage_->stretch;
    const auto& offsets = fields.offsets[dust_];
    const unsigned valid = fields.valid_channels[dust_];
    each_air([&](int x, int y, int z, int i, int) {
        pack_powder_stretch(fields.sheet, width, x + width * (y + height * z),
                            (valid & 1u) ? offsets[0][i] : glm::vec3(0),
                            (valid & 2u) ? offsets[1][i] : glm::vec3(0));
    });
}

template<bool Desktop>
void PowderFlowGrid<Desktop>::light(glm::vec3 toward_sun, bool new_density) {
    auto& grid = *storage_;
    const auto& density = grid.density[dust_];
    const auto texel = [&](int x, int y, int z) {
        return grid.pixels.data() + 4 * x + atlas_row_bytes<Desktop> * (y + height * z);
    };
    const auto clear = [&](Bounds bounds, int channel, std::uint8_t neutral) {
        bounds.each([&](int x, int y, int z) { texel(x, y, z)[channel] = neutral; });
    };
    if (new_density) {
        // A full atlas also serves terrain receivers outside the clipped
        // cloud draw. Restore only the regions written by the previous draw.
        clear(grid.lit, 0, 0);
        grid.lit = Bounds{};
        for (const auto& run : std::span(grid.air_runs).first(grid.air_run_count)) {
            auto* pixel = texel(run.begin_x, run.y, run.z);
            int first = run.end_x, end = run.begin_x;
            for (int x = run.begin_x, i = index(x, run.y, run.z); x < run.end_x; ++x, ++i, pixel += 4) {
                if (density[i] <= 0.f) continue;
                const auto packed = byte(std::sqrt(density[i] / max_density));
                if (packed == 0) continue;
                pixel[0] = packed;
                first = std::min(first, x);
                end = x + 1;
            }
            if (first < end)
                grid.lit.include({{first, run.y, run.z}, {end, run.y + 1, run.z + 1}});
        }
        visible_ = !grid.lit.empty();
    }
    clear(grid.light_projections[0], 1, 255);
    if (new_density) clear(grid.light_projections[1], 2, 255);
    if (!visible_) {
        grid.light_projections = {};
        return;
    }
    const float length = glm::length(toward_sun);
    const glm::vec3 sun = length > 0.f ? toward_sun / length : -down;
    const auto along = [&](glm::vec3 p, glm::vec3 way, float from, float far) {
        float sum = 0.f, stride = cell * 1.1f, t = stride * .7f;
        for (; t < far; t += stride, stride *= 1.11f) {
            if (t < from) continue;
            const glm::vec3 q = p + way * (t * cells_per_metre);
            if (glm::any(glm::lessThanEqual(q, glm::vec3(-.5f))) ||
                glm::any(glm::greaterThanEqual(q, dimensions<Desktop> - .5f))) break;
            sum += sample(density, q) * stride;
        }
        return sum;
    };
    // Trilinear support extends a cell beyond the occupied centres. Shade its
    // projection through clear air and solid receiver cells, not only the dust.
    const glm::vec3 low = glm::vec3(grid.lit.from) - 1.f, high = glm::vec3(grid.lit.to);
    const auto transmit = [&](glm::vec3 way, float range, float extinction, int channel) {
        const float range_in_cells = range * cells_per_metre;
        const glm::vec3 shift = -way * range_in_cells;
        auto& projected = grid.light_projections[channel - 1];
        projected = {
            glm::ivec3(glm::clamp(glm::ceil(low + glm::min(glm::vec3(0), shift)), glm::vec3(0), dimensions<Desktop>)),
            glm::ivec3(glm::clamp(glm::floor(high + glm::max(glm::vec3(0), shift)) + 1.f, glm::vec3(0), dimensions<Desktop>)),
        };
        glm::vec3 inverse(0.f);
        for (int axis = 0; axis < 3; ++axis)
            if (way[axis] != 0.f) inverse[axis] = 1.f / way[axis];
        projected.each([&](int x, int y, int z) {
            const glm::vec3 at{x, y, z};
            float entry = 0.f, exit = range_in_cells;
            for (int axis = 0; axis < 3; ++axis) {
                if (way[axis] == 0.f) continue; // Projected bounds already culled this axis.
                const float a = (low[axis] - at[axis]) * inverse[axis];
                const float b = (high[axis] - at[axis]) * inverse[axis];
                entry = std::max(entry, std::min(a, b));
                exit = std::min(exit, std::max(a, b));
                if (entry >= exit) return;
            }
            texel(x, y, z)[channel] = byte(std::exp(-extinction * along(at, way, entry * cell, exit * cell)));
        });
    };
    transmit(sun, 4.f, 9.f * 1.05f, 1);
    if (new_density) transmit(-down, 2.f, 9.f * .16f, 2);
}

template<bool Desktop>
bool PowderFlowGrid<Desktop>::solve(float wind, glm::vec3 toward_sun, const HeightField* terrain) {
    if (!active()) {
        visible_ = false;
        prefix_.valid = false;
        return false;
    }
    if (!dirty_ && wind == solved_wind_ && terrain == solved_terrain_) {
        if (visible_ && toward_sun != solved_sun_) {
            light(toward_sun, false);
            solved_sun_ = toward_sun;
        }
        return visible_;
    }
    const bool same_forcing = terrain == solved_terrain_ &&
                              std::bit_cast<std::uint32_t>(wind) == std::bit_cast<std::uint32_t>(solved_wind_);
    const bool have_prefix = prefix_.valid && same_forcing;
    prefix_.valid = false;
    dirty_ = false;
    solved_wind_ = wind;
    solved_sun_ = toward_sun;
    solved_terrain_ = terrain;
    visible_ = false;

    // Refold only the recent, intersecting history into a cell-aligned box at
    // the latest contact. This reconstruction (not elapsed render time) makes
    // a skip or backwards seek give exactly the same cells as sequential play.
    const unsigned last = tick_ / ticks_per_batch;
    const unsigned first = last >= batch_count - 1 ? last - (batch_count - 1) : 0;
    const unsigned partial_ticks = tick_ % ticks_per_batch + 1;
    unsigned begin = last;
    Bounds bounds;
    for (unsigned ordinal = first; ordinal <= last; ++ordinal) {
        const auto& batch = history_[ordinal % batch_count];
        if (batch.ordinal != ordinal) continue;
        const unsigned ticks = ordinal == last ? partial_ticks : ticks_per_batch;
        for (const auto& source : std::span(batch.sources).first(batch.count)) {
            const glm::vec3 at = cell_position(source.position(ticks));
            const float radius = voxel_reach(source.deposit.radius * cells_per_metre, dust_reach);
            if (Bounds::around(at, radius).empty()) continue;
            begin = std::min(begin, ordinal);
            bounds.include(Bounds::around(at, radius + .5f * cells_per_metre));
        }
    }
    if (bounds.empty()) return false;
    if (!storage_) storage_ = std::make_unique_for_overwrite<Storage>();
    const auto from = bounds.from, to = bounds.to;
    const bool same_window = have_prefix && begin == prefix_.begin && last == prefix_.last &&
                             corner_ == prefix_.corner && from == prefix_.from && to == prefix_.to;
    const bool reuse_prefix = prepare_floor(bounds, terrain, same_window);
    if (bounds.empty()) return false;

    // The second phase is offset by half a period: .375 s falls within the
    // 38th tick, not on an integer tick boundary.
    const unsigned age = stretch_ticks();
    const std::array latest_turn{age - age % stretch_period,
                                 age < second_turn ? 0u : age - (age - second_turn) % stretch_period};
    const Batch quiet{};
    const auto batch_at = [&](unsigned ordinal) -> const Batch& {
        const auto& batch = history_[ordinal % batch_count];
        return batch.ordinal == ordinal ? batch : quiet;
    };
    if (reuse_prefix) {
        copy_prefix(false);
        dust_ = prefix_.dust;
        prefix_.valid = true;
    } else {
        auto& fields = storage_->stretch;
        fields.valid_channels[0] = fields.valid_channels[1] = 0;
        dust_ = 0;
        for (unsigned ordinal = begin; ordinal < last; ++ordinal)
            integrate(batch_at(ordinal), ordinal, ticks_per_batch, wind, ordinal != begin, latest_turn);
        if (begin < last && partial_ticks < ticks_per_batch) {
            prefix_.corner = corner_;
            prefix_.from = from;
            prefix_.to = to;
            prefix_.begin = begin;
            prefix_.last = last;
            prefix_.dust = dust_;
            copy_prefix(true);
            prefix_.valid = true;
        }
    }
    integrate(batch_at(last), last, partial_ticks, wind, begin != last, latest_turn);
    light(toward_sun, true);
    if (visible_) pack_stretch();
    return visible_;
}

template class PowderFlowGrid<false>;
template class PowderFlowGrid<true>;

} // namespace boarder

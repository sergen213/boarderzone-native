#include "powder_cloud.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace boarder {
namespace {
// Whole batches one live frame may run; a hitch is made up over the next frames.
constexpr unsigned live_batches = 4;

// Include rows that returned to clear since the last *copy*. Several solves can
// be skipped while clipped, or only the shadow can be visible.
void copy_sheet(render::Compute& compute, render::BufferHandle atlas, render::TextureHandle sheet, unsigned width,
                PowderRows previous, PowderRows current) {
    const unsigned first = previous.begin < previous.end ? std::min(previous.begin, current.begin) : current.begin;
    compute.copyToTexture(atlas, std::size_t(first) * width * 4, sheet, first, std::max(previous.end, current.end) - first);
}

render::TextureHandle create_sheet(render::IRenderer& renderer, unsigned width, unsigned height, std::uint32_t clear,
                                   const char* name) {
    const std::vector<std::uint32_t> pixels(std::size_t(width) * height, clear);
    const auto sheet = renderer.createTexture({
        .width = width, .height = height,
        .filter = render::Filter::Linear, .wrapU = render::Wrap::Clamp, .wrapV = render::Wrap::Clamp,
        .generateMips = false, .pixels = {reinterpret_cast<const std::uint8_t*>(pixels.data()), 4 * pixels.size()},
        .debugName = name, .streaming = true,
    });
    if (!sheet) throw std::runtime_error(std::string("Cannot create the ") + name);
    return sheet;
}

template<class Grid>
constexpr glm::ivec3 grid_size(Grid::width, Grid::height, Grid::depth);
template<class Grid>
constexpr glm::vec3 grid_extent = glm::vec3(grid_size<Grid>) * Grid::cell;
// scene.frag: powderAtlasSize infers depth from width.
static_assert(PowderFlow::width == PowderFlow::depth && DesktopPowderFlow::width == DesktopPowderFlow::depth);

constexpr std::array<glm::vec3, 8> box_corners(glm::vec3 low, glm::vec3 high) {
    return {{
        low, {high.x, low.y, low.z}, {low.x, high.y, low.z}, {high.x, high.y, low.z},
        {low.x, low.y, high.z}, {high.x, low.y, high.z}, {low.x, high.y, high.z}, high,
    }};
}
constexpr std::array<std::array<unsigned, 2>, 12> edges{{
    {0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
}};

constexpr int billow_size = 96, billow_pitch = billow_size + 2;
constexpr int billow_columns = 12, billow_rows = billow_size / billow_columns;
constexpr int billow_width = billow_columns * billow_pitch, billow_height = billow_rows * billow_pitch;

// dxu/wobble-fx, snow/docs/powder/billows.mjs (23a6b012). PCG3D's
// unsigned arithmetic wraps, and each cross-mix uses all three old values.
glm::vec3 billow_point(int x, int y, int z, int period) {
    std::array<std::uint32_t, 3> v{std::uint32_t(x + period * 131), std::uint32_t(y + 17), std::uint32_t(z + 59)};
    const auto mix = [&] {
        const auto [a, b, c] = v;
        v[0] += b * c;
        v[1] += c * a;
        v[2] += a * b;
    };
    for (auto& channel : v) channel = channel * 1664525u + 1013904223u;
    mix();
    for (auto& channel : v) channel ^= channel >> 16u;
    mix();
    return glm::vec3(v[0] >> 8u, v[1] >> 8u, v[2] >> 8u) * (1.f / 16777216.f);
}

using BillowRow = std::array<float, billow_size>;

template<int Period>
class BillowCells {
    static_assert(billow_size % Period == 0);
    static constexpr int samples_per_cell = billow_size / Period;

public:
    BillowCells() : features_(Period * Period * Period) {
        for (int z = 0; z < Period; ++z)
            for (int y = 0; y < Period; ++y)
                for (int x = 0; x < Period; ++x)
                    features_[(z * Period + y) * Period + x] = billow_point(x, y, z, Period);

        for (int cell = 0; cell < Period; ++cell)
            neighbours_[cell] = {(cell + Period - 1) % Period, cell, (cell + 1) % Period};
        for (int i = 0; i < billow_size; ++i) {
            const float p = (float(i) + .5f) * (float(Period) / billow_size);
            const float inside = p - float(i / samples_per_cell);
            inside_[i] = inside;
            bounds_[0][i] = inside * inside;
            bounds_[1][i] = 0.f;
            bounds_[2][i] = (1.f - inside) * (1.f - inside);
        }
    }

    void balls(int y, int z, BillowRow& nearest) const {
        struct CandidateRow {
            const glm::vec3* points;
            float bound;
            int j, k;
        };
        std::array<CandidateRow, 9> rows;
        int row_count = 0;
        const auto& ys = neighbours_[y / samples_per_cell];
        const auto& zs = neighbours_[z / samples_per_cell];
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 3; ++j) {
                const float bound = bounds_[k][z] + bounds_[j][y];
                if (bound < 1.f)
                    rows[row_count++] = {features_.data() + (zs[k] * Period + ys[j]) * Period, bound, j, k};
            }

        const auto* centers = features_.data() + (zs[1] * Period + ys[1]) * Period;
        for (int cell = 0; cell < Period; ++cell) {
            const int first = cell * samples_per_cell, end = first + samples_per_cell;
            const float center_y = centers[cell].y - inside_[y], center_z = centers[cell].z - inside_[z];
            for (int x = first; x < end; ++x) {
                const glm::vec3 delta(centers[cell].x - inside_[x], center_y, center_z);
                nearest[x] = std::min(1.f, glm::dot(delta, delta));
            }
            // The centre feature's farthest X sample is at one of the
            // endpoints. Its distance caps the nearest distance for the run.
            const float limit = std::max(nearest[first], nearest[end - 1]);
            // Adjacent X texels in a cell share feature points and Y/Z deltas.
            // Each texel still sees K/J/I order and the same cell bound and dot
            // product; the old YZ-only rejection is implied by the full bound.
            for (int r = 0; r < row_count; ++r) {
                const auto& row = rows[r];
                if (row.bound >= limit) continue;
                for (int i = 0; i < 3; ++i) {
                    if (i == 1 && row.j == 1 && row.k == 1) continue;
                    const auto point = glm::vec3(i - 1, row.j - 1, row.k - 1) + row.points[neighbours_[cell][i]];
                    const float dy = point.y - inside_[y], dz = point.z - inside_[z];
                    for (int x = first; x < end; ++x) {
                        if (row.bound + bounds_[i][x] >= nearest[x]) continue;
                        const glm::vec3 delta(point.x - inside_[x], dy, dz);
                        nearest[x] = std::min(nearest[x], glm::dot(delta, delta));
                    }
                }
            }
        }
        for (auto& value : nearest) value = 1.f - std::sqrt(value);
    }

private:
    std::vector<glm::vec3> features_;
    std::array<std::array<int, 3>, Period> neighbours_;
    std::array<BillowRow, 3> bounds_;
    BillowRow inside_;
};

std::span<const std::uint8_t> billow_atlas() {
    // The display owns the texture handles, but all courses reuse these pixels.
    static const auto atlas = [] {
        const BillowCells<4> coarse;
        const BillowCells<8> middle;
        const BillowCells<16> fine;
        const BillowCells<32> finest;
        constexpr int row_bytes = billow_width * 4, tile_bytes = billow_pitch * 4;
        std::vector<std::uint8_t> bytes(row_bytes * billow_height);
        BillowRow a, b, c, d;
        for (int z = 0; z < billow_size; ++z) {
            auto* slice = bytes.data() + (z / billow_columns) * billow_pitch * row_bytes +
                          (z % billow_columns) * tile_bytes;
            for (int y = 0; y < billow_size; ++y) {
                coarse.balls(y, z, a);
                middle.balls(y, z, b);
                fine.balls(y, z, c);
                finest.balls(y, z, d);
                auto* row = slice + (y + 1) * row_bytes;
                auto* pixel = row + 4;
                for (int x = 0; x < billow_size; ++x, pixel += 4) {
                    pixel[0] = std::uint8_t((a[x] * .55f + b[x] * .28f + c[x] * .17f) * 255.f + .5f);
                    pixel[1] = std::uint8_t((b[x] * .5f + c[x] * .3f + d[x] * .2f) * 255.f + .5f);
                    pixel[2] = 0;
                    pixel[3] = 255;
                }
                std::copy_n(row + billow_size * 4, 4, row);
                std::copy_n(row + 4, 4, row + (billow_pitch - 1) * 4);
            }
            // Opposite edges in both gutters let filtering wrap inside a tile.
            std::copy_n(slice + billow_size * row_bytes, tile_bytes, slice);
            std::copy_n(slice + row_bytes, tile_bytes, slice + (billow_pitch - 1) * row_bytes);
        }
        return bytes;
    }();
    return atlas;
}

bool within_frustum(const render::SceneParams& camera, glm::vec3 relative_low,
                    const std::array<glm::vec3, 8>& corners) {
    const glm::mat4 clip = camera.projection * glm::mat4(glm::mat3(camera.view));
    unsigned outside = 0x3f;
    for (const auto corner : corners) {
        const glm::vec4 p = clip * glm::vec4(relative_low + corner, 1.f);
        // Homogeneous clip planes also handle corners behind the eye.
        const unsigned planes = ((p.x < -p.w) ? 1u : 0u) | ((p.x > p.w) ? 2u : 0u) |
                                ((p.y < -p.w) ? 4u : 0u) | ((p.y > p.w) ? 8u : 0u) |
                                ((p.z < -p.w) ? 16u : 0u) | ((p.z > p.w) ? 32u : 0u);
        outside &= planes;
        if (!outside) return true;
    }
    return false;
}
} // namespace

void PowderCloudSlices::build(const render::SceneParams& camera, glm::vec3 low, glm::ivec3 begin, glm::ivec3 end,
                              bool desktop) {
    vertices.clear();
    indices.clear();
    if (glm::any(glm::greaterThanEqual(begin, end))) return;

    const auto dimensions = desktop ? grid_size<DesktopPowderFlow> : grid_size<PowderFlow>;
    const auto extent = desktop ? grid_extent<DesktopPowderFlow> : grid_extent<PowderFlow>;
    const float cell = desktop ? DesktopPowderFlow::cell : PowderFlow::cell;
    // Dust filtering reaches half a cell past the occupied cell faces.
    // Noise only modulates that filtered dust, so it needs no further halo.
    const auto corners = box_corners(glm::vec3(glm::max(begin - 1, glm::ivec3(0))) * cell,
                                     glm::vec3(glm::min(end + 1, dimensions)) * cell);
    const auto relative_low = low - camera.cameraPosition;
    if (!within_frustum(camera, relative_low, corners)) return;

    const glm::vec3 right(camera.view[0][0], camera.view[1][0], camera.view[2][0]);
    const glm::vec3 up(camera.view[0][1], camera.view[1][1], camera.view[2][1]);
    const glm::vec3 forward(-camera.view[0][2], -camera.view[1][2], -camera.view[2][2]);
    const float origin_depth = glm::dot(forward, relative_low);
    // The course projection is right-handed, with GL-style clip Z on both backends.
    const auto& p = camera.projection;
    const float near_clip = p[3][2] / (p[2][2] - 1.f);
    const float far_clip = p[3][2] / (p[2][2] + 1.f);
    const float full_front = std::max(glm::dot(glm::min(forward, glm::vec3(0.f)), extent), near_clip - origin_depth);
    const float full_back = std::min(glm::dot(glm::max(forward, glm::vec3(0.f)), extent), far_clip - origin_depth);
    std::array<float, corners.size()> depths;
    for (unsigned i = 0; i < corners.size(); ++i) depths[i] = glm::dot(forward, corners[i]);
    const auto [first, last] = std::minmax_element(depths.begin(), depths.end());
    const float front = std::max(*first, full_front);
    const float back = std::min(*last, full_back);
    if (front >= back) return;

    // dxu/wobble-fx, snow/docs/powder/cloud.mjs and quality.mjs (23a6b012):
    // use a nominal 0.7-cell step and the desktop march's 56-step budget.
    // The mobile lattice keeps its existing spacing. Occupied bounds select
    // planes, but don't move the lattice or change each sample's ray length.
    const float nominal_step = .7f * cell;
    int count = int(std::ceil((full_back - full_front) / nominal_step));
    if (desktop) count = std::min(count, 56);
    const float step = (full_back - full_front) / float(count);
    const int first_slice = int(std::floor((front - full_front) / step));
    const int end_slice = std::min(count, int(std::ceil((back - full_front) / step)));
    sort_depth = origin_depth + (front + back) * .5f;
    struct Point { glm::vec3 position; float angle; };
    std::array<Point, 6> polygon; // A plane intersects an axis-aligned box in at most six vertices.
    for (int i = end_slice - 1; i >= first_slice; --i) {
        const float plane = full_front + (float(i) + .5f) * step;
        if (plane <= front || plane >= back) continue;
        unsigned points = 0, used_corners = 0;
        glm::vec3 center(0.f);
        for (auto [a, b] : edges) {
            if (depths[a] > depths[b]) std::swap(a, b);
            if (!(depths[a] < plane && plane <= depths[b])) continue;
            if (depths[b] == plane) {
                if (used_corners & (1u << b)) continue;
                used_corners |= 1u << b;
            }
            const float offset = (plane - depths[a]) / (depths[b] - depths[a]);
            const glm::vec3 point = corners[a] + offset * (corners[b] - corners[a]);
            polygon[points++].position = point;
            center += point;
        }
        if (points < 3) continue;
        center /= float(points);
        for (unsigned j = 0; j < points; ++j) {
            const auto relative = polygon[j].position - center;
            polygon[j].angle = std::atan2(glm::dot(up, relative), glm::dot(right, relative));
        }
        // At most six intersections; keep the angular sort inside the
        // polygon's fixed storage even on a slice tangent to two corners.
        for (unsigned j = 1; j < points; ++j) {
            const auto point = polygon[j];
            unsigned at = j;
            while (at && polygon[at - 1].angle > point.angle) {
                polygon[at] = polygon[at - 1];
                --at;
            }
            polygon[at] = point;
        }
        const auto base = std::uint32_t(vertices.size());
        for (unsigned j = 0; j < points; ++j) {
            const auto point = polygon[j].position;
            const auto uvw = point / extent;
            // Perspective-correct UVW and axial spacing let the shader recover
            // the ray length represented by a sample, including at a box face.
            vertices.push_back({.position = low + point, .uv0 = glm::vec2(uvw), .uv1 = {uvw.z, step}});
        }
        for (std::uint32_t j = 1; j + 1 < points; ++j)
            indices.insert(indices.end(), {base, base + j, base + j + 1});
    }
}

PowderCloud::PowderCloud() {
    draw_.material.blend = render::BlendMode::AlphaBlend;
    draw_.material.cull = render::CullMode::None;
    draw_.material.depthWrite = false;
    draw_.material.lit = false;
    draw_.material.fog = render::FogMode::None;
    draw_.material.powderCloud = true;
}

PowderCloud::~PowderCloud() {
    if (plume_) plume_->set_flow_observer(nullptr, nullptr);
}

void PowderCloud::load(PowderPlume& plume, float wind, bool desktop, render::IRenderer& renderer) {
    if (plume_) plume_->set_flow_observer(nullptr, nullptr);
    plume_ = &plume;
    wind_ = wind;
    slice_view_.reset();
    if (desktop) flow_.emplace<DesktopFlow>();
    else flow_.emplace<MobileFlow>();
    std::visit([&]<bool Desktop>(std::unique_ptr<PowderFlowGrid<Desktop>>& flow) {
        using Grid = PowderFlowGrid<Desktop>;
        flow = std::make_unique<Grid>();
        flow->allocate(*renderer.compute());
        for (auto* sheet : {&draw_.material.baseTexture, &draw_.material.snowField})
            if (*sheet) renderer.destroyTexture(std::exchange(*sheet, 0));
        draw_.material.baseTexture = create_sheet(renderer, Grid::width, Grid::height * Grid::depth,
                                                  Grid::clear_density, "Snow powder volume");
        draw_.material.snowField = create_sheet(renderer, 3 * Grid::width, Grid::height * Grid::depth,
                                                Grid::clear_stretch, "Snow powder stretch");
    }, flow_);
    density_rows_ = stretch_rows_ = {};
    density_dirty_ = stretch_dirty_ = false;
    if (!draw_.mesh) {
        // Streamed, not retained: on Vulkan a retained mesh rewritten before
        // beginFrame takes a new buffer every time.
        const render::Vertex empty{};
        draw_.mesh = renderer.createMesh({.vertices = {&empty, 1}, .dynamic = true, .debugName = "Snow powder slices"});
        if (!draw_.mesh) throw std::runtime_error("Cannot upload snow powder slices");
    }
    if (!draw_.material.secondTexture) {
        draw_.material.secondTexture = renderer.createTexture({
            .width = billow_width, .height = billow_height,
            .filter = render::Filter::Linear, .wrapU = render::Wrap::Clamp, .wrapV = render::Wrap::Clamp,
            .generateMips = false, .pixels = billow_atlas(), .debugName = "Snow powder billows",
        });
        if (!draw_.material.secondTexture) throw std::runtime_error("Cannot upload snow powder billows");
    }
    plume.set_flow_observer(this, [](void* context, std::size_t tick, std::span<const PowderPlume::Deposit> deposits,
                                     const RiderBodyTick* body) {
        auto& self = *static_cast<PowderCloud*>(context);
        if (tick == PowderPlume::flow_reset) {
            self.reset();
            return;
        }
        std::visit([&](const auto& flow) { flow->push(unsigned(tick), deposits, body); }, self.flow_);
    });
}

void PowderCloud::prepare(CourseScene& scene, render::IRenderer& renderer, PowderPlay play) {
    visible_ = false;
    scene.powder_light = 0;
    scene.lighting.powderOrigin = {};
    std::visit([&](const auto& flow) {
        if (flow && flow->active()) prepare_flow(*flow, scene, renderer, play);
    }, flow_);
}

template<bool Desktop>
void PowderCloud::prepare_flow(PowderFlowGrid<Desktop>& flow, CourseScene& scene, render::IRenderer& renderer,
                               PowderPlay play) {
    using Grid = PowderFlowGrid<Desktop>;
    auto& compute = *renderer.compute();
    flow.advance(compute, wind_, scene.shadow_grid, play == PowderPlay::live ? live_batches : ~0u);
    constexpr auto domain_corners = box_corners(glm::vec3(0.f), grid_extent<Grid>);
    const auto& lighting = scene.lighting;
    if (!within_frustum(lighting, flow.low() - lighting.cameraPosition, domain_corners)) return;
    if (!flow.place()) return;

    const auto low = flow.low();
    const SliceView next{low, lighting.cameraPosition, lighting.view, lighting.projection,
                         flow.visible_begin(), flow.visible_end()};
    if (slice_view_ != next) {
        slices_.build(lighting, low, next.begin, next.end, Desktop);
        slice_view_ = next;
        mesh_dirty_ = true;
    }
    const bool draw_cloud = !slices_.indices.empty();
    // A hidden cloud that casts no shadow needs no picture.
    if (!draw_cloud && !scene.powder_shadows) return;

    const auto update = flow.solve(-lighting.sun.direction);
    density_dirty_ |= update != PowderUpdate::none;
    stretch_dirty_ |= update == PowderUpdate::advanced;

    if (density_dirty_) {
        const auto rows = flow.density_rows();
        copy_sheet(compute, flow.density_atlas(), draw_.material.baseTexture, Grid::width, density_rows_, rows);
        density_rows_ = rows;
        density_dirty_ = false;
    }
    // The volume always needs its scale; only a positive scale also shadows the snow.
    scene.lighting.powderOrigin = glm::vec4(low, (scene.powder_shadows ? 1.f : -1.f) / Grid::cell);
    if (scene.powder_shadows) scene.powder_light = draw_.material.baseTexture;
    if (!draw_cloud) return;

    draw_.material.snowClock = float(flow.stretch_ticks() % 75);
    if (stretch_dirty_) {
        const auto atlas = flow.stretch_atlas();
        const auto rows = flow.stretch_rows();
        copy_sheet(compute, atlas, draw_.material.snowField, 3 * Grid::width, stretch_rows_, rows);
        stretch_rows_ = rows;
        stretch_dirty_ = false;
    }
    if (mesh_dirty_) {
        renderer.updateMesh(draw_.mesh, slices_.vertices, slices_.indices);
        draw_.indexCount = std::uint32_t(slices_.indices.size());
        draw_.sortDepth = slices_.sort_depth;
        mesh_dirty_ = false;
    }
    visible_ = true;
}

void PowderCloud::draw(render::IRenderer& renderer) const {
    if (visible_) renderer.draw(draw_);
}

std::uint64_t PowderCloud::steps() const {
    return std::visit([](const auto& flow) { return flow ? flow->steps() : std::uint64_t{}; }, flow_);
}

void PowderCloud::reset() {
    std::visit([](const auto& flow) {
        if (flow) flow->reset();
    }, flow_);
    draw_.material.snowClock = 0.f;
    visible_ = false;
}
} // namespace boarder

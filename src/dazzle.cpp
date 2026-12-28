#include "dazzle.hpp"
#include "ride_forces.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace boarder {
namespace {
constexpr std::uint64_t outside = std::numeric_limits<std::uint64_t>::max();

// HTL 10008f90: touching a box face is not an intersection, but a
// coincident pair of faces counts towards full enclosure.
bool intersects(const SceneryBounds& a, const SceneryBounds& b) {
    for (int i = 0; i < 3; ++i)
        if (a.low[i] >= b.high[i] || a.high[i] <= b.low[i]) return false;
    return true;
}

bool covers(const SceneryBounds& a, const SceneryBounds& b) {
    for (int i = 0; i < 3; ++i)
        if (a.low[i] > b.low[i] || a.high[i] < b.high[i]) return false;
    return true;
}

// G 10006762/10006d64 insert into fully covered nodes or the ninth
// subdivision. Compute a carrier's first visit without storing another
// course octree. Each level contributes a digit; zero ends the path.
std::uint64_t first_visit(const SceneryBounds& node, unsigned levels, const SceneryBounds& mesh,
                          const SceneryBounds& cube) {
    if (!intersects(mesh, node) || !intersects(cube, node)) return outside;
    if (!levels || covers(mesh, node)) return 0;
    const auto middle = node.center();
    const bool enclosed = covers(cube, node);
    std::uint64_t first = outside;
    for (unsigned octant = 0; octant < 8; ++octant) {
        // HTL 10008eb0 replaces the minimum when the axis bit is clear.
        auto child = node;
        for (int axis = 0; axis < 3; ++axis)
            (octant & (1u << axis) ? child.high : child.low)[axis] = middle[axis];
        const auto path = first_visit(child, levels - 1, mesh, cube);
        if (path == outside) continue;
        // G 1000518b–1000521d visits child entries and whole subtrees
        // immediately in ascending order, stacking partial children for
        // later. G 100077d0 walks an enclosed subtree entirely by stack.
        unsigned slot = 7 - octant;
        if (!enclosed) slot = !path || covers(cube, child) ? octant : 15 - octant;
        const auto key = (std::uint64_t(slot + 1) << (5 * (levels - 1))) | path;
        first = std::min(first, key);
    }
    return first;
}

float response(const LampHaloLayer& layer, double angular_sum) {
    const float width = 1 - layer.area;
    const float amount = float(angular_sum - width);
    if (amount <= 0) return 0;
    if (amount >= width) return 1;
    return std::pow(amount / width, layer.power);
}
} // namespace

DazzleTextures dazzle_textures(const std::vector<Setting>& light) {
    const auto format = [&](std::string_view key) {
        auto value = text(light, key, "565");
        // HMG treats an explicitly empty format as 8888, not not_defined.
        if (value.empty()) value = "8888";
        return value;
    };
    // G 1003a780 binds two independent requests. G 1003e50a bypasses all
    // centre texture options and reuses the glow when no centre is named.
    DazzleTextures result;
    result.glow = {text(light, "dazzle_texture_name", "testdata/flake.tga"), format("dazzle_texture_format"),
                   {authored_texture_extent(light, "dazzle_texture_width"),
                    authored_texture_extent(light, "dazzle_texture_height")},
                   number(light, "dazzle_texture_use_mipmap", 1) != 0};
    result.centre.name = text(light, "dazzle_centre_texture_name", "");
    if (!result.centre.name.empty()) {
        result.centre.format = format("dazzle_centre_texture_format");
        result.centre.extent = {authored_texture_extent(light, "dazzle_centre_texture_width"),
                                authored_texture_extent(light, "dazzle_centre_texture_height")};
        result.centre.mipmaps = number(light, "dazzle_centre_texture_use_mipmap", 1) != 0;
    }
    return result;
}

void DazzleSelection::load(std::size_t limit, std::size_t carriers) {
    previous_ = {};
    limit_ = limit;
    candidates_.reserve(carriers);
    active_.reserve(limit);
}

std::span<const std::size_t> DazzleSelection::select(const SceneryBounds& cube, std::span<const LampCarrier> carriers,
                                                     std::span<const CourseLamp> lamps) {
    if (cube.low == previous_.low && cube.high == previous_.high) return active_;
    previous_ = cube;
    candidates_.clear();
    active_.clear();
    // G 10004f5f/10005274 withdraw every old hit before enabling any
    // new hit. No old slot can survive this rebuild. Mesh callbacks
    // (1000d5d0) enable a parent only once across its consecutive parts.
    constexpr SceneryBounds root{{-4096, -4096, -4096}, {4096, 6000, 4096}};
    for (const auto& carrier : carriers) {
        const auto order = first_visit(root, 9, carrier.bounds, cube);
        if (order == outside) continue;
        if (!candidates_.empty() && candidates_.back().first == carrier.first_lamp)
            candidates_.back().order = std::min(candidates_.back().order, order);
        else candidates_.push_back({order, carrier.first_lamp, carrier.lamp_count});
    }
    std::ranges::sort(candidates_, [](const Candidate& a, const Candidate& b) {
        return a.order != b.order ? a.order < b.order : a.first < b.first;
    });
    // G 100d72b0 (EU 100d7210), 1003db30: registration precedes any
    // camera-space calculations. Even a bulb behind the eye takes a slot.
    for (const auto& candidate : candidates_) {
        for (auto id = candidate.first; id < candidate.first + candidate.count; ++id) {
            if (active_.size() == limit_) return active_;
            if (has_dazzle_source(lamps[id])) active_.push_back(id);
        }
    }
    return active_;
}

DazzleSizes dazzle_sizes(const LampHalo& halo, glm::vec4 eye) {
    // G 1003c56e–1003c669: the distance ramp includes W but the signed
    // camera-axis cosine normalizes XYZ only. The ramp acts on the centre
    // cosine *before* the cone and power, not on opacity or final size.
    const double x2 = double(eye.x) * eye.x, y2 = double(eye.y) * eye.y, z2 = double(eye.z) * eye.z;
    const float length_squared = float((z2 + y2) + x2);
    if (!length_squared) return {};
    const float facing = float(-eye.z * ride_inverse_root(length_squared));
    // Unlike the Inv_Sqrt argument, the fade comparison has no float spill.
    const double distance_squared = ((x2 + double(eye.w) * eye.w) + z2) + y2;
    float fade = 1;
    if (distance_squared > halo.fade_start_squared) {
        fade = distance_squared >= halo.fade_end_squared ? 0 :
            float((halo.fade_end_squared - distance_squared) / (double(halo.fade_end_squared) - halo.fade_start_squared));
    }
    // G 1003c68d–1003c70e stores the faded centre sum before subtracting
    // the cone width, but keeps the glow sum until after the subtraction.
    const float centre_sum = float(halo.centre.area + double(facing) * fade);
    return {response(halo.glow, double(halo.glow.area) + facing), response(halo.centre, centre_sum)};
}

void DazzleProbes::begin(const render::SceneParams& camera, render::Rect viewport, const LightOcclusion& occlusion) {
    camera_ = &camera;
    viewport_ = viewport;
    occlusion_ = &occlusion;
    rows_.clear();
    packed_ = 0;
    inverse_projection_.reset();
}

void DazzleProbes::append(glm::vec4 clip, float bias) {
    // G 1003bfb9 advances packed vertices only on admission, while
    // 1003c272 advances the read cursor for every source mask byte.
    const bool admitted = std::abs(clip.x) < clip.w && std::abs(clip.y) < clip.w && std::abs(clip.z) < clip.w;
    rows_.push_back({admitted});
    if (!admitted) return;
    auto& row = rows_[packed_++];
    if (!row.admitted) return; // No read for a zero source mask, even if a later marker packed here.

    // G 1003be6f–1003bf2d shifts Z only after admission. A marker
    // clipped by that bias or missed by readback still occupies its packed slot.
    const float z = float((double(clip.z) - bias) / clip.w);
    if (std::abs(z) > 1) return;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    // G 1003c1ca–1003c254 reads one pixel inside the 2x2 marker extending
    // down and right, using the integer viewport midpoint even at odd sizes.
    const auto& v = viewport_;
    const auto px = int(double(x) * .5 * v.w + (v.w / 2) + v.x + 1) - v.x;
    const auto py = int(double(y) * -.5 * v.h + (v.h / 2) + v.y + 1) - v.y;
    if (px < 0 || px >= v.w || py < 0 || py >= v.h) return;
    if (!inverse_projection_) {
        inverse_projection_ = glm::inverse(camera_->projection);
        eye_to_world_ = glm::transpose(glm::mat3(camera_->view));
    }
    const auto p = *inverse_projection_ * glm::vec4((2.f * px + 1) / v.w - 1, 1 - (2.f * py + 1) / v.h, z, 1);
    // Unwritten slots stay false; the original can read old marker or lamp vertices there.
    row.visible = occlusion_->visible(camera_->cameraPosition + eye_to_world_ * (glm::vec3(p) / p.w));
}
} // namespace boarder

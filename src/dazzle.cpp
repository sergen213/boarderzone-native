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
    // G 1003a780 binds independent formats even when the centre name
    // is omitted. G 1003e50a reuses the glow handle in that case.
    DazzleTextures result{text(light, "dazzle_texture_name", "testdata/flake.tga"),
                          text(light, "dazzle_texture_format", "565"),
                          text(light, "dazzle_centre_texture_name", ""), {}};
    if (!result.centre.empty()) result.centre_format = text(light, "dazzle_centre_texture_format", "565");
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
    // G 10004f56/1000526b withdraw the previous query before enabling the
    // new one. Mesh callbacks (1000d5d0) enable the same parent only once,
    // even when several of its consecutive mesh parts occur in the cube.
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
            const auto& glow = lamps[id].halo.glow;
            if (glow.scale.x && glow.scale.y) active_.push_back(id);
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

std::optional<glm::vec3> dazzle_sample(glm::vec4 clip, float bias, const render::Rect& viewport,
                                       const glm::mat4& inverse_projection) {
    // G 1003be6f–1003bf2d tests the unshifted bulb strictly inside all
    // six planes, then subtracts bias from clip Z, *before* dividing by W.
    if (std::abs(clip.x) >= clip.w || std::abs(clip.y) >= clip.w || std::abs(clip.z) >= clip.w) return {};
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    // The marker itself is drawn with all six clip planes (G 1003c01e).
    const float z = float((double(clip.z) - bias) / clip.w);
    if (std::abs(z) > 1) return {};
    // G 1003c1ca–1003c254 reads one pixel inside the 2x2 marker extending
    // down and right. The viewport midpoint uses integer division even on
    // odd-sized targets. Trace through the centre of that actual pixel.
    const auto px = int(double(x) * .5 * viewport.w + (viewport.w / 2) + viewport.x + 1) - viewport.x;
    const auto py = int(double(y) * -.5 * viewport.h + (viewport.h / 2) + viewport.y + 1) - viewport.y;
    if (px < 0 || px >= viewport.w || py < 0 || py >= viewport.h) return {};
    const auto p = inverse_projection * glm::vec4((2.f * px + 1) / viewport.w - 1,
                                                  1 - (2.f * py + 1) / viewport.h, z, 1);
    return glm::vec3(p) / p.w;
}
} // namespace boarder

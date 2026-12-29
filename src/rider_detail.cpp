#include "rider_detail.hpp"
#include "scenery_detail.hpp"
#include "surrender/hx.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace boarder {
void RiderDetail::add(const surrender::Mesh& mesh, float uniform_scale, float pixels) {
    if (count == levels.size()) throw std::runtime_error("Too many rider skin levels");

    // HMG 10002e10: only referenced raw HX positions reach SR. The skin
    // axis permutation preserves the sphere; the HX affine is not applied.
    SceneryBounds bounds;
    std::vector<bool> used(mesh.positions.size());
    std::vector<glm::vec3> positions;
    positions.reserve(mesh.positions.size());
    for (const auto& face : mesh.triangles) {
        for (const auto index : face) {
            if (used[index]) continue;
            used[index] = true;
            const auto& p = mesh.positions[index];
            bounds.include(positions.emplace_back(p[0], p[1], p[2]));
        }
    }
    levels[count++] = {scenery_radius(positions, bounds.center()) * uniform_scale, pixels};
}

std::optional<unsigned> RiderDetail::select(float projection_pixels, glm::vec3 rider, glm::vec3 eye) const {
    // HTL 100054a0 keeps the differences wide. G 1008de8f rounds
    // the squared norm before taking the square root.
    const auto v = glm::dvec3(rider) - glm::dvec3(eye);
    const float squared = float(v.z * v.z + v.y * v.y + v.x * v.x);
    const float distance = float(std::sqrt(double(squared)));

    // HMG 1001aa10/1001aa80: first covering level in stable distance order.
    // Compare rounded G 100d33c0 cutoffs directly, retaining the first tie.
    std::optional<unsigned> selected;
    float best = std::numeric_limits<float>::infinity();
    for (unsigned i = 0; i < count; ++i) {
        const auto& level = levels[i];
        const float cutoff = level.pixels == 0 ? std::numeric_limits<float>::infinity() :
            float(double(projection_pixels) * level.radius / level.pixels - 1.);
        if (cutoff >= distance && (!selected || cutoff < best)) {
            selected = i;
            best = cutoff;
            if (best == distance) break;
        }
    }
    return selected;
}
} // namespace boarder

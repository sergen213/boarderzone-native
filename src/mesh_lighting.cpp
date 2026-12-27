#include "mesh_lighting.hpp"
#include "ground_shadows.hpp"
#include "ride_forces.hpp"

#include <algorithm>
#include <cmath>

namespace boarder {
namespace {
// srVP_Generic +204 (10002fe0): a single direction against many normals.
// The x87 products and sums stay wide until the per-vertex weight is stored.
float directional_dot(glm::vec3 direction, glm::vec3 normal) {
    return float(double(direction.x) * normal.x + double(direction.z) * normal.z + double(direction.y) * normal.y);
}

float vertex_weight(glm::vec3 delta, glm::vec3 normal) {
    // +200 stores Y²+Z²+X², while +218 independently normalizes using
    // X²+Z²+Y². The square root sees the unrounded sum.
    const glm::dvec3 offset(delta);
    const auto square = offset * offset;
    const float distance2 = float(square.y + square.z + square.x);
    if (distance2 == 0) return 0;
    const glm::vec3 direction(offset * (1.0 / std::sqrt(square.x + square.z + square.y)));
    const float incidence = float(double(direction.y) * normal.y + double(direction.z) * normal.z +
                                  double(direction.x) * normal.x);
    return std::clamp(incidence / distance2, 0.f, 1.f);
}
} // namespace

MeshCoefficients mesh_coefficients(const Settings& settings, unsigned lod) {
    // M 1000dae0, 10013f20, 100120b4. The suffix is the authored slot,
    // even if an intermediate mesh is missing.
    const auto prefix = "lod_" + std::to_string(lod);
    return {number(settings, prefix + "_ambient_coeff", 1), number(settings, prefix + "_sun_coeff", 1),
            number(settings, prefix + "_face_to_sun", 0) != 0, vector3(settings, prefix + "_base_color", glm::vec3(0))};
}

std::uint32_t vertex_color(glm::vec3 rgb) {
    // srVP slot 0x27c truncates after scaling by 255 (Generic 100050c0, KNI 10015010).
    const auto channel = [](float value) { return std::uint32_t(255.f * std::clamp(value, 0.f, 1.f)); };
    return 0xff000000u | channel(rgb.r) | (channel(rgb.g) << 8) | (channel(rgb.b) << 16);
}

MeshShadowVolume::MeshShadowVolume(const GroundShadows& shadows, const HeightField& grid,
                                   std::span<const glm::vec3> positions) {
    // G 10049720..10049783: the bounds cover one batch of transformed vertices.
    auto low = high_ = positions.front();
    for (const auto& position : positions.subspan(1)) {
        low = glm::min(low, position);
        high_ = glm::max(high_, position);
    }
    for (int axis = 0; axis < 3; ++axis)
        if (low[axis] != high_[axis]) inverse_extent_[axis] = 1.f / (high_[axis] - low[axis]);
    // G 10130f70, 101313d0: Z changes fastest, then Y, then X.
    for (unsigned i = 0; i < corners_.size(); ++i)
        corners_[i] = shadows.volume_visibility(grid, i & 4 ? high_.x : low.x,
                                                i & 2 ? high_.y : low.y, i & 1 ? high_.z : low.z);
}

float MeshShadowVolume::visibility(glm::vec3 position) const {
    // G 10131540/10131570 (EU 101314a0/101314d0) uses distances
    // from the high corner and blends each four-value slice by Y then Z.
    const auto weight = (high_ - position) * inverse_extent_;
    const auto slice = [&](unsigned i) {
        const float a = corners_[i] + weight.y * (corners_[i + 1] - corners_[i]);
        const float b = corners_[i + 2] + weight.y * (corners_[i + 3] - corners_[i + 2]);
        return a + weight.z * (b - a);
    };
    return weight.x * slice(0) + (1.f - weight.x) * slice(4);
}

void MeshLighting::reset(Path path, const MeshCoefficients& coefficients, glm::vec3 ambient, glm::vec3 to_sun,
                         glm::vec3 sunlight, glm::vec3 origin, float radius) {
    path_ = path;
    origin_ = origin;
    radius_ = radius;
    points_.clear();
    ambient_ = ambient * coefficients.ambient;
    // G 10049788 skips the entire add if any channel is zero. The
    // precomputed polygon path (10048c35) has no such test.
    if (path != Path::Static && (ambient_.r == 0 || ambient_.g == 0 || ambient_.b == 0)) ambient_ = {};
    base_ = coefficients.base;
    sun_ = {to_sun, sunlight * coefficients.sun};
    if (coefficients.face_to_sun) {
        base_ += sun_.color;
        sun_.color = {};
    }
}

void MeshLighting::add_lamp(glm::vec3 position, glm::vec3 color, float range, float intensity) {
    // G 1000c830 tests the whole model sphere, not each vertex or the camera.
    const auto delta = position - origin_;
    // G 1000c885: only Y² and Z² spill before the range comparison.
    const double x2 = double(delta.x) * delta.x;
    const float y2 = delta.y * delta.y, z2 = delta.z * delta.z;
    const double distance2 = x2 + y2 + z2;
    const double reach = double(radius_) + range;
    if (distance2 > reach * reach) return;
    if (path_ == Path::Rider) {
        // G 1000c91e/1000c964: attenuate before rounding the root argument.
        if (distance2 == 0) return;
        const double inverse = ride_inverse_root(float((double(y2) + z2) + x2));
        points_.push_back({glm::vec3(glm::dvec3(delta) * inverse),
                           glm::vec3(glm::dvec3(color) * (intensity / distance2))});
    } else {
        points_.push_back({position, color * intensity});
    }
}

glm::vec3 MeshLighting::sample(glm::vec3 position, glm::vec3 normal, float visibility) const {
    // G 10049711..10049812: the volume attenuates base and sun, not ambient or lamps.
    const auto sun = sun_.color * directional_dot(sun_.vector, normal);
    auto rgb = (glm::max(sun, glm::vec3(0)) + base_) * visibility + ambient_;
    for (const auto& point : points_) {
        const float weight = path_ == Path::Rider ? std::max(0.f, directional_dot(point.vector, normal))
                                                  : vertex_weight(point.vector - position, normal);
        // srVP_Generic +1a4 (10004300) rounds once per lamp, after the add.
        rgb = glm::vec3(glm::dvec3(rgb) + glm::dvec3(point.color) * double(weight));
    }
    return rgb;
}
} // namespace boarder

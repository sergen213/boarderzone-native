#include "mesh_lighting.hpp"
#include "ground_shadows.hpp"

#include <algorithm>
#include <cmath>

namespace boarder {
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
    const float distance2 = glm::dot(delta, delta);
    if (distance2 > (radius_ + range) * (radius_ + range)) return;
    if (path_ == Path::Rider) {
        // G 1008e09e/1008e100: one incoming direction and intensity per model.
        if (distance2 > 0) points_.push_back({delta / std::sqrt(distance2), color * (intensity / distance2)});
    } else {
        points_.push_back({position, color * intensity});
    }
}

glm::vec3 MeshLighting::sample(glm::vec3 position, glm::vec3 normal, float visibility) const {
    // G 10049711..10049812: the volume attenuates base and sun, not ambient or lamps.
    auto rgb = (glm::max(sun_.color * glm::dot(sun_.vector, normal), glm::vec3(0)) + base_) * visibility + ambient_;
    for (const auto& point : points_) {
        if (path_ == Path::Rider) {
            rgb += point.color * std::max(0.f, glm::dot(point.vector, normal));
        } else {
            // G 1000cab5–1000cb6f: clamp the scalar before multiplying by lamp RGB and intensity.
            const auto delta = point.vector - position;
            const float distance2 = glm::dot(delta, delta);
            if (distance2 > 0) {
                const float incidence = glm::dot(delta / std::sqrt(distance2), normal);
                rgb += point.color * std::clamp(incidence / distance2, 0.f, 1.f);
            }
        }
    }
    return rgb;
}
} // namespace boarder

#include "course_view.hpp"
#include "replay_transform.hpp"
#include "surface.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {

glm::mat4 projection(int width, int height, float vertical_fov, float far_clip) {
    if (width <= 0 || height <= 0 || !(vertical_fov >= 20 && vertical_fov <= 120))
        throw std::runtime_error("Invalid camera dimensions or vertical FOV");
    // The game checks the interval before srCamera can reorder its ends.
    if (!(far_clip > original_near_clip) || !std::isfinite(far_clip))
        throw std::runtime_error("Invalid camera clip range");

    // The stock scenes specify the plane, not a rounded angle. Preserve
    // its height and expand the width with the viewport aspect ratio.
    const double half_height = vertical_fov == original_vertical_fov
        ? .75 : std::tan(glm::radians(double(vertical_fov)) * .5);
    const double half_width = half_height * width / height;

    // srGERD 1002b460: the near distance cancels in the centered X/Y
    // scales. Keep the depth ratios in double until the matrix stores.
    const double near_distance = original_near_clip, far_distance = far_clip;
    const double range = far_distance - near_distance;
    return {{float(1 / half_width), 0, 0, 0},
            {0, float(1 / half_height), 0, 0},
            {0, 0, float(-(far_distance + near_distance) / range), -1},
            {0, 0, float(-2 * far_distance * near_distance / range), 0}};
}

CameraPose follow_recording(std::span<const TrackPoint> points, double sample, const HeightField& grid,
                            const FollowCamera& camera) {
    if (points.empty() || !std::isfinite(sample)) throw std::runtime_error("Invalid recorded camera sample");
    auto position = [&](double at) {
        if (!camera.smooth) return position_at(points, at);
        // Symmetric five-tap filter in replay time. Seeking and changing FPS
        // visit exactly the same positions, including near both endpoints.
        return (position_at(points, at - 12) + position_at(points, at + 12) +
                4.f * (position_at(points, at - 6) + position_at(points, at + 6)) +
                6.f * position_at(points, at)) / 16.f;
    };
    const auto anchor = position(sample);
    // Use a symmetric interval so seeking gives the same heading as continuous
    // playback. Expand through the stationary countdown and post-finish hold.
    glm::vec3 tangent(0, 0, 1);
    for (int span : {25, 100, 400, 800}) {
        const auto movement = position(sample + span) - position(sample - span);
        if (movement.x * movement.x + movement.z * movement.z > 0.01f) {
            tangent = glm::normalize(movement);
            break;
        }
    }
    const glm::vec3 right = glm::normalize(glm::cross(tangent, glm::vec3(0, -1, 0)));
    const glm::vec3 down = glm::cross(tangent, right);
    const glm::mat3 basis(right, down, tangent);
    auto eye = anchor + basis * camera.offset;
    const auto ground = surface_height(grid, eye.x, eye.z);
    eye.y = std::min(eye.y, float(ground) - camera.minimum_height);
    auto target = anchor + basis * camera.target;
    if (camera.smooth) {
        // Eye clearance alone is insufficient when a crest separates camera
        // and target. Raise the sightline by the smallest sampled clearance.
        const float clearance = std::max(0.15f, camera.minimum_height);
        target.y = std::min(target.y, float(surface_height(grid, target.x, target.z)) - clearance);
        float rise = 0;
        for (int i = 1; i < 16; ++i) {
            const auto along = glm::mix(eye, target, i / 16.f);
            rise = std::max(rise, along.y + clearance - float(surface_height(grid, along.x, along.z)));
        }
        eye.y -= rise;
        target.y -= rise;
    }
    const auto look = target - eye;
    const auto direction = look.x * look.x + look.z * look.z > 1e-6f ? glm::normalize(look) : tangent;
    return {eye, direction};
}
} // namespace boarder

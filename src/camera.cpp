#include "course_view.hpp"
#include "follow_camera.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
#include "surface.hpp"
#include "trajectory.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
class RecordingCameraWindow {
public:
    RecordingCameraWindow(std::span<const TrackPoint> points, double sample)
        : points_(points), first_(std::size_t(replay_display_tick(clamped(sample)))), last_(first_) {}

    glm::vec3 operator()(double at) {
        const auto first_needed = std::size_t(clamped(at - 12));
        const auto last_needed = std::size_t(std::ceil(clamped(at + 12)));
        // Both filter taps and heading probes stop at the cut nearest the
        // current sample. Grow only as far as this frame needs, not the path.
        while (first_ > first_needed && !recording_cut(points_, first_ - 1)) --first_;
        while (last_ < last_needed && !recording_cut(points_, last_)) ++last_;
        const auto position = [&](double sample) {
            return position_at(points_, std::clamp(sample, double(first_), double(last_)));
        };
        if (at + 12 <= double(first_) || at - 12 >= double(last_)) return position(at);
        return (position(at - 12) + position(at + 12) +
                4.f * (position(at - 6) + position(at + 6)) + 6.f * position(at)) / 16.f;
    }

private:
    double clamped(double at) const { return std::clamp(at, 0.0, double(points_.size() - 1)); }

    std::span<const TrackPoint> points_;
    std::size_t first_, last_;
};

int terrain_sightline_steps(glm::vec3 eye, glm::vec3 target, const HeightField& ground) {
    const auto delta = target - eye;
    const float span = std::max(std::abs(delta.x), std::abs(delta.z));
    // The stock distances need few probes. On a long sightline the interval
    // must follow the terrain cell size or it can step over a sharp crest.
    return int(std::clamp(std::ceil(4.f * span / ground.spacing), 16.f, 256.f));
}
} // namespace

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

double smooth_chase_sample(std::span<const TrackPoint> points, double sample) {
    const auto pair = named_pair(points.size(), sample);
    if (pair.current != pair.next && recording_cut(points, pair.current)) return double(pair.current);
    // If the display cursor snapped onto the destination, give the rider
    // that same exact tick even when it uses Classic instead of Smooth Rider.
    if (sample < double(pair.current) && pair.current && recording_cut(points, pair.current - 1))
        return double(pair.current);
    return sample;
}

CameraPose follow_recording(std::span<const TrackPoint> points, double sample, const HeightField& grid,
                            const FollowCamera& camera) {
    if (points.empty() || !std::isfinite(sample)) throw std::runtime_error("Invalid recorded camera sample");
    sample = std::clamp(sample, 0.0, double(points.size() - 1));
    if (camera.smooth) sample = smooth_chase_sample(points, sample);
    const auto path_frame = [sample](auto&& position) {
        const auto anchor = position(sample);
        // Expand through the stationary countdown and post-finish hold.
        // The camera depends only on replay time, never the previous frame.
        for (int span : {25, 100, 400, 800}) {
            const auto after = position(sample + span);
            const auto movement = after - position(sample - span);
            if (movement.x * movement.x + movement.z * movement.z > 0.01f)
                return std::pair{anchor, glm::normalize(movement)};
        }
        return std::pair{anchor, glm::vec3(0, 0, 1)};
    };
    const auto [anchor, tangent] = camera.smooth
        ? path_frame(RecordingCameraWindow(points, sample))
        : path_frame([points](double at) { return position_at(points, at); });
    const glm::vec3 right = glm::normalize(glm::cross(tangent, glm::vec3(0, -1, 0)));
    const glm::vec3 down = glm::cross(tangent, right);
    const glm::mat3 basis(right, down, tangent);
    auto eye = anchor + basis * camera.offset;
    const auto ground = surface_height(grid, eye.x, eye.z);
    eye.y = std::min(eye.y, float(ground - camera.minimum_height));
    auto target = anchor + basis * camera.target;
    if (camera.smooth) {
        // Eye clearance alone is insufficient when a crest separates camera
        // and target. Lift both ends so the heading keeps its pitch.
        const float clearance = std::max(0.15f, camera.minimum_height);
        target.y = std::min(target.y, float(surface_height(grid, target.x, target.z)) - clearance);
        const int steps = terrain_sightline_steps(eye, target, grid);
        float rise = std::max(0.f, eye.y + clearance - float(ground));
        for (int i = 1; i < steps; ++i) {
            const auto along = glm::mix(eye, target, float(i) / steps);
            rise = std::max(rise, along.y + clearance - float(surface_height(grid, along.x, along.z)));
        }
        eye.y -= rise;
        target.y -= rise;
    }
    const auto look = target - eye;
    const auto direction = look.x * look.x + look.z * look.z > 1e-6f ? glm::normalize(look) : tangent;
    return {eye, direction};
}

ChasePose frame_rider(glm::vec3 eye, glm::vec3 rider, const HeightField& ground, const glm::mat4& projection) {
    // Fit the same 1.3-unit envelope as the rider broad phase. The limiting
    // half-angle is vertical on wide displays and horizontal on narrow ones.
    const float cotangent = std::max(projection[0][0], projection[1][1]);
    const float minimum = 1.3f * std::sqrt(1.f + cotangent * cotangent);
    auto offset = eye - rider;
    if (offset.x * offset.x + offset.z * offset.z < 1e-6f) offset = glm::vec3(0, 0, -1);
    // Do not start below the target: lifting over a ridge must never shrink
    // the distance used for the fit.
    offset.y = std::min(offset.y, 0.f);
    eye = rider + offset * std::max(1.f, minimum / glm::length(offset));

    const int steps = terrain_sightline_steps(eye, rider, ground);
    float rise = 0;
    for (int i = 0; i < steps; ++i) {
        const float toward_eye = float(steps - i) / steps;
        const auto point = glm::mix(rider, eye, toward_eye);
        const float surface = float(surface_height(ground, point.x, point.z));
        // Lift only the eye, keeping the rider centered. At the very end
        // allow rider contact rather than amplifying it into a large crane-up.
        rise = std::max(rise, (point.y - surface) / std::max(toward_eye, 1.f / 16) + .15f);
    }
    eye.y -= rise;
    return {eye, glm::normalize(rider - eye), 0};
}
} // namespace boarder

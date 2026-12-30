#include "follow_camera.hpp"
#include "replay_clock.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
constexpr glm::vec3 downhill{0, 0, 1};
constexpr glm::vec3 up{0, -1, 0};

float squared_length(glm::vec3 value) {
    return float(double(value.z) * value.z + double(value.y) * value.y + double(value.x) * value.x);
}

glm::vec3 unit(glm::vec3 value) {
    return glm::vec3(glm::dvec3(value) * ride_inverse_root(squared_length(value)));
}

// G 10014230: an all-zero previous vector bypasses the filter, including
// after a return to zero. Only the inputs and output are float stores.
glm::vec3 filtered(glm::vec3 previous, glm::vec3 input, glm::vec3 weight) {
    if (previous == glm::vec3(0)) return input;
    return glm::vec3(glm::dvec3(input) * glm::dvec3(weight) +
                     glm::dvec3(previous) * glm::dvec3(1.f - weight));
}
} // namespace

glm::mat4 camera_view_matrix(const ChasePose& pose) {
    // G 1001407b..100140bd builds the banked basis from the retained
    // direction. Adding the eye before deriving that direction loses bits.
    const auto forward = glm::normalize(pose.forward);
    auto right = glm::normalize(glm::cross(forward, up));
    auto vertical = glm::cross(right, forward);
    if (pose.roll != 0) {
        const float sine = std::sin(pose.roll), cosine = std::cos(pose.roll);
        const auto level_right = right;
        right = level_right * cosine - vertical * sine;
        vertical = vertical * cosine + level_right * sine;
    }
    return {{right.x, vertical.x, -forward.x, 0},
            {right.y, vertical.y, -forward.y, 0},
            {right.z, vertical.z, -forward.z, 0},
            {-glm::dot(right, pose.eye), -glm::dot(vertical, pose.eye), glm::dot(forward, pose.eye), 1}};
}

Settings read_observer_settings(const Installation& game) {
    constexpr auto path = "data/general/observer_config.txt";
    const auto& files = game.files();
    if (const auto file = files.find(path); file != files.end()) return read_settings(file->second);

    // G 100101b0 constructs the observer defaults before opening its overrides.
    std::cerr << "Missing observer configuration: " << path << "; using defaults\n";
    return {};
}

float sightline_rise(glm::vec3 eye, glm::vec3 rider, const HeightField& ground) {
    float rise = 0;
    for (int i = 0; i < 16; ++i) {
        const float toward_eye = (16 - i) / 16.f;
        const auto point = glm::mix(rider, eye, toward_eye);
        const float surface = float(surface_height(ground, point.x, point.z));
        // Lift only the eye: a nearer crest needs less displacement.
        rise = std::max(rise, (point.y - surface) / toward_eye + .15f);
    }
    return rise;
}

// G 100109c0 seeds each camera before reading its block. Missing filter
// coefficients take the current sample in full, not the preceding view's history.
ChaseCamera::ChaseCamera(const Settings& camera, float distance)
    : offset_(vector3(camera, "offset")), target_(vector3(camera, "target_offset", glm::vec3(0))),
      observer_weight_(vector3(camera, "filter_coef_observer", glm::vec3(1))),
      target_weight_(vector3(camera, "filter_coef_target", glm::vec3(1))),
      minimum_height_(number(camera, "min_height", 1)), direction_fade_(number(camera, "direction_fade", .1f)),
      safe_distance_(number(camera, "safe_distance", .1f)), roll_scale_(number(camera, "roll_scale", .1f)),
      roll_max_(number(camera, "roll_max", .8f)), roll_weight_(number(camera, "filter_coef_roll", 1)) {
    // Distance is the viewer's optional Z multiplier; stock uses one.
    offset_.z *= distance;
    // G 100135d4: unlike normalization, the radius adds X² to Z² first.
    const auto square = glm::dvec3(offset_) * glm::dvec3(offset_);
    radius_ = std::sqrt(float(square.z + square.x + square.y));
    if (find_setting(camera, "parent_bone") || !(radius_ > 0 && std::isfinite(radius_)) || roll_max_ < 0)
        throw std::runtime_error("Expected an unparented chase camera with a nonzero offset and valid roll limit");
}

CameraVelocity::CameraVelocity(const Settings& observer) {
    // G 1001007e, 100104e0: truncate seconds * 100 before allocating 12-byte samples.
    const double ticks = double(number(observer, "velocity_filter", .1f)) * 100;
    if (ticks < 0 || ticks > std::numeric_limits<int>::max() / 12)
        throw std::runtime_error("Invalid chase camera velocity filter duration");
    window_size_ = std::size_t(ticks);
}

void CameraVelocity::reset() {
    history_.samples.clear();
    history_.next = 0;
}

glm::vec3 CameraVelocity::restore(const CameraVelocityHistory& history) {
    const auto count = history.samples.size();
    if (count > window_size_ ||
        (count < window_size_ || count == 0 ? history.next != count : history.next >= count) ||
        std::ranges::any_of(history.samples, [](glm::vec3 v) {
            return !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z);
        }))
        throw std::runtime_error("Invalid camera velocity history");
    history_ = history;
    return average();
}

void ChaseCamera::reset() {
    heading_ = downhill;
    observer_ = look_ = eye_ = glm::vec3(0);
    roll_ = 0;
}

glm::vec3 CameraVelocity::update(glm::vec3 velocity) {
    if (!window_size_) return glm::vec3(0);
    if (history_.samples.size() < window_size_) history_.samples.push_back(velocity);
    else history_.samples[history_.next] = velocity;
    if (++history_.next == window_size_) history_.next = 0;
    return average();
}

glm::vec3 CameraVelocity::average() const {
    if (history_.samples.empty()) return glm::vec3(0);
    // G 100142d0: sum in physical slot order, including initially zero
    // slots in the divisor. Rotating the slots can change float rounding.
    glm::vec3 sum(0);
    for (const auto& sample : history_.samples) sum += sample;
    return glm::vec3(glm::dvec3(sum) * (1.0 / window_size_));
}

glm::vec3 ChaseCamera::direction(glm::vec3 mean) {
    // G 10013338–100134e6: direction_fade is a threshold, NOT a divisor.
    // The blend can extrapolate: its weights are speed² and 1 - speed².
    const float squared = squared_length(mean);
    if (squared < double(direction_fade_) * direction_fade_)
        mean = glm::vec3(glm::dvec3(mean) * double(squared) + glm::dvec3(downhill) * double(1.f - squared));
    const auto direction = mean == glm::vec3(0) ? downhill : unit(mean);
    if (double(direction.x) * direction.x + double(direction.z) * direction.z >= double(safe_distance_) * safe_distance_)
        heading_ = direction;
    return heading_;
}

ChasePose ChaseCamera::step(glm::vec3 position, glm::vec3 mean_velocity, const HeightField& terrain) {
    // G 100134e6–100136ab: basis columns are right, down and travel.
    const auto travel = direction(mean_velocity);
    const auto right = unit(glm::cross(travel, up));
    const auto down = glm::vec3(glm::cross(glm::dvec3(travel), glm::dvec3(right)));
    const glm::dmat3 basis(right, down, travel);
    // HTL 100058f0 sums the observer components in a different order
    // from the target's multiply-add (100021d0). Round only the result.
    const auto side = basis[0] * double(offset_.x);
    const auto vertical = basis[1] * double(offset_.y);
    const auto along = basis[2] * double(offset_.z);
    const glm::vec3 desired(along.x + vertical.x + side.x,
                            along.y + side.y + vertical.y,
                            along.z + side.z + vertical.z);
    observer_ = filtered(observer_, unit(desired), observer_weight_);

    // G 100136b0–10013860: clearance corrects the scaled, filtered offset
    // BEFORE restoring the radius. The corrected offset isn't filter history.
    auto offset = observer_ * radius_;
    // G 10013750 -> 10014200 -> 100c8e30 samples only the terrain
    // under the candidate eye, not scenery or the line to the rider.
    const auto ground = ride_surface_height(terrain, position.x + offset.x, position.z + offset.z);
    const double highest_y = ground - minimum_height_;
    if (float(position.y + double(observer_.y) * radius_) > highest_y)
        offset.y = float(highest_y - position.y);
    if (offset != glm::vec3(0))
        eye_ = glm::vec3(glm::dvec3(position) + glm::dvec3(unit(offset)) * double(radius_));

    // G 10013860–10013a45: the second filter tracks a unit line of sight,
    // not the target's world position. Normalize again only for presentation.
    const auto target = glm::vec3(basis * glm::dvec3(target_) + glm::dvec3(position));
    const auto view = target == eye_ ? downhill : target - eye_;
    look_ = filtered(look_, unit(view), target_weight_);
    const auto forward = unit(look_);

    // G 100143b0 and 10013a45: project travel onto camera right, clamp
    // before filtering. Only the X component of the roll filter is used.
    const auto lateral = glm::cross(unit(forward), up);
    const double inverse_length = ride_inverse_root(squared_length(lateral));
    // At 1001446c Z spills to float; X stays on the x87 stack. Y is zero.
    const double bank = double(float(lateral.z * inverse_length)) * travel.z + lateral.x * inverse_length * travel.x;
    const double raw = bank * roll_scale_;
    // G 10014492–100144b8: a vertical view gives an unordered bank
    // (zero lateral vector). The lower-limit comparison takes that case.
    const float roll = raw >= -roll_max_ ? float(std::min(raw, double(roll_max_))) : -roll_max_;
    roll_ = roll_ == 0 ? roll : float(double(roll) * roll_weight_ + double(roll_) * (1.f - roll_weight_));
    // G 10013a9e stores the filter unchanged. G 1001407b..100140bd
    // postmultiplies [right, up, forward] by Rz(roll), so the view
    // projects level right with -sin(roll). FPS already measures that bank.
    return {eye_, forward, -roll_};
}

FirstPersonCamera::FirstPersonCamera(const Settings& camera)
    : offset_(vector3(camera, "offset", glm::vec3(0))),
      observer_weight_(vector3(camera, "filter_coef_observer", glm::vec3(1))),
      target_weight_(vector3(camera, "filter_coef_target", glm::vec3(1))),
      minimum_height_(number(camera, "min_height", 1)) {}

void FirstPersonCamera::reset() {
    marker_phase_ = 0;
    local_up_ = look_ = glm::vec3(0);
}

ChasePose FirstPersonCamera::step(glm::vec3 position, const glm::mat3& rotation, glm::vec3 mean_velocity,
                                  bool airborne, const HeightField& terrain) {
    // G 10012937: use the shifted root and animated head, without filtering
    // translation. The two filters act on directions in different spaces.
    const glm::dmat3 basis(rotation);
    glm::vec3 eye(basis * glm::dvec3(markers_.head) + glm::dvec3(position));
    const float height = float(ride_surface_height(terrain, eye.x, eye.z) - eye.y);
    const auto motion = mean_velocity == glm::vec3(0) ? downhill : mean_velocity;

    // G 1007bea4, 1008f400, 10012983: corners 0,1,3 yield +X and
    // +Z in board-local axes. Their cross product is the local up axis.
    glm::vec3 aim;
    if (airborne && height > .5f) {
        // G 10012d3d: shoulder order controls which end leads in flight.
        auto along = downhill;
        if (markers_.left_shoulder.z < markers_.right_shoulder.z) along.z = -1;
        along.y = float(std::clamp(float(height * .05f), 0.f, 1.f) * .25 * motion.y);
        aim = glm::vec3(basis * glm::dvec3(along));
    } else {
        const auto along = glm::dot(glm::dvec3(rotation[2]), glm::dvec3(motion)) < 0 ? -rotation[2] : rotation[2];
        aim = along + unit(motion);
    }
    look_ = filtered(look_, unit(aim), target_weight_);
    const auto forward = unit(look_);

    // G 10012b89, 10013034: remove longitudinal lean before filtering
    // the local head-to-spine tilt. Reconstruct roll after world placement.
    auto tilt = up + markers_.head - markers_.spine;
    tilt.z = 0;
    local_up_ = filtered(local_up_, unit(unit(tilt)), observer_weight_);
    const auto vertical = unit(glm::vec3(basis * glm::dvec3(unit(local_up_))));
    const auto right = unit(glm::cross(forward, vertical));
    const auto camera_up = unit(glm::cross(right, forward));
    const auto level_right = glm::cross(forward, up);
    const auto roll = std::atan2(glm::dot(camera_up, level_right), glm::dot(camera_up, glm::cross(level_right, forward)));
    eye += glm::mat3(right, camera_up, forward) * offset_;
    eye.y = std::min(eye.y, float(ride_surface_height(terrain, eye.x, eye.z) - minimum_height_));
    return {eye, forward, roll};
}

RecordedChaseCamera::RecordedChaseCamera(std::span<const TrackPoint> points, const HeightField& terrain,
                                         const Settings& camera, const Settings& observer, float distance)
    : points_(points), terrain_(terrain), velocity_(observer), camera_(std::in_place_type<ChaseCamera>, camera, distance) {
    if (points.empty()) throw std::runtime_error("Empty chase camera recording");
}

RecordedChaseCamera::RecordedChaseCamera(const Trajectory& recording, PoseSampler& sampler, const HeightField& terrain,
                                         const Settings& camera, const Settings& observer)
    : points_(recording.points), terrain_(terrain), velocity_(observer), camera_(std::in_place_type<FirstPersonCamera>, camera),
      recording_(&recording), sampler_(&sampler) {
    if (points_.empty() || recording.orientations.size() != points_.size() || recording.no_contact.size() != points_.size())
        throw std::runtime_error("First person requires a rider and a v5 recording");
}

ChasePose RecordedChaseCamera::sample(double at) {
    // Use the same stored cursor as the Classic rider pose. At an exact
    // odd tick the recorder's pair ends on the tick instead of starting
    // there; neither form should advance the camera beyond that tick.
    const auto pair = replay_pair(points_.size(), at);
    const auto first = pair.fraction == 1 ? pair.next : pair.current;
    const auto last = pair.fraction == 0 ? first : pair.next;
    if (next_ > first + 2) {
        velocity_.reset();
        std::visit([](auto& camera) { camera.reset(); }, camera_);
        next_ = 0;
    }
    while (next_ <= last) {
        const auto& point = points_[next_];
        const glm::vec3 position(point.x, point.y, point.z);
        const auto mean_velocity = velocity_.update(replay_velocity(points_, next_));
        previous_ = current_;
        if (auto* head = std::get_if<FirstPersonCamera>(&camera_)) {
            // G 10080140 -> 1009f300 fetches the target record, not the
            // current motion sample. G 1008d6e0 publishes it at phase zero;
            // G 1008eb70 advances the hidden model's ten-tick phase.
            head->update_markers([&] {
                return sampler_->recorded_head_markers(std::min(next_ + 1, points_.size() - 1));
            });
            current_ = head->step(position, recording_->orientations[next_], mean_velocity, recording_->no_contact[next_], terrain_);
        } else {
            current_ = std::get<ChaseCamera>(camera_).step(position, mean_velocity, terrain_);
        }
        ++next_;
    }
    // An exact seek (including an Enhanced hold) uses its complete pose.
    // A recent fractional preview may already have cached the following pose.
    if (first == last) return next_ == first + 1 ? current_ : previous_;
    const float fraction = pair.fraction;
    // An inverted rider can cross the signed angle seam within one tick.
    auto roll = glm::mix(previous_.roll, current_.roll, fraction);
    if (first_person() && std::abs(current_.roll - previous_.roll) > glm::pi<float>())
        roll = previous_.roll + std::remainder(current_.roll - previous_.roll, glm::two_pi<float>()) * fraction;
    const auto forward = glm::mix(previous_.forward, current_.forward, fraction);
    // An exact reversal has no blended bearing at its midpoint. Hold the
    // preceding bearing there rather than submit a non-finite view matrix.
    return {glm::mix(previous_.eye, current_.eye, fraction),
            forward == glm::vec3(0) ? previous_.forward : glm::normalize(forward), roll};
}
} // namespace boarder

#include "replay_director.hpp"
#include "live_ride.hpp"
#include "replay_clock.hpp"
#include "review_actor.hpp"
#include "review_clock.hpp"
#include "ride_forces.hpp"
#include "ride_surface.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace boarder {
namespace {
// G 1000bae0: _ftol truncates the counter, not the divisor of the slope.
int duration_ticks(double ticks) {
    if (ticks > std::numeric_limits<int>::max()) throw std::runtime_error("Invalid replay camera duration");
    return ticks > 0 ? int(ticks) : 0;
}

double distance_squared(glm::vec3 a, glm::vec3 b) {
    const auto delta = glm::dvec3(a) - glm::dvec3(b);
    return delta.z * delta.z + delta.y * delta.y + delta.x * delta.x;
}

glm::vec3 unit(glm::vec3 direction) {
    const auto v = glm::dvec3(direction);
    return glm::vec3(v * ride_inverse_root(float(v.z * v.z + v.y * v.y + v.x * v.x)));
}
} // namespace

ReplayDirector::ReplayDirector(const HeightField& terrain, const Settings& objects, bool enhanced)
    : terrain_(terrain), enhanced_(enhanced) {
    const auto curve = [](glm::vec3 keys) {
        const double ticks = double(keys.z) * 100;
        const int count = duration_ticks(ticks);
        return Curve{keys.x, count ? float((double(keys.y) - keys.x) / ticks) : 0.f, count};
    };
    for (const auto& object : objects) {
        if (object.name.size() != 6 || resource_key(object.name) != "camera") continue;
        const auto& settings = object.children;
        // G 100d3650, 10021691: default loc to zero and ground it before adding offset.
        auto anchor = vector3(settings, "loc", glm::vec3(0));
        anchor.y = float(ride_surface_height(terrain, anchor.x, anchor.z));
        anchor += vector3(settings, "offset", glm::vec3(0));

        const float type = number(settings, "camera_type", 1);
        const float range = number(settings, "camera_range_start", .5f);
        double limit = range > 1 ? double(range) * range : std::numeric_limits<float>::max();
        if (type >= 4) limit = -1; // Start and finish cameras aren't nearest-shot candidates.
        // G 10013add–10013b27: the first exact match wins, irrespective of range.
        if (type == 4 && countdown_ == no_shot) countdown_ = shots_.size();
        if (type == 5 && finish_ == no_shot) finish_ = shots_.size();

        // G 1000bb17: camera_target is a rail displacement, not a look target.
        // Y and Z endpoints spill to float before the start is subtracted.
        glm::vec3 travel(0);
        int travel_ticks = 0;
        if (type == 2 || type == 4 || type == 5) {
            const double ticks = double(number(settings, "time", 3)) * 100;
            travel_ticks = duration_ticks(ticks);
            if (travel_ticks) {
                const auto target = vector3(settings, "camera_target", glm::vec3(0));
                const auto end = anchor + target;
                travel = glm::vec3(glm::dvec3(target.x, double(end.y) - anchor.y, double(end.z) - anchor.z) /
                                   double(float(ticks)));
            }
        }
        auto rate = vector3(settings, "camera_speed", {100, 100, 0});
        if (rate.x <= 1 && rate.z == 0) rate.x = 100;
        shots_.push_back({anchor, travel, travel_ticks, limit,
                          curve(vector3(settings, "view_distance", {90, 0, 0})),
                          curve(vector3(settings, "view_roll", glm::vec3(0))), curve(rate)});
    }
    reset();
}

void ReplayDirector::reset() {
    selected_ = no_shot;
    fade_remaining_ = 0;
}

float ReplayDirector::speed(float requested) const {
    // G 1000b86a..1000b879 spills only after both multiplications.
    return selected_ == no_shot ? requested : float(double(current_.speed.value) * .01f * requested);
}

void ReviewClock::change_speed(bool forward) {
    if (const auto rate = replay_detail::changed_speed(requested_, forward)) requested_ = *rate;
}

void ReviewClock::finish_cycle(const ReplayDirector* rail) {
    effective_ = rail ? rail->speed(requested_) : requested_;
}

float ReplayDirector::Curve::advance() {
    if (remaining) {
        --remaining;
        value += increment;
    }
    return value;
}

std::size_t ReplayDirector::select(glm::vec3 position, CourseShot requested) const {
    if (!available()) throw std::logic_error("No replay cameras in this course");
    if (requested == CourseShot::Countdown && countdown_ != no_shot) return countdown_;
    if (requested == CourseShot::Finish && finish_ != no_shot) return finish_;

    // G 10011d5a/10013b29 -> 1000ba50: spectator and missing live shots
    // score the original anchor, even while a rail moves. First on ties
    // or if all candidates are rejected.
    std::size_t selected = 0;
    float best = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < shots_.size(); ++i) {
        const auto& shot = shots_[i];
        const double distance = distance_squared(position, shot.position);
        if (distance <= shot.range_squared && distance < best) {
            selected = i;
            best = float(distance);
        }
    }
    return selected;
}

ChasePose ReplayDirector::step(const LiveFrame& rider, CourseShot shot, float fade_seconds) {
    // G 1000b597 queries the live rider at fraction zero, unlike shot selection.
    return step(rider.display_position(), rider.previous_display_position, shot, fade_seconds);
}

ChasePose ReplayDirector::step_review(glm::vec3 position) {
    // The ghost's Geometry +10 ignores that fraction and samples its cursor.
    return step(position, position, CourseShot::Spectator, 0);
}

ChasePose ReplayDirector::preview_review(glm::vec3 position) const {
    auto preview = shots_[select(position, CourseShot::Spectator)];
    return step_shot(preview, position, position);
}

ChasePose ReplayDirector::step(glm::vec3 position, glm::vec3 zoom_anchor, CourseShot shot, float fade_seconds) {
    const auto selected = select(position, shot);
    if (selected != selected_) {
        selected_ = selected;
        current_ = shots_[selected];
    }
    const auto pose = step_shot(current_, position, zoom_anchor);
    if (shot == CourseShot::Spectator) return pose;

    // G 10013d5f–10013e12: every override refreshes the rider-relative
    // pose and consumes the first fade tick, including the last rail frame.
    begin_transition(position, pose, fade_seconds);
    return transition(position, pose);
}

ChasePose ReplayDirector::step_shot(Shot& shot, glm::vec3 position, glm::vec3 zoom_anchor) const {
    // G 1000b540: advance first, including the first frame after a cut.
    if (shot.travel_ticks) {
        --shot.travel_ticks;
        shot.position += shot.travel;
    }
    const double zoom = double(shot.zoom.advance()) * .01f;
    const auto camera = shot.position;
    auto eye = glm::vec3(glm::dvec3(zoom_anchor) * double(float(zoom)) +
                         glm::dvec3(camera) * double(float(1 - zoom)));
    // The two-unit exclusion sphere uses the unzoomed ray, even if zoom
    // has gone past 100 percent. Terrain clearance happens afterwards.
    if (distance_squared(eye, zoom_anchor) < 4 && camera != zoom_anchor) {
        // G 1000b72b–1000b779: unlike the look vector, this ray spills X²
        // to float but keeps the Y subtraction unrounded for the length.
        const auto ray = camera - zoom_anchor;
        const double y = double(camera.y) - zoom_anchor.y;
        const float x_squared = ray.x * ray.x;
        const float squared = float(double(ray.z) * ray.z + y * y + x_squared);
        const auto direction = glm::vec3(glm::dvec3(ray) * ride_inverse_root(squared));
        eye = zoom_anchor + direction * 2.f;
    }
    const double highest_y = ride_surface_height(terrain_, eye.x, eye.z) - .5;
    if (highest_y < eye.y) eye.y = float(highest_y);
    // G 1000b7d1..1000b81e checks only the eye. A halfpipe lip can
    // still hide the rider. Lift the enhanced view, never the rail.
    if (enhanced_) eye.y -= sightline_rise(eye, position, terrain_);
    const float roll = float(double(shot.roll.advance()) * (1.f / 180) * -3.1415925f);
    shot.speed.advance();
    const auto forward = position == eye ? glm::vec3(0, 0, 1) : unit(position - eye);
    return {eye, forward, roll};
}

void ReplayDirector::begin_transition(glm::vec3 position, ChasePose previous, float seconds) {
    relative_shot_ = {previous.eye - position, previous.forward, previous.roll};
    fade_seconds_ = fade_remaining_ = seconds;
}

ChasePose ReplayDirector::transition(glm::vec3 position, ChasePose chase, bool advance) {
    if (fade_remaining_ <= 0) return chase;
    // G 10013def–10013f85: divide before rounding the countdown to float.
    // The final step can go slightly past zero; it isn't clamped.
    const double remaining = double(fade_remaining_) - .01f;
    if (advance) fade_remaining_ = float(remaining);
    const double from = float(remaining / fade_seconds_);
    const double to = float(1 - from);
    const auto blend = [from, to](glm::vec3 previous, glm::vec3 current) {
        return glm::vec3(glm::dvec3(previous) * from + glm::dvec3(current) * to);
    };
    return {position + blend(relative_shot_.eye, chase.eye - position),
            unit(blend(relative_shot_.forward, chase.forward)),
            float(relative_shot_.roll * from + chase.roll * to)};
}

namespace {
Settings authored_cameras(const Installation& game, bool halfpipe) {
    const auto file = halfpipe ? "data/general/ingamecamera_halfpipe.txt" : "data/general/ingamecamera.txt";
    auto entries = read_settings(game.require(file));
    // G 100106de: select camera sections by name. A head camera can omit
    // its local offset; an unrelated section can also have an offset.
    std::erase_if(entries, [](const Setting& entry) {
        return resource_key(entry.name) != "in_game_camera";
    });
    return entries;
}

std::size_t head_slot(const Settings& entries) {
    const auto parented = [](const Setting& entry) { return find_setting(entry.children, "parent_bone"); };
    const auto head = std::ranges::find_if(entries, parented);
    if (head != entries.end() && (resource_key(text(head->children, "parent_bone")) != "fps" ||
                                  std::find_if(head + 1, entries.end(), parented) != entries.end()))
        throw std::runtime_error("Unsupported in-game camera attachment");
    return std::size_t(head - entries.begin());
}
} // namespace

CameraSettings camera_order(Settings entries, bool include_head, std::optional<int> selected) {
    if (entries.empty() || (selected && (*selected < 1 || std::size_t(*selected) > entries.size())))
        throw std::runtime_error("Course camera unavailable");
    auto head = head_slot(entries);
    if (!include_head && head < entries.size()) {
        entries.erase(entries.begin() + head);
        head = entries.size();
    }
    if (entries.empty() || (selected && std::size_t(*selected) > entries.size()))
        throw std::runtime_error("First person requires a recording and --rider PLAYER BOARD");
    const auto id = [head, count = entries.size()](std::size_t slot) {
        return slot == head ? count - 1 : slot - (slot > head);
    };
    std::size_t initial_view;
    if (selected) {
        initial_view = std::size_t(*selected - 1);
    } else {
        // G 10011699..100116cd uses the first flagged camera, or the first
        // authored entry. Do not let stable native numbers change that order.
        const auto preferred = std::ranges::find_if(entries, [](const Setting& entry) {
            return number(entry.children, "camera_default", 0) != 0;
        });
        initial_view = id(preferred == entries.end() ? 0 : std::size_t(preferred - entries.begin()));
    }
    // G 10014a00 walks the original list, including attached views.
    const auto safe = std::ranges::find_if(entries, [](const Setting& entry) {
        return number(entry.children, "camera_safe", 0) != 0;
    });
    std::vector<CameraView> views(entries.size());
    for (std::size_t slot = 0; slot < entries.size(); ++slot) {
        const auto current = id(slot);
        const bool unsafe = number(entries[slot].children, "camera_unsafe", 0) != 0;
        views[current] = {slot ? id(slot - 1) : current,
                          slot + 1 < entries.size() ? id(slot + 1) : current,
                          unsafe && safe != entries.end() ? id(safe - entries.begin()) : current};
    }
    // Link the available views before moving first person to its stable ID.
    if (head < entries.size()) std::rotate(entries.begin() + head, entries.begin() + head + 1, entries.end());
    return {std::move(entries), std::move(views), initial_view};
}

CameraSettings camera_settings(const Installation& game, bool halfpipe, std::optional<int> selected, bool include_head) {
    return camera_order(authored_cameras(game, halfpipe), include_head, selected);
}

LiveCamera::LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
                       std::optional<int> camera, float distance, bool clearance, bool full)
    : LiveCamera(game, ride, directory, read_observer_settings(game), camera, distance, clearance, full) {}

LiveCamera::LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
                       const Settings& observer, std::optional<int> camera, float distance, bool clearance, bool full)
    : director(ride.terrain(), read_settings(game.require(directory + "object_data.txt")), clearance),
      fade(number(observer, "camera_fade_time", 1)), cone_depth(number(observer, "cone_depth", 200)),
      full_race(full), terrain_(ride.terrain()), velocity_(observer) {
    // G 100105b7 and 1001191a test +174h, not the event type or stadion flag.
    auto settings = camera_settings(game, ride.uses_halfpipe(), camera, true);
    selected = initial_view_ = settings.initial_view;
    automatic_camera_ = !camera;
    views = std::move(settings.views);
    const auto& entries = settings.entries;
    cameras.reserve(entries.size());
    for (const auto& entry : entries) {
        if (find_setting(entry.children, "parent_bone")) {
            head.emplace(entry.children);
        } else {
            cameras.emplace_back(entry.children, distance);
        }
    }
    reset(ride);
}

void LiveCamera::reset_view(std::size_t index) {
    if (index == cameras.size()) head->reset();
    else cameras[index].reset();
}

void LiveCamera::change_view(std::size_t index) {
    selected = index;
    reset_view(index);
}

void LiveCamera::follow(const LiveRide& ride) {
    aim(ride, true);
}

void LiveCamera::refresh(const LiveRide& ride) {
    aim(ride, false);
}

void LiveCamera::select_rider_view(glm::vec3 position, bool falling) {
    // During a live fall, the active view determines the override.
    const auto next = falling ? views[active].on_fall : selected;
    if (next == active) return;
    if (falling) {
        // G 10011f85..100121de resets both histories without arming a fade.
        reset_view(active);
    } else {
        // G 10014ad4: leaving the first authored entry cuts immediately.
        const bool first = views[active].nearer == active;
        director.begin_transition(position, pose, first ? 0.f : fade);
    }
    reset_view(next);
    active = next;
}

ChasePose LiveCamera::chase_pose(glm::vec3 position, bool advance) {
    auto& camera = cameras[active];
    if (advance) return director.transition(position, camera.step(position, mean_velocity_, terrain_));
    auto preview = camera;
    return director.transition(position, preview.step(position, mean_velocity_, terrain_), false);
}

void LiveCamera::aim(const LiveRide& ride, bool sample_velocity) {
    const auto& frame = ride.frame();
    shot.reset();
    // G 10011cb4–10011d10: these overrides are live session only.
    if (director.available()) {
        if (frame.seconds_to_release > fade) shot = CourseShot::Countdown;
        else if (frame.terminal() && full_race) shot = CourseShot::Finish;
    }
    if (shot) {
        pose = director.step(frame, *shot, fade);
        return;
    }

    const auto position = frame.display_position();
    select_rider_view(position, frame.falling);
    // G 10012210..10012238 averages published Physics velocity before either rider view.
    if (sample_velocity) mean_velocity_ = velocity_.update(ride.published_velocity());
    if (first_person()) {
        // G 10013dc9: a full camera matrix bypasses the chase fade.
        head->update_markers([&] { return ride.head_markers(); });
        pose = head->step(position, ride.camera_rotation(), mean_velocity_, frame.airborne, terrain_);
    } else {
        pose = chase_pose(position);
    }
}

void LiveCamera::aim_review(const ReviewFrame& frame, PoseSampler& sampler, bool advance) {
    if (shot == CourseShot::Spectator) {
        pose = advance ? director.step_review(frame.origin) : director.preview_review(frame.origin);
        return;
    }

    // G 10011f3e..10011f50 only checks the fall latch on a live Player.
    select_rider_view(frame.origin, false);
    if (advance) mean_velocity_ = velocity_.update(frame.velocity);
    if (!first_person()) {
        pose = chase_pose(frame.origin, advance);
        return;
    }

    const auto attached = [&](FirstPersonCamera& view) {
        view.update_markers([&] { return sampler.recorded_head_markers(frame.pair.next); });
        return view.step(frame.origin, frame.basis, mean_velocity_, frame.airborne, terrain_);
    };
    if (advance) {
        pose = attached(*head);
    } else {
        auto preview = *head;
        pose = attached(preview);
    }
}

void LiveCamera::reset_views(bool use_initial_view) {
    if (use_initial_view) selected = initial_view_;
    active = selected;
    reset_view(active);
    director.reset();
}

void LiveCamera::reset(const LiveRide& ride) {
    // CPU and remote recovery must start without the previous run's velocity.
    velocity_.reset();
    mean_velocity_ = glm::vec3(0);
    reset_views(automatic_camera_);
    refresh(ride);
    // Tick zero previews the first rail step without consuming it.
    director.reset();
}

void LiveCamera::start_review(const ReviewFrame& frame, PoseSampler& sampler) {
    velocity_.reset();
    mean_velocity_ = glm::vec3(0);
    // G 100115e0 reselects the default before 10094f70 chooses course shots.
    reset_views(true);
    shot.reset();
    if (director.available()) shot = CourseShot::Spectator;
    aim_review(frame, sampler, false);
}

void LiveCamera::follow_review(const ReviewFrame& frame, PoseSampler& sampler) {
    aim_review(frame, sampler, true);
}

void LiveCamera::rewind_review(const ReviewFrame& frame, PoseSampler& sampler) {
    // G 1009ec91 resets the views but restores the mode; the observer's
    // shared velocity ring is not part of the view reset.
    reset_views(true);
    follow_review(frame, sampler);
}

void LiveCamera::refresh_review(const ReviewFrame& frame, PoseSampler& sampler) {
    if (!shot && selected != active) aim_review(frame, sampler, false);
}

bool LiveCamera::toggle_review_view(const ReviewFrame& frame, PoseSampler& sampler) {
    if (!director.available()) return false;
    director.reset();
    if (shot == CourseShot::Spectator) shot.reset();
    else shot = CourseShot::Spectator;
    aim_review(frame, sampler, false);
    return true;
}
} // namespace boarder

#include "replay_director.hpp"
#include "live_ride.hpp"
#include <algorithm>
#include "ride_forces.hpp"
#include "ride_surface.hpp"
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
        // G 10021691 -> 100d38c0: replace the editor Y before adding offset.
        auto anchor = vector3(settings, "loc");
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

float ReplayDirector::speed() const {
    return selected_ == no_shot ? 1.f : current_.speed.value * .01f;
}

float ReplayDirector::Curve::advance() {
    if (remaining) {
        --remaining;
        value += increment;
    }
    return value;
}

std::size_t ReplayDirector::select(glm::vec3 position, CourseShot requested) const {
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
    if (!available()) throw std::logic_error("No replay cameras in this course");
    const auto position = rider.display_position();
    const auto selected = select(position, shot);
    if (selected != selected_) {
        selected_ = selected;
        current_ = shots_[selected];
    }
    // G 1000b540: advance first, including the first frame after a cut.
    if (current_.travel_ticks) {
        --current_.travel_ticks;
        current_.position += current_.travel;
    }
    const double zoom = double(current_.zoom.advance()) * .01f;
    const auto camera = current_.position;
    // G 1000b597 queries the player at fraction zero, unlike shot selection.
    const auto previous = rider.previous_display_position;
    auto eye = glm::vec3(glm::dvec3(previous) * double(float(zoom)) +
                         glm::dvec3(camera) * double(float(1 - zoom)));
    // The two-unit exclusion sphere uses the unzoomed ray, even if zoom
    // has gone past 100 percent. Terrain clearance happens afterwards.
    if (distance_squared(eye, previous) < 4 && camera != previous) {
        // G 1000b72b–1000b779: unlike the look vector, this ray spills X²
        // to float but keeps the Y subtraction unrounded for the length.
        const auto ray = camera - previous;
        const double y = double(camera.y) - previous.y;
        const float x_squared = ray.x * ray.x;
        const float squared = float(double(ray.z) * ray.z + y * y + x_squared);
        const auto direction = glm::vec3(glm::dvec3(ray) * ride_inverse_root(squared));
        eye = previous + direction * 2.f;
    }
    const double highest_y = ride_surface_height(terrain_, eye.x, eye.z) - .5;
    if (highest_y < eye.y) eye.y = float(highest_y);
    // G 1000b7d1..1000b81e checks only the eye. A halfpipe lip can
    // still hide the rider. Lift the enhanced view, never the rail.
    if (enhanced_) eye.y -= sightline_rise(eye, position, terrain_);
    const float roll = float(double(current_.roll.advance()) * (1.f / 180) * -3.1415925f);
    current_.speed.advance();
    const auto forward = position == eye ? glm::vec3(0, 0, 1) : unit(position - eye);
    if (shot == CourseShot::Spectator) return {eye, forward, roll};

    // G 10013d5f–10013e12: every override refreshes the rider-relative
    // pose and consumes the first fade tick, including the last rail frame.
    const ChasePose pose{eye, forward, roll};
    begin_transition(position, pose, fade_seconds);
    return transition(position, pose);
}

void ReplayDirector::begin_transition(glm::vec3 position, ChasePose previous, float seconds) {
    relative_shot_ = {previous.eye - position, previous.forward, previous.roll};
    fade_seconds_ = fade_remaining_ = seconds;
}

ChasePose ReplayDirector::transition(glm::vec3 position, ChasePose chase) {
    if (fade_remaining_ <= 0) return chase;
    // G 10013def–10013f85: divide before rounding the countdown to float.
    // The final step can go slightly past zero; it isn't clamped.
    const double remaining = double(fade_remaining_) - .01f;
    fade_remaining_ = float(remaining);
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
Settings authored_cameras(const Installation& game, bool halfpipe, int selected) {
    const auto file = halfpipe ? "data/general/ingamecamera_halfpipe.txt" : "data/general/ingamecamera.txt";
    auto entries = read_settings(game.require(file));
    // G 100106de: select camera sections by name. A head camera can omit
    // its local offset; an unrelated section can also have an offset.
    std::erase_if(entries, [](const Setting& entry) {
        return resource_key(entry.name) != "in_game_camera";
    });
    if (selected < 1 || std::size_t(selected) > entries.size()) throw std::runtime_error("Course camera unavailable");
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

CameraSettings camera_order(Settings entries, bool include_head) {
    auto head = head_slot(entries);
    if (!include_head && head < entries.size()) {
        entries.erase(entries.begin() + head);
        head = entries.size();
    }
    const auto id = [head, count = entries.size()](std::size_t slot) {
        return slot == head ? count - 1 : slot - (slot > head);
    };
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
    return {std::move(entries), std::move(views)};
}

CameraSettings camera_settings(const Installation& game, bool halfpipe, int selected, bool include_head) {
    auto settings = camera_order(authored_cameras(game, halfpipe, selected), include_head);
    if (std::size_t(selected) > settings.entries.size())
        throw std::runtime_error("First person requires a recording and --rider PLAYER BOARD");
    return settings;
}

LiveCamera::LiveCamera(const Installation& game, const LiveRide& ride, const std::string& directory,
                       int camera, float distance, bool clearance, bool full)
    : selected(camera - 1), active(selected),
      director(ride.terrain(), read_settings(game.require(directory + "object_data.txt")), clearance),
      full_race(full) {
    // G 100105b7 and 1001191a test +174h, not the event type or stadion flag.
    auto settings = camera_settings(game, ride.uses_halfpipe(), camera, true);
    views = std::move(settings.views);
    const auto& entries = settings.entries;
    const auto observer = read_settings(game.require("data/general/observer_config.txt"));
    fade = number(observer, "camera_fade_time", 1);
    cone_depth = number(observer, "cone_depth", 200);
    cameras.reserve(entries.size());
    for (const auto& entry : entries) {
        if (find_setting(entry.children, "parent_bone")) {
            head.emplace(entry.children, observer);
        } else {
            cameras.emplace_back(entry.children, observer, distance);
        }
    }
    reset(ride, false);
}

void LiveCamera::reset_view(std::size_t index) {
    if (index == cameras.size()) head->reset();
    else cameras[index].reset();
}

void LiveCamera::change_view(std::size_t index) {
    selected = index;
    reset_view(index);
}

void LiveCamera::follow(const LiveRide& ride, bool playback) {
    const auto& frame = ride.frame();
    shot.reset();
    // G 10011cb4–10011d10. A time qualification doesn't set the full
    // finish flag; replaying the race must not force the live finish shot.
    if (director.available()) {
        if (frame.seconds_to_release > fade) shot = CourseShot::Countdown;
        else if (frame.terminal() && full_race && !playback) shot = CourseShot::Finish;
    }
    if (shot) {
        pose = director.step(frame, *shot, fade);
        return;
    }
    // G 10011f50 -> 10084e80 reads the fall latch. During a fall the
    // active view, not a pending F1/F2 choice, determines the override.
    const auto next = frame.falling ? views[active].on_fall : selected;
    if (next != active) {
        if (frame.falling) {
            // G 10011f85..100121de resets both histories without arming a fade.
            reset_view(active);
        } else {
            // G 10014ad4: leaving the first authored entry cuts immediately.
            const bool first = views[active].nearer == active;
            director.begin_transition(frame.display_position(), pose, first ? 0.f : fade);
        }
        reset_view(next);
        active = next;
    }
    if (first_person()) {
        // G 10013dc9: a full camera matrix bypasses the chase fade.
        head->update_markers([&] { return ride.head_markers(); });
        pose = head->step(frame.display_position(), ride.camera_rotation(), ride.published_velocity(),
                          frame.airborne, ride.terrain());
    } else {
        const auto position = frame.display_position();
        pose = director.transition(position, cameras[active].step(position, frame.velocity, ride.terrain()));
    }
}

void LiveCamera::reset(const LiveRide& ride, bool spectator) {
    active = selected;
    change_view(selected);
    director.reset();
    if (spectator) {
        shot = CourseShot::Spectator;
        pose = director.step(ride.frame());
    } else follow(ride);
    // Tick zero previews the first rail step without consuming it.
    director.reset();
}
} // namespace boarder

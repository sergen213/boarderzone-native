#include "replay_director.hpp"
#include "live_ride.hpp"
#include "replay_clock.hpp"
#include "replay_transform.hpp"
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
        else if (first_spectator_ == no_shot) first_spectator_ = shots_.size();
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
    rail_.selected = no_shot;
    fade_remaining_ = 0;
}

float ReplayDirector::speed(float requested) const {
    // G 1000b86a..1000b879 spills only after both multiplications.
    return rail_.selected == no_shot ? requested : float(double(rail_.current.speed.value) * .01f * requested);
}

void ReviewClock::change_speed(bool forward) {
    if (const auto rate = replay_detail::changed_speed(requested_, forward)) requested_ = *rate;
}

void ReviewClock::adjust_speed(bool faster, bool slower) {
    const bool reversing = requested_ < 0;
    if (faster) change_speed(true);
    if (slower) {
        // G US 101406de..10140872 (EU 1014063e..101407d2): the sign is
        // captured before both keys. If Faster zeroed a reverse rate,
        // the Slower zero branch sets -.1 and the original sign flips it.
        const bool stopped_reversing = reversing && requested_ == 0;
        change_speed(false);
        if (stopped_reversing) requested_ = -requested_;
    } else if (!faster && requested_ == 0) {
        // A fresh poll takes the absolute value and treats either zero as forward.
        requested_ = 0;
    }
}

void ReviewClock::finish_cycle(const ReplayDirector* rail) {
    effective_ = rail ? rail->speed(requested_) : requested_;
}

void ReplayDirector::Curve::advance() {
    if (remaining) {
        --remaining;
        value += increment;
    }
}

void ReplayDirector::Shot::advance() {
    // G 1000b540: advance first, including the first frame after a cut.
    if (travel_ticks) {
        --travel_ticks;
        position += travel;
    }
    zoom.advance();
    roll.advance();
    speed.advance();
}

std::size_t ReplayDirector::select(glm::vec3 position, CourseShot requested, std::size_t fallback) const {
    if (!available()) throw std::logic_error("No replay cameras in this course");
    if (requested == CourseShot::Countdown && countdown_ != no_shot) return countdown_;
    if (requested == CourseShot::Finish && finish_ != no_shot) return finish_;

    // G 10011d5a/10013b29 -> 1000ba50: spectator and missing live shots
    // score the original anchor, even while a rail moves. First on ties,
    // or use the caller's fallback if all candidates are rejected.
    std::size_t selected = fallback;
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
    const auto selected = select(position, CourseShot::Spectator);
    auto preview = selected == rail_.selected ? rail_.current : shots_[selected];
    return step_shot(preview, position, position);
}

ReplayDirector::Shot& ReplayDirector::select_shot(RailState& rail, glm::vec3 position, CourseShot shot,
                                                 std::size_t fallback) const {
    const auto selected = select(position, shot, fallback);
    if (selected != rail.selected) {
        rail.selected = selected;
        rail.current = shots_[selected];
    }
    return rail.current;
}

ChasePose ReplayDirector::step(glm::vec3 position, glm::vec3 zoom_anchor, CourseShot shot, float fade_seconds) {
    const auto pose = step_shot(select_shot(rail_, position, shot), position, zoom_anchor);
    if (shot == CourseShot::Spectator) return pose;

    // G 10013d5f–10013e12: every override refreshes the rider-relative
    // pose and consumes the first fade tick, including the last rail frame.
    begin_transition(position, pose, fade_seconds);
    return transition(position, pose);
}

ChasePose ReplayDirector::step_shot(Shot& shot, glm::vec3 position, glm::vec3 zoom_anchor) const {
    shot.advance();
    return shot_pose(shot, position, zoom_anchor);
}

ChasePose ReplayDirector::shot_pose(const Shot& shot, glm::vec3 position, glm::vec3 zoom_anchor) const {
    const double zoom = double(shot.zoom.value) * .01f;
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
    // G 1000b83d stores -degrees in radians. The observer's local-Z
    // rotation (1001407b) has the opposite sign to the displayed bank.
    const float roll = float(double(shot.roll.value) * (1.f / 180) * 3.1415925f);
    const auto forward = position == eye ? glm::vec3(0, 0, 1) : unit(position - eye);
    return {eye, forward, roll};
}

namespace {
ChasePose relative_pose(glm::vec3 position, ChasePose previous) {
    previous.eye -= position;
    return previous;
}

ChasePose blend_pose(glm::vec3 position, const ChasePose& relative, ChasePose chase, float seconds, double remaining) {
    const double from = float(remaining / seconds);
    const double to = float(1 - from);
    const auto blend = [from, to](glm::vec3 previous, glm::vec3 current) {
        return glm::vec3(glm::dvec3(previous) * from + glm::dvec3(current) * to);
    };
    return {position + blend(relative.eye, chase.eye - position),
            unit(blend(relative.forward, chase.forward)),
            float(relative.roll * from + chase.roll * to)};
}
} // namespace

void ReplayDirector::begin_transition(glm::vec3 position, ChasePose previous, float seconds) {
    relative_shot_ = relative_pose(position, previous);
    fade_seconds_ = fade_remaining_ = seconds;
}

ChasePose ReplayDirector::transition(glm::vec3 position, ChasePose chase, bool advance) {
    if (fade_remaining_ <= 0) return chase;
    // G 10013def–10013f85: divide before rounding the countdown to float.
    // The final step can go slightly past zero; it isn't clamped.
    const double remaining = double(fade_remaining_) - .01f;
    if (advance) fade_remaining_ = float(remaining);
    return blend_pose(position, relative_shot_, chase, fade_seconds_, remaining);
}

RecordedDirector::RecordedDirector(const HeightField& terrain, const Settings& objects, const Trajectory& path,
                                   bool enhanced)
    : director_(terrain, objects, enhanced), points_(path.points) {}

bool RecordedDirector::available() const {
    return !points_.empty() && director_.first_spectator_ != ReplayDirector::no_shot;
}

bool RecordedDirector::has_rate_cues() const {
    return std::ranges::any_of(director_.shots_, [](const auto& shot) {
        return shot.range_squared >= 0 && (shot.speed.value != 100 || shot.speed.increment != 0);
    });
}

void RecordedDirector::advance_playback(ReplayPlayback& clock, std::chrono::nanoseconds elapsed, int last) {
    // Both Windows builds run the ghost before the observer. A freshly
    // loaded DAT starts in rider view (G 10095188); once a course shot is
    // selected, its update at 1000b540 sets the rate for the next ghost step.
    clock.advance(elapsed, last, [&] { return playback_speed(clock.speed); }, [&](double cursor) {
        advance(director_.rail_, cursor);
        playback_ready_ = true;
    });
}

double RecordedDirector::playback_speed(double requested) const {
    return !playback_ready_ || director_.rail_.current.speed.value == 100 ?
        requested : director_.speed(float(requested));
}

ChasePose RecordedDirector::playback_pose(double tick) {
    if (!playback_ready_) return sample(tick);
    const auto position = origin(tick);
    return director_.shot_pose(director_.rail_.current, position, position);
}

void RecordedDirector::suspend_playback(ReplayPlayback& clock) {
    // Settle the visible fraction before changing the rate between ticks.
    if (playback_speed(clock.speed) != clock.speed) clock.seek(clock.sample);
    // Keep the shot, but don't publish its rate until the observer updates it again.
    playback_ready_ = false;
}

void RecordedDirector::reset_playback() {
    playback_ready_ = false;
    director_.reset();
}

glm::vec3 RecordedDirector::origin(double tick) const {
    // G 100804d0 -> 1009ef20: use the recorder's Geometry, not the rendered skin.
    return ghost_geometry_position(points_, replay_pair(points_.size(), tick), float(tick));
}

void RecordedDirector::advance(RailState& state, double tick) const {
    director_.select_shot(state, origin(tick), CourseShot::Spectator, director_.first_spectator_).advance();
}

const RecordedDirector::RailState& RecordedDirector::state_at(std::size_t tick) {
    const auto block = tick / checkpoint_stride;
    if (checkpoints_.empty()) checkpoints_.emplace_back();
    while (checkpoints_.size() <= block) {
        const auto last = checkpoints_.size() - 1;
        auto state = checkpoints_.back();
        auto next = last * checkpoint_stride;
        if (block_index_ == last && !block_.empty()) {
            state = block_.back();
            next += block_.size();
        }
        for (const auto end = (last + 1) * checkpoint_stride; next < end; ++next) advance(state, next);
        checkpoints_.push_back(state);
    }
    if (block_index_ != block) {
        block_index_ = block;
        block_.clear();
    }
    const auto first = block * checkpoint_stride;
    while (block_.size() <= tick - first) {
        block_.push_back(block_.empty() ? checkpoints_[block] : block_.back());
        advance(block_.back(), first + block_.size() - 1);
    }
    return block_[tick - first];
}

ChasePose RecordedDirector::sample(double tick) {
    if (!available()) throw std::logic_error("No spectator cameras for this recording");
    tick = replay_detail::bounded_tick(points_.size(), tick);
    const auto whole = std::size_t(tick);
    const auto& state = state_at(whole);
    const auto position = origin(tick);
    if (tick == double(whole)) return director_.shot_pose(state.current, position, position);

    // Preview one observer update at the interpolated actor. A fractional
    // cut must not reset or progress the rail used by the next whole record.
    auto preview = state;
    auto& shot = director_.select_shot(preview, position, CourseShot::Spectator, director_.first_spectator_);
    return director_.step_shot(shot, position, position);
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
}

float LiveCamera::switch_fade(std::size_t outgoing) const {
    // G 10014ad4: leaving the first authored entry cuts immediately.
    return views[outgoing].nearer == outgoing ? 0.f : fade;
}

void LiveCamera::end_preview() {
    if (!before_preview_) return;
    active = before_preview_->active;
    pose = before_preview_->pose;
    before_preview_.reset();
}

void LiveCamera::follow(const LiveRide& ride) {
    end_preview();
    aim(ride, true);
}

void LiveCamera::refresh(const LiveRide& ride) {
    if (shot || selected == active || ride.frame().falling) return;
    if (!before_preview_) before_preview_.emplace(active, pose);
    if (selected == before_preview_->active) {
        end_preview();
        return;
    }

    // G 10011efd..10012202 commits only the final selection after movement.
    // Each preview starts at that same frozen sample, never another preview.
    active = selected;
    observe_live_skin(ride, false);
    if (first_person()) {
        auto preview = *head;
        preview.reset();
        pose = live_head_pose(ride, preview);
    } else {
        auto preview = cameras[active];
        preview.reset();
        const auto position = ride.frame().display_position();
        const auto chase = preview.step(position, mean_velocity_, terrain_);
        const float seconds = switch_fade(before_preview_->active);
        pose = seconds > 0 ? blend_pose(position, relative_pose(position, before_preview_->pose),
                                        chase, seconds, double(seconds) - .01f)
                           : chase;
    }
}

void LiveCamera::observe_velocity(glm::vec3 velocity) {
    mean_velocity_ = velocity_.update(velocity);
}

void LiveCamera::select_rider_view(glm::vec3 position, bool falling) {
    // During a live fall, the active view determines the override.
    const auto next = falling ? views[active].on_fall : selected;
    if (next == active) return;
    if (falling) {
        // G 10011f85..100121de resets both histories without arming a fade.
        reset_view(active);
    } else {
        director.begin_transition(position, pose, switch_fade(active));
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

void LiveCamera::observe_live_skin(const LiveRide& ride, bool advance) {
    const bool fps = first_person();
    if (!fps && !live_skin_) return;
    const auto actor = ride.helper_pose();
    // G 1008dc40 clears both visibility and phase on placement. The prime
    // publishes a fresh skin even when the countdown holds the next move.
    if (live_skin_ && live_skin_->placement != actor.placement) live_skin_.reset();
    if (!live_skin_) {
        if (!fps) return;
        live_skin_.emplace(actor.placement, actor.phase, actor.phase);
        head->set_markers(ride.head_markers(ride.foot_animation()));
    }
    auto& skin = *live_skin_;
    if (advance && skin.actor_phase != actor.phase) {
        // G 1008d9b9..1008da0d samples before leg correction, then 1008dada
        // advances with the *previous* view's visibility, including on falls.
        if (skin.phase == 0) {
            if (fps) {
                head->set_markers(ride.head_markers(actor.raw));
                skin.pending.reset();
            } else {
                // Keep the held clips for re-entry without evaluating a hidden camera.
                skin.pending = actor.raw;
            }
        }
        skin.phase = LiveRide::HelperPose::next_phase(skin.phase, skin.hidden);
        skin.actor_phase = actor.phase;
    }
    // G 1001272f hides the rider; 100132ec shows it without resetting phase.
    if (advance) skin.hidden = fps;
    if (fps && skin.pending) {
        head->set_markers(ride.head_markers(*skin.pending));
        skin.pending.reset();
    }
}

ChasePose LiveCamera::live_head_pose(const LiveRide& ride, FirstPersonCamera& camera) const {
    const auto& frame = ride.frame();
    return camera.step(frame.display_position(), ride.camera_rotation(), mean_velocity_, frame.airborne, terrain_);
}

void LiveCamera::aim(const LiveRide& ride, bool advance) {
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
    if (advance) observe_velocity(ride.published_velocity());
    observe_live_skin(ride, advance);
    if (first_person()) {
        // G 10013dc9: a full camera matrix bypasses the chase fade. Only
        // the post-movement observer pass commits the two direction filters.
        if (advance) {
            pose = live_head_pose(ride, *head);
        } else {
            auto preview = *head;
            pose = live_head_pose(ride, preview);
        }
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
    if (advance) observe_velocity(frame.velocity);
    if (!first_person()) {
        pose = chase_pose(frame.origin, advance);
        return;
    }

    // G 1001281e..1001285a reads the actor's published information skin.
    // Its animation updates on the actor's phase, not the camera's.
    const auto record = frame.helpers;
    if (review_marker_sampler_ != &sampler || review_marker_record_ != record) {
        review_markers_ = sampler.head_markers(sampler.helper_animation(record));
        review_marker_sampler_ = &sampler;
        review_marker_record_ = record;
    }
    const auto attached = [&](FirstPersonCamera& view) {
        view.set_markers(review_markers_);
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
    end_preview();
    live_skin_.reset();
    if (use_initial_view) selected = initial_view_;
    active = selected;
    reset_view(active);
    director.reset();
}

void LiveCamera::reset(const LiveRide& ride) {
    reset(ride, CameraVelocityHistory{});
}

void LiveCamera::reset(const LiveRide& ride, const CameraVelocityHistory& history) {
    reset_observer(history);
    aim(ride, false);
    // A presentation preview does not consume the first rail step.
    director.reset();
}

void LiveCamera::reset_observer(const CameraVelocityHistory& history) {
    mean_velocity_ = velocity_.restore(history);
    reset_observer();
}

void LiveCamera::reset_observer() {
    // G 100115e0 resets each view but leaves the shared ring consumed by
    // G 10012238 intact. G 10010573 clears it when loading the camera list.
    reset_views(automatic_camera_);
    shot.reset();
    // G 100115f4..1001164a: reset both the eye and look basis before
    // any pre-run actor reads the observer; don't advance the new shot.
    pose = {glm::vec3(0), glm::vec3(0, 0, 1), 0};
}

void LiveCamera::enter_review() {
    review_marker_sampler_ = nullptr;
    // G 100115e0 resets the eye and reselects the default before 10094f70
    // chooses course shots. No new matrix or velocity has been published.
    reset_views(true);
    shot.reset();
    if (director.available()) shot = CourseShot::Spectator;
    pose.eye = {};
}

void LiveCamera::start_review(const ReviewFrame& frame, PoseSampler& sampler) {
    enter_review();
    aim_review(frame, sampler, false);
}

void LiveCamera::follow_review(const ReviewFrame& frame, PoseSampler& sampler, ReviewViewStep step) {
    // G 1009ec91 resets the views but retains the mode and shared velocity ring.
    if (step.rewind) reset_views(true);
    if (!shot) {
        // G 10011efd..10011f2a walks both links before comparing the final
        // destination to the active view. Only a real switch resets its filter.
        if (step.nearer) selected = step_view(true);
        if (step.farther) selected = step_view(false);
    }
    aim_review(frame, sampler, true);
}

bool LiveCamera::toggle_review_view(const ReviewFrame& frame, PoseSampler& sampler) {
    if (!director.available()) return false;
    // The US/EU mode toggle changes only the observer mode. The rail
    // resumes if the same shot wins selection again (G 10011d98).
    if (shot == CourseShot::Spectator) shot.reset();
    else shot = CourseShot::Spectator;
    aim_review(frame, sampler, false);
    return true;
}
} // namespace boarder

#include "live_ride.hpp"
#include "career.hpp"
#include "path_report.hpp"
#include "ride_animation.hpp"
#include "ride_announcer.hpp"
#include "ride_balance.hpp"
#include "ride_dispatch.hpp"
#include "ride_legs.hpp"
#include "ride_metrics.hpp"
#include "ride_recovery.hpp"
#include "ride_replay.hpp"
#include "ride_script.hpp"
#include "review_recording.hpp"
#include "remote_rider.hpp"
#include "rider_bounds.hpp"
#include "rider_config.hpp"
#include "rider_impulse.hpp"
#include "rider_sounds.hpp"
#include "route_recorder.hpp"
#include "snow_field.hpp"
#include "halfpipe.hpp"
#include "rival.hpp"
#include "time_attack.hpp"
#include "trick_tracker.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace boarder {
namespace {
// Non-field speakers still use Kernel::Time's wall-clock intervals.
double wall_sound_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

unsigned checkpoint_count(const std::vector<CourseGate>& gates) {
    unsigned count = 0;
    bool start = false, finish = false;
    for (const auto& gate : gates) {
        if (gate.stage == 0) start = true;
        else if (gate.stage == 3) finish = true;
        else count = std::max(count, unsigned(gate.stage));
    }
    if (!start || !finish) throw std::runtime_error("Solo downhill needs both a start and a finish gate");
    return count;
}

std::uint32_t seed_scenery(const Installation& game, const HeightField& terrain,
                           std::string_view course, std::string_view weather, const RideLoad& load) {
    auto seed = load.seed;
    if (load.origin) {
        auto snow = SnowField::race_weather(game, course, weather, terrain);
        if (snow) {
            snow->fill_origin(seed);
            load.origin->emplace(std::move(*snow));
        }
    }
    return seed;
}
} // namespace

// A grid has one terrain, scenery mesh set, gate list and recovery network.
// Per-rider queries and animation caches stay private.
struct RideTrack {
    RideSurface surface;
    std::uint32_t placement_seed;
    RideObjects objects;
    std::vector<CourseGate> gates;
    std::vector<RecoveryPath> paths;
    RaceCountdown countdown;

    RideTrack(const Installation& game, std::string_view course, std::string_view weather, const RideLoad& load)
        : surface(game, course), placement_seed(seed_scenery(game, surface.terrain(), course, weather, load)),
          objects(game, surface.terrain(), course, weather, placement_seed),
          gates(read_course_gates(game.require(course_content_directory(course) + "object_data.txt"),
                                  surface.terrain())),
          paths(read_recovery_paths(game, course)), countdown(read_race_countdown(game)) {}
};

RideVibration ground_ride_vibration(float speed, float previous_steering, unsigned draw) {
    if (draw == 0 || speed == 0) return {};
    // G 10096132..10096213: read the old speed and processed steering.
    // The CRT draw is 15-bit, but the multiplier is the original 1/65535.
    const double steering_gain = std::pow(std::abs(double(previous_steering)), 1.5) + .35f + 1.0;
    const float magnitude = float(std::abs(draw * double(0x1.0001p-16f) * speed * .045f * steering_gain * 1.5) * .5);
    // G 100961bf spills the magnitude before the fixed device gain.
    return {std::min(float(magnitude * 0x1.e66668p-2), 1.f), speed * .6f};
}

// The field settles CPU finishes synchronously. Keep the moving parts
// separate so the local finish pose can be restored without copying assets,
// the replay, the record table or any audio handles.
namespace {
struct RiderMotion {
    DownhillState rider;
    RideRecovery recovery;
    RideAnimator animator;
    RideLegs legs;
    float processed_steering = 0;
    float cant_angle() const { return processed_steering * .5f; }
    RideVibration vibration;
    RideLegPose feet;
    unsigned pose_placement = 0, pose_phase = 1;
    ReplayAnimation foot_animation, display;
    struct DrawCorrections {
        glm::vec3 origin;
        float left_leg_adjustment, right_leg_adjustment;
    };
    std::optional<DrawCorrections> previous_draw;
    RideInputState keys;
    RideDispatch dispatch;
    RideSoundEvent voice{}, collision{};
    std::optional<TreeImpact> tree_impact;
    RideBalance balance;
    RideSceneQuery scene;
    std::optional<BoardProbeHeights> previous_heights;
    glm::vec3 older;
    LiveFrame frame;
    RideMetrics metrics;
    unsigned recoveries = 0, manual = 0, contacts = 0, falls = 0;

    RiderMotion(const RiderConfig& config, RideSpawn spawn, std::span<const RideObject> objects)
        : recovery(spawn), animator(config), legs(config.general), scene{objects, {}, {}} {}
};
} // namespace

struct LiveRide::Data : RiderMotion {
    std::shared_ptr<const RideTrack> track;
    // Solo and network riders own a reproducible stream. RaceField shares
    // the human's stream across the grid, including projected finish ticks.
    std::uint32_t random_state = 1;
    std::uint32_t speech_seed = 1;
    const RideSurface& surface;
    std::string weather_key;
    CourseMode mode;
    RaceDistance distance;
    std::optional<HalfpipeRide> pipe;
    std::optional<TrickJudge> judge;
    TrickTracker tricks;
    struct SpeakerConfig { std::string phrases, samples; };
    std::optional<SpeakerConfig> speaker;
    std::unique_ptr<RideAnnouncer> announcer;
    const std::vector<CourseGate>& gates;
    bool simplified = false;
    bool has_captured_pose = false;
    bool goofy = false;
    RideSpawn spawn;
    RideStartTuning start;
    const BoardConfig board_config;
    DownhillSettings settings;
    const float board_reference_speed = settings.impulse.reference_speed;
    RideDispatchTuning controls;
    RideBalanceTuning predictions;
    RaceCountdown countdown;
    RaceTiming timer;
    PoseSampler sampler;
    float half_width;
    std::unique_ptr<RiderSounds> voice_rules;
    // Unlike the race clock, actor updates continue after the finish.
    std::optional<unsigned> field_voice_tick;
    RideSoundCapture* sound_capture = nullptr;
    std::optional<std::size_t> sound_slot;
    bool material_only = false;
    float time_target = 0;
    struct RunoutHit { unsigned step; glm::vec3 impulse; };
    std::vector<RunoutHit> runout_hits;
    unsigned runout_step = 0;
    std::size_t next_hit = 0;
    bool projecting = false;
    std::optional<RideReplay> recording;
    std::unique_ptr<ReviewRecording> review_recording;
    RouteRecorder* route_recorder = nullptr;
    std::array<int, 4> markers;
    std::array<int, 2> runout_markers;
    std::vector<int> gate_ticks;
    std::array<int, 3> centiseconds;
    unsigned steps, air, pushes, jumps, impacts;

    Data(const RiderConfig& config, std::shared_ptr<const RideTrack> world, CourseMode event, RaceDistance length,
         std::string_view board, RideSpawn start_point)
        : RiderMotion(config, start_point, world->objects.objects()),
          track(std::move(world)), surface(track->surface), mode(event), distance(length),
          gates(track->gates), spawn(start_point),
          start(read_start_tuning(config)), board_config(config.game, board),
          settings(read_downhill_settings(config, board_config)),
          controls(read_ride_dispatch_tuning(config)), predictions(read_ride_balance_tuning(config)),
          countdown(track->countdown), timer(countdown, checkpoint_count(gates), distance),
          sampler(config.game, config.character, animator.current()),
          half_width(sampler.board_half_extent(config.game, board_config).x) {}

    void configure(const Installation& game, std::string_view course, std::string_view weather) {
        weather_key = weather;
        const auto directory = course_content_directory(course);
        // G 100db8e7: the level flag, not the competition type, selects
        // halfpipe movement. Practice has it in three of its four weathers.
        const auto level = read_settings(game.require(directory + weather_key + "/level_data.txt"));
        if (halfpipe_level(level))
            pipe.emplace(game, directory, surface.terrain(), settings.forces.mass);
        // G 1007940c: Practice tracks jumps too, independently of wall assistance.
        if (mode == CourseMode::BigAir || mode == CourseMode::Halfpipe || mode == CourseMode::Practice)
            judge = read_trick_judge(game, course);
        if (mode == CourseMode::BigAir || mode == CourseMode::Halfpipe) {
            if (const auto* config = find_setting(level, "Speaker"))
                speaker.emplace(text(config->children, "phrase_file", ""),
                                text(config->children, "speaker_sample_dir", ""));
        }
        restart();
    }

    void refresh_feet() {
        foot_animation = display;
        feet = sampler.sample_feet(foot_animation);
    }

    void begin_draw_tick() {
        // G 10084d1c keeps the last capture even when recovery primes a new pose.
        // The initial preview is not a capture; G 10084c50 uses latest twice.
        if (has_captured_pose)
            previous_draw = DrawCorrections{frame.display_position(), display.left_leg_adjustment,
                                            display.right_leg_adjustment};
    }

    void reset_pose() {
        // G 10097b90 invalidates the rider's obstacle lookup on placement.
        scene.obstacle_cache.reset();
        // G 100982eb..10098342: a reset overwrites any pre-move handicap.
        settings.impulse.reference_speed = board_reference_speed;
        balance = {};
        if (pipe) pipe->reset();
        previous_heights.reset();
        processed_steering = 0;
        prime_pose();
    }

    void prime_pose() {
        // G 1008d670 -> 1008aa52 reads the input provider after placement.
        // The control reset clears squat, not the held steering ramp. Even
        // after this board is resampled, its height survives in the probes.
        animator.reset(dispatch.reversed, rider, keys.steering);
        legs.reset();
        ++pose_placement;
        pose_phase = 1;
        display = animator.current();
        refresh_feet();
        scene.board = board_frame(rider.body, feet, sampler.board_offset(), display.flip_output_z);
        // G 10084a36 / 10084aa0 → 1008d6ad: the reset pose consumes the
        // first leg sample. Countdown copies it; the first move holds it.
        frame.display_y = legs.step(display, animator.allows_foot_probes(), feet, half_width, surface, rider, {}, random_state);
        scene.previous_shape = ride_hull(rider.body, scene.board);
        scene.previous_rotation = rider.body.rotation;
        metrics.resume(rider.body.position);
    }

    double voice_seconds() const {
        return field_voice_tick ? double(*field_voice_tick) / 100 : wall_sound_seconds();
    }

    void restart() {
        random_state = 1;
        frame = {};
        metrics = {};
        tricks = {};
        voice = collision = {};
        tree_impact.reset();
        vibration = {};
        if (field_voice_tick) *field_voice_tick = 0;
        if (voice_rules) voice_rules->reset(voice_seconds());
        simplified = false;
        has_captured_pose = false;
        previous_draw.reset();
        scene.objects = track->objects.objects();
        frame.checkpoints = checkpoint_count(gates);
        timer = RaceTiming(countdown, frame.checkpoints, distance);
        if (recording) recording->clear();
        if (review_recording) review_recording->restart(frame.checkpoints);
        markers.fill(-1);
        runout_markers.fill(-1);
        gate_ticks.assign(gates.size(), -1);
        centiseconds.fill(-1);
        steps = air = pushes = jumps = falls = impacts = recoveries = contacts = manual = 0;
        runout_hits.clear();
        runout_step = next_hit = 0;
        keys = {};
        dispatch = {};
        dispatch.reversed = goofy; // G 10095e98: initial controller stance.
        recovery = RideRecovery(spawn);
        rider = start_downhill(surface.terrain(), start_body(surface.terrain(), spawn, start, goofy));
        reset_pose();
        publish_motion();
        older = frame.position;
        frame.previous_display_position = frame.display_position();
        publish_timer();
    }

    void publish_motion() {
        frame.position = rider.body.position;
        frame.velocity = rider.velocity.linear;
        frame.speed = rider.motion.speed;
        frame.airborne = rider.motion.no_contact;
        frame.falling = dispatch.falling;
        frame.reversed = dispatch.reversed;
        frame.control_state = dispatch.state;
        frame.jump_load = dispatch.charge.load_fraction;
        frame.spin_load = dispatch.first_offset;
        frame.flip_load = dispatch.second_offset;
        frame.animation_state = animator.state();
        for (int i = 0; i < 9; ++i) frame.rotation[i % 3][i / 3] = rider.body.rotation[i];
    }

    void publish_timer() {
        const bool completes_trick_ride = judge && !frame.terminal() && race_ended(timer.phase());
        frame.phase = timer.phase();
        frame.ready = timer.ready_visible();
        frame.go = timer.go_visible();
        frame.released = timer.player_released();
        frame.seconds_to_release = timer.seconds_to_release();
        frame.elapsed = timer.elapsed_seconds();
        if (completes_trick_ride && !frame.score) tricks.clear_caption();
        std::ranges::copy(timer.results(), frame.results.begin());
    }

    void reset(RecoveryCause cause) {
        if (cause == RecoveryCause::manual) {
            dispatch.reset(dispatch.reversed); // G 1008519f retains the current stance.
            if (voice_rules) voice_rules->cancel_fall();
            ++manual;
        } else ++recoveries;
        recovery.queue(cause);
        recovery.apply(rider, surface.terrain(), start, dispatch.reversed);
        reset_pose();
        // G 1008487f..95 resets both positions for a normal return.
        older = frame.position = rider.body.position;
    }

    void capture_cue(RideSoundCapture::Kind kind, const RideSoundEvent& event) {
        if (sound_capture && sound_capture->enabled && sound_slot && !event.file.empty())
            sound_capture->cues.push_back({kind, *sound_slot, event});
    }

    void capture_gate(std::size_t index, RaceGate stage) {
        if (sound_capture && sound_capture->enabled && (sound_slot || stage == RaceGate::start))
            sound_capture->cues.push_back({RideSoundCapture::Kind::gate, 0, {.file = {}, .source = index}});
    }

    void hit_by_rider(glm::vec3 impulse) {
        if (projecting) runout_hits.push_back({runout_step, impulse});
        ++contacts;
        dispatch.hit_by_rider(rider, settings, impulse);
        falls += !frame.falling && dispatch.falling;
        frame.falling = dispatch.falling;
        frame.velocity = rider.velocity.linear;
        if (voice_rules && !material_only) {
            const auto line = voice_rules->request(RiderLine::hit_by_other, voice_seconds(), true);
            if (!line.file.empty()) {
                voice = line;
                capture_cue(RideSoundCapture::Kind::speech, line);
            }
        }
    }

    static float posted_time(int value) {
        return value > 0 ? float(value / 100 + value % 100 * double(.01f)) : 0.f;
    }

    void score(bool leads_field, ReviewRecording* review, std::span<ReviewRecording* const> review_grid,
               std::array<float, 3>* standings, bool feedback_only = false, bool checkpoint_feedback = false) {
        // G 10084ae6 uses the position from two updates ago. Repeated
        // checkpoint callbacks refresh the score but do not reset the clock.
        const auto previous = older;
        older = frame.position;
        const bool checkpoint_sound = checkpoint_feedback && sound_capture && sound_capture->enabled && sound_slot;
        const bool late_split = feedback_only && !projecting && frame.phase == RacePhase::missed_checkpoint;
        if (feedback_only && projecting && !standings) return;
        for (std::size_t index = 0; index < gates.size(); ++index) {
            const auto& gate = gates[index];
            const auto stage = static_cast<RaceGate>(gate.stage);
            // Runout can refresh the host row and recorder, never the
            // crossing snapshot or a standalone export of that snapshot.
            if (feedback_only && (stage == RaceGate::start || stage == RaceGate::finish)) continue;
            if (!crosses_race_gate(gate, previous, rider.body.position)) continue;
            if (review && stage != RaceGate::start) {
                if (stage != RaceGate::finish) review->mark(gate.stage);
                else if (!race_ended(timer.phase())) review->mark_finish();
            }
            // G 100528c9/10052cda: posting a split is independent of
            // accepting it on the timer. A zero or repeated split can
            // overwrite another rider's entry under the same name.
            if (standings && (stage == RaceGate::checkpoint_one || stage == RaceGate::checkpoint_two))
                (*standings)[gate.stage - 1] = posted_time(boarder::centiseconds(timer.elapsed_seconds()));
            if (feedback_only) {
                if (!projecting) runout_markers[gate.stage - 1] = int(frame.tick + runout_step);
                // G 1007f950 can refill a cleared timer slot.
                if (late_split) timer.cross(stage);
                if (checkpoint_sound) capture_gate(index, stage);
                continue;
            }
            const bool accepted = timer.cross(stage);
            if (accepted && stage == RaceGate::start) {
                // G 1005252f/d2 stamps each recorder at its own cursor.
                // A lane already dispatched in this cycle can be one ahead.
                if (review_grid.empty()) {
                    if (review) review->mark_start();
                } else {
                    for (auto* track : review_grid) track->mark_start();
                }
            }
            if (!accepted && (stage == RaceGate::start || stage == RaceGate::finish)) {
                // The network field can start the lockstep timer on a different
                // seat's sweep. The local start cue still needs its own sweep;
                // LiveAudio deduplicates the first audible start separately.
                // G 10052fd6 also beeps at a finish before the clock starts.
                if (stage == RaceGate::start || timer.phase() == RacePhase::awaiting_start)
                    capture_gate(index, stage);
                continue;
            }
            // G 1008540a: even a missed gate posts the raw finish clock.
            if (standings && stage == RaceGate::finish)
                (*standings)[2] = posted_time(boarder::centiseconds(timer.elapsed_seconds()));
            // G 1007fa6d still calls 10085370 on a missed split. The verdict
            // precedes the finish turn and pose, even when the time is zero.
            if (stage == RaceGate::finish && judge && mode != CourseMode::Practice) {
                frame.score = judge_tricks(*judge, tricks.hits());
                tricks.finish(*judge, *frame.score);
            }
            if (stage == RaceGate::finish && voice_rules && !material_only) {
                // G 100855f0..10085680: use the previous HUD rank, or the
                // unrounded time argument (zero on a missed split) in mode 7.
                const float result = timer.phase() == RacePhase::finished ? timer.elapsed_seconds() : 0.f;
                if (leads_field || result < time_target) {
                    voice = voice_rules->request(RiderLine::victory, voice_seconds(), true);
                    capture_cue(RideSoundCapture::Kind::speech, voice);
                }
            }
            capture_gate(index, stage);
            gate_ticks[index] = markers[gate.stage] = int(frame.tick);
            if (gate.stage > 0) centiseconds[gate.stage - 1] = int(double(timer.elapsed_seconds()) * 100);
        }
    }

    glm::vec3 geometry_position() const {
        // G 10084e90 at t=1: the primed pose is not a capture. Before
        // this rider's first update, 10094602 sees the physics origin.
        return has_captured_pose ? frame.display_position() : frame.position;
    }

    void sample_route(RouteRecorder& recorder, float jump_pulse, std::optional<float> scenery_radius) const {
        const auto position = geometry_position();
        recorder.sample(position.x, position.z, jump_pulse, scenery_radius);
    }

    ReviewRecording* review_sink() {
        return review_recording && !review_recording->overflowed() ? review_recording.get() : nullptr;
    }

    void capture_review(ReviewRecording* review) const {
        if (review) review->append(frame.display_position(), frame.rotation, display, cant_angle(), frame.airborne);
    }

    enum class Driver { human, rival, hidden_rival };

    void move(Driver driver, bool return_to_track, std::uint32_t& seed, ReviewRecording* review,
              std::span<ReviewRecording* const> review_grid = {}, bool leads_field = false,
              bool checkpoint_feedback = false, std::array<float, 3>* standings = nullptr) {
        if (field_voice_tick) ++*field_voice_tick;
        const bool rival = driver != Driver::human;
        auto* const recorder = route_recorder && !rival && !projecting && !race_ended(timer.phase())
            ? route_recorder : nullptr;
        // G 10084a3d swaps the two pose buffers before 10095f40 dispatches
        // controls. The high-air voice reads the recycled pose (two moves
        // back); a recovery resets physics but does not erase those poses.
        const auto last_origin = frame.display_position();
        // G 10085300 can return the rider even while the start holds movement.
        if (return_to_track) reset(RecoveryCause::manual);
        // The grid needs a neutral preview before input is available. The
        // first real poll precedes the prime even during the countdown.
        else if (!has_captured_pose && keys.steering != 0) prime_pose();
        has_captured_pose = true;
        vibration = {};
        tree_impact.reset();
        if (!timer.player_released()) {
            frame.previous_display_position = last_origin;
            if (return_to_track) publish_motion();
            capture_review(review);
            if (recorder) sample_route(*recorder, 0.f, std::nullopt);
            // G 10084c37 observes the captured pose even during countdown.
            if (!rival) recovery.observe(track->paths, geometry_position());
            return;
        }
        // G 10096123..1009618f consumes one draw on old contact, even
        // when the local output is silent or the controller is a pilot.
        if (!rider.motion.no_contact) {
            const unsigned draw = career_random(seed);
            if (driver == Driver::human)
                vibration = ground_ride_vibration(rider.motion.speed, processed_steering, draw);
        }
        const auto& terrain = surface.terrain();
        update_ride_balance(balance, predictions, terrain, rider.body.position, rider.motion);
        const bool slowing_down = driver == Driver::human && keys.longitudinal < 0 && !dispatch.falling;
        const auto input = dispatch_ride(dispatch, controls, settings, rider, keys, animator.state(), balance.ready);
        if (voice_rules && !material_only) {
            voice = voice_rules->dispatch(input, dispatch, frame.previous_display_position,
                                          rider.motion.published_velocity, settings.finish.jump.max_load_time,
                                          terrain, voice_seconds(), true);
            capture_cue(RideSoundCapture::Kind::speech, voice);
        }
        frame.previous_display_position = last_origin;
        if (input.reset_requested) reset(RecoveryCause::fall);
        if (input.damp_rotation) break_ride_trick(rider.body, controls);
        const auto heights = board_probe_heights(rider.body, scene.board.position, scene.board.rotation,
                                                 previous_heights ? &*previous_heights : nullptr);
        previous_heights = heights;
        frame.probe_heights = heights;
        // Race AI constructor (US 10129bc6, EU 10129b26) raises standard
        // grip and disables single-tip drag. A remote human uses neither.
        const RideAnimation pose{input.entry_state, input.state, input.pending_state, input.animation_state,
                                 input.state_seconds, input.first_offset, input.second_offset, input.pitch,
                                 rival ? 1.5f : 1.f, input.reversed, input.falling, rival, heights, balance.target, input.jump};
        // G 1009ac94 and 1009bb12 still visit the trick observer after
        // crossing. A pending landing can give feedback, not rescore the run.
        auto* const observer = judge ? &tricks : nullptr;
        if (observer) observer->begin_tick(*judge, input.state == 6 ? dispatch.trick : 0, goofy);
        RideIntersections intersections{};
        intersections.scene = &scene;
        intersections.select_scene_contact = recorder != nullptr;
        intersections.event = {pipe ? &*pipe : nullptr, observer, input.reversed};
        const auto result = step_downhill(rider, settings, surface, keys, pose, intersections);
        collision = result.collision_sound;
        if (!projecting) tree_impact = result.tree_impact;
        capture_cue(RideSoundCapture::Kind::impact, collision);
        if (voice_rules && !material_only) voice_rules->accept(result);
        dispatch.accept(result);
        if (!std::isfinite(rider.motion.speed) || !std::isfinite(rider.body.position.y))
            throw std::runtime_error("Invalid rider motion at tick " + std::to_string(frame.tick));
        if (!frame.terminal()) {
            score(leads_field, review, review_grid, standings);
            // The finish callback sets the turn after physics, but before
            // this tick's pose reads it, even when it validated zero seconds.
            // G 10084b36, 100855cf, 1008aa56.
            const auto phase = timer.phase();
            if (phase == RacePhase::finished || phase == RacePhase::missed_checkpoint)
                keys = keys.finish_turn();
        } else {
            score(false, review, {}, standings, true, checkpoint_feedback);
        }
        // Trick requests and the verdict consume their phrase draws before
        // the capture's leg tremor. They keep running during projected turns.
        if (announcer && !tricks.speech().empty())
            announcer->submit(tricks.speech(), frame.tick + runout_step + 1);
        processed_steering = result.input.steering;
        const RidePoseInput animation{dispatch.state, keys.steering, result.input.squatting, dispatch.reversed,
                                      input.first_offset, input.second_offset, dispatch.direction, dispatch.trick,
                                      dispatch.falling, dispatch.previous_state};
        display = animator.step(animation, rider, result);
        // G 1008d9b9 / 1008eb70: only the raw helper skeleton is cached.
        // Rigid placement and terrain correction run every simulation tick.
        if (pose_phase == 0) refresh_feet();
        // A newly visible rider may already be past phase four. G 1008eb70
        // resets after this pose; it neither takes a remainder nor resamples now.
        pose_phase = HelperPose::next_phase(pose_phase, driver == Driver::hidden_rival);
        scene.board = board_frame(rider.body, feet, sampler.board_offset(), display.flip_output_z);
        frame.display_y = legs.step(display, animator.allows_foot_probes(), feet, half_width, surface, rider, result, seed);
        if (!frame.terminal()) {
            metrics.observe(frame.tick, rider.body.position, rider.motion.speed, !rider.motion.no_contact,
                            result.input.steering != 0 && !dispatch.falling,
                            slowing_down && !dispatch.falling && !result.contact.scenery_contact,
                            input.jump.pulse > 0);
            ++steps;
            air += rider.motion.no_contact;
            pushes += result.released_push;
            jumps += input.jump.pulse > 0;
            impacts += result.impact.has_value();
            falls += !frame.falling && dispatch.falling;
        }
        publish_motion();
        capture_review(review);
        // G 10084bec samples the captured pose after gates and before the clock.
        // The finish callback disarms recording before this tick can contribute.
        if (recorder && !race_ended(timer.phase()))
            sample_route(*recorder, input.jump.pulse, result.selected_scene_radius);
        // G 10084c02 also ticks the stopped actor's +14 clock. end_tick
        // handles the crossing itself. A projected human repeats these
        // moves visibly later; only that second pass owns the live timer.
        if (frame.crossed_finish() && !projecting) timer.step();
        // G 10084c37 uses the captured pose; AI_Player has no safety tracker.
        if (!rival) recovery.observe(track->paths, geometry_position());
    }
};

LiveRide::LiveRide(const Installation& game, std::string_view course, std::string_view player,
                   std::string_view board, std::string_view weather, bool record_replay, RaceDistance distance, bool goofy,
                   RideLoad load) {
    const auto config = resource_key(course);
    if (course_mode(config) == CourseMode::Preview)
        throw std::runtime_error("Select a downhill, Practice, Ramp or Halfpipe course from --list-tracks");
    if (record_replay && distance == RaceDistance::FirstCheckpoint)
        throw std::runtime_error("A qualifying split is not a full-course replay");
    const auto spawn = load.championship_practice ? read_practice_spawn(game, config) : read_solo_spawn(game, config);
    auto track = std::move(load.retained);
    if (!track) track = std::make_shared<RideTrack>(game, config, weather, load);
    data_ = std::make_unique<Data>(RiderConfig(game, player), std::move(track),
                                   course_mode(config), distance, board, spawn);
    data_->goofy = goofy;
    data_->configure(game, config, weather);
    if (record_replay) data_->recording.emplace();
}
LiveRide::LiveRide(const Installation& game, const LiveRide& owner, std::string_view player,
                   std::string_view board, const RideSpawn& spawn, unsigned slot, bool goofy)
    : data_(std::make_unique<Data>(RiderConfig(game, player), owner.data_->track, CourseMode::Downhill,
                                   RaceDistance::Full, board, spawn)) {
    data_->goofy = goofy;
    line_up(spawn, slot);
}

void LiveRide::line_up(const RideSpawn& spawn, unsigned slot) {
    data_->spawn = spawn;
    data_->countdown.player_delay = data_->countdown.prompt_delay = float(slot);
    restart();
}

glm::vec3 LiveRide::finish_point() const {
    // G 10052f21: the last initialized finish point sets the distance target.
    return glm::vec3(std::ranges::find_last(data_->gates, 3u, &CourseGate::stage).front().center);
}

glm::vec3 LiveRide::geometry_position() const { return data_->geometry_position(); }

RivalFrame LiveRide::snapshot() const {
    const auto& f = frame();
    // G 10084de9..4e09 at t=1 returns the previous physics orientation,
    // unlike the position query which prefers the current capture.
    const auto& basis = data_->scene.previous_rotation;
    const auto position = data_->geometry_position();
    // Both evasion vtables call G 10084f80. An unreleased rider has
    // launch momentum, but no published velocity for another pilot to see.
    return {position, data_->rider.motion.published_velocity, {basis[0], basis[3], basis[6]}, f.speed, f.control_state,
            f.falling, f.reversed, {basis[2], basis[5], basis[8]}, f.terminal()};
}

LiveRide::~LiveRide() = default;
const LiveFrame& LiveRide::frame() const { return data_->frame; }
std::span<const float> LiveRide::timer_results() const { return data_->timer.results(); }
unsigned LiveRide::scene_tick() const { return data_->frame.tick + data_->runout_step; }
void LiveRide::record_route(RouteRecorder& recorder) { data_->route_recorder = &recorder; }
std::span<const int> LiveRide::gate_ticks() const { return data_->gate_ticks; }
std::span<const CourseGate> LiveRide::gates() const { return data_->gates; }
glm::vec3 LiveRide::published_velocity() const { return data_->rider.motion.published_velocity; }
std::shared_ptr<const RideTrack> LiveRide::retain_track() const { return data_->track; }
const HeightField& LiveRide::terrain() const { return data_->surface.terrain(); }
std::uint32_t LiveRide::placement_seed() const { return data_->track->placement_seed; }
std::uint32_t LiveRide::seed_after_placement() const { return data_->track->objects.seed_after_placement(); }
bool LiveRide::uses_halfpipe() const { return data_->pipe.has_value(); }

void LiveRide::configure_pipe_playback(PipePlayback playback) {
    if (playback == PipePlayback::assisted && !data_->pipe)
        throw std::runtime_error("This ride recording requires Halfpipe assistance in the selected weather");
    if (playback == PipePlayback::legacy && data_->pipe)
        data_->pipe->use_legacy_forecast();
}
const MaterialMap& LiveRide::material_map() const { return data_->surface.material_map(); }
std::string_view LiveRide::weather() const { return data_->weather_key; }
GhostTiming LiveRide::measure_ghost(const Trajectory& replay) const {
    return ghost_timing(data_->gates, data_->countdown, replay);
}
std::optional<GhostTiming> LiveRide::measure_numbered_ghost(const Trajectory& replay) const {
    return numbered_ghost_timing(data_->gates, data_->countdown, replay);
}

void LiveRide::save_replay(const fs::path& file, std::string_view rider) const {
    save_recording(file, rider, false);
}

void LiveRide::save_ghost(const fs::path& file, std::string_view rider) const {
    save_recording(file, rider, true);
}

void LiveRide::save_recording(const fs::path& file, std::string_view rider, bool include_runout) const {
    const auto phase = data_->frame.phase;
    const bool late_award = include_runout && phase == RacePhase::missed_checkpoint &&
                            eligible_race_time(posted_times());
    if (!data_->recording || (phase != RacePhase::finished && !late_award))
        throw std::runtime_error("A recorded finish with all checkpoints is required to save a replay");
    // Start, refreshed checkpoint markers, then finish in the final slot.
    std::array<std::uint32_t, 3> markers;
    const auto checkpoints = data_->frame.checkpoints;
    for (unsigned i = 0; i < checkpoints; ++i) markers[i] = data_->markers[i];
    markers[checkpoints] = data_->markers.back();
    const auto count = include_runout ? data_->recording->size() : data_->frame.tick;
    // G 1009e780/90: the last checkpoint and finish share a slot.
    // A checkpoint during the coast can be its last writer.
    if (include_runout) {
        for (unsigned i = 0; i < checkpoints; ++i) {
            const auto tick = data_->runout_markers[i];
            if (tick >= 0) markers[i + 1] = tick;
        }
    }
    data_->recording->save(file, rider, std::span(markers).first(checkpoints + 1), count,
                           include_runout ? RideReplay::Kind::numbered : RideReplay::Kind::standalone);
}

void LiveRide::enable_review() {
    if (!data_->review_recording) data_->review_recording = std::make_unique<ReviewRecording>(frame().checkpoints);
}
const ReviewRecording& LiveRide::review() const { return *data_->review_recording; }
ReviewRecording* LiveRide::review_sink() { return data_->review_sink(); }

PoseSampler& LiveRide::sampler() { return data_->sampler; }
const PoseSampler& LiveRide::sampler() const { return data_->sampler; }
const BoardConfig& LiveRide::board_config() const { return data_->board_config; }
const BoardFrame& LiveRide::physics_board() const { return data_->scene.board; }
const ReplayAnimation& LiveRide::foot_animation() const { return data_->foot_animation; }
LiveRide::HelperPose LiveRide::helper_pose() const {
    return {data_->animator.current(), data_->pose_placement, data_->pose_phase};
}
HeadMarkers LiveRide::head_markers(const ReplayAnimation& helpers) const {
    return data_->sampler.head_markers(helpers);
}
glm::mat3 LiveRide::camera_rotation() const {
    // G 10012744 calls the orientation accessor at alpha 1 (10084dfa).
    const auto& basis = data_->scene.previous_rotation;
    return {{basis[0], basis[3], basis[6]}, {basis[1], basis[4], basis[7]}, {basis[2], basis[5], basis[8]}};
}
RiderPose LiveRide::pose(std::optional<unsigned> level) {
    data_->sampler.set_live_pose(data_->display);
    return data_->sampler.live_pose(level);
}
glm::vec3 LiveRide::draw_origin() const {
    const auto& data = *data_;
    return data.previous_draw ? data.previous_draw->origin : data.frame.display_position();
}
RiderPose LiveRide::draw_pose(std::optional<unsigned> level) {
    auto& data = *data_;
    if (!data.previous_draw) return pose(level);
    const auto& prior = *data.previous_draw;
    // G 1008dcd0 combines the latest clip and flip with the prior leg corrections.
    data.sampler.set_live_pose({data.display.pose, prior.left_leg_adjustment,
                                prior.right_leg_adjustment, data.display.flip_output_z});
    return data.sampler.live_pose(level);
}
std::span<const TrickSpeech> LiveRide::speech() const { return data_->tricks.speech(); }
float LiveRide::prompt_seconds() const { return data_->timer.prompt_seconds(); }
std::string_view LiveRide::trick_caption() const { return data_->tricks.caption(); }
void LiveRide::enable_rider_voice(const Installation& game, std::string_view player, bool material_only) {
    data_->voice_rules = std::make_unique<RiderSounds>(game, player, speech_seed(), wall_sound_seconds());
    data_->material_only = material_only;
}
void LiveRide::begin_field_voice(const Installation& game, std::string_view player, std::uint32_t& seed,
                                SpeechClock clock) {
    data_->field_voice_tick = 0;
    data_->material_only = false;
    try {
        data_->voice_rules = std::make_unique<RiderSounds>(game, player, seed, 0, clock);
    } catch (const std::runtime_error& error) {
        data_->voice_rules.reset();
        std::cerr << "Rider voice unavailable for " << player << ": " << error.what() << '\n';
    }
}
bool LiveRide::judged_tricks() const {
    return data_->mode == CourseMode::BigAir || data_->mode == CourseMode::Halfpipe;
}

RideAnnouncer* LiveRide::begin_announcer(const Installation& game, std::string_view course,
                                        std::string_view character, bool exhibition) {
    const auto& speaker = data_->speaker;
    if (!speaker) return nullptr;
    auto& announcer = data_->announcer;
    announcer = std::make_unique<RideAnnouncer>(game, speaker->phrases, speaker->samples, resource_key(character),
        trick_discipline(data_->mode == CourseMode::BigAir, course_content_directory(course)),
        0.f, data_->random_state, RideAnnouncer::Clock::simulation);
    using enum RideAnnouncer::Introduction;
    announcer->introduce(exhibition ? event_and_rider : rider_only);
    return announcer.get();
}

bool LiveRide::uses_simulated_voice() const { return data_->field_voice_tick.has_value(); }
void LiveRide::end_field_voice() {
    data_->voice_rules.reset();
    data_->field_voice_tick.reset();
    data_->voice = {};
}
void LiveRide::field_material_voice(const RideAudioUpdate& update) {
    auto& data = *data_;
    if (!data.voice_rules) return;
    // The observer runs before the move; share that turn's clock with
    // dispatch, finish and subsequent rider contacts.
    auto line = data.voice_rules->material(update, (double(*data.field_voice_tick) + 1) / 100, true);
    if (data.sound_capture && data.sound_capture->enabled && data.sound_slot && !line.file.empty()) {
        line.position = data.geometry_position();
        data.sound_capture->cues.push_back({RideSoundCapture::Kind::material_speech, *data.sound_slot,
                                            line, published_velocity()});
    }
}
void LiveRide::capture_sound(RideSoundCapture* capture, std::optional<std::size_t> slot) {
    data_->sound_capture = capture;
    data_->sound_slot = slot;
}
void LiveRide::set_time_attack_target(float finish_seconds) { data_->time_target = finish_seconds; }
RideVibration LiveRide::vibration() const { return data_->vibration; }
RideSoundEvent LiveRide::collision_sound() const { return data_->collision; }
const std::optional<TreeImpact>& LiveRide::tree_impact() const { return data_->tree_impact; }
RideSoundEvent LiveRide::rider_voice() const { return data_->voice; }
RideSoundEvent LiveRide::material_voice(const RideAudioUpdate& update) {
    if (!data_->voice_rules || data_->field_voice_tick) return {};
    return data_->voice_rules->material(update, wall_sound_seconds(), true);
}
RideAudioInput LiveRide::audio_input() const {
    const auto& frame = data_->frame;
    const auto& axes = data_->scene.board.rotation;
    // G 100a16f4 requests Geometry +10 at t=1.
    return {data_->surface.sample(frame.position.x, frame.position.z).tile, data_->geometry_position(), published_velocity(),
            data_->cant_angle(), frame.airborne, glm::vec3(axes[2], axes[5], axes[8])};
}
RideAudioInput LiveRide::remote_audio_input(const RemoteRider& remote, unsigned observer) const {
    // G 100a1668 dispatches through rider+2c. G 10083090 adds ec to
    // that subobject, reading the estimate at +118, not collision velocity.
    // 10122554 copies the airborne bit; 10122571 sets received cant to zero.
    const auto position = remote.body().position;
    const auto axes = remote.board(observer).rotation;
    return {data_->surface.sample(position.x, position.z).tile, position, remote.estimated_velocity(), 0,
            remote.airborne(), glm::vec3(axes[2], axes[5], axes[8])};
}
void LiveRide::restart() { data_->restart(); }
void LiveRide::step(RideActions actions, bool return_to_track) {
    if (frame().terminal()) return;
    move(actions, return_to_track);
    end_tick(false);
}

void LiveRide::project_runout(const std::function<void()>& advance_field) {
    // CPU finishing times need a moving human, not a frozen obstacle.
    // Present the crossing first, then replay just the contacts at 100 Hz.
    auto& data = *data_;
    RiderMotion crossing = data;
    // A pending landing can change hit details and speech after the score
    // has posted. Keep its draws but expose only the crossing to the caller.
    std::optional<TrickTracker> crossing_tricks;
    if (data.judge) crossing_tricks.emplace(data.tricks);
    const auto crossing_step = data.runout_step;
    // Projected ticks still consume the field's speech draws for scoring.
    // All riders share this capture; only visible turns submit output.
    const bool capture_enabled = data.sound_capture && data.sound_capture->enabled;
    if (capture_enabled) data.sound_capture->enabled = false;
    data.projecting = true;
    advance_field();
    data.projecting = false;
    if (capture_enabled) data.sound_capture->enabled = true;
    data.runout_step = crossing_step;
    if (crossing_tricks) data.tricks = std::move(*crossing_tricks);
    static_cast<RiderMotion&>(data) = std::move(crossing);
}

void LiveRide::ride_out(RideActions actions, std::array<float, 3>* standings, bool record_ghost_runout,
                        bool return_to_track) {
    auto& data = *data_;
    if (!data.frame.crossed_finish()) return;
    data.begin_draw_tick();
    data.keys.poll(actions);
    data.keys = data.keys.finish_turn();
    data.move(Data::Driver::human, return_to_track, data.random_state, data.projecting ? nullptr : data.review_sink(),
              {}, false, !data.projecting, standings);
    ++data.runout_step;
    if (!data.projecting) {
        // G 1007aaf7 dispatches riders before checking the finish observer;
        // 10084bd9 keeps recording while the host waits to offer the ghost.
        if (record_ghost_runout && data.recording)
            data.recording->append(scene_tick(), data.frame, data.display, data.cant_angle());
        while (data.next_hit < data.runout_hits.size() && data.runout_hits[data.next_hit].step == data.runout_step)
            data.hit_by_rider(data.runout_hits[data.next_hit++].impulse);
    }
}

void LiveRide::collide_with(LiveRide& other) {
    auto& a = *data_;
    auto& b = *other.data_;
    if (!riders_overlap(a.rider.body, a.scene.board, b.rider.body, b.scene.board)) return;
    // G 10002560: earlier hits change working momentum but not the
    // velocities published to the rest of this pass.
    const auto hits = rider_impulses(a.rider.body.position, b.rider.body.position,
                                     published_velocity(), other.published_velocity(),
                                     a.settings.forces.mass, b.settings.forces.mass);
    if (!hits) return;
    a.hit_by_rider(hits->first);
    b.hit_by_rider(hits->second);
}

unsigned LiveRide::recovery_count() const { return data_->manual + data_->recoveries; }

void LiveRide::send_snapshot(RemoteRider& remote, unsigned tick) {
    auto& data = *data_;
    // G 100850e0 copies the same completed display buffer used by the
    // recorder. Both automatic and manual respawns increment +1c4.
    remote.receive(tick, data.frame.display_position(), data.rider.body.rotation, data.display,
                   recovery_count(), data.frame.airborne, data.sampler);
}

void LiveRide::collide_with(const RemoteRider& remote, unsigned lane) {
    auto& data = *data_;
    if (!riders_overlap(data.rider.body, data.scene.board, remote, lane)) return;
    // G 100824c0 returns a fixed mass for every remote. Its +1c
    // (10082590) ignores the return impulse; never change its owner here.
    const auto hits = rider_impulses(data.rider.body.position, remote.body().position,
                                     published_velocity(), remote.velocity(), data.settings.forces.mass, 100.f);
    if (hits) data.hit_by_rider(hits->first);
}

void LiveRide::move(RideActions actions, bool return_to_track, bool leads_field,
                    std::span<ReviewRecording* const> review_grid, std::array<float, 3>* standings) {
    data_->begin_draw_tick();
    data_->keys.poll(actions);
    data_->move(Data::Driver::human, return_to_track, data_->random_state, review_sink(), review_grid,
                leads_field, false, standings);
}

void LiveRide::end_unfinished_race() {
    data_->timer.time_out();
    data_->publish_timer();
}

void LiveRide::set_reference_speed(float speed) {
    data_->settings.impulse.reference_speed = speed;
}

std::uint32_t& LiveRide::simulation_seed() { return data_->random_state; }
std::uint32_t& LiveRide::speech_seed() { return data_->speech_seed; }

void LiveRide::drive(const RivalCommand& command, std::uint32_t& seed,
                     std::span<ReviewRecording* const> review_grid, bool projecting, std::array<float, 3>& standings) {
    auto& data = *data_;
    data.begin_draw_tick();
    data.keys = command.keys;
    data.frame.blink_hidden = command.blink_hidden;
    auto& state = data.rider;
    if (command.teleport) {
        // G 1012a0ae..11e recomputes speed from the published velocity,
        // storing the squared length before taking its root.
        auto tuning = data.start;
        const glm::dvec3 v(state.motion.published_velocity);
        tuning.speed = std::sqrt(float(v.x * v.x + v.y * v.y + v.z * v.z));
        // US 1012a0a1 / EU 1012a001 pass regular stance to the controller.
        // The pilot's held input is still used on this tick.
        data.dispatch.reset(false);
        if (data.voice_rules) data.voice_rules->cancel_fall();
        state = start_downhill(terrain(), start_body(terrain(), *command.teleport, tuning));
        data.recovery = RideRecovery(*command.teleport);
        data.simplified = false;
        // G 1012a060, unlike 1008486b, leaves +f8/+104 intact. The
        // two-tick gate sweep spans this warp; hull and travel do not.
        data.reset_pose();
        ++data.recoveries;
    }
    if (command.brake > 0) {
        const auto impulse = rival_brake_impulse(state.velocity.linear, data.start.mass, command.brake);
        apply_ride_impulse(state.body, state.velocity, impulse, {});
    }
    // A simplified rider must clear geometry before solid contacts resume.
    const auto objects = data.track->objects.objects();
    data.simplified = (!command.teleport && command.simplify) || (data.simplified &&
        inside_ride_object(state.body, data.scene.previous_shape, objects, terrain(), &data.scene.obstacle_cache));
    data.scene.objects = data.simplified ? std::span<const RideObject>{} : objects;
    // G 1008dc40 clears the hidden pose flag until the next pilot dispatch.
    const bool hidden = command.pose_hidden && !command.teleport;
    data.move(hidden ? Data::Driver::hidden_rival : Data::Driver::rival, false, seed,
              projecting ? nullptr : data.review_sink(), review_grid, false, false, &standings);
}

bool LiveRide::started() const { return data_->timer.phase() != RacePhase::awaiting_start; }

void LiveRide::start_clock(unsigned tick) {
    auto& data = *data_;
    if (!data.timer.cross(RaceGate::start)) return;
    data.frame.phase = RacePhase::running;
    data.markers[0] = int(tick);
    const auto first = std::ranges::find(data.gates, 0, &CourseGate::stage);
    if (first != data.gates.end()) data.gate_ticks[first - data.gates.begin()] = data.markers[0];
}

void LiveRide::end_tick(bool shared_start) {
    auto& data = *data_;
    if (shared_start) start_clock(data.frame.tick);
    data.timer.step();
    ++data.frame.tick;
    data.publish_timer();
    if (data.recording) data.recording->append(data.frame.tick, data.frame, data.display, data.cant_angle());
}

std::array<float, 3> LiveRide::scored_times() const {
    std::array<float, 3> scores{};
    for (unsigned i = 0; i < scores.size(); ++i) {
        scores[i] = Data::posted_time(data_->centiseconds[i]);
    }
    return scores;
}

std::array<float, 3> LiveRide::posted_times() const {
    auto row = scored_times();
    // G 100528c9/10052cda post even when the raw timer refuses the
    // split. During runout the elapsed time stays at the crossing.
    for (unsigned i = 0; i < data_->runout_markers.size(); ++i)
        if (data_->runout_markers[i] >= 0) row[i] = Data::posted_time(centiseconds(frame().elapsed));
    return row;
}

nlohmann::json LiveRide::race_status() const {
    const auto p = frame().position;
    return {{"phase", race_phase_names[unsigned(frame().phase)]}, {"gate_ticks", data_->markers},
            {"after_finish_seconds", data_->timer.after_finish_seconds()},
            {"position", {p.x, p.y, p.z}}, {"recoveries", data_->recoveries},
            {"manual_recoveries", data_->manual}, {"rider_contacts", data_->contacts}};
}

nlohmann::json LiveRide::report() const {
    const auto& data = *data_;
    const auto& frame = data.frame;
    const auto xyz = [](glm::vec3 p) { return std::array{p.x, p.y, p.z}; };
    nlohmann::json report{{"mode", "experimental_solo_downhill"}, {"tick", frame.tick}, {"physics_steps", data.steps},
            {"phase", race_phase_names[unsigned(frame.phase)]}, {"elapsed", frame.elapsed},
            {"results", std::span(frame.results).first(data.timer.results().size())},
            {"after_finish_seconds", data.timer.after_finish_seconds()},
            {"gate_ticks", data.markers}, {"score_centiseconds", data.centiseconds}, {"position", xyz(frame.position)},
            {"rotation", data.rider.body.rotation}, {"velocity", xyz(frame.velocity)}, {"speed", frame.speed},
            {"probe_heights", frame.probe_heights}, {"board_origin", xyz(data.scene.board.position)},
            {"display_position", xyz(frame.display_position())}, {"display_shift", frame.position.y - frame.display_y},
            {"goofy", data.goofy}, {"reversed", frame.reversed},
            {"movement", data.metrics.report()},
            {"airborne", frame.airborne}, {"airborne_steps", data.air}, {"falling", frame.falling},
            {"control_state", frame.control_state}, {"animation_state", frame.animation_state},
            {"ready", frame.ready}, {"go", frame.go}, {"released", frame.released}, {"jumps", data.jumps},
            {"pushes", data.pushes}, {"sweeps", data.impacts}, {"rider_contacts", data.contacts},
            {"falls", data.falls}, {"auto_recoveries", data.recoveries},
            {"manual_recoveries", data.manual}, {"objects", data.track->objects.objects().size()},
            {"safety_paths", data.track->paths.size()}, {"parity", "unverified"}};
    if (frame.phase == RacePhase::missed_checkpoint) report["timer_results"] = data.timer.results();
    if (data.judge) {
        report["mode"] = data.mode == CourseMode::Practice ? "experimental_practice" :
                         data.judge->halfpipe ? "experimental_halfpipe" : "experimental_big_air";
        report["trick_caption"] = trick_caption();
        auto& hits = report["hits"] = nlohmann::json::array();
        for (const auto& hit : data.tricks.hits())
            hits.push_back({{"samples", hit.samples}, {"side", hit.side}, {"height", hit.height}, {"flips", hit.flips},
                            {"half_turns", hit.half_turns}, {"landing", hit.landing}, {"grab_ratio", hit.grab_ratio},
                            {"alley_oop", hit.alley_oop}, {"fakie", hit.fakie}, {"fell", hit.fell}});
        if (frame.score) {
            const auto& [height, straight, rotation, technical] = frame.score->components;
            report["score"] = {{"amplitude", height}, {"non_rotation", straight}, {"rotation", rotation},
                               {"technical", technical}, {"total", frame.score->total}};
        }
    }
    return report;
}
} // namespace boarder

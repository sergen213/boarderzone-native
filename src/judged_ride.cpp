#include "judged_ride.hpp"
#include "club_stage.hpp"
#include "ride_announcer.hpp"
#include "live_ride.hpp"
#include "installation.hpp"

namespace boarder {
JudgedRide::JudgedRide(const Installation& game, LiveRide& ride, std::string_view course,
                       std::string_view character, std::optional<SnowField> snow, unsigned sound_phase,
                       unsigned recorded_runout, bool exhibition, bool legacy_trick)
    : JudgedRide(game, ride, course, character, std::move(snow), sound_phase, recorded_runout,
                 exhibition, legacy_trick, ride.seed_after_placement()) {}

JudgedRide::JudgedRide(const Installation& game, LiveRide& ride, std::string_view course,
                       std::string_view character, ClubStage& stage)
    : JudgedRide(game, ride, course, character, std::move(stage.snow), stage.phase,
                 0, false, false, stage.shuffle_seed) {
    stage.snow.reset();
    observer_.reset_observer(stage.observer);
    // As in RaceField, the reset eye and previous camera matrix reach Paint together.
    if (snow_) snow_->paint_race(glm::vec3(0), stage.forward, 0, ride_.simulation_seed());
}

JudgedRide::JudgedRide(const Installation& game, LiveRide& ride, std::string_view course,
                       std::string_view character, std::optional<SnowField>&& snow, unsigned sound_phase,
                       unsigned recorded_runout, bool exhibition, bool legacy_trick, std::uint32_t shuffle_seed)
    : ride_(ride), tricks_(ride.judged_tricks()), camera_rate_(tricks_ && !legacy_trick),
      observer_(game, ride, course_content_directory(course), 1, 1, false, tricks_),
      voices_(game, sound_phase), snow_(std::move(snow)),
      music_{music_playlist(game, PlaylistUse::race), shuffle_seed}, recorded_runout_(recorded_runout) {
    auto& seed = ride_.simulation_seed();
    seed = music_.route_seed();
    ride_.begin_field_voice(game, character, seed, tricks_ ? SpeechClock::reference : SpeechClock::steady);
    if (tricks_) announcer_ = ride_.begin_announcer(game, course, character, exhibition);
}

std::uint32_t JudgedRide::random_state() const { return ride_.simulation_seed(); }

void JudgedRide::set_practice_runout(unsigned ticks) {
    // The finish rail takes over on the crossing update. The last rider
    // velocity in the ring is the one published just before that update.
    observer_.full_race = true;
    recorded_runout_ = ticks;
}

void JudgedRide::finish_judging(std::uint32_t seed) {
    ride_.simulation_seed() = seed;
}

void JudgedRide::begin_club_review() {
    observer_.enter_review();
    awaiting_review_step_ = true;
}

void JudgedRide::toggle_club_view(const ReviewFrame& frame, PoseSampler& sampler) {
    if (!awaiting_review_step_) {
        observer_.toggle_review_view(frame, sampler);
    } else if (observer_.director.available()) {
        // Change only the mode until the first real dispatch publishes a pose.
        if (observer_.shot) observer_.shot.reset();
        else observer_.shot = CourseShot::Spectator;
    }
}

void JudgedRide::follow_club_review(const ReviewFrame& frame, PoseSampler& sampler, ReviewViewStep step) {
    // G 10004be0 still advances the sound clock without live rider requests.
    // Spectator rails leave the velocity window alone; rider views update it.
    voices_.advance_review();
    if (awaiting_review_step_) {
        // G 10014a7d starts any rider fade from logical +Z, not the old matrix.
        observer_.pose.forward = {0, 0, 1};
        observer_.pose.roll = 0;
        awaiting_review_step_ = false;
    }
    observer_.follow_review(frame, sampler, step);
}

void JudgedRide::paint_club_review(unsigned cycles, float rate) {
    if (snow_) snow_->paint_race(observer_.pose.eye, observer_.pose.forward, cycles, ride_.simulation_seed(), rate);
}

void JudgedRide::restart_practice(const Installation& game, std::string_view character, unsigned sound_phase) {
    // B/E 424f40 changes the mode without a course Enter or another music shuffle.
    const auto seed = random_state();
    ride_.restart();
    ride_.simulation_seed() = seed;
    ride_.begin_field_voice(game, character, ride_.simulation_seed());
    voices_ = SoloVoiceObserver(game, sound_phase);
    awaiting_review_step_ = false;
    observer_.reset_observer();
    wait_ = {};
    runout_ticks_ = 0;
}

std::uint32_t JudgedRide::step(RideActions keys, bool recover, std::optional<unsigned> snow_cycles) {
    return advance(keys, recover, nullptr, snow_cycles);
}

void JudgedRide::paint_snow(unsigned cycles) {
    if (!snow_) return;
    // G 1000b86a writes the rail rate before 10041aac scales this Paint's
    // snowfall. The director retains its last shot even after the rider view resumes.
    const float rate = camera_rate_ && observer_.shot ? observer_.director.speed() : 1.f;
    snow_->paint_race(observer_.pose.eye, observer_.pose.forward, cycles, ride_.simulation_seed(), rate);
}

std::uint32_t JudgedRide::advance(RideActions keys, bool recover, std::array<float, 3>* standings,
                                  std::optional<unsigned> snow_cycles) {
    if (announcer_) announcer_->update();
    voices_.observe(ride_, observer_.pose.eye);
    const auto poll_seed = random_state();
    if (ride_.frame().crossed_finish()) {
        // Count the preceding virtual 100 Hz Paint, including the crossing one, independent of snow cadence.
        wait_.painted(SimulationFrame{0, 0, 1, 1, {}});
        ride_.ride_out(keys, standings, false, recover);
        ++runout_ticks_;
    } else ride_.step(keys, recover);
    voices_.moved(ride_);
    observer_.follow(ride_);
    // B/E 4266b2 enters results before 425e3f paints this dispatch.
    // Existing Time recordings include that last virtual Paint.
    if (snow_cycles && ((!tricks_ && !retained_course_) || !replay_due())) paint_snow(*snow_cycles);
    return poll_seed;
}

bool JudgedRide::replay_due() const {
    return recorded_runout_ ? runout_ticks_ >= recorded_runout_ : wait_.replay_due();
}

void JudgedRide::project_runout(const std::function<void(RideActions&, bool&)>& controls) {
    if (replay_due()) return;
    // B/E 42668b tests the preceding paint after dispatch. Preserve the
    // crossing report and post late crossings to a separate host row.
    auto standings = ride_.posted_times();
    ride_.project_runout([&] {
        while (!replay_due()) {
            RideActions keys{};
            bool recover = false;
            if (controls) controls(keys, recover);
            advance(keys, recover, &standings, 1);
        }
    });
    projected_split_ = standings.front();
}

float JudgedRide::posted_split() const {
    return projected_split_ ? *projected_split_ : ride_.posted_times().front();
}
} // namespace boarder

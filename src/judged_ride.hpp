#pragma once
#include "movement.hpp"
#include "race_voice.hpp"
#include "replay_director.hpp"
#include "ride_music.hpp"
#include "snow_field.hpp"
#include "simulation_clock.hpp"
#include <array>
#include <functional>
#include <optional>
#include <utility>

namespace boarder {
struct ClubStage;
class RideAnnouncer;
// Solo career events share a course stream through the results transition.
// The renderer and mixer consume results, never the stream itself.
class JudgedRide {
public:
    JudgedRide(const Installation& game, LiveRide& ride, std::string_view course,
               std::string_view character, std::optional<SnowField> snow, unsigned sound_phase,
               unsigned recorded_runout = 0, bool exhibition = false, bool legacy_trick = false);
    // Practice or Time re-entering the same Club course after a new lighting draw.
    JudgedRide(const Installation& game, LiveRide& ride, std::string_view course,
               std::string_view character, ClubStage& stage);
    void restart_practice(const Installation& game, std::string_view character, unsigned sound_phase);
    // An open Club keeps the observer through runout, review and a restart.
    // Only the comparison runner supplies a nonzero measured runout.
    void set_practice_runout(unsigned ticks);
    // The live Club hands the trigger cycle's Paint to review.
    void retain_club_course() { retained_course_ = true; }
    // Selection is consumed by the next live observer update, after the
    // countdown/finish override. A rendered preview must not advance it.
    void select_club_view(std::size_t view) { observer_.selected = view; }
    // Continue after the host has consumed rival qualification draws.
    void finish_judging(std::uint32_t seed);
    void begin_club_review();
    void follow_club_review(const ReviewFrame& frame, PoseSampler& sampler, ReviewViewStep step = {});
    void toggle_club_view(const ReviewFrame& frame, PoseSampler& sampler);
    void paint_club_review(unsigned cycles, float rate);
    const LiveCamera& observer() const { return observer_; }
    const SnowField* snow() const { return snow_ ? &*snow_ : nullptr; }
    RideAnnouncer* announcer() const { return announcer_; }
    // Return the shared state at the input poll, after sound and before movement.
    std::uint32_t step(RideActions keys, bool recover = false, std::optional<unsigned> snow_cycles = 1);
    // The reference runner can sample the completed step before applying its captured Paint.
    void paint_snow(unsigned cycles);
    bool replay_due() const;
    // Controls are polled at the same scene ticks as a visible runout.
    void project_runout(const std::function<void(RideActions&, bool&)>& controls = {});
    float posted_split() const;
    std::uint32_t random_state() const;
    unsigned sound_phase() const { return voices_.phase(); }
    const ChasePose& observer_pose() const { return observer_.pose; }
    const CameraVelocityHistory& observer_history() const { return observer_.observer_history(); }
    unsigned runout_ticks() const { return runout_ticks_; }
    ChampionshipMusic take_music() { return std::move(music_); }
    // Transfer after the last qualification Paint; the source terrain must outlive the result.
    std::optional<SnowField> take_snow() { return std::move(snow_); }

private:
    JudgedRide(const Installation& game, LiveRide& ride, std::string_view course,
               std::string_view character, std::optional<SnowField>&& snow, unsigned sound_phase,
               unsigned recorded_runout, bool exhibition, bool legacy_trick, std::uint32_t shuffle_seed);
    std::uint32_t advance(RideActions keys, bool recover, std::array<float, 3>* standings,
                          std::optional<unsigned> snow_cycles);

    LiveRide& ride_;
    bool tricks_, camera_rate_;
    bool retained_course_ = false, awaiting_review_step_ = false;
    LiveCamera observer_;
    SoloVoiceObserver voices_;
    std::optional<SnowField> snow_;
    ChampionshipMusic music_;
    RideAnnouncer* announcer_ = nullptr;
    FinishRunout wait_;
    std::optional<float> projected_split_;
    unsigned recorded_runout_;
    unsigned runout_ticks_ = 0;
};
} // namespace boarder

#pragma once
#include "movement.hpp"
#include "race_voice.hpp"
#include "replay_director.hpp"
#include "ride_music.hpp"
#include "snow_field.hpp"
#include "simulation_clock.hpp"
#include <array>
#include <optional>
#include <utility>

namespace boarder {
// Championship mode 5 uses the same course stream before and after CP1.
// The renderer and mixer consume results, never the stream itself.
class TimedQualification {
public:
    TimedQualification(const Installation& game, LiveRide& ride, std::string_view course,
                       std::string_view character, std::optional<SnowField> snow, unsigned sound_phase,
                       unsigned recorded_runout = 0);
    void step(RideActions keys, bool recover = false, std::optional<unsigned> snow_cycles = 1);
    // The reference runner can sample the completed step before applying its captured Paint.
    void paint_snow(unsigned cycles);
    bool replay_due() const;
    void project_runout();
    float posted_split() const;
    std::uint32_t random_state() const;
    const CameraVelocityHistory& observer_history() const { return observer_.observer_history(); }
    unsigned runout_ticks() const { return runout_ticks_; }
    ChampionshipMusic take_music() { return std::move(music_); }
    // Transfer after the last qualification Paint; the source terrain must outlive the result.
    std::optional<SnowField> take_snow() { return std::move(snow_); }

private:
    void advance(RideActions keys, bool recover, std::array<float, 3>* standings,
                 std::optional<unsigned> snow_cycles);

    LiveRide& ride_;
    LiveCamera observer_;
    SoloVoiceObserver voices_;
    std::optional<SnowField> snow_;
    ChampionshipMusic music_;
    FinishRunout wait_;
    std::optional<float> projected_split_;
    unsigned recorded_runout_;
    unsigned runout_ticks_ = 0;
};
} // namespace boarder

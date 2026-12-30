#pragma once

#include "race_draw.hpp"
#include "ride_audio.hpp"
#include "sound_residents.hpp"

namespace boarder {
class LiveRide;
class RaceField;

// The simulation's material speaker clock, independent of the mixer.
class RaceVoiceObserver {
public:
    explicit RaceVoiceObserver(const Installation& game, const RaceField& field);
    unsigned phase() const { return clock_.phase(); }
    void observe(const RaceField& field, glm::vec3 eye);
    void moved(const RaceField& field);
private:
    std::optional<RideAudioTuning> tuning_;
    RideAudioClock clock_;
    std::vector<RideAudioContact> contacts_;
    SoundResidents residents_;
    SoundIndexPhases index_phases_;
};

class SoloVoiceObserver {
public:
    SoloVoiceObserver(const Installation& game, unsigned sound_phase);
    unsigned phase() const { return clock_.phase(); }
    void advance_review() { clock_.advance(tuning_.has_value()); }
    void observe(LiveRide& rider, glm::vec3 eye);
    void moved(const LiveRide& rider);
private:
    std::optional<RideAudioTuning> tuning_;
    RideAudioClock clock_;
    RideAudioContact contact_;
    SoundCells cells_{};
    unsigned index_phase_ = 0;
};
} // namespace boarder

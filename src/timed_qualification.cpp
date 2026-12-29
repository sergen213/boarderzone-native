#include "timed_qualification.hpp"
#include "live_ride.hpp"
#include "installation.hpp"

namespace boarder {
TimedQualification::TimedQualification(const Installation& game, LiveRide& ride, std::string_view course,
                                       std::string_view character, std::optional<SnowField> snow, unsigned sound_phase,
                                       unsigned recorded_runout)
    : ride_(ride), observer_(game, ride, course_content_directory(course), 1, 1, false, false),
      voices_(game, sound_phase), snow_(std::move(snow)),
      music_{music_playlist(game, PlaylistUse::race), ride.seed_after_placement()}, recorded_runout_(recorded_runout) {
    auto& seed = ride_.simulation_seed();
    seed = music_.route_seed();
    ride_.begin_field_voice(game, character, seed);
}

std::uint32_t TimedQualification::random_state() const { return ride_.simulation_seed(); }

void TimedQualification::step(RideActions keys, bool recover, std::optional<unsigned> snow_cycles) {
    advance(keys, recover, nullptr, snow_cycles);
}

void TimedQualification::paint_snow(unsigned cycles) {
    if (snow_) snow_->paint_race(observer_.pose.eye, observer_.pose.forward, cycles, ride_.simulation_seed());
}

void TimedQualification::advance(RideActions keys, bool recover, std::array<float, 3>* standings,
                                 std::optional<unsigned> snow_cycles) {
    voices_.observe(ride_, observer_.pose.eye);
    if (ride_.frame().crossed_finish()) {
        // Count the preceding virtual 100 Hz Paint, including the crossing one, independent of snow cadence.
        wait_.painted(SimulationFrame{0, 0, 1, 1, {}});
        ride_.ride_out(keys, standings, false, recover);
        ++runout_ticks_;
    } else ride_.step(keys, recover);
    voices_.moved(ride_);
    observer_.follow(ride_);
    if (snow_cycles) paint_snow(*snow_cycles);
}

bool TimedQualification::replay_due() const {
    return recorded_runout_ ? runout_ticks_ >= recorded_runout_ : wait_.replay_due();
}

void TimedQualification::project_runout() {
    if (replay_due()) return;
    // B/E 42668b tests the preceding paint after dispatch. Preserve the
    // crossing report and post late crossings to a separate host row.
    auto standings = ride_.posted_times();
    ride_.project_runout([&] {
        while (!replay_due()) advance({}, false, &standings, 1);
    });
    projected_split_ = standings.front();
}

float TimedQualification::posted_split() const {
    return projected_split_ ? *projected_split_ : ride_.posted_times().front();
}
} // namespace boarder

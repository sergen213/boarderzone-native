#include "rider_sounds.hpp"
#include "career.hpp"
#include "ride_audio.hpp"
#include "ride_dispatch.hpp"
#include "ride_surface.hpp"
#include "world_config.hpp"

#include <bit>
#include <chrono>
#include <cmath>

namespace boarder {
namespace {
using SteadyPeriod = std::chrono::steady_clock::period;
constexpr double steady_ticks_per_second = double(SteadyPeriod::den) / SteadyPeriod::num;
constexpr float steady_seconds_per_tick = 1.f / float(steady_ticks_per_second);
// HMG_Kernel +BF98/+BF9C on the original field clock.
constexpr double reference_ticks_per_second = 10'000'000;
constexpr float reference_seconds_per_tick = std::bit_cast<float>(std::uint32_t{0x33d6bf95});

// G 1009640d / 10096892 call 10084f80 (+37c) and 10084e90 (alpha 1
// after the pose swap). HMG_HTL_2 10002150 projects a full second ahead.
double air_clearance(const glm::vec3& origin, const glm::vec3& velocity, const HeightField& terrain) {
    auto position = origin + velocity;
    position.y += .5f * 9.81f;
    return ride_surface_height(terrain, position.x, position.z) - position.y;
}
} // namespace

RiderSounds::RiderSounds(const Installation& game, std::string_view player_config, std::uint32_t& speech_seed,
                         double now_seconds, SpeechClock clock)
    : seconds_per_tick_(clock == SpeechClock::reference ? reference_seconds_per_tick : steady_seconds_per_tick),
      ticks_per_second_(clock == SpeechClock::reference ? reference_ticks_per_second : steady_ticks_per_second),
      seed_(speech_seed) {
    // G 100881ef, 100a1da0..100a344d. Characters can share a different
    // rider's recordings, so the directory name is not a sample identifier.
    auto path = resource_key(player_config);
    path.resize(path.rfind('/') + 1);
    // G 100a3231..100a3268 still binds the defaults after a failed open:
    // HTL 100019b9 exits before assigning any fields on a failed stream.
    const auto& files = game.files();
    const auto config = files.find(path + "speech_cfg.txt");
    const auto speech = config == files.end() ? Settings{} : read_settings(config->second);
    // G 100a1e51..100a3185 initializes the filenames to a literal cache
    // key and gain to 1. HTL 100016c0 / 10001a1b matches exact names and
    // assigns in file order, unlike find_setting's first, caseless match.
    const auto clip = [&](std::string_view key) {
        for (auto field = speech.rbegin(); field != speech.rend(); ++field) {
            if (field->name != key) continue;
            const auto file = text(*field);
            if (!file.empty()) return resource_key(file);
            break;
        }
        // Missing and explicitly empty clips still stop the current voice.
        // An empty event would leave it playing.
        return std::string("<not set>");
    };
    medium_hit_ = clip("medium_hit_file");
    hard_hit_ = clip("hard_hit_file");
    close_call_ = clip("close_call_file");
    medium_jump_ = clip("medium_jump_file");
    death_scream_ = clip("death_scream_file");
    yippee_ = clip("yippee_file");
    for (unsigned i = 0; i < easy_jump_.size(); ++i) {
        const auto suffix = std::to_string(i + 1) + "_file";
        easy_jump_[i] = clip("easy_jump_" + suffix);
        hop_[i] = clip("hop_" + suffix);
        hard_landing_[i] = clip("hard_landing_" + suffix);
        out_of_my_way_[i] = clip("out_of_my_way_" + suffix);
        hit_by_other_[i] = clip("hit_by_other_" + suffix);
        victory_[i] = clip("victory_" + suffix);
    }
    volume_ = 1;
    for (const auto& field : speech)
        if (field.name == "base_volume") volume_ = number(field);
    reset(now_seconds);
}

void RiderSounds::reset(double now_seconds) {
    // G 100a1e09..100a1e24 initializes both clocks to the current time.
    last_voice_ = last_air_ = now_seconds;
    cancel_fall();
}

void RiderSounds::cancel_fall() {
    previous_state_ = 1;
    fall_pending_ = false;
}

double RiderSounds::elapsed(double now, double last) const {
    // US/EU HMG_Kernel 100039b0 rounds the counter delta to binary32.
    // G 100a383e / 100a388e compare the product without rounding it to binary32.
    const float ticks = float(std::round((now - last) * ticks_per_second_));
    return double(ticks) * seconds_per_tick_;
}

bool RiderSounds::ordinary_ready(double now) {
    if (!(elapsed(now, last_voice_) > 2)) return false;
    last_voice_ = now;
    return true;
}

void RiderSounds::accept(const DownhillResult& result) {
    // G 100970b0 sets +95 only on the upper-body fall edge. An object
    // reaction that leads to state 11 via state 2 is a different request.
    if (result.response.started_fall) fall_pending_ = true;
}

unsigned RiderSounds::draw(unsigned count) {
    // G 100a3900 uses the low byte of the CRT draw. Field speakers share
    // the race stream; other modes still share their event announcer seed.
    return (career_random(seed_) & 0xffu) % count;
}

RideSoundEvent RiderSounds::speak(const std::string& file, bool selected) const {
    // G 100a38c0 checks +6d after the time and variant decisions, then
    // replaces the single +178 voice with the configured base volume.
    // The bind reads the default sample rate; only material cues override it.
    return selected ? RideSoundEvent{file, volume_} : RideSoundEvent{};
}

RideSoundEvent RiderSounds::ordinary(const Variants& variants, double now, bool selected) {
    if (!ordinary_ready(now)) return {};
    return speak(variants[draw(3)], selected);
}

RideSoundEvent RiderSounds::dispatch(const RideDispatchFrame& input, const RideDispatch& control,
                                     const glm::vec3& origin, const glm::vec3& published_velocity, float max_load_time,
                                     const HeightField& terrain, double now, bool selected) {
    // G 10096a01 reads +1c before dispatch updates it at 10096b47.
    const int previous = previous_state_;
    previous_state_ = control.previous_state;
    RideSoundEvent event;
    switch (input.entry_state) {
    case 2:
        if (previous != 2 && ordinary_ready(now))
            event = speak(control.recovery_state == 11 ? hard_hit_ : close_call_, selected);
        break;
    case 3:
        // G 1009667e: the charge includes the release tick, not the later impulse.
        if ((input.state == 4 || input.state == 5) &&
            control.charge.load_time > double(max_load_time) * .6f)
            event = ordinary(easy_jump_, now, selected);
        break;
    case 6:
    case 7: {
        // The two airborne calls precede animation sync and share a longer timer.
        const bool trick = input.entry_state == 6;
        if (elapsed(now, last_air_) > 8 && air_clearance(origin, published_velocity, terrain) > (trick ? 10 : 15)) {
            last_air_ = now;
            event = speak(trick ? yippee_ : death_scream_, selected);
        }
        break;
    }
    case 10:
        // G 100963e1: the push release, not entering the push pose.
        if (input.state == 1) event = ordinary(hop_, now, selected);
        break;
    }
    // G 10096c1a consumes the latch even when the request is suppressed.
    // G 100a10dd binds falling2.au to +138, but no start is established for it.
    if (fall_pending_) {
        fall_pending_ = false;
        if (ordinary_ready(now)) event = speak(medium_hit_, selected);
    }
    return event;
}

RideSoundEvent RiderSounds::material(const RideAudioUpdate& update, double now, bool selected) {
    // G 100a1ac5 only on full stop. G 100a1b85 / 100a39c0 rolls before
    // testing the timer; a rejected jump does not consume the cooldown.
    if (update.hard_landing_speech) return ordinary(hard_landing_, now, selected);
    if (update.edge == RideAudioEdge::jump && draw(2) == 1 && ordinary_ready(now))
        return speak(medium_jump_, selected);
    return {};
}

RideSoundEvent RiderSounds::request(RiderLine line, double now, bool selected) {
    // G 100a3a80 (slot 10) draws without touching either clock. None of
    // the observed calls through 100882a0 request it automatically.
    if (line == RiderLine::out_of_my_way) return speak(out_of_my_way_[draw(3)], selected);
    // G 100a3ac0 gates the +4c variants before drawing.
    if (line == RiderLine::hit_by_other) return ordinary(hit_by_other_, now, selected);
    // G 100a3aa0 always draws and requests a +58 variant. The subsequent
    // ordinary timer check advances the clock only if it was already ready.
    const auto event = speak(victory_[draw(3)], selected);
    ordinary_ready(now);
    return event;
}
} // namespace boarder

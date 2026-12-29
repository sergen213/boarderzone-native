#pragma once

#include <array>
#include <optional>
#include <span>
#include "time_attack.hpp"
#include <vector>
#include <string_view>
#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
class Installation;
struct CourseGate;
struct Trajectory;

// G 10051c70 tests the current physics position against the older of two
// saved positions. No interpolation or quad clipping in this test.
bool crosses_race_gate(const CourseGate& gate, glm::dvec3 older, glm::dvec3 current);

struct RaceCountdown {
    float ready_start, ready_end, go_start, go_end, player_start;
    // The display and the player's movement gate read separate offsets.
    float prompt_delay = 0, player_delay = 0;
};
RaceCountdown read_race_countdown(const Installation& game);

enum class RaceGate { start, checkpoint_one, checkpoint_two, finish };
enum class RacePhase { awaiting_start, running, finished, missed_checkpoint, timed_out };
inline constexpr std::array race_phase_names{"awaiting_start", "running", "finished", "missed_checkpoint", "timed_out"};

constexpr bool race_ended(RacePhase phase) {
    return phase != RacePhase::awaiting_start && phase != RacePhase::running;
}

// G 10046035 (live) and 100459a2 (replay) truncate the unrounded
// product. The live HUD reads the timer, not the reconstructed score.
constexpr int centiseconds(float seconds) {
    return int(double(seconds) * 100);
}

// G 1009e6a0, 10045897: the R blinks from the marker-relative product.
// Only the digits reload the seconds from a float before scaling back up.
struct ReplayClock {
    explicit constexpr ReplayClock(double elapsed_ticks) : seconds_(elapsed_ticks * .01f) {}
    constexpr bool blink() const { return int(seconds_ * 4) % 2 != 0; }
    constexpr int displayed_centiseconds() const { return centiseconds(float(seconds_)); }
private:
    double seconds_;
};

enum class RaceDistance { Full, FirstCheckpoint };
// Supply the highest checkpoint number configured (0, 1 or 2). A shared race
// start is an event for every participant, not just the first rider across.
class RaceTiming {
public:
    RaceTiming(RaceCountdown countdown, unsigned checkpoints, RaceDistance distance = RaceDistance::Full);

    // Query before the update. Dispatch gates in order via cross() or pass
    // them to step(), which advances both clocks after the callbacks.
    bool player_released() const;
    float seconds_to_release() const;
    float prompt_seconds() const { return countdown_time_ - countdown_.prompt_delay; }
    bool ready_visible() const;
    bool go_visible() const;
    bool cross(RaceGate gate); // true if the timer took the event
    // The field's post-finish wait expired before this rider crossed.
    void time_out() { if (!race_ended(phase_)) phase_ = RacePhase::timed_out; }
    void step(std::span<const RaceGate> gates = {});

    RacePhase phase() const { return phase_; }
    float elapsed_seconds() const { return elapsed_; }
    float after_finish_seconds() const { return after_finish_; }
    // Cumulative checkpoint times followed by the finish time. Zero means
    // missing. A finish with any required split missing clears all results.
    std::span<const float> results() const { return {results_.data(), checkpoints_ + 1}; }

private:
    RaceCountdown countdown_;
    unsigned checkpoints_;
    RaceDistance distance_;
    RacePhase phase_ = RacePhase::awaiting_start;
    float countdown_time_ = 0, elapsed_ = 0, after_finish_ = 0;
    std::array<float, 3> results_{};
};

struct GhostTiming {
    unsigned checkpoints = 0;
    std::array<float, 3> results{}; // cumulative seconds, indexed as RaceTiming::results()
    unsigned release_tick = 0, start_tick = 0, finish_tick = 0; // zero-based v5 samples

    // Positive means behind. Truncate each displayed clock before subtracting.
    int delta_centiseconds(unsigned index, float player_seconds) const;
};

// Requires a complete single-rider v5 run whose markers match the course gates.
GhostTiming ghost_timing(std::span<const CourseGate> gates, RaceCountdown countdown, const Trajectory& replay);

// Numbered slots measure gate times over playable samples, independent of the marker count for this course.
// A valid recording without a timed finish has no comparison clock.
std::optional<GhostTiming> numbered_ghost_timing(std::span<const CourseGate> gates, RaceCountdown countdown,
                                                const Trajectory& replay);

nlohmann::json inspect_race_timing(const Installation& game, std::string_view course_config,
                                   std::string_view recording);
} // namespace boarder

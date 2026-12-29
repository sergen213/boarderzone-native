#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>

namespace boarder {
// B/E 424a10, 424c1f: admission uses the posted clocks. Loading an
// existing table separately requires strictly increasing splits.
constexpr bool eligible_race_time(const std::array<float, 3>& times) {
    return times[0] != 0 && times[1] > 5 && times[2] > 10;
}

// Applies when loading either high-time format, not after posting a finish.
inline constexpr std::size_t loaded_time_limit = 100;

struct TimeAttackRecord {
    std::array<float, 3> times; // saved splits and finish, already scored
    bool has_replay;
};

struct TimeAttackPlacement {
    unsigned position;    // one-based among all scores, including this finish
    unsigned replay_slot; // number of earlier scores with a replay

    // Rank qualification only; the finish-state check and save prompt are separate.
    bool replay_eligible() const { return replay_slot < 5; }
};

// Supply the unrounded elapsed timer at the finish, not a displayed or saved time.
float time_attack_seconds(float elapsed_seconds);

// The live HUD compares against one course record, whether or not a replay exists.
std::array<float, 3> time_attack_target(std::span<const TimeAttackRecord> records);
// Positive means behind, in hundredths. Use player < record for the sign of a sub-tick lead.
int time_attack_gap(float player, float record);

// Map a numbered replay to its original input row, skipping scores without recordings.
std::optional<std::size_t> time_attack_row(std::span<const TimeAttackRecord> records, unsigned replay_slot);

// Map a selected numbered ghost to its restart slot. A locked selection
// disappears if shifted off the end, but survives direct replacement of 4.
std::optional<unsigned> shifted_ghost_slot(unsigned current, unsigned inserted, bool locked);
// Shift the whole in-race selection, including selected slots with no DAT.
unsigned shifted_ghost_selection(unsigned selected, unsigned inserted, bool locked);

// Single finisher against the course's saved high times, not the ghosts selected to race.
TimeAttackPlacement time_attack_placement(std::span<const TimeAttackRecord> records, float elapsed_seconds);
} // namespace boarder

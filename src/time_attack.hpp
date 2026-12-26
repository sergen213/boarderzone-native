#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>

namespace boarder {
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

// On a locked restart, follow recordings past a new insertion. Direct
// replacement of the last slot (4) retains its selection bit.
unsigned shifted_ghost_mask(unsigned mask, unsigned slot);

// Single finisher against the course's saved high times, not the ghosts selected to race.
TimeAttackPlacement time_attack_placement(std::span<const TimeAttackRecord> records, float elapsed_seconds);
} // namespace boarder

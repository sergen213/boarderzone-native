#include "time_attack.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using boarder::TimeAttackRecord;
using boarder::shifted_ghost_selection;
using boarder::shifted_ghost_slot;
using boarder::time_attack_gap;
using boarder::time_attack_placement;
using boarder::time_attack_row;
using boarder::time_attack_seconds;
using boarder::time_attack_target;

void precision() {
    // The float for 108.02 lies just below that decimal. A float multiply
    // before truncation would round the scaled time back up to 10802.
    if (time_attack_seconds(108.02f) != 108.01f || time_attack_seconds(120.f) != 120.f ||
        time_attack_seconds(5.511f) != 5.509999752044678f)
        throw std::runtime_error("Incorrect finish-time truncation or float reconstruction");
}

void live_clock() {
    constexpr TimeAttackRecord records[]{
        {{10, 20, 95}, true}, {{12, 18, 88}, false}, {{8, 10, 88}, true}, {{9, 9, 20}, true}
    };
    if (time_attack_target(records) != records[1].times ||
        time_attack_target({}) != std::array{120.f, 240.f, 360.f})
        throw std::runtime_error("Live target must use all splits of the first fastest valid score");
    if (time_attack_gap(50.011f, 50.009f) != 0 || time_attack_gap(80.125f, 80.f) != 12 ||
        time_attack_gap(80.f, 80.125f) != -12)
        throw std::runtime_error("Live delta must subtract before truncating hundredths");
}

void placement() {
    constexpr TimeAttackRecord records[]{
        {{10, 20, 90}, true}, {{10, 20, 80}, false}, {{10, 20, 85}, true},
        {{10, 20, 80}, true}, {{0, 20, 70}, true}, {{10, 20, 65}, true},
        {{10, 10, 50}, true}, {{10, 55, 55}, true}, {{10, 45, 40}, true}
    };
    const auto tie = time_attack_placement(records, 80.009f);
    if (tie.position != 5 || tie.replay_slot != 3 || !tie.replay_eligible())
        throw std::runtime_error("Tied scores must follow saved times; invalid splits must not count");
    const auto fifth = time_attack_placement(records, 89.f);
    const auto sixth = time_attack_placement(records, 90.f);
    if (fifth.position != 6 || fifth.replay_slot != 4 || !fifth.replay_eligible() ||
        sixth.position != 7 || sixth.replay_slot != 5 || sixth.replay_eligible())
        throw std::runtime_error("Replay qualification must skip times without recordings");
}

void replay_rows() {
    constexpr TimeAttackRecord records[]{
        {{10, 20, 95}, true}, {{10, 20, 65}, false}, {{30, 20, 45}, true},
        {{10, 20, 75}, true}, {{10, 20, 75}, true}, {{10, 20, 88}, false}
    };
    if (time_attack_row(records, 0) != 3 || time_attack_row(records, 1) != 4 ||
        time_attack_row(records, 2) != 0 || time_attack_row(records, 3) || time_attack_row({}, 0))
        throw std::runtime_error("Ghost slots must map to original flagged rows in stable score order");
}

void merged_runs() {
    constexpr TimeAttackRecord records[]{
        {{10, 20, 65}, true}, {{10, 20, 80}, true}, {{10, 20, 95}, true},
        {{10, 20, 60}, true}, {{10, 20, 80}, true}, {{10, 20, 85}, false},
        {{10, 20, 99}, true}, {{10, 20, 80}, true}
    };
    constexpr std::array<unsigned, 7> order{3, 0, 1, 4, 7, 2, 6};
    for (unsigned slot = 0; slot < order.size(); ++slot)
        if (time_attack_row(records, slot) != order[slot])
            throw std::runtime_error("Merging score runs lost a tied ghost or an unpaired tail");
    const auto place = time_attack_placement(records, 85.f);
    if (place.position != 7 || place.replay_slot != 5 || place.replay_eligible())
        throw std::runtime_error("A tied score without a replay counts towards position but not the slot");
}

void locked_ghosts() {
    if (shifted_ghost_selection(0b10101, 0, true) != 0b01010 ||
        shifted_ghost_selection(0b11101, 2, true) != 0b11001 ||
        shifted_ghost_selection(0b11111, 3, true) != 0b10111 ||
        shifted_ghost_selection(0, 1, true) != 0 ||
        shifted_ghost_selection(0b11111, 5, true) != 0b11111)
        throw std::runtime_error("Locked ghosts must follow shifted replays without selecting the vacated slot");
    if (shifted_ghost_selection(0b11111, 4, true) != 0b11111 ||
        shifted_ghost_selection(0b00101, 4, true) != 0b00101)
        throw std::runtime_error("Replacing only the last replay must preserve its locked selection");
    if (shifted_ghost_selection(0b00001, 0, false) != 0b00001 ||
        shifted_ghost_selection(0b00001, 0, true) != 0b00010)
        throw std::runtime_error("Recording into a selected empty slot must honor the race's lock option");
    if (shifted_ghost_slot(4, 4, true) != 4 || shifted_ghost_slot(4, 3, true) ||
        shifted_ghost_slot(3, 3, true) != 4 || shifted_ghost_slot(4, 3, false) != 4 ||
        shifted_ghost_slot(3, 3, false) != 3)
        throw std::runtime_error("Restart must distinguish a replaced selection from an evicted recording");
}

void table_limit() {
    std::array<TimeAttackRecord, 102> records;
    records.fill({{10, 20, 90}, false});
    records[0] = {{10, 20, 100}, true};
    records[100].has_replay = true;
    records[101] = {{10, 20, 50}, true};
    const auto result = time_attack_placement(records, 110.f);
    if (result.position != 101 || result.replay_slot != 1 ||
        time_attack_row(records, 0) != 101 || time_attack_row(records, 1))
        throw std::runtime_error("Loaded table must keep the fastest 100 in stable tie order");
}
} // namespace

int main() try {
    precision();
    live_clock();
    placement();
    replay_rows();
    merged_runs();
    locked_ghosts();
    table_limit();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

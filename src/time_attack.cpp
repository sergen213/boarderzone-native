#include "time_attack.hpp"

namespace boarder {
float time_attack_seconds(float elapsed_seconds) {
    // G 1008540a–6f recombines whole minutes and seconds, then adds
    // (_ftol(elapsed * 100) % 100) * 0.01f before the single float store.
    const int hundredths = int(double(elapsed_seconds) * 100) % 100;
    return float(int(elapsed_seconds) + hundredths * double(0.01f));
}

namespace {
bool valid(const TimeAttackRecord& record) {
    const auto& [first, second, finish] = record.times;
    return first < second && second < finish; // B 45eb71/82
}

// US 45ed8c / EU 45ec5c: stable finish order, then keep the fastest 100.
// Merge runs of source indices so the menu can still identify the recording.
struct HighTimes {
    std::array<std::size_t, loaded_time_limit> rows;
    unsigned count = 0;

    explicit HighTimes(std::span<const TimeAttackRecord> records) {
        unsigned merged = 0;
        for (std::size_t i = 0; i < records.size(); ++i) {
            if (!valid(records[i])) continue;
            const float finish = records[i].times[2];
            if (count == rows.size() && finish >= records[rows.back()].times[2]) continue;

            // US 45fcfd / EU 45fbcd: consume earlier rows first on ties.
            // Only a faster arrival starts a new run from the head.
            if (merged && finish < records[rows[merged - 1]].times[2]) merged = 0;
            while (merged < count && records[rows[merged]].times[2] <= finish) ++merged;

            if (count < rows.size()) ++count;
            for (unsigned j = count - 1; j > merged; --j) rows[j] = rows[j - 1];
            rows[merged++] = i;
        }
    }
};
} // namespace

std::array<float, 3> time_attack_target(std::span<const TimeAttackRecord> records) {
    // B 425657–42567d calls 4610e0 for all three fields of the first sorted
    // row. An empty list returns 120 * (index + 1), not missing splits.
    const TimeAttackRecord* best = nullptr;
    for (const auto& record : records)
        if (valid(record) && (!best || record.times[2] < best->times[2])) best = &record;
    return best ? best->times : std::array{120.f, 240.f, 360.f};
}

int time_attack_gap(float player, float record) {
    // G 1004613e–10046188 subtracts the timer and reference floats on the
    // x87 stack before truncation, not their independently displayed clocks.
    return int((double(player) - record) * 100);
}

std::optional<std::size_t> time_attack_row(std::span<const TimeAttackRecord> records, unsigned replay_slot) {
    // B 4588f2 calls 45df80 to select the Nth flagged row, not row N.
    const HighTimes table(records);
    for (unsigned i = 0; i < table.count; ++i) {
        const auto row = table.rows[i];
        if (!records[row].has_replay) continue;
        if (!replay_slot) return row;
        --replay_slot;
    }
    return std::nullopt;
}

std::optional<unsigned> shifted_ghost_slot(unsigned current, unsigned inserted, bool locked) {
    // Both hosts: 419d2a and 419fe5 skip the clear and move for a direct
    // replacement of slot four. Otherwise 419fae clears four and 41a3a4
    // moves the locked selections from three down through the insertion.
    if (!locked || inserted >= 4 || current < inserted) return current;
    if (current == 4) return std::nullopt;
    return current + 1;
}

unsigned shifted_ghost_selection(unsigned selected, unsigned inserted, bool locked) {
    if (!locked || inserted >= 4) return selected;
    unsigned shifted = 0;
    for (unsigned current = 0; current < 5; ++current) {
        if (!(selected & (1u << current))) continue;
        if (const auto next = shifted_ghost_slot(current, inserted, true)) shifted |= 1u << *next;
    }
    return shifted;
}

TimeAttackPlacement time_attack_placement(std::span<const TimeAttackRecord> records, float elapsed_seconds) {
    const float finish = time_attack_seconds(elapsed_seconds);
    const HighTimes table(records);
    unsigned ahead = 0, replays = 0;
    while (ahead < table.count) {
        const auto& record = records[table.rows[ahead]];
        // B 45fcfd–45fd49 moves only strictly faster newcomers before existing scores.
        if (finish < record.times[2]) break;
        ++ahead;
        // B 45df20 counts only preceding +44 flags for the slot at 419a35.
        replays += record.has_replay;
    }
    return {ahead + 1, replays};
}
} // namespace boarder

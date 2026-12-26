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

// B 45ed8c–45eda8 sorts the valid saved times and keeps the fastest 100.
// Keep indices, not copies: the ghost menu also needs the original row.
struct HighTimes {
    std::array<std::size_t, 100> rows;
    unsigned count = 0;

    explicit HighTimes(std::span<const TimeAttackRecord> records) {
        for (std::size_t i = 0; i < records.size(); ++i) {
            if (!valid(records[i])) continue;
            const float finish = records[i].times[2];
            if (count == rows.size()) {
                if (finish >= records[rows.back()].times[2]) continue;
                --count;
            }
            unsigned index = count;
            while (index && finish < records[rows[index - 1]].times[2]) {
                rows[index] = rows[index - 1];
                --index;
            }
            rows[index] = i;
            ++count;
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

unsigned shifted_ghost_mask(unsigned mask, unsigned slot) {
    // B 419d2a and 419fe5 skip both the clear and the shift for a direct
    // replacement of slot four. Only a move (41a3a4–41a431) clears its source.
    if (slot >= 4) return mask & 31u;
    const unsigned earlier = (1u << slot) - 1;
    return (mask & earlier) | (((mask & ~earlier) << 1) & 31u);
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

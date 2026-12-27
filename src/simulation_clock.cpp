#include "simulation_clock.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <nlohmann/json.hpp>

namespace boarder {
using namespace std::chrono;
using nlohmann::json;

SimulationFrame SimulationClock::advance(nanoseconds elapsed) {
    if (elapsed < 0ns) throw std::invalid_argument("Negative simulation frame duration");

    // BoarderZ 425c46–425dbe, 426000. Use exact native deadlines, not an
    // emulation of the machine-specific counter frequency and x87 conversions.
    // Split first so even the longest duration can carry a fractional tick.
    const auto phase = remainder_ + elapsed % tick;
    const auto due = elapsed / tick + phase / tick;
    if (due > std::numeric_limits<std::int64_t>::max() - input_tick_)
        throw std::overflow_error("Simulation tick counter exhausted");
    const int dispatches = static_cast<int>(std::min<std::int64_t>(due, dispatch_limit));
    remainder_ = phase % tick;
    const SimulationFrame frame{input_tick_, state_tick_, due, dispatches, remainder_};
    input_tick_ += due;
    state_tick_ += dispatches;
    return frame;
}

void FinishRunout::painted(const SimulationFrame& frame) {
    // B 425e24–425e34: multiply by the stored float tick duration and round
    // once on storing the sum, not after every dispatched physics step.
    seconds_ = static_cast<float>(seconds_ + static_cast<long double>(frame.due_ticks) * .01f);
}

void SimulationCycleGate::painted() {
    // Supreme_Game 10140544–10140568: the initial paint enables Cycle and
    // returns. Only later paints reach the single credit at 10140597.
    if (enabled_) fresh_paint_ = true;
    else enabled_ = true;
}

bool SimulationCycleGate::begin_cycle(Mode mode) {
    // 1013fe8b–1013feae clears the paint flag even on the unrestricted path.
    if (!enabled_ || (mode == Mode::once_per_paint && !fresh_paint_)) return false;
    fresh_paint_ = false;
    return true;
}

namespace {
json check_schedule(int fps) {
    constexpr std::array irregular{1ns, 9'999'998ns, 1ns, 3'400'000ns, 29'123'456ns, 750'000ns};
    constexpr nanoseconds end = 10s;
    const std::string name = fps ? std::to_string(fps) : "irregular";
    SimulationClock clock;
    nanoseconds previous{};
    int frames = 0, idle = 0, largest_batch = 0;
    while (previous < end) {
        // Derive fixed-rate deadlines from frame numbers so a fractional
        // nanosecond per frame cannot drift across a tick boundary.
        auto now = fps ? nanoseconds(1'000'000'000LL * (frames + 1) / fps)
                       : previous + irregular[frames % irregular.size()];
        now = std::min(now, end);
        const auto batch = clock.advance(now - previous);
        ++frames;
        // Check the entire contiguous range of timestamps, not just the total
        // at the finish. None of these presentations reaches the stall cap.
        const auto first = previous / 10ms;
        const auto count = now / 10ms - first;
        if (batch.first_input_tick != first || batch.first_state_tick != first ||
            batch.due_ticks != count || batch.dispatches != count || batch.remainder != now % 10ms)
            throw std::runtime_error("Simulation clock mismatch on schedule " + name +
                                     ", frame " + std::to_string(frames));
        if (!batch.dispatches) ++idle;
        largest_batch = std::max(largest_batch, batch.dispatches);
        previous = now;
    }
    const auto finish = clock.advance(0ns);
    return {{"schedule", name}, {"frames", frames}, {"frames_without_ticks", idle},
            {"max_dispatches", largest_batch}, {"state_ticks", finish.first_state_tick}};
}

json check_stall(int gap_ms) {
    SimulationClock clock;
    // Keep a fractional tick across the stall. A lost remainder delays the
    // next dispatch; keeping excess whole ticks creates a second burst.
    const auto before = clock.advance(16ms);
    const auto stall = clock.advance(milliseconds(gap_ms));
    const auto after = clock.advance(4ms);
    const int due = gap_ms / 10;
    const int dispatched = std::min(20, due);
    if (before.dispatches != 1 || stall.first_input_tick != 1 || stall.first_state_tick != 1 ||
        stall.due_ticks != due || stall.dispatches != dispatched || stall.remainder != 6ms ||
        after.first_input_tick != 1 + due || after.first_state_tick != 1 + dispatched ||
        after.due_ticks != 1 || after.dispatches != 1 || after.remainder != 0ns)
        throw std::runtime_error("Simulation clock mismatch after " + std::to_string(gap_ms) + " ms stall");
    return {{"gap_ms", gap_ms}, {"due_ticks", stall.due_ticks}, {"dispatches", stall.dispatches},
            {"menu_catch_up_opportunities", stall.menu_catch_up()},
            {"next_input_tick", after.first_input_tick}, {"next_state_tick", after.first_state_tick}};
}
} // namespace

json inspect_simulation_clock() {
    auto schedules = json::array();
    for (int fps : {30, 60, 90, 120, 144, 165, 240, 0}) schedules.push_back(check_schedule(fps));
    auto stalls = json::array();
    for (int gap_ms : {190, 200, 210, 250}) stalls.push_back(check_stall(gap_ms));
    return {{"source", "synthetic frame durations; exact integer deadlines, not a Windows timer trace"},
            {"ticks_per_second", 1s / SimulationClock::tick},
            {"dispatch_limit", SimulationClock::dispatch_limit},
            {"schedules", std::move(schedules)}, {"stalls", std::move(stalls)}};
}
} // namespace boarder

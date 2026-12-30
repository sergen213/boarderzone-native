#include "frame_pacer.hpp"
#include "simulation_clock.hpp"

#include <iostream>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
using namespace boarder;
using namespace std::chrono;
void check(bool ok, const char* error) { if (!ok) throw std::logic_error(error); }

void boundaries() {
    SimulationClock clock;
    const auto early = clock.advance(10ms - 1ns);
    check(!early.dispatches && early.remainder == 10ms - 1ns, "Dispatched before the first deadline");
    bool rejected = false;
    try { (void)clock.advance(-1ns); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "A backwards frame was accepted");
    const auto first = clock.advance(1ns);
    check(first.dispatches == 1 && first.first_input_tick == 0 && first.first_state_tick == 0 &&
          first.remainder == 0ns, "First tick omitted or stamped one tick late");
    const auto idle = clock.advance(0ns);
    check(!idle.due_ticks && !idle.dispatches && idle.first_input_tick == 1 && idle.first_state_tick == 1,
          "Duplicate frame replayed the first tick");
}

void consecutive_stalls() {
    SimulationClock clock;
    const auto at_cap = clock.advance(210ms - 1ns);
    check(at_cap.dispatches == 20 && !at_cap.menu_catch_up(), "Fraction was counted as a dropped tick");
    const auto over_cap = clock.advance(200ms + 1ns);
    check(over_cap.dispatches == 20 && over_cap.menu_catch_up() == 1 && over_cap.remainder == 0ns,
          "Fraction crossing the cap did not create a menu catch-up opportunity");
    const auto stalled = clock.advance(253ms);
    check(stalled.first_input_tick == 41 && stalled.first_state_tick == 40 && stalled.menu_catch_up() == 5,
          "Host collapsed the input and state clocks");
    const auto idle = clock.advance(6ms);
    check(!idle.dispatches && idle.remainder == 9ms, "Stall debt leaked into the next frame");
    const auto resumed = clock.advance(1ms);
    check(resumed.first_input_tick == 66 && resumed.first_state_tick == 60 && resumed.dispatches == 1,
          "Dropped ticks were recovered or input was delayed after multiple stalls");
}

void large_gap() {
    SimulationClock clock;
    (void)clock.advance(10ms - 1ns);
    const auto gap = clock.advance(nanoseconds::max());
    const auto whole = nanoseconds::max() / 10ms;
    check(gap.dispatches == 20 && gap.due_ticks == whole + 1 &&
          gap.remainder == nanoseconds::max() % 10ms - 1ns, "Large gap overflowed the accumulator");
    const auto next = clock.advance(10ms);
    check(next.first_input_tick == whole + 1 && next.first_state_tick == 20 && next.dispatches == 1,
          "Large elapsed count truncated or replayed");
}

void finish_runout() {
    SimulationClock clock;
    FinishRunout stalled;
    const auto crossing = clock.advance(3s);
    stalled.painted(crossing);
    check(!stalled.replay_due(), "Replay started at exactly three seconds");
    const auto next = clock.advance(10ms);
    check(!stalled.replay_due(), "An unpainted cycle changed the finish clock");
    stalled.painted(next);
    check(stalled.replay_due(), "Dropped simulation ticks delayed the replay");

    FinishRunout batched;
    for (int frame = 0; frame < 30; ++frame) batched.painted(clock.advance(100ms));
    check(!batched.replay_due(), "Batched finish time crossed the strict boundary early");
    batched.painted(clock.advance(10ms));
    check(batched.replay_due(), "Multi-tick paints charged only one tick per frame");
    batched = {};
    check(!batched.replay_due(), "Restart retained the previous finish time");
}

void cycle_gate() {
    SimulationClock clock;
    SimulationCycleGate gate;
    using enum SimulationCycleGate::Mode;
    const auto entering = clock.advance(10ms);
    check(entering.dispatches == 1 && !gate.begin_cycle(), "Game advanced before its first paint");
    gate.painted();
    check(!gate.begin_cycle(once_per_paint) && gate.begin_cycle(),
          "Initial paint was mistaken for a regular paint");
    gate.painted();
    gate.painted();
    const auto batch = clock.advance(30ms);
    int accepted = 0;
    for (int i = 0; i < batch.dispatches; ++i) accepted += gate.begin_cycle(once_per_paint);
    check(accepted == 1, "Paints accumulated credits or allowed multiple restricted cycles");
    gate.painted();
    check(gate.begin_cycle() && !gate.begin_cycle(once_per_paint) && gate.begin_cycle(),
          "Normal cycles did not consume paint or became presentation limited");
    const auto resumed = clock.advance(10ms);
    check(resumed.first_state_tick == 4 && resumed.first_input_tick == 4 && resumed.dispatches == 1,
          "Suppressed gameplay cycles changed the host schedule");
}

void paced_frames() {
    SimulationClock clock;
    auto start = steady_clock::time_point{} + 7s;
    const auto origin = start;
    // Switch away from 40 with half an input tick still outstanding.
    for (int fps : {40, 60, 120, 144, 165, 240, 40}) {
        FramePacer pacer(fps);
        const auto segment = start;
        const int frames = 2 * fps + (fps == 40 ? 1 : 0);
        for (int i = 1; i <= frames; ++i) {
            const auto next = pacer.schedule(start);
            check(next == segment + 1'000'000'000ns * i / fps, "Frame cap drifted across deadlines");
            const auto batch = clock.advance(next - start);
            const auto first = (start - origin) / 10ms;
            check(batch.first_input_tick == first && batch.first_state_tick == first &&
                  batch.dispatches == (next - origin) / 10ms - first &&
                  batch.remainder == (next - origin) % 10ms, "Frame cap changed input or race time");
            start = next;
        }
    }
}

void pacing_stalls() {
    const auto start = steady_clock::time_point{} + 2s;
    check(FramePacer(0).schedule(start) == start, "Default presentation imposed a deadline");
    FramePacer pacer(40);
    check(pacer.schedule(start) == start + 25ms, "First power-saving frame had the wrong interval");
    check(pacer.schedule(start + 27ms) == start + 50ms, "Wake jitter accumulated into frame time");
    check(pacer.schedule(start + 75ms) == start + 100ms, "Missed deadline caused a frame burst");
    const auto resumed = start + 5min;
    check(pacer.schedule(resumed) == resumed + 25ms && pacer.schedule(resumed + 25ms) == resumed + 50ms,
          "Suspension left stale frame deadlines");
}

void schedules() {
    const auto report = inspect_simulation_clock();
    for (const auto& schedule : report.at("schedules")) {
        check(schedule.at("state_ticks") == 1000, "Ten-second schedules ended at different state times");
        if (schedule.at("schedule") == "240")
            check(schedule.at("frames_without_ticks") == 1400, "Fast frames accelerated simulation");
    }
}
} // namespace

int main() {
    try {
        boundaries(); consecutive_stalls(); large_gap(); finish_runout(); cycle_gate(); schedules();
        paced_frames(); pacing_stalls();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

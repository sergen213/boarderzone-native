#pragma once
#include <chrono>
#include <cstdint>
#include <nlohmann/json_fwd.hpp>

namespace boarder {
// For each i in [0, dispatches), process timed input at first_input_tick + i,
// then the menu (if active), then the state at first_state_tick + i. The first
// dispatch is stamped zero, not one. The remainder is after this frame.
struct SimulationFrame {
    std::int64_t first_input_tick;
    std::int64_t first_state_tick;
    std::int64_t due_ticks;
    int dispatches;
    std::chrono::nanoseconds remainder;

    // Only the menu is offered these extra cycles, and only while active.
    std::int64_t menu_catch_up() const { return due_ticks - dispatches; }
};

class SimulationClock {
public:
    static constexpr std::chrono::milliseconds tick{10};
    static constexpr int dispatch_limit = 20;

    // Elapsed since the previous frame, not since the start. A state dispatch
    // need not advance gameplay: the host clocks are independent of that gate.
    [[nodiscard]] SimulationFrame advance(std::chrono::nanoseconds elapsed);

private:
    std::chrono::nanoseconds remainder_{};
    std::int64_t input_tick_ = 0;
    std::int64_t state_tick_ = 0;
};

// The host tests the previous paint's runout clock inside each race cycle.
// The crossing paint counts the whole frame, even ticks above the dispatch cap.
class FinishRunout {
public:
    void painted(const SimulationFrame& frame);
    // B/E 42669d: the other trigger is a pending event command in the
    // result collection, not the game's Space-controlled visibility flag.
    bool replay_due() const { return seconds_ > 3.f; }

private:
    float seconds_ = 0;
};

// Supreme::Cycle entry gate, separate from the host scheduler. The optional
// paint limit is not a general-purpose pause or a normal play speed setting.
class SimulationCycleGate {
public:
    enum class Mode { normal, once_per_paint };
    void painted();
    [[nodiscard]] bool begin_cycle(Mode mode = Mode::normal);

private:
    bool enabled_ = false;
    bool fresh_paint_ = false;
};

nlohmann::json inspect_simulation_clock();
} // namespace boarder

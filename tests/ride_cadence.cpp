#include "ride_schedules.hpp"
#include "ride_objects.hpp"
#include "simulation_clock.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace boarder::schedules {
namespace {
using namespace std::chrono;

constexpr std::array rates{30, 60, 90, 120, 144, 165, 240, 0};
constexpr std::array irregular{1ns, 9'999'998ns, 1ns, 3'400'000ns, 29'123'456ns, 750'000ns};

struct Check {
    std::string_view scenario;
    int fps;
    unsigned dispatched = 0;

    void expect(bool equal, std::string_view field) const {
        if (!equal)
            throw std::logic_error(std::string(scenario) + " at " + (fps ? std::to_string(fps) : "uncapped") +
                                   " FPS after " + std::to_string(dispatched) + " dispatches: " + std::string(field));
    }
};

struct State {
    LiveFrame frame;
    BoardFrame board;
    ReplayAnimation feet;
    glm::vec3 published_velocity;
    glm::mat3 camera_rotation;
    RideVibration vibration;
    unsigned recoveries;
};

State snapshot(const LiveRide& ride) {
    return {ride.frame(), ride.physics_board(), ride.foot_animation(), ride.published_velocity(),
            ride.camera_rotation(), ride.vibration(), ride.recovery_count()};
}

bool same(const ReplayClip& a, const ReplayClip& b) {
    return a.index == b.index && a.phase == b.phase;
}

template<class T>
bool same(const ReplayBlend<T>& a, const ReplayBlend<T>& b) {
    return a.second_weight == b.second_weight && same(a.first, b.first) && same(a.second, b.second);
}

void check_state(const Check& check, const LiveRide& ride, const State& expected) {
    const auto& a = ride.frame();
    const auto& b = expected.frame;
    check.expect(a.tick == b.tick, "rider tick");
    check.expect(a.phase == b.phase && a.ready == b.ready && a.go == b.go && a.released == b.released &&
                 a.elapsed == b.elapsed && a.seconds_to_release == b.seconds_to_release &&
                 a.checkpoints == b.checkpoints && a.results == b.results, "race phase, clock or splits");
    check.expect(a.score.has_value() == b.score.has_value() &&
                 (!a.score || (a.score->total == b.score->total && a.score->components == b.score->components)),
                 "trick score");
    check.expect(a.position == b.position && a.velocity == b.velocity && a.rotation == b.rotation &&
                 a.speed == b.speed && ride.published_velocity() == expected.published_velocity, "body motion");
    check.expect(a.airborne == b.airborne && a.falling == b.falling && a.reversed == b.reversed &&
                 a.blink_hidden == b.blink_hidden && ride.recovery_count() == expected.recoveries,
                 "contact, stance or recovery");
    check.expect(a.control_state == b.control_state && a.animation_state == b.animation_state &&
                 a.jump_load == b.jump_load && a.spin_load == b.spin_load && a.flip_load == b.flip_load,
                 "controls or animation state");
    check.expect(a.display_y == b.display_y && a.previous_display_position == b.previous_display_position &&
                 ride.camera_rotation() == expected.camera_rotation, "display placement");
    const auto& board = ride.physics_board();
    check.expect(a.probe_heights == b.probe_heights && board.position == expected.board.position &&
                 board.rotation == expected.board.rotation, "physical board or probes");
    const auto& feet = ride.foot_animation();
    check.expect(same(feet.pose, expected.feet.pose) && feet.flip_output_z == expected.feet.flip_output_z &&
                 feet.left_leg_adjustment == expected.feet.left_leg_adjustment &&
                 feet.right_leg_adjustment == expected.feet.right_leg_adjustment, "foot animation");
    const auto feedback = ride.vibration();
    check.expect(feedback.amplitude == expected.vibration.amplitude &&
                 feedback.frequency == expected.vibration.frequency, "rider feedback");
}

struct GateChange {
    std::size_t gate;
    int tick;
};

struct Step {
    Command command;
    State state;
    std::size_t gate_changes_end;
};

struct Recording {
    State initial;
    std::vector<int> initial_gates;
    std::vector<GateChange> gate_changes;
    std::vector<Step> steps;
    nlohmann::json report;
};

void dispatch(LiveRide& ride, const Command& command) {
    if (ride.frame().terminal()) ride.ride_out(command.actions);
    else ride.step(command.actions, command.recover);
}

struct Skin {
    glm::dmat4 board;
    std::uint64_t vertices;
    std::size_t count;
    bool flip_z;

    bool operator==(const Skin&) const = default;
};

Skin sample_skin(const Check& check, LiveRide& ride) {
    const auto pose = ride.pose();
    // RiderPose borrows storage; consume all coordinates before the next sample.
    check.expect(!pose.positions.empty(), "paint produced no skin");
    std::uint64_t vertices = 14695981039346656037ULL;
    for (const auto& point : pose.positions) {
        check.expect(std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z),
                     "non-finite skin vertex");
        for (int axis = 0; axis < 3; ++axis)
            vertices = (vertices ^ std::bit_cast<std::uint64_t>(point[axis])) * 1099511628211ULL;
    }
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            check.expect(std::isfinite(pose.board[col][row]), "non-finite board attachment");
    return {pose.board, vertices, pose.positions.size(), pose.flip_z};
}

void verify_schedule(std::string_view label, LiveRide& ride, const Recording& reference, int fps,
                     std::vector<Skin>& anchor_poses) {
    Check check{label, fps};
    ride.restart();
    auto gates = reference.initial_gates;
    check.expect(std::ranges::equal(gates, ride.gate_ticks()), "initial gate ticks");
    check_state(check, ride, reference.initial);

    const auto total = static_cast<unsigned>(reference.steps.size());
    const auto stride = (std::max(1u, total) - 1) / 64 + 1;
    std::size_t anchor = 0, gate_change = 0;
    const auto sample_anchor = [&] {
        const auto pose = sample_skin(check, ride);
        if (fps == rates.front()) anchor_poses.push_back(pose);
        else check.expect(pose == anchor_poses[anchor], "skinned pose at matching dispatch");
        ++anchor;
    };
    sample_anchor();

    SimulationClock clock;
    const nanoseconds end = SimulationClock::tick * total;
    nanoseconds previous{};
    unsigned paints = 0, next_paint_probe = stride * 4;
    bool idle_countdown_sampled = false, idle_released_sampled = false;
    while (previous < end) {
        const auto now = std::min(end, fps ? nanoseconds(1'000'000'000LL * (paints + 1) / fps)
                                           : previous + irregular[paints % irregular.size()]);
        ++paints;
        const auto batch = clock.advance(now - previous);
        const auto first = previous / SimulationClock::tick;
        const auto due = now / SimulationClock::tick - first;
        check.expect(batch.first_input_tick == first && batch.first_state_tick == first &&
                     first == check.dispatched && batch.due_ticks == due && batch.dispatches == due &&
                     batch.remainder == now % SimulationClock::tick, "host clocks or remainder");
        previous = now;

        for (int i = 0; i < batch.dispatches; ++i) {
            const auto& step = reference.steps[check.dispatched++];
            dispatch(ride, step.command);
            while (gate_change < step.gate_changes_end) {
                const auto& change = reference.gate_changes[gate_change++];
                gates[change.gate] = change.tick;
            }
            check.expect(std::ranges::equal(gates, ride.gate_ticks()), "per-gate crossing ticks");
            check_state(check, ride, step.state);
            if (check.dispatched % stride == 0 || check.dispatched == total) sample_anchor();
        }

        // Skin a few actual paint boundaries, even when they fall between probes.
        if (check.dispatched >= next_paint_probe) {
            (void)sample_skin(check, ride);
            next_paint_probe = check.dispatched + stride * 4;
        }
        if (!batch.dispatches) {
            auto& sampled = ride.frame().released ? idle_released_sampled : idle_countdown_sampled;
            if (!sampled) {
                const auto before = sample_skin(check, ride);
                check.expect(sample_skin(check, ride) == before, "repeated zero-step paint changed the skin");
                sampled = true;
            }
            const auto& state = check.dispatched ? reference.steps[check.dispatched - 1].state : reference.initial;
            check_state(check, ride, state);
            check.expect(std::ranges::equal(gates, ride.gate_ticks()), "zero-step paint changed gate ticks");
        }
    }
    check.expect(check.dispatched == total && anchor == anchor_poses.size(), "incomplete dispatch or pose sequence");
    const auto report = ride.report();
    if (report != reference.report) {
        for (const auto& [field, expected] : reference.report.items())
            check.expect(report.contains(field) && report.at(field) == expected, field);
        check.expect(false, "unexpected final report fields");
    }
}
} // namespace

nlohmann::json compare(std::string_view label, LiveRide& ride, unsigned limit,
                       Control control, Observe observe, unsigned runout) {
    ride.restart();
    const auto initial_gates = ride.gate_ticks();
    Recording reference{snapshot(ride), {initial_gates.begin(), initial_gates.end()}, {}, {}, {}};
    auto gates = reference.initial_gates;
    reference.steps.reserve(limit);
    for (unsigned i = 0; i < limit; ++i) {
        const bool after_finish = ride.frame().terminal();
        if (after_finish) {
            if (!ride.frame().crossed_finish() || !runout) break;
            --runout;
        }
        const auto expected_tick = ride.frame().tick + !after_finish;
        const auto command = control(i, ride);
        dispatch(ride, command);
        if (ride.frame().tick != expected_tick)
            throw std::logic_error(std::string(label) + " reference rider tick after dispatch " + std::to_string(i));
        if (observe) observe(i, ride);
        const auto ticks = ride.gate_ticks();
        for (std::size_t gate = 0; gate < ticks.size(); ++gate) {
            if (gates[gate] != ticks[gate]) {
                gates[gate] = ticks[gate];
                reference.gate_changes.push_back({gate, ticks[gate]});
            }
        }
        // A finish freezes LiveFrame::tick, not the dispatch tape.
        reference.steps.push_back({command, snapshot(ride), reference.gate_changes.size()});
    }
    reference.report = ride.report();

    std::vector<Skin> anchor_poses;
    anchor_poses.reserve(66);
    for (const int fps : rates) verify_schedule(label, ride, reference, fps, anchor_poses);
    return std::move(reference.report);
}
} // namespace boarder::schedules

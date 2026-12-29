#include "network_field.hpp"
#include "race_field.hpp"
#include "rider_config.hpp"
#include "start_body.hpp"
#include "rival_pilot.hpp"
#include "trajectory.hpp"
#include <algorithm>
#include <bit>
#include <nlohmann/json.hpp>
#include <span>
#include <stdexcept>

namespace boarder {
NetworkField::NetworkField(const Installation& game, const LobbyState& lobby, LiveRide& local)
    : lobby_(lobby), local_(local) {
    if (size() < 2 || size() > lobby.rules.capacity || lobby.rules.capacity > max_race_players ||
        lobby.local_lane >= size() || !lobby.rules.ticks)
        throw std::runtime_error("Invalid network race grid or time limit");
    if (course_mode(lobby.rules.course) != CourseMode::Downhill)
        throw std::runtime_error("Network races require a downhill course");

    goal_ = local_.finish_point();
    reference_speed_ = rider_reference_speed(read_settings(game.require("data/characters/plrgencnf.txt")));
    max_slowdown_ = number(read_settings(game.require("data/characters/handicap_cnf.txt")), "max_slowdown_human", 5);

    // Mode 8 assigns marker indices but does not stagger individual countdowns.
    const auto starts = read_race_spawns(game, lobby.rules.course, size(), RaceGrid::Network);
    const auto directory = course_content_directory(lobby.rules.course);
    observers_.reserve(size());
    snapshots_.resize(size());
    for (unsigned lane = 0; lane < size(); ++lane) {
        if (lane == lobby.local_lane) {
            local_.line_up(starts[lane], 0);
        } else {
            const auto& player = lobby.seats[lane].rider;
            remote_[lane].reset(new LiveRide(game, local_, player.player, player.board, starts[lane], 0, player.goofy));
            snapshots_[lane].prime_presentation(remote_[lane]->sampler());
        }
        observers_.emplace_back(game, rider(lane), directory);
    }
    active_ = lane_mask();
}

LiveRide& NetworkField::rider(std::size_t lane) const {
    if (lane >= size()) throw std::out_of_range("Invalid network rider lane");
    return lane == lobby_.local_lane ? local_ : *remote_[lane];
}

bool NetworkField::disconnected(unsigned lane) const {
    if (lane >= size()) throw std::out_of_range("Invalid network rider lane");
    return disconnected_ & (1u << lane);
}

void NetworkField::restart() {
    for (unsigned lane = 0; lane < size(); ++lane) {
        rider(lane).restart();
        snapshots_[lane] = {};
        if (remote_[lane]) snapshots_[lane].prime_presentation(remote_[lane]->sampler());
        observers_[lane].reset(rider(lane));
    }
    tick_ = disconnected_ = 0;
    active_ = lane_mask();
}

void NetworkField::apply_handicaps() {
    // G 1009482d skips the local speed write only for Race_Controller.
    // Multiplayer_Controller is a sibling. Each peer sees its own rider
    // and the other riders' previous predictions, before packet delivery.
    std::array<double, max_race_players> predicted;
    unsigned visible = 0;
    for (unsigned lane = 0; lane < size(); ++lane) {
        const auto& remote = snapshots_[lane];
        if (disconnected(lane) || !remote.ready()) continue;
        predicted[lane] = FieldHandicap::goal_distance(remote.body().position, goal_);
        visible |= 1u << lane;
    }
    for (unsigned lane = 0; lane < size(); ++lane) {
        const unsigned others = visible & ~(1u << lane);
        if (!(active_ & (1u << lane)) || !others) continue;
        auto& ride = rider(lane);
        FieldHandicap field(reference_speed_, max_slowdown_);
        const double distance = field.measure(ride.geometry_position(), goal_);
        for (unsigned remaining = others; remaining; remaining &= remaining - 1)
            field.include(predicted[std::countr_zero(remaining)]);
        if (const auto speed = field.speed(distance)) ride.set_reference_speed(*speed);
    }
}

void NetworkField::step(const FieldTick& input) {
    if (input.tick != tick_) throw std::runtime_error("Network race tick out of sequence");
    if ((input.disconnected & ~lane_mask()) || (input.disconnected & disconnected_) != disconnected_)
        throw std::runtime_error("Invalid network race disconnect mask");
    if (finished()) return;

    disconnected_ = input.disconnected;
    const unsigned connected = lane_mask() & ~disconnected_;
    active_ &= connected;
    const bool leading = (connected & ~(1u << lobby_.local_lane)) && rank() == 1;
    apply_handicaps();
    // G 10121a49 consumes deliveries before movement. G 10121c45 still
    // sends after a local finish. Deliver the previous sample on ticks
    // 1, 8, 15, ... even for a lane that has already posted a result.
    for (unsigned lane = 0; lane < size(); ++lane) {
        if (!(connected & (1u << lane))) continue;
        auto& remote = snapshots_[lane];
        if (tick_ % 7 == 1) rider(lane).send_snapshot(remote, tick_ - 1);
        remote.step();
    }
    // All competitors observe the first start crossing on the same tick.
    bool shared_start = false;
    for (unsigned lane = 0; lane < size(); ++lane) {
        const unsigned seat = 1u << lane;
        if (!(connected & seat)) continue;
        auto& ride = rider(lane);
        const auto& controls = input.inputs[lane];
        if (active_ & seat) {
            ride.move(controls.keys, controls.recover, lane == lobby_.local_lane && leading);
            shared_start |= ride.started();
        } else {
            // G 10084a11 still polls the device during the forced finish
            // turn. Pass the raw axes, but do not allow a return to track.
            ride.ride_out(controls.keys);
        }
    }
    for (unsigned lane = 0; lane < size(); ++lane) {
        if (!(active_ & (1u << lane))) continue;
        auto& ride = rider(lane);
        ride.end_tick(shared_start);
        if (ride.frame().terminal()) active_ &= ~(1u << lane);
    }
    // Each connected lane sees itself as the local player followed by the
    // remote list in head-insertion order. G 100949fc still collects both
    // models after an individual finish: only release and sample readiness
    // gate contact while the session is running.
    for (unsigned lane = 0; lane < size(); ++lane) {
        if (!(connected & (1u << lane))) continue;
        auto& observer = observers_[lane];
        const RecoveryView view{observer.pose.eye, observer.pose.forward, observer.cone_depth};
        auto& local = rider(lane);
        const bool released = local.frame().released;
        for (unsigned other = size(); other-- > 0;) {
            const unsigned seat = 1u << other;
            if (lane == other || !(connected & seat)) continue;
            auto& remote = snapshots_[other];
            remote.observe(lane, view);
            if (released) local.collide_with(remote, lane);
        }
        observer.follow(local);
    }
    if (++tick_ == lobby_.rules.ticks) active_ = 0;
}

bool NetworkField::ahead(unsigned lane, unsigned other) const {
    const auto& a = rider(lane).frame();
    const auto& b = rider(other).frame();
    if (a.phase == RacePhase::finished || b.phase == RacePhase::finished) {
        if (a.phase != b.phase) return a.phase == RacePhase::finished;
        // The original server awards places as reports arrive. Lockstep
        // orders by the immutable finish tick, then by lane.
        if (a.tick != b.tick) return a.tick < b.tick;
    }
    return lane < other;
}

const RemoteRider& NetworkField::observe_presentation(std::size_t lane, const RecoveryView& view) {
    auto& remote = snapshots_.at(lane);
    if (!disconnected(lane)) remote.observe_for_presentation(view);
    return remote;
}
unsigned NetworkField::rank() const {
    unsigned place = 1;
    const bool provisional = !local_.frame().terminal() && !finished();
    const float local_z = local_.geometry_position().z;
    const bool local_disconnected = disconnected(lobby_.local_lane);
    for (unsigned lane = 0; lane < size(); ++lane) {
        if (lane == lobby_.local_lane) continue;
        if (provisional) {
            if (disconnected(lane)) continue;
            // G 10094bc7..10094bf7 reads the remote Geometry even before
            // its first sample. Network movement does not carry finish flags.
            if (local_disconnected || snapshots_[lane].body().position.z > local_z) ++place;
        } else if (ahead(lane, lobby_.local_lane)) ++place;
    }
    return place;
}

std::uint32_t NetworkField::checksum() const {
    // Mix numeric words in lane order, never struct padding, pointers, the
    // camera, or the identity of the peer displaying this simulation.
    std::uint32_t value = 2166136261u;
    const auto word = [&](std::uint32_t bits) {
        value = (value ^ bits) * 16777619u;
        value ^= value >> 16;
    };
    const auto scalar = [&](float number) { word(std::bit_cast<std::uint32_t>(number)); };
    const auto vector = [&](glm::vec3 v) { scalar(v.x); scalar(v.y); scalar(v.z); };
    word(tick_);
    word(active_);
    word(disconnected_);
    for (unsigned lane = 0; lane < size(); ++lane) {
        const auto& frame = rider(lane).frame();
        word(frame.tick);
        vector(frame.position);
        vector(frame.velocity);
        for (int axis = 0; axis < 3; ++axis) vector(frame.rotation[axis]);
        scalar(frame.speed);
        scalar(frame.display_y);
        for (float height : frame.probe_heights) scalar(height);
        word(frame.control_state);
        word(frame.animation_state);
        word(frame.airborne);
        word(frame.falling);
        word(frame.reversed);
        word(frame.ready);
        word(frame.go);
        word(frame.released);
        word(unsigned(frame.phase));
        scalar(frame.elapsed);
        word(frame.checkpoints);
        for (float split : frame.results) scalar(split);
        const auto& remote = snapshots_[lane];
        word(remote.resets());
        word(remote.ready());
        if (remote.ready()) {
            vector(remote.body().position);
            for (float axis : remote.body().rotation) scalar(axis);
            vector(remote.velocity());
        }
    }
    return value;
}

nlohmann::json NetworkField::report() const {
    using nlohmann::json;
    // Supreme_Server 100061b0, not the single-player championship table.
    constexpr std::array points{10, 6, 4, 3, 2, 1};
    std::array<unsigned, max_race_players> lanes;
    for (unsigned lane = 0; lane < size(); ++lane) {
        unsigned place = lane;
        while (place && ahead(lane, lanes[place - 1])) {
            lanes[place] = lanes[place - 1];
            --place;
        }
        lanes[place] = lane;
    }
    const auto order = std::span(lanes).first(size());

    auto rows = json::array();
    for (const unsigned lane : order) {
        const auto& ride = rider(lane);
        const auto& frame = ride.frame();
        const auto& player = lobby_.seats[lane].rider;
        auto row = ride.race_status();
        row["lane"] = lane;
        row["snapshot_resets"] = snapshots_[lane].resets();
        row["name"] = player.name;
        row["character"] = player.player;
        row["board"] = player.board;
        row["goofy"] = player.goofy;
        row["tick"] = frame.tick;
        row["elapsed"] = frame.elapsed;
        row["results"] = std::span(frame.results).first(frame.checkpoints + 1);
        row["disconnected"] = disconnected(lane);
        if (frame.phase == RacePhase::finished) {
            row["status"] = "finished";
            row["seconds"] = time_attack_seconds(frame.elapsed);
            row["place"] = rows.size() + 1;
            row["points"] = rows.size() < points.size() ? points[rows.size()] : 0;
        } else {
            row["status"] = active_ & (1u << lane) ? "active" : "dnf";
            row["place"] = nullptr;
            row["points"] = 0;
        }
        rows.push_back(std::move(row));
    }
    return {{"tick", tick_}, {"finished", finished()}, {"disconnected", disconnected_}, {"riders", std::move(rows)}};
}
} // namespace boarder

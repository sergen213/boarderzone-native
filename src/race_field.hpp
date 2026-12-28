#pragma once
#include "live_ride.hpp"
#include "championship.hpp"
#include "replay_director.hpp"

namespace boarder {
struct ArcadeRace;
struct RivalPath;

// B/E 424c1f: applied to scored clocks before records or race awards.
constexpr bool eligible_race_time(const std::array<float, 3>& times) {
    return times[0] != 0 && times[1] > 5 && times[2] > 10;
}

struct RaceResult {
    std::array<float, 3> times{}; // cumulative scored clocks
    bool crossed = false;        // finish signal, even with a missed split
    std::size_t lane = 0;
    bool eligible = false;
    std::array<bool, 3> synthesized{};
    std::string_view name{}; // borrowed from the starting roster
};

// Post the actors' gate clocks to the first result row with each name.
// Pass the starting grid, before either scoring or unscored quit awards.
void post_race_clocks(std::span<RaceResult> grid);

// Score posted rows in starting grid order. Replaces the grid with the
// result list, retaining the source lane of each row.
void classify_race(std::span<RaceResult> grid, std::size_t human_lane, std::uint32_t& seed);

// Measure every lane before assigning speeds. The field extrema are
// floats, but the individual distance stays unrounded for the gap.
class FieldHandicap {
public:
    FieldHandicap(float reference_speed, float max_slowdown)
        : reference_speed_(reference_speed), max_slowdown_(max_slowdown) {}
    static double goal_distance(glm::vec3 position, glm::vec3 goal);
    void include(double distance);
    double measure(glm::vec3 position, glm::vec3 goal);
    // Only AI riders have a route multiplier. A human is not bucket 100:
    // multiplying by the rounded 0.01f would introduce a rounding error.
    std::optional<float> speed(double distance, std::optional<float> route_bucket = std::nullopt) const;
private:
    float reference_speed_, max_slowdown_;
    float nearest_ = 10'000'000, farthest_ = 0; // G 100945cc..d4
};

// Handicaps use the pre-tick field. Steering observes earlier riders'
// movement in the same tick. The human owns the camera and input script.
class RaceField {
public:
    RaceField(const Installation& game, const Championship& session, LiveRide& human);
    RaceField(const Installation& game, const ArcadeRace& arcade, LiveRide& human);
    ~RaceField();
    void restart();
    // The observer sees every rival update with its pre-move gameplay visibility.
    using RivalUpdate = std::function<void(std::size_t, const LiveRide&, bool visible)>;
    // Accelerated callers project the remaining field once the local ride ends.
    void step(RideActions keys, bool recover, const RivalUpdate& observe = {});
    // The interactive host advances one tick, then resolves only when its paint clock is due.
    void step_live(RideActions keys, bool recover, const RivalUpdate& observe = {});
    bool finish_pending() const { return finish_latched_ && !result_count_; }
    void resolve_live();
    unsigned rank() const; // zero for an ineligible final result
    enum class End { scored, quit };
    void end_round(End how);
    // Empty until normal finish (including the rivals' grace period) or explicit early exit.
    std::span<const RaceResult> results() const { return {results_.data(), result_count_}; }
    std::size_t size() const { return riders_.size(); }
    std::size_t human_lane() const { return human_lane_; }
    // Every launch row participates in scoring, even without an AI path.
    bool active(std::size_t lane) const { return riders_.at(lane).ride != nullptr; }
    LiveRide& rider(std::size_t lane) const;
    const CareerPlayer& player(std::size_t lane) const { return riders_.at(lane).player; }
    nlohmann::json report() const;
    RoundResult commit(Championship& session) const;
private:
    struct Lane {
        const CareerPlayer& player;
        LiveRide* ride;
    };
    struct Opponent;
    const Championship* session_ = nullptr;
    LiveRide& human_;
    std::optional<LiveCamera> observer_;
    glm::vec3 goal_;
    float reference_speed_, max_slowdown_ai_;
    std::uint32_t initial_seed_, result_seed_ = 0;
    std::vector<Lane> riders_;
    std::vector<RivalPath> paths_;
    std::vector<Opponent> opponents_;
    std::array<RaceResult, 6> results_;
    std::size_t human_lane_, result_count_ = 0;
    bool finish_latched_ = false;
    float projected_wait_ = 0;
    void line_up(const Installation& game, std::string_view course, std::span<const float> ratings);
    void advance(RideActions keys, bool recover, const RivalUpdate& observe, bool projecting = false);
};
} // namespace boarder

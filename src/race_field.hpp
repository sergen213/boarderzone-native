#pragma once
#include "live_ride.hpp"
#include "championship.hpp"
#include "replay_director.hpp"
#include "race_draw.hpp"
#include "rival_routes.hpp"
#include "time_attack.hpp"

namespace boarder {
struct ArcadeRace;
struct RivalPath;

// A cold launch starts before snow and scenery. A warm (or legacy
// recorded) start has only the later, pre-route draw.
std::optional<std::uint32_t> championship_load_seed(const Championship& session,
                                                     const std::optional<RaceDraw>& recording = {});


struct RaceResult {
    std::array<float, 3> times{}; // cumulative scored clocks
    bool crossed = false;        // finish signal, even with a missed split
    std::size_t lane = 0;
    bool eligible = false;
    std::array<bool, 3> synthesized{};
    std::string_view name{}; // borrowed from the starting roster
};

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
    RaceField(const Installation& game, const Championship& session, LiveRide& human,
              std::optional<RaceDraw> draw = {}, std::optional<SnowField>* origin = nullptr);
    RaceField(const Installation& game, const ArcadeRace& arcade, LiveRide& human,
              std::optional<RaceDraw> draw = {});
    ~RaceField();
    const RaceDraw& draw() const { return draw_; }
    // Live state after the last completed update, including any scheduled Paint.
    std::uint32_t random_state() const { return human_.simulation_seed(); }
    unsigned sound_phase() const;
    // A zero-cycle Paint between same-course lineup and the first rider pass.
    void paint_launch_snow(glm::vec3 forward);
    void paint_review_snow(glm::vec3 eye, glm::vec3 forward, unsigned cycles, float rate);
    LiveCamera& review_camera() { return *observer_; }
    // Recorded and scripted starts reconstruct the snow box from the draw.
    void restart();
    void restart(RaceDraw draw);
    // Interactive Arcade retries keep the current course and its snow.
    void restart_after_review(std::uint64_t dispatches);
    // The observer sees every rival update with its pre-move gameplay visibility.
    using RivalUpdate = std::function<void(std::size_t, const LiveRide&, bool visible)>;
    // Accelerated callers project the remaining field once the local ride ends.
    void step(RideActions keys, bool recover, const RivalUpdate& observe = {});
    // The interactive host advances one tick, then resolves only when its paint clock is due.
    // Gameplay always advances snow once per tick. Original trace comparisons
    // can instead supply the measured batch on its last tick, nullopt between paints.
    // G 10094453 sees the preceding poses, but the current cycle's sound
    // observer has already spent its draws. Sample without advancing twice.
    using BeforeMovement = void (*)(const RaceField&);
    void step_live(RideActions keys, bool recover, const RivalUpdate& observe = {},
                   std::optional<unsigned> snow_cycles = 1, BeforeMovement before_movement = nullptr);
    bool finish_pending() const { return latched_rank_ && !result_count_; }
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
        std::size_t result_lane = 0;
    };
    struct Opponent;
    struct Effects;
    const Installation& game_;
    std::string course_;
    const Championship* session_ = nullptr;
    LiveRide& human_;
    std::optional<LiveCamera> observer_;
    glm::vec3 goal_;
    float reference_speed_, max_slowdown_ai_;
    RaceDraw draw_;
    RivalRouteHistory history_;
    std::vector<Lane> riders_;
    std::vector<RivalPath> paths_;
    std::vector<Opponent> opponents_;
    std::unique_ptr<Effects> effects_;
    std::array<RaceResult, 6> results_;
    std::size_t human_lane_, result_count_ = 0;
    unsigned latched_rank_ = 0;
    float projected_wait_ = 0;
    void line_up(std::span<const float> ratings, std::optional<SnowField>* origin = nullptr);
    RaceDraw retry_draw(std::uint64_t dispatches) const;
    void restart_field(RaceDraw&& draw, std::optional<SnowField>* origin);
    void begin_field_voices();
    void reset_results();
    std::vector<RivalRoute> draw_routes(std::span<const float> ratings);
    RivalPath& shared_path(const RivalRoute& route);
    void advance(RideActions keys, bool recover, const RivalUpdate& observe, bool projecting,
                 std::optional<unsigned> snow_cycles, BeforeMovement before_movement = nullptr);
};
} // namespace boarder

#include "race_field.hpp"
#include "arcade.hpp"
#include "review_recording.hpp"
#include "rival_pilot.hpp"
#include "rival_routes.hpp"
#include "roster_items.hpp"
#include "rider_config.hpp"
#include "board_config.hpp"
#include <algorithm>
#include <cmath>
#include <ranges>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
double FieldHandicap::goal_distance(glm::vec3 position, glm::vec3 goal) {
    const auto d = glm::dvec3(goal) - glm::dvec3(position);
    // G 100948ad..c5, 1009498d..a5 round the sum, not the root.
    const float squared = float(d.y * d.y + d.z * d.z + d.x * d.x);
    return std::sqrt(double(squared));
}

void FieldHandicap::include(double distance) {
    nearest_ = std::min(nearest_, float(distance));
    farthest_ = std::max(farthest_, float(distance));
}

double FieldHandicap::measure(glm::vec3 position, glm::vec3 goal) {
    const double distance = goal_distance(position, goal);
    include(distance);
    return distance;
}

std::optional<float> FieldHandicap::speed(double distance, std::optional<float> route_bucket) const {
    // G 10094833..ee and 10094914..ce skip ties. The 60 m cap is literal.
    if (farthest_ <= nearest_) return std::nullopt;
    const float gap = float(std::min(distance - nearest_, 60.) * (1.f / 60));
    // US 1012a2e0 / EU 1012a240 also copy reference_speed_factor (+8c).
    // Native tuning already keeps that factor independent of board and speed.
    const double maximum = route_bucket ? *route_bucket * double(.01f) * max_slowdown_ : max_slowdown_;
    return float(reference_speed_ - maximum * (1. - gap));
}

void post_race_clocks(std::span<RaceResult> grid) {
    // G 1005281b, 10052c2c and 100853d5 all use 1013daa0's first
    // exact name match, unlike the scorer's last-match reference.
    for (auto row = grid.begin(); row != grid.end(); ++row) {
        auto first = std::ranges::find(grid.begin(), row, row->name, &RaceResult::name);
        if (first != row) {
            // The last callback wins independently at each gate. All actors
            // share one increasing race clock, so simultaneous writes agree.
            for (std::size_t i = 0; i < row->times.size(); ++i)
                first->times[i] = std::max(first->times[i], row->times[i]);
            first->crossed |= row->crossed;
            row->times = {};
            row->crossed = false;
        }
        first->eligible = first->crossed;
    }
}

static void rank_results(std::span<RaceResult> grid) {
    // B/E 424e22..424eec, 43bfd4/43bfc4: only a flagged challenger
    // can displace the incumbent, even if the incumbent has no time.
    for (auto first = grid.begin(); first != grid.end(); ++first) {
        auto best = first;
        for (auto it = first + 1; it != grid.end(); ++it)
            if (it->eligible && it->times[2] < best->times[2]) best = it;
        if (best != first) std::rotate(first, best, best + 1);
    }
}

void classify_race(std::span<RaceResult> grid, std::size_t human_lane, std::uint32_t& seed) {
    // B 426645 latches any matching crossing. B 424aa9..424b45 uses
    // the last matching row for sector targets, not necessarily our lane.
    const auto name = grid[human_lane].name;
    auto* target = &grid[human_lane];
    bool crossed = false;
    for (auto& row : grid) {
        if (row.name != name) continue;
        target = &row;
        crossed |= row.crossed;
    }
    const auto reference = crossed ? target->times : std::array{80.f, 160.f, 240.f};
    const auto delay = [&] { return career_random(seed) % 10; };
    for (std::size_t lane = 0; lane < grid.size(); ++lane) {
        auto& row = grid[lane];
        row.lane = lane;
        if (&row != target && !row.crossed) {
            for (std::size_t i = 0; i < row.times.size(); ++i) {
                if (row.times[i] != 0) continue;
                const double leg = double(reference[i]) - (i ? reference[i - 1] : 0.f);
                row.times[i] = float(leg + delay() + (i ? row.times[i - 1] : 0.f));
                row.synthesized[i] = true;
            }
            if (row.times[2] < reference[2]) {
                row.times[2] = float(double(reference[2]) + delay());
                row.synthesized[2] = true;
            }
        }
        row.eligible = (row.crossed || &row != target) && eligible_race_time(row.times);
    }
    // B/E 424cd1: only an explicit end without a matching crossing
    // replaces missing target clocks, and only after testing eligibility.
    if (!crossed) {
        for (std::size_t i = 0; i < target->times.size(); ++i) {
            if (target->times[i] != 0) continue;
            target->times[i] = 99999.f;
            target->synthesized[i] = true;
        }
    }

    rank_results(grid);
}

struct RaceField::Opponent {
    std::size_t lane;
    float rating;
    RivalRoute route;
    std::unique_ptr<LiveRide> ride;
    RivalPilot pilot;
};

RaceField::RaceField(const Installation& game, const Championship& session, LiveRide& human)
    : session_(&session), human_(human), goal_(human.finish_point()), initial_seed_(session.seed) {
    if (!session.qualifier) throw std::runtime_error("Qualify or skip qualifying before racing");
    const auto course = session.course();
    const auto ratings = course_rival_ratings(game, course);
    // B/E 41ef06..c4 consumes difficulty in CPU grid order, not roster-slot order.
    std::size_t cpu = 0;
    riders_.reserve(session.grid.order.size());
    for (const auto id : session.grid.order) {
        const auto& person = session.player(id);
        const bool local = &person == &session.career.human;
        riders_.emplace_back(person, local ? &human : nullptr);
        if (!local) ++cpu;
    }
    line_up(game, course, std::span(ratings).first(cpu));
}

RaceField::RaceField(const Installation& game, const ArcadeRace& arcade, LiveRide& human)
    : human_(human), goal_(human.finish_point()), initial_seed_(arcade.seed) {
    std::array<float, 5> ratings{};
    riders_.reserve(arcade.opponents.size() + 1);
    riders_.emplace_back(arcade.human, &human);
    for (const auto& person : arcade.opponents) {
        ratings.at(riders_.size() - 1) = person.rating;
        riders_.emplace_back(person, nullptr);
    }
    line_up(game, arcade.course, std::span(ratings).first(arcade.opponents.size()));
}

void RaceField::line_up(const Installation& game, std::string_view course, std::span<const float> ratings) {
    const auto routes = rival_routes(game, course, ratings, initial_seed_);
    const auto starts = read_race_spawns(game, course, routes.size() + 1);
    reference_speed_ = rider_reference_speed(read_settings(game.require("data/characters/plrgencnf.txt")));
    const auto handicap = read_settings(game.require("data/characters/handicap_cnf.txt"));
    max_slowdown_ai_ = number(handicap, "max_slowdown_ai", 13);
    opponents_.reserve(routes.size());
    paths_.reserve(routes.size()); // Pilots borrow stable references into this grid.
    // G 1007a241 passes board index zero to 10094400. Only the human
    // resolves the board named in the grid (1007a659..1007a6a6).
    const auto cpu_board = routes.empty() ? std::string{} : first_board_config(game);
    for (unsigned slot = 0; slot < size(); ++slot) {
        auto& [person, rider] = riders_[slot];
        // B/E 424fc9: Arcade Race returns zero at 4034c0; Championship
        // downhill returns one second per grid row at 422460.
        const unsigned delay = session_ ? slot : 0;
        if (rider) {
            human_lane_ = slot;
            // G 1007a1fa/215 skips CPUs with no paths before consuming
            // a start marker. The delay still advances at 1007a7d7.
            human_.line_up(starts[opponents_.size()], delay);
            continue;
        }
        if (routes.empty()) continue;
        const auto cpu = opponents_.size();
        const auto& route = routes.at(cpu);
        std::unique_ptr<LiveRide> ride(new LiveRide(game, human_, career_character(person), cpu_board,
                                                    starts[slot], delay));
        rider = ride.get();
        // G 10127431 -> 1007a512 -> 1012a247: even a second draw of
        // the same number passes the original point array to the pilot.
        auto path = std::ranges::find(paths_, route.number, &RivalPath::number);
        auto& shared = path == paths_.end() ? paths_.emplace_back(game, course, route.number, route.initial) : *path;
        opponents_.emplace_back(slot, ratings[cpu], route, std::move(ride), RivalPilot(game, shared));
    }
    human_.simulation_seed() = initial_seed_;
    observer_.emplace(game, human_, course_content_directory(course));
}
RaceField::~RaceField() = default;

LiveRide& RaceField::rider(std::size_t lane) const {
    auto* actor = riders_.at(lane).ride;
    if (!actor) throw std::logic_error("No rider in an inactive race lane");
    return *actor;
}

void RaceField::restart() {
    human_.restart();
    observer_->reset(human_);
    result_count_ = 0;
    finish_latched_ = false;
    projected_wait_ = 0;
    human_.simulation_seed() = initial_seed_;
    for (auto& path : paths_) path.restart();
    for (auto& cpu : opponents_) {
        cpu.ride->restart();
        cpu.pilot.restart();
    }
}

void RaceField::step_live(RideActions keys, bool recover, const RivalUpdate& observe) {
    if (result_count_) return;
    advance(keys, recover, observe);
    // B/E 426645: a missed gate or a rival with the local name can latch the
    // host wait. The latter does not end the human ride.
    if (!finish_latched_)
        finish_latched_ = human_.frame().crossed_finish() || std::ranges::any_of(opponents_, [&](const Opponent& cpu) {
            return cpu.ride->frame().crossed_finish() && player(cpu.lane).name == player(human_lane_).name;
        });
}

void RaceField::resolve_live() {
    if (!finish_pending()) return;
    end_round(End::scored);
    if (!human_.frame().terminal()) human_.end_unfinished_race();
}

void RaceField::step(RideActions keys, bool recover, const RivalUpdate& observe) {
    const bool waiting = finish_pending();
    step_live(keys, recover, observe);
    if (!finish_pending()) return;
    if (waiting) projected_wait_ += .01f;
    // Accelerated runs present the crossing without needing a paint clock.
    if (projected_wait_ <= 3.f) {
        if (!human_.frame().terminal()) return;
        const auto unfinished = [&] {
            return std::ranges::any_of(opponents_, [](const Opponent& cpu) { return !cpu.ride->frame().terminal(); });
        };
        if (unfinished()) human_.project_runout([&] {
            do {
                advance({}, false, observe, true);
                projected_wait_ += .01f;
            } while (projected_wait_ <= 3.f && unfinished());
        });
    }
    resolve_live();
}

void RaceField::end_round(End how) {
    if (result_count_) return;
    for (std::size_t i = 0; i < size(); ++i) {
        // Both hosts 425579..c3 create a blank result for every launch
        // row. Only a scored exit fills the missing splits (424b45).
        auto& row = results_[i];
        row = {.lane = i, .name = player(i).name};
        if (const auto* actor = riders_[i].ride) {
            row.times = actor->scored_times();
            row.crossed = actor->frame().terminal();
        }
    }
    auto grid = std::span(results_).first(size());
    post_race_clocks(grid);
    // Retire dispatches the normal scorer immediately (B 421060). Quit
    // goes straight to awards at 41f243 with the unfilled table.
    // Freeze the progression stream before any visible post-race motion.
    result_seed_ = human_.simulation_seed();
    if (how == End::scored) classify_race(grid, human_lane_, result_seed_);
    else rank_results(grid);
    result_count_ = size();
}

void RaceField::advance(RideActions keys, bool recover, const RivalUpdate& observe, bool projecting) {
    std::array<RivalFrame, 6> snapshots;
    std::array<double, 6> distances;
    std::array<ReviewRecording*, 6> tracks;
    std::size_t review_count = 0;
    bool review_full = false;
    FieldHandicap handicap(reference_speed_, max_slowdown_ai_);
    for (std::size_t i = 0; i < size(); ++i) {
        if (!active(i)) continue;
        auto& actor = rider(i);
        snapshots[i] = actor.snapshot();
        distances[i] = handicap.measure(snapshots[i].position, goal_);
        if (!projecting) {
            if (auto* capture = actor.review_sink()) {
                tracks[review_count++] = capture;
                review_full |= capture->full();
            }
        }
    }
    // A field review is all-or-nothing. Stop all captures before dispatching
    // a cycle that could not be retained by one of the actors.
    if (review_full) {
        for (auto* track : std::span(tracks).first(review_count)) track->discard_overflow();
        review_count = 0;
    }
    const auto review_grid = std::span(tracks).first(review_count);
    const RecoveryView view{observer_->pose.eye, observer_->pose.forward, observer_->cone_depth};
    const bool racing = !human_.frame().terminal();
    const bool leading = racing && !opponents_.empty() && rank() == 1;
    bool shared_start = false;
    std::array<RivalFrame, 5> others;
    others[0] = snapshots[human_lane_];
    auto& seed = human_.simulation_seed();
    // G 10094440 prepends each CPU. 1007a090 walks the head first:
    // later pilots see the already updated positions and velocities.
    for (std::size_t i = opponents_.size(); i-- > 0;) {
        auto& cpu = opponents_[i];
        // G 1009482d skips the local +24 list for Race_Controller.
        // Only rivals (+2c) receive the adjustment before steering.
        if (const auto speed = handicap.speed(distances[cpu.lane], cpu.route.bucket))
            cpu.ride->set_reference_speed(*speed);
        // The finish signal stops the clock, not the actor or its list entry.
        std::size_t count = 1;
        for (std::size_t j = opponents_.size(); j-- > 0;) {
            const auto& rival = opponents_[j];
            if (j != i) others[count++] = snapshots[rival.lane];
        }
        auto input = cpu.pilot.drive(human_.terrain(), snapshots[cpu.lane], std::span(others).first(count),
                                     view, seed, cpu.ride->frame().elapsed);
        cpu.ride->drive(input, seed, review_grid, projecting);
        if (observe) observe(cpu.lane, *cpu.ride, !input.pose_hidden);
        snapshots[cpu.lane] = cpu.ride->snapshot();
        shared_start |= cpu.ride->started();
    }
    if (racing) human_.move(keys, recover, leading, review_grid);
    else human_.ride_out(keys);
    shared_start |= human_.started();
    for (const auto& lane : riders_)
        if (lane.ride && !lane.ride->frame().terminal()) lane.ride->end_tick(shared_start);

    // G 100949fc..10094ae1 gathers models AFTER the countdown increments.
    // The human goes first here, unlike the order used for movement.
    std::array<LiveRide*, 6> models;
    std::size_t count = 0;
    if (human_.frame().released) models[count++] = &human_;
    for (auto& cpu : std::views::reverse(opponents_))
        if (cpu.ride->frame().released && cpu.pilot.can_collide()) models[count++] = cpu.ride.get();
    for (std::size_t first = 0; first < count; ++first)
        for (std::size_t second = first + 1; second < count; ++second)
            models[first]->collide_with(*models[second]);
    observer_->follow(human_);
}

unsigned RaceField::rank() const {
    unsigned place = 1;
    for (const auto& row : results()) {
        if (row.lane == human_lane_) return row.eligible ? place : 0;
        ++place;
    }
    for (const auto& cpu : opponents_)
        if (cpu.ride->frame().ahead_of(human_.frame().position.z)) ++place;
    return place;
}

nlohmann::json RaceField::report() const {
    using nlohmann::json;
    auto rows = json::array();
    for (std::size_t lane = 0; lane < size(); ++lane) {
        const auto& person = player(lane);
        if (!active(lane)) {
            rows.push_back({{"lane", lane}, {"name", person.name}, {"character", person.character},
                            {"board", person.board}, {"human", false}, {"active", false}});
            continue;
        }
        const auto& actor = rider(lane);
        const auto& frame = actor.frame();
        auto row = actor.race_status();
        row["lane"] = lane;
        row["name"] = person.name;
        row["character"] = person.character;
        row["board"] = person.board;
        row["board_config"] = actor.board_config().path;
        row["human"] = &actor == &human_;
        row["tick"] = frame.tick;
        const auto velocity = actor.snapshot().velocity;
        row["steering_velocity"] = {velocity.x, velocity.y, velocity.z};
        if (frame.tick > human_.frame().tick) row["post_human_ticks"] = frame.tick - human_.frame().tick;
        if (frame.phase == RacePhase::finished) row["seconds"] = time_attack_seconds(frame.elapsed);
        if (const auto it = std::ranges::find(opponents_, lane, &Opponent::lane); it != opponents_.end()) {
            row["rating"] = it->rating;
            row["route"] = it->route.number;
            row["bucket"] = it->route.bucket;
        }
        rows.push_back(std::move(row));
    }
    json report{{"rank", rank()}, {"riders", std::move(rows)}};
    auto& routes = report["finished_routes"] = json::array();
    for (const auto& path : paths_) {
        if (!path.published) continue;
        routes.push_back({{"route", path.number}, {"seconds", path.published->seconds},
                          {"teleports", path.published->teleports}});
    }
    auto& classification = report["classification"] = json::array();
    for (const auto& row : results()) {
        classification.push_back({{"place", classification.size() + 1}, {"lane", row.lane},
                                   {"times", row.times}, {"crossed", row.crossed}, {"eligible", row.eligible},
                                   {"synthesized", row.synthesized}});
    }
    return report;
}

RoundResult RaceField::commit(Championship& session) const {
    if (&session != session_ || !session.qualifier || results().empty())
        throw std::runtime_error("No completed race for this championship");
    std::array<std::size_t, 6> ids;
    for (std::size_t i = 0; i < result_count_; ++i) ids[i] = session.grid.order[results_[i].lane];
    session.seed = result_seed_;
    return session.finish_race(std::span(ids).first(result_count_));
}
} // namespace boarder

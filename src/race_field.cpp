#include "race_field.hpp"
#include "arcade.hpp"
#include "race_voice.hpp"
#include "ride_music.hpp"
#include "snow_field.hpp"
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

// Both G images use the pilot's CRT stream for snow and rider variants.
// Only the fixed-step observer can advance it, never an output device.
struct RaceField::Effects {
    Effects(const Installation& game, const RaceField& field, std::optional<SnowField>* origin = nullptr)
        : snow(origin ? std::move(*origin) : SnowField::race_weather(
                   game, field.course_, field.human_.weather(), field.human_.terrain())),
          voices(game, field) {
        // A scripted restart can reconstruct the initial box without
        // consuming the pre-route stream or reloading any scenery.
        if (!origin && snow && field.draw_.load_seed) {
            auto seed = *field.draw_.load_seed;
            snow->fill_origin(seed);
        }
    }

    std::optional<SnowField> snow;
    RaceVoiceObserver voices;
};

struct RaceField::Opponent {
    std::size_t lane;
    float rating;
    RivalRoute route;
    std::unique_ptr<LiveRide> ride;
    RivalPilot pilot;
};

std::uint32_t ChampionshipMusic::route_seed() const {
    // G 10108090 / 10107ff0 draws even for the final singleton of each list.
    // The order only affects playback; don't construct permutations headlessly.
    auto seed = shuffle_seed;
    for (const auto& song : songs) if (song.halfpipe) career_random(seed);
    for (const auto& song : songs) if (song.tracks) career_random(seed);
    return seed;
}

std::optional<std::uint32_t> championship_load_seed(const Championship& session,
                                                     const std::optional<RaceDraw>& recording) {
    if (recording) {
        if (recording->load_seed && !session.cold_race)
            throw std::runtime_error("Cold race recording requires a cold Championship grid");
        return recording->load_seed;
    }
    if (session.cold_race) return session.load_clock();
    return std::nullopt;
}

RaceField::RaceField(const Installation& game, const Championship& session, LiveRide& human,
                     std::optional<RaceDraw> draw, std::optional<SnowField>* origin)
    : game_(game), course_(session.course()), session_(&session), human_(human), goal_(human.finish_point()),
      draw_(draw ? std::move(*draw) : RaceDraw{session.seed, 0, session.qualifying_observer}) {
    if (!session.qualifier) throw std::runtime_error("Qualify or skip qualifying before racing");
    if (!draw)
        draw_.seed = ChampionshipMusic{music_playlist(game, PlaylistUse::race), session.seed}.route_seed();
    const auto ratings = course_rival_ratings(game, course_);
    // B/E 41ef06..c4 consumes difficulty in CPU grid order, not roster-slot order.
    std::size_t cpu = 0;
    riders_.reserve(session.grid.order.size());
    for (const auto id : session.grid.order) {
        const auto& person = session.player(id);
        const bool local = &person == &session.career.human;
        riders_.emplace_back(person, local ? &human : nullptr);
        if (!local) ++cpu;
    }
    line_up(std::span(ratings).first(cpu), origin);
}

RaceField::RaceField(const Installation& game, const ArcadeRace& arcade, LiveRide& human,
                     std::optional<RaceDraw> draw)
    : game_(game), course_(arcade.course), human_(human), goal_(human.finish_point()),
      draw_(std::move(draw).value_or(RaceDraw{arcade.seed, 0})) {
    std::array<float, 5> ratings{};
    riders_.reserve(arcade.opponents.size() + 1);
    riders_.emplace_back(arcade.human, &human);
    for (const auto& person : arcade.opponents) {
        ratings.at(riders_.size() - 1) = person.rating;
        riders_.emplace_back(person, nullptr);
    }
    line_up(std::span(ratings).first(arcade.opponents.size()));
}

void RaceField::reset_results() {
    // Both hosts 425579..c3 start with a blank row per grid entry.
    for (std::size_t i = 0; i < size(); ++i)
        results_[i] = {.lane = i, .name = player(i).name};
    result_count_ = 0;
    latched_rank_ = 0;
    projected_wait_ = 0;
}

std::vector<RivalRoute> RaceField::draw_routes(std::span<const float> ratings) {
    history_.last_unranked = draw_.last_unranked;
    human_.simulation_seed() = draw_.seed;
    return rival_routes(game_, course_, ratings, human_.simulation_seed(), &history_);
}

RivalPath& RaceField::shared_path(const RivalRoute& route) {
    // G 10127431 -> 1007a512 -> 1012a247: even a second draw of
    // the same number passes the original point array to the pilot.
    auto path = std::ranges::find(paths_, route.number, &RivalPath::number);
    return path == paths_.end() ? paths_.emplace_back(game_, course_, route.number, route.initial) : *path;
}

void RaceField::line_up(std::span<const float> ratings, std::optional<SnowField>* origin) {
    const auto& game = game_;
    const auto& course = course_;
    reset_results();
    const auto routes = draw_routes(ratings);
    const auto launch_seed = human_.simulation_seed();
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
        auto& [person, rider, result_lane] = riders_[slot];
        // G 1013daa0: each callback writes the FIRST exact name match,
        // independently of the scorer's last-match reference.
        result_lane = std::ranges::find(results_, person.name, &RaceResult::name) - results_.begin();
        // B/E 424fc9: Arcade Race returns zero at 4034c0; Championship
        // downhill returns one second per grid row at 422460.
        const unsigned delay = session_ ? slot : 0;
        if (rider) {
            human_lane_ = slot;
            // G 1007a1fa/215 skips CPUs with no paths before consuming
            // a start marker. The delay still advances at 1007a7d7.
            human_.line_up(starts[opponents_.size()], delay);
            human_.simulation_seed() = launch_seed; // line_up resets the rider's private stream
            continue;
        }
        if (routes.empty()) continue;
        const auto cpu = opponents_.size();
        const auto& route = routes.at(cpu);
        std::unique_ptr<LiveRide> ride(new LiveRide(game, human_, career_character(person), cpu_board,
                                                    starts[slot], delay));
        rider = ride.get();
        opponents_.emplace_back(slot, ratings[cpu], route, std::move(ride), RivalPilot(game, shared_path(route)));
    }
    observer_.emplace(game, human_, course_content_directory(course));
    observer_->reset_observer(draw_.observer);
    effects_ = std::make_unique<Effects>(game_, *this, origin);
    begin_field_voices();
}

void RaceField::begin_field_voices() {
    auto& seed = human_.simulation_seed();
    for (const auto& lane : riders_) {
        if (lane.ride)
            lane.ride->begin_field_voice(game_, career_character(lane.player), seed, draw_.speech_clock);
    }
}

RaceField::~RaceField() {
    human_.end_field_voice();
}

LiveRide& RaceField::rider(std::size_t lane) const {
    auto* actor = riders_.at(lane).ride;
    if (!actor) throw std::logic_error("No rider in an inactive race lane");
    return *actor;
}

unsigned RaceField::sound_phase() const {
    return effects_->voices.phase();
}

void RaceField::paint_launch_snow(glm::vec3 forward) {
    // G 100115e0 resets the eye before the first observer step. The snow
    // box sees the retained camera matrix, even when no time has passed.
    if (effects_->snow) effects_->snow->paint_race(glm::vec3(0), forward, 0, human_.simulation_seed());
}

void RaceField::paint_review_snow(glm::vec3 eye, glm::vec3 forward, unsigned cycles, float rate) {
    if (effects_->snow) effects_->snow->paint_race(eye, forward, cycles, human_.simulation_seed(), rate);
}

RaceDraw RaceField::retry_draw(std::uint64_t dispatches) const {
    // F5 re-enters G 1007a118 with the live stream. The shared speaker
    // clock also counts review updates, which run outside the race field.
    constexpr auto cadence = RideAudioClock::calls_per_dispatch;
    const auto phase = static_cast<unsigned>((sound_phase() + dispatches % cadence) % cadence);
    return {human_.simulation_seed(), history_.last_unranked, observer_->observer_history(), phase,
            draw_.load_seed, draw_.sound_indices, draw_.speech_clock};
}

void RaceField::restart() {
    restart_field(retry_draw(0), nullptr);
}

void RaceField::restart_after_review(std::uint64_t dispatches) {
    // G 100942f0 re-enters the rider lineup, not the course snow factory.
    restart_field(retry_draw(dispatches), &effects_->snow);
}

void RaceField::restart(RaceDraw draw) {
    restart_field(std::move(draw), nullptr);
}

void RaceField::restart_field(RaceDraw&& draw, std::optional<SnowField>* origin) {
    const bool speech_clock_changed = draw.speech_clock != draw_.speech_clock;
    draw_ = std::move(draw);
    human_.restart();
    observer_->reset_observer(draw_.observer);
    reset_results();
    std::array<float, 5> ratings;
    for (std::size_t i = 0; i < opponents_.size(); ++i) ratings[i] = opponents_[i].rating;
    const auto routes = draw_routes(std::span(ratings).first(opponents_.size()));
    if (routes.size() != opponents_.size()) throw std::runtime_error("Rival routes disappeared during restart");
    paths_.clear();
    for (std::size_t i = 0; i < opponents_.size(); ++i) {
        auto& cpu = opponents_[i];
        cpu.ride->restart();
        cpu.route = routes[i];
        cpu.pilot.restart(shared_path(cpu.route));
    }
    effects_ = std::make_unique<Effects>(game_, *this, origin);
    if (speech_clock_changed) begin_field_voices();
}

void RaceField::step_live(RideActions keys, bool recover, const RivalUpdate& observe,
                          std::optional<unsigned> snow_cycles, BeforeMovement before_movement) {
    if (result_count_) return;
    advance(keys, recover, observe, false, snow_cycles, before_movement);
    // B/E 426645 latches after this cycle's place update, even for a missed
    // gate or a rival with the local name. G 10094ae9 then keeps that place.
    if (!latched_rank_ &&
        (human_.frame().crossed_finish() || std::ranges::any_of(opponents_, [&](const Opponent& cpu) {
            return cpu.ride->frame().crossed_finish() && player(cpu.lane).name == player(human_lane_).name;
        })))
        latched_rank_ = rank();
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
    // B/E 426674..4266b2 checks the previous paint after dispatch, not
    // the number of finished riders. Project one dispatch per virtual
    // paint, including continued movement after the last crossing.
    if (projected_wait_ <= 3.f) {
        if (!human_.frame().terminal()) return;
        human_.project_runout([&] {
            do {
                advance({}, false, observe, true, 1);
                projected_wait_ += .01f;
            } while (projected_wait_ <= 3.f);
        });
    }
    resolve_live();
}

void RaceField::end_round(End how) {
    if (result_count_) return;
    for (const auto& lane : riders_) {
        if (lane.ride && lane.ride->frame().crossed_finish()) {
            auto& target = results_[lane.result_lane];
            target.eligible = target.crossed = true;
        }
    }
    auto grid = std::span(results_).first(size());
    // Finish and confirmed retirement reach the scorer at 421fc8. Its
    // rand calls at 424b60..424bf7 advance the same stream as the next
    // grid draw. Quit goes straight to awards at 41f243.
    if (how == End::scored) classify_race(grid, human_lane_, human_.simulation_seed());
    else rank_results(grid);
    result_count_ = size();
}

void RaceField::advance(RideActions keys, bool recover, const RivalUpdate& observe, bool projecting,
                        std::optional<unsigned> snow_cycles, BeforeMovement before_movement) {
    effects_->voices.observe(*this, observer_->pose.eye);
    if (before_movement) before_movement(*this);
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
    // G 100524d1/10052574 arm the whole field at the first crossing.
    // G 10084c02 advances only the current actor: earlier riders have
    // already spent this tick and must keep zero until their next turn.
    bool started = human_.started();
    const auto finish_update = [&](LiveRide& actor) {
        if (!started && actor.started()) {
            started = true;
            for (auto& lane : riders_)
                if (lane.ride) lane.ride->start_clock(actor.frame().tick);
        }
        if (!actor.frame().terminal()) actor.end_tick(false);
    };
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
        cpu.ride->drive(input, seed, review_grid, projecting, results_[riders_[cpu.lane].result_lane].times);
        if (observe) observe(cpu.lane, *cpu.ride, !input.pose_hidden);
        snapshots[cpu.lane] = cpu.ride->snapshot();
        finish_update(*cpu.ride);
    }
    auto& times = results_[riders_[human_lane_].result_lane].times;
    if (racing) human_.move(keys, recover, leading, review_grid, &times);
    else human_.ride_out(keys, &times, false, recover);
    finish_update(human_);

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
    effects_->voices.moved(*this);
    observer_->follow(human_);
    if (effects_->snow && snow_cycles)
        effects_->snow->paint_race(observer_->pose.eye, observer_->pose.forward, *snow_cycles, seed);
}

unsigned RaceField::rank() const {
    unsigned place = 1;
    for (const auto& row : results()) {
        if (row.lane == human_lane_) return row.eligible ? place : 0;
        ++place;
    }
    if (latched_rank_) return latched_rank_;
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
        row["elapsed"] = frame.elapsed;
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
    // The standings are fixed before replay, but awards use the stream after its last Paint.
    session.seed = random_state();
    return session.finish_race(std::span(ids).first(result_count_));
}
} // namespace boarder

#include "race_timing.hpp"
#include "installation.hpp"
 #include "record_book.hpp"
 #include "replay_clock.hpp"
 #include "save_data.hpp"
#include "path_report.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace boarder {
bool crosses_race_gate(const CourseGate& gate, glm::dvec3 older, glm::dvec3 current) {
    // G 10051915/10053565: the gate's +d8 is 30 * (1² + 1² + 1²).
    // HTL 100054a0 returns squared distance, not length. The test is strict.
    // Both HTL helpers sum Z, Y, X. Cancellation can change a plane hit.
    const auto dot = [](const glm::dvec3& a, const glm::dvec3& b) {
        return a.z * b.z + a.y * b.y + a.x * b.x;
    };
    const auto distance = current - gate.center;
    if (dot(distance, distance) >= 90.0 * 90.0) return false;

    // G 10051d0c..21 tests HTL 100053b0's unrounded result for parallel
    // travel. The two signed range tests then use the stored projection.
    const auto& normal = gate.normal;
    const double travel = dot(current - older, normal);
    if (travel == 0) return false;
    const float projection = float(travel);
    if (projection == 0) return true; // Underflow skips both sign branches.

    // G 10051ce9-10051d2f stores each center product separately. Do not
    // subtract the positions first: it can change a near-endpoint decision.
    const glm::vec3 products(gate.center * normal);
    const double numerator = double(products.z) + products.y + products.x - dot(older, normal);
    return projection > 0 ? numerator >= 0 && numerator <= projection
                          : numerator <= 0 && numerator >= projection;
}

RaceCountdown read_race_countdown(const Installation& game) {
    const auto classes = read_settings(game.require("data/general/object_classes.txt"));
    const auto& player = block(classes, "player");
    return {number(player, "get_ready_start_time"), number(player, "get_ready_end_time"),
            number(player, "go_start_time"), number(player, "go_end_time"), number(player, "player_start_time")};
}

RaceTiming::RaceTiming(RaceCountdown countdown, unsigned checkpoints, RaceDistance distance)
    : countdown_(countdown), checkpoints_(checkpoints), distance_(distance) {
    if (!checkpoints && distance == RaceDistance::FirstCheckpoint)
        throw std::invalid_argument("Time qualification requires a checkpoint");
    if (checkpoints > 2) throw std::invalid_argument("A downhill timer has at most two checkpoints");
}

// G 100a527b, 100a546d and 100a5665 compare the sum before a float store.
// Both prompts include their first instant but not their last. Movement is strict.
bool RaceTiming::ready_visible() const {
    return countdown_time_ >= double(countdown_.ready_start) + countdown_.prompt_delay &&
           countdown_time_ < double(countdown_.ready_end) + countdown_.prompt_delay;
}
bool RaceTiming::go_visible() const {
    return countdown_time_ >= double(countdown_.go_start) + countdown_.prompt_delay &&
           countdown_time_ < double(countdown_.go_end) + countdown_.prompt_delay;
}
bool RaceTiming::player_released() const {
    return countdown_time_ > double(countdown_.player_start) + countdown_.player_delay;
}
float RaceTiming::seconds_to_release() const {
    return float(std::max(0., double(countdown_.player_start) + countdown_.player_delay - countdown_time_));
}

bool RaceTiming::cross(RaceGate gate) {
    // G 10052477-100525ef: the start is shared, so it can be triggered
    // before this player's individual movement gate opens.
    if (gate == RaceGate::start) {
        if (phase_ != RacePhase::awaiting_start) return false;
        phase_ = RacePhase::running;
        return true;
    }
    if (phase_ == RacePhase::timed_out || !player_released()) return false;
    if (gate == RaceGate::finish) {
        if (phase_ != RacePhase::running) return false;
        // G 1007f9d0: even a failed finish stops the clock. The result
        // callback gets zero, not the elapsed value still in the timer.
        if (std::ranges::contains(results().first(checkpoints_), 0.f)) {
            results_.fill(0);
            phase_ = RacePhase::missed_checkpoint;
        } else {
            results_[checkpoints_] = elapsed_;
            phase_ = RacePhase::finished;
        }
        return true;
    }
    // G 1007f950 tests neither start nor stop. Even after a failed finish
    // clears the splits, later gates in the same pass can refill them.
    // This does not restart the clock or change the failed finish.
    const unsigned index = gate == RaceGate::checkpoint_one ? 0 : 1;
    if (index >= checkpoints_ || results_[index] != 0 || (index && results_[0] == 0)) return false;
    results_[index] = elapsed_;
    // G 1007f995: mode 5 stops and posts a finish even at time zero.
    if (distance_ == RaceDistance::FirstCheckpoint) {
        phase_ = RacePhase::finished;
        return true;
    }
    return elapsed_ != 0;
}

void RaceTiming::step(std::span<const RaceGate> gates) {
    for (const auto gate : gates) cross(gate);
    // G 10084c02/13 calls 1007f6e0 then 100a50d0, after gate dispatch and
    // recording. Each addition stores a float, not a tick count divided by 100.
    if (phase_ == RacePhase::running) elapsed_ += 0.01f;
    // G 1007f6fb tests the rider's runout flag, not the host's race-end state.
    if (phase_ == RacePhase::finished || phase_ == RacePhase::missed_checkpoint) after_finish_ += 0.01f;
    countdown_time_ += 0.01f;
}

namespace {
using nlohmann::json;

std::vector<TimeAttackRecord> score_records(const json& rows) {
    std::vector<TimeAttackRecord> records;
    records.reserve(rows.size());
    for (const auto& row : rows) {
        const auto times = row.at("times").get<std::array<float, 3>>();
        // The live clocks and signed gaps are converted to integer hundredths.
        for (float seconds : times)
            if (!(std::abs(seconds) < 10000000.f)) throw std::runtime_error("Score outside timer range");
        records.push_back({times, row.at("flag").get<int>() != 0});
    }
    return records;
}

// Compare numbered ghosts only to the same course and zero-based slot. A
// missing table, a short table and a guide are not evidence of a zero time.
json score_reference(const Installation& game, std::string_view directory, std::string_view name,
                     const std::string& rider) {
    if (name.size() != 12 || !name.starts_with("replay_") || name[7] < '0' || name[7] > '4') return nullptr;
    const auto file = game.files().find("saved_data/" + score_filename(directory));
    if (file == game.files().end()) return nullptr;
    const unsigned slot = name[7] - '0';
    const auto table = inspect_scores(file->second);
    const auto& rows = table.at("records");
    const auto index = time_attack_row(score_records(rows), slot);
    if (!index) return nullptr;
    const auto& row = rows.at(*index);
    const auto rider_name = rider.empty() ? std::string{} : decode_player_text(rider);
    return {{"file", file->first}, {"slot", slot}, {"row", *index}, {"same_rider", row.at("rider") == rider_name},
            {"seconds", row.at("times")}};
}

struct GateEvents {
    int accepted = -1, score_centiseconds = -1;
    unsigned hits = 0;
};
using Events = std::array<GateEvents, course_gate_names.size()>;

struct MarkerWrite {
    int tick = -1;
    RaceGate gate{};
};

struct TimingRun {
    unsigned checkpoints;
    RaceTiming timer;
    Events events{};
    std::array<MarkerWrite, 3> markers{};
    int release = -1;
};

struct CountdownStats {
    unsigned ready = 0, go = 0;
    int motion = -1;
};

enum class GhostTimingInput { full_recording, numbered_playback };

TimingRun run_timing(std::span<const CourseGate> gates, RaceCountdown countdown,
                     const Trajectory& replay, CountdownStats* stats = nullptr,
                     GhostTimingInput input = GhostTimingInput::full_recording) {
    const bool numbered = input == GhostTimingInput::numbered_playback;
    if (!replay.tags.empty() || replay.path_tags != std::array<unsigned, 3>{} ||
        replay.points.empty() || (!numbered && replay.points.size() < 2))
        throw std::runtime_error("Race timing requires a v5 recording with movement intervals");
    std::optional<LiveGhostClock> playback;
    if (numbered) playback.emplace(replay.points);
    unsigned checkpoints = 0;
    for (const auto& gate : gates)
        if (gate.stage < 3) checkpoints = std::max(checkpoints, unsigned(gate.stage));
    TimingRun run{checkpoints, RaceTiming(countdown, checkpoints)};
    auto& timing = run.timer;
    auto position = [&](std::size_t index) {
        const auto point = replay.points[index];
        return glm::dvec3(point.x, point.y, point.z);
    };
    // G 1008453f/55 seeds both positions from the same physics pose.
    // The first sample is our spawn estimate until movement is released.
     auto older = position(0), previous = older;
     for (std::size_t tick = 0; tick < replay.points.size(); ++tick) {
         // G 1009ebb8..1009ecea holds the replay cursor at a missing
         // segment or zero start. Its held pose is not a timed sample.
         if (playback && !playback->sample_at(tick)) break;
         const auto current = position(tick);
        if (stats) {
            stats->ready += timing.ready_visible();
            stats->go += timing.go_visible();
            if (stats->motion < 0 && current != position(0)) stats->motion = int(tick);
        }
        if (timing.player_released()) {
            if (run.release < 0) run.release = int(tick);
            for (const auto& gate : gates) {
                if (!crosses_race_gate(gate, older, current)) continue;
                auto& event = run.events[gate.stage];
                ++event.hits;
                const auto stage = static_cast<RaceGate>(gate.stage);
                const bool finished = race_ended(timing.phase());
                const bool accepted = timing.cross(stage);
                if (accepted) event.accepted = int(tick);

                // G 1005290f/10052d20 always write the indexed marker.
                // Finish writes the same slot as the highest checkpoint
                // (or start) until the finish latch suppresses callbacks.
                // G 10084b39 keeps visiting gates in placement order, so
                // even writes at the same tick can change the slot's owner.
                if (stage == RaceGate::finish) {
                    if (!finished) run.markers[checkpoints] = {int(tick), stage};
                } else if (stage != RaceGate::start || accepted) {
                    run.markers[gate.stage] = {int(tick), stage};
                }

                // G 10052866/10052c77 refresh the score entry even on
                // duplicate checkpoint callbacks, unlike the timer. Player
                // +50 (1008540a) writes the finish once. _ftol truncates
                // the unrounded product, not a float-rounded hundredths value.
                if (stage == RaceGate::checkpoint_one || stage == RaceGate::checkpoint_two ||
                    (stage == RaceGate::finish && accepted))
                    event.score_centiseconds = centiseconds(timing.elapsed_seconds());
            }
            // G 10084b41 shifts the two saved positions only after movement.
            older = previous;
            previous = current;
        }
        timing.step();
    }
    return run;
}

json timer_estimate(const TimingRun& run, const CountdownStats& stats) {
    const auto& timing = run.timer;
    const auto release = run.release;
    const auto& [ready, go, motion] = stats;
    json lead{{"assumed_delay_seconds", 0}, {"ready_ticks", ready}, {"go_ticks", go},
              {"release_tick", release < 0 ? json(nullptr) : json(release)},
              {"first_position_change_sample", motion < 0 ? json(nullptr) : json(motion)}};
    if (motion >= 0 && release >= 0) lead["motion_minus_release_ticks"] = motion - release;
    return {{"countdown", std::move(lead)}, {"phase", race_phase_names[static_cast<unsigned>(timing.phase())]},
            {"elapsed_seconds", timing.elapsed_seconds()}, {"after_finish_seconds", timing.after_finish_seconds()},
            {"result_seconds", timing.results()}};
}

json compare(const Trajectory& replay, const TimingRun& run, const json& score) {
    json comparisons = json::object();
    const auto& events = run.events;
    const auto checkpoints = run.checkpoints;
    const bool matching_slots = replay.markers.size() == checkpoints + 1;
    const int start_marker = matching_slots ? int(replay.markers.front()) : 0;
    for (unsigned index = 0; index < events.size(); ++index) {
        const auto& event = events[index];
        auto& row = comparisons[course_gate_names[index]];
        row["plane_hits"] = event.hits;
        if (event.accepted >= 0) row["accepted_tick"] = event.accepted;
        const auto stage = static_cast<RaceGate>(index);
        const unsigned slot = stage == RaceGate::finish ? checkpoints : index;
        const auto& predicted = run.markers[slot];
        // Reports include both checkpoint rows even on courses with fewer
        // gates. Only the last writer of an actual DAT slot owns its value.
        const bool owns_slot = matching_slots && slot <= checkpoints && predicted.tick >= 0 && predicted.gate == stage;
        const int boundary = owns_slot ? int(replay.markers[slot]) : 0;
        const bool marker = owns_slot && (boundary != 0 || predicted.tick == 0);
        if (marker) {
            row["marker_minus_prediction"] = boundary - predicted.tick;
            if (event.accepted >= 0) row["marker_minus_tick"] = boundary - event.accepted;
        }
        if (!index) continue;
        const bool timed = event.accepted >= 0 && events.front().accepted >= 0;
        const int elapsed = event.accepted - events.front().accepted;
        if (timed) row["elapsed_ticks"] = elapsed;
        const bool marker_timed = marker && checkpoints && start_marker > 0 && boundary >= start_marker &&
                                  events.front().accepted >= 0 && predicted.tick >= events.front().accepted;
        if (marker_timed) row["marker_elapsed_ticks"] = boundary - start_marker;
        if (event.score_centiseconds >= 0) row["predicted_score_centiseconds"] = event.score_centiseconds;
        if (score.is_null()) continue;
        const auto seconds = score.at("seconds").at(index - 1).get<double>();
        if (event.score_centiseconds >= 0)
            row["prediction_matches_score"] = event.score_centiseconds / 100.0 == seconds;
        if (timed) row["ticks_match_score"] = elapsed / 100.0 == seconds;
        if (marker_timed) row["markers_match_score"] = (boundary - start_marker) / 100.0 == seconds;
    }
    return comparisons;
}

 std::optional<GhostTiming> measure_ghost(std::span<const CourseGate> gates, RaceCountdown countdown,
                                         const Trajectory& replay, GhostTimingInput input) {
     const auto run = run_timing(gates, countdown, replay, nullptr, input);
     const bool timed_finish = run.timer.phase() == RacePhase::finished && run.timer.elapsed_seconds() > 0;
     const bool require_match = input == GhostTimingInput::full_recording;
     if (!timed_finish && require_match)
         throw std::runtime_error("Ghost did not complete all course gates");
     if (require_match && replay.markers.size() != run.checkpoints + 1)
         throw std::runtime_error("Ghost marker count does not match the course gates");
     if (!valid_replay_markers(replay.markers, replay.points.size()) ||
         (require_match && (replay.markers.size() > replay.points.size() || !std::ranges::is_sorted(replay.markers))))
         throw std::runtime_error("Invalid ghost markers");
     if (!timed_finish) return std::nullopt;
     if (require_match)
        for (unsigned index = 0; index <= run.checkpoints; ++index)
            if (replay.markers[index] != unsigned(run.markers[index].tick))
                throw std::runtime_error("Ghost markers do not match the course gate crossings");

    GhostTiming ghost;
    ghost.checkpoints = run.checkpoints;
    std::ranges::copy(run.timer.results(), ghost.results.begin());
    ghost.release_tick = unsigned(run.release);
    ghost.start_tick = unsigned(run.events.front().accepted);
    ghost.finish_tick = unsigned(run.events.back().accepted);
    return ghost;
}
} // namespace

int GhostTiming::delta_centiseconds(unsigned index, float player_seconds) const {
    return centiseconds(player_seconds) - centiseconds(results.at(index));
}

 GhostTiming ghost_timing(std::span<const CourseGate> gates, RaceCountdown countdown, const Trajectory& replay) {
     return measure_ghost(gates, countdown, replay, GhostTimingInput::full_recording).value();
 }
 
 std::optional<GhostTiming> numbered_ghost_timing(std::span<const CourseGate> gates, RaceCountdown countdown,
                                                 const Trajectory& replay) {
     // G 1007ae8d/1007b514 loads and rewinds configured slots without matching their markers to course gates.
     // G 1007fd30/40 do not post a finish or splits; this is only a native comparison.
     return measure_ghost(gates, countdown, replay, GhostTimingInput::numbered_playback);
 }

json inspect_race_timing(const Installation& game, std::string_view course_config, std::string_view recording) {
    const auto config = resource_key(course_config), file = resource_key(recording);
    const auto directory = course_content_directory(config);
    const auto prefix = directory + "replays/";
    if (!file.starts_with(prefix) || file.find('/', prefix.size()) != file.npos ||
        !file.ends_with(".dat") || file.size() == prefix.size() + 4)
        throw std::runtime_error("Expected a DAT in this course's Replays directory: " + file);
    const auto replay = read_trajectory_data(game.require(file));
    CountdownStats stats;
    const auto gates = read_course_gates(game.require(directory + "object_data.txt"), read_terrain(game, config));
    const auto run = run_timing(gates, read_race_countdown(game), replay, &stats);
    auto estimate = timer_estimate(run, stats);
    auto score = course_mode(config) == CourseMode::Downhill
        ? score_reference(game, directory, std::string_view(file).substr(prefix.size()), replay.rider) : json(nullptr);
    auto comparisons = compare(replay, run, score);
    return {{"config", config}, {"recording", file}, {"sample_hz", 100}, {"samples", replay.points.size()},
            {"basis", "Downhill timing applied to v5 positions as physics samples. Assumes a single-rider "
                      "start and active score entry, not a live race or an official result."},
            {"markers", replay.markers}, {"score_reference", std::move(score)},
            {"timer_estimate", std::move(estimate)},
            {"comparisons", std::move(comparisons)}};
}
} // namespace boarder

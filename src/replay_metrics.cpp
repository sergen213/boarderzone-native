#include "replay_metrics.hpp"
#include "ride_metrics.hpp"
#include "path_report.hpp"
#include "replay_clock.hpp"
#include "surface.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;
constexpr double hz = 100;

double distance(TrackPoint a, TrackPoint b) {
    return std::hypot(double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z);
}

// Compare the launcher's actual normal-speed cursor against independent integer
// deadlines. Never measure path length by connecting only displayed samples.
json check_playback(int last) {
    using namespace std::chrono;
    constexpr std::array jitter{1ns, 9'999'998ns, 1ns, 3'400'000ns, 29'123'456ns, 750'000ns};
    auto schedules = json::array();
    for (int fps : {30, 60, 90, 120, 144, 165, 240, 0}) {
        nanoseconds time{};
        int frame = 0, previous = -1, repeats = 0, skipped = 0;
        for (;;) {
            const int sample = replay_sample(0, last, time, 1.0);
            const int expected = std::min(last, int(time / 10ms));
            if (sample != expected)
                throw std::runtime_error("Replay cursor mismatch at " + std::to_string(fps) +
                    " FPS, frame " + std::to_string(frame) + ": expected sample " +
                    std::to_string(expected) + ", got " + std::to_string(sample));
            if (sample == previous) ++repeats;
            else skipped += sample - previous - 1;
            previous = sample;
            ++frame;
            if (sample == last) break;
            if (fps) time = nanoseconds(1'000'000'000LL * frame / fps);
            else time += jitter[(frame - 1) % jitter.size()];
        }
        schedules.push_back({{"schedule", fps ? std::to_string(fps) : "irregular"}, {"frames", frame},
                             {"repeated_frames", repeats}, {"undisplayed_samples", skipped},
                             {"end_frame_seconds", duration<double>(time).count()}});
    }
    return schedules;
}

struct Stop {
    std::size_t anchor = 0, quiet = 0, end = 0;
    double anchor_distance = 0, end_distance = 0;

    void step(std::size_t i, double gap, double length_before) {
        if (end) return;
        if (gap >= 10 / hz) {
            anchor = i;
            anchor_distance = length_before + gap;
        }
        if (!anchor || gap > 0.5 / hz) {
            quiet = 0;
            return;
        }
        if (!quiet) end_distance = length_before;
        if (++quiet == 25) end = i - quiet;
    }
    json report() const {
        if (!end) return nullptr;
        return {{"from_sample", anchor}, {"to_sample", end}, {"distance", end_distance - anchor_distance},
                {"seconds", (end - anchor) / hz}};
    }
};

struct ChordTurn { double radius, angle; };

ChordTurn chord_turn(auto a, auto b, auto c) {
    const double ux = double(b.x) - a.x, uz = double(b.z) - a.z;
    const double vx = double(c.x) - b.x, vz = double(c.z) - b.z;
    const double ab = std::hypot(ux, uz), bc = std::hypot(vx, vz);
    if (ab < 1 || bc < 1) return {};
    const double cross = std::abs(ux * vz - uz * vx);
    const double turn = std::atan2(cross, ux * vx + uz * vz) * 180 / std::numbers::pi;
    if (turn < 5 || turn > 90) return {};
    // Circumradius in the horizontal plane: abc / (4 * triangle area).
    return {ab * bc * std::hypot(ux + vx, uz + vz) / (2 * cross), turn};
}

struct Arc {
    static constexpr std::size_t span = 50;
    std::size_t near_samples = 0, best_end = 0, windows = 0;
    double radius = 0, angle = 0;

    void sample(const std::vector<TrackPoint>& points, std::size_t i, bool near) {
        near_samples = near ? near_samples + 1 : 0;
        if (near_samples <= span) return;
        const auto [r, turn] = chord_turn(points[i - span], points[i - span / 2], points[i]);
        if (!r) return;
        ++windows;
        if (!best_end || r < radius) {
            best_end = i;
            radius = r;
            angle = turn;
        }
    }
    json report(const std::vector<TrackPoint>& points) const {
        if (!best_end) return nullptr;
        const auto start = best_end - span;
        const auto entry = hz * distance(points[start], points[start + 1]);
        const auto exit = hz * distance(points[best_end - 1], points[best_end]);
        return {{"from_sample", start}, {"to_sample", best_end}, {"radius_xz", radius},
                {"chord_angle_degrees", angle}, {"entry_speed", entry}, {"exit_speed", exit},
                {"speed_loss", entry - exit}};
    }
};

struct Flights {
    bool was_near = false;
    std::size_t first = 0, count = 0, takeoff = 0, landing = 0;
    double peak = 0, highest = 0, landing_speed = 0;

    void sample(std::size_t i, bool near, bool above, double clearance, double speed) {
        if (above) {
            if (was_near) {
                first = i;
                peak = clearance;
            } else if (first) peak = std::max(peak, clearance);
        } else {
            // Both ends must be observed. Missing terrain breaks a candidate.
            if (near && first && i - first >= 12 && peak >= 1.2) {
                ++count;
                if (i - first > landing - takeoff) {
                    takeoff = first;
                    landing = i;
                    highest = peak;
                    landing_speed = speed;
                }
            }
            first = 0;
        }
        was_near = near;
    }
    json longest(const std::vector<TrackPoint>& points) const {
        if (!count) return nullptr;
        const auto a = points[takeoff], b = points[landing];
        return {{"first_above_sample", takeoff}, {"landing_sample", landing},
                {"air_seconds", (landing - takeoff) / hz}, {"peak_clearance", highest},
                {"distance_xz", std::hypot(double(b.x) - a.x, double(b.z) - a.z)},
                {"landing_speed", landing_speed}};
    }
};

json measure(const std::vector<TrackPoint>& points, const HeightField& grid) {
    constexpr std::array thresholds{5, 10, 20, 30, 40, 50};
    std::array<std::size_t, thresholds.size()> reached{};
    std::size_t next = 0, first_step = 0, peak_end = 0, outside = 0;
    double length = 0, peak = 0;
    Stop stop;
    Arc arc;
    Flights flights;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto p = points[i];
        const double step = i ? distance(points[i - 1], p) : 0;
        const double speed = step * hz;
        if (speed > peak) {
            peak = speed;
            peak_end = i;
            if (!first_step) first_step = i;
            while (next < thresholds.size() && speed >= thresholds[next]) reached[next++] = i;
        }
        stop.step(i, step, length);
        length += step;
        const bool inside = p.x >= 0 && p.z >= 0 && p.x <= grid.columns * double(grid.spacing) &&
                            p.z <= grid.rows * double(grid.spacing);
        if (!inside) ++outside;
        const double clearance = inside ? surface_height(grid, p.x, p.z) - p.y : 0;
        if (!std::isfinite(clearance)) throw std::runtime_error("Non-finite terrain height on replay");
        const bool near = inside && clearance >= -0.1 && clearance <= 0.9;
        arc.sample(points, i, near);
        flights.sample(i, near, clearance > 0.9, clearance, speed);
    }
    auto speeds = json::array();
    for (std::size_t j = 0; j < thresholds.size(); ++j) {
        json hit = nullptr;
        if (reached[j]) hit = {{"sample", reached[j]}, {"seconds_from_motion", (reached[j] - first_step + 1) / hz}};
        speeds.push_back({{"speed", thresholds[j]}, {"first_reached", std::move(hit)}});
    }
    const auto seconds = (points.size() - 1) / hz;
    return {{"samples", points.size()}, {"seconds", seconds}, {"distance_3d", length},
            {"mean_speed", length / seconds}, {"peak_speed", peak},
            {"peak_speed_sample", peak_end ? json(peak_end) : json(nullptr)},
            {"motion_start_sample", first_step ? json(first_step - 1) : json(nullptr)},
            {"speed_thresholds", std::move(speeds)}, {"first_stop_estimate", stop.report()},
            {"outside_grid", outside}, {"arc_windows", arc.windows}, {"tightest_arc_estimate", arc.report(points)},
            {"jump_estimates", flights.count}, {"longest_jump_estimate", flights.longest(points)}};
}
} // namespace

void RideMetrics::resume(glm::vec3 position) {
    // Return to track is a discontinuity, not movement or a landing.
    previous_ = position;
    grounded_ = transferred_ = false;
    turning_ = 0;
    airborne_ = {};
    if (!stop_confirmed_) brake_start_ = quiet_ = 0;
    previous_speed_ = 0;
}

void RideMetrics::observe(unsigned tick, glm::vec3 position, float speed, bool grounded, bool steering,
                          bool braking, bool transfer) {
    if (!first_) first_ = tick;
    if (speed > peak_) {
        peak_ = speed;
        peak_tick_ = tick;
        for (unsigned i = 0; i < thresholds.size(); ++i)
            if (!reached_[i] && speed >= thresholds[i]) reached_[i] = tick;
    }
    const auto step = glm::dvec3(position) - glm::dvec3(previous_);
    const double length = std::sqrt(step.x * step.x + step.y * step.y + step.z * step.z);
    if (!stop_confirmed_) {
        if (!braking || !grounded) brake_start_ = quiet_ = 0;
        else {
            if (!brake_start_ && previous_speed_ >= 10) {
                brake_start_ = tick;
                brake_origin_ = distance_;
            }
            if (brake_start_) {
                if (speed > .5f) quiet_ = 0;
                else {
                    if (!quiet_) stop_distance_ = distance_ + length - brake_origin_;
                    if (++quiet_ == 25) stop_confirmed_ = tick;
                }
            }
        }
        previous_speed_ = speed;
    }
    distance_ += length;
    if (grounded && steering) {
        if (turning_ >= span) {
            const auto& start = history_[tick % span];
            const auto& middle = history_[(tick - span / 2) % span];
            const auto turn = chord_turn(start.position, middle.position, position);
            if (turn.radius && (!turn_end_ || turn.radius < radius_)) {
                radius_ = turn.radius;
                turn_end_ = tick;
                entry_speed_ = start.speed;
                exit_speed_ = speed;
            }
        }
        history_[tick % span] = {position, speed};
        ++turning_;
    } else turning_ = 0;
    if (grounded_ && !grounded) {
        launch_ = previous_;
        airborne_.start = tick;
        airborne_.charged = transfer || transferred_;
    } else if (grounded && airborne_.start) {
        ++flights_;
        airborne_.end = tick;
        airborne_.landing_speed = speed;
        airborne_.distance = std::hypot(double(position.x) - launch_.x, double(position.z) - launch_.z);
        const auto duration = tick - airborne_.start;
        if (duration > longest_.end - longest_.start) longest_ = airborne_;
        if (airborne_.charged && duration > jump_.end - jump_.start) jump_ = airborne_;
        airborne_ = {};
    } else if (transfer && airborne_.start) {
        // Takeoff motion can lift the board before the jump impulse transfers.
        airborne_.charged = true;
    }
    transferred_ = transfer;
    previous_ = position;
    grounded_ = grounded;
}

json RideMetrics::report() const {
    auto milestones = json::array();
    for (unsigned i = 0; i < thresholds.size(); ++i) {
        const auto reached = reached_[i];
        milestones.push_back({{"speed", thresholds[i]}, {"seconds_from_release",
            reached ? json((reached - first_ + 1) / hz) : json(nullptr)}});
    }
    const auto flight = [](const Flight& f) -> json {
        if (!f.end) return nullptr;
        return {{"takeoff_tick", f.start}, {"landing_tick", f.end}, {"seconds", (f.end - f.start) / hz},
                {"distance_xz", f.distance}, {"landing_speed", f.landing_speed}, {"jump_transfer", f.charged}};
    };
    json turn = nullptr, stop = nullptr;
    if (turn_end_) turn = {{"start_tick", turn_end_ - span}, {"end_tick", turn_end_}, {"radius_xz", radius_},
                           {"entry_speed", entry_speed_}, {"exit_speed", exit_speed_}, {"speed_loss", entry_speed_ - exit_speed_}};
    if (stop_confirmed_)
        stop = {{"brake_tick", brake_start_}, {"stopped_tick", stop_confirmed_ - 24},
                {"confirmed_tick", stop_confirmed_}, {"distance", stop_distance_}};
    return {{"distance_3d", distance_}, {"speed_thresholds", std::move(milestones)},
            {"peak_speed", peak_}, {"peak_tick", peak_tick_ ? json(peak_tick_) : json(nullptr)},
            {"tightest_carve", std::move(turn)}, {"first_braking_stop", std::move(stop)},
            {"complete_flights", flights_}, {"longest_flight", flight(longest_)}, {"longest_jump", flight(jump_)}};
}

json verify_replay(const Installation& game, std::string_view course_config, std::string_view recording) {
    const auto config = resource_key(course_config), file = resource_key(recording);
    const auto directory = course_content_directory(config);
    const auto prefix = directory + "replays/";
    if (!file.starts_with(prefix) || file.find('/', prefix.size()) != file.npos ||
        !file.ends_with(".dat") || file.size() == prefix.size() + 4)
        throw std::runtime_error("Expected a DAT in this course's Replays directory: " + file);
    const auto replay = read_replay_motion(game.require(file));
    if (replay.points.size() < 2) throw std::runtime_error("Replay has no movement intervals: " + file);
    const auto grid = read_terrain(game, config);
    json report{{"config", config}, {"recording", file}, {"sample_hz", hz},
                {"units", "game units and seconds"}, {"source", "v5 recorded positions, not simulation or inputs"}};
    report["movement"] = measure(replay.points, grid);
    // Count complete loss/recovery intervals only: a countdown may already
    // have no contact, and a truncated run may never regain contact.
    std::size_t gaps = 0, longest = 0, gap_start = 0;
    for (std::size_t i = 1; i < replay.no_contact.size(); ++i) {
        if (replay.no_contact[i] && !replay.no_contact[i - 1]) gap_start = i;
        if (!replay.no_contact[i] && gap_start) {
            ++gaps;
            longest = std::max(longest, i - gap_start);
            gap_start = 0;
        }
    }
    report["recorded_contact"] = {{"no_contact_samples", std::count(replay.no_contact.begin(), replay.no_contact.end(), 1)},
                                  {"complete_gaps", gaps}, {"longest_complete_gap_seconds", longest / hz}};
    report["markers"] = replay.markers;
    if (replay.markers.size() == 3) {
        const auto start = replay.markers.front();
        const auto estimate = [start](std::uint32_t boundary) -> json {
            // An untouched slot or a crossing before the recorded start
            // belongs in the raw table, not an elapsed-time estimate.
            return start != 0 && boundary >= start ? json((boundary - start) / hz) : json(nullptr);
        };
        report["marker_estimate"] = {{"first_split_seconds", estimate(replay.markers[1])},
                                     {"finish_seconds", estimate(replay.markers[2])}};
    }
    report["course_estimate"] = measure_replay_gates(game.require(directory + "object_data.txt"), grid, replay);
    report["cursor_checks"] = check_playback(static_cast<int>(replay.points.size() - 1));
    return report;
}
} // namespace boarder

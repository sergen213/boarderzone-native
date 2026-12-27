#include "path_report.hpp"
#include "ride_surface.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace boarder {
std::vector<CourseGate> read_course_gates(const fs::path& file, const HeightField& grid) {
    std::vector<CourseGate> gates;
    for (const auto& object : read_settings(file)) {
        const auto stage = std::ranges::find_if(course_gate_names, [&](std::string_view name) {
            return std::ranges::equal(name, object.name, [](char lower, char letter) {
                return lower == (letter >= 'A' && letter <= 'Z' ? letter + ('a' - 'A') : letter);
            });
        });
        if (stage == course_gate_names.end()) continue;
        if (gates.size() == 128) throw std::runtime_error("Too many course gates: " + file.string());
        const auto& fields = object.children;
        auto center = vector3(fields, "loc");
        center.y = float(ride_surface_height(grid, center.x, center.z));
        center += vector3(fields, "offset", glm::vec3(0));
        const auto orientation = placement_basis(fields);
        const auto scale = number(fields, "uniform_scale", 1);
        if (scale <= 0 || !std::isfinite(center.y)) throw std::runtime_error("Invalid gate placement: " + object.name);
        gates.push_back({std::size_t(stage - course_gate_names.begin()), center,
                         orientation[0], orientation[1], orientation[2], scale});
    }
    return gates;
}

namespace {
using nlohmann::json;
// Supreme_Game.dll 100534a0 constructs a local XY quad. See docs/path-validation.md.
constexpr double half_extent = 30;

struct Range {
    double minimum = std::numeric_limits<double>::infinity(), maximum = -std::numeric_limits<double>::infinity();
    void add(double value) {
        minimum = std::min(minimum, value);
        maximum = std::max(maximum, value);
    }
    json values() const {
        if (minimum > maximum) return nullptr;
        return {minimum, maximum};
    }
};

json measure_path(const Trajectory& path, const HeightField& grid) {
    const bool replay = path.tags.empty();
    Range terrain, clearance, x, z;
    std::size_t outside = 0, stationary = 0, longest = 0, gap_end = 0;
    double length = 0, largest = 0;
    for (std::size_t index = 0; index < path.points.size(); ++index) {
        const auto point = path.points[index];
        x.add(point.x);
        z.add(point.z);
        if (point.x < 0 || point.z < 0 || point.x > grid.columns * double(grid.spacing) ||
            point.z > grid.rows * double(grid.spacing)) {
            ++outside;
        } else {
            const auto y = surface_height(grid, point.x, point.z);
            if (!std::isfinite(y)) throw std::runtime_error("Non-finite terrain height on path");
            terrain.add(y);
            if (replay) clearance.add(y - point.y); // +Y down
        }
        if (!index) continue;
        const auto previous = path.points[index - 1];
        const double dx = double(point.x) - previous.x, dz = double(point.z) - previous.z;
        const auto gap = replay ? std::hypot(dx, double(point.y) - previous.y, dz) : std::hypot(dx, dz);
        length += gap;
        stationary = gap == 0 ? stationary + 1 : 0;
        longest = std::max(longest, stationary);
        if (gap > largest) {
            largest = gap;
            gap_end = index;
        }
    }
    json result{{"kind", replay ? "replay" : "ai"}, {"samples", path.points.size()},
                {"x_range", x.values()}, {"z_range", z.values()}, {"outside_grid", outside},
                {"terrain_y_range", terrain.values()}, {"length", length}, {"largest_gap", largest},
                {"longest_stationary_intervals", longest}};
    if (gap_end) result["largest_gap_end"] = gap_end;
    if (replay) {
        result["markers"] = path.markers;
        result["clearance_range"] = clearance.values();
        const auto intervals = path.points.size() - 1;
        result["seconds"] = intervals / 100.0;
        if (intervals) {
            result["peak_speed"] = largest * 100;
            result["mean_speed"] = length * 100 / intervals;
        }
    } else {
        result["tag_counts"] = path.path_tags;
    }
    return result;
}

struct Crossing {
    std::size_t gate, end;
    double index, lateral, vertical;
};
struct Stage {
    unsigned placements = 0, comparable = 0, forward = 0, backward = 0;
    Crossing closest{}, first_inside{};
    double endpoint_distance = std::numeric_limits<double>::infinity();
};

Stage measure_stage(const Trajectory& path, const std::vector<CourseGate>& gates, std::size_t which,
                    double after_index) {
    const bool replay = path.tags.empty();
    Stage stage;
    for (std::size_t id = 0; id < gates.size(); ++id) {
        const auto& gate = gates[id];
        if (gate.stage != which) continue;
        ++stage.placements;
        const auto last = path.points.back();
        stage.endpoint_distance = std::min(stage.endpoint_distance, std::hypot(last.x - gate.center.x, last.z - gate.center.z));
        // A tilted quad cannot be evaluated from a horizontal waypoint alone.
        if (!replay && (gate.normal.y != 0 || gate.across.y != 0)) continue;
        ++stage.comparable;
        auto relative = [&](TrackPoint p) {
            return glm::dvec3(p.x, replay ? p.y : gate.center.y, p.z) - gate.center;
        };
        auto previous = relative(path.points.front());
        double before = glm::dot(previous, gate.normal);
        for (std::size_t i = 1; i < path.points.size(); ++i) {
            const auto current = relative(path.points[i]);
            const double after = glm::dot(current, gate.normal);
            // Half-open segments: arrival on the plane counts once, not every stationary sample.
            if (before < 0 && after >= 0) {
                const double fraction = -before / (after - before);
                const auto contact = previous + fraction * (current - previous);
                const Crossing hit{id, i, i - 1 + fraction, glm::dot(contact, gate.across),
                                   glm::dot(contact, gate.vertical)};
                if (!stage.forward || std::abs(hit.lateral) < std::abs(stage.closest.lateral))
                    stage.closest = hit;
                if (replay && hit.index > after_index && std::abs(hit.lateral) <= half_extent &&
                    std::abs(hit.vertical) <= half_extent &&
                    (!stage.first_inside.end || hit.index < stage.first_inside.index))
                    stage.first_inside = hit;
                ++stage.forward;
            } else if (before > 0 && after <= 0) {
                ++stage.backward;
            }
            previous = current;
            before = after;
        }
    }
    return stage;
}

void compare_gates(json& result, const Trajectory& path, const std::vector<CourseGate>& gates) {
    const bool replay = path.tags.empty();
    json comparisons = json::object();
    double previous = -1;
    unsigned observed = 0;
    bool ordered = true;
    for (std::size_t i = 0; i < course_gate_names.size(); ++i) {
        const auto stage = measure_stage(path, gates, i, -1);
        if (!stage.placements) continue;
        auto& report = comparisons[std::string(course_gate_names[i])];
        report = {{"placements", stage.placements}, {"comparable", stage.comparable},
                  {"forward_planes", stage.forward}, {"backward_planes", stage.backward},
                  {"end_to_nearest_center_xz", stage.endpoint_distance}};
        if (!stage.forward) continue;
        const auto& hit = stage.closest;
        ordered &= hit.index > previous;
        previous = hit.index;
        ++observed;
        auto& crossing = report["closest_forward"];
        crossing = {{"gate", hit.gate}, {"index", hit.index}, {"local_x", hit.lateral}};
        const bool within = std::abs(hit.lateral) <= half_extent;
        if (replay) {
            crossing["local_y"] = hit.vertical;
            crossing["inside_local_quad"] = within && std::abs(hit.vertical) <= half_extent;
            if (!path.markers.empty()) {
                const auto marker = *std::ranges::min_element(path.markers, {}, [&](auto sample) {
                    return std::abs(sample - hit.index);
                });
                crossing["nearest_marker"] = marker;
                crossing["marker_minus_index"] = marker - hit.index;
            }
        } else {
            crossing["inside_local_width"] = within;
            crossing["segment_tags"] = {path.tags[hit.end - 1], path.tags[hit.end]};
        }
    }
    result["stages"] = std::move(comparisons);
    if (observed >= 2) result["observed_planes_in_order"] = ordered;
}
} // namespace

nlohmann::json measure_replay_gates(const fs::path& objects, const HeightField& grid, const Trajectory& replay) {
    const auto gates = read_course_gates(objects, grid);
    json crossings = json::object();
    json duration = nullptr;
    double start = -1, previous = -1;
    bool missing = false;
    for (std::size_t i = 0; i < course_gate_names.size(); ++i) {
        const auto stage = measure_stage(replay, gates, i, previous);
        if (!stage.placements) continue;
        auto& crossing = crossings[std::string(course_gate_names[i])];
        const auto& hit = stage.first_inside;
        if (!hit.end) {
            missing = true;
            continue;
        }
        previous = hit.index;
        crossing = {{"sample", hit.index}, {"seconds", hit.index / 100}, {"gate", hit.gate}};
        if (i == 0) start = hit.index;
        if (start >= 0) {
            const auto elapsed = (hit.index - start) / 100;
            crossing["since_start_seconds"] = elapsed;
            if (i == course_gate_names.size() - 1 && !missing) duration = elapsed;
        }
    }
    return {{"ordered_crossings", std::move(crossings)}, {"start_to_finish_seconds", duration}};
}

nlohmann::json inspect_course_paths(const Installation& game, std::string_view course_config) {
    const auto config = resource_key(course_config);
    const auto directory = course_content_directory(config);
    const auto grid = read_terrain(game, config);
    const auto gates = read_course_gates(game.require(directory + "object_data.txt"), grid);
    auto placements = json::array();
    for (const auto& gate : gates) {
        placements.push_back({{"stage", course_gate_names[gate.stage]}, {"center", {gate.center.x, gate.center.y, gate.center.z}},
                              {"normal", {gate.normal.x, gate.normal.y, gate.normal.z}}, {"uniform_scale", gate.scale}});
    }
    auto paths = json::array();
    std::size_t samples = 0;
    for (const auto folder : {"ai_paths/", "replays/"}) {
        const auto prefix = directory + folder;
        const bool replay = std::string_view(folder) == "replays/";
        auto file = game.files().lower_bound(prefix);
        for (; file != game.files().end() && file->first.starts_with(prefix); ++file) {
            const auto& name = file->first;
            if (!name.ends_with(".dat") || name.find('/', prefix.size()) != name.npos) continue;
            if (paths.size() == 1024) throw std::runtime_error("Too many course paths: " + config);
            const auto path = replay ? read_trajectory_data(file->second) : read_ai_path(file->second);
            if (replay && !path.tags.empty())
                throw std::runtime_error("Trajectory in wrong course directory: " + name);
            samples += path.points.size();
            if (samples > 4'000'000 || samples * gates.size() > 64'000'000)
                throw std::runtime_error("Course path inspection limit exceeded: " + config);
            auto report = measure_path(path, grid);
            report["file"] = name;
            compare_gates(report, path, gates);
            paths.push_back(std::move(report));
        }
    }
    json report{{"config", config}, {"grid_extent_xz", {grid.columns * double(grid.spacing), grid.rows * double(grid.spacing)}}};
    report["gates"] = std::move(placements);
    report["paths"] = std::move(paths);
    return report;
}
} // namespace boarder

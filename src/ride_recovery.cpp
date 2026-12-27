#include "ride_recovery.hpp"
#include "scenery_detail.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace boarder {
RecoveryPath::RecoveryPath(std::vector<glm::vec3> points, float scale) : spline_(std::move(points)) {
    // G 10054383 skips sampling when count - 1 <= 0. A single editor
    // point keeps the empty bounds and cannot win a recovery search.
    left_ = near_ = std::numeric_limits<float>::max();
    right_ = far_ = -left_;
    const float end = spline_.end();
    if (end == 0) return;

    // Sample the curve itself, not the control polygon. Only horizontal
    // bounds participate in the subsequent candidate search.
    const float margin = scale * .5f;
    float u = 0;
    for (;;) {
        const auto p = spline_.sample(u);
        left_ = std::min(left_, p.x - margin);
        right_ = std::max(right_, p.x + margin);
        near_ = std::min(near_, p.z - margin);
        far_ = std::max(far_, p.z + margin);
        const double next = double(u) + .01f;
        if (next >= end) break;
        if (float(next) == u) throw std::runtime_error("Safety spline exceeds float sampling range");
        u = float(next);
    }
}

bool RecoveryPath::contains(glm::vec3 p) const {
    return p.x >= left_ && p.z >= near_ && p.x < right_ && p.z < far_;
}

std::vector<RecoveryPath> read_recovery_paths(const Installation& game, std::string_view course) {
    const auto named = [](const Setting& object, std::string_view lowercase) {
        return std::ranges::equal(object.name, lowercase, [](char c, char lower) {
            return (c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) == lower;
        });
    };
    // Each class block runs its own initializer (US 100d8b73/100d8e1f).
    // G 10054630 replaces the shared margin; only editor indices append.
    float scale = 0;
    for (const auto& object : read_settings(game.require("Data/General/Object_Classes.txt"))) {
        if (!named(object, "safety_spline_class")) continue;
        if (!object.value.empty()) throw std::runtime_error("Expected a scene block: " + object.name);
        scale = std::trunc(number(object.children, "scale", 0));
    }
    const auto file = course_content_directory(resource_key(course)) + "object_data.txt";
    const auto offset = object_location_offset(game);
    std::vector<RecoveryPath> paths;
    for (const auto& object : read_settings(game.require(file))) {
        if (!named(object, "fence")) continue;
        const auto& fields = object.children;
        if (number(fields, "safety_spline", 0) == 0 || !find_setting(fields, "control_points")) continue;
        auto points = vector3_array(fields, "control_points");
        // US 100e41da / EU 100e413a: translate the individual knots
        // before sampling bounds or projecting the rider. The separate
        // visible-panel location_offset is not part of the safety path.
        if (offset.x != 0 || offset.z != 0) {
            for (auto& point : points) {
                point.x += offset.x;
                point.z += offset.z;
            }
        }
        if (!points.empty()) paths.emplace_back(std::move(points), scale);
    }
    return paths;
}

// G 10084606 seeds manual return with the authored position and world down.
// Automatic recovery cannot use that marker until a path lookup succeeds.
RideRecovery::RideRecovery(RideSpawn start) : marker_{start.position, {0, 1, 0}} {}

void RideRecovery::observe(std::span<const RecoveryPath> paths, glm::vec3 position) {
    // G 10053e30 / 10053f30: refresh every tenth update, reconsider all
    // paths every fiftieth, starting with a full search on update zero.
    const unsigned tick = phase_;
    phase_ = (phase_ + 1) % 50;
    if (tick % 10 != 0) return;
    if (tick == 0) path_.reset();
    GroundSpline::Projection selected{};
    if (path_) {
        selected = paths[*path_].spline_.closest(position);
    } else {
        float best = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (!paths[i].contains(position)) continue;
            const auto candidate = paths[i].spline_.closest(position);
            if (candidate.distance_squared < best) {
                path_ = i;
                best = float(candidate.distance_squared);
                selected = candidate;
            }
        }
        // +25 (last lookup) can clear without clearing +24 (ever valid).
        if (!path_) return;
    }
    marker_ = {selected.position, paths[*path_].spline_.tangent(selected.parameter)};
    has_marker_ = true;
}

void RideRecovery::queue(RecoveryCause cause) {
    if (pending_) throw std::logic_error("Unconsumed rider recovery request");
    pending_ = cause;
}

bool RideRecovery::apply(DownhillState& ride, const HeightField& terrain, RideStartTuning tuning, bool reversed) {
    if (!pending_) return false;
    if (reversed) tuning.speed = -tuning.speed;
    // G 10085170 uses the latest published physics transform (+3b4/+3cc)
    // without negating its already rider-relative heading. G 10085300 uses
    // the marker unconditionally. Its Y is replaced by start_body in either
    // case; authored spline elevations are never physics inputs.
    const bool local = *pending_ == RecoveryCause::fall && !has_marker_;
    const auto start = local ? reset_body(terrain, {ride.body.position, ride.body.rotation}, tuning)
                             : start_body(terrain, {marker_.position, reversed ? -marker_.direction : marker_.direction}, tuning);
    ride = start_downhill(terrain, start);
    pending_.reset();
    return true;
}
} // namespace boarder

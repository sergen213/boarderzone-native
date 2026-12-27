#include "board_contact.hpp"
#include "ride_forces.hpp"
#include "trajectory.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
constexpr float upper_probe_height = -.6f; // G 10097c44 and 10097c83

// G 100984ca and 1009c047 add the two trailing squares first. Reversing
// this order can change the strict attachment and sphere comparisons.
double squared_length_zyx(const glm::dvec3& v) {
    return v.z * v.z + v.y * v.y + v.x * v.x;
}

// G 1009bc70 / HTL 100021d0. The probes all have local X = 0. Round only
// after the translation, not between the matrix product and the addition.
glm::vec3 world_point(glm::vec3 position, const RideBasis& rotation, float y, float z) {
    for (int axis = 0; axis < 3; ++axis)
        position[axis] = float(double(rotation[3 * axis + 1]) * y + double(rotation[3 * axis + 2]) * z + position[axis]);
    return position;
}

glm::vec3 offset_point(glm::vec3 position, glm::vec3 normal, float distance) {
    return glm::vec3(glm::dvec3(position) + glm::dvec3(normal) * double(distance));
}

// G 1009c3e0. Each iteration reprojects from the original point, with the
// original vertical penetration. Only the normal changes, not the height.
ProbeContact terrain_probe(const HeightField& terrain, glm::vec3 position, const SurfacePoint& surface) {
    // G 1009c487 spills the clearance but tests the live difference.
    const double gap = surface.height - position.y;
    const float clearance = float(gap);
    ProbeContact result{position, position, glm::vec3(surface.normal), clearance, 0, ContactSource::none, false};
    if (gap > 0) return result;
    result.source = ContactSource::terrain;
    result.depth = clearance * result.normal.y;
    for (int step = 0; step < 5; ++step) {
        const auto previous = result.normal;
        const auto projected = offset_point(position, previous, result.depth);
        result.normal = ride_surface_normal(terrain, projected.x, projected.z);
        result.depth = clearance * result.normal.y;
        // G 1009c55e: combine the horizontal components before adding Y.
        const double alignment = double(previous.z) * result.normal.z + double(previous.x) * result.normal.x +
                                 double(previous.y) * result.normal.y;
        if (alignment >= .95f) break;
    }
    return result;
}

// G 1009c250 chooses the deeper candidate (scenery on a tie). It clears the
// no-contact flag even for a separating point that needs no correction.
void correct_probe(ProbeContact& probe, glm::vec3 velocity) {
    probe.depth = std::clamp(probe.depth, 0.f, .2f);
    float distance;
    if (probe.depth > .1f) {
        distance = probe.depth - .1f;
    } else {
        const double speed = double(probe.normal.z) * velocity.z + double(probe.normal.y) * velocity.y +
                             double(probe.normal.x) * velocity.x;
        if (speed > 0) return;
        // G 10098793, 1009c391: 10 times depth, over the 0.01 s physics step.
        distance = float(-float(speed) * (10.0 * probe.depth * .01f));
    }
    probe.corrected_position = offset_point(probe.position, probe.normal, distance);
    probe.corrected = true;
}
} // namespace

BoardProbeHeights board_probe_heights(const RideBody& body, glm::vec3 board_position,
                                      const RideBasis& board_rotation, const BoardProbeHeights* previous) {
    // G 10098483–100986ed. The fallback +3b4 is the previous published body position.
    const glm::dvec3 origin(board_position);
    if (squared_length_zyx(origin) < std::numeric_limits<float>::epsilon()) board_position = body.position;
    BoardProbeHeights heights;
    for (std::size_t i = 0; i < heights.size(); ++i) {
        const auto point = world_point(board_position, board_rotation, .1f, board_probe_offsets[i]);
        const auto relative = point - body.position;
        // HTL 10005951–10005968 sums X and Z first for the local Y row.
        const float y = float(double(relative.x) * body.rotation[1] + double(relative.z) * body.rotation[7] +
                              double(relative.y) * body.rotation[4]);
        heights[i] = previous ? float(.25 * y + .75 * (*previous)[i]) : y;
    }
    return heights;
}

bool overlaps_board_query(glm::vec3 position, glm::vec3 object_center, float object_radius) {
    // G 10099d55 supplies 1.3 to the strict sphere overlap at G 1009c01f.
    const auto delta = glm::dvec3(object_center) - glm::dvec3(position);
    const double reach = double(1.3f) + object_radius;
    return squared_length_zyx(delta) < reach * reach;
}

BoardContact evaluate_board_contact(const HeightField& terrain, const RideBody& body,
                                    const BoardProbeHeights& heights, glm::vec3 velocity,
                                    const std::array<SceneryContact, 4>& scenery) {
    BoardContact result;
    for (const auto i : {1, 0, 2, 3}) {
        const auto position = i == 3 ? world_point(body.position, body.rotation, upper_probe_height, 0)
                                     : world_point(body.position, body.rotation, heights[i], board_probe_offsets[i]);
        auto& probe = result.probes[i];
        probe = terrain_probe(terrain, position, ride_surface_point(terrain, position.x, position.z));
        result.maximum_clearance = std::max(result.maximum_clearance, std::min(probe.terrain_clearance, 1.f));
        // G 1009c5a0: absent hits have a large sentinel and no valid normal.
        if (scenery[i].depth <= std::numeric_limits<float>::max() / 2) {
            result.scenery_contact = true;
            if (probe.source == ContactSource::none || scenery[i].depth >= probe.depth) {
                probe.source = ContactSource::scenery;
                // G 1009c5e8..1009c62d: spill the squared length, not
                // the inverse root, before scaling all three components.
                const glm::dvec3 normal(scenery[i].normal);
                const float squared = float(squared_length_zyx(normal));
                probe.normal = glm::vec3(normal * ride_inverse_root(squared));
                probe.depth = scenery[i].depth;
            }
        }
        if (probe.source == ContactSource::none) continue;
        result.no_contact = false;
        correct_probe(probe, velocity);
    }
    return result;
}

nlohmann::json inspect_board_contact(const Installation& game, std::string_view course_config,
                                     std::string_view dat, std::size_t sample) {
    const auto path = resource_key(dat);
    const auto recording = read_trajectory_data(game.require(path), true);
    if (recording.orientations.empty()) throw std::runtime_error("Board contact requires a v5 replay, not an AI path");
    if (sample >= recording.points.size()) throw std::runtime_error("Sample outside this recording");
    const auto config = resource_key(course_config);
    const RideSurface surface(game, config);
    const auto& point = recording.points[sample];
    const glm::vec3 origin(point.x, point.y, point.z);
    // G 1008d986 copies +3cc/+3b4 into the v5 record, after physics has
    // published the body. Only the fourth probe has a constant local offset.
    const auto upper = offset_point(origin, recording.orientations[sample][1], upper_probe_height);
    const auto describe = [&](glm::vec3 position) -> nlohmann::json {
        const auto ground = surface.sample(position.x, position.z);
        const auto probe = terrain_probe(surface.terrain(), position, ground);
        return {{"position", {position.x, position.y, position.z}}, {"height", ground.height},
                {"terrain_clearance", probe.terrain_clearance}, {"terrain_contact", probe.source == ContactSource::terrain},
                {"normal", {probe.normal.x, probe.normal.y, probe.normal.z}}, {"projected_depth", probe.depth},
                {"packed_word", ground.packed_word()}};
    };
    return {{"config", config}, {"recording", path}, {"sample", sample},
            {"recorded_no_contact", recording.no_contact[sample] != 0},
            {"body_origin", describe(origin)}, {"upper_probe", describe(upper)},
            {"source", "Recorded four-probe flag includes scenery. Terrain tests use the post-update pose; "
                       "v5 does not store the three dynamic board offsets or scenery hits."}};
}
} // namespace boarder

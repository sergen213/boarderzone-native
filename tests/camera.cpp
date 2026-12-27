#include "course_view.hpp"
#include "follow_camera.hpp"
#include "world_config.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void check_camera() {
    using namespace boarder;
    ViewOptions options;
    const auto original = projection(800, 600, options.vertical_fov, options.far_clip());
    const auto corner = original * glm::vec4(1, .75f, -1, 1);
    require(std::abs(corner.x - corner.w) < 1e-6f && std::abs(corner.y - corner.w) < 1e-6f,
            "Original view-plane corner is not at the 4:3 viewport edge");
    const auto inside = [](const glm::mat4& matrix, float depth) {
        const auto clip = matrix * glm::vec4(0, 0, -depth, 1);
        return std::abs(clip.z) <= clip.w;
    };
    require(!inside(original, .099f) && inside(original, .101f) &&
            inside(original, 319) && !inside(original, 321), "Original geometric clip range");
    // At this power-of-two boundary, rounding near + far and far - near
    // to float before division moves the depth edge by over half an ulp.
    const auto extended = projection(800, 600, options.vertical_fov, 1024);
    const double far_depth = -double(extended[2][2]) + double(extended[3][2]) / 1024;
    require(std::abs(far_depth - 1) <= std::numeric_limits<float>::epsilon() / 2,
            "Premature rounding shifted the far clipping plane");
    for (float far_clip : {original_near_clip, .05f, std::numeric_limits<float>::infinity()}) {
        try { (void)projection(800, 600, options.vertical_fov, far_clip); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Accepted a degenerate, reversed or nonfinite scene clip interval");
    }
    options.quality.visibility_width = 1200;
    require(inside(projection(800, 600, options.vertical_fov, options.far_clip()), 600),
            "Extended scenery was clipped at the original range");
    const auto baseline = projection(800, 600, 60);
    for (const auto& [width, height] : std::array<std::array<int, 2>, 9>{{
             {800,600}, {1280,1024}, {1920,1080}, {1920,1200}, {2520,1080}, {3840,1080},
             {577,791}, {3840,2160}, {1280,800}}}) {
        const auto standard = projection(width, height, original_vertical_fov);
        const auto edge = standard * glm::vec4(.75f * width / height, .75f, -1, 1);
        require(std::abs(edge.x - 1) < 1e-6f && std::abs(edge.y - 1) < 1e-6f, "Aspect correction cropped or stretched the original plane");
        const auto matrix = projection(width, height, 60);
        require(std::abs(matrix[1][1] - baseline[1][1]) < 1e-5, "Vertical FOV changed");
        require(std::abs(matrix[0][0] * width - matrix[1][1] * height) < 0.001f, "Non-square projected pixels");
    }
    const HeightField grid{4,4,1,std::vector<float>(16,12)};
    const FollowCamera camera{{0,0,-3},{0,0,10},1};
    std::array<TrackPoint, 3> points{{{1, 12, 0}, {1, 12, 2}, {1, 12, 4}}};
    const auto pose = follow_recording(points, 1.5, grid, camera);
    require(std::abs(pose.eye.z) < 1e-5 && pose.eye.y == 11 && pose.forward.z > 0.9f,
            "Recording interpolation or ground clearance failed");
    const auto stopped = follow_recording(std::span(points).first(1), 0, grid, camera);
    require(std::isfinite(stopped.forward.z) && stopped.forward.z > 0, "No view at stationary start");
    HeightField crest{8, 16, 1, std::vector<float>(128, 12)};
    // Control row 5 is centered on z=6; the cubic surface there is y=6.
    for (int column = 0; column < 8; ++column) crest.heights[8 * 5 + column] = 3;
    std::array<TrackPoint, 3> across{{{3, 10, 1}, {3, 10, 6}, {3, 10, 11}}};
    const FollowCamera steady{{0,0,-5}, {0,0,5}, 1, true};
    const auto raised = follow_recording(across, 1, crest, steady);
    require(raised.eye.y <= 5.01f && raised.forward.z > .99f, "Chase line intersects ridge");
    const glm::vec3 rider(3, 10, 11);
    const auto framed = frame_rider({3,10,1}, rider, crest, baseline);
    require((framed.eye.y + rider.y) * .5f < 6 && framed.roll == 0, "Live sightline crosses crest");
    require(glm::distance(framed.forward, glm::normalize(rider - framed.eye)) < 1e-5f, "Lift moved the rider off center");
    for (const auto& lens : {projection(512, 1024, 40), projection(1920, 540, 60)}) {
        const auto fitted = frame_rider(rider, rider, grid, lens);
        const float distance = glm::length(rider - fitted.eye);
        const float projected_radius = 1.3f * std::max(lens[0][0], lens[1][1]) /
                                       std::sqrt(distance * distance - 1.3f * 1.3f);
        require(std::abs(projected_radius - 1.f) < 1e-5f, "Close camera cropped the rider envelope");
    }
    const auto clear = follow_recording(across, 1, grid, steady);
    require(clear.eye.y == 10, "Clear sightline incorrectly lifted");
    across[1].y = 8;
    const auto filtered = follow_recording(across, 1, grid, steady);
    require(filtered.eye.y > 8 && filtered.eye.y < 10, "One-tick spike not filtered");
    require(follow_recording(across, 1, grid, steady).eye == filtered.eye, "Seek changed smoothed camera");
    const Settings settings{{"scale", " +1.25e+1 ", {}}, {"loc", "{ +.5, -2, +3E-1 }", {}},
                            {"Control_Points", "{ {1, -2, 3},\n {4,5,+6} }", {}}, {"quat", "{+0,{0,+1,0}}", {}}};
    require(number(settings, "scale") == 12.5f, "Signed scalar or exponent misread");
    require(vector3(settings, "loc") == glm::vec3(.5f, -2, .3f), "Signed vector components misread");
    const auto controls = vector3_array(settings, "control_points");
    require(controls.size() == 2 && controls.front().y == -2 && controls.back().z == 6, "Incorrect control points");
    require((rotation(settings) * glm::vec3(1,0,0)).x == -1, "Quaternion order error");
    const auto placed = placement_basis({{"quat", "{+0.6,{0,+0.799999,0}}", {}}});
    require(placed[0].x == float(1 - 2. * .799999f * .799999f) && placed[2].x == float(2. * .6f * .799999f),
            "Placed mesh quaternion was renormalized");
    for (const auto* invalid : {"+", "++1", "+-1", "-+1", "--1", "+ 1", "+ -1", "+1e++2", "+1e-",
                                "+nan", "+inf", "+1e999", "+1x", "+1 2"}) {
        try { (void)number(Setting{"scale", invalid, {}}); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error(std::string("Accepted invalid scalar: ") + invalid);
    }
    try { (void)vector3(settings, "control_points"); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Array accepted as a scalar triple");
}
} // namespace
int main() {
    try { check_camera(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

#include "course_view.hpp"
#include "follow_camera.hpp"
#include "world_config.hpp"

#include <algorithm>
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

    HeightField raised_knot{4, 4, 1, std::vector<float>(16, 1024)};
    std::fill_n(raised_knot.heights.begin() + 4, 4, 1024.f + 0x1p-13f);
    const TrackPoint at_knot{2, 1025, 2};
    const FollowCamera close_to_ground{{0,0,0}, {0,0,1}, .00005f};
    require(follow_recording({&at_knot, 1}, 0, raised_knot, close_to_ground).eye.y == 1024.f,
            "Premature rounding put the camera below its ground clearance");

    const std::array<TrackPoint, 3> sideways{{{0, 8, 2}, {1, 8, 2}, {2, 8, 2}}};
    for (const bool smooth : {false, true}) {
        auto fallback = camera;
        fallback.smooth = smooth;
        const auto first = follow_recording(sideways, 0, grid, fallback);
        const auto last = follow_recording(sideways, 2, grid, fallback);
        require(first.forward.x > .99f && last.forward.x > .99f &&
                follow_recording(sideways, -1000, grid, fallback).eye == first.eye &&
                follow_recording(sideways, 1000, grid, fallback).eye == last.eye,
                "An out-of-range seek recomputed the heading beyond the endpoints");
    }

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

    std::array<TrackPoint, 162> recovered;
    // Stop before recovery, then leave in a different direction. Even the
    // expanded heading window must not mistake the recovery jump for travel.
    for (int i = 0; i < 81; ++i) recovered[i] = {3, 10, 1 + std::min(i, 60) * .25f};
    for (int i = 0; i < 81; ++i) recovered[81 + i] = {53 + std::max(0, i - 20) * .25f, 10, 26};
    const auto before_cut = std::span(recovered).first(81);
    const auto after_cut = std::span(recovered).subspan(81);
    require(smooth_chase_sample(recovered, 80.5) == 80 && smooth_chase_sample(recovered, 81) == 81 &&
            smooth_chase_sample(recovered, 79.5) == 79.5 && smooth_chase_sample(recovered, 81.5) == 81.5,
            "Rider blend crossed a recovery cut or held during ordinary motion");
    require(smooth_chase_sample(recovered, 81 - 0x1p-17) == 81 &&
            smooth_chase_sample(recovered, 81 - 0x1p-15) == 80,
            "Recovery cut used different tick boundaries for the smooth camera and the rider");
    for (const double at : {80.0, 81.0, 87.0, 74.0, 80.5, 93.0, 68.0}) {
        const auto actual = follow_recording(recovered, at, grid, steady);
        const auto local = at < 81 ? follow_recording(before_cut, std::min(at, 80.0), grid, steady)
                                   : follow_recording(after_cut, at - 81, grid, steady);
        require(glm::distance(actual.eye, local.eye) < 1e-5f &&
                glm::distance(actual.forward, local.forward) < 1e-5f,
                "Smoothed camera used the far side of a recording cut");
    }

    std::array<TrackPoint, 2> threshold{{{0, 0, 0}, {1, 0, 0}}};
    require(smooth_chase_sample(threshold, .5) == .5, "An exact 100 m/s step became a cut");
    threshold.back().x = std::nextafter(1.f, 2.f);
    require(smooth_chase_sample(threshold, .5) == 0, "A jump above 100 m/s with no neighbors was blended");

    std::array<TrackPoint, 4> isolated{{{-.5f, 0, 0}, {0, 0, 0}, {5, 0, 0}, {5.5f, 0, 0}}};
    const std::span intervals(isolated);
    require(smooth_chase_sample(intervals.first(3), 1.5) == 1 &&
            smooth_chase_sample(intervals.last(3), .5) == 0 &&
            smooth_chase_sample(intervals, 1.5) == 1,
            "An isolated cut used a missing neighbor or ignored an available one");
    isolated.front().x = -1;
    require(smooth_chase_sample(isolated, 1.5) == 1.5, "A fivefold jump ignored the exact previous-step limit");
    isolated.front().x = -.5f;
    isolated.back().x = 4;
    require(smooth_chase_sample(isolated, 1.5) == 1.5, "A fivefold jump broke interpolation through a fast turn");

    HeightField narrow_ridge{8, 34, 1, std::vector<float>(8 * 34, 12)};
    // The crest at z=17 falls exactly between the old 16 probes on a
    // 32-unit sightline. The adjacent old probes at z=16 and z=18 are clear.
    for (int x = 0; x < 8; ++x) narrow_ridge.heights[8 * 16 + x] = 3;
    const std::array<TrackPoint, 3> near_ridge{{{3, 9, 11}, {3, 9, 16}, {3, 9, 21}}};
    const FollowCamera distant{{0, 0, -16}, {0, 0, 16}, 1, true};
    const auto over_ridge = follow_recording(near_ridge, 1, narrow_ridge, distant);
    require(over_ridge.eye.y <= 5.01f && over_ridge.forward.z > .99f, "Long recorded sightline missed a crest");
    const auto live_over_ridge = frame_rider({3,9,0}, {3,9,32}, narrow_ridge, baseline);
    require(glm::mix(live_over_ridge.eye.y, 9.f, 17.f / 32) < 6,
            "Long live sightline missed a crest");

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

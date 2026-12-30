#include "rider_detail.hpp"
#include "rider_model.hpp"
#include "mesh_lighting.hpp"
#include "surrender/hx.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::RiderDetail;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

surrender::Mesh skin() {
    // Unit radius about (7, 3, 2), despite the unused outlier and HX scale.
    surrender::Mesh mesh{};
    mesh.positions = {{8,3,2}, {7,4,2}, {100,0,0}, {6,3,2}, {7,2,2}};
    mesh.triangles = {{0,1,3}, {0,3,4}};
    mesh.transform = {4,0,0,0, 0,4,0,0, 0,0,4,0, 0,0,0,1};
    return mesh;
}

void distances() {
    RiderDetail detail;
    // Cancel SR's radius padding so projection 6 gives an exact cutoff of 5.
    detail.add(skin(), 1, 1.00001f);
    require(detail.select(6, {}, {}) == 0, "missing near skin");
    require(detail.select(6, {-3,4,0}, {}) == 0, "excluded exact switch distance");
    require(!detail.select(6, {0,0,std::nextafter(5.f, 6.f)}, {}), "inflated sphere or missing plane bias");
    require(!detail.select(6, {3,4,1}, {}), "used depth instead of observer distance");
    require(detail.select(7, {3,4,1}, {}) == 0, "ignored projection change");
    require(!detail.select(.5f, {}, {}), "squared a negative cutoff");

    // The float square and root produce exactly 5, but rounding the
    // separation before squaring would drop the skin one step too soon.
    require(detail.select(6, {0,0,5}, {0,0,-0x1.2p-22f}) == 0,
            "rounded camera separation before measuring the skin distance");
    require(!detail.select(6, {0,0,5}, {0,0,-0x1.8p-22f}), "kept a skin beyond the rounded switch distance");
}

void ordering() {
    const auto mesh = skin();
    RiderDetail detail;
    detail.add(mesh, 2, 1.00001f); // 11
    detail.add(mesh, 1, 1.00001f); // 5
    detail.add(mesh, 2, 2.00002f); // 5 again
    detail.add(mesh, .5f, 1.00001f); // 2
    detail.add(mesh, 1, 0); // unbounded
    require(detail.select(6, {0,2,0}, {}) == 3, "failed to select smallest covering distance");
    require(detail.select(6, {0,3,0}, {}) == 1, "equal distances reversed registration order");
    require(detail.select(6, {0,11,0}, {}) == 0, "lost scaled level or its original index");
    require(detail.select(6, {0,12,0}, {}) == 4, "zero pixel radius did not reach infinity");
}

void destination_lighting() {
    boarder::Trajectory path;
    // Only 11 -> 23 exceeds 1 m and five times both neighboring steps.
    path.points = {{9, 0, 0}, {11, 0, 0}, {23, 0, 0}, {24, 0, 0}};
    path.orientations = {glm::mat3(1), glm::mat3{{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}}, glm::mat3(1), glm::mat3(1)};
    const auto red = [&](boarder::ReplayPair pair, bool smooth_rider = false) {
        const auto destination = boarder::RiderLightPose::destination(path, pair, smooth_rider);
        boarder::MeshLighting light;
        light.reset(boarder::MeshLighting::Path::Rider, {}, {}, {}, {}, destination.origin, 0);
        // From the drawn position at sample 0.1 this lamp is out of range.
        // At the destination it also needs the turned, rather than initial, normal.
        light.add_lamp({11, 1, 0}, {1, 0, 0}, 1.5f, 1);
        return light.sample(destination.origin, destination.basis * glm::vec3(1, 0, 0)).r;
    };
    const auto lighting_pair = [&](double sample) { return boarder::replay_pair(path.points.size(), sample); };
    require(red(lighting_pair(.1)) > .95f, "rider ignored the destination lamp range or orientation");
    require(red(lighting_pair(0)) > .95f, "zero-fraction lighting came from the position record");
    require(red(lighting_pair(1)) > .95f, "unit-fraction lighting looked past the visible destination");
    require(red(boarder::named_pair(path.points.size(), 0), true) > .95f,
            "Smooth Rider lost its existing lighting look-ahead");

    RiderDetail detail;
    detail.add(skin(), 1, 1.00001f); // 5 m cutoff
    const auto before_cut = boarder::named_pair(path.points.size(), 1);
    const auto smooth = boarder::RiderLightPose::destination(path, before_cut, true);
    require(red(before_cut, true) > .95f, "Smooth Rider lit the last pre-recovery tick with the recovered pose");
    require(detail.select(6, smooth.origin, {11, 0, 0}) == 0, "Smooth Rider selected detail across a recovery cut");

    const auto classic = boarder::RiderLightPose::destination(path, lighting_pair(1.5));
    require(classic.origin.x == 23 && classic.basis == path.orientations[2],
            "Classic lost the adjacent destination pose across a recovery cut");
    require(!detail.select(6, classic.origin, {11, 0, 0}), "Classic held pre-recovery detail across the cut");

    path.points.resize(2);
    path.orientations.resize(2);
    require(red(lighting_pair(2)) > .95f, "rider lighting did not hold the final recorded pose");
}
}

int main() {
    try { distances(); ordering(); destination_lighting(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

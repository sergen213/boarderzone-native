#include "bone_math.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder::bone;

void check(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void import_angles() {
    const auto key = decode({0, {.25f, -.75f, 1.125f, 13, -29, 8}});
    // Independent half-angle product Rz Ry Rx, before the matrix round trip.
    const glm::quat expected(.75664443f, .29194644f, -.24555257f, .53099942f);
    check(glm::length(key.rotation - expected) < 2e-7f && key.position == glm::vec3(13, -29, 8),
          "SKL rotation order, handedness or translation changed");

    // Above 120 degrees the dominant axis, not the scalar, sets the sign.
    for (int i = 0; i < 3; ++i) {
        boarder::media::Key turn{};
        turn.transform[i] = -3;
        const auto q = decode(turn).rotation;
        check(q.w < 0 && std::abs(glm::vec3(q.x, q.y, q.z)[i] - std::sin(1.5)) < 1e-7,
              "Negative-trace rotation lost its dominant axis or sign");
    }
}

void interpolation() {
    const Transform first{{1, 0, 0, 0}, {350.25f, 1, 5}};
    const Transform second{{0, 0, 0, 1}, {-140.75f, 1, -5}};
    // This near-endpoint weight distinguishes the HTL estimate from 1/sqrt.
    const auto q = blend(first, second, .09f).rotation;
    check(q.w == .9951449036598206f && q.z == .09842092543840408f,
          "Wrong quaternion interpolation, zero-dot sign or normalization");
    check(blend(first, second, .06f).position.x == 320.7900085449219f,
          "Position rounded before adding the weighted terms");

    const Transform opposite{{-1, 0, 0, 0}, {-2, 7, -1}};
    const auto mid = blend(first, opposite, .5f);
    check(mid.rotation.w == 1 && mid.position == glm::vec3(174.125f, 4, 2),
          "Hemisphere correction changed the position or collapsed the quaternion");
    check(blend(first, opposite, 1).rotation.w == 1, "Skipped endpoint hemisphere selection");

    // Almost orthogonal, with a tiny negative X contribution. The Y/Z terms
    // cancel before X in frame sampling, but not in the key optimizer.
    const glm::quat a(0, 1e-10f, .70710677f, .70710677f), b(0, -1e-10f, .70710677f, -.70710677f);
    check(nlerp(a, b, .5f).z > .99f && reduction_rotation(a, b, .5f).y > .99f,
          "Lost the distinct hemisphere decisions at a half-turn");
}

void hierarchy() {
    Transform root{{1, 0, 0, 0}, {60, 70, 80}};
    rotate_root(root);
    const Frame parent = root_frame(root);
    check(root.position == glm::vec3(60, 70, 80) && parent.position == glm::vec3(0),
          "Rider placement must suppress, not transform, root translation");
    check(root.rotation.w == .4999999701976776f, "Quarter turns lost float angle residuals");

    // The root maps (x,y,z) to (-y,-z,x). A half turn about the child's
    // own X axis affects only its descendants, never its attachment point.
    const auto child = compose(parent, {{0, 1, 0, 0}, {1, 2, 3}});
    const auto tip = compose(child, {{1, 0, 0, 0}, {4, 5, 6}});
    check(glm::distance(child.position, glm::vec3(-2, -3, 1)) < 1e-6f &&
          glm::distance(tip.position, glm::vec3(3, 3, 5)) < 2e-6f,
          "Child joint or probe composed in the wrong space");
}
} // namespace

int main() {
    try {
        import_angles();
        interpolation();
        hierarchy();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

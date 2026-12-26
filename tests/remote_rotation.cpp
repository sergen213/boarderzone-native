#include "remote_rotation.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

constexpr RideBasis identity{1,0,0, 0,1,0, 0,0,1};
constexpr RideBasis quarter{0,-1,0, 1,0,0, 0,0,1};
constexpr RideBasis cycle{0,0,1, 1,0,0, 0,1,0};

void check(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void samples() {
    // A quarter turn sends Z = W = 1448. Decoding leaves a small diagonal
    // and a non-unit first row until the remote tick processes the sample.
    constexpr float s = 1448.f * 1448.f / 2097152.f;
    const auto decoded = remote_rotation_sample(quarter);
    check(decoded == RideBasis{1-s,-s,0, s,1-s,0, 0,0,1}, "Normalized the quantized quaternion");
    const auto endpoint = remote_rotation(identity, decoded, 1);
    check(endpoint[1] < -s && endpoint[0] > decoded[0], "Skipped endpoint orthogonalization");
    check(remote_rotation_sample(cycle) == cycle, "Lost an exactly representable trace-zero turn");

    // Rotation of (W,X,Y,Z) = (1,-2,3,-4)/sqrt(30). The dominant Z branch
    // sends (-373,747,-1121,1495), not rounded or floored components.
    constexpr RideBasis mixed{-2.f/3, -2.f/15, 11.f/15, -2.f/3, -1.f/3, -2.f/3, 1.f/3, -14.f/15, 2.f/15};
    constexpr int numerators[]{-1394514, -279752, 1534898, -1395022, -695882, -1397264,
                               698632, -1954526, 282502};
    const auto result = remote_rotation_sample(mixed);
    for (std::size_t i = 0; i < result.size(); ++i)
        check(result[i] == numerators[i] / 2097152.f, "Signed quaternion reconstruction changed");
}

void interpolation() {
    const auto turn = remote_rotation(identity, quarter, .09f);
    check(turn[0] == .9951449036598206f && turn[1] == -.09842092543840408f,
          "Matrix weighting or HTL inverse root changed");

    // Removing the first row's projection changes (1,3,0) to (1,30,-3)/10;
    // the third axis must be perpendicular to both, not independently scaled.
    const auto frame = remote_rotation(identity, cycle, .25f);
    constexpr RideBasis axes{3,0,1, 1,30,-3, -3,1,9};
    constexpr int squared[]{10, 910, 91};
    for (std::size_t i = 0; i < frame.size(); ++i)
        check(std::abs(frame[i] - axes[i] / std::sqrt(squared[i / 3])) < 2e-7,
              "Remote axes were not orthogonalized in row order");

    const auto future = remote_rotation(identity, quarter, 1.5f);
    check(std::abs(future[0] + 1 / std::sqrt(10.)) < 1e-7 &&
          std::abs(future[1] + 3 / std::sqrt(10.)) < 1e-7, "Clamped remote rotation extrapolation");

    // Just past cancellation, HTL still normalizes the tiny negative rows.
    constexpr RideBasis half{-1,0,0, 0,-1,0, 0,0,1};
    check(remote_rotation(identity, half, .5f + 0x1p-23f) == half,
          "Near-antipodal rows lost the newer orientation");
}
} // namespace

int main() {
    try {
        samples();
        interpolation();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

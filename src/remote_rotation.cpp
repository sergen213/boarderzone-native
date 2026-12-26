#include "remote_rotation.hpp"
#include "ride_forces.hpp"
#include "rotation_math.hpp"

#include <cstdint>

namespace boarder {
namespace {
// G 10122080 and 1012247d: _ftol truncates toward zero. All four signed
// components (X,Y,Z,W) are transmitted; the receiver does not normalize.
float sample_component(float value) {
    return std::int16_t(value * 2048.f) / 2048.f;
}

double row_dot(const RideBasis& m, int a, int b) {
    return double(m[a + 2]) * m[b + 2] + double(m[a + 1]) * m[b + 1] + double(m[a]) * m[b];
}

void normalize_row(RideBasis& m, int row) {
    const double scale = ride_inverse_root(float(row_dot(m, row, row)));
    for (int i = row; i < row + 3; ++i) m[i] = float(m[i] * scale);
}
} // namespace

RideBasis remote_rotation_sample(const RideBasis& rotation) {
    const auto q = rotation_math::quaternion(rotation);
    return rotation_math::rotation_rows({sample_component(q.w), sample_component(q.x),
                                         sample_component(q.y), sample_component(q.z)});
}

RideBasis remote_rotation(const RideBasis& older, const RideBasis& newer, float weight) {
    // G 10082e01: the two HTL matrix scales round to float before addition.
    const float previous = 1 - weight;
    RideBasis result;
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = older[i] * previous + newer[i] * weight;

    // HTL 10007430: Gram-Schmidt on rows, even at the endpoints. The last
    // row projects onto both earlier rows before either term is subtracted;
    // only its projection onto row zero spills to float.
    normalize_row(result, 0);
    const double yx = row_dot(result, 3, 0);
    for (int i = 0; i < 3; ++i) result[3 + i] = float(result[3 + i] - yx * result[i]);
    normalize_row(result, 3);
    const double zy = row_dot(result, 6, 3);
    const double zx = float(row_dot(result, 6, 0));
    for (int i = 0; i < 3; ++i)
        result[6 + i] = float(result[6 + i] - (zy * result[3 + i] + zx * result[i]));
    normalize_row(result, 6);
    return result;
}
} // namespace boarder

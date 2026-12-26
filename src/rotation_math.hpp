#pragma once

#include "movement.hpp"
#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace boarder::rotation_math {
// BNI 10005230 and G 1011eeb0: the trace branch includes zero. Otherwise
// choose the largest diagonal with strict comparisons (X before Y before Z).
inline glm::quat quaternion(const RideBasis& m) {
    const double xx = m[0], yy = m[4], zz = m[8];
    const double trace = (yy + zz) + xx;
    if (trace >= 0) {
        const double root = std::sqrt(trace + 1);
        const double scale = .5 / root;
        return {float(.5 * root), float((double(m[7]) - m[5]) * scale),
                float((double(m[2]) - m[6]) * scale), float((double(m[3]) - m[1]) * scale)};
    }
    int i = yy > xx ? 1 : 0;
    if (zz > m[4 * i]) i = 2;
    const int j = (i + 1) % 3, k = (i + 2) % 3;
    const double other = i == 0 ? float(yy + zz) : double(m[4 * j]) + m[4 * k];
    const double root = std::sqrt((m[4 * i] - other) + 1);
    const double scale = .5 / root;
    glm::vec3 v;
    v[i] = float(.5 * root);
    v[j] = float((double(m[3 * i + j]) + m[3 * j + i]) * scale);
    v[k] = float((double(m[3 * i + k]) + m[3 * k + i]) * scale);
    return {float((double(m[3 * k + j]) - m[3 * j + k]) * scale), v};
}

// BNI 100053b0 and G 1011f030 store four cross terms before assembling the rows.
inline RideBasis rotation_rows(const glm::quat& q) {
    const double x = q.x, y = q.y, z = q.z, w = q.w;
    const double xx = 2 * x * x, yy = 2 * y * y, zz = 2 * z * z;
    const double xy = 2 * x * y, yz = float(2 * y * z), zx = float(2 * z * x);
    const double wx = float(2 * w * x), wy = float(2 * w * y), wz = 2 * w * z;
    return {float(1 - yy - zz), float(xy - wz), float(wy + zx),
            float(wz + xy), float(1 - zz - xx), float(yz - wx),
            float(zx - wy), float(wx + yz), float(1 - xx - yy)};
}
} // namespace boarder::rotation_math

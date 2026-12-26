#include "bone_math.hpp"
#include "ride_forces.hpp"
#include "rotation_math.hpp"

#include <cmath>
#include <numbers>

namespace boarder::bone {
namespace {
// Keep HTL's row layout through the matrix arithmetic. As in movement.cpp,
// use double for x87 register expressions and round at the float stores.
glm::mat3 columns(const RideBasis& m) {
    return {{m[0], m[3], m[6]}, {m[1], m[4], m[7]}, {m[2], m[5], m[8]}};
}

RideBasis rows(const glm::mat3& m) {
    return {m[0].x, m[1].x, m[2].x, m[0].y, m[1].y, m[2].y, m[0].z, m[1].z, m[2].z};
}

// BNI 1000167b passes the three SKL scalars to HTL 100067d0 in reverse
// argument order: Rz(z) Ry(y) Rx(x). cos(y) and one copy of sin(y)cos(x)
// spill to float; the copy used in the top row stays in the register.
RideBasis angles(double x, double y, double z) {
    const double cx = std::cos(x), sx = std::sin(x);
    const double cy = float(std::cos(y)), sy = std::sin(y);
    const double cz = std::cos(z), sz = std::sin(z);
    const double sy_sx = sy * sx, sy_cx = sy * cx;
    return {float(cz * cy), float(sy_sx * cz - sz * cx), float(sy_cx * cz + sz * sx),
            float(sz * cy), float(sy_sx * sz + cz * cx), float(float(sy_cx) * sz - cz * sx),
            float(-sy), float(cy * sx), float(cy * cx)};
}

// G 1008c353 and 1008c92f both call HTL 100063f0 with float quarter turns.
// Keep the residual cosines; this is not an exact signed permutation.
RideBasis rider_axes() {
    constexpr double angle = float(std::numbers::pi / 2);
    const double c = std::cos(angle), s = std::sin(angle);
    const float sz = float(s);
    return {float(c * c), -sz, float(-c * s),
            float(sz * c), float(c), float(-sz * s),
            float(s), 0, float(c)};
}

// HTL 100058a0 receives two float weights and stores the sum, not the
// individual products. BNI computes the quaternion scalar before that call.
float weighted(float a, float b, double wa, float wb) {
    return float(a * wa + double(b) * wb);
}

glm::quat interpolate(const glm::quat& a, const glm::quat& b, float t, double dot) {
    const float wb = dot < 0 ? -t : t;
    const double wa = 1.0 - t;
    const float w = weighted(a.w, b.w, wa, wb);
    const float x = weighted(a.x, b.x, float(wa), wb);
    const float y = weighted(a.y, b.y, float(wa), wb);
    const float z = weighted(a.z, b.z, float(wa), wb);
    const float squared = float(double(z) * z + double(y) * y + double(x) * x + double(w) * w);
    const double scale = ride_inverse_root(squared);
    return {float(w * scale), float(x * scale), float(y * scale), float(z * scale)};
}
} // namespace

Transform decode(const media::Key& key) {
    const auto& [x, y, z, tx, ty, tz] = key.transform;
    return {rotation_math::quaternion(angles(x, y, z)), {tx, ty, tz}};
}

void rotate_root(Transform& root) {
    // G 1007d41e -> BNI 10003120 converts through matrices on both sides.
    static const auto axes = rider_axes();
    root.rotation = rotation_math::quaternion(multiply_ride_basis(axes, rotation_math::rotation_rows(root.rotation)));
}

glm::quat nlerp(const glm::quat& a, const glm::quat& b, float t) {
    // BNI 10002f3a (sequence) and 10003659 (frame).
    const double dot = double(a.z) * b.z + double(a.y) * b.y + double(a.x) * b.x + double(a.w) * b.w;
    return interpolate(a, b, t, dot);
}

glm::quat reduction_rotation(const glm::quat& a, const glm::quat& b, float t) {
    // BNI 10002bac.
    const double dot = double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z + double(a.w) * b.w;
    return interpolate(a, b, t, dot);
}

glm::vec3 lerp(const glm::vec3& a, const glm::vec3& b, float t) {
    const float wa = 1 - t;
    return {weighted(a.x, b.x, wa, t), weighted(a.y, b.y, wa, t), weighted(a.z, b.z, wa, t)};
}

Transform blend(const Transform& a, const Transform& b, float t) {
    return {nlerp(a.rotation, b.rotation, t), lerp(a.position, b.position, t)};
}

glm::mat3 basis(const glm::quat& rotation) {
    return columns(rotation_math::rotation_rows(rotation));
}

Frame root_frame(const Transform& root) {
    // BNI 1000341d: the rider frame suppresses the root's authored offset.
    return {basis(root.rotation), glm::vec3(0)};
}

Frame compose(const Frame& parent, const Transform& child) {
    // BNI 100034d6/100034fe: HTL matrix product and M3x3_V3_Mul_V3_Add.
    const auto& m = parent.basis;
    const auto& p = child.position;
    glm::vec3 position;
    for (int i = 0; i < 3; ++i)
        position[i] = float(double(m[0][i]) * p.x + double(m[1][i]) * p.y + double(m[2][i]) * p.z +
                            parent.position[i]);
    return {columns(multiply_ride_basis(rows(m), rotation_math::rotation_rows(child.rotation))), position};
}
} // namespace boarder::bone

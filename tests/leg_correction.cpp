#include "leg_correction.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::ReplayAnimation;
using glm::dvec3;

struct Transform {
    glm::dquat rotation{1, 0, 0, 0};
    dvec3 position{0};
    Transform compose(const Transform& child) const {
        return {rotation * child.rotation, position + rotation * child.position};
    }
};

struct Bone {
    int parent_index;
    Transform local, global;
};

// The left branch comes first, contrary to the solver's processing order.
constexpr std::uint32_t left_thigh = 1, left_calf = 2, left_foot = 3, left_toe = 4;
constexpr std::uint32_t right_thigh = 5, right_calf = 6, right_foot = 7;
const std::map<std::string_view, std::uint32_t> joints{
    {"Bip01 L Thigh", left_thigh}, {"Bip01 L Calf", left_calf}, {"Bip01 L Foot", left_foot},
    {"Bip01 R Thigh", right_thigh}, {"Bip01 R Calf", right_calf}, {"Bip01 R Foot", right_foot}};
using Skeleton = std::array<Bone, 8>;

Skeleton rider(dvec3 upper, dvec3 lower, double root_angle = 0.8) {
    Skeleton bones{};
    bones[0].parent_index = -1;
    bones[0].global = {glm::angleAxis(root_angle, dvec3(1, 0, 0)), {3, 7, -4}};
    const auto add = [&](int index, int parent, dvec3 offset, double pitch = 0) {
        auto& bone = bones[index];
        bone.parent_index = parent;
        bone.local = {glm::angleAxis(pitch, dvec3(0, 1, 0)), offset};
        bone.global = bones[parent].global.compose(bone.local);
    };
    add(left_thigh, 0, {20, 0, 0});
    add(left_calf, left_thigh, upper);
    add(left_foot, left_calf, lower, 0.35);
    add(left_toe, left_foot, {5, 0, 0});
    add(right_thigh, 0, {-20, 0, 0});
    add(right_calf, right_thigh, upper);
    add(right_foot, right_calf, lower, -0.45);
    return bones;
}

void expect(dvec3 actual, dvec3 expected, const char* message, double tolerance = 1e-9) {
    if (!(glm::distance(actual, expected) < tolerance)) throw std::logic_error(message);
}

// The geometric targets are ideal real-valued coordinates. Stored joint
// angles have float precision; composition of the returned pose is double.
constexpr double joint_error = 2e-5;

dvec3 position(const Skeleton& bones, std::size_t joint) {
    const auto& root = bones[0].global;
    return glm::conjugate(root.rotation) * (bones[joint].global.position - root.position);
}

void temporal_bend() {
    auto bones = rider({24, -32, 0}, {-24, -32, 0});
    const auto before = bones;
    std::array<ReplayAnimation, 2> records{};
    records[0].left_leg_adjustment = 2;
    records[1].left_leg_adjustment = 6;
    records[1].right_leg_adjustment = -4;
    boarder::bind_leg_correction(joints, 0.25).value().apply(bones, records, 0, 0.25);

    // Both segments have length 40. The interpolated reaches are 52 and 68.
    expect(position(bones, left_foot), {20, -52, 0}, "Left distance was not interpolated before solving", joint_error);
    expect(position(bones, right_foot), {-20, -68, 0}, "Right leg sign or scale changed", joint_error);
    expect(position(bones, left_calf), {20 + std::sqrt(1600 - 26 * 26), -26, 0}, "Left knee bent backwards", joint_error);
    expect(position(bones, right_calf), {-20 + std::sqrt(1600 - 34 * 34), -34, 0}, "Right knee plane changed", joint_error);
    const auto foot_turn = glm::angleAxis(std::atan2(16.0, 40.0), dvec3(0, 0, 1));
    const auto root = bones[0].global.rotation;
    for (auto index : {left_foot, right_foot}) {
        const dvec3 probe(1, 2, 3);
        expect(bones[index].global.rotation * probe, root * (foot_turn * (before[index].local.rotation * probe)),
               "Feet did not share the old-to-new ankle-span turn", 2e-6);
    }
    expect(position(bones, left_toe), dvec3(20, -52, 0) + foot_turn * (before[left_foot].local.rotation *
           before[left_toe].local.position), "Toe retained the uncorrected frame", joint_error);
    for (std::size_t i = 1; i < bones.size(); ++i) {
        const auto& bone = bones[i];
        expect(bone.local.position, before[i].local.position, "Solver stretched a local segment");
        const auto composed = bones[bone.parent_index].global.compose(bone.local);
        expect(composed.position, bone.global.position, "Local pose no longer places the joint");
        const dvec3 probe(-2, 4, 1);
        expect(composed.rotation * probe, bone.global.rotation * probe, "Local and global bases disagree");
    }
}

void reversed_stance() {
    // Opposing residuals leave the midpoint still but pitch the attachment.
    // A reversed output reflects the finished pose, not the authored leg IDs.
    auto bones = rider({24, 0, -32}, {-24, 0, -32}, 0);
    const auto before = bones;
    std::array<ReplayAnimation, 1> records{};
    records[0].flip_output_z = true;
    records[0].left_leg_adjustment = 1.f / 64;
    records[0].right_leg_adjustment = -1.f / 64;
    boarder::bind_leg_correction(joints, 1. / 64).value().apply(bones, records, 0, 0);
    expect(position(bones, left_foot), {20, 0, -63}, "Reversal exchanged left reach", joint_error);
    expect(position(bones, right_foot), {-20, 0, -65}, "Reversal exchanged right reach", joint_error);
    const auto pitch = glm::angleAxis(-std::atan2(2., 40.), dvec3(0, 1, 0));
    const auto toe = before[left_foot].local.rotation * before[left_toe].local.position;
    expect(position(bones, left_toe) - position(bones, left_foot), pitch * toe,
           "Opposing leg corrections lost the board helper's pitch", joint_error);
}

void reach_limits() {
    auto bones = rider({7, -24, 0}, {-7, -24, 0});
    std::array<ReplayAnimation, 1> records{};
    records[0].right_leg_adjustment = 30;
    boarder::bind_leg_correction(joints, 1).value().apply(bones, records, 0, 0);
    expect(position(bones, left_foot), {20, -40, 0}, "Zero adjustment bypassed the extension margin", joint_error);
    expect(position(bones, right_foot), {-20, -25, 0}, "Minimum reach was not enforced", joint_error);
}

void near_extension() {
    // The squared lengths round to 1600 and 6400. The old hip cosine
    // therefore rounds to one, but the plane still has a definite sign.
    for (double offset : {-1.0 / 1024, 1.0 / 1024}) {
        auto bones = rider({offset, -40, 0}, {-offset, -40, 0}, 0);
        std::array<ReplayAnimation, 1> records{};
        records[0].right_leg_adjustment = -5;
        const auto solver = boarder::bind_leg_correction(joints, 1).value();
        solver.apply(bones, records, 0, 0);
        const double turn = std::copysign(std::acos(70.0 / 80), offset);
        const auto expected = glm::angleAxis(turn, dvec3(0, 0, 1)) * dvec3(offset, -40, 0);
        expect(position(bones, left_calf), dvec3(20, 0, 0) + expected,
               "Almost straight leg lost its signed plane or retained an unrounded hip angle", joint_error);
        expect(position(bones, right_calf), dvec3(-20, 0, 0) + expected,
               "Negative adjustment exceeded the extension margin", joint_error);
    }
}

void subpixel_adjustments() {
    auto bones = rider({24, -32, 0}, {-24, -32, 0}, 0);
    const auto before = bones;
    std::array<ReplayAnimation, 1> records{};
    // Both adjusted reaches store as exactly 64 despite opposite signs.
    records[0].right_leg_adjustment = -0x1p-20f;
    records[0].left_leg_adjustment = 0x1p-20f;
    boarder::bind_leg_correction(joints, 1).value().apply(bones, records, 0, 0);
    for (auto joint : {left_calf, right_calf, left_foot, right_foot})
        expect(position(bones, joint), position(before, joint), "Sub-ULP correction moved the joint");
}

void unequal_segments() {
    auto bones = rider({24, -32, 0}, {-24, -7, 0});
    std::array<ReplayAnimation, 1> records{};
    records[0].right_leg_adjustment = -11;
    records[0].left_leg_adjustment = -11 + 1.0f / 512;
    const auto solver = boarder::bind_leg_correction(joints, 1).value();
    auto parallel = bones;
    solver.apply(bones, records, 0, 0);
    expect(position(bones, right_foot), {-20, -50, 0}, "Unequal links changed the hip-to-ankle direction", joint_error);
    expect(position(bones, right_calf), {-20 + std::sqrt(1600 - 34.75 * 34.75), -34.75, 0},
           "Knee was forced to half the reach", joint_error);
    // Isolate the shared span turn from the individual third-angle residual.
    records[0].right_leg_adjustment = records[0].left_leg_adjustment;
    solver.apply(parallel, records, 0, 0);
    const dvec3 probe(1, 2, 3);
    expect(bones[left_foot].global.rotation * probe, parallel[left_foot].global.rotation * probe,
           "Sub-threshold span change rotated the feet");
}
} // namespace

int main() try {
    temporal_bend();
    reversed_stance();
    reach_limits();
    near_extension();
    subpixel_adjustments();
    unequal_segments();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

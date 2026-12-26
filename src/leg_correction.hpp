#pragma once

#include "replay_animation.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glm/gtc/quaternion.hpp>
#include <map>
#include <optional>
#include <span>
#include <string_view>

namespace boarder {
class LegCorrection {
    struct Chain {
        std::uint32_t thigh, calf, foot;
        bool contains(std::size_t index) const { return index == thigh || index == calf || index == foot; }
    };
    Chain right_, left_;
    double inverse_scale_;

    LegCorrection(Chain right, Chain left, double scale) : right_(right), left_(left), inverse_scale_(1 / scale) {}
    friend std::optional<LegCorrection> bind_leg_correction(
        const std::map<std::string_view, std::uint32_t>& indices, double uniform_scale);

    struct Leg {
        const glm::dvec3& hip;
        glm::dvec3& knee;
        glm::dvec3& ankle;
        glm::dquat& thigh_rotation;
        glm::dquat& calf_rotation;
        glm::dquat& foot_rotation;
    };
    static void bend(Leg leg, double adjustment);
    void correct(Leg right, Leg left, const ReplayAnimation& current, const ReplayAnimation& next,
                 double fraction) const;

public:
    // After composing the unscaled globals, before evaluating either skin.
    // Adapt the sampler's private Bone in place; never change its cached keys.
    template<class Bones>
    void apply(Bones& bones, std::span<const ReplayAnimation> records, std::size_t first, double fraction) const {
        const auto leg = [&](Chain chain) -> Leg {
            auto& thigh = bones[chain.thigh].global;
            auto& calf = bones[chain.calf].global;
            auto& foot = bones[chain.foot].global;
            return {thigh.position, calf.position, foot.position, thigh.rotation, calf.rotation, foot.rotation};
        };
        const auto& current = records[first];
        correct(leg(right_), leg(left_), current, fraction == 0 ? current : records[first + 1], fraction);

        // Rotate_Base writes a parent-relative key for each new global basis.
        // Recompose dependent bones (including toes) in hierarchy order.
        const auto start = std::min(right_.thigh, left_.thigh);
        for (std::size_t index = start; index < bones.size(); ++index) {
            auto& bone = bones[index];
            if (right_.contains(index) || left_.contains(index)) {
                bone.local.rotation = bone.parent_index < 0 ? bone.global.rotation : glm::normalize(
                    glm::conjugate(bones[bone.parent_index].global.rotation) * bone.global.rotation);
            } else if (bone.parent_index >= static_cast<int>(start)) {
                bone.global = bones[bone.parent_index].global.compose(bone.local);
            }
        }
    }
};

// The two stock rigs use the same six joint names. Non-rider skeletons may
// have no such chains; a partially bound rider cannot be corrected.
std::optional<LegCorrection> bind_leg_correction(const std::map<std::string_view, std::uint32_t>& indices,
                                                double uniform_scale);
} // namespace boarder

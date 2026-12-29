#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <optional>

namespace boarder {
// Only compares the drawn rider envelopes in camera space. It has no access
// to the observer cone, race clock, replay cursors or visibility latches.
class GhostFade {
public:
    GhostFade() = default; // Classic, or no local rider to protect.
    GhostFade(glm::vec3 player, const glm::mat4& projection, float near_clip, float far_clip)
        : scale_(projection[0][0], projection[1][1]), near_(near_clip), far_(far_clip),
          player_(project(player)) {}

    explicit operator bool() const { return player_.has_value(); }

    float opacity_scale(glm::vec3 ghost) const {
        if (!player_) return 1.f;
        const auto covered_by = project(ghost);
        if (!covered_by || covered_by->near_depth >= player_->far_depth) return 1.f;

        const auto extent = player_->high - player_->low;
        const auto overlap = glm::min(player_->high, covered_by->high) - glm::max(player_->low, covered_by->low);
        if (overlap.x <= 0 || overlap.y <= 0) return 1.f;
        const float coverage = (overlap.x / extent.x) * (overlap.y / extent.y);
        // Fade in as the ghost enters the local rider's depth interval and
        // covers its visible silhouette. Retain a trace even at full overlap.
        const float foreground = 1.f - glm::smoothstep(player_->near_depth, player_->far_depth, covered_by->near_depth);
        return 1.f - .9f * foreground * glm::smoothstep(0.f, .6f, coverage);
    }

private:
    struct Projection {
        glm::vec2 low, high;
        float near_depth, far_depth;
    };
    glm::vec2 scale_{0};
    float near_ = 0, far_ = 0;
    std::optional<Projection> player_;

    std::optional<Projection> project(glm::vec3 center) const {
        // The same 1.3 m rider envelope that Smooth Camera fits. Project
        // a conservative box, clipping its depth before perspective division
        // so a rider moving through the near plane cannot flip the rectangle.
        constexpr float radius = 1.3f;
        const float near_depth = std::max(near_, -center.z - radius);
        const float far_depth = std::min(far_, -center.z + radius);
        if (near_depth >= far_depth) return {};
        const auto low = glm::vec2(center) - radius;
        const auto high = glm::vec2(center) + radius;
        const auto screen_low = glm::max(scale_ * glm::min(low / near_depth, low / far_depth), glm::vec2(-1));
        const auto screen_high = glm::min(scale_ * glm::max(high / near_depth, high / far_depth), glm::vec2(1));
        if (screen_low.x >= screen_high.x || screen_low.y >= screen_high.y) return {};
        return Projection{screen_low, screen_high, near_depth, far_depth};
    }
};
} // namespace boarder

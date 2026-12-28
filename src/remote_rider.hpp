#pragma once
#include "race_link.hpp"
#include "remote_motion.hpp"
#include "replay_animation.hpp"
#include "ride_legs.hpp"
#include "ride_objects.hpp"
#include <array>
#include <glm/mat3x3.hpp>
#include <optional>

namespace boarder {
class PoseSampler;
struct RecoveryView;

// One sender, with the same delivery schedule on every native peer.
// Contact observers and the local presentation keep separate helper phases.
class RemoteRider {
public:
    void receive(unsigned tick, glm::vec3 origin, const RideBasis& rotation, const ReplayAnimation& animation,
                 unsigned generation, bool airborne, PoseSampler& sampler);
    void step();
    void observe(unsigned lane, const RecoveryView& view);
    void prime_presentation(PoseSampler& sampler);
    void observe_for_presentation(const RecoveryView& view);
    bool has_sample() const { return motion_.has_sample(); }
    bool ready() const { return motion_.ready(); }
    const RideBody& body() const { return body_; }
    // Display uses the most recent clip tree, not the held information skin.
    const ReplayAnimation& accepted_animation() const { return latest_animation_; }
    glm::mat3 geometry_basis() const;
    glm::vec3 estimated_velocity() const { return motion_.estimated_velocity(); }
    glm::vec3 velocity() const { return motion_.velocity(); }
    bool airborne() const { return airborne_; }
    BoardFrame board(unsigned lane) const;
    // Effects advance from the prior publication; the new cone and placement
    // are for presentation. The race's contact observers remain independent.
    const BoardFrame& board_before() const { return board_before_; }
    const ReplayAnimation& helpers_before() const { return helpers_before_; }
    const BoardFrame& presented_board() const { return published_board_; }
    const ReplayAnimation& presented_helpers() const { return published_helpers_; }
    bool visible_for_presentation() const { return presentation_visible_; }
    // Recovery can reopen trails and projection without showing the model.
    bool effects_before() const { return effects_before_; }
    bool effects_enabled() const { return effects_enabled_; }
    unsigned resets() const { return resets_; }

private:
    struct Observer {
        RideLegPose helpers{};
        unsigned phase = 0;
        void advance() { if (++phase == 4) phase = 0; }
    };
    BoardFrame place_board(const Observer& observer) const;
    std::array<Observer, max_race_players> observers_{};
    Observer presentation_{};
    RemoteMotion motion_;
    RideBody body_{};
    RideBasis older_{}, newer_{};
    RideLegPose helpers_{};
    ReplayAnimation latest_animation_{}, published_helpers_{}, helpers_before_{};
    BoardFrame published_board_{glm::vec3(0), {1,0,0, 0,1,0, 0,0,1}};
    BoardFrame board_before_ = published_board_;
    std::optional<BoardFrame> cold_board_;
    glm::vec3 board_offset_{};
    bool airborne_ = false;
    bool presentation_visible_ = true;
    bool effects_enabled_ = true;
    bool effects_before_ = true;
    unsigned resets_ = 0;
};
} // namespace boarder

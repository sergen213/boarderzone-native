#pragma once
#include "race_link.hpp"
#include "remote_motion.hpp"
#include "ride_legs.hpp"
#include "ride_objects.hpp"
#include <array>

namespace boarder {
class PoseSampler;
struct RecoveryView;

// One sender, with the same delivery schedule on every native peer. Only
// the cached pose helpers depend on which lane is observing this rider.
class RemoteRider {
public:
    void receive(unsigned tick, glm::vec3 origin, const RideBasis& rotation, const ReplayAnimation& animation,
                 unsigned generation, bool airborne, PoseSampler& sampler);
    void step();
    void observe(unsigned lane, const RecoveryView& view);
    bool ready() const { return motion_.ready(); }
    const RideBody& body() const { return body_; }
    glm::vec3 estimated_velocity() const { return motion_.estimated_velocity(); }
    glm::vec3 velocity() const { return motion_.velocity(); }
    bool airborne() const { return airborne_; }
    BoardFrame board(unsigned lane) const;
    unsigned resets() const { return resets_; }

private:
    struct Observer {
        RideLegPose helpers{};
        unsigned phase = 0;
    };
    std::array<Observer, max_race_players> observers_{};
    RemoteMotion motion_;
    RideBody body_{};
    RideBasis older_{}, newer_{};
    RideLegPose helpers_{};
    glm::vec3 board_offset_{};
    bool reversed_ = false;
    bool airborne_ = false;
    unsigned resets_ = 0;
};
} // namespace boarder

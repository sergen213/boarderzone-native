#pragma once
#include <glm/vec3.hpp>

namespace boarder {
// One continuous run of remote samples. Reset with {} on a rider reset.
class RemoteMotion {
public:
    void receive(unsigned tick, glm::vec3 position);
    void step();
    bool ready() const { return clock_ >= 0; }
    glm::vec3 position() const { return position_; }
    glm::vec3 velocity() const { return velocity_; }
    // Newer pose's coefficient on the last step. Can extrapolate beyond either pose.
    float weight() const { return weight_; }

private:
    struct Sample {
        unsigned tick;
        glm::vec3 position;
    };
    Sample older_{}, newer_{};
    glm::vec3 position_{}, estimate_{}, velocity_{};
    float clock_ = -1, weight_ = 1;
    bool sampled_ = false;
};
} // namespace boarder

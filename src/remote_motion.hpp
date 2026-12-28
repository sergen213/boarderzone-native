#pragma once
#include <glm/vec3.hpp>
#include <optional>

namespace boarder {
class RemoteMotion {
public:
    enum class Delivery { ignored, accepted, reset };
    Delivery receive(unsigned tick, glm::vec3 position, unsigned generation = 0);
    void step();
    bool has_sample() const { return generation_.has_value(); }
    bool ready() const { return clock_ >= 0; }
    glm::vec3 position() const { return position_; }
    // Material sounds use the capped sample estimate; impacts use the filtered velocity.
    glm::vec3 estimated_velocity() const { return estimate_; }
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
    std::optional<unsigned> generation_;
};
} // namespace boarder

#pragma once
#include <glm/vec3.hpp>
#include <vector>

namespace boarder {
// Cubic B-spline in the X/Z plane. Elevation comes from the terrain.
class GroundSpline {
public:
    explicit GroundSpline(std::vector<glm::vec3> points);

    glm::vec3 sample(float parameter) const;
    glm::vec3 tangent(float parameter) const;
    glm::vec3 normal(float parameter) const;

    // Fence panels start below end(). A step returns a signed parameter
    // delta (not the new parameter) and can carry the last panel beyond it.
    float end() const { return float(points_.size() - 1); }
    float advance(float parameter, float distance) const;

    struct Projection {
        glm::vec3 position;
        float parameter;
        double distance_squared;
    };
    Projection closest(glm::vec3 position) const;

private:
    std::vector<glm::vec3> points_;
};
} // namespace boarder

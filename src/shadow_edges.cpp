#include "shadow_bake.hpp"
#include "ride_forces.hpp"

#include <stdexcept>

namespace boarder {
void ShadowBake::edge(glm::vec3 first, glm::vec3 second) {
    // G 1004aa30 walks from the second endpoint back towards the first.
    // Positions and remaining distance return to float after each step.
    // G 1004aa4e–58 keeps the Z subtraction in the register and multiplies
    // it by its float store. X and Y reload both factors from float.
    const double delta_z = double(first.z) - second.z;
    const glm::vec3 delta{first.x - second.x, first.y - second.y, float(delta_z)};
    const auto squared = float(delta_z * delta.z + double(delta.y) * delta.y + double(delta.x) * delta.x);
    if (squared == 0) return;
    // Beyond 2^24, subtracting one from a float can stop making progress.
    if (!(squared < 0x1p48f)) throw std::runtime_error("Invalid shadow caster edge length");
    const double inverse_length = ride_inverse_root(squared);
    float remaining = float(squared * inverse_length);
    const glm::vec3 step(glm::dvec3(delta) * inverse_length);
    for (auto point = second; remaining >= 0; remaining -= 1.f) {
        ray(point);
        point += step;
    }
}

void ShadowBake::triangle(glm::vec3 first, glm::vec3 second, glm::vec3 third) {
    // G 1004ab30 samples the three edges only, not the filled footprint.
    edge(first, second);
    edge(second, third);
    edge(third, first);
}
} // namespace boarder

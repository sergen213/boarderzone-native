#pragma once

#include <cstdint>
#include <glm/vec3.hpp>
#include <span>

namespace boarder {
struct HeightField;

// A temporary writer over the missing course map. The installation is read-only.
class ShadowBake {
public:
    ShadowBake(const HeightField& grid, glm::vec3 towards_sun, unsigned width, unsigned height,
               std::span<std::uint8_t> depth);
    void terrain();
    void triangle(glm::vec3 first, glm::vec3 second, glm::vec3 third);

private:
    void edge(glm::vec3 first, glm::vec3 second);
    void ray(glm::vec3 point);
    const HeightField& grid_;
    glm::vec3 step_;
    unsigned width_, height_;
    std::span<std::uint8_t> depth_;
    // Shared by terrain and scenery, including off-map steps. A grazing
    // light or a huge modded mesh must not multiply the whole course by 250.
    unsigned remaining_steps_ = 64 * 1024 * 1024;
};
} // namespace boarder

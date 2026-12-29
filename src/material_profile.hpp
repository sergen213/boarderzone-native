#pragma once

#include "config.hpp"
#include <array>
#include <glm/vec2.hpp>

namespace boarder {
struct MaterialTextureProfile {
    std::string file;
    glm::vec2 scale{.1f}, offset{0}, velocity{0};

    // Ground profiles always request the source size and mipmaps.
    static constexpr std::array<int, 2> extent{};
    static constexpr bool mipmaps = true;
};

// The caller decides whether an empty texture filename is allowed.
MaterialTextureProfile material_texture_profile(const std::vector<Setting>& settings);
} // namespace boarder

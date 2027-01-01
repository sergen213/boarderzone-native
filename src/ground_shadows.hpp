#pragma once

#include "shadow_bake.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace boarder {
class Installation;

class GroundShadows {
public:
    // The writer borrows this map and the field for the duration of the bake.
    std::optional<ShadowBake> begin_bake(const HeightField& grid, glm::vec3 towards_sun);
    bool generated() const { return bake_allowed_ && !depth_.empty(); }
    float visibility(float x, float z) const;
    float volume_visibility(const HeightField& grid, float x, float y, float z) const;
    // The map both queries read, for kernels that repeat them: one byte a
    // two-metre sample, empty until baked or loaded.
    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    std::span<const std::uint8_t> samples() const { return depth_; }

private:
    friend GroundShadows read_ground_shadows(const Installation&, const HeightField&, const std::string&,
                                             std::set<std::string>&);
    std::uint32_t width_ = 0, height_ = 0;
    std::vector<std::uint8_t> depth_;
    bool bake_allowed_ = false;
};

GroundShadows read_ground_shadows(const Installation& game, const HeightField& grid, const std::string& resource,
                                  std::set<std::string>& warnings);
} // namespace boarder

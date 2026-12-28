#pragma once

#include "world.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace boarder {
struct DazzleTextures {
    struct Request {
        std::string name, format;
        std::array<int, 2> extent{};
        bool mipmaps = true;
    };
    Request glow, centre; // An unnamed centre reuses the loaded glow.
};
DazzleTextures dazzle_textures(const std::vector<Setting>& light);

inline bool has_dazzle_source(const CourseLamp& lamp) {
    // Both original dimensions are compared to exact zero; signed sizes qualify.
    return lamp.halo.glow.scale.x && lamp.halo.glow.scale.y;
}

// Only a change to the observer cube re-registers lamps. Rotation,
// animation and changes in occlusion do not release a slot.
class DazzleSelection {
public:
    void load(std::size_t limit, std::size_t carriers);
    std::span<const std::size_t> select(const SceneryBounds& cube, std::span<const LampCarrier> carriers,
                                       std::span<const CourseLamp> lamps);

private:
    struct Candidate {
        std::uint64_t order;
        std::size_t first, count;
    };
    SceneryBounds previous_{};
    std::size_t limit_ = 0;
    std::vector<Candidate> candidates_;
    std::vector<std::size_t> active_;
};

struct DazzleSizes {
    float glow, centre;
};
DazzleSizes dazzle_sizes(const LampHalo& halo, glm::vec4 eye);

// Lamp centres and sun samples share one ordered batch. Finish appending
// both groups before querying any source row's visibility.
class DazzleProbes {
public:
    void begin(const render::SceneParams& camera, render::Rect viewport, const LightOcclusion& occlusion);
    void append(glm::vec4 clip, float bias);
    std::size_t size() const { return rows_.size(); }
    bool visible(std::size_t row) const { return rows_[row].visible; }

private:
    struct Row {
        bool admitted, visible = false;
    };
    std::vector<Row> rows_;
    std::size_t packed_ = 0;
    render::Rect viewport_;
    const render::SceneParams* camera_ = nullptr;
    const LightOcclusion* occlusion_ = nullptr;
    std::optional<glm::mat4> inverse_projection_;
    glm::mat3 eye_to_world_;
};
} // namespace boarder

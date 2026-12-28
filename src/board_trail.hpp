#pragma once
#include "dust_probe.hpp"
#include "snow_contact.hpp"
#include "trail_projection.hpp"
#include <array>
#include <span>
#include <string>
#include <vector>

namespace boarder {
std::string board_trail_material_file(const Settings& settings);
const Settings& trail_material_settings(const Settings& materials);
std::string trail_material_texture(const Settings& selected_material);
std::string board_trail_texture(const Settings& materials);

struct TrailSettings {
    float length, width, depth, alpha, lift, impact;
    unsigned segments, tiles, retained;
    static TrailSettings load(const Settings& settings);
};

struct TrailLane {
    glm::vec3 surface, normal, light_normal;
    float alpha;

    glm::vec3 position(float lift) const {
        // G 10050370/38c/3ac: HTL 10002150 rounds only after adding
        // the offset along the terrain normal, not the lighting normal.
        return glm::vec3(glm::dvec3(surface) + glm::dvec3(normal) * double(lift));
    }
};
struct TrailRow {
    std::array<TrailLane, 3> lanes;
    float v;
};

// The original keeps a mutable strip plus a bounded number of frozen strips.
// Their rows stay in place when the oldest one is recycled.
class BoardTrail {
public:
    explicit BoardTrail(TrailSettings settings);
    void reset();
    bool close_strip();
    void reposition();
    bool due() { return (tick_++ & 1) == 0; }
    void sample(const HeightField& grid, const SnowCover& cover, glm::vec3 center, const glm::mat3& orientation,
                glm::vec2 half_extent, BoardSlip slip);
    void sample_contact(const HeightField& grid, const SnowCover& cover, glm::vec3 first, const glm::vec3* second);
    const TrailSettings& settings() const { return settings_; }
    unsigned strip_count() const { return completed_ + (lengths_[active_] != 0); }
    std::span<const TrailRow> strip(unsigned index) const;

private:
    using Section = std::array<glm::vec3, 3>;
    TrailSettings settings_;
    std::vector<TrailRow> rows_;
    std::vector<unsigned> lengths_;
    unsigned active_ = 0, completed_ = 0, tick_ = 0;
    float progress_ = 0;
    Section previous_{glm::vec3(0), glm::vec3(0), glm::vec3(0)};
    TrailProjection contact_;

    void sample_strip(const HeightField& grid, const SnowCover& cover, const Section& points,
                      const std::array<float, 3>& gaps, const glm::vec3* projected_direction);
    void write(unsigned row, const TrailRow& profile);
    void finish();
};
} // namespace boarder

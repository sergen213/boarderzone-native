#include "scenery_detail.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace boarder {
// G 1013dc10, 10006762, 10006d64: both insertion paths split the
// 8192 x 10096 x 8192 root until cell volume falls below 8000.
SceneryCells::SceneryCells(SceneryBounds bounds) {
    constexpr glm::vec3 cell(16, 19.71875f, 16);
    for (int axis = 0; axis < 3; ++axis) {
        first[axis] = float(std::max(0., std::floor((4096. + bounds.low[axis]) / cell[axis])));
        past[axis] = float(std::min(512., std::ceil((4096. + bounds.high[axis]) / cell[axis])));
    }
    // HTL 10008f90 uses open overlap: a point exactly on a cell face
    // has no containing leaf, even if a query straddles that face.
    if (first.x >= past.x || first.y >= past.y || first.z >= past.z) past = glm::vec3(0);
}

SceneryBounds visibility_cube(glm::vec3 eye, float width) {
    // G 10005350 truncates toward zero, including for negative heights.
    for (int i = 0; i < 3; ++i) eye[i] = float(double(eye[i]) + 15 - std::fmod(double(eye[i]), 30.));
    return {eye - width * .5f, eye + width * .5f};
}

SceneryCells SceneryCells::visible(glm::vec3 eye, float width) {
    return SceneryCells(visibility_cube(eye, width));
}

bool SceneryCells::intersects(const SceneryCells& other) const {
    return first.x < other.past.x && past.x > other.first.x &&
           first.y < other.past.y && past.y > other.first.y &&
           first.z < other.past.z && past.z > other.first.z;
}

SnowClipPlanes::SnowClipPlanes(const glm::mat4& projection, const glm::mat4& view) {
    // srGERD 10025440 builds camera planes first. G 10131690 (EU 101315f0)
    // then expresses them in world space. Comparing projected Z to W instead
    // loses the distance to the far plane when both round to the same float.
    const auto rows = glm::transpose(projection);
    const auto to_world = glm::transpose(view);
    for (int axis = 0; axis < 3; ++axis) {
        planes_[2 * axis] = rows[3] + rows[axis];
        planes_[2 * axis + 1] = rows[3] - rows[axis];
    }
    for (auto& plane : planes_) {
        plane /= glm::length(glm::vec3(plane));
        plane = to_world * plane;
    }
}

bool SnowClipPlanes::visible(glm::vec3 anchor) const {
    // G 10131f10 (EU 10131e70) ORs the signs of all six distances.
    for (const auto& plane : planes_)
        if (std::signbit(glm::dot(glm::vec3(plane), anchor) + plane.w)) return false;
    return true;
}

namespace {
constexpr auto detail_file = "data/detail_config.txt";

GameDetail installed_preset(const Installation& game) {
    const auto saved = game.files().find("saved_data/defaults.txt");
    if (saved == game.files().end()) return GameDetail::standard;
    const auto quality = text(read_settings(saved->second), "default_gfx_quality", "");
    if (quality == "ID_GRAPHICS_QUALITY_SELECTION_LOW") return GameDetail::low;
    if (quality == "ID_GRAPHICS_QUALITY_SELECTION_HIGH") return GameDetail::high;
    if (quality == "ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH") return GameDetail::very_high;
    if (quality == "ID_GRAPHICS_QUALITY_SELECTION_CUSTOM") return GameDetail::custom;
    return GameDetail::standard;
}

const char* preset_file(GameDetail preset) {
    if (preset == GameDetail::low) return "data/low_config.txt";
    if (preset == GameDetail::high) return "data/high_config.txt";
    if (preset == GameDetail::very_high) return "data/very_high_config.txt";
    return "data/medium_config.txt";
}

// G 100cec00/100cef60 compare the strings written by 100cec70/100cefe0.
// Empty or unrecognized names resolve to 256 Colors and High respectively.
void load_textures(const Settings& settings, TextureChoice& textures) {
    if (const auto* entry = find_setting(settings, "texture_resolution")) {
        const auto name = text(*entry);
        if (name == "Low") textures.resolution = TextureResolution::very_low;
        else if (name == "Normal") textures.resolution = TextureResolution::low;
        else if (name == "Very high") textures.resolution = TextureResolution::high;
        else textures.resolution = TextureResolution::medium;
    }
    if (const auto* entry = find_setting(settings, "texture_type")) {
        const auto name = text(*entry);
        if (name == "16 Bit") textures.depth = TextureDepth::high_color;
        else if (name == "24 Bit") textures.depth = TextureDepth::true_color;
        else if (name == "Compressed") textures.depth = TextureDepth::compressed;
        else textures.depth = TextureDepth::indexed;
    }
}
}

glm::vec3 object_location_offset(const Installation& game) {
    // G 100ccfbd/100ccff9 register two floats, initially zero. After
    // preset selection, game setup (US 100daaaf / EU 100daa0f) reads
    // Detail_Config again. Only keys present there replace preset values.
    glm::vec3 offset(0);
    const auto load = [&](const char* path) {
        const auto file = game.files().find(path);
        if (file == game.files().end()) return;
        const auto settings = read_settings(file->second);
        offset.x = number(settings, "object_location_offset_x", offset.x);
        offset.z = number(settings, "object_location_offset_z", offset.z);
    };
    const auto preset = installed_preset(game);
    if (preset != GameDetail::custom) load(preset_file(preset));
    load(detail_file);
    return offset;
}

CourseQuality original_course_quality(const Installation& game, const OriginalGraphics& options) {
    // G 100cd2fc–100cd7d1 reads both files into the same config. HTL
    // 10001950 replaces only the named keys. Custom skips the second file.
    CourseQuality result;
    result.preset = options.preset == GameDetail::installed ? installed_preset(game) : options.preset;
    const auto load = [&](const char* path) {
        const auto settings = read_settings(game.require(path));
        load_textures(settings, result.textures);
        result.visibility_width = number(settings, "visibility_cube_width", result.visibility_width);
        if (result.visibility_width <= 0) throw std::runtime_error(std::string(path) + ": invalid visibility_cube_width");
        const auto detail = number(settings, "ground_detail", result.ground_detail);
        if (detail < 1 || detail > 4 || detail != std::trunc(detail))
            throw std::runtime_error(std::string(path) + ": invalid ground_detail");
        result.ground_detail = unsigned(detail);
        result.enable_fog = number(settings, "enable_fog", result.enable_fog) != 0;
        // G 100ccc84: global +34h is initialized through the setting registry.
        result.enable_texturing = number(settings, "enable_texturing", result.enable_texturing) != 0;
        result.snowflake_amount = number(settings, "amount_of_snowflakes", result.snowflake_amount);
        if (result.snowflake_amount < 0)
            throw std::runtime_error(std::string(path) + ": invalid amount_of_snowflakes");
        result.snowflakes_lit = number(settings, "snowflakes_lit", result.snowflakes_lit) != 0;
        result.player_lit = number(settings, "player_lit", result.player_lit) != 0;
        // G 100cc87c, 100cca44, 100ccab6 register these independently.
        result.volumetric_shadows = number(settings, "volumetric_shadows", result.volumetric_shadows) != 0;
        result.player_trail = number(settings, "player_trail", result.player_trail) != 0;
        result.player_snow_particles = number(settings, "player_snow_particles", result.player_snow_particles) != 0;
        // G 100cc927..100cc9f3 initializes all three to true. They
        // suppress features on an AI_Player, not on a Net_Player.
        result.ai_lit = number(settings, "ai_lit", result.ai_lit) != 0;
        result.ai_trail = number(settings, "ai_trail", result.ai_trail) != 0;
        result.ai_particles = number(settings, "ai_particles", result.ai_particles) != 0;
        result.player_shadow = number(settings, "player_shadow", result.player_shadow) != 0;
        result.ai_shadow = number(settings, "ai_shadow", result.ai_shadow) != 0;
    };
    if (game.files().contains(detail_file)) load(detail_file);
    if (result.preset == GameDetail::custom) {
        result.textures.resolution = options.resolution.value_or(result.textures.resolution);
        result.textures.depth = options.depth.value_or(result.textures.depth);
        result.player_shadow = options.player_shadow.value_or(result.player_shadow);
        result.player_trail = options.player_trail.value_or(result.player_trail);
        result.player_lit = options.player_lit.value_or(result.player_lit);
        result.volumetric_shadows = options.volumetric_shadows.value_or(result.volumetric_shadows);
        result.snowflakes_lit = options.snowflakes_lit.value_or(result.snowflakes_lit);
    } else {
        // B 4434b0 / E 4434a0 set both texture choices before Load_Settings.
        result.textures.depth = TextureDepth::high_color;
        if (result.preset == GameDetail::low) result.textures.resolution = TextureResolution::very_low;
        else if (result.preset == GameDetail::standard) result.textures.resolution = TextureResolution::low;
        else result.textures.resolution = TextureResolution::medium;
        load(preset_file(result.preset));
    }
    return result;
}

glm::mat3 billboard_basis(const glm::mat4& view) {
    // G 100d719c–100d71e4: camera right, down, forward with the world Y
    // row replaced. The X/Z components retain pitch and roll; don't normalize.
    auto axes = glm::transpose(glm::mat3(view));
    axes[1] = -axes[1];
    axes[2] = -axes[2];
    axes[0].y = axes[2].y = 0;
    axes[1].y = 1;
    return axes;
}

namespace {
float length_squared(glm::vec3 v) {
    return float(double(v.z) * v.z + double(v.y) * v.y + double(v.x) * v.x);
}
}

float scenery_radius(std::span<const glm::vec3> positions, glm::vec3 center) {
    // SR 10048478–100484e3: not the AABB half diagonal.
    float largest = 0;
    for (const auto p : positions) largest = std::max(largest, length_squared(p - center));
    return float(std::sqrt(double(largest)) * 1.00001f);
}

void SceneryDetail::resize(float projection_pixels) {
    if (!baked) return;
    // G 1013a2b3, 100d33c0, 1013c993. The original plane distance is
    // one. Keep the vertical pixel scale when expanding horizontally.
    const auto distance = [=](float radius, float pixels) {
        return double(projection_pixels) * radius / pixels - 1.;
    };
    float largest = 0;
    for (auto& level : levels) {
        largest = std::max(largest, level.radius);
        const float cutoff = level.pixels == 0 ? std::numeric_limits<float>::infinity() :
                                                float(distance(level.radius, level.pixels));
        level.distance_squared = cutoff * cutoff;
    }
    if (largest && minimum_pixels) {
        const auto cutoff = distance(largest, minimum_pixels);
        limit_squared = float(cutoff * cutoff);
    }
}

std::size_t SceneryDetail::select(glm::vec3 from_camera, glm::vec3 forward, float projected_radius) const {
    if (levels.size() == 1 && !minimum_pixels) return 0;
    if (baked) {
        // G 101395c0, 10133203, 1013ac60: distance to the transformed
        // union box center. Instance scale does not alter switch distances.
        const float squared = length_squared(from_camera);
        if (squared > limit_squared) return levels.size();
        for (auto i = levels.size() - 1; i; --i)
            if (squared > levels[i].distance_squared) return i;
    } else {
        // HMG 10010ef0–10011283 projects the vertical diameter of the
        // scaled LOD0 box. Both endpoints have the same eye depth.
        const float depth = std::abs(glm::dot(from_camera, forward));
        if (!depth) return 0;
        const float size = projected_radius / depth;
        if (size < minimum_pixels) return levels.size();
        for (auto i = levels.size() - 1; i; --i)
            if (size < levels[i].pixels) return i;
    }
    return 0;
}
} // namespace boarder

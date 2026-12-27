#include "scenery_detail.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <charconv>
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
    // G 100cd870 / EU 100cd7f0 registers Standard before reading Defaults.
    // HTL 10001950 dispatches every exact match, including repeated names.
    const auto saved = game.files().find("saved_data/defaults.txt");
    auto preset = GameDetail::standard;
    if (saved == game.files().end()) return preset;
    for (const auto& field : read_settings(saved->second)) {
        if (field.name != "default_gfx_quality") continue;
        const auto quality = text(field);
        if (quality == "ID_GRAPHICS_QUALITY_SELECTION_LOW") preset = GameDetail::low;
        else if (quality == "ID_GRAPHICS_QUALITY_SELECTION_HIGH") preset = GameDetail::high;
        else if (quality == "ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH") preset = GameDetail::very_high;
        else if (quality == "ID_GRAPHICS_QUALITY_SELECTION_CUSTOM") preset = GameDetail::custom;
        else preset = GameDetail::standard;
    }
    return preset;
}

const char* preset_file(GameDetail preset) {
    if (preset == GameDetail::low) return "data/low_config.txt";
    if (preset == GameDetail::high) return "data/high_config.txt";
    if (preset == GameDetail::very_high) return "data/very_high_config.txt";
    return "data/medium_config.txt";
}

// The registered readers extract floats, signed integers and numeric bools
// separately. Like formatted input, allow a leading plus, but not two signs.
template<class T>
T detail_number(const Setting& field) {
    std::string_view value = field.value;
    if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
    const auto* end = value.data() + value.size();
    T result;
    const auto parsed = std::from_chars(value.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(result))
        throw std::runtime_error("Invalid graphics detail value: " + field.name);
    return result;
}

bool detail_switch(const Setting& field) {
    const int value = detail_number<int>(field);
    if (value != 0 && value != 1)
        throw std::runtime_error("Invalid graphics detail switch: " + field.name);
    return value != 0;
}

// G 100cec00/100cef60 (EU 100ceb60/100ceec0): unknown or empty names
// resolve to 256 Colors and High. An omitted name keeps the previous choice.
TextureResolution texture_resolution(std::string_view name) {
    if (name == "Low") return TextureResolution::very_low;
    if (name == "Normal") return TextureResolution::low;
    if (name == "Very high") return TextureResolution::high;
    return TextureResolution::medium;
}

TextureDepth texture_depth(std::string_view name) {
    if (name == "16 Bit") return TextureDepth::high_color;
    if (name == "24 Bit") return TextureDepth::true_color;
    if (name == "Compressed") return TextureDepth::compressed;
    return TextureDepth::indexed;
}

void load_quality(const fs::path& file, CourseQuality& quality) {
    for (const auto& field : read_settings(file)) {
        const auto& key = field.name;
        if (key == "texture_resolution") quality.textures.resolution = texture_resolution(text(field));
        else if (key == "texture_type") quality.textures.depth = texture_depth(text(field));
        else if (key == "visibility_cube_width") {
            quality.visibility_width = detail_number<float>(field);
            if (quality.visibility_width <= 0) throw std::runtime_error(file.string() + ": invalid " + key);
        } else if (key == "ground_detail") {
            const int detail = detail_number<int>(field);
            if (detail < 1 || detail > 4) throw std::runtime_error(file.string() + ": invalid " + key);
            quality.ground_detail = unsigned(detail);
        } else if (key == "amount_of_snowflakes") {
            quality.snowflake_amount = detail_number<float>(field);
            if (quality.snowflake_amount < 0) throw std::runtime_error(file.string() + ": invalid " + key);
        } else if (key == "enable_fog") quality.enable_fog = detail_switch(field);
        else if (key == "enable_texturing") quality.enable_texturing = detail_switch(field);
        else if (key == "snowflakes_lit") quality.snowflakes_lit = detail_switch(field);
        else if (key == "volumetric_shadows") quality.volumetric_shadows = detail_switch(field);
        else if (key == "player_lit") quality.player_lit = detail_switch(field);
        else if (key == "player_trail") quality.player_trail = detail_switch(field);
        else if (key == "player_shadow") quality.player_shadow = detail_switch(field);
        else if (key == "player_snow_particles") quality.player_snow_particles = detail_switch(field);
        else if (key == "ai_lit") quality.ai_lit = detail_switch(field);
        else if (key == "ai_trail") quality.ai_trail = detail_switch(field);
        else if (key == "ai_shadow") quality.ai_shadow = detail_switch(field);
        else if (key == "ai_particles") quality.ai_particles = detail_switch(field);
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
        for (const auto& field : read_settings(file->second)) {
            if (field.name == "object_location_offset_x") offset.x = detail_number<float>(field);
            else if (field.name == "object_location_offset_z") offset.z = detail_number<float>(field);
        }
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
    if (const auto file = game.files().find(detail_file); file != game.files().end())
        load_quality(file->second, result);
    if (result.preset == GameDetail::custom) {
        result.textures.resolution = options.resolution.value_or(result.textures.resolution);
        result.textures.depth = options.depth.value_or(result.textures.depth);
        result.player_shadow = options.player_shadow.value_or(result.player_shadow);
        result.player_trail = options.player_trail.value_or(result.player_trail);
        result.player_lit = options.player_lit.value_or(result.player_lit);
        result.volumetric_shadows = options.volumetric_shadows.value_or(result.volumetric_shadows);
        result.snowflakes_lit = options.snowflakes_lit.value_or(result.snowflakes_lit);
    } else {
        // G 100cd7bf / EU 100cd734 skip a missing installed preset without
        // touching any detail fields. Explicit native requests still require it.
        const auto path = preset_file(result.preset);
        if (options.preset == GameDetail::installed && !game.files().contains(path)) return result;
        // B 4434b0 / E 4434a0 set both texture choices before Load_Settings.
        result.textures.depth = TextureDepth::high_color;
        if (result.preset == GameDetail::low) result.textures.resolution = TextureResolution::very_low;
        else if (result.preset == GameDetail::standard) result.textures.resolution = TextureResolution::low;
        else result.textures.resolution = TextureResolution::medium;
        load_quality(game.require(path), result);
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

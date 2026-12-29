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
    // Only the side matters; normalization is unnecessary. Keep the plane
    // transform and evaluation in double so translation doesn't erase a
    // small distance to a side plane or push an on-plane point outside.
    const auto rows = glm::transpose(glm::dmat4(projection));
    const auto to_world = glm::transpose(glm::dmat4(view));
    for (int axis = 0; axis < 3; ++axis) {
        planes_[2 * axis] = to_world * (rows[3] + rows[axis]);
        planes_[2 * axis + 1] = to_world * (rows[3] - rows[axis]);
    }
}

bool SnowClipPlanes::visible(glm::vec3 anchor) const {
    // G 10131f10 (EU 10131e70) ORs the signs of all six distances.
    const glm::dvec3 point(anchor);
    for (const auto& plane : planes_)
        if (std::signbit(glm::dot(glm::dvec3(plane), point) + plane.w)) return false;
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

std::optional<bool> resource_handler_mipmaps(std::span<const Setting> settings) {
    for (const auto& entry : settings) {
        if (entry.name != "Resource_Handler" || !entry.value.empty()) continue;
        bool enabled = true;
        for (const auto& field : entry.children)
            if (field.name == "enable_mipmaps") enabled = detail_switch(field);
        return enabled;
    }
    return std::nullopt;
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

TrimeshSlots::TrimeshSlots(std::span<const Setting> settings) {
    // HMG 1000dae0 / EU 1000daa0 registers eight independent names and
    // float cutoffs. HTL dispatches every occurrence of an exact key.
    constexpr std::string_view mesh = "hx_mesh_name_lod", size = "_size_in_pixels";
    for (const auto& field : settings) {
        const std::string_view key = field.name;
        if (key == "minimum_visible_size_in_pixels") {
            // Unlike the per-model sizes this is extracted as a signed int.
            minimum_pixels = float(detail_number<int>(field));
        } else if (key == "align_to_camera") {
            // HMG 1000d9e4 / EU 1000d9a4 registers a false boolean.
            align_to_camera = detail_switch(field);
        } else if (key == "hx_mesh_name_space_model") {
            space = text(field);
        } else if (key.size() == mesh.size() + 1 && key.starts_with(mesh) &&
                   key.back() >= '0' && key.back() <= '7') {
            models[key.back() - '0'] = text(field);
        } else if (key.size() == 5 + size.size() && key.starts_with("lod_") && key.ends_with(size) &&
                   key[4] >= '0' && key[4] <= '7') {
            pixels[key[4] - '0'] = detail_number<float>(field);
        }
    }
    for (auto& name : models)
        if (name == "not_defined") name.clear();
    if (space == "not_defined") space.clear();
    // HMG 1001209d / EU 1001205d overrides only authored index zero.
    pixels[0] = std::numeric_limits<float>::max();
}

unsigned TrimeshSlots::first_visual() const {
    // HMG 100118c0 / EU 10011880 fills an initial gap with this model.
    for (unsigned i = 0; i < models.size(); ++i)
        if (!models[i].empty()) return i;
    throw std::runtime_error("Trimesh has no visual model");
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

bool CourseQuality::enable_mipmaps(std::span<const Setting> level) const {
    // G US 100daae1/100dad4e (EU 100daa41/100dacae) reads System_Classes
    // before Level_Data. The initializer keeps the first installed handler.
    if (system_resource_mipmaps) return *system_resource_mipmaps;
    return resource_handler_mipmaps(level).value_or(true);
}

CourseQuality original_course_quality(const Installation& game, const OriginalGraphics& options) {
    // G 100cd2fc–100cd7d1 reads both files into the same config; HTL
    // 10001950 replaces only the named keys. Custom can retain a named
    // preset's settings before applying individual changes.
    CourseQuality result;
    if (const auto file = game.files().find("data/general/system_classes.txt"); file != game.files().end())
        result.system_resource_mipmaps = resource_handler_mipmaps(read_settings(file->second));
    result.preset = options.preset == GameDetail::installed ? installed_preset(game) : options.preset;
    if (const auto file = game.files().find(detail_file); file != game.files().end())
        load_quality(file->second, result);
    const auto base = options.preset == GameDetail::custom ? options.custom_base.value_or(GameDetail::installed) :
        result.preset == GameDetail::custom ? GameDetail::installed : result.preset;
    if (base != GameDetail::installed) {
        const auto path = preset_file(base);
        // Retain the installed fallback when converting an implicit preset that
        // had no file. Explicit named selections still require the preset file.
        if (options.preset == base || game.files().contains(path)) {
            // B 4434b0 / E 4434a0 set both texture choices before Load_Settings.
            result.textures.depth = TextureDepth::high_color;
            if (base == GameDetail::low) result.textures.resolution = TextureResolution::very_low;
            else if (base == GameDetail::standard) result.textures.resolution = TextureResolution::low;
            else result.textures.resolution = TextureResolution::medium;
            load_quality(game.require(path), result);
        }
    }
    if (options.preset == GameDetail::custom) {
        result.textures.resolution = options.resolution.value_or(result.textures.resolution);
        result.textures.depth = options.depth.value_or(result.textures.depth);
        result.player_shadow = options.player_shadow.value_or(result.player_shadow);
        result.player_trail = options.player_trail.value_or(result.player_trail);
        result.player_lit = options.player_lit.value_or(result.player_lit);
        result.volumetric_shadows = options.volumetric_shadows.value_or(result.volumetric_shadows);
        result.snowflakes_lit = options.snowflakes_lit.value_or(result.snowflakes_lit);
    }
    return result;
}

SceneryFacingAxes::SceneryFacingAxes(const glm::mat4& view) : camera(glm::transpose(glm::mat3(view))) {
    camera[1] = -camera[1];
    camera[2] = -camera[2];
    // G 100d719c–100d71e4 replaces the world Y row for _2d_mesh nodes.
    // The X/Z components retain pitch and roll; don't normalize.
    upright = camera;
    upright[0].y = upright[2].y = 0;
    upright[1].y = 1;
}

std::optional<SceneryFacing> SceneryDetail::facing(const SceneryFacingAxes& axes,
                                                  const glm::mat4& placed, float scale) const {
    if (!align_to_camera) {
        if (billboard) return SceneryFacing{axes.upright, 1.414214f};
        return {};
    }

    // srModelInstance::process (SR 100577b2) preserves view-space translation,
    // replaces all three axes, and retains each world-axis length (1005d290).
    // Its final Z flip and original down-positive view map to right/down/forward.
    // A facing node's upright transform happens before this renderer override.
    glm::vec3 lengths;
    auto basis = axes.camera;
    const float reciprocal = 1.f / scale;
    for (int i = 0; i < 3; ++i) {
        lengths[i] = billboard ? glm::length(axes.upright[i]) : glm::length(glm::vec3(placed[i])) * reciprocal;
        basis[i] *= lengths[i];
    }
    return SceneryFacing{basis, std::max({lengths.x, lengths.y, lengths.z})};
}

namespace {
float length_squared(glm::dvec3 v) {
    return float(v.z * v.z + v.y * v.y + v.x * v.x);
}
}

float scenery_radius(std::span<const glm::vec3> positions, glm::vec3 center) {
    // SR 10048478–100484e3: not the AABB half diagonal.
    float largest = 0;
    for (const auto p : positions) largest = std::max(largest, length_squared(glm::dvec3(p - center)));
    return float(std::sqrt(double(largest)) * 1.00001f);
}

ScenerySphere live_scenery_sphere(SceneryBounds bounds, glm::vec3 anchor, float scale) {
    // HMG 100112d0 / EU 10011290 stores both scaled corners before
    // averaging. The visibility center is translated, not rotated.
    bounds.low *= scale;
    bounds.high *= scale;
    const auto center = bounds.center();
    const auto squared = length_squared(glm::dvec3(bounds.high) - glm::dvec3(center));
    return {anchor + center, std::sqrt(squared)};
}

SceneryView::SceneryView(glm::vec3 position, const glm::mat4& view, const glm::mat4& projection, int height)
    : eye(position), projection_(projection[0][0], projection[1][1]), half_height_(height * .5f) {
    const auto rows = glm::transpose(view);
    right_ = rows[0];
    down_ = -rows[1];
    forward_ = -rows[2];
}

double SceneryView::projected_pixels(glm::vec3 center, float radius) const {
    // HMG 10010ef0 / EU 10010eb0 forms two world points, then srGERD
    // 1002cc60 stores their eye coordinates. Small meshes can lose size
    // in these stores, especially at large world coordinates.
    const auto offset = glm::vec3(down_) * radius;
    const auto bottom = center + offset;
    const auto top = center - offset;
    const auto eye_coordinate = [](const glm::vec4& row, glm::vec3 point) {
        return float(double(row.z) * point.z + double(row.x) * point.x + double(row.y) * point.y + row.w);
    };
    // Both endpoints divide by the second W. A zero denominator makes
    // the size unordered, which fails the original minimum comparison.
    const float depth = eye_coordinate(forward_, top);
    if (!depth) return std::numeric_limits<double>::quiet_NaN();
    const double dx = double(eye_coordinate(right_, bottom)) * projection_.x / depth -
                      double(eye_coordinate(right_, top)) * projection_.x / depth;
    const float bottom_y = eye_coordinate(down_, bottom) * projection_.y;
    const float top_y = eye_coordinate(down_, top) * projection_.y;
    const double dy = double(bottom_y) / depth - double(top_y) / depth;
    const float squared = float(dx * dx + dy * dy);
    return std::sqrt(double(squared)) * half_height_;
}

std::vector<BakedPatch> baked_patch_order(std::span<const std::uint32_t> face_slots,
                                          std::span<const PatchSurface> surfaces) {
    // G 1013a390 groups adjacent faces, not all uses of a material. G 1013b000
    // puts shader bit 3 (depth write) first without disturbing either group.
    // One extra slot is reserved for the untextured SurRender default.
    std::array<std::uint32_t, BakedPatch::material_limit + 1> parts;
    std::uint32_t kept = 0;
    for (std::size_t i = 0; i < surfaces.size(); ++i) {
        if (surfaces[i] != PatchSurface::absent) parts[i] = kept++;
    }
    if (kept < 2) return {};

    std::size_t writes = 0, count = 0;
    auto previous = surfaces.size();
    bool in_order = true;
    for (const auto slot : face_slots) {
        if (slot == previous || surfaces[slot] == PatchSurface::absent) continue;
        const bool writes_depth = surfaces[slot] == PatchSurface::depth_write;
        if (parts[slot] != count || (writes_depth && writes != count)) in_order = false;
        previous = slot;
        writes += writes_depth;
        ++count;
    }
    if (in_order) return {};
    if (count > 65536) throw std::runtime_error("Too many polygon patches in one scenery level");

    std::vector<BakedPatch> order(count);
    std::array<std::uint32_t, BakedPatch::material_limit + 1> offsets{};
    std::size_t solid = 0, blended = writes;
    BakedPatch* run = nullptr;
    for (const auto slot : face_slots) {
        if (surfaces[slot] == PatchSurface::absent) continue;
        if (!run || run->part != parts[slot]) {
            auto& next = surfaces[slot] == PatchSurface::depth_write ? solid : blended;
            run = &order[next++];
            *run = {parts[slot], offsets[slot], 0};
        }
        run->index_count += 3;
        offsets[slot] += 3;
    }
    return order;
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
        if (level.pixels == 0) {
            // The original division is unordered only if the sphere is also zero.
            level.distance_squared = level.radius == 0 ? std::numeric_limits<float>::quiet_NaN()
                                                       : std::numeric_limits<float>::infinity();
        } else {
            const float cutoff = float(distance(level.radius, level.pixels));
            level.distance_squared = cutoff * cutoff;
        }
    }
    if (largest && minimum_pixels) {
        const auto cutoff = distance(largest, minimum_pixels);
        limit_squared = float(cutoff * cutoff);
    }
}

std::size_t SceneryDetail::select(const SceneryView& camera, glm::vec3 center, float radius) const {
    if (levels.size() == 1 && !minimum_pixels) return 0;
    if (baked) {
        // G 101395c0, 10133203, 1013ac60: distance to the transformed
        // union box center. Instance scale does not alter switch distances.
        const float squared = length_squared(glm::dvec3(center) - glm::dvec3(camera.eye));
        if (squared > limit_squared) return levels.size();
        // G 1013aca2 / EU 1013ac02 accepts a smaller or unordered cutoff.
        for (auto i = levels.size() - 1; i; --i)
            if (!(squared <= levels[i].distance_squared)) return i;
    } else {
        // HMG 10011223 / EU 100111e3 saves a float for the reverse
        // scan, but tests the minimum with the value still on the FPU.
        const double measured = camera.projected_pixels(center, radius);
        if (!(measured >= minimum_pixels)) return levels.size();
        const float size = float(measured);
        for (auto i = levels.size() - 1; i; --i)
            if (size < levels[i].pixels) return i;
    }
    return 0;
}
} // namespace boarder

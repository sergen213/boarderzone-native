#include "world_config.hpp"
#include "bone_math.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace boarder {
namespace {
char ascii_lower(char letter) {
    return letter >= 'A' && letter <= 'Z' ? char(letter - 'A' + 'a') : letter;
}
const Setting& required(const Settings& settings, std::string_view name) {
    if (auto* entry = find_setting(settings, name)) return *entry;
    throw std::runtime_error("Missing scene setting: " + std::string(name));
}

class Values {
    const Setting& entry_;
    std::string_view remaining_;
    void spaces() {
        const auto begin = remaining_.find_first_not_of(" \t\r\n");
        remaining_ = begin == remaining_.npos ? std::string_view{} : remaining_.substr(begin);
    }
    [[noreturn]] void invalid() const { throw std::runtime_error("Invalid numeric value for " + entry_.name); }
public:
    explicit Values(const Setting& entry) : entry_(entry), remaining_(entry.value) { spaces(); }
    void symbol(char expected) {
        if (!remaining_.starts_with(expected)) invalid();
        remaining_.remove_prefix(1);
        spaces();
    }
    void finish() const { if (!remaining_.empty()) invalid(); }
    bool at(char next) const { return remaining_.starts_with(next); }
    float scalar() {
        if (remaining_.empty()) invalid();
        // Formatted input accepts a leading plus; from_chars accepts only a leading minus.
        if (remaining_.starts_with('+') && !remaining_.starts_with("+-")) remaining_.remove_prefix(1);
        float value;
        const auto result = std::from_chars(remaining_.data(), remaining_.data() + remaining_.size(), value);
        if (result.ec != std::errc{} || !std::isfinite(value)) invalid();
        remaining_.remove_prefix(result.ptr - remaining_.data());
        spaces();
        return value;
    }
    glm::vec3 triple() {
        symbol('{');
        const float x = scalar();
        symbol(',');
        const float y = scalar();
        symbol(',');
        const float z = scalar();
        symbol('}');
        return {x, y, z};
    }
};
} // namespace

const Setting* find_setting(const Settings& settings, std::string_view name) {
    for (const auto& entry : settings) {
        if (entry.name.size() != name.size()) continue;
        if (std::equal(entry.name.begin(), entry.name.end(), name.begin(), [](char left, char right) {
                return ascii_lower(left) == ascii_lower(right);
            })) return &entry;
    }
    return nullptr;
}
const Settings& block(const Settings& settings, std::string_view name) {
    const auto& entry = required(settings, name);
    if (!entry.value.empty()) throw std::runtime_error("Expected a scene block: " + entry.name);
    return entry.children;
}
std::string text(const Setting& entry) {
    const auto& value = entry.value;
    if (value.size() < 2 || value.front() != '"' || value.back() != '"')
        throw std::runtime_error("Expected a quoted value: " + entry.name);
    return value.substr(1, value.size() - 2);
}
std::string text(const Settings& settings, std::string_view name) {
    return text(required(settings, name));
}
std::string text(const Settings& settings, std::string_view name, std::string_view fallback) {
    if (const auto* entry = find_setting(settings, name)) return text(*entry);
    return std::string(fallback);
}
float number(const Setting& entry) {
    Values values(entry);
    const auto result = values.scalar();
    values.finish();
    return result;
}
float number(const Settings& settings, std::string_view name) {
    return number(required(settings, name));
}
float number(const Settings& settings, std::string_view name, float fallback) {
    if (const auto* entry = find_setting(settings, name)) return number(*entry);
    return fallback;
}

int authored_texture_extent(const Settings& settings, std::string_view key) {
    const auto* field = find_setting(settings, key);
    if (!field) return 0;
    std::string_view input = field->value;
    if (input.starts_with('+') && !input.starts_with("+-")) input.remove_prefix(1);
    const auto* end = input.data() + input.size();
    int value;
    const auto parsed = std::from_chars(input.data(), end, value);
    // HMG 10012322/100122e0: an override is a single set bit.
    // Cap authored axes at the square extent of the native image budget.
    if (parsed.ec == std::errc{} && parsed.ptr == end && value >= 0 && value <= 4096 &&
        (value == 0 || std::has_single_bit(unsigned(value)))) return value;
    throw std::runtime_error("Invalid " + std::string(key) + ": expected zero or a power of two up to 4096");
}

std::string ground_material_file(const Settings& config_entry) {
    // G 100b9263 and 100c3b0a use HTL 10001a1b–10001b55.
    std::string file;
    for (const auto& field : config_entry)
        if (field.name == "material_file") file = text(field);
    if (file.empty()) throw std::runtime_error("Missing scene setting: material_file");
    return file;
}
std::string ground_material_name(const Settings& material) {
    std::string name = "default";
    for (const auto& field : material)
        if (field.name == "material_name") name = text(field);
    return name;
}
glm::vec3 ground_material_scale(const Settings& settings) {
    // G 100bbeae: samples per terrain control in X and Z.
    return vector3(settings, "material_map_scale", {2, 2, 0});
}
CourseFog course_fog(const Settings& light) {
    // G 100dd913–100dd9d5 registers three independent defaults.
    CourseFog fog;
    for (const auto& field : light) {
        if (field.name == "fog_color") fog.color = vector3(field);
        else if (field.name == "fog_start") fog.start = number(field);
        else if (field.name == "fog_end") fog.end = number(field);
    }
    if (fog.end <= fog.start) throw std::runtime_error("fog_end must be greater than fog_start");
    return fog;
}

CourseLight course_light(const Settings& level) {
    // G 100dd570 (EU 100dd4d0): register defaults, then assign exact keys
    // in file order. Keep the raw direction for the ground shadow bake.
    CourseLight light;
    const auto* group = find_setting(level, "Light_Class");
    if (!group) return light;
    float ambient_intensity = 1;
    for (const auto& field : group->children) {
        if (field.name == "background_color") light.background = vector3(field);
        else if (field.name == "ambient_color") light.ambient = vector3(field);
        else if (field.name == "ambient_intensity") ambient_intensity = number(field);
        else if (field.name == "sun_color") light.sun_color = vector3(field);
        else if (field.name == "sun_direction") light.sun_direction = vector3(field);
        else if (field.name == "sun_shadow_color") light.sun_shadow_color = vector3(field);
        else if (field.name == "sun_intensity") light.sun_intensity = number(field);
    }
    if (glm::length(light.sun_direction) < .0001f) throw std::runtime_error("Invalid sun direction");
    // G 100dda30: scale ambient once, not the sun RGB or the shadow tint.
    light.ambient *= ambient_intensity;
    light.fog = course_fog(group->children);
    return light;
}
bool halfpipe_level(const Settings& level) {
    // G 100db8e7 / 100dba5e: Variable.halfpipe becomes context +174h.
    const auto* variables = find_setting(level, "Variable");
    return variables && number(variables->children, "halfpipe", 0) != 0;
}
glm::vec3 vector3(const Setting& entry) {
    Values values(entry);
    const auto result = values.triple();
    values.finish();
    return result;
}
glm::vec3 vector3(const Settings& settings, std::string_view name) {
    return vector3(required(settings, name));
}
glm::vec3 vector3(const Settings& settings, std::string_view name, glm::vec3 fallback) {
    if (const auto* entry = find_setting(settings, name)) return vector3(*entry);
    return fallback;
}
std::vector<glm::vec3> vector3_array(const Settings& settings, std::string_view name) {
    Values values(required(settings, name));
    std::vector<glm::vec3> points;
    values.symbol('{');
    while (!values.at('}')) {
        if (!points.empty()) values.symbol(',');
        points.push_back(values.triple());
    }
    values.symbol('}');
    values.finish();
    return points;
}
static glm::quat stored_rotation(const Settings& settings) {
    const auto* entry = find_setting(settings, "quat");
    if (!entry) return {1, 0, 0, 0};
    Values values(*entry);
    values.symbol('{');
    const float real = values.scalar();
    values.symbol(',');
    const glm::quat orientation(real, values.triple());
    values.symbol('}');
    values.finish();
    const auto squared = glm::dot(orientation, orientation);
    if (!std::isfinite(squared) || squared < 1e-12f) throw std::runtime_error("Invalid object rotation");
    return orientation;
}

glm::quat rotation(const Settings& settings) {
    const auto orientation = stored_rotation(settings);
    return orientation / glm::length(orientation);
}

glm::mat3 placement_basis(const Settings& settings) {
    // G 1011ed40 reads four floats verbatim. G 100d3890 calls 1011f030,
    // with the same four rounded cross terms as BNI 100053b0. Normalizing
    // here moves melted vertices across world-coordinate float boundaries.
    return bone::basis(stored_rotation(settings));
}
} // namespace boarder

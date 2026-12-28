#include "model_axes.hpp"
#include "installation.hpp"

#include <charconv>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace boarder {
namespace {
bool class_part_fits(const Settings& definition, std::string_view key) {
    const auto* field = find_setting(definition, key);
    if (!field) return true;
    std::string_view value = field->value;
    if (value.starts_with('+') && !value.starts_with("+-")) value.remove_prefix(1);
    int flag;
    const auto* end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, flag);
    if (result.ec != std::errc{} || result.ptr != end || (flag != 0 && flag != 1))
        throw std::runtime_error("Invalid scenery switch: " + field->name);
    return flag != 0;
}
}
ModelAxes::ModelAxes(const Installation& game)
    : ModelAxes(block(read_settings(game.require("data/general/system_classes.txt")), "resource_handler")) {}

ModelAxes::ModelAxes(const Settings& handler) {
    // G 100dc4c3..100dc56c, 100dcbd5. The installed 1.5708 and the
    // absent-field default pi/2 do not produce the same collision planes.
    const double x = number(handler, "object_default_x_angle", std::numbers::pi_v<float> / 2);
    const double y = number(handler, "object_default_y_angle", 0);
    const double z = number(handler, "object_default_z_angle", 0);
    // HTL 10006450, Rot_XYZ. cos(y), cos(z) and sin(z) spill first.
    const double cx = std::cos(x), sx = std::sin(x);
    const double cy = float(std::cos(y)), sy = std::sin(y);
    const double cz = float(std::cos(z)), sz = float(std::sin(z));
    x_ = {float(cz * cy), float(-sz * cy), float(sy)};
    y_ = {float(cz * sy * sx + sz * cx), float(cz * cx - sy * sz * sx), float(-cy * sx)};
    z_ = {float(sz * sx - float(cz * sy) * cx), float(sy * sz * cx + cz * sx), float(cy * cx)};
}

glm::vec3 ModelAxes::position(const surrender::Mesh& mesh, const surrender::Position& vertex, glm::vec3 scale) const {
    // 3DE 1001afd6..1001b0a5. Round the HX rotation before adding its
    // translation, and the resource rotation before applying model scale.
    const auto& m = mesh.transform;
    const auto row = [&](int i) {
        return float(double(m[i+2]) * vertex[2] + double(m[i+1]) * vertex[1] + double(m[i]) * vertex[0]) + m[i+3];
    };
    const double x = row(0), y = row(4), z = row(8);
    return glm::vec3(float(x_.x * x + x_.y * y + x_.z * z),
                     float(y_.z * z + y_.y * y + y_.x * x),
                     float(z_.z * z + z_.y * y + z_.x * x)) * scale;
}

bool has_texture_animation(const Settings& definition) {
    return find_setting(definition, "trimesh_file") && !text(definition, "texture_animation_file_list", "").empty();
}

ModelPolicy model_policy(const Settings& definition, ModelSource source, bool second) {
    const bool billboard = source == ModelSource::billboard;
    // G 100e56e6 and 100d5a43 both bake against the parent without an
    // offset frame, but the simple class route checks enable_melt first.
    if (!billboard && (second || !has_texture_animation(definition))) {
        if (source != ModelSource::class_part) return {true, true};
        const bool fit_first = class_part_fits(definition, "enable_melt");
        const bool fit_part = !second || class_part_fits(definition, "enable_melt_2");
        // G 100e5676 clears the placement's height, so later parts see zero too.
        return {true, fit_first && fit_part};
    }
    // G 100d576b / 100d6487: same unscaled child translation for both
    // live paths. A billboard always passes zero fit height (100d64c9).
    const auto offset = vector3(definition, second ? "location_offset_2" : "location_offset", glm::vec3(0));
    return {false, !billboard && number(definition, "enable_melt", 1) != 0, offset};
}
} // namespace boarder

#pragma once
#include "config.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string_view>

namespace boarder {
using Settings = std::vector<Setting>;
// Match setting keys without regard to ASCII case. The optional form returns
// its fallback only for an absent field; malformed values always throw.
const Setting* find_setting(const Settings& settings, std::string_view name);
const Settings& block(const Settings& settings, std::string_view name);
std::string text(const Setting& entry);
std::string text(const Settings& settings, std::string_view name);
std::string text(const Settings& settings, std::string_view name, std::string_view fallback);
float number(const Setting& entry);
float number(const Settings& settings, std::string_view name);
float number(const Settings& settings, std::string_view name, float fallback);
// Zero (including an omitted field) retains this axis of the source image.
int authored_texture_extent(const Settings& settings, std::string_view key);
// The ground material reader assigns exact identifiers in file order.
std::string ground_material_file(const Settings& config_entry);
std::string ground_material_name(const Settings& material);
glm::vec3 ground_material_scale(const Settings& settings);
bool halfpipe_level(const Settings& level);
struct CourseFog {
    glm::vec3 color{};
    float start = 700, end = 1400;
};
CourseFog course_fog(const Settings& light);

struct CourseLight {
    glm::vec3 background{}, ambient{};
    glm::vec3 sun_direction{0, 1, 0}, sun_color{1}, sun_shadow_color{1};
    float sun_intensity = 1;
    CourseFog fog;
};
CourseLight course_light(const Settings& level);
glm::vec3 vector3(const Setting& entry);
glm::vec3 vector3(const Settings& settings, std::string_view name);
glm::vec3 vector3(const Settings& settings, std::string_view name, glm::vec3 fallback);
std::vector<glm::vec3> vector3_array(const Settings& settings, std::string_view name);
glm::quat rotation(const Settings& settings); // quat = {w,{x,y,z}}, absent => identity
// Placed meshes use the stored components, not a normalized orientation.
glm::mat3 placement_basis(const Settings& settings);
} // namespace boarder

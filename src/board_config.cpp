#include "board_config.hpp"
#include "installation.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace boarder {
BoardConfig::BoardConfig(const Installation& game, std::string_view file) : path(resource_key(file)) {
    // G 1007b780 registers fresh destinations; HTL assigns in file order.
    for (const auto& field : read_settings(game.require(path))) {
        if (field.name == "mat_file") material_file = text(field);
        else if (field.name == "tri_file") triangle_file = text(field);
        else if (field.name == "norm_friction_scale") friction.normal_scale = number(field);
        else if (field.name == "dir_friction_scale") friction.direction_scale = number(field);
        else if (field.name == "speed_compesation_scale") speed_scale = number(field);
        else if (field.name == "rotate_x") placement.rotation.x = number(field);
        else if (field.name == "rotate_y") placement.rotation.y = number(field);
        else if (field.name == "rotate_z") placement.rotation.z = number(field);
        else if (field.name == "y_offset") placement.y_offset = number(field);
    }
}

// 3DE 1000e540 (US) / 1000e500 (EU) feeds the registered mesh
// fields through HTL. Unlike scene lookups, keys are exact and every
// assignment is applied in stream order.
std::string board_triangle_hx_file(const Settings& triangle) {
    std::string file = "not_defined";
    for (const auto& field : triangle)
        if (field.name == "hx_file") file = text(field);
    return file;
}

glm::vec3 board_triangle_scale(const Settings& triangle) {
    glm::vec3 scale(.01f);
    for (const auto& field : triangle)
        if (field.name == "scale") scale = vector3(field);
    return scale;
}

BoardSlot first_board_mesh(const Settings& triangle) {
    // 3DE 1000dae0 registers eight distinct names. Finish assigning them
    // before filling empty lower slots from the first available mesh.
    constexpr std::string_view prefix = "hx_mesh_name_lod";
    std::array<const Setting*, 8> levels{};
    for (const auto& field : triangle) {
        if (field.name.size() != prefix.size() + 1 || !field.name.starts_with(prefix)) continue;
        const unsigned index = field.name.back() - '0';
        if (index < levels.size()) levels[index] = &field;
    }
    for (unsigned i = 0; i < levels.size(); ++i) {
        if (!levels[i]) continue;
        auto name = text(*levels[i]);
        if (name != "not_defined") return {i, std::move(name)};
    }
    throw std::runtime_error("Missing board mesh: expected hx_mesh_name_lod0 through lod7");
}

const surrender::Mesh& rider_mesh(const surrender::Database& database, const std::string& configured) {
    const auto name = resource_key(configured);
    const auto it = std::ranges::find_if(database.meshes, [&](const auto& mesh) {
        return resource_key(mesh.name) == name;
    });
    if (it == database.meshes.end()) throw std::runtime_error("No HX object named " + configured);
    if (it->triangles.empty() || it->texture_coordinates.size() != it->triangles.size() ||
        it->material_ids.size() != it->triangles.size())
        throw std::runtime_error("Incomplete rider or board mesh: " + configured);
    // Bound the expanded per-corner stream and UV seam map independently of
    // the HX reader's file limit. Retail riders have about 1,200 faces.
    if (it->positions.size() > 65536 || it->triangles.size() > 131072)
        throw std::runtime_error("Excessive rider or board mesh: " + configured);
    return *it;
}

BoardAsset::BoardAsset(const Installation& game, const BoardConfig& board)
    : materials(read_settings(game.require(board.material_file))),
      triangle(read_settings(game.require(board.triangle_file))), slot(first_board_mesh(triangle)),
      database(surrender::load_hx(game.require(board_triangle_hx_file(triangle)))) {}
} // namespace boarder

#pragma once
#include "surrender/hx.hpp"
#include "world_config.hpp"

namespace boarder {
class Installation;

struct BoardFriction {
    float normal_scale, direction_scale;
};
struct BoardPlacement {
    glm::vec3 rotation{};
    float y_offset = 0;
};
struct BoardConfig {
    BoardConfig(const Installation& game, std::string_view file);
    std::string path, material_file = "not_defined", triangle_file = "not_defined";
    BoardFriction friction{1, 1};
    float speed_scale = 1;
    BoardPlacement placement;
};

struct BoardSlot {
    unsigned index;
    std::string name;
};
std::string board_triangle_hx_file(const Settings& triangle);
glm::vec3 board_triangle_scale(const Settings& triangle);
BoardSlot first_board_mesh(const Settings& triangle);
const surrender::Mesh& rider_mesh(const surrender::Database& database, const std::string& name);

// Temporary import data, shared by the probe and render paths. A menu
// board uses its own material and triangle paths, not the race config.
struct BoardAsset {
    BoardAsset(const Installation& game, const BoardConfig& board);
    Settings materials, triangle;
    BoardSlot slot;
    surrender::Database database;
    const surrender::Mesh& mesh() const { return rider_mesh(database, slot.name); }
};
} // namespace boarder

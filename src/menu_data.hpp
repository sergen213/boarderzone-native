#pragma once
#include "installation.hpp"
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace boarder {
struct MenuButton {
    std::string action, mesh, label;
    glm::vec2 position;
};
struct MenuPage {
    std::string title, subtitle;
    std::vector<MenuButton> buttons;
};
struct MenuHeadlines {
    glm::vec3 title_position, subtitle_position;
    float title_scale, subtitle_scale;
};
MenuHeadlines menu_headlines(const Installation& game);
// One page of a selection list, in coordinates relative to its plate.
struct MenuListRows {
    double step_x, step_y;
    int capacity, count = 0, first = 0, visible = 0, selected = -1, hovered = -1;
    void select(int current, int size);
    void replace(int current, int size);
    bool contains(int index) const { return index >= first && index - first < visible; }
    void hover(int index) { hovered = contains(index) ? index : -1; }
    bool press(int index);
    bool step(int from, bool forward);
    void cycle(bool forward);
    int hit(double y) const;
};
struct MenuPreviewBox {
    glm::vec3 minimum{}, maximum{};
    glm::vec3 center() const;
};
struct MenuSelectionControl {
    std::string kind, id, label, group;
    std::string mesh, selected_mesh, plate_mesh;
    glm::vec2 position{};
    std::string environment, type, level, item_type, property;
    int direction = 0; // Prev_Next_Button: 0 previous, 1 next
    float scale = 1, width = 0;
    glm::vec3 left_edge{}, right_edge{};
    glm::vec3 line_gap{}; // item_gap for selection lists
    int max_visible = 0; // visible_items for selection lists
    glm::vec3 orientation{}, rot_speed{}, offset{};
    float bone_speed = 0;
    MenuPreviewBox preview_box;
    float depth = 0;
 
    bool selectable() const;
    MenuListRows list_rows(int plate_height) const;
    std::string track_texture(bool down, std::string_view active_environment = {}) const;
};
struct MenuSelectionPage {
    std::string title, subtitle, background_template, title_id, subtitle_id;
    // Dialog controls are relative to their enclosing panel.
    std::string mesh;
    glm::vec2 position{};
    // File order includes non-interactive captions, previews and quality bars.
    std::vector<MenuSelectionControl> controls;
};
using MenuStrings = std::map<std::string, std::string>;
using MenuTracks = std::map<std::string, std::vector<glm::vec2>>;
struct RaceLoading {
    std::string course, location, event;
};
RaceLoading race_loading(const MenuStrings& strings, std::string course, std::string_view event_id);
// Exact lowercase token; nullptr if the installation has no such catalog.
const fs::path* menu_language_catalog(const Installation& game, std::string_view language);
// The effective lowercase menu language; an unavailable selected catalog is an error.
std::string menu_language(const Installation& game);
MenuStrings menu_strings(const Installation& game);
MenuStrings menu_captions(const Installation& game);
MenuPage menu_page(const Installation& game, const MenuStrings& strings, std::string_view id);
MenuSelectionPage menu_selection_page(const Installation& game, const MenuStrings& strings, std::string_view id);
// Load a named script directly, including scripts constructed outside the generic sequence registry.
std::vector<std::string> menu_sequence(const Installation& game, std::string_view action);
MenuTracks menu_tracks(const fs::path& file);
struct VueSummary {
    unsigned frames = 0, first_frame = 0, transforms = 0, cameras = 0, lights = 0;
};
VueSummary inspect_vue(const fs::path& file);
} // namespace boarder

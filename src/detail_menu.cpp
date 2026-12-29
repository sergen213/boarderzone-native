#include "detail_menu.hpp"
#include "detail_settings.hpp"
#include "menu_keys.hpp"
#include "scenery_detail.hpp"
#include <QSettings>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr auto configure_id = "ID_OPTIONS_GRAPHICS_ADVANCED";
constexpr auto display_id = "ID_DISPLAY_AND_EFFECTS";
constexpr auto lighting_hint = "Volumetric shadows require Player lit";
constexpr auto override_hint = "Display and effects overrides take priority.";
QPointF position(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }

// Unlike the 16-bit conversion, compressed textures require artwork
// variants absent from both installations.
bool available(TextureDepth depth) {
    return depth != TextureDepth::compressed;
}
} // namespace

int DetailMenu::Panel::index(std::string_view id) const {
    const auto it = std::ranges::find(layout.controls, id, &MenuSelectionControl::id);
    if (it == layout.controls.end()) throw std::runtime_error("Missing graphics control: " + std::string(id));
    return int(it - layout.controls.begin());
}

DetailMenu::DetailMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                       QSettings& preferences)
    : game_(game), font_(font), preferences_(preferences), settings_(read_original_graphics(preferences)) {
    if (settings_.preset != GameDetail::custom) {
        const auto preset = settings_.preset;
        settings_ = {};
        settings_.preset = preset;
    }
    basic_.layout = menu_selection_page(game, strings, "ID_OPTIONS_GRAPHICS");
    custom_.layout = menu_selection_page(game, strings, configure_id);
    configure_ = basic_.index(configure_id);
    auto display = basic_.layout.controls[configure_];
    display.id = display_id;
    display.label = "Display and effects";
    display.position.y += 80;
    basic_.layout.controls.push_back(std::move(display));

    const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
    const auto prepare = [&](Panel& panel) {
        if (panel.layout.background_template != "mainmenu_black")
            throw std::runtime_error("Unsupported graphics menu background");
        font.include(panel.layout.title);
        font.include(panel.layout.subtitle);
        panel.items.reserve(panel.layout.controls.size());
        for (auto& c : panel.layout.controls) {
            auto& item = panel.items.emplace_back();
            if (c.id == "ID_BACK" || c.id == "ID_DUMMY") c.label.clear();
            font.include(c.label);
            if (c.kind == "Text_Shower") continue;
            const bool check = c.kind == "Menu_Check_Box", radio = c.kind == "Menu_Radio_Button";
            if (!check && !radio && c.kind != "Menu_Button")
                throw std::runtime_error("Unsupported graphics control: " + c.id);
            const auto offset = vector3(offsets, check ? "check_box_label_offset" :
                                                radio ? "radio_button_label_offset" : "button_label_offset");
            item.offset = {offset.x, offset.y};
            const auto load = [&](const std::string& key, const MenuSprite*& normal, const MenuSprite*& focus) {
                if (!sprites.contains(key)) load_menu_sprites(sprites, game, key);
                normal = &sprites.at(key);
                if (c.id != "ID_DUMMY") focus = &sprites.at(key + "_focus");
            };
            load(c.mesh, item.normal, item.focused);
            if (check || radio) load(c.selected_mesh, item.checked, item.checked_focus);
            item.bounds = item.normal->bounds(position(c));
            // Checkbox meshes cover only the tick; include the label within its column.
            if (check) item.bounds.setWidth(338);
            item.enabled = c.id == "ID_BACK" || c.id == display_id;
        }
    };
    prepare(basic_);
    prepare(custom_);

    // B 443310/4434b0: the installed quality is a real radio selection,
    // not an extra choice.
    const auto quality = original_course_quality(game, settings_);
    const auto preset = [&](std::string_view id, GameDetail value) {
        const int index = basic_.index(id);
        auto& item = basic_.items[index];
        item.preset = value;
        item.enabled = true;
        item.selected = quality.preset == value;
        if (item.selected) basic_.focus = index;
    };
    preset("ID_GRAPHICS_QUALITY_SELECTION_LOW", GameDetail::low);
    preset("ID_GRAPHICS_QUALITY_SELECTION_STANDARD", GameDetail::standard);
    preset("ID_GRAPHICS_QUALITY_SELECTION_HIGH", GameDetail::high);
    preset("ID_GRAPHICS_QUALITY_SELECTION_VERY_HIGH", GameDetail::very_high);
    preset("ID_GRAPHICS_QUALITY_SELECTION_CUSTOM", GameDetail::custom);
    basic_.items[configure_].enabled = quality.preset == GameDetail::custom;

    // B 4438a0/443c10 and E 443890/443c00 map the four IDs in each
    // group to ordinals, regardless of the localized captions.
    const auto resolution = [&](std::string_view id, TextureResolution value) {
        auto& item = custom_.items[custom_.index(id)];
        item.resolution = value;
        item.enabled = true;
    };
    resolution("ID_TEXTURE_RESOLUTION_SELECTION_VERY_LOW", TextureResolution::very_low);
    resolution("ID_TEXTURE_RESOLUTION_SELECTION_LOW", TextureResolution::low);
    resolution("ID_TEXTURE_RESOLUTION_SELECTION_MEDIUM", TextureResolution::medium);
    resolution("ID_TEXTURE_RESOLUTION_SELECTION_HIGH", TextureResolution::high);
    const auto depth = [&](std::string_view id, TextureDepth value) {
        const int index = custom_.index(id);
        auto& item = custom_.items[index];
        item.depth = value;
        item.enabled = available(value);
        if (!item.enabled) {
            unavailable_ += unavailable_.empty() ? "Unavailable: " : ", ";
            unavailable_ += custom_.layout.controls[index].label;
        }
    };
    depth("ID_TEXTURE_DEPTH_SELECTION_8_BPP", TextureDepth::indexed);
    depth("ID_TEXTURE_DEPTH_SELECTION_16_BPP", TextureDepth::high_color);
    depth("ID_TEXTURE_DEPTH_SELECTION_24_BPP", TextureDepth::true_color);
    depth("ID_TEXTURE_DEPTH_SELECTION_COMPRESSED", TextureDepth::compressed);
    font.include(unavailable_);
    font.include(lighting_hint);
    font.include(override_hint);

    // The checkbox factories bind these five IDs to slots 0–4; slot 5
    // (fog) isn't placed in either supplied Advanced menu.
    const auto checkbox = [&](std::string_view id, std::optional<bool> OriginalGraphics::*field,
                              bool CourseQuality::*value) {
        auto& item = custom_.items[custom_.index(id)];
        item.toggle = field;
        item.quality_toggle = value;
        item.enabled = true;
    };
    checkbox("ID_SNOWFLAKES_LIT_CHECK_BOX", &OriginalGraphics::snowflakes_lit, &CourseQuality::snowflakes_lit);
    checkbox("ID_SNOWBOARD_TRAIL_CHECK_BOX", &OriginalGraphics::player_trail, &CourseQuality::player_trail);
    checkbox("ID_PLAYER_SHADOWS_CHECK_BOX", &OriginalGraphics::player_shadow, &CourseQuality::player_shadow);
    checkbox("ID_VOLUMETRIC_SHADOWS_CHECK_BOX", &OriginalGraphics::volumetric_shadows, &CourseQuality::volumetric_shadows);
    checkbox("ID_PLAYER_LIT_CHECK_BOX", &OriginalGraphics::player_lit, &CourseQuality::player_lit);
}

void DetailMenu::refresh_custom() {
    const auto quality = original_course_quality(game_, settings_);
    for (int i = 0; i < int(custom_.items.size()); ++i) {
        auto& item = custom_.items[i];
        if (item.resolution) {
            item.selected = item.resolution == quality.textures.resolution;
            if (item.selected) custom_.focus = i;
        } else if (item.depth) {
            item.selected = item.depth == quality.textures.depth;
        } else if (item.quality_toggle) {
            item.selected = quality.*item.quality_toggle;
        }
    }
}

void DetailMenu::save_settings() {
    save_original_graphics(preferences_, settings_);
    preferences_.sync();
    if (preferences_.status() != QSettings::NoError) throw std::runtime_error("Cannot save graphics detail");
}

QRectF DetailMenu::focus_bounds(int index) const {
    const auto& items = panel().items;
    if (index < 0 || index >= int(items.size()) || !items[index].enabled) return {};
    return items[index].bounds;
}

int DetailMenu::hit(QPointF point) const {
    for (int i = int(panel().items.size()) - 1; i >= 0; --i)
        if (focus_bounds(i).contains(point)) return i;
    return -1;
}

int DetailMenu::navigate(int from, int dx, int dy) const {
    return menu_neighbor(from, dx, dy, int(panel().items.size()), [&](int i) { return focus_bounds(i); });
}

void DetailMenu::draw(QPainter& painter, int focus, double, bool) const {
    const auto& current = panel();
    bool lighting_off = false;
    for (int i = 0; i < int(current.items.size()); ++i) {
        const auto& c = current.layout.controls[i];
        const auto& item = current.items[i];
        const auto pos = position(c);
        if (!item.normal) {
            font_.draw(painter, pos, c.label, c.scale, c.width);
            continue;
        }
        if (item.toggle == &OriginalGraphics::player_lit) lighting_off = !item.selected;
        const bool dim = !item.enabled && c.id != "ID_DUMMY";
        if (dim) {
            painter.save();
            painter.setOpacity(.38);
        }
        const bool hot = item.enabled && i == focus;
        const auto* sprite = item.selected ? (hot ? item.checked_focus : item.checked)
                                           : (hot ? item.focused : item.normal);
        sprite->draw(painter, pos);
        font_.draw(painter, pos + item.offset, c.label, 1, item.bounds.width() - item.offset.x() - 14);
        if (dim) painter.restore();
    }
    if (advanced_) {
        font_.draw(painter, {190, 373}, unavailable_, .82f, 720);
        font_.draw(painter, {190, 406}, override_hint, .82f, 720);
        if (lighting_off) font_.draw(painter, {190, 439}, lighting_hint, .82f, 720);
    }
}

DetailMenu::Action DetailMenu::choose(int index) {
    if (focus_bounds(index).isEmpty()) return Action::update;
    const auto& c = page().controls[index];
    if (c.id == "ID_BACK") return back();
    if (c.id == display_id) return Action::modern;
    if (c.id == configure_id) {
        refresh_custom();
        advanced_ = true;
        return Action::page;
    }
    auto& current = advanced_ ? custom_ : basic_;
    auto& item = current.items[index];
    if (item.toggle) {
        item.selected = !item.selected;
        settings_.preset = GameDetail::custom;
        settings_.*item.toggle = item.selected;
        // B 4462a0/4463a0 save the changed flag in the selection callback.
        save_settings();
    } else if (!item.selected) {
        int next_focus = index;
        if (!advanced_) {
            const auto previous = settings_.preset;
            settings_ = {};
            const bool custom = item.preset == GameDetail::custom;
            if (custom) {
                // US 44374b/44375d, EU 44373b/44374d: enable Configure and
                // save the active detail state without loading another preset.
                settings_.custom_base = previous == GameDetail::installed ?
                    original_course_quality(game_, settings_).preset : previous;
                next_focus = configure_;
            }
            settings_.preset = item.preset;
            basic_.items[configure_].enabled = custom;
        } else {
            settings_.preset = GameDetail::custom;
            if (item.resolution) settings_.resolution = item.resolution;
            if (item.depth) settings_.depth = item.depth;
        }
        for (int i = 0; i < int(current.items.size()); ++i)
            if (current.layout.controls[i].group == c.group) current.items[i].selected = i == index;
        current.focus = next_focus;
        save_settings();
        if (next_focus != index) return Action::refocus;
    }
    return Action::update;
}

DetailMenu::Action DetailMenu::back() {
    if (!advanced_) return Action::back;
    advanced_ = false;
    basic_.focus = configure_;
    return Action::page;
}
} // namespace boarder

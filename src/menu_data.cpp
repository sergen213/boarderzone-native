#include "menu_data.hpp"
#include "grandma_literal.hpp"
#include "world_config.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr auto directory = "supreme/main_menu/main_menu/";
bool supported_menu_language(std::string_view language) {
    return language == "english" || language == "finnish" || language == "french" || language == "german";
}
std::string menu_catalog_key(std::string_view language) {
    constexpr std::string_view root = directory, suffix = "/menu_strings.txt";
    std::string key;
    key.reserve(root.size() + language.size() + suffix.size());
    key.append(root).append(language).append(suffix);
    return key;
}
std::string selected_menu_language(const Installation& game) {
    if (const char* selected = std::getenv("BZ_MENU_LANGUAGE"); selected && supported_menu_language(selected))
        return selected;
    if (auto saved = saved_language_line(game)) {
        if (saved->ends_with('\r')) saved->pop_back();
        for (char& c : *saved)
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (supported_menu_language(*saved)) return std::move(*saved);
    }
    return "english";
}
// SR_UIT 1000e9a3 measures a row by the 'A' glyph on the Frnk plane.
constexpr double line_height = 32;
std::ifstream open_menu(const fs::path& file) {
    if (fs::file_size(file) > 2 * 1024 * 1024) throw std::runtime_error("Menu file too large: " + file.string());
    std::ifstream input(file);
    if (!input) throw std::runtime_error("Cannot read menu: " + file.string());
    return input;
}
bool menu_id_character(char byte) {
    return byte == '_' || (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
           (byte >= '0' && byte <= '9');
}

bool read_sequence_id(std::istream& input, std::string& id) {
    char byte;
    if (!(input >> byte) || byte != '"') return false;
    while (input.get(byte)) {
        if (byte == '"') return id.starts_with("ID_");
        if (byte == '\\') {
            if (!input.get(byte)) return false;
            byte = grandma_escaped_byte(byte, [&] { return input.peek(); }, [&] { input.get(); });
        }
        // A child ID names a layout resource; decoded escapes cannot add path
        // separators, control characters, or additional script punctuation.
        if (!menu_id_character(byte)) return false;
        id += byte;
    }
    return false;
}

std::string_view trim(std::string_view line) {
    const auto begin = line.find_first_not_of(" \t\r\n");
    if (begin == line.npos) return {};
    return line.substr(begin, line.find_last_not_of(" \t\r\n") - begin + 1);
}
MenuPreviewBox read_preview_box(std::string_view source, glm::vec3 location, const fs::path& file) {
    const auto invalid = [&] { throw std::runtime_error("Invalid preview bounds: " + file.string()); };
    const auto symbol = [&](char expected) {
        if (!source.starts_with(expected)) invalid();
        source = trim(source.substr(1));
    };
    const auto corner = [&] {
        symbol('{');
        glm::vec3 point;
        for (int axis = 0; axis < 3; ++axis) {
            if (axis) symbol(',');
            if (source.empty()) invalid();
            if (source.starts_with('+') && !source.starts_with("+-")) source.remove_prefix(1);
            const auto end = source.data() + source.size();
            const auto parsed = std::from_chars(source.data(), end, point[axis]);
            if (parsed.ec != std::errc{} || !std::isfinite(point[axis])) invalid();
            source = trim(source.substr(parsed.ptr - source.data()));
        }
        symbol('}');
        return point;
    };

    symbol('{');
    MenuPreviewBox box;
    box.minimum = corner();
    symbol(',');
    box.maximum = corner();
    symbol(',');
    symbol('{');
    for (int axis = 0; axis < 3; ++axis) {
        if (axis) symbol(',');
        if (source.starts_with('-')) {
            symbol('-'); // A disabled axis keeps both authored coordinates.
        } else {
            symbol("XYZ"[axis]);
            // UIT 10004220/10003cc0 move the box without resizing it.
            // HTL 100057a0 adds and subtracts before storing the new maximum.
            box.maximum[axis] = float(double(location[axis]) + box.maximum[axis] - box.minimum[axis]);
            box.minimum[axis] = location[axis];
        }
    }
    symbol('}');
    symbol('}');
    symbol('}');
    symbol(';');
    if (!source.empty()) invalid();
    return box;
}

// Outer page records contain a Null_Render bounding box in a different,
// unbalanced dialect. Only the inner property and mesh records are settings.
Settings fields(std::ifstream& input, const fs::path& file) {
    std::string source;
    for (std::string line; std::getline(input, line);) {
        if (trim(line) == "};") return parse_settings(file, source);
        source += line;
        source += '\n';
    }
    throw std::runtime_error("Truncated menu record: " + file.string());
}
std::string label(const MenuStrings& strings, const std::string& id) {
    if (id.empty()) return {};
    const auto entry = strings.find(id);
    return entry == strings.end() ? std::string{} : entry->second;
}
} // namespace

MenuHeadlines menu_headlines(const Installation& game) {
    const auto settings = read_settings(game.require("supreme/main_menu/main_menu/headlines.txt"));
    // Main_Menu EU 10031be0 / US 10031bf0 initialize each bound field before reading the file.
    return {vector3(settings, "title_pos", glm::vec3(0)),
            vector3(settings, "subtitle_pos", glm::vec3(0)),
            number(settings, "title_scale", 1.0f),
            number(settings, "subtitle_scale", 1.2f)};
}

const fs::path* menu_language_catalog(const Installation& game, std::string_view language) {
    if (!supported_menu_language(language)) return nullptr;
    const auto& files = game.files();
    const auto file = files.find(menu_catalog_key(language));
    return file == files.end() ? nullptr : &file->second;
}

std::string menu_language(const Installation& game) {
    auto language = selected_menu_language(game);
    game.require(menu_catalog_key(language));
    return language;
}

MenuStrings menu_strings(const Installation& game) {
    // Main_Menu US 1002cd70/1002d200 and EU 1002cd60/1002d1f0 load only
    // the selected language and report a catalog open failure, not English.
    const auto& file = game.require(menu_catalog_key(selected_menu_language(game)));
    auto input = open_menu(file);
    constexpr auto until_end = std::numeric_limits<std::streamsize>::max();

    MenuStrings strings;
    while (input) {
        // HMG_Legacy's Word skips slash comments and consumes the delimiter
        // after the identifier. Segment then scans for a brace or semicolon.
        std::string name;
        bool in_word = false;
        char c;
        while (input.get(c)) {
            if (c == '/') {
                input.ignore(until_end, '\n');
                in_word = false;
            } else if (menu_id_character(c)) {
                name += c;
                in_word = true;
            } else if (in_word) break;
        }
        if (name.empty()) break;
        while (input.get(c) && c != '{' && c != ';') {}

        // Main_Menu US 1002d200 / EU 1002d1f0 keep the first exact spelling.
        auto [entry, inserted] = strings.try_emplace(std::move(name));
        if (!input || c != '{') continue;
        unsigned depth = 1;
        while (input.get(c)) {
            if (c == '{') ++depth;
            else if (c == '}' && --depth == 0) break;
            // No quote or backslash escapes. The Windows text stream only
            // normalizes CRLF, including within a multiline label.
            if (inserted && (c != '\r' || input.peek() != '\n')) entry->second += c;
        }
        if (depth != 0) throw std::runtime_error("Unterminated menu caption: " + file.string());
        // A missing semicolon consumes up to the next one, even across records.
        input.ignore(until_end, ';');
    }
    return strings;
}

MenuStrings menu_captions(const Installation& game) {
    // Main_Menu US 1002d4bd / EU 1002d4ad inserts std::ends before copying
    // the localized string. SR_UIT paints that byte too. Keep this out of
    // the raw string table, user input and labels generated by the host.
    auto captions = menu_strings(game);
    for (auto& [id, caption] : captions)
        if (!caption.empty()) caption += '\0';
    return captions;
}

RaceLoading race_loading(const MenuStrings& strings, std::string course, std::string_view event_id) {
    // B 447f90 / EU 447f80 use the authored spelling, including the fixed
    // Easy component for ramps and pipes. The resource index uses lower case.
    constexpr std::string_view levels = "data/levels/";
    if (course_mode(course) == CourseMode::Preview) throw std::runtime_error("Not a race course: " + course);
    const auto directory = course_content_directory(course);
    std::string key = "TEXT_ID";
    for (auto start = levels.size(); start < directory.size();) {
        const auto end = directory.find('/', start);
        key += '_';
        const auto initial = directory[start];
        key += initial >= 'a' && initial <= 'z' ? char(initial - 'a' + 'A') : initial;
        key.append(directory, start + 1, end - start - 1);
        start = end + 1;
    }

    // The loading localizer returns the empty string for missing entries.
    const auto phrase = [&](const std::string& id) -> std::string_view {
        const auto it = strings.find(id);
        return it == strings.end() ? std::string_view{} : std::string_view(it->second);
    };
    const auto caption = [&](const std::string& prefix, const std::string& name) {
        std::string result(phrase(prefix));
        result += ' ';
        result += phrase(name);
        return result;
    };
    return {std::move(course), caption("TEXT_ID_LOADING", key),
            caption("TEXT_ID_GET_READY_FOR", std::string(event_id))};
}

MenuPage menu_page(const Installation& game, const MenuStrings& strings, std::string_view id) {
    const auto& file = game.require(std::string(directory) + std::string(id) + ".txt");
    auto input = open_menu(file);
    MenuPage page;
    std::string line;
    auto expect = [&](std::string_view record) {
        if (!std::getline(input, line) || trim(line) != record)
            throw std::runtime_error("Expected " + std::string(record) + " in " + file.string());
    };
    expect("Main_Menu_Page {");
    expect("Main_Menu_Page {");
    const auto header = fields(input, file);
    if (text(header, "name") != id || resource_key(text(header, "background_template")) != "mainmenu_black")
        throw std::runtime_error("Unsupported menu template: " + file.string());
    page.title = label(strings, text(header, "title_id"));
    page.subtitle = label(strings, text(header, "subtitle_id", ""));
    while (std::getline(input, line)) {
        if (trim(line) != "Menu_Button {") continue;
        expect("Menu_Button {");
        const auto button = fields(input, file);
        expect("Sr_Mesh_Plane_Render {");
        const auto mesh = fields(input, file);
        expect("};");
        const auto action = text(button, "name");
        const auto point = vector3(button, "location");
        if (page.buttons.size() == 128 || point.x < 0 || point.x >= 1024 || point.y < 0 || point.y >= 768)
            throw std::runtime_error("Invalid menu layout: " + file.string());
        page.buttons.push_back({action, resource_key(text(mesh, "name")), label(strings, action), {point.x, point.y}});
    }
    std::ranges::stable_sort(page.buttons, {}, [](const MenuButton& button) { return button.position.y; });
    if (std::ranges::none_of(page.buttons, [](const auto& button) { return button.action != "ID_DUMMY"; }))
        throw std::runtime_error("No selectable controls: " + file.string());
    return page;
}

bool MenuSelectionControl::selectable() const {
    return kind == "Menu_Button" || kind == "Menu_Radio_Button" || kind == "Track_Radio_Button" ||
           kind == "Menu_Check_Box" || kind == "Prev_Next_Button" || kind == "Menu_Text_Field" ||
           kind == "Menu_Selection_List";
}

MenuListRows MenuSelectionControl::list_rows(int plate_height) const {
    const double step = line_height * (1 + double(line_gap.y));
    if (kind != "Menu_Selection_List" || (item_type != "Player" && item_type != "Joined Net Player" &&
        item_type != "Netgame" && item_type != "Server") || max_visible < 1 || step <= 0 || plate_height < line_height)
        throw std::runtime_error("Invalid menu list: " + id);
    // The network pickers request 15 rows on a 416-unit List_Plain.
    // Only page through complete glyphs, including the last hit target.
    const double fits = 1 + std::floor((plate_height - line_height) / step);
    return {line_height * line_gap.x, step, int(std::min(double(max_visible), fits))};
}

void MenuListRows::select(int current, int size) {
    selected = size > 0 ? std::clamp(current, 0, size - 1) : -1;
    // Main_Menu 10015680 aligns to the selected item's page. Keep the last
    // page nonempty at exact multiples, unlike UIT's overshoot at 10016040.
    const int page = selected < 0 ? 0 : selected / capacity * capacity;
    if (page != first || size != count) hovered = -1;
    first = page;
    count = size;
    visible = std::min(capacity, count - first);
}

void MenuListRows::replace(int current, int size) {
    // UIT 100152b0 destroys both row pointers on replacement. A surviving
    // selection is supplied by the owner using the entry's identity.
    hovered = -1;
    select(current, size);
}

bool MenuListRows::press(int index) {
    // UIT 10015b10 only changes selection for a different displayed row.
    // Consume a repeat press as well so release won't activate the row.
    if (!contains(index)) return false;
    if (index != selected) selected = index;
    return true;
}

bool MenuListRows::step(int from, bool forward) {
    if (selected < 0) return false;
    const int anchor = contains(from) ? from : selected;
    const int next = anchor + (forward ? 1 : -1);
    // Native row navigation traverses the nonwrapping list (UIT
    // 10015fe0/10016040) and lets focus leave at either end.
    if (next < 0 || next >= count) return false;
    hovered = -1;
    select(next, count);
    return true;
}

void MenuListRows::cycle(bool forward) {
    if (selected < 0) return;
    // Main_Menu 1000dca0: the authored Prev/Next buttons cycle items, not
    // list pages. The new item's ordinal determines its page.
    const int next = forward ? (selected == count - 1 ? 0 : selected + 1)
                             : (selected == 0 ? count - 1 : selected - 1);
    select(next, count);
}

int MenuListRows::hit(double y) const {
    // UIT 10015490/100108b0 tests vertical spans in file order. Negative gaps can
    // overlap, so the earlier line wins the shared part of two spans.
    for (int row = 0; row < visible; ++row) {
        const double top = row * step_y;
        if (y < top) break;
        if (y <= top + line_height) return first + row;
    }
    return -1;
}

std::string MenuSelectionControl::track_texture(bool down, std::string_view active_environment) const {
    if (kind != "Track_Radio_Button") return {};
    // The Hall of Fame leaves its trick venues blank to follow the environment
    // group. Standalone ramp and halfpipe selectors specify fixed venues.
    std::string_view venue = environment;
    if (!active_environment.empty() && (type == "Tracks" || venue.empty())) venue = active_environment;
    if (venue.empty()) return {};
    std::string path = "data/levels/";
    path.append(venue).append("/").append(type).append("/").append(level);
    path += down ? "/menu_texture_down.tga" : "/menu_texture_normal.tga";
    return resource_key(path);
}

glm::vec3 MenuPreviewBox::center() const {
    // Main_Menu 1000fc60 averages the located corners, with one float store
    // after the add and multiply in HTL 10002110.
    return glm::vec3((glm::dvec3(minimum) + glm::dvec3(maximum)) * 0.5);
}

MenuSelectionPage menu_selection_page(const Installation& game, const MenuStrings& strings, std::string_view id) {
    const auto& file = game.require(std::string(directory) + std::string(id) + ".txt");
    auto input = open_menu(file);
    std::string line;
    auto next = [&]() -> std::string_view {
        while (std::getline(input, line)) {
            const auto record = trim(line);
            if (!record.empty() && !record.starts_with("//")) return record;
        }
        return {};
    };
    auto expect = [&](std::string_view record) {
        if (next() != record) throw std::runtime_error("Expected " + std::string(record) + " in " + file.string());
    };
    auto null_render = [&]() {
        // The box closes the render record on its own line, unlike a mesh.
        const auto box = next();
        if (!box.starts_with("{{") || !box.ends_with("}}};"))
            throw std::runtime_error("Invalid menu bounds: " + file.string());
    };
    auto mesh = [&]() {
        const auto name = resource_key(text(fields(input, file), "name"));
        if (name.empty()) throw std::runtime_error("Unnamed menu mesh: " + file.string());
        return name;
    };

    const bool dialog = id == "ID_ARE_YOU_SURE_DIALOG" || id == "ID_SAVE_ATTACK_PLR_DIALOG";
    const bool overlay = id == "ID_IN_GAME_RESULTS";
    const bool network_results = id == "ID_MULTIPLAYER_NETWORK_RACE_RESULTS" ||
                                 id == "ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS";
    const bool race_picker = id == "ID_MULTIPLAYER_NETWORK_RACE_CHOOSE_RACE_TO_JOIN";
    const auto record_type = dialog ? "Menu_Dialog {" : "Main_Menu_Page {";
    expect(record_type);
    expect(record_type);
    const auto header = fields(input, file);
    if (text(header, "name") != id) throw std::runtime_error("Wrong menu page: " + file.string());
    MenuSelectionPage page;
    if (dialog) {
        const auto origin = vector3(header, "location");
        if (origin.x < 0 || origin.x >= 1024 || origin.y < 0 || origin.y >= 768)
            throw std::runtime_error("Invalid dialog location: " + file.string());
        page.position = {origin.x, origin.y};
        expect("Sr_Mesh_Plane_Render {");
        page.mesh = mesh();
    } else {
        // Network result pages carry real buttons but may omit the entire
        // title/background binding, or supply explicit empty strings.
        const auto background = overlay || network_results ? text(header, "background_template", "")
                                                           : text(header, "background_template");
        if (!background.empty()) page.background_template = resource_key(background);
        page.title_id = network_results ? text(header, "title_id", "") : text(header, "title_id");
        page.subtitle_id = text(header, "subtitle_id", "");
        // Main_Menu EU 10028310 / US 10028320 localize both headings before setting them.
        page.title = label(strings, page.title_id);
        page.subtitle = label(strings, page.subtitle_id);
        expect("Null_Render {");
        null_render();
    }
    expect("};");

    for (auto record = next(); !record.empty(); record = next()) {
        // The in-game standings are drawn over the race, not a selectable
        // page. Both editions close the outer container after the table.
        if (overlay && record == "};" && next().empty()) break;
        if (!record.ends_with(" {") || page.controls.size() == 128)
            throw std::runtime_error("Invalid selector record: " + file.string());
        auto& control = page.controls.emplace_back();
        control.kind = record.substr(0, record.size() - 2);
        expect(control.kind + " {");
        const auto data = fields(input, file);
        control.id = text(data, "name");
        const auto point = vector3(data, "location");
        if (point.x < 0 || point.x >= 1024 || point.y < 0 || point.y >= 768)
            throw std::runtime_error("Invalid menu layout: " + file.string());
        control.position = {point.x, point.y};
        control.depth = point.z;

        // Editor labels can contain stale translations and undefined-ID messages.
        // Preview captions and ghost cells instead get their text from game state.
        const auto& kind = control.kind;
        if (kind == "Text_Shower") {
            control.label = label(strings, control.id);
            control.scale = number(data, "scale");
            control.width = number(data, "width");
            // The earlier race picker predates the caption edge vectors.
            control.left_edge = race_picker ? vector3(data, "left_edge", {}) : vector3(data, "left_edge");
            control.right_edge = race_picker ? vector3(data, "right_edge", {}) : vector3(data, "right_edge");
        } else if (kind == "Keyboard_Configurer") {
            // Unlike a radio button these are adjacent planes, each with its own focus state.
            control.mesh = resource_key(text(data, "name_mesh"));
            control.plate_mesh = resource_key(text(data, "code_mesh"));
            control.line_gap = vector3(data, "gap");
            if (control.mesh.empty() || control.plate_mesh.empty())
                throw std::runtime_error("Missing keyboard row mesh: " + file.string());
            expect("Null_Render {");
            null_render();
            expect("};");
            continue;
        } else if (kind == "Menu_Text_Field") {
            // Character pages supply the current player's name at runtime.
            control.label = label(strings, control.id);
        } else if (kind == "Menu_Results_Shower" || kind == "Menu_Selection_List") {
            const bool list = kind == "Menu_Selection_List";
            if (list && (race_picker || id == "ID_MULTIPLAYER_NETWORK_RACE_START_GAME"))
                control.line_gap = vector3(data, "item_gap", {});
            else
                control.line_gap = vector3(data, list ? "item_gap" : "line_gap");
            if (list) {
                control.item_type = text(data, "item_type");
                if (control.item_type.empty() || control.line_gap.y <= -1)
                    throw std::runtime_error("Invalid selection list: " + file.string());
            }
            const auto visible = number(data, list ? "visible_items" : "max_visible");
            if (visible < 1 || visible != std::trunc(visible) || double(visible) > std::numeric_limits<int>::max())
                throw std::runtime_error("Invalid visible row count: " + file.string());
            control.max_visible = static_cast<int>(visible);
        } else if (kind == "Character_Shower") {
            control.orientation = vector3(data, "orientation");
            control.rot_speed = vector3(data, "rot_speed");
            control.offset = vector3(data, "offset");
            control.bone_speed = number(data, "bone_speed");
        } else if (kind == "Board_Shower") {
            // Main_Menu 1002a511 overwrites these after parsing.
            for (const auto* key : {"ring_radius", "ring_center_z_offset", "ring_x_rot", "ring_rotation_speed"})
                if (const auto* field = find_setting(data, key)) number(*field);
        } else if (kind == "Prev_Next_Button") {
            control.item_type = text(data, "item_type");
            const auto direction = number(data, "direction");
            if (direction != 0 && direction != 1)
                throw std::runtime_error("Invalid menu direction: " + file.string());
            control.direction = static_cast<int>(direction);
        } else if (kind != "Board_Logo") {
            if (!control.selectable() && kind != "Quality_Bar")
                throw std::runtime_error("Unsupported selector control: " + kind);
            control.label = label(strings, control.id);
            if (kind == "Quality_Bar") control.property = text(data, "property");
            if (kind == "Menu_Radio_Button" || kind == "Track_Radio_Button") control.group = text(data, "group");
            if (kind == "Track_Radio_Button") {
                control.environment = text(data, "environment");
                control.type = text(data, "type");
                control.level = text(data, "level");
            }
        }

        constexpr auto plane = "Sr_Mesh_Plane_Render {";
        if (kind == "Track_Radio_Button") {
            expect(plane);
            control.plate_mesh = mesh();
        }
        if (kind == "Track_Radio_Button" || kind == "Menu_Radio_Button" || kind == "Menu_Check_Box") {
            expect(plane);
            control.selected_mesh = mesh();
        }
        const auto render = next();
        if (kind == "Character_Shower" || kind == "Board_Shower") {
            if (render != "Null_Render {") throw std::runtime_error("Expected preview bounds: " + file.string());
            control.preview_box = read_preview_box(next(), point, file);
        } else if (render == plane) control.mesh = mesh();
        else if (render == "Null_Render {" && (kind == "Text_Shower" || kind == "Menu_Results_Shower"))
            null_render();
        else throw std::runtime_error("Invalid selector render: " + file.string());
        expect("};");
    }
    if (overlay) {
        if (page.controls.size() != 1 || page.controls.front().kind != "Menu_Results_Shower")
            throw std::runtime_error("Expected in-game results table: " + file.string());
    } else if (std::ranges::none_of(page.controls, &MenuSelectionControl::selectable)) {
        throw std::runtime_error("No selectable controls: " + file.string());
    }
    return page;
}

std::vector<std::string> menu_sequence(const Installation& game, std::string_view action) {
    const auto& file = game.require(std::string(directory) + "sequences/" + std::string(action) + ".txt");
    auto input = open_menu(file);
    std::vector<std::string> steps;
    char token;
    if (input >> token && token == '{') {
        do {
            std::string id;
            // Both 433610 constructors read a Grandma literal before appending each child.
            if (steps.size() == 128 || !read_sequence_id(input, id) || !(input >> token)) break;
            steps.push_back(std::move(id));
            if (token == '}' && (input >> std::ws).eof()) return steps;
        } while (token == ',');
    }
    throw std::runtime_error("Malformed menu sequence: " + file.string());
}

namespace {
// The launcher draws translations only. Inspection can count general
// transforms and lights without flattening a 3D scene to a menu.
VueSummary read_vue(const fs::path& file, MenuTracks* tracks) {
    auto input = open_menu(file);
    VueSummary summary;
    std::string command;
    unsigned version;
    auto scalar = [&] {
        float value;
        if (!(input >> value) || !std::isfinite(value) || std::abs(value) > 100000)
            throw std::runtime_error("Invalid VUE coordinate: " + file.string());
        return value;
    };
    const auto skip_record_tail = [&] {
        input.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    };
    const auto camera = [&] {
        for (int i = 0; i < 6; ++i) scalar();
        skip_record_tail();
        ++summary.cameras;
    };
    input >> command;
    if (!tracks && command == "camera") {
        // Data/Main_Menu/Old/camera.vue is a camera record with no frame or version.
        camera();
        if (input >> command) throw std::runtime_error("Trailing standalone camera data");
        return summary;
    }
    if (command != "VERSION" || !(input >> version) || version != 202)
        throw std::runtime_error("Expected a VUE 202 template: " + file.string());
    while (input >> command) {
        if (command == "frame") {
            unsigned index;
            if (!(input >> index) || index >= 4096) throw std::runtime_error("Invalid VUE frame index");
            if (!summary.frames && !tracks) summary.first_frame = index;
            if (index != summary.first_frame + summary.frames)
                throw std::runtime_error("Expected consecutive VUE frames");
            ++summary.frames;
        } else if (command == "transform" && summary.frames) {
            std::string mesh;
            // The opening byte is consumed even on the unquoted path.
            // Inside quotes, a backslash is an ordinary name byte.
            const auto opening = (input >> std::ws).get();
            if (opening == '"' ? !std::getline(input, mesh, '"') || input.eof() : !(input >> mesh))
                throw std::runtime_error("Invalid VUE mesh");
            for (int i = 0; i < 9; ++i)
                if (scalar() != (i % 4 == 0 ? 1.f : 0.f) && tracks)
                    throw std::runtime_error("Expected a translation-only menu template");
            const float x = scalar();
            scalar(); // depth, drawn in layer order
            const float y = -scalar();
            if (tracks) {
                auto& samples = (*tracks)[std::move(mesh)];
                if (tracks->size() > 128) throw std::runtime_error("Too many VUE tracks");
                samples.emplace_back(x, y);
            }
            skip_record_tail();
            ++summary.transforms;
        } else if (command == "camera" && summary.frames) {
            camera();
        } else if (!tracks && command == "light" && summary.frames) {
            std::string name;
            if (!(input >> std::quoted(name)) || name.empty()) throw std::runtime_error("Invalid VUE light");
            for (int i = 0; i < 6; ++i) scalar();
            ++summary.lights;
        } else throw std::runtime_error("Unsupported VUE command: " + command);
    }
    if (!summary.frames) throw std::runtime_error("Empty VUE template");
    return summary;
}
} // namespace

MenuTracks menu_tracks(const fs::path& file) {
    MenuTracks tracks;
    read_vue(file, &tracks);
    return tracks;
}

VueSummary inspect_vue(const fs::path& file) {
    return read_vue(file, nullptr);
}
} // namespace boarder

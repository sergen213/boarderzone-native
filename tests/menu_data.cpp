#include "menu_data.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;
struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-menu-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create menu fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }
};
void reject(auto action) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted malformed menu data");
}
void selectors() {
    Directory temp;
    const auto directory = temp.root / "Supreme/Main_Menu/Main_Menu";
    fs::create_directories(directory);
    const auto file = directory / "ID_PICK.txt";
    const std::string header = R"(Main_Menu_Page {
Main_Menu_Page {
name = "ID_PICK";
background_template = "Pick_Background";
title_id = "ID_TITLE";
subtitle_id = "ID_UNTRANSLATED";
};
Null_Render {
{{0,0,0},{0,0,0},{X,Y,-}}};
};
)";
    const std::string track = R"(Track_Radio_Button {
Track_Radio_Button {
name = "ID_COURSE";
location = {160,247.68,0};
group = "ID_TRACK";
label = "editor text";
environment = "Mountain";
type = "Tracks";
level = "Easy";
};
Sr_Mesh_Plane_Render {
name = "Plate";
};
Sr_Mesh_Plane_Render {
name = "Lit";
};
Sr_Mesh_Plane_Render {
name = "Normal";
};
};
)";
    std::ofstream(file) << header << track << R"(Text_Shower {
Text_Shower {
name = "TEXT_ID_GHOST_0_TIME";
location = {100,80,0};
scale = 0.9;
width = 450;
left_edge = {0.125,0,0};
right_edge = {0,0,0};
};
Null_Render {
{{100,80,0},{150,100,0},{X,Y,-}}};
};
Prev_Next_Button {
Prev_Next_Button {
name = "Board_Next";
location = {200,120,0};
item_type = "Board";
direction = 1;
};
Sr_Mesh_Plane_Render {
name = "Arrow_Right";
};
};
)";
    const Installation game(temp.root);
    const MenuStrings strings{{"ID_TITLE", "Pick"}, {"ID_COURSE", "Beginner"}};
    const auto page = menu_selection_page(game, strings, "ID_PICK");
    const auto& course = page.controls.at(0);
    const auto& time = page.controls.at(1);
    const auto& arrow = page.controls.at(2);
    if (page.background_template != "pick_background" || page.title != "Pick" ||
        !page.subtitle.empty() || page.subtitle_id != "ID_UNTRANSLATED" ||
        course.id != "ID_COURSE" || course.label != "Beginner" || course.group != "ID_TRACK" ||
        course.environment != "Mountain" || course.type != "Tracks" || course.level != "Easy" ||
        course.mesh != "normal" || course.selected_mesh != "lit" || course.plate_mesh != "plate" ||
        course.position.y != 247.68f || !course.selectable())
        throw std::logic_error("Lost selector course or mesh bindings");
    if (course.track_texture(false) != "data/levels/mountain/tracks/easy/menu_texture_normal.tga" ||
        course.track_texture(true, "Valley") != "data/levels/valley/tracks/easy/menu_texture_down.tga")
        throw std::logic_error("Track preview did not follow the selected environment");
    if (time.selectable() || time.id != "TEXT_ID_GHOST_0_TIME" || !time.label.empty() ||
        !time.mesh.empty() || time.left_edge.x != 0.125f || time.width != 450 || time.scale != 0.9f ||
        !arrow.selectable() || arrow.item_type != "Board" || arrow.direction != 1 || arrow.mesh != "arrow_right")
        throw std::logic_error("Wrong selector caption or navigation");
    std::ofstream(file) << header << track << R"(Board_Shower {
Board_Shower {
name = "Board";
location = {300,350,0};
};
Null_Render {
{{300,350,0},{300,350,0},{X,Y,-}}};
};
)";
    const auto preview = menu_selection_page(game, strings, "ID_PICK");
    if (preview.controls.at(1).position.y != 350 || preview.controls.at(1).selectable())
        throw std::logic_error("Omitted ring fields disabled the board preview anchor");
    const std::string keyboard = R"(Keyboard_Configurer {
Keyboard_Configurer {
name = "Bindings";
location = {220,225,0};
name_mesh = "Action";
code_mesh = "Key";
gap = {-0.125,0,0};
};
Null_Render {
{{220,225,0},{830,267,0},{X,Y,-}}};
};
)";
    std::ofstream(file) << header << keyboard << track;
    const auto keys = menu_selection_page(game, strings, "ID_PICK");
    const auto& row = keys.controls.at(0);
    if (row.mesh != "action" || row.plate_mesh != "key" || row.line_gap.x != -0.125f ||
        row.position.y != 225 || keys.controls.at(1).id != "ID_COURSE")
        throw std::logic_error("Lost keyboard columns or swallowed the following control");
    std::ofstream(file) << header << keyboard.substr(0, keyboard.find("Null_Render")) << track;
    reject([&] { menu_selection_page(game, strings, "ID_PICK"); });
    std::ofstream(file) << header << track.substr(0, track.rfind("Sr_Mesh_Plane_Render")) << "};\n";
    reject([&] { menu_selection_page(game, strings, "ID_PICK"); });

    auto player_list = [&](std::string_view count, std::string_view gap, std::string_view type) {
        std::ofstream(file) << header << "Menu_Selection_List {\nMenu_Selection_List {\n"
            << "name = \"Player1_List\";\nlocation = {160,144,0};\nitem_type = \"" << type << "\";\n"
            << "visible_items = " << count << ";\nitem_gap = " << gap << ";\n};\n"
            << "Sr_Mesh_Plane_Render {\nname = \"List_Plain\";\n};\n};\n";
        return menu_selection_page(game, strings, "ID_PICK");
    };
    const auto chooser = player_list("13", "{0.1,-0.2,0}", "Player");
    const auto& list = chooser.controls.at(0);
    if (!list.selectable() || list.id != "Player1_List" || list.item_type != "Player" ||
        list.position != glm::vec2(160,144) || list.max_visible != 13 || list.mesh != "list_plain" ||
        list.line_gap != glm::vec3(.1f,-.2f,0))
        throw std::logic_error("Lost player list navigation or spacing");
    auto profiles = list.list_rows(416);
    profiles.select(12, 15);
    if (profiles.hit(30) != 0 || profiles.hit(330) != 12 || profiles.hit(360) != -1)
        throw std::logic_error("Overlapping player rows changed hit priority or page size");
    for (const auto* type : {"Server", "Netgame", "Joined Net Player"}) {
        const auto picker = player_list("15", "{0,0,0}", type);
        const auto& control = picker.controls.at(0);
        auto rows = control.list_rows(416);
        rows.select(12, 15);
        if (rows.hit(415) != 12 || rows.hit(417) != -1)
            throw std::logic_error("Network list left a clipped row active");
        rows.select(13, 15);
        if (rows.hit(1) != 13 || rows.hit(33) != 14 || rows.hit(65) != -1)
            throw std::logic_error("Network list did not page to the remaining two entries");
        rows.select(0, 0);
        if (rows.selected != -1 || rows.hit(1) != -1)
            throw std::logic_error("Empty list kept its old selection");
        auto tall = control.list_rows(480);
        tall.select(14, 15);
        if (tall.hit(479) != 14) throw std::logic_error("Full size list lost its final row");
        reject([&] { control.list_rows(31); });
    }
    for (const auto* count : {"0", "-1", "2.5", "2147483648"})
        reject([&] { player_list(count, "{0,0,0}", "Player"); });
    reject([&] { player_list("13", "{0,-1,0}", "Player"); });
    reject([&] { player_list("13", "{0,0,0}", ""); });
    std::ofstream(file) << header << R"(Menu_Text_Field {
Menu_Text_Field {
name = "ID_PLAYER_1_NAME";
location = {252.16,696.32,0};
};
Sr_Mesh_Plane_Render {
name = "Keyname";
};
};
)";
    const auto character = menu_selection_page(game, strings, "ID_PICK");
    if (!character.controls.at(0).label.empty() || character.controls.at(0).id != "ID_PLAYER_1_NAME")
        throw std::logic_error("Dynamic player name required a translation");

    const auto panel = directory / "ID_ARE_YOU_SURE_DIALOG.txt";
    std::ofstream(panel) << R"(Menu_Dialog {
Menu_Dialog {
name = "ID_ARE_YOU_SURE_DIALOG"; location = {231,205,0};
};
Sr_Mesh_Plane_Render {
name = "Panel";
};
};
Menu_Button {
Menu_Button {
name = "ID_NO"; location = {72,13,0};
};
Sr_Mesh_Plane_Render {
name = "Button";
};
};
)";
    const auto dialog = menu_selection_page(Installation(temp.root), {{"ID_NO", "No"}}, "ID_ARE_YOU_SURE_DIALOG");
    if (dialog.mesh != "panel" || dialog.position != glm::vec2(231, 205) ||
        dialog.controls.at(0).position != glm::vec2(72, 13) || dialog.controls[0].label != "No")
        throw std::logic_error("Dialog anchoring changed a button's relative position");
}
void network_pages() {
    Directory temp;
    const auto directory = temp.root / "Supreme/Main_Menu/Main_Menu";
    fs::create_directories(directory);
    auto page_file = [&](const std::string& id, std::string_view header) {
        std::ofstream out(directory / (id + ".txt"));
        out << "Main_Menu_Page {\nMain_Menu_Page {\nname = \"" << id << "\";\n"
            << header << "\n};\nNull_Render {\n{{0,0,0},{0,0,0},{X,Y,-}}};\n};\n";
        return out;
    };
    constexpr auto race = "ID_MULTIPLAYER_NETWORK_RACE_RESULTS";
    constexpr auto total = "ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS";
    constexpr auto picker = "ID_MULTIPLAYER_NETWORK_RACE_CHOOSE_RACE_TO_JOIN";
    constexpr auto button = R"(Menu_Button {
Menu_Button {
name = "ID_OK"; location = {873.6,660.8,0};
};
Sr_Mesh_Plane_Render {
name = "Ok_Button";
};
};
)";
    page_file(race, R"(background_template = "";)") << button;
    page_file(total, R"(background_template = ""; title_id = ""; subtitle_id = "";)") << button;
    page_file("ID_PICK", R"(background_template = "";)") << button;
    page_file(picker, R"(background_template = "Mainmenu_Black"; title_id = "ID_TITLE";)") << R"(Menu_Selection_List {
Menu_Selection_List {
name = "Game_List"; location = {342.6,226.4,0}; item_type = "Netgame"; visible_items = 15;
};
Sr_Mesh_Plane_Render {
name = "List_Plain";
};
};
Text_Shower {
Text_Shower {
name = "ID_TITLE"; location = {334,179,0}; scale = 0.9; width = 400;
};
Sr_Mesh_Plane_Render {
name = "Item_Button";
};
};
)";
    const Installation game(temp.root);
    const MenuStrings strings{{"ID_TITLE", "Choose a race"}, {"ID_OK", "OK"}};
    for (const auto* id : {race, total}) {
        const auto page = menu_selection_page(game, strings, id);
        if (!page.title.empty() || !page.background_template.empty() || page.controls.at(0).label != "OK" ||
            page.controls.at(0).mesh != "ok_button")
            throw std::logic_error("Network results without a heading lost the installed button");
    }
    const auto page = menu_selection_page(game, strings, picker);
    if (page.controls.at(0).line_gap != glm::vec3(0) || page.controls.at(1).left_edge != glm::vec3(0) ||
        page.controls.at(1).right_edge != glm::vec3(0) || page.controls.at(1).label != "Choose a race")
        throw std::logic_error("Older race picker lost its unindented list and caption");
    reject([&] { menu_selection_page(game, strings, "ID_PICK"); });
    page_file(race, "") << button;
    if (menu_selection_page(game, strings, race).controls.at(0).id != "ID_OK")
        throw std::logic_error("Network result required an explicit background");
    page_file(race, R"(title_id = "UNKNOWN";)") << button;
    reject([&] { menu_selection_page(game, strings, race); });
    page_file(total, "");
    reject([&] { menu_selection_page(game, strings, total); });
}
void hall_of_fame() {
    Directory temp;
    const auto directory = temp.root / "Supreme/Main_Menu/Main_Menu";
    fs::create_directories(directory / "Sequences");
    std::ofstream(directory / "Sequences/ID_HALL_OF_FAME_SEQUENCE.txt")
        << R"({"ID_HALL_OF_FAME_CHOOSE_TRACK","ID_HALL_OF_FAME_RESULTS"})";
    auto page_file = [&](const std::string& name) {
        std::ofstream out(directory / (name + ".txt"));
        out << "Main_Menu_Page {\nMain_Menu_Page {\nname = \"" << name << R"(";
background_template = "Mainmenu_Black";
title_id = "ID_TITLE";
};
Null_Render {
{{0,0,0},{0,0,0},{X,Y,-}}};
};
)";
        return out;
    };
    page_file("ID_HALL_OF_FAME_CHOOSE_TRACK") << R"(Track_Radio_Button {
Track_Radio_Button {
name = "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_3";
location = {200,400,0};
group = "ID_HALL_OF_FAME_TRACK_SELECTION";
environment = "";
type = "Halfpipe";
level = "Easy";
};
Sr_Mesh_Plane_Render {
name = "Plate";
};
Sr_Mesh_Plane_Render {
name = "Small_Selected";
};
Sr_Mesh_Plane_Render {
name = "Small";
};
};
)";
    auto results = [&](const std::string& name, bool credits, std::string_view visible) {
        auto out = page_file(name);
        for (const auto* mesh : {"Back", "Forward"}) {
            out << "Menu_Button {\nMenu_Button {\nname = \"ID_BACK\";\nlocation = {100,100,0};\n};\n"
                << "Sr_Mesh_Plane_Render {\nname = \"" << mesh << "\";\n};\n};\n";
            if (!credits) break;
        }
        out << "Menu_Results_Shower {\nMenu_Results_Shower {\nname = \"Results\";\n"
            << "location = {150.5,126,0};\nline_gap = {0.125,0,0};\nmax_visible = " << visible << ";\n};\n"
            << (credits ? "Null_Render {\n{{0,0,0},{0,0,0},{X,Y,-}}};\n"
                        : "Sr_Mesh_Plane_Render {\nname = \"Item_Button\";\n};\n")
            << "};\n";
    };
    results("ID_HALL_OF_FAME_RESULTS", false, "14");
    results("TEXT_ID_CREDITS", true, "15");
    std::ofstream(directory / "ID_IN_GAME_RESULTS.txt") << R"(Main_Menu_Page {
Main_Menu_Page {
name = "ID_IN_GAME_RESULTS";
title_id = "";
};
Null_Render {
{{0,0,0},{0,0,0},{X,Y,-}}};
};
Menu_Results_Shower {
Menu_Results_Shower {
name = "Times";
location = {72,118,0};
line_gap = {0,-0.125,0};
max_visible = 7;
};
Null_Render {
{{0,0,0},{0,0,0},{X,Y,-}}};
};
};
)";
    const Installation game(temp.root);
    const MenuStrings strings{{"ID_TITLE", "Records"}, {"ID_BACK", "Back"},
                              {"ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_3", "Pipe"}};
    const auto steps = menu_sequence(game, "ID_HALL_OF_FAME_SEQUENCE");
    const auto picker = menu_selection_page(game, strings, steps.at(0));
    auto pipe = picker.controls.at(0);
    if (!pipe.selectable() || pipe.label != "Pipe" || pipe.group != "ID_HALL_OF_FAME_TRACK_SELECTION" ||
        pipe.selected_mesh != "small_selected" ||
        pipe.track_texture(true, "Forest") != "data/levels/forest/halfpipe/easy/menu_texture_down.tga")
        throw std::logic_error("Hall of Fame did not follow the environment selection");
    pipe.environment = "Village";
    if (pipe.track_texture(false, "Forest") != "data/levels/village/halfpipe/easy/menu_texture_normal.tga")
        throw std::logic_error("Environment selection changed a fixed trick venue");
    const auto table = menu_selection_page(game, strings, steps.at(1));
    const auto& rows = table.controls.at(1);
    if (rows.selectable() || !rows.label.empty() || rows.mesh != "item_button" ||
        rows.max_visible != 14 || rows.line_gap.x != 0.125f || rows.position.x != 150.5f)
        throw std::logic_error("Wrong Hall of Fame result layout");
    const auto credits = menu_selection_page(game, strings, "TEXT_ID_CREDITS");
    if (credits.controls.at(0).mesh != "back" || credits.controls.at(1).mesh != "forward" ||
        credits.controls.at(2).max_visible != 15 || !credits.controls.at(2).mesh.empty())
        throw std::logic_error("Lost credits navigation or text layout");
    const auto overlay = menu_selection_page(game, strings, "ID_IN_GAME_RESULTS");
    const auto& times = overlay.controls.at(0);
    if (!overlay.background_template.empty() || times.position.y != 118 || times.line_gap.y != -.125f ||
        times.max_visible != 7)
        throw std::logic_error("In-game results should not require a selectable menu or background");
    results(steps.at(1), false, "2.5");
    reject([&] { menu_selection_page(game, strings, steps.at(1)); });
}
void pages() {
    Directory temp;
    const auto directory = temp.root / "Supreme/Main_Menu/Main_Menu";
    fs::create_directories(directory / "English");
    fs::create_directories(directory / "Sequences");
    const auto sequence = directory / "Sequences/ID_RIDE_SEQUENCE.txt";
    std::ofstream(sequence) << R"({"ID_PLAYER", "ID_RAMP"})";
    std::ofstream(directory / "English/Menu_Strings.txt") << "ID_TITLE {Test};\r\n\tID_RIDE_SEQUENCE {Ride};\r\n";
    const auto page = directory / "ID_TEST.txt";
    std::ofstream(page) << R"(Main_Menu_Page {
Main_Menu_Page {
name = "ID_TEST";
background_template = "Mainmenu_Black";
title_id = "ID_TITLE";
};
Null_Render {
{{0,0,0},{0,0,0},{X,Y,-}}};
};
Menu_Button {
Menu_Button {
name = "ID_RIDE_SEQUENCE";
location = {38.5,234,0};
label = "ignore editor working text";
};
Sr_Mesh_Plane_Render {
name = "Button";
};
};
)";
    const Installation game(temp.root);
    const auto strings = menu_strings(game);
    const auto layout = menu_page(game, strings, "ID_TEST");
    const auto& button = layout.buttons.at(0);
    if (layout.title != "Test" || button.position.x != 38.5f || button.label != "Ride" || button.mesh != "button")
        throw std::logic_error("Wrong localized menu geometry");
    if (menu_sequence(game, button.action) != std::vector<std::string>{"ID_PLAYER", "ID_RAMP"})
        throw std::logic_error("Lost sequence order");
    reject([&] { menu_page(game, {}, "ID_TEST"); });
    std::ofstream(sequence) << R"({"ID_RAMP",})";
    reject([&] { menu_sequence(game, button.action); });
    const auto vue = temp.root / "scene.vue";
    const std::string first = "VERSION 202\nframe 0\ntransform \"Panel\" 1 0 0 0 1 0 0 0 1 34 -600 -58\n";
    std::ofstream(vue) << first;
    if (menu_timeline(vue).at(0).at("panel") != glm::vec2(34, 58)) throw std::logic_error("Wrong screen axes");
    for (const auto suffix : {"frame 2", "transform \"Rotated\" 0 1 0 0 1 0 0 0 1 0 0 0", "camera 0 1 2"}) {
        std::ofstream(vue) << first << suffix;
        reject([&] { menu_timeline(vue); });
    }
    std::ofstream(vue) << "VERSION 202\nframe 10\nlight \"Sun\" 1 2 3 0.4 0.5 0.6\n"
                          "transform \"Rotated\" 0 1 0 -1 0 0 0 0 1 0 0 0\n";
    const auto scene = inspect_vue(vue);
    if (scene.frames != 1 || scene.first_frame != 10 || scene.lights != 1 || scene.transforms != 1)
        throw std::logic_error("Incorrect VUE scene summary");
    reject([&] { menu_timeline(vue); });
    std::ofstream(vue) << "camera 0 1 2 3 4 5 6 7";
    if (inspect_vue(vue).cameras != 1) throw std::logic_error("Lost standalone VUE camera");
    std::ofstream(vue) << first << "light \"Sun\" 1 2 3 0.4";
    reject([&] { inspect_vue(vue); });
}
} // namespace
int main() {
    try { pages(); selectors(); network_pages(); hall_of_fame(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

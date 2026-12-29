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
void profile_list_navigation(MenuListRows rows) {
    rows.replace(0, 0);
    if (rows.hit(0) != -1 || rows.press(0) || rows.step(-1, true) || rows.selected != -1)
        throw std::logic_error("Empty profile list accepted focus or selection");

    rows.replace(0, 1);
    if (rows.hit(0) != 0 || rows.hit(32) != 0 || rows.hit(33) != -1 ||
        !rows.press(0) || rows.press(1) || rows.step(0, false) || rows.step(0, true))
        throw std::logic_error("Single profile gained a second row or lost an inclusive hit");

    rows.replace(0, 13);
    rows.cycle(false);
    if (rows.selected != 12 || rows.hit(330) != 12 || rows.step(12, true))
        throw std::logic_error("Exactly one page scrolled past its last profile");
    rows.cycle(true);
    if (rows.selected != 0 || rows.hit(0) != 0)
        throw std::logic_error("Profile arrows did not cycle all items on an exact page");

    rows.replace(12, 26);
    if (!rows.step(12, true) || rows.selected != 13 || rows.hit(0) != 13 ||
        rows.hit(330) != 25 || rows.step(25, true))
        throw std::logic_error("Keyboard navigation skipped or scrolled past a full second page");
    rows.hover(rows.hit(0));
    rows.cycle(false);
    if (rows.selected != 12 || rows.hit(0) != 0 || rows.hovered != -1)
        throw std::logic_error("Previous profile did not rebuild the first page and clear hover");

    rows.replace(25, 28);
    if (!rows.step(25, true) || rows.selected != 26 || !rows.step(26, true) || rows.selected != 27)
        throw std::logic_error("Keyboard navigation skipped a row on the short last page");
    rows.cycle(true);
    if (rows.selected != 0 || rows.hit(0) != 0)
        throw std::logic_error("Next profile did not wrap from the short last page");
    rows.cycle(false);
    if (rows.selected != 27 || rows.hit(0) != 26 || rows.hit(30) != 26 ||
        rows.hit(40) != 27 || rows.hit(65) != -1 || rows.press(25) || rows.press(28) ||
        rows.step(27, true))
        throw std::logic_error("Unequal last page picked a hidden row or wrapped keyboard focus");
    if (!rows.press(rows.hit(0)) || rows.selected != 26 || !rows.step(26, false) ||
        rows.selected != 25 || rows.hit(0) != 13)
        throw std::logic_error("Picking a partial-page row or navigating back lost its absolute index");

    rows.hover(rows.hit(0));
    if (!rows.step(13, true) || rows.selected != 14 || rows.hovered != -1)
        throw std::logic_error("Keyboard navigation did not follow the focused row");
    rows.hover(rows.hit(0));
    rows.replace(14, 28);
    if (rows.hovered != -1 || rows.selected != 14 || rows.hit(0) != 13)
        throw std::logic_error("Equal-size profile replacement retained its old hover or lost the active row");
    rows.hover(rows.hit(0));
    rows.replace(0, 0);
    if (rows.hovered != -1 || rows.selected != -1 || rows.hit(0) != -1 || rows.press(13))
        throw std::logic_error("Clearing the list left a stale row focus or selection");
    rows.replace(0, 1);
    if (rows.hovered != -1 || rows.selected != 0 || rows.hit(0) != 0 || rows.press(13))
        throw std::logic_error("Refilling an empty list brought back the old page");
}

void headline_settings() {
    Directory temp;
    const auto file = temp.root / "Supreme/Main_Menu/Main_Menu/Headlines.txt";
    fs::create_directories(file.parent_path());
    std::ofstream(file) << '\n';
    const Installation game(temp.root);

    const auto defaults = menu_headlines(game);
    if (defaults.title_position != glm::vec3(0) || defaults.subtitle_position != glm::vec3(0) ||
        defaults.title_scale != 1.0f || defaults.subtitle_scale != 1.2f)
        throw std::logic_error("Missing headline fields lost their original defaults");

    std::ofstream(file) << "title_pos = {125, -29, 3.5};\nsubtitle_scale = 0;\n";
    const auto mixed = menu_headlines(game);
    if (mixed.title_position != glm::vec3(125, -29, 3.5f) || mixed.subtitle_position != glm::vec3(0) ||
        mixed.title_scale != 1.0f || mixed.subtitle_scale != 0)
        throw std::logic_error("Headline fields did not override defaults independently");

    std::ofstream(file) << "subtitle_pos = {-80, 56, 1};\ntitle_scale = 0.75;\n";
    const auto other = menu_headlines(game);
    if (other.title_position != glm::vec3(0) || other.subtitle_position != glm::vec3(-80, 56, 1) ||
        other.title_scale != 0.75f || other.subtitle_scale != 1.2f)
        throw std::logic_error("Headline reload lost an override or kept an old value");

    for (const auto* malformed : {"title_pos = {1,2};", "subtitle_pos = {1,2,3,4};",
                                  "title_scale = \"large\";", "subtitle_scale = 1 2;"}) {
        std::ofstream(file) << malformed;
        reject([&] { menu_headlines(game); });
    }
}
void preview_anchors(const fs::path& file, std::string_view header, std::string_view track,
                     const Installation& game, const MenuStrings& strings) {
    const struct {
        std::string_view kind, location, bounds;
        glm::vec3 center;
    } cases[] = {
        {"Board_Shower", "{300,350,0}", "{{0,0,0},{0,0,0},{X,Y,-}}};", {300,350,0}},
        {"Character_Shower", "{430,427,0}", "{{0,0,0},{0,0,0},{X,Y,-}}};", {430,427,0}},
        {"Character_Shower", "{178.8,382.2,0}", "{{0,0,0},{0,0,0},{X,Y,-}}};", {178.8f,382.2f,0}},
        {"Character_Shower", "{336,344,0}", "{{336,344,0},{366,374,0},{X,Y,-}}};", {351,359,0}},
        // The fractional, non-square board detects rounding before relocation
        // completes on Y, and averaging before the relocated maximum is stored on X.
        {"Board_Shower", "{178.8,382.2,42}", "{{12.3,12.7,5},{25.6,29.9,9},{X,Y,-}}};",
         {0x1.72e668p+7f,0x1.86cccep+8f,7}},
    };
    for (const auto& test : cases) {
        {
            std::ofstream output(file);
            output << header << track << test.kind << " {\n" << test.kind
                   << " {\nname = \"Preview\";\nlocation = " << test.location << ";\n";
            if (test.kind == "Character_Shower")
                output << "orientation = {0,0,0};\nrot_speed = {0,0,0};\noffset = {0,0,0};\nbone_speed = 1;\n";
            output << "};\nNull_Render {\n" << test.bounds << "\n};\n";
        }
        const auto page = menu_selection_page(game, strings, "ID_PICK");
        const auto& preview = page.controls.at(1);
        if (preview.selectable() || preview.preview_box.center() != test.center)
            throw std::logic_error("Wrong " + std::string(test.kind) + " preview anchor at " +
                                   std::string(test.location));
    }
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
location = {160,247.68,-2.5};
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
        course.position.y != 247.68f || course.depth != -2.5f || !course.selectable())
        throw std::logic_error("Lost selector course or mesh bindings");
    if (course.track_texture(false) != "data/levels/mountain/tracks/easy/menu_texture_normal.tga" ||
        course.track_texture(true, "Valley") != "data/levels/valley/tracks/easy/menu_texture_down.tga")
        throw std::logic_error("Track preview did not follow the selected environment");
    if (time.selectable() || time.id != "TEXT_ID_GHOST_0_TIME" || !time.label.empty() ||
        !time.mesh.empty() || time.left_edge.x != 0.125f || time.width != 450 || time.scale != 0.9f ||
        !arrow.selectable() || arrow.item_type != "Board" || arrow.direction != 1 || arrow.mesh != "arrow_right")
        throw std::logic_error("Wrong selector caption or navigation");
    preview_anchors(file, header, track, game, strings);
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
    profile_list_navigation(list.list_rows(416));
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
    page_file(race, R"(title_id = "UNKNOWN"; subtitle_id = "ID_TITLE";)") << button;
    const auto untranslated = menu_selection_page(game, strings, race);
    const auto& ok = untranslated.controls.at(0);
    if (untranslated.title_id != "UNKNOWN" || !untranslated.title.empty() ||
        untranslated.subtitle != "Choose a race" || ok.id != "ID_OK" || ok.label != "OK" || !ok.selectable())
        throw std::logic_error("An untranslated heading changed the other caption or disabled the results button");
    page_file(race, "title_id = 123;") << button;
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
void caption_records() {
    Directory temp;
    const auto file = temp.root / "Supreme/Main_Menu/Main_Menu/English/Menu_Strings.txt";
    fs::create_directories(file.parent_path());
    std::ofstream(file) << "// ID_COMMENT {ignored};\r\n"
                          "{ }; ID_SAMPLE \r\n{  \"/raw\\n\" {nested;{deeper}} / kept\r\n final  };"
                          "ID_DUPLICATE {first}; ID_DUPLICATE {ignored}; id_duplicate {distinct};\r\n"
                          "ID_BLANK {}; ID_BLANK {ignored}; ID_BARE ;\r\n"
                          "ID_NO_TERMINATOR {kept}\r\n"
                          "ID_SWALLOWED {ignored}; ID_AFTER {still readable};\r\n"
                          "ID_AT_EOF {tail}";
    const Installation game(temp.root);
    const std::string sample = "  \"/raw\\n\" {nested;{deeper}} / kept\n final  ";
    const auto strings = menu_strings(game);
    if (strings.at("ID_SAMPLE") != sample || strings.contains("ID_COMMENT") || strings.contains(""))
        throw std::logic_error("Caption records lost raw multiline text or admitted a comment or empty key");
    if (strings.at("ID_DUPLICATE") != "first" || strings.at("id_duplicate") != "distinct" ||
        !strings.at("ID_BLANK").empty() || !strings.at("ID_BARE").empty())
        throw std::logic_error("Caption keys lost their first definition, case, or blank value");
    if (strings.at("ID_NO_TERMINATOR") != "kept" || strings.contains("ID_SWALLOWED") ||
        strings.at("ID_AFTER") != "still readable" || strings.at("ID_AT_EOF") != "tail")
        throw std::logic_error("Caption scan did not consume through the next semicolon or EOF");

    const auto captions = menu_captions(game);
    if (captions.at("ID_SAMPLE") != sample + '\0' || !captions.at("ID_BLANK").empty() ||
        !captions.at("ID_BARE").empty())
        throw std::logic_error("Blank menu labels acquired a glyph or visible text lost its end glyph");

    std::ofstream(file) << "ID_UNCLOSED {A raw nested brace: {";
    reject([&] { menu_strings(game); });
}
void localized_catalogs() {
    using namespace std::string_view_literals;
    Directory temp;
    const auto directory = temp.root / "Supreme/Main_Menu/Main_Menu";
    fs::create_directories(directory / "English");
    fs::create_directories(directory / "French");
    std::ofstream(directory / "English/Menu_Strings.txt") << "ID_SAMPLE {Settings}; ID_ENGLISH_ONLY {Extra};";
    std::ofstream(directory / "French/Menu_Strings.txt") << "ID_SAMPLE {R\xe9glages};";
    if (menu_strings(Installation(temp.root)).at("ID_SAMPLE") != "Settings")
        throw std::logic_error("Absent saved language did not use the English catalog");

    const auto selection = temp.root / "Saved_Data/language.txt";
    fs::create_directories(selection.parent_path());
    std::ofstream(selection, std::ios::binary) << "French";
    const Installation game(temp.root);
    const std::string french = "R\xe9glages";
    const auto captions = menu_captions(game);
    if (captions.at("ID_SAMPLE") != french + '\0' || captions.contains("ID_ENGLISH_ONLY"))
        throw std::logic_error("French without a final newline lost the accent or merged English captions");

    std::ofstream(selection, std::ios::binary) << "fReNcH\r\n";
    if (menu_strings(game).at("ID_SAMPLE") != french)
        throw std::logic_error("Mixed-case CRLF language token did not select French");

    if (setenv("BZ_MENU_LANGUAGE", "english", 1) ||
        menu_strings(game).at("ID_SAMPLE") != "Settings" || inspect_installation(game).language != "fReNcH")
        throw std::logic_error("Explicit menu override failed or changed the reported disc language");
    for (const auto* malformed : {"English", "../english", "english/../english", "spanish"}) {
        if (setenv("BZ_MENU_LANGUAGE", malformed, 1) || menu_strings(game).at("ID_SAMPLE") != french)
            throw std::logic_error("An invalid override displaced the installed selection");
    }

    const auto missing_german = [&] {
        try {
            menu_strings(game);
        } catch (const std::runtime_error& error) {
            if (std::string_view(error.what()).contains("german/menu_strings.txt")) return;
            throw;
        }
        throw std::logic_error("An unavailable selected German catalog silently fell back");
    };
    if (setenv("BZ_MENU_LANGUAGE", "german", 1)) throw std::logic_error("Could not set menu override");
    missing_german();
    if (unsetenv("BZ_MENU_LANGUAGE")) throw std::logic_error("Could not clear menu override");
    std::ofstream(selection, std::ios::binary) << "German";
    missing_german();

    for (const auto invalid : {"spanish"sv, "../French"sv, "French\\.."sv, "French\0/.."sv, "French\rjunk"sv}) {
        std::ofstream(selection, std::ios::binary) << invalid;
        if (menu_strings(game).at("ID_SAMPLE") != "Settings")
            throw std::logic_error("Invalid saved language token was interpreted as a catalog name");
    }
    std::ofstream(selection, std::ios::binary) << "French" << std::string(128, ' ');
    if (menu_strings(game).at("ID_SAMPLE") != "Settings")
        throw std::logic_error("An overlong saved language token was accepted");
}
void pages() {
    caption_records();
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

    std::ofstream(directory / "English/Menu_Strings.txt") << "ID_TITLE {Test};\n"
        "ID_PREVIOUS {Kept}\nID_RIDE_SEQUENCE {Consumed with the previous record};\n";
    const auto missing_caption = menu_strings(game);
    const auto launcher = menu_page(game, missing_caption, "ID_TEST");
    const auto selector = menu_selection_page(game, missing_caption, "ID_TEST");
    const auto& blank_button = launcher.buttons.at(0);
    const auto& blank_control = selector.controls.at(0);
    if (launcher.title != "Test" || blank_button.action != button.action || blank_button.mesh != button.mesh ||
        blank_button.position != button.position || !blank_button.label.empty() ||
        blank_control.id != button.action || !blank_control.selectable() || !blank_control.label.empty())
        throw std::logic_error("A missing localized caption hid a menu action or exposed its editor text");

    std::ofstream(sequence) << R"({"I\104_\x52AMP", "ID_PLA\x59ER", "ID_\122AMP"})";
    if (menu_sequence(game, button.action) != std::vector<std::string>{"ID_RAMP", "ID_PLAYER", "ID_RAMP"})
        throw std::logic_error("Escaped sequence IDs lost their spelling, order, or repeated steps");

    for (const auto* invalid : {R"({"ID_RAMP",})", R"({"ID_RAMP\)", R"({"ID_RAMP"} trailing)",
                                R"({"ID_\x2fRAMP"})", R"({"ID_\134RAMP"})", R"({"ID_RAMP\000"})"}) {
        std::ofstream(sequence) << invalid;
        reject([&] { menu_sequence(game, button.action); });
    }
}

void vue_records() {
    Directory temp;
    const auto vue = temp.root / "scene.vue";
    const std::string first = "VERSION 202\nframe 0\ntransform \"Panel\" 1 0 0 0 1 0 0 0 1 34 -600 -58\n";
    std::ofstream(vue) << first << "camera 0 1 2 3 4 5\n"
                       << "transform \"panel\" 1 0 0 0 1 0 0 0 1 7 8 -9\n"
                       << "transform \"Panel\" 1 0 0 0 1 0 0 0 1 11 0 -12 unused tail\n"
                       << "transform \"Trim\\Panel \" 1 0 0 0 1 0 0 0 1 15 0 -16\n"
                       << "camera 0 1 2 3 4 5 field-of-view not parsed\nframe 1\n"
                       << "transform pPanel 1 0 0 0 1 0 0 0 1 13 0 -14\n";
    const auto tracks = menu_tracks(vue);
    if (tracks.at("Panel") != std::vector<glm::vec2>{{34, 58}, {11, 12}, {13, 14}} ||
        tracks.at("panel") != std::vector<glm::vec2>{{7, 9}} ||
        tracks.at("Trim\\Panel ") != std::vector<glm::vec2>{{15, 16}})
        throw std::logic_error("VUE names or exact-name sample order were lost");
    const auto records = inspect_vue(vue);
    if (records.cameras != 2 || records.transforms != 5)
        throw std::logic_error("VUE record tails or repeated transform records were not consumed correctly");
    for (const auto suffix : {"frame 2", "transform \"Rotated\" 0 1 0 0 1 0 0 0 1 0 0 0", "camera 0 1 2 3 4",
                              "transform \"Unclosed"}) {
        std::ofstream(vue) << first << suffix;
        reject([&] { menu_tracks(vue); });
    }
    std::ofstream(vue) << "VERSION 202\nframe 10\nlight \"Sun\" 1 2 3 0.4 0.5 0.6\n"
                          "transform \"Rotated\" 0 1 0 -1 0 0 0 0 1 0 0 0\n";
    const auto scene = inspect_vue(vue);
    if (scene.frames != 1 || scene.first_frame != 10 || scene.lights != 1 || scene.transforms != 1)
        throw std::logic_error("Incorrect VUE scene summary");
    reject([&] { menu_tracks(vue); });
    std::ofstream(vue) << "camera 0 1 2 3 4 5 unused tail";
    if (inspect_vue(vue).cameras != 1) throw std::logic_error("Lost standalone VUE camera");
    std::ofstream(vue) << first << "light \"Sun\" 1 2 3 0.4";
    reject([&] { inspect_vue(vue); });
}
} // namespace
int main() {
    try {
        if (unsetenv("BZ_MENU_LANGUAGE")) throw std::logic_error("Could not clear menu override");
        headline_settings();
        pages();
        vue_records();
        selectors();
        network_pages();
        hall_of_fame();
        localized_catalogs();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

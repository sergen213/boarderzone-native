#include "course_project.hpp"
#include "asset_recovery.hpp"
#include "overlay_file.hpp"
#include "world_config.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace boarder;
void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
void rejects(auto operation) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Studio accepted an unsafe operation");
}
struct Scratch {
    fs::path path;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "boarder-studio-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot make temporary project");
        path = pattern;
    }
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
void write(const fs::path& path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << contents;
    expect(bool(out), "Cannot write test fixture");
}
std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    expect(bool(input), "Missing course document");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void fog_fields() {
    const auto fog = course_fog(parse_settings("weather", "fog_start=22;"));
    expect(fog.start == 22 && fog.end == 1400 && fog.color == glm::vec3(0), "Fog defaults were not independent");
    const auto tinted = course_fog(parse_settings("weather", "fog_color={1,0,0};fog_end=800;"));
    expect(tinted.start == 700 && tinted.end == 800 && tinted.color.r == 1, "Fog start fallback changed");
    rejects([] { course_fog(parse_settings("weather", "fog_end=700;")); });
    rejects([] { course_fog(parse_settings("weather", "fog_color={1,0};")); });
}

void project_test() {
    Scratch scratch;
    const auto root = scratch.path / "game", project = scratch.path / "my project";
    const std::string config = "Data/Levels/Village/RAMP/Resource_Config.txt";
    const auto base = root / "Data/Levels/Village/RAMP/Easy";
    const auto overlay = project / "data/levels/village/ramp/easy";
    const auto objects = overlay / "object_data.txt";
    const std::string original =
        "// comment before tree\r\nTree_Fir {\r\n LoC  =  {1.00,-2e-3,3} \t; // position\r\n"
        "quat={1,{0,0,0}}; Extra { tag = \";={what}\"; }; other=-2.0000e-4;\r\n}; // trailing\r\n"
        "Player_Start_Location {loc={10,20,30};quat={1,{0,0,0}};};\r\n"
        "Player_Start_Location {loc={11,21,31};quat={1,{0,0,0}};};\r\n"
        "Fence {name=\"Original\";width=1;safety_spline=0;control_points={\r\n{1,0,2},\r\n{3,0,4}\r\n};};\r\n";
    const std::string night = "Light_Class {sun_direction={-1,0,0};fog_start=10;fog_end=80;};\n"
                              "Global_Snowing_Class {num_of_snowflakes=256;flake_scale=0.15;};";
    write(root / config, "height_map_pixel_size=4;");
    write(base / "Object_Data.txt", original);
    write(base / "Night/Level_Data.txt", night);
    write(base / "Day/Level_Data.txt", "Light_Class {ambient_intensity=0.5;fog_start=40;};");
    CourseProject work(root, config, project);
    work.save();
    expect(!fs::exists(project), "Untouched course created an overlay");
    expect(work.documents().at(2).weather == "night", "Weather variants not discovered");
    rejects([&] { work.edit(0, 0, 1, "{0,{0,0,0}}"); });
    rejects([&] { work.edit(0, 0, 0, "{1,2,3};unknown = 2"); });
    rejects([&] { work.edit(0, 0, 3, "2"); });
    rejects([&] { work.edit(0, 3, 0, "\"x\";extra=\"y\""); });
    rejects([&] { work.edit(0, 3, 1, "-1"); });
    rejects([&] { work.edit(0, 3, 3, "{{1,2,3}, {3,4}} "); });
    rejects([&] { work.edit(2, 0, 0, "{0,0,0}"); });
    rejects([&] { work.edit(2, 1, 0, "16385"); });
    rejects([&] { work.edit(2, 1, 1, "-100.01"); });
    rejects([&] { work.edit(2, 1, 1, "100.01"); });
    rejects([&] { work.edit(2, 1, 1, "nan"); });
    rejects([&] { work.clone(1, "{4,5,6}"); });
    rejects([&] { work.clone(0, "{nan,2,1}"); });
    expect(!work.dirty() && !work.can_undo(), "Rejected edits changed history");

    work.edit(0, 0, 0, "{2e+1, -1.2500,4}");
    work.edit(2, 0, 0, "{-1,1,0}");
    work.undo();
    work.undo();
    expect(!work.dirty() && work.documents().front().contents == original, "Undo lost original text");
    work.redo();
    work.edit(2, 0, 1, "100");
    expect(!work.can_redo(), "Branch retained stale redo entries");
    rejects([&] { work.save(); });
    expect(!fs::exists(objects), "Bad fog range published partial edits");
    work.undo();
    work.edit(2, 0, 0, "{-1,1,0}");
    work.edit(2, 1, 1, "0");
    work.save();
    auto expected = original;
    expected.replace(expected.find("{1.00,-2e-3,3}"), std::string_view("{1.00,-2e-3,3}").size(), "{2e+1, -1.2500,4}");
    expect(read(objects) == expected, "Unedited bytes, comments or line endings changed");
    const auto saved_night = read(overlay / "night/level_data.txt");
    expect(!fs::exists(overlay / "day") && saved_night.contains("{-1,1,0}"), "Wrong weather written");
    expect(saved_night.contains("num_of_snowflakes=256;flake_scale=0;"), "Zero scale changed the snowfall count");
    expect(read(base / "Object_Data.txt") == original && read(base / "Night/Level_Data.txt") == night,
           "Original resources were modified");

    work.edit(2, 1, 1, "-100");
    work.edit(0, 2, 0, "{-10,-20,-30}");
    work.edit(0, 3, 3, "{\r\n{1,0,2},\r\n{5,6,7}\r\n}");
    work.edit(0, 0, 1, "{0,{0,1,0}}");
    work.clone(0, "{100,200,300}");
    work.save();
    work.undo();
    expect(work.dirty() && work.documents().front().records.size() == 4, "Undo across Save lost the clone step");
    work.redo();
    expect(!work.dirty(), "Redo did not return to saved bytes");
    work.reload();
    const auto& records = work.documents().front().records;
    expect(!work.can_undo() && records.size() == 5 && records.back().name == "Tree_Fir", "Reload lost clone");
    expect(number(work.documents().at(2).records.at(1).children, "flake_scale") == -100,
           "Reload changed the sign of the flake offset at the magnitude limit");
    expect(vector3(records.back().children, "loc").y == 200 && rotation(records.back().children).y == 1 &&
           text(block(records.back().children, "Extra"), "tag") == ";={what}", "Cloning changed unknown or edited data");
    expect(vector3(records[1].children, "loc").x == 10 && vector3(records[2].children, "loc").x == -10,
           "Editing one start changed another");
    expect(vector3_array(records[3].children, "control_points").back().z == 7, "Fence control point not persisted");

    CourseProject stale(root, config, project);
    work.edit(0, 3, 0, "\"North fence\"");
    work.save();
    stale.edit(1, 0, 0, "1.25");
    stale.edit(0, 3, 0, "\"Lost update\"");
    rejects([&] { stale.save(); });
    expect(read(objects).contains("North fence") && !fs::exists(overlay / "day"), "Concurrent save clobbered edits");
    stale.reload();
    stale.edit(1, 0, 0, "1.25");
    write(overlay / "Day/Level_Data.txt", "Light_Class {ambient_intensity=4;};");
    rejects([&] { stale.save(); });
    stale.reload();
    stale.edit(1, 0, 0, "2.5");
    stale.save();
    expect(read(overlay / "Day/Level_Data.txt") == "Light_Class {ambient_intensity=2.5;};",
           "Existing mixed-case overlay not updated in place");

    const auto route_key = "data/levels/village/ramp/easy/ai_paths/ai_path_0.dat";
    const auto base_route = base / "AI_Paths/AI_Path_0.dat";
    std::string raw(32768, '\0'), changed = raw;
    changed.back() = '\x1a';
    write(base_route, raw);
    save_overlay_file(work, route_key, raw, changed);
    expect(read(project / route_key) == changed && read(base_route) == raw, "Binary route edit affected original data");
    rejects([&] { save_overlay_file(work, route_key, raw, changed); });
    rejects([&] { save_overlay_file(work, route_key, changed, "short"); });
    rejects([&] { save_overlay_file(work, "../route.bin", changed, raw); });
    rejects([&] { save_overlay_file(work, "data/levels/replays/replay_0.dat", changed, raw); });
    save_overlay_file(work, route_key, changed, raw);
    expect(read(project / route_key) == raw, "Saving a second binary edit failed");

    rejects([&] { CourseProject invalid(root, config, root); });
    rejects([&] { CourseProject invalid(root, config, root / "mods"); });
    rejects([&] { CourseProject invalid(root, config, scratch.path); });
    rejects([&] { CourseProject invalid(root, config, project / ".." / "elsewhere"); });
    rejects([&] { CourseProject invalid(root, "data/levels/../resource_config.txt", project); });
    auto alias = scratch.path / "alias";
    fs::create_directory_symlink(root, alias);
    rejects([&] { CourseProject invalid(root, config, alias / "redirected"); });
    rejects([&] { CourseProject invalid(alias, config, project); });
    auto fresh = scratch.path / "new";
    CourseProject swapped(root, config, fresh);
    swapped.edit(0, 0, 0, "{5,6,7}");
    fs::create_directories(fresh);
    fs::create_directory_symlink(root / "Data", fresh / "data");
    rejects([&] { swapped.save(); });
    expect(read(base / "Object_Data.txt") == original, "Symlink redirected a write");
    fs::remove(objects);
    fs::create_symlink(base / "Object_Data.txt", objects);
    stale.edit(0, 0, 0, "{5,6,7}");
    rejects([&] { stale.save(); });
    expect(fs::is_symlink(objects) && read(objects) == original, "Replaced or followed overlay link");
}

 void placement_defaults() {
     Scratch scratch;
     const auto root = scratch.path / "game", project = scratch.path / "work";
     const std::string config = "data/levels/test/resource_config.txt";
     const std::string objects = "data/levels/test/object_data.txt";
     const std::string original =
         "Tree {loc={1,2,3};Extra {tag=42;};};\n"
         "Fence {Width_Random_Multiplier=-7.45058e-008;height_random_multiplier=0;"
         "depth_random_multiplier=2;width=2;};\n"
         "Camera {loc={0,0,0};camera_type=1;};\nCheck_Point_1 {loc={0,0,0};};\n"
         "Tree {loc={0,0,0};quat {};};\n";
     write(root / config, "height_map_pixel_size=4;");
     write(root / objects, original);
     write(root / "data/levels/test/day/level_data.txt", "Light_Class {ambient_intensity=1;};");
     CourseProject work(root, config, project);
     for (std::size_t i = 2; i < work.documents().front().records.size(); ++i)
         rejects([&] { work.clone(i, "{4,5,6}"); });
     for (const auto* invalid : {"nan", "1e20", "0;width=9"})
         rejects([&] { work.edit(0, 1, 0, invalid); });
     rejects([&] { work.edit(0, 1, 3, "-1"); });
     for (const auto* invalid : {"nan", "1.5x", "2;time=9"})
         rejects([&] { work.edit(0, 2, 1, invalid); });
     expect(!work.dirty() && !work.can_undo(), "Rejected placement edits entered history");
 
     work.clone(0, "{4,5,6}");
     work.edit(0, 1, 0, "-0.5");
     work.edit(0, 1, 1, "0.3");
     work.edit(0, 1, 2, "-2");
     work.edit(0, 2, 1, "-0.25");
     work.autosave();
     CourseProject restored(root, config, project);
     restored.restore_recovery();
     const auto& records = restored.documents().front().records;
     expect(records.size() == 6 && vector3(records.back().children, "loc") == glm::vec3(4, 5, 6) &&
            !find_setting(records.back().children, "quat") && rotation(records.back().children).w == 1 &&
            number(block(records.back().children, "Extra"), "tag") == 42,
            "Clone lost implicit rotation or authored data");
     const auto& fence = records[1].children;
     expect(number(fence, "width_random_multiplier") == -0.5f && number(fence, "height_random_multiplier") == 0.3f &&
            number(fence, "depth_random_multiplier") == -2, "Signed fence variation lost in recovery");
     restored.save();
     CourseProject reopened(root, config, project);
     expect(number(reopened.documents().front().records[2].children, "camera_type") == -0.25f,
            "Camera type lost its signed fraction across recovery and save");
     for (int i = 0; i < 5; ++i) restored.undo();
     expect(restored.dirty() && restored.documents().front().contents == original,
            "Undo did not recover the original placement fields");
     for (int i = 0; i < 5; ++i) restored.redo();
     expect(!restored.dirty() && read(project / objects) == restored.documents().front().contents &&
            read(root / objects) == original, "Placement redo or overlay isolation failed");
 }
 
void fence_placement() {
    Scratch scratch;
    const auto root = scratch.path / "game", project = scratch.path / "work";
    const std::string config = "data/levels/test/resource_config.txt";
    const std::string objects = "data/levels/test/object_data.txt";
    const std::string fence =
        "FeNcE {name=\"West\";width=1;height=1;depth=1;trimesh_idx_list=\"7,12\";\r\n"
        "Location_Offset = {5,0,-1} ; // keep path\r\n"
        "safety_spline=0;control_points={{1,0,2},\r\n{3,0,4},{5,0,6}};Extra {tag=42;};};";
    const auto original = fence + "\r\n"
        "Fence {location_offset={0,0,0};Safety_Spline=1;control_points={{1,0,2},{3,0,4}};};\r\n"
        "Fence {location_offset={0,0,0};safety_spline=0;control_points={{1,0,2}};};\r\n"
        "Fence {location_offset={0,0,0};control_points={{1,0,2},{3,0,4}};};\r\n"
        "Fence {safety_spline=0;control_points={{1,0,2},{3,0,4}};loc={0,0,0};quat={1,{0,0,0}};};\r\n"
        "Path {safety_spline=1;control_points={{1,0,2},{3,0,4}};loc={0,0,0};quat={1,{0,0,0}};};\r\n";
    write(root / config, "height_map_pixel_size=4;");
    write(root / objects, original);
    write(root / "data/levels/test/day/level_data.txt", "Light_Class {ambient_intensity=1;};");
    CourseProject work(root, config, project);
    for (std::size_t i = 1; i < work.documents().front().records.size(); ++i) {
        expect(!work.can_clone(i), "Enabled placement for a safety path or incomplete fence");
        rejects([&] { work.clone(i, "{4,5,6}"); });
    }
    for (const auto* invalid : {"", "{1,2}", "{0,1,inf}", "{100001,0,0}", "{1,2,3};safety_spline=1"})
        rejects([&] { work.clone(0, invalid); });
    expect(!work.dirty() && !work.can_undo(), "Rejected fence placement changed history");

    work.clone(0, "{-4,2.5,1e1}");
    auto copy = fence;
    copy.replace(copy.find("{5,0,-1}"), std::string_view("{5,0,-1}").size(), "{-4,2.5,1e1}");
    const auto expected = original + "\r\n" + copy + "\r\n";
    expect(work.documents().front().contents == expected, "Fence copy changed more than its offset");
    work.autosave();
    CourseProject restored(root, config, project);
    restored.restore_recovery();
    expect(restored.documents().front().contents == expected, "Recovery lost the fence offset");
    restored.save();
    restored.undo();
    restored.autosave();
    CourseProject undone(root, config, project);
    undone.restore_recovery();
    expect(undone.documents().front().contents == original && read(project / objects) == expected &&
           read(root / objects) == original, "Undo across a saved fence changed the wrong document");
    undone.redo();
    expect(!undone.dirty(), "Redo did not restore the saved fence");

    // A pasted multiline triple can introduce the file's first CRLF. Replaying
    // a saved clone backwards must still identify exactly the bytes to remove.
    const auto mixed = scratch.path / "mixed";
    const std::string single_line =
        "Fence {width=1;height=1;depth=1;trimesh_idx_list=\"7\";safety_spline=0;"
        "location_offset={0,0,0};control_points={{1,0,2},{3,0,4}};};\n";
    write(mixed / objects, single_line);
    CourseProject pasted(root, config, mixed);
    pasted.clone(0, "{1,\r\n2,3}");
    pasted.save();
    pasted.undo();
    pasted.autosave();
    CourseProject reopened(root, config, mixed);
    reopened.restore_recovery();
    expect(reopened.documents().front().contents == single_line, "Mixed line endings broke fence recovery");
}

void asset_recovery() {
    Scratch scratch;
    const auto root = scratch.path / "game", project = scratch.path / "work";
    for (auto name : {"first", "second"}) {
        const auto directory = root / "data/levels" / name;
        write(directory / "resource_config.txt", "material_binary_map=\"data/levels/test.bin\";");
        write(directory / "object_data.txt", "Tree {loc={1,2,3};};");
        write(directory / "day/level_data.txt", "Sky {ambient_intensity=1;};");
    }
    CourseProject first(root, "data/levels/first/resource_config.txt", project);
    CourseProject second(root, "data/levels/second/resource_config.txt", project);
    AssetRecovery a(first, StudioAsset::terrain), b(first, StudioAsset::terrain);
    expect(!a.pending() && !fs::exists(project), "Opening an editor created an empty project");
    const std::string payload("a\0b", 3);
    constexpr auto resource = "data/levels/test.bin";
    a.store(resource, payload);
    rejects([&] { b.store(resource, "other"); });
    b.discard();
    AssetRecovery reopened(first, StudioAsset::terrain);
    expect(reopened.key() == resource && reopened.data() == payload, "Lost binary recovery data");
    rejects([&] { reopened.store(resource, "other"); });
    AssetRecovery different(second, StudioAsset::terrain), material(first, StudioAsset::materials);
    expect(!different.pending() && !material.pending(), "Another tool or course claimed the edit");
    different.store(resource, "second");
    material.store(resource, "paint");
    expect(Installation(project).files().empty() && !first.has_recovery(), "Recovery entered the playable overlay");
    reopened.accept();
    reopened.store(resource, "updated");
    rejects([&] { a.discard(); });
    rejects([&] { a.store(resource, "overwrite"); });
    different.discard();
    material.discard();
    expect(AssetRecovery(first, StudioAsset::terrain).data() == "updated", "Discard removed the wrong session");
    const auto slot = fs::directory_iterator(project)->path();
    const auto before = read(slot);
    write(slot, before.substr(0, before.size() - 1));
    rejects([&] { AssetRecovery invalid(first, StudioAsset::terrain); });
    rejects([&] { reopened.discard(); });
    fs::remove(slot);
    fs::create_symlink(root / resource, slot);
    rejects([&] { AssetRecovery linked(first, StudioAsset::terrain); });
    expect(!fs::exists(root / resource), "Recovery wrote through a link into the installation");
}

void recovery_test() {
    Scratch scratch;
    const auto root = scratch.path / "game", project = scratch.path / "work";
    const auto slot = project / ".boarder-studio-recovery";
    const std::string config = "data/levels/test/resource_config.txt";
    const std::string other = "data/levels/other/resource_config.txt";
    const std::string objects = "data/levels/test/object_data.txt";
    const std::string day = "data/levels/test/day/level_data.txt";
    const std::string map = "data/levels/test/tiles.bin";
    const std::string settings = "material_binary_map=\"Data/Levels/Test/Tiles.bin\";";
    const std::string tree = "Tree {loc={1,2,3};quat={1,{0,0,0}};unknown=42;}; // keep me\r\n";
    const std::string sky = "Sky {ambient_intensity=1;fog_start=10;fog_end=30;};";
    write(root / config, settings);
    write(root / objects, tree);
    write(root / day, sky);
    write(root / map, "old tiles");
    write(root / "data/levels/test/height.bin", "old tiles");
    write(root / other, settings);
    write(root / "data/levels/other/object_data.txt", tree);
    write(root / "data/levels/other/day/level_data.txt", sky);

    std::string changed;
    {
        CourseProject work(root, config, project);
        work.autosave();
        expect(!work.has_recovery() && !fs::exists(project), "Clean autosave created a project");
        work.edit(0, 0, 0, "{4,5,6}");
        expect(!fs::exists(project), "Studio autosaved without opting in");
        work.autosave();
        work.clone(0, "{7,8,9}");
        work.edit(1, 0, 0, "  2.5  ");
        work.edit(1, 0, 1, "20");
        work.undo();
        work.autosave();
        changed = work.documents()[0].contents;
        expect(!fs::exists(project / "data") && !read(slot).contains("unknown=42"),
               "Recovery published game data or copied an entire object");
    }
    CourseProject recovered(root, config, project);
    expect(!recovered.has_overlay() && !recovered.dirty() && recovered.has_recovery(),
           "Recovery alone became an active overlay or live edit");
    CourseProject foreign(root, other, project);
    expect(foreign.has_recovery(), "Other course did not detect the occupied slot");
    rejects([&] { foreign.restore_recovery(); });
    rejects([&] { foreign.discard_recovery(); });
    foreign.edit(1, 0, 0, "8");
    rejects([&] { foreign.autosave(); });
    recovered.restore_recovery();
    expect(recovered.dirty() && recovered.can_undo() && recovered.can_redo() &&
           recovered.documents()[0].contents == changed &&
           recovered.documents()[1].contents.contains("=  2.5  ;"), "Lost edits or cursor after crash");
    recovered.undo();
    expect(recovered.documents()[1].contents == sky, "Weather undo failed after recovery");
    recovered.undo();
    expect(recovered.documents()[0].records.size() == 1, "Clone undo failed after recovery");
    recovered.redo();
    recovered.redo();
    recovered.redo();
    expect(recovered.documents()[1].contents.contains("fog_start=20;"), "Redo branch lost after recovery");

    // The recovery must not interfere with publication or lookup of binary maps.
    const auto journal = read(slot);
    rejects([&] { save_material_overlay(recovered, "data/levels/test/height.bin", "old tiles", "new"); });
    rejects([&] { save_material_overlay(recovered, map, "old tiles", ""); });
    rejects([&] { save_overlay_file(recovered, map, "old tiles", "new"); });
    save_material_overlay(recovered, map, "old tiles", "new");
    rejects([&] { save_material_overlay(recovered, map, "old tiles", "stale"); });
    save_material_overlay(recovered, map, "new", "expanded tiles");
    expect(read(project / map) == "expanded tiles" && read(root / map) == "old tiles" &&
           read(slot) == journal, "Map save damaged original or recovery");
    recovered.save();
    expect(!recovered.has_recovery() && read(project / objects) == changed &&
           read(root / day) == sky && read(root / objects) == tree, "Recovered save leaked or lost data");

    recovered.undo();
    recovered.undo();
    recovered.undo();
    recovered.autosave();
    expect(read(project / objects) == changed, "Autosave overwrote a saved overlay");
    CourseProject post_save(root, config, project);
    post_save.restore_recovery();
    expect(post_save.documents()[0].records.size() == 1 && post_save.documents()[1].contents == sky,
           "Undo across a saved clone did not survive recovery");
    post_save.redo();
    post_save.redo();
    post_save.redo();
    post_save.autosave();
    expect(!post_save.dirty() && !fs::exists(slot), "Returning to saved bytes left stale recovery");

    // The bounded undo deque may have dropped commands needed to reconstruct
    // the current documents. Branching after a restore must still work.
    for (int i = 0; i < 270; ++i) post_save.edit(1, 0, 0, std::to_string(100 + i));
    post_save.autosave();
    CourseProject many(root, config, project);
    many.restore_recovery();
    expect(number(many.documents()[1].records[0].children, "ambient_intensity") == 369,
           "Evicted edits lost from recovered document");
    many.undo();
    many.edit(1, 0, 0, "9");
    many.autosave();
    many.reload();
    expect(!many.has_recovery() && !many.dirty() && !many.can_undo(), "Reload left owned recovery active");
}

void recovery_conflicts() {
    Scratch scratch;
    const auto root = scratch.path / "game", project = scratch.path / "work";
    const auto slot = project / ".boarder-studio-recovery";
    const std::string config = "data/levels/test/resource_config.txt";
    const std::string objects = "data/levels/test/object_data.txt";
    const std::string day = "data/levels/test/day/level_data.txt";
    const std::string tree = "Tree {loc={1,2,3};quat={1,{0,0,0}};};";
    const std::string sky = "Sky {fog_start=1;fog_end=20;};";
    write(root / config, "height_map_pixel_size=4;");
    write(root / objects, tree);
    write(root / day, sky);
    CourseProject first(root, config, project);
    first.edit(0, 0, 0, "{8,9,10}");
    first.autosave();
    CourseProject second(root, config, project);
    expect(second.has_recovery(), "Missing pending recovery");
    first.edit(1, 0, 1, "50");
    first.autosave();
    const auto valid = read(slot);
    rejects([&] { second.restore_recovery(); });
    rejects([&] { second.discard_recovery(); });
    second.edit(1, 0, 1, "60");
    rejects([&] { second.restore_recovery(); });
    rejects([&] { second.autosave(); });
    second.reload();
    expect(read(slot) == valid && !second.dirty(), "Another session removed unclaimed recovery");

    write(root / day, sky + "\n");
    rejects([&] { first.autosave(); });
    CourseProject changed(root, config, project);
    changed.edit(1, 0, 1, "25");
    changed.undo();
    rejects([&] { changed.restore_recovery(); });
    expect(!changed.dirty() && changed.can_redo() && changed.documents()[0].contents == tree &&
           read(slot) == valid, "Stale recovery changed a live project");
    write(root / day, sky);
    write(project / objects, tree);
    CourseProject shadowed(root, config, project);
    rejects([&] { shadowed.restore_recovery(); });
    fs::remove(project / objects);
    write(root / config, "height_map_pixel_size=8;");
    CourseProject new_config(root, config, project);
    rejects([&] { new_config.restore_recovery(); });
    write(root / config, "height_map_pixel_size=4;");

    auto damaged = valid;
    damaged.back() ^= 1;
    write(slot, damaged);
    CourseProject bad(root, config, project);
    expect(bad.has_recovery(), "Did not detect corrupted slot");
    rejects([&] { bad.restore_recovery(); });
    rejects([&] { bad.discard_recovery(); });
    rejects([&] { first.save(); });
    expect(!bad.dirty() && !bad.can_undo() && !fs::exists(project / objects),
           "Damaged recovery published or partially restored edits");
    write(slot, "unrelated");
    rejects([&] { first.discard_recovery(); });
    rejects([&] { first.autosave(); });
    expect(read(slot) == "unrelated", "Unrelated file at recovery name was overwritten or deleted");
    fs::remove(slot);
    fs::create_symlink(root / objects, slot);
    rejects([&] { first.autosave(); });
    rejects([&] { first.discard_recovery(); });
    expect(fs::is_symlink(slot) && read(root / objects) == tree, "Recovery followed a symlink");
    fs::remove(slot);
    fs::create_hard_link(root / objects, slot);
    rejects([&] { first.autosave(); });
    rejects([&] { first.discard_recovery(); });
    expect(fs::equivalent(slot, root / objects) && read(root / objects) == tree, "Recovery replaced a hard link");
    fs::remove(slot);
    write(slot, valid);
    CourseProject discard(root, config, project);
    expect(discard.has_recovery(), "Recovery not offered on reopen");
    discard.discard_recovery();
    expect(!fs::exists(slot) && !discard.dirty(), "Explicit discard failed");
}

void track_variant() {
    Scratch scratch;
    const auto game = scratch.path / "game", project = scratch.path / "overlay";
    const std::string source = "data/levels/snow/tracks/easy/";
    const std::string target = "data/levels/valley/tracks/easy/";
    const std::string config = "resource_config.txt";
    const std::string objects = "Tree {loc={1,2,3};quat={1,{0,0,0}};};";
    write(game / source / config, "height_map_delta_file=\"data/levels/d.bin\"; // shared terrain\n"
          "material_binary_map=\"Data/Levels/m.bin\";binary_map_file=\"base.bin\";");
    write(game / source / "object_data.txt", objects);
    write(game / source / "night/level_data.txt", "Ground {ground_resource_file=\"" + source + config + "\";};");
    write(game / "data/levels/d.bin", "delta");
    write(game / "data/levels/m.bin", "snow");
    write(game / source / "ai_paths/ai_path_0.dat", std::string_view("a\0b", 3));
    write(game / source / "ai_paths/summary.lst", "rating");
    CourseProject course(game, source + config, project);
    for (const auto id : {"", "../x", "Snow", "Special", "a/b", "a\\b", "practice", "x:y"})
        rejects([&] { course.create_track(id); });
    rejects([&] { course.create_track("valley"); }); // required map is missing
    expect(!fs::exists(project / target / "object_data.txt"), "Incomplete template published a partial track");
    write(game / source / "map.tga", "map");
    course.edit(0, 0, 0, "{4,5,6}");
    rejects([&] { course.create_track("valley"); });
    course.save();
    course.create_track("Valley");
    expect(course.course() == target + config && !course.dirty() && !course.can_undo(), "New track retained old history");
    expect(read(project / target / "object_data.txt").contains("{4,5,6}") &&
           read(project / target / "night/level_data.txt").contains(target + config), "Variant lost saved edits or ground link");
    const auto fields = read_settings(project / target / config);
    expect(text(fields, "material_binary_map") == target + "material_map.bin" &&
           text(fields, "height_map_delta_file") == target + "height_delta.bin" &&
           text(fields, "binary_map_file") == "base.bin", "New track can edit the original maps");
    expect(read(project / target / "ai_paths/ai_path_0.dat") == std::string("a\0b", 3) &&
           read(project / target / "ai_paths/summary.lst") == "rating", "New track lost CPU routes");
    course.edit(0, 0, 0, "{7,8,9}");
    course.save();
    course.create_track("next");
    expect(read(project / target / "object_data.txt").contains("{7,8,9}") &&
           read(project / source / "object_data.txt").contains("{4,5,6}") &&
           read(game / source / "object_data.txt") == objects, "Creating a track mutated the template");
    rejects([&] { course.create_track("valley"); });
}

void private_course(const fs::path& root, std::string_view config) {
    Scratch scratch;
    CourseProject work(root, config, scratch.path / "preview");
    const auto& objects = work.documents().front().records;
    const auto count = objects.size();
    auto scenery = count, fence = count;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* target = work.clone_target(i);
        if (!target) continue;
        if (target == find_setting(objects[i].children, "location_offset")) {
            expect(number(objects[i].children, "safety_spline") == 0, "Allowed a safety spline copy");
            if (fence == count) fence = i;
        } else if (scenery == count) scenery = i;
    }
    expect(scenery != count || fence != count, "No placeable object found");
    if (scenery != count) work.clone(scenery, "{100,200,300}");
    if (fence != count) work.clone(fence, "{1,0,-2}");
    work.save();
    work.reload();
    const auto& loaded = work.documents().front().records;
    expect(loaded.size() == count + (scenery != count) + (fence != count), "Placement missing after save");
    if (scenery != count)
        expect(vector3(loaded[count].children, "loc").z == 300, "Original object clone was not saved");
    if (fence != count)
        expect(vector3(loaded.back().children, "location_offset").z == -2 &&
               vector3_array(loaded.back().children, "control_points") == vector3_array(loaded[fence].children, "control_points"),
               "Original fence copy lost its offset or path");
}
} // namespace

int main(int argc, char** argv) {
    try {
        fog_fields();
         project_test();
         placement_defaults();
         fence_placement();
        track_variant();
        recovery_test();
        asset_recovery();
        recovery_conflicts();
        if (argc == 3) private_course(argv[1], argv[2]);
        else if (argc != 1) throw std::runtime_error("Usage: test_course_project [GAME_DIR CONFIG]");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

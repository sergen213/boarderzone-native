#include "course_project.hpp"
#include "asset_recovery.hpp"
#include "new_downhill.hpp"
#include "overlay_file.hpp"
#include "path_report.hpp"
#include "recovery_codec.hpp"
#include "rival_routes.hpp"
#include "route_edit.hpp"
#include "ride_surface.hpp"
#include "terrain_brush.hpp"
#include "trick_judge.hpp"
#include "trajectory.hpp"
#include "world_config.hpp"

#include <bit>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;
void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}
template<class Error = std::runtime_error>
void rejects(auto operation) {
    try { operation(); }
    catch (const Error&) { return; }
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

fs::path scene_slot(const fs::path& project, std::string_view course) {
    return project / (".boarder-studio-recovery.scene." + std::to_string(recovery::checksum(course)));
}

void fog_fields() {
    const auto fog = course_fog(parse_settings("weather", "fog_start=22;"));
    expect(fog.start == 22 && fog.end == 1400 && fog.color == glm::vec3(0), "Fog defaults were not independent");
    const auto tinted = course_fog(parse_settings("weather", "fog_color={1,0,0};fog_end=800;"));
    expect(tinted.start == 700 && tinted.end == 800 && tinted.color.r == 1, "Fog start fallback changed");
    rejects([] { course_fog(parse_settings("weather", "fog_end=700;")); });
    rejects([] { course_fog(parse_settings("weather", "fog_color={1,0};")); });
    const auto sparse = course_light(parse_settings("weather",
        "Light_Class { ambient_color={0.25,0.5,1}; fog_end=900; };"));
    expect(sparse.background == glm::vec3(0) && sparse.ambient == glm::vec3(.25f,.5f,1) &&
               sparse.sun_direction == glm::vec3(0,1,0) && sparse.sun_color == glm::vec3(1) &&
               sparse.sun_shadow_color == glm::vec3(1) && sparse.sun_intensity == 1 &&
               sparse.fog.start == 700 && sparse.fog.end == 900,
           "A sparse weather block lost the independent light and fog defaults");
    const auto revised = course_light(parse_settings("weather",
        "Light_Class { ambient_intensity=4; ambient_color={1,0.5,0}; ambient_intensity=2; Ambient_Intensity=3;"
        "sun_direction={0,0,0}; sun_direction={0,2,3}; sun_color={1,0,0}; sun_intensity=3;"
        "sun_shadow_color={0,1,1}; fog_end=300; fog_end=800; FOG_END=1000; };"));
    expect(revised.ambient == glm::vec3(2,1,0) && revised.sun_direction == glm::vec3(0,2,3) &&
               revised.sun_color == glm::vec3(1,0,0) && revised.sun_intensity == 3 &&
               revised.sun_shadow_color == glm::vec3(0,1,1) && revised.fog.end == 800,
           "Light assignments were not exact, ordered or independently scaled");
    rejects([] { course_light(parse_settings("weather", "Light_Class { sun_direction={0,0,0}; };")); });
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
    const std::string config = "data/levels/test/resource_config.txt";
    const std::string other = "data/levels/other/resource_config.txt";
    const auto slot = scene_slot(project, config), other_slot = scene_slot(project, other);
    const auto legacy = project / ".boarder-studio-recovery";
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
    CourseProject reopened(root, "Data\\Levels\\Test\\Resource_Config.txt", project);
    expect(!reopened.has_overlay() && !reopened.dirty() && reopened.has_recovery(),
           "Recovery alone became an active overlay or live edit");
    fs::rename(slot, legacy); // Previous releases stored this same journal in a project-wide slot.
    const auto legacy_bytes = read(legacy);
    CourseProject recovered(root, config, project);
    expect(recovered.has_recovery(), "An existing legacy draft was not offered to its course");
    CourseProject foreign(root, other, project);
    expect(!foreign.has_recovery(), "A legacy draft hid the other course's editor");
    rejects([&] { foreign.restore_recovery(); });
    foreign.edit(1, 0, 0, "8");
    foreign.autosave();
    const auto other_bytes = read(other_slot);
    CourseProject second(root, other, project);
    second.restore_recovery();
    expect(second.documents()[1].contents.contains("ambient_intensity=8;") && read(legacy) == legacy_bytes,
           "The other course did not recover its own changes");
    write(slot, other_bytes);
    CourseProject wrong_slot(root, config, project);
    expect(wrong_slot.has_recovery(), "The mismatched scoped draft did not surface");
    rejects([&] { wrong_slot.restore_recovery(); });
    rejects([&] { wrong_slot.discard_recovery(); });
    expect(read(slot) == other_bytes && read(legacy) == legacy_bytes,
           "A mismatched draft overwrote or removed existing work");
    fs::remove(slot);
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

    // Saving the legacy draft still uses its slot without changing the other draft.
    recovered.autosave();
    const auto journal = read(legacy);
    expect(journal != legacy_bytes && !fs::exists(slot) && read(other_slot) == other_bytes,
           "Updating a restored legacy draft duplicated it or overwrote another course");
    // The recovery must not interfere with publication or lookup of binary maps.
    rejects([&] { save_material_overlay(recovered, "data/levels/test/height.bin", "old tiles", "new"); });
    rejects([&] { save_material_overlay(recovered, map, "old tiles", ""); });
    rejects([&] { save_overlay_file(recovered, map, "old tiles", "new"); });
    save_material_overlay(recovered, map, "old tiles", "new");
    rejects([&] { save_material_overlay(recovered, map, "old tiles", "stale"); });
    save_material_overlay(recovered, map, "new", "expanded tiles");
    expect(read(project / map) == "expanded tiles" && read(root / map) == "old tiles" &&
           read(legacy) == journal, "Map save damaged original or recovery");
    recovered.save();
    expect(!recovered.has_recovery() && !fs::exists(legacy) && read(other_slot) == other_bytes &&
           read(project / objects) == changed && read(root / day) == sky && read(root / objects) == tree,
           "Recovered save removed another course's draft or lost data");

    write(legacy, "unrecognized old recovery");
    recovered.undo();
    recovered.undo();
    recovered.undo();
    recovered.autosave();
    expect(read(project / objects) == changed && read(legacy) == "unrecognized old recovery",
           "Autosave overwrote a saved overlay or an unrecognized legacy draft");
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
    const std::string config = "data/levels/test/resource_config.txt";
    const auto slot = scene_slot(project, config);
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
    rejects([&] { second.save(); });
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
    const std::string markers = "Start_Point {loc={8,0,8};quat={1,{0,0,0}};};\r\n"
                                "Start_Point {loc={24,0,8};quat={1,{0,0,0}};};\r\n"
                                "Check_Point_1 {loc={8,0,16};quat={1,{0,0,0}};};\r\n"
                                "Check_Point_2 {loc={8,0,24};quat={1,{0,0,0}};};\r\n"
                                "Finish_Point {loc={8,0,32};quat={1,{0,0,0}};};\r\n"
                                "Finish_Point {loc={24,0,32};quat={1,{0,0,0}};};\r\n"
                                "Fence {trimesh_idx_list=\"7,12\";location_offset={0,0,0};"
                                "control_points={{1,0,2},{3,0,4}};safety_spline=0;};\r\n";
    const std::string objects = "Tree {loc={1,2,3};quat={1,{0,0,0}};}; // keep this\r\n" + markers;
    const std::string weather = "Ground {ground_resource_file=\"Data\\Levels\\Snow\\Tracks\\Easy\\Resource_Config.txt\";};\r\n"
                                "Other {ground_resource_file=\"data/levels/common/ground.txt\";};\r\n"
                                "Sky {ambient_intensity=1;};\r\n";
    write(game / source / config, "height_map_delta_file=\"data/levels/d.bin\"; // shared terrain\r\n"
          "material_binary_map=\"Data/Levels/m.bin\";binary_map_file=\"base.bin\";"
          "materials_file=\"data/levels/palette.txt\";");
    write(game / source / "object_data.txt", objects);
    write(game / source / "night/level_data.txt", weather);
    const std::string sound = "data/levels/material_configs/snow.txt";
    const std::string old_sound = "sound_riding=\"slide.au\";sound_riding_volume=1;";
    const std::string new_sound = "sound_riding=\"slide.au\";sound_riding_volume=2;";
    write(game / "data/levels/palette.txt", "Material_Entry {Config_Entry {material_file=\"" + sound + "\";};};");
    write(game / sound, old_sound);
    write(game / "data/levels/common/ground.txt", "base");
    write(game / "data/levels/d.bin", "delta");
    write(game / "data/levels/m.bin", "snow");
    const auto route_bytes = [](float x) {
        std::string bytes;
        for (float z : {4.f, 12.f, 20.f, 28.f})
            for (auto word : {std::uint32_t{1}, std::bit_cast<std::uint32_t>(x),
                              std::bit_cast<std::uint32_t>(z), std::bit_cast<std::uint32_t>(20.f)})
                for (int shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<char>(word >> shift));
        return bytes;
    };
    const auto route = route_bytes(8);
    const auto route_file = "ai_paths/ai_path_0.dat";
    write(game / source / route_file, route_bytes(7));
    write(game / source / "ai_paths/summary.lst", "0 60 0\n");
    write(game / source / "ai_ratings.txt", "skill");
    write(game / source / "replays/replay_0.dat", "ghost");
    CourseProject course(game, source + config, project);
    for (const auto id : {"", "../x", "Snow", "Special", "a/b", "a\\b", "practice", "x:y"})
        rejects([&] { course.create_track(id); });
    rejects([&] { course.create_track("valley"); }); // required map is missing
    expect(!fs::exists(project / target / "object_data.txt"), "Incomplete template published a partial track");
    write(game / source / "map.tga", "map");
    course.edit(0, 0, 0, "{4,5,6}");
    rejects([&] { course.create_track("valley"); });
    course.save();
    const auto saved = read(project / source / "object_data.txt");
    write(project / "data/levels/d.bin", "raise");
    write(project / "data/levels/m.bin", "firm");
    write(project / source / "hires/24bit/map.tga", "detail");
    write(game / source / "lores/256/map.tga", "paletted");
    write(project / source / route_file, route);
    course.create_track("Valley");
    expect(course.course() == target + config && !course.dirty() && !course.can_undo(), "New track retained old history");
    expect(saved == "Tree {loc={4,5,6};quat={1,{0,0,0}};}; // keep this\r\n" + markers &&
           read(project / target / "object_data.txt") == saved &&
           read(project / target / "night/level_data.txt") ==
               "Ground {ground_resource_file=\"" + target + config + "\";};\r\n"
               "Other {ground_resource_file=\"data/levels/common/ground.txt\";};\r\n"
               "Sky {ambient_intensity=1;};\r\n", "Variant changed authored text beyond placements and the template ground link");
    const auto fields = read_settings(project / target / config);
    const auto material = text(fields, "material_binary_map"), height = text(fields, "height_map_delta_file");
    expect(material == target + "material_map.bin" && height == target + "height_delta.bin" &&
           read(project / material) == "firm" && read(project / height) == "raise" &&
           text(fields, "binary_map_file") == "base.bin" &&
           text(fields, "materials_file") == "data/levels/palette.txt", "Variant lost edited maps or changed shared terrain or sounds");
    expect(read(project / target / route_file) == route &&
           read(project / target / "ai_ratings.txt") == "skill" &&
           !fs::exists(project / target / "replays/replay_0.dat"), "Variant lost CPU routes or copied a ghost");
    const auto variant = course.current_installation();
    auto seed = std::uint32_t{1};
    const float ratings[]{.5f};
    const auto rivals = rival_routes(variant, course.course(), ratings, seed);
    const auto path = read_ai_path(variant.require(target + route_file));
    expect(rivals.size() == 1 && rivals.front().number == 0 && rivals.front().initial.seconds == 60 &&
           path.points.size() == 4 && path.points.front().x == 8 && path.points.back().z == 28,
           "A rival could not select the saved template route");
    expect(read(texture_file(variant, target + "map.tga").second) == "detail" &&
           read(texture_file(variant, target + "map.tga", {TextureResolution::low, TextureDepth::indexed}).second) == "paletted" &&
           read(texture_file(variant, target + "map.tga", {TextureResolution::medium, TextureDepth::true_color}).second) == "map",
           "A texture setting resolved to the wrong variant map");
    const auto gates = read_course_gates(project / target / "object_data.txt", {16, 16, 4, std::vector<float>(256)});
    expect(gates.size() == 6 && gates[0].stage == 0 && gates[1].stage == 0 && gates[1].center.x == 24 &&
           gates[4].stage == 3 && gates[5].stage == 3 && gates[5].center.x == 24,
           "Alternative start and finish gates were lost in the playable config");
    save_material_audio(course, sound, old_sound, new_sound);
    const auto shared_game = course.current_installation();
    const CourseProject template_course(game, source + config, project);
    expect(material_audio_files(template_course, shared_game) == std::vector{sound} &&
           material_audio_files(course, shared_game) == std::vector{sound} &&
           read(shared_game.require(sound)) == new_sound && read(game / sound) == old_sound,
           "An intentional shared sound edit was duplicated or changed the installation");

    CourseProject stale(game, target + config, project);
    stale.edit(0, 0, 0, "{40,50,60}");
    course.edit(0, 0, 0, "{7,8,9}");
    course.edit(1, 2, 0, "2");
    course.save();
    rejects([&] { stale.save(); });
    save_overlay_file(course, height, "raise", "lower");
    save_material_overlay(course, material, "firm", "soft");
    save_overlay_file(course, target + route_file, route, route_bytes(9));
    expect(read(project / target / "object_data.txt").contains("{7,8,9}") &&
           read(project / target / "night/level_data.txt").contains("ambient_intensity=2") &&
           read(project / source / "object_data.txt") == saved &&
           read(game / source / "object_data.txt") == objects &&
           read(game / source / "night/level_data.txt") == weather &&
           read(project / "data/levels/d.bin") == "raise" && read(project / "data/levels/m.bin") == "firm" &&
           read(project / source / route_file) == route,
           "Variant edits overwrote another session or a template resource");
    course.create_track("next");
    expect(read(project / "data/levels/next/tracks/easy/height_delta.bin") == "lower" &&
           read(project / "data/levels/next/tracks/easy/material_map.bin") == "soft",
           "A variant used stale binary maps as the next template");
    rejects([&] { course.create_track("valley"); });

    const auto late = scratch.path / "late-overlay";
    CourseProject first_tool(game, source + config, late);
    first_tool.edit(0, 0, 0, "{9,9,9}");
    first_tool.undo();
    write(late / "data/levels/d.bin", "late");
    first_tool.refresh_overlay();
    expect(first_tool.has_overlay() && first_tool.can_redo(), "Discovering a saved overlay lost the scene redo");
    CourseProject early_session(game, source + config, scratch.path / "another-overlay");
    write(early_session.project() / "data/levels/d.bin", "fresh");
    early_session.create_track("fresh");
    expect(read(early_session.project() / "data/levels/fresh/tracks/easy/height_delta.bin") == "fresh",
           "The first saved overlay asset was ignored when creating a variant");
}

void recorded_ai_route() {
    Scratch scratch;
    const auto game = scratch.path / "game", project = scratch.path / "project";
    const std::string course_dir = "data/levels/village/tracks/easy/";
    const auto config = course_dir + "resource_config.txt", paths = course_dir + "ai_paths/";
    write(game / config, "height_map_pixel_size=4;");
    write(game / (course_dir + "object_data.txt"), "Start_Point {loc={0,1,2};};");
    write(game / (course_dir + "night/level_data.txt"), "Light_Class {sun_direction={1,0,0};};");
    CourseProject course(game, config, project);

    std::array<AiRoutePoint, 10> points;
    for (std::size_t i = 0; i < points.size(); ++i)
        points[i] = {1u + static_cast<unsigned>(i % 3), float(i), -float(i), 20.f + float(i)};
    const auto first = next_ai_route(course, course.current_installation());
    expect(first == paths + "ai_path_0.dat" && !fs::exists(project),
           "An absent pool either skipped ordinal zero or created the project before the ride");
    append_ai_route(course, first, points);
    course.refresh_overlay();
    expect(course.has_overlay() && !fs::exists(game / first) &&
           !fs::exists(project / (paths + "summary.lst")),
           "Recording the first route did not create an independently playable project");
    const auto original = read(project / first);

    const auto base_summary = game / (paths + "Summary.lst"), summary = project / (paths + "Summary.lst");
    write(base_summary, "0 72 0\n");
    write(summary, "0 68 1\n");
    const auto later = paths + "ai_path_2.dat", custom = paths + "ai_path_01.dat";
    write(game / later, original);
    write(project / custom, original);

    const auto gap = next_ai_route(course, course.current_installation());
    expect(gap == paths + "ai_path_1.dat", "Recording skipped a real gap in the merged route pool");
    points[0].parameter = std::numeric_limits<float>::infinity();
    rejects([&] { append_ai_route(course, gap, points); });
    expect(!fs::exists(project / gap), "An invalid recording left a route in the active pool");
    points[0] = {2, 25.f, -73.f, 6.5f};
    append_ai_route(course, gap, points);
    const auto merged = course.current_installation();
    const auto saved = read_ai_path(merged.require(gap));
    expect(course_routes(course, merged) == std::vector{first, gap, later, custom} &&
           saved.points.size() == points.size() && saved.tags.front() == 2 &&
           saved.points.front().x == 25.f && saved.points.front().z == -73.f &&
           saved.parameters.front() == 6.5f,
           "Recording the missing slot did not expose the captured route and following slots to Studio");
    expect(read(project / first) == original && read(game / later) == original &&
           read(summary) == "0 68 1\n" && read(base_summary) == "0 72 0\n" && !fs::exists(game / gap),
           "Recording changed an existing route, summary or installed data");

    const auto next = next_ai_route(course, merged);
    const auto alias = project / (paths + "AI_PATH_3.DAT");
    write(alias, "");
    rejects([&] { append_ai_route(course, next, points); });
    expect(next_ai_route(course, course.current_installation()) == paths + "ai_path_4.dat" &&
           fs::file_size(alias) == 0 && !fs::exists(project / next),
           "A concurrent mixed-case route was overwritten or an openable empty DAT did not occupy its slot");
    fs::remove(alias);

    fs::create_directory(project / next);
    rejects([&] { append_ai_route(course, next, points); });
    expect(fs::is_directory(project / next), "Recording replaced an existing directory");
    fs::remove(project / next);
    fs::create_symlink(base_summary, project / next);
    rejects([&] { append_ai_route(course, next, points); });
    expect(fs::is_symlink(project / next) && read(base_summary) == "0 72 0\n",
           "Recording replaced or followed a route symlink");
}

void fresh_downhill() {
    Scratch scratch;
    const auto game = scratch.path / "game", project = scratch.path / "overlay";
    const std::string source = "data/levels/park/ramp/";
    const std::string target = "data/levels/ridge/tracks/easy/";
    const auto target_config = target + "resource_config.txt";
    const auto objects = source + "easy/object_data.txt";
    const std::string original = "Tree {loc={1,2,3};};";
    write(game / (source + "resource_config.txt"), "height_map_pixel_size=4;");
    write(game / objects, original);
    write(game / (source + "easy/night/level_data.txt"), "Light_Class {ambient_intensity=1;};");
    CourseProject course(game, source + "resource_config.txt", project);

    rejects([&] { course.create_downhill("../ridge", {}); });
    rejects([&] { course.create_downhill("PaRk", {}); });
    for (const DownhillDesign invalid : {DownhillDesign{512, 35}, DownhillDesign{640, 24}, DownhillDesign{640, 46}})
        rejects<std::invalid_argument>([&] { course.create_downhill("Ridge", invalid); });
    course.edit(0, 0, 0, "{4,5,6}");
    rejects([&] { course.create_downhill("Ridge", {}); });
    course.undo();
    CourseProject draft(game, course.course(), project);
    draft.edit(0, 0, 0, "{7,8,9}");
    draft.autosave();
    rejects([&] { course.create_downhill("Ridge", {}); });
    expect(draft.has_recovery(), "Creation removed another session's recovery");
    draft.discard_recovery();
    expect(!fs::exists(project / target), "Blocked creation staged course assets");

    // Empty directories are not indexed as assets. This blocks the final
    // config rename after the other fresh files have been published.
    fs::create_directories(project / target_config);
    rejects([&] { course.create_downhill("Ridge", {}); });
    expect(course.course() == source + "resource_config.txt" && course.can_redo() &&
           !course.dirty() && fs::is_directory(project / target_config),
           "Publication failure switched courses, lost redo or clobbered an existing path");
    for (const auto& entry : fs::recursive_directory_iterator(project / target))
        expect(entry.is_directory(), "Publication failure left a course asset or staging file");
    fs::remove(project / target_config);

    course.create_downhill("Ridge", {384, 45});
    expect(course.course() == target_config && course.has_overlay() && !course.can_redo(),
           "Fresh creation did not open the project course with independent history");
    const auto published = read(project / target_config);
    rejects([&] { course.create_downhill("RIDGE", {1024, 25}); });
    expect(read(project / target_config) == published && course.course() == target_config,
           "A case-insensitive conflict replaced or closed the existing course");

    CourseProject reopened(game, target_config, project);
    const auto& records = reopened.documents().front().records;
    const auto* start = find_setting(records, "Player_Start_Location");
    expect(start, "Fresh course did not provide an editable start");
    const auto* location = find_setting(start->children, "loc");
    expect(location, "Fresh start has no location");
    const auto record = static_cast<std::size_t>(start - records.data());
    reopened.edit(0, record, location - start->children.data(), "{257,0,120}");
    reopened.save();
    course.reload();
    expect(vector3(course.documents().front().records.at(record).children, "loc").x == 257 &&
           read(game / objects) == original && !fs::exists(project / objects),
           "Fresh course edits did not persist separately from the selected non-downhill course");
}

void fresh_trick_venues() {
    Scratch scratch;
    const auto game = scratch.path / "installed", project = scratch.path / "overlay";
    const std::string source = "data/levels/base/tracks/easy/";
    write(game / (source + "resource_config.txt"), "height_map_pixel_size=4;");
    write(game / (source + "object_data.txt"), "Tree {loc={1,2,3};};");
    write(game / (source + "day/level_data.txt"), "Light_Class {ambient_intensity=1;};");
    CourseProject course(game, source + "resource_config.txt", project);

    for (const auto invalid : {DownhillDesign{384, 30, CourseMode::Practice},
                               DownhillDesign{640, 30, CourseMode::BigAir},
                               DownhillDesign{384, 45, CourseMode::Halfpipe}})
        rejects<std::invalid_argument>([&] { course.create_downhill("line", invalid); });
    expect(!fs::exists(project / "data/levels/line"), "Rejected trick venue published assets");

    for (const auto mode : {CourseMode::BigAir, CourseMode::Halfpipe}) {
        const bool pipe = mode == CourseMode::Halfpipe;
        const DownhillDesign design{384, 30, mode};
        const std::string id = pipe ? "bowl" : "kicker";
        const auto folder = "data/levels/" + id + (pipe ? "/halfpipe/" : "/ramp/");
        const auto config = folder + "resource_config.txt";
        course.create_downhill(id, design);
        expect(course.course() == config && course_mode(config) == mode,
               "New event did not select the requested discipline");
        CourseProject reopened(game, config, project);
        const auto overlay = reopened.current_installation();
        expect(read_trick_judge(overlay, config).halfpipe == pipe &&
               reopened.documents().size() == 5 && !fs::exists(project / (folder + "easy/ai_paths")),
               "Trick venue did not reopen with its own judge and four weathers");
        for (const auto& doc : reopened.documents())
            if (!doc.weather.empty())
                expect(halfpipe_level(doc.records) == pipe, "Weather changed the authored discipline");

        // Collision must see the feature, and a sculpted change after reloading
        // must reach the same world position on both coarse and fine grids.
        const int x = design.center + (pipe ? design.pipe_half_width : 0), z = design.ramp_lip;
        const auto before = ride_surface_height(read_terrain(overlay, config), x, z);
        expect(before < design.height(z) - 1, "Authored wall or jump was flat on the collision surface");
        TerrainBrush brush(reopened);
        const int spacing = static_cast<int>(brush.spacing());
        brush.begin(x / spacing - 1, z / spacing - 1, TerrainTool::raise, 1, 3);
        brush.end();
        brush.save();
        course.reload();
        const auto edited = read_terrain(course.current_installation(), config);
        expect(ride_surface_height(edited, x, z) < before - 1 && !fs::exists(game / folder),
               "Sculpting did not reach the ride surface or modified the installation");
        rejects([&] { course.create_downhill(id, {}); });
        expect(course.course() == config, "Conflicting downhill creation displaced the open trick course");
    }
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
        recorded_ai_route();
        fresh_downhill();
        fresh_trick_venues();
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

#include "route_edit.hpp"
#include "asset_recovery.hpp"

#include <bit>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
using namespace boarder;

void expect(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}
void rejects(auto operation) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Unsafe AI route operation succeeded");
}
struct Scratch {
    fs::path path;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "boarder-route-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create temporary project");
        path = pattern;
    }
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
void write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream << bytes;
}
std::string read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    expect(bool(stream), "Missing AI route");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
std::string words(std::initializer_list<std::uint32_t> values) {
    std::string bytes;
    for (auto value : values)
        for (int shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<char>(value >> shift));
    return bytes;
}
std::string route(float x, float z, std::uint32_t tag = 2, std::uint32_t parameter = 0x7f800123) {
    return words({1, 0x3f800000, 0x40000000, 0xdeadbeef,
                  tag, std::bit_cast<std::uint32_t>(x), std::bit_cast<std::uint32_t>(z), parameter,
                  3, 0x80000000, 0x40a00000, 0x001100ff});
}
void encoded_route(const fs::path& output) {
    const AiRoutePoint samples[]{
        {2, -0.f, 2.5f, .75f}, {1, -0.f, 2.5f, -0.f},
        {3, -3.25f, -7.f, 12.5f}, {1, 9.f, -8.f, 45.f},
    };
    const auto bytes = encode_ai_route(samples);
    expect(bytes == words({2, 0x80000000, 0x40200000, 0x3f400000,
                           1, 0x80000000, 0x40200000, 0x80000000,
                           3, 0xc0500000, 0xc0e00000, 0x41480000,
                           1, 0x41100000, 0xc1000000, 0x42340000}),
           "Recorded AI path did not preserve the four little-endian words per sample");
    write(output, bytes);
    const auto loaded = read_ai_path(output);
    expect(loaded.points.size() == std::size(samples) && loaded.tags == std::vector<std::uint8_t>{2, 1, 3, 1} &&
           loaded.points[1].z == loaded.points[0].z && loaded.points[2].x == -3.25f &&
           std::bit_cast<std::uint32_t>(loaded.points[1].x) == 0x80000000 &&
           std::bit_cast<std::uint32_t>(loaded.parameters.at(1)) == 0x80000000,
           "AI reader lost a repeated opening record or its control bits");
}
void route_order_tests(const CourseProject& course, const fs::path& root, const std::string& directory) {
    const auto routes = directory + "ai_paths/";
    const auto& overlay = course.project();
    std::vector<std::string> expected;
    for (int i = 0; i <= 10; ++i) {
        expected.push_back(routes + "ai_path_" + std::to_string(i) + ".dat");
        write((i == 5 ? overlay : root) / expected.back(), route(float(i), 1));
    }
    for (const auto* extra : {"a.dat", "ai_path_01.dat", "ai_path_12.dat"})
        write(root / routes / extra, route(0, 1));
    expected.insert(expected.end(), {routes + "a.dat", routes + "ai_path_01.dat", routes + "ai_path_12.dat",
                                     routes + "route.dat"});
    const Installation indexed(root, {overlay});
    expect(course_routes(course, indexed) == expected, "Route choices lost numeric slots, overlay or gap boundary");
    fs::remove(overlay / expected[5]);
    const std::vector<std::string> remaining{
        expected[0], expected[1], expected[2], expected[3], expected[4], routes + "a.dat", routes + "ai_path_01.dat",
        expected[10], routes + "ai_path_12.dat", expected[6], expected[7], expected[8], expected[9], routes + "route.dat"};
    expect(course_routes(course, indexed) == remaining, "A vanished route did not terminate the active pool");
}

void recovery_tests(const CourseProject& course, const std::string& key, const std::string& other_key) {
    const auto file = course.project() / key;
    const auto saved = read(file);
    RouteEdit edit(course, key);
    expect(edit.key() == key, "Recovery did not identify the open route");
    edit.move(1, -9, 8); // Carry a signaling NaN through a position-only edit.
    edit.move(2, 5, -2);
    edit.set_control(2, 1, -12.5f);
    const auto delta = edit.recovery_data();
    RouteEdit other(course, other_key);
    rejects([&] { other.restore_recovery(delta); }); // Identical contents, different route.

    RouteEdit restored(course, key);
    rejects([&] { restored.restore_recovery(delta.substr(0, delta.size() - 1)); });
    rejects([&] { restored.restore_recovery(delta + "x"); });
    auto invalid = delta;
    invalid[invalid.size() - 16] = 4; // Invalid tag in the last DAT record.
    rejects([&] { restored.restore_recovery(invalid); });
    invalid = delta;
    invalid[invalid.size() - 9] = 0x7f; // x outside the coordinate range.
    rejects([&] { restored.restore_recovery(invalid); });
    invalid = delta.substr(0, delta.size() - 4) + words({0x7fc00000});
    rejects([&] { restored.restore_recovery(invalid); });
    expect(!restored.dirty() && !restored.can_undo() && !restored.can_redo() &&
           restored.path().points.at(1).x == 4, "Bad recovery partially changed the route");

    restored.restore_recovery(delta);
    const auto& path = restored.path();
    expect(restored.dirty() && path.points.at(1).x == -9 && path.points.at(1).z == 8 &&
           std::bit_cast<std::uint32_t>(path.parameters.at(1)) == 0x7f800123 &&
           path.points.at(2).x == 5 && path.points.at(2).z == -2 && path.tags.at(2) == 1 &&
           path.parameters.at(2) == -12.5f && path.path_tags == std::array{2u, 1u, 0u} &&
           read(file) == saved, "Recovery lost route fields or wrote the overlay prematurely");
    rejects([&] { restored.restore_recovery(delta); });
    restored.undo();
    expect(!restored.dirty() && !restored.can_undo() && path.path_tags == std::array{1u, 1u, 1u},
           "Undo did not roll back all recovered samples");
    restored.redo();
    restored.save();
    const auto changed = saved.substr(0, 16) + route(-9, 8).substr(16, 16) +
                         words({1, 0x40a00000, 0xc0000000, 0xc1480000});
    expect(!restored.dirty() && read(file) == changed, "Redo did not save exact recovered route bytes");
    RouteEdit reopened(course, key);
    rejects([&] { reopened.restore_recovery(delta); });
    restored.undo();
    reopened.restore_recovery(restored.recovery_data());
    reopened.save();
    expect(read(file) == saved, "Recovery after undo used the wrong saved baseline");
}

void route_switch_tests(const CourseProject& course, const std::string& key, const std::string& other_key) {
    const auto file = course.project() / key, other_file = course.project() / other_key;
    const auto before = read(file);
    RouteEdit active(course, key);
    active.move(1, 16, -3);
    active.save();
    const auto saved = read(file);
    active.undo();
    AssetRecovery pending(course, StudioAsset::route);
    pending.store(key, active.recovery_data());

    // Another editor publishes to the overlay while this course is still open.
    const auto external = route(28, 14, 3, 0x00000001);
    write(other_file, external);
    RouteEdit selected(course, other_key);
    expect(selected.path().points.at(1).x == 28 && selected.path().tags.at(1) == 3 &&
           std::bit_cast<std::uint32_t>(selected.path().parameters.at(1)) == 0x00000001,
           "Switching routes ignored the externally saved overlay");
    AssetRecovery on_disk(course, StudioAsset::route);
    rejects([&] { selected.restore_recovery(on_disk.data()); });

    RouteEdit restored(course, key);
    restored.restore_recovery(on_disk.data());
    expect(restored.path().points.at(1).x == active.path().points.at(1).x && read(file) == saved,
           "Restoring an undo across Save changed the playable route");
    expect(restored.undo() == 1 && !restored.dirty() && restored.path().points.at(1).x == 16,
           "Undo did not return to the externally visible saved point");
    expect(restored.redo() == 1 && restored.dirty(), "Redo lost the recovered point");
    restored.save();
    pending.discard();
    expect(read(file) == before && read(other_file) == external,
           "Saving a recovered route changed a different route or lost its original words");
}

void run() {
    Scratch scratch;
    encoded_route(scratch.path / "recorded.dat");
    const auto root = scratch.path / "game", project = scratch.path / "project";
    const std::string config = "data/levels/forest/ramp/resource_config.txt";
    const std::string directory = "data/levels/forest/ramp/easy/";
    const std::string key = directory + "ai_paths/route.dat";
    const auto input = root / directory / "AI_Paths/ROUTE.Dat";
    const auto original = route(4.f, -0.f);
    write(root / config, "height_map_pixel_size=4;");
    write(root / directory / "object_data.txt", "Start_Point {loc={0,1,2};};");
    write(root / directory / "night/level_data.txt", "Light_Class {sun_direction={1,0,0};};");
    write(root / directory / "replays/route.dat", original);
    write(root / directory / "AI_Paths/Nested/route.dat", original);
    write(root / directory / "AI_Paths/route.txt", original);
    write(root / "data/levels/forest/ramp/ai_paths/route.dat", original);
    write(root / "data/levels/forest/tracks/easy/ai_paths/route.dat", original);
    CourseProject course(root, config, project);
    expect(course_routes(course, Installation(root)).empty(), "Borrowed paths from outside the course");
    write(input, original);
    const Installation game(root);
    expect(course_routes(course, game) == std::vector{key}, "Missed mixed-case Easy route");
    rejects([&] { RouteEdit wrong(course, directory + "replays/route.dat"); });
    rejects([&] { RouteEdit nested(course, directory + "ai_paths/nested\\route.dat"); });
    RouteEdit edit(course, key);
    edit.move(1, 4, 0);
    edit.save();
    expect(!edit.can_undo() && !fs::exists(project), "A click or sign-only change wrote an overlay");
    rejects([&] { edit.move(2, std::numeric_limits<float>::quiet_NaN(), 0); });
    rejects([&] { edit.move(2, 5, std::numeric_limits<float>::infinity()); });
    rejects([&] { edit.set_control(0, 4, 1); });
    rejects([&] { edit.set_control(1, 0, 1); });
    rejects([&] { edit.set_control(1, 257, 1); });
    rejects([&] { edit.set_control(1, 3, std::numeric_limits<float>::quiet_NaN()); });
    rejects([&] { edit.set_control(1, 3, -std::numeric_limits<float>::infinity()); });
    expect(!edit.dirty() && !edit.can_undo(), "Rejected coordinates or controls changed the route");
    edit.move(1, -3.25f, 0);
    edit.move(0, 7, 8);
    expect(edit.undo() == 0 && edit.dirty(), "Undo cleared a different sample");
    expect(edit.undo() == 1 && !edit.dirty(), "Undo did not restore original words");
    expect(edit.redo() == 1 && edit.path().points.at(1).x == -3.25f, "Redo lost coordinate");
    edit.save();
    expect(!edit.dirty() && read(project / key) == route(-3.25f, -0.f),
           "Save changed tags, untouched coordinates or parameter payloads");
    edit.undo();
    expect(edit.dirty(), "Undo past a save did not mark route dirty");
    edit.move(1, 4, 32.75f);
    expect(!edit.can_redo(), "A new move did not replace the old branch");
    edit.save();
    expect(read(input) == original && read(project / key) == route(4, 32.75f), "Second save missed the overlay");

    route_order_tests(course, root, directory);
    const auto other_key = directory + "ai_paths/other.dat";
    write(input.parent_path() / "other.dat", read(project / key));
    CourseProject reopened(root, config, project);
    recovery_tests(reopened, key, other_key);
    route_switch_tests(course, key, other_key);
    RouteEdit loaded(reopened, key);
    expect(loaded.path().points.at(1).z == 32.75f, "Reopening ignored the saved route");
    loaded.set_control(1, 3, -0.f);
    expect(loaded.path().path_tags == std::array{1u, 0u, 2u} && loaded.path().tags.at(1) == 3,
           "Replacing a control left inconsistent tags");
    loaded.move(1, -2, 1);
    loaded.undo();
    expect(loaded.dirty() && loaded.can_redo(), "Undoing movement lost the control edit");
    loaded.set_control(1, 3, 0.f);
    expect(loaded.can_redo(), "A sign-only parameter edit discarded redo");
    loaded.set_control(1, 1, 0.f);
    expect(!loaded.can_redo(), "A new tag did not replace the old branch");
    loaded.save();
    expect(read(project / key) == route(4, 32.75f, 1, 0x80000000), "Retagging changed a signed zero or another word");
    expect(loaded.undo() == 1 && loaded.dirty() && loaded.path().tags.at(1) == 3, "Undo lost a tag-only edit");
    expect(loaded.undo() == 1 && loaded.path().path_tags == std::array{1u, 1u, 1u} &&
           std::bit_cast<std::uint32_t>(loaded.path().parameters.at(1)) == 0x7f800123,
           "Undo failed to restore the original control and payload together");
    RouteEdit legacy(reopened, key);
    legacy.restore_recovery(loaded.recovery_data());
    expect(std::bit_cast<std::uint32_t>(legacy.path().parameters.at(1)) == 0x7f800123,
           "Recovery lost the unsaved legacy payload after undo");
    legacy.move(1, 8, 9);
    rejects([&] { legacy.save(); });
    legacy.set_control(1, 2, 3);
    legacy.undo();
    rejects([&] { legacy.save(); });
    expect(read(project / key) == route(4, 32.75f, 1, 0x80000000),
           "Recovery published unverifiable non-finite input");
    legacy.redo();
    legacy.save();
    expect(read(project / key) == route(8, 9, 2, std::bit_cast<std::uint32_t>(3.f)),
           "A repaired legacy control could not be saved");
    legacy.undo();
    rejects([&] { legacy.save(); });
    legacy.undo();
    legacy.undo();
    legacy.save();
    loaded.save();
    expect(read(project / key) == route(4, 32.75f), "Undo across save failed to restore original control bytes");
    loaded.redo();
    loaded.redo();
    loaded.set_control(1, 1, -13.25f);
    loaded.move(1, -1, 2);
    loaded.save();
    expect(read(project / key) == route(-1, 2, 1, std::bit_cast<std::uint32_t>(-13.25f)),
           "A move lost a parameter-only edit or changed another record");
    loaded.undo();
    loaded.undo();
    expect(loaded.dirty() && loaded.path().parameters.at(1) == 0.f, "Undo failed to restore a parameter-only edit");
    loaded.redo();
    loaded.redo();
    expect(!loaded.dirty(), "Redo back to saved controls and coordinates left stale edits");
    RouteEdit controls(reopened, key);
    expect(controls.path().tags.at(1) == 1 && controls.path().parameters.at(1) == -13.25f,
           "Reopening lost saved control fields");
    for (unsigned tag : {2u, 3u}) {
        const auto before = read(project / key);
        controls.set_control(0, tag, 1.f);
        RouteEdit restored(reopened, key);
        restored.restore_recovery(controls.recovery_data());
        restored.save();
        const auto expected = words({tag}) + before.substr(4, 8) + words({0x3f800000}) + before.substr(16);
        expect(read(project / key) == expected, "Recovery changed another word while editing the first tag");
        RouteEdit saved(reopened, key);
        expect(saved.path().tags.at(0) == tag && saved.path().parameters.at(0) == 1.f,
               "Saved first control could not be reopened");
        restored.undo();
        restored.save();
        controls.undo();
    }
    controls.set_control(0, 1, 12.5f);
    auto concurrent = read(project / key);
    concurrent[15] ^= 1; // A parameter alone is still a conflicting edit.
    write(project / key, concurrent);
    rejects([&] { controls.save(); });
    expect(controls.dirty() && read(project / key) == concurrent, "Overwrote a concurrent edit");

    const auto replay = words({5, 1, 2, 1, 0, 4}) + std::string("R\0", 2) + std::string(218, '\0');
    write(project / key, replay);
    expect(read_trajectory_data(project / key).rider == "R", "Invalid replay fixture");
    rejects([&] { RouteEdit disguised(reopened, key); });
    expect(read(project / key) == replay && read(input) == original, "Replay or game data was modified");
    write(project / key, original.substr(0, original.size() - 1));
    rejects([&] { RouteEdit truncated(reopened, key); });
}
} // namespace

int main() try {
    run();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

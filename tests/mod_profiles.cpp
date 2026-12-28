#include "mod_profiles.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace {
using namespace boarder;

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-mods.XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create fixture directory");
        root = fs::canonical(pattern);
    }
    ~Directory() { fs::remove_all(root); }
};

void expect(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}
void rejects(auto operation, const char* message, std::string_view reason = {}) {
    try { operation(); }
    catch (const std::runtime_error& error) {
        if (!reason.empty()) expect(std::string_view(error.what()).contains(reason), error.what());
        return;
    }
    throw std::logic_error(message);
}
void write(const fs::path& path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << contents;
    output.close();
    expect(bool(output), "Cannot write fixture");
}
std::string contents(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

constexpr auto texture = "data/objects/sign.tga";
constexpr auto course = "data/levels/custom/tracks/easy/resource_config.txt";
constexpr auto first_course = "First/DATA/Levels/Custom/Tracks/Easy/Resource_Config.txt";

void fixture(const fs::path& root) {
    const auto game = root / "game";
    const auto file = root / "village.json";
    write(game / texture, "original");
    write(root / "First/DATA/Objects/Sign.TGA", "first");
    write(root / first_course, "name = \"Custom\";");
    write(root / "Second" / texture, "second");
    write(root / "Third" / texture, "third");
    write(file, R"({"format":1,"name":"Village evening","mods":[
        {"id":"base","version":"1.10.0","directory":"First","enabled":true},
        {"id":"paint","version":"2.3.4","directory":"Second","enabled":true,"dependencies":{"base":"1.9.5"}},
        {"id":"light","version":"1.0.0","directory":"Third","enabled":true},
        {"id":"missing","version":"1.0.0","min_native":"999.0.0","directory":"Moved","enabled":false}
    ]})");
}

void layers(const fs::path& root) {
    fixture(root);
    const auto game = root / "game";
    const auto file = root / "village.json";
    auto profile = load_mod_profile(file);
    const auto layer = root / "First";
    write(layer / "DATA/Objects/Mask.VdA", "overlay mask");
    write(layer / ".boarder-studio-recovery", "pending edits");
    write(layer / ".studio-123-.boarder-studio-recovery", "partial save");
    const auto report = inspect_mod_profile(game, profile);
    for (const auto* invalid : {"DATA/.boarder-studio-recovery", ".studio--.boarder-studio-recovery",
                                ".studio-12x-.boarder-studio-recovery", ".BOARDER-STUDIO-RECOVERY"}) {
        write(layer / invalid, "not recovery metadata");
        rejects([&] { inspect_mod_profile(game, profile); }, "Recovery exception accepted an unexpected file");
        fs::remove(layer / invalid);
    }
    const auto linked = layer / ".studio-456-.boarder-studio-recovery";
    fs::create_symlink(game / texture, linked);
    rejects([&] { inspect_mod_profile(game, profile); }, "Linked recovery metadata accepted");
    fs::remove(linked);
    expect(report.courses == std::vector<std::string>{course}, "A course provided by a mod disappeared");
    expect(report.conflicts.at(texture) == std::vector<std::string>{"base", "paint", "light"}, "Wrong conflict priority or path normalization");
    const auto viewed_texture = [&] { return contents(Installation(game, profile_overlays(file)).require("Data\\Objects\\Sign.tga")); };
    expect(viewed_texture() == "third", "Last enabled mod must win");
    expect(contents(texture_file(Installation(game, profile_overlays(file)), "Data\\Objects\\Mask.vda").second) ==
           "overlay mask", "Texture lookup lost the overlay's Targa alias");
    std::swap(profile.mods[1], profile.mods[2]);
    save_mod_profile(file, profile, game);
    expect(viewed_texture() == "second", "Moving a layer must change the effective texture");
    expect(inspect_mod_profile(game, profile).conflicts.at(texture) == std::vector<std::string>{"base", "light", "paint"},
           "The conflict report disagrees with the reordered load priority");
    profile.mods[1].enabled = profile.mods[2].enabled = false;
    save_mod_profile(file, profile, game);
    expect(viewed_texture() == "first", "Disabled mods still override earlier ones");
    profile.mods[0].enabled = false;
    const auto other = root / "alternate" / "original.json";
    fs::create_directory(other.parent_path());
    save_mod_profile(other, profile, game);
    const auto copy = load_mod_profile(other);
    expect(copy.mods[2].dependencies.at("base") == "1.9.5" && copy.mods[2].directory == root / "Second" &&
           copy.name == "Village evening" && copy.mods[2].version == "2.3.4", "Save As changed profile identity or paths");
    expect(contents(Installation(game, profile_overlays(other)).require(texture)) == "original", "Disabling all mods did not restore the original");
    expect(viewed_texture() == "first" && contents(game / texture) == "original" && contents(root / "Second" / texture) == "second",
           "Saving an alternate profile changed the original profile or an asset");
}

void requirements(const fs::path& root) {
    fixture(root);
    const auto file = root / "village.json";
    const auto game = root / "game";
    auto profile = load_mod_profile(file);
    std::swap(profile.mods[1], profile.mods[2]);
    profile.mods[1].enabled = false;
    const auto initial = contents(file);
    const auto reject_save = [&] { save_mod_profile(file, profile, game); };
    profile.mods[0].enabled = false;
    rejects(reject_save, "Disabled dependency accepted", "Enable base, required by paint.");
    profile.mods[0].enabled = true;
    profile.mods[0].version = "1.9.4";
    rejects(reject_save, "Old dependency accepted");
    profile.mods[0].version = "1.9.5";
    std::swap(profile.mods[0], profile.mods[2]);
    rejects(reject_save, "Dependency loads after dependent", "Move base above paint");
    std::swap(profile.mods[0], profile.mods[2]);
    expect(inspect_mod_profile(game, profile).conflicts.at(texture) == std::vector<std::string>{"base", "paint"},
           "Moving the dependency above its dependent did not restore the load order");
    profile.mods[0].dependencies.emplace("paint", "1.0.0");
    rejects(reject_save, "Dependency cycle accepted");
    profile.mods[0].dependencies.clear();
    profile.mods[0].min_native = "999.0.0";
    rejects(reject_save, "Incompatible native version accepted");
    profile.mods[0].min_native = "0.0.0";
    profile.mods[1].id = "base";
    rejects(reject_save, "Duplicate disabled mod ID accepted");
    expect(contents(file) == initial, "A failed save damaged the existing profile");
    const auto broken = root / "broken.json";
    write(broken, R"({"format":1,"name":"Moved","mods":[{"id":"base","directory":"First","version":"1.0.0","enabled":true,"dependencies":{"absent":"1.0.0"}}]})");
    rejects([&] { profile_overlays(broken); }, "CLI accepted a missing dependency", "Add absent, required by base.");
    auto repair = load_mod_profile(broken);
    repair.mods[0].enabled = false;
    save_mod_profile(broken, repair, game);
    expect(profile_overlays(broken).empty(), "Could not repair profile by disabling dependent");
}

void preview_courses(const fs::path& root) {
    fixture(root);
    const auto game = root / "game";
    const auto file = root / "village.json";
    constexpr auto original_course = "data/levels/stock/tracks/easy/resource_config.txt";
    constexpr auto ground_config = R"(binary_map_file = "Data\Levels\Shared\Ground.bin";
                                      height_map_pixel_size = 4; height_map_delta_file = "";)";
    write(game / original_course, ground_config);
    write(root / first_course, ground_config);
    std::string ground(24, '\0'); // 2 by 2, little endian float samples.
    ground[0] = ground[4] = 2;
    ground[10] = char(0x80);
    ground[11] = char(0x3f);
    write(game / "data/levels/shared/ground.bin", ground);
    // A bad roster is not a dependency of an ordinary course preview.
    write(root / "Second/data/characters/player_types.txt", "");
    const auto report = inspect_mod_profile(game, load_mod_profile(file));
    expect(report.courses == std::vector<std::string>{course, original_course},
           "An unrelated roster hid the original or overlay-only course");
    expect(read_terrain(Installation(game, profile_overlays(file)), course).heights == std::vector<float>{4, 0, 0, 0},
           "The overlay-only course did not resolve terrain from the original installation root");

    expect(inspect_mod_profile(game, {"Originals", {}}).courses == std::vector<std::string>{original_course},
           "The original-only view retained an overlay course");
    const Installation originals(game);
    rejects([&] { read_terrain(originals, course); }, "The overlay course leaked into the original installation", "Missing game file");
    expect(read_terrain(originals, original_course).heights == std::vector<float>{4, 0, 0, 0},
           "The original course no longer resolves its terrain");
}

void disable_broken_directory(const fs::path& root) {
    const auto game = root / "game";
    const auto loop = root / "Loop";
    const auto file = root / "broken.json";
    write(game / texture, "original");
    fs::create_directory_symlink("Loop", loop);
    const auto broken = R"({"format":1,"name":"Broken","mods":[{"id":"loop","directory":"Loop","version":"1.0.0","enabled":true}]})";
    write(file, broken);
    auto repair = load_mod_profile(file);
    rejects([&] { inspect_mod_profile(game, repair); }, "A linked overlay was mounted", "Select a real directory for loop");
    rejects([&] { save_mod_profile(file, repair, game); }, "An enabled broken overlay was saved");
    expect(contents(file) == broken, "A failed validation overwrote the saved profile");

    repair.mods[0].enabled = false;
    save_mod_profile(file, repair, game);
    const auto restored = load_mod_profile(file);
    expect(!restored.mods[0].enabled && restored.mods[0].directory == loop && fs::is_symlink(loop),
           "Disabling did not retain the broken overlay for later repair");
    expect(contents(Installation(game, profile_overlays(file)).require(texture)) == "original",
           "Disabling the broken overlay did not restore the original resource");
}

void malformed(const fs::path& root) {
    const auto file = root / "malformed.json";
    const auto reject = [&](std::string_view data) {
        write(file, data);
        rejects([&] { load_mod_profile(file); }, "Malformed profile accepted");
    };
    reject(R"({"format":2,"name":"Newer schema","mods":[]})");
    reject(R"({"format":1,"name":"A","mods":[],"mods":[]})");
    reject(R"({"format":1,"name":"A","mods":[],"run":"ignored"})");
    reject(R"({"format":1,"name":"A","mods":[{"id":"x","directory":"First","enabled":1,"version":"1.0.0"}]})");
    reject(R"({"format":1,"name":"A","mods":[{"id":"x","directory":"First\u0000suffix","enabled":false,"version":"1.0.0"}]})");
    reject(R"({"format":1,"name":"A","mods":[{"id":"x","directory":"First","enabled":true,"version":"1.0.0dev"}]})");
    reject(R"({"format":1,"name":"A","mods":[{"id":"x","directory":"First","enabled":true,"version":"1.4294967296.0"}]})");
    reject(std::string(300, '[') + std::string(300, ']'));
    reject(std::string(1024 * 1024 + 1, ' '));
}

void protection(const fs::path& root) {
    fixture(root);
    const auto game = root / "game";
    const auto file = root / "village.json";
    auto profile = load_mod_profile(file);
    profile.mods[1].enabled = false;
    const auto forbidden = [&](const fs::path& path) {
        rejects([&] { save_mod_profile(path, profile, game); }, "Unsafe profile destination accepted");
    };
    forbidden(game / "profile.json");
    forbidden(root / "Second/profile.json");
    fs::create_directory_symlink(game, root / "alias");
    forbidden(root / "alias/profile.json");
    fs::create_directory_symlink(root / "Second", root / "paint-link");
    profile.mods[1].directory = root / "paint-link";
    forbidden(root / "Second/profile.json");
    expect(!fs::exists(game / "profile.json") && !fs::exists(root / "Second/profile.json"), "A protected tree was modified");
    const auto settings = root / "other.json";
    write(settings, "{\"private\":true}");
    forbidden(settings);
    expect(contents(settings) == "{\"private\":true}", "Unrelated settings overwritten");
    const auto link = root / "link.json";
    fs::create_symlink(file, link);
    forbidden(link);
    rejects([&] { profile_overlays(link); }, "Linked profile accepted");
    const auto temporary = root / "elsewhere.json.saving";
    fs::create_symlink(game / "data/objects/sign.tga", temporary);
    forbidden(root / "elsewhere.json");
    expect(contents(temporary) == "original", "Temporary profile followed a symlink");

    const auto first = root / "First";
    const auto check = [&] { inspect_mod_profile(game, profile); };
    for (const auto* name : {"DATA/run.EXE", "DATA/run.sh", "Saved_Data/state.txt", "unrelated/file.txt", "DATA/Objects/sign.tga"}) {
        write(first / name, "foreign");
        rejects(check, "Non-resource or ambiguous case alias accepted");
        fs::remove(first / name);
        if (fs::is_empty((first / name).parent_path())) fs::remove((first / name).parent_path());
    }
    fs::create_symlink(game / texture, first / "DATA/link.tga");
    rejects(check, "Linked overlay resource accepted");
    fs::remove(first / "DATA/link.tga");
    expect(inspect_mod_profile(game, profile).courses == std::vector<std::string>{course}, "Removing unsafe files did not restore the profile");
    auto nested = profile;
    write(game / "pack/data/objects/sign.tga", "nested");
    nested.mods[0].directory = game / "pack";
    rejects([&] { inspect_mod_profile(game, nested); }, "Nested game overlay accepted");
}
} // namespace

int main() {
    try {
        Directory directory;
        layers(directory.root / "layers");
        requirements(directory.root / "requirements");
        preview_courses(directory.root / "preview");
        disable_broken_directory(directory.root / "disable");
        malformed(directory.root / "malformed");
        protection(directory.root / "protection");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

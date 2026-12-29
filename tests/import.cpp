#include "diagnostics.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarderzone-import-XXXXXX").string();
        require(mkdtemp(pattern.data()), "Cannot create private test folder");
        root = pattern;
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

void zip(const fs::path& file, std::initializer_list<const char*> names, bool link = false) {
    std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
    auto* out = writer.get();
    require(out && archive_write_set_format_zip(out) == ARCHIVE_OK &&
        archive_write_open_filename(out, file.c_str()) == ARCHIVE_OK, "Cannot create test archive");
    for (auto name : names) {
        std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
        archive_entry_set_pathname(entry.get(), name);
        archive_entry_set_filetype(entry.get(), link ? AE_IFLNK : AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        archive_entry_set_size(entry.get(), link ? 0 : 1);
        if (link) archive_entry_set_symlink(entry.get(), "../private");
        require(archive_write_header(out, entry.get()) == ARCHIVE_OK, "Cannot write test member");
        if (!link) require(archive_write_data(out, "X", 1) == 1, "Cannot write test data");
    }
    require(archive_write_close(out) == ARCHIVE_OK, "Cannot finish test archive");
}

void rejected(const fs::path& source, const fs::path& target, std::string_view reason,
              const boarder::Progress& progress = {}, std::string_view language = {}) {
    try {
        boarder::import_game(source, target, progress, language);
        throw std::logic_error("Invalid import succeeded");
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).contains(reason),
                source.filename().string() + ": expected " + std::string(reason) + ", got " + error.what());
    }
    for (const auto& entry : fs::directory_iterator(target.parent_path()))
        require(!entry.path().filename().string().starts_with(target.filename().string() + ".previous."),
                "Failed import left a staging directory");
}

void exercise_package_selection() {
    Fixture fixture;
    const auto source = fixture.root / "disc", target = fixture.root / "game";
    fs::create_directories(source / "data/French");
    std::ofstream(source / "data/French/language.txt") << "French";

    // One embedded file and the directory record/footer from the disc format.
    std::string setup(1 + 1372 + 32, '\0');
    const auto put32 = [&](std::size_t at, std::uint32_t value) {
        for (unsigned byte = 0; byte < 4; ++byte) {
            setup[at + byte] = static_cast<char>(value & 0xff);
            value >>= 8;
        }
    };
    const std::string_view name = R"(Sub3\Data\Boards\board_types.txt)";
    setup[0] = 'X';
    setup.replace(1, name.size(), name);
    put32(1 + 1300, std::uint32_t{0} - 1);
    put32(1 + 1304, 1);
    put32(setup.size() - 16, 1);
    put32(setup.size() - 12, std::uint32_t{0} - 1372);
    setup.replace(setup.size() - 4, 4, "MFS3");
    const auto setup_path = source / "Setup.exe", cabinet = source / "data1.cab";
    std::ofstream(setup_path, std::ios::binary).write(setup.data(), setup.size());
    std::ofstream(cabinet, std::ios::binary) << "MSCF";

    const auto preview = boarder::inspect_archive(setup_path, "French");
    require(preview.at("edition") == "Supreme Snowboarding" && preview.at("language") == "French",
            "Selecting the Housemarque installer used an unrelated sibling cabinet");
    rejected(source, target, "Multiple game packages");

    fs::create_directory(source / "other");
    fs::rename(cabinet, source / "other/data1.cab");
    rejected(source, target, "Multiple game packages");
    fs::remove(source / "other/data1.cab");
    zip(source / "other.zip", {"Data/Boards/board_types.txt"});
    rejected(source, target, "Multiple game packages");

    fs::create_directory(source / "Mods");
    fs::rename(source / "other.zip", source / "Mods/other.zip");
    require(boarder::inspect_archive(source, "French").at("language") == "French",
            "An archive under Mods competed with the disc installer");
}

void exercise() {
    exercise_package_selection();
    Fixture fixture;
    auto source = fixture.root / "source.zip", target = fixture.root / "game";
    auto private_file = fixture.root / "private";
    std::ofstream(private_file) << "original";
    auto absolute = private_file.string();
    for (auto unsafe : {"..\\private", "C:\\private", "Data/../../private", absolute.c_str()}) {
        zip(source, {"Data/Boards/board_types.txt", unsafe});
        rejected(source, target, "Unsafe media path");
    }
    zip(source, {"Data/Boards/board_types.txt"}, true);
    rejected(source, target, "Links");
    zip(source, {"Data/Boards/board_types.txt", "data/BOARDS/BOARD_TYPES.TXT"});
    rejected(source, target, "Conflicting case-insensitive");
    zip(source, {"Game1/Data/Boards/board_types.txt", "Game2/Data/Characters/player_types.txt"});
    rejected(source, target, "Multiple game installations found (Game1, Game2)");
    zip(source, {"Game/Data/Boards/board_types.txt", "game/Data/Characters/player_types.txt"});
    rejected(source, target, "Conflicting case-insensitive game folders");
    zip(source, {"Pack/Mods/Snow/Data/Boards/board_types.txt"});
    rejected(source, target, "No Boarder Zone or Supreme Snowboarding data found");
    require(!fs::exists(target), "Published a rejected archive");
    zip(source, {"Game/BoarderZ.exe", "Game/Other.dll", "Game/Data/Boards/board_types.txt",
                 "Game/Data/Boards/snow.ICB", "Game/Data/Boards/mask.VdA", "Game/Data/Boards/decal.VST",
                 "Game/Mods/Snow/Data/Boards/board_types.txt", "Game/Mods/Snow/Images/shadow.jpeg",
                 "Game/Saved_Data/Aux/Data/Boards/board_types.txt", "Game/Saved_Data/rider.sav",
                 "Game/Data/CRACK/unrelated.txt"});
    const auto preview = boarder::inspect_archive(source);
    const auto& resources = preview.at("resources");
    require(preview.at("edition") == "Boarder Zone" && preview.at("files") == 8 && preview.at("bytes") == 8,
            "Archive preview mixed program files with game resources or split a user subtree");
    for (const auto* path : {"mods/snow/data/boards/board_types.txt", "mods/snow/images/shadow.jpeg",
                              "saved_data/aux/data/boards/board_types.txt", "saved_data/rider.sav"})
        require(std::ranges::any_of(resources, [&](const auto& file) { return file.at("path") == path; }),
                "Archive preview stripped a save or mod path");
    for (const auto* path : {"data/boards/snow.icb", "data/boards/mask.vda", "data/boards/decal.vst"})
        require(std::ranges::any_of(resources, [&](const auto& file) { return file.at("path") == path; }),
                "Archive preview stripped an original Targa extension");
    require(!fs::exists(target), "Inspection published an installation");
    rejected(source, target, "cancelled", [](std::string_view phase, auto) { return phase != "Verifying game data"; });
    auto sheet = fixture.root / "disque été.CUE";
    auto track = fixture.root / "disque été.BIN";
    std::ofstream(sheet) << "FILE \"DISQUE été.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n";
    rejected(sheet, target, "Missing CUE data track");
    fs::create_symlink(private_file, track);
    rejected(sheet, target, "Missing CUE data track");
    fs::remove(track);
    std::ofstream(track, std::ios::binary) << std::string(2352, '\0');
    rejected(sheet, target, "sector header");
    rejected(track, target, "sector header");
    rejected(sheet, target, "cancelled", [](std::string_view phase, auto) { return phase != "Decoding raw CD sectors"; });
    std::ofstream(sheet) << "FILE \"../private\" BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\n";
    rejected(sheet, target, "Unsafe CUE filename");
    std::ofstream(sheet) << "FILE \"disque été.BIN\" BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    rejected(sheet, target, "Sound and music");
    std::ofstream(sheet) << "FILE \"disque été.BIN\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n"
                            "FILE \"absent.bin\" BINARY\nTRACK 02 AUDIO\nINDEX 01 00:00:00\n";
    rejected(sheet, target, "sector header"); // Game import never opens a separate soundtrack BIN.
    fs::remove(sheet);
    rejected(track, target, "matching CUE");
    std::string text;
    std::ifstream(private_file) >> text;
    require(text == "original", "Import wrote outside staging");

    // Real prefixes have unrelated symlinks. A game nested in drive_c should
    // get as far as verification, but the missing resources must not publish.
    auto prefix = fixture.root / "prefix";
    const auto installed = prefix / "pFx/Drive_C/Games/Boarder Zone";
    auto boards = installed / "Data/Boards";
    fs::create_directories(boards);
    fs::create_directory_symlink(fixture.root, prefix / "dosdevices");
    std::ofstream(boards / "board_types.txt") << "board { };";
    const auto backup = prefix / "Backup/Data/Boards";
    fs::create_directories(backup);
    std::ofstream(backup / "board_types.txt") << "not the installation in the prefix";
    const auto edition = installed / "boarderzone-edition.txt";
    std::ofstream(edition) << "Supreme Snowboarding\n";
    fs::create_directories(installed / "Saved_Data");
    std::ofstream(installed / "Saved_Data/language.txt") << "French";
    const auto proton = boarder::inspect_archive(prefix);
    require(proton.at("edition") == "Supreme Snowboarding" && proton.at("language") == "French" &&
            proton == boarder::inspect_archive(prefix / "pFx") && proton == boarder::inspect_archive(installed),
            "Prefix selection mixed in an unrelated copy or lost migration metadata");
    std::ofstream(edition) << "Supreme Snowboarding\nBoarder Zone\n";
    require(boarder::inspect_archive(prefix).at("edition") == "Unknown" &&
            boarder::game_edition(boarder::Installation(installed)) == "Unknown",
            "Stale edition text was accepted as a native edition marker");
    std::ofstream(edition) << "Supreme Snowboarding\n";
    std::ofstream(installed / "BoarderZ.exe") << "not executed";
    require(boarder::inspect_archive(installed / "BoarderZ.exe").at("edition") == "Boarder Zone",
            "The native edition marker overrode the source's original executable");
    std::ofstream(installed / "Supreme.exe") << "not executed";
    require(boarder::inspect_archive(installed).at("edition") == "Unknown" &&
            boarder::game_edition(boarder::Installation(installed)) == "Unknown",
            "Ambiguous executable names assigned an edition");
    std::ofstream(prefix / "BoarderZ.exe") << "not executed";
    rejected(prefix / "BoarderZ.exe", target, "No game data beside the selected executable");
    rejected(prefix, target, "cancelled", [](std::string_view, std::uintmax_t bytes) { return bytes == 0; });
    require(!fs::exists(target), "Published cancelled import");
    rejected(prefix, boards / "nested", "separate");
    fs::create_directory_symlink(boards, target);
    rejected(prefix, target, "symbolic link");
    fs::remove(target);
    fs::create_directory(target);
    std::ofstream(target / "save") << "retain";
    rejected(prefix, target, "not managed");
    std::ofstream(target / ".boarderzone-import") << "boarderzone-native installation 1\n";
    rejected(prefix, target, "No roster entries");
    std::ifstream(target / "save") >> text;
    require(text == "retain" && fs::file_size(boards / "board_types.txt") == 10,
            "Failed reimport changed the old installation or the source");
}

void write_file(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.write(text.data(), text.size());
    output.close();
    require(bool(output), "Cannot write importer fixture: " + path.string());
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "Cannot read importer fixture: " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write_mesh(const fs::path& path) {
    constexpr unsigned directory = 428, stride = 28, table = directory + 5 * stride, data = table + 4 * 8;
    constexpr std::array kinds{1u, 2u, 4u, 6u}, sizes{12u, 36u, 2u, 64u};
    std::array<char, data + 114> bytes{};
    const auto word = [&](unsigned offset, std::uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
    std::memcpy(bytes.data(), "SurRender database file\x1a", 24);
    std::memcpy(bytes.data() + 64, "\xde\xad\xba\xbe\xc0\x01\xbe\xef\0\1\0\0", 12);
    word(92, directory);
    word(96, 5);
    word(100, table);
    word(104, kinds.size());
    word(directory + 4, 0xffffffff);
    word(directory + 16, directory + stride);
    unsigned payload = data;
    for (unsigned i = 0; i < kinds.size(); ++i) {
        const auto node = directory + (i + 1) * stride;
        word(node, kinds[i]);
        word(node + 4, i);
        if (i + 1 < kinds.size()) word(node + 12, node + stride);
        word(table + i * 8, payload);
        word(table + i * 8 + 4, sizes[i]);
        payload += sizes[i];
    }
    constexpr std::uint32_t triangle[]{0, 1, 2};
    constexpr float vertices[]{0,0,0, 1,0,0, 0,0,1};
    constexpr float transform[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::memcpy(bytes.data() + data, triangle, sizeof(triangle));
    std::memcpy(bytes.data() + data + 12, vertices, sizeof(vertices));
    bytes[data + 48] = 'm';
    std::memcpy(bytes.data() + data + 50, transform, sizeof(transform));
    write_file(path, std::string_view(bytes.data(), bytes.size()));
}

fs::path previous_installation(const fs::path& destination) {
    fs::path previous;
    const auto prefix = destination.filename().string() + ".previous.";
    for (const auto& entry : fs::directory_iterator(destination.parent_path())) {
        if (!entry.path().filename().string().starts_with(prefix)) continue;
        require(previous.empty(), "Repair retained more than one previous tree");
        previous = entry.path() / "game";
    }
    require(fs::is_directory(previous), "Repair did not retain the previous installation");
    return previous;
}

void repair_transactions() {
    Fixture fixture;
    const auto source = fixture.root / "original", target = fixture.root / "installed";
    constexpr auto executable = "BoarderZ.exe", entitlement = ".boarderzone-import";
    constexpr auto payload = "Data/Boards/payload.txt", slot = "Saved_Data/Savegame_91.sav";
    constexpr auto language = "Saved_Data/language.txt", notes = "notes.unrecognized";
    constexpr auto rider = "Data/Characters/rider.txt", rig = "Data/Characters/bones.txt";
    constexpr auto other_rider = "Data/Characters/other.txt", mesh = "Data/Characters/other_mesh.txt";
    constexpr auto board = "Data/Boards/deck.txt", triangle = "Data/Boards/deck_tri.txt";
    constexpr auto board_config = R"(mat_file="Data/Boards/deck_material.txt"; tri_file="Data/Boards/deck_tri.txt";)";
    constexpr auto triangle_config = R"(hx_file="Data/Boards/deck.hx"; hx_mesh_name_lod0="m";)";
    write_file(source / executable, "unexecuted edition marker");
    write_file(source / "Data/Boards/board_types.txt", R"(board {board_config_file="Data/Boards/deck.txt";};)");
    write_file(source / board, board_config);
    write_file(source / triangle, triangle_config);
    write_file(source / "Data/Boards/deck_material.txt", "");
    write_file(source / "Data/Characters/player_types.txt",
               R"(player {player_config_file="Data/Characters/rider.txt"; bone_config_file="Data/Characters/bones.txt";};
                  player {player_config_file="Data/Characters/other.txt"; bone_config_file=""; mesh_config_file="Data/Characters/other_mesh.txt";};)");
    write_file(source / rider, "");
    write_file(source / rig, "");
    write_file(source / other_rider, "");
    write_file(source / mesh, "");
    write_mesh(source / "Data/Boards/deck.hx");
    // A single flat grid is enough for the verifier; each stock course
    // still needs its own resource index, objects and four weather variants.
    constexpr std::array<char, 24> grid{2, 0, 0, 0, 2}; // 2 by 2, followed by four zero floats.
    write_file(source / "Data/Levels/flat.bin", {grid.data(), grid.size()});
    for (const std::string environment : {"Alpine", "Forest", "Village"}) {
        for (const auto* difficulty : {"Easy", "Medium", "Hard"}) {
            const auto course = source / "Data/Levels" / environment / "Tracks" / difficulty;
            write_file(course / "resource_config.txt", R"(binary_map_file="Data/Levels/flat.bin"; height_map_delta_file="";)");
            write_file(course / "object_data.txt", "");
            for (const auto* weather : {"Night", "Sunset", "Day", "Cloudy"})
                write_file(course / weather / "level_data.txt", "");
        }
    }
    write_file(source / payload, "first");
    write_file(source / slot, "original save");
    write_file(source / language, "English\n");

    rejected(source / executable, source / "nested", "separate");
    rejected(source, target, "choose Automatic", {}, "French");
    require(!fs::exists(target), "Explicit disc language published an installed-game source");

    const auto occupied = fixture.root / "occupied";
    rejected(source, occupied, "Cannot atomically publish installation", [&](std::string_view phase, auto) {
        if (phase == "Ready to install") write_file(occupied / notes, "other owner's data");
        return true;
    });
    require(read_file(occupied / notes) == "other owner's data" && !fs::exists(occupied / entitlement),
            "Publication overwrote an unrelated destination created during import");

    boarder::import_game(source / executable, target, {});
    const boarder::Installation initial(target);
    require(boarder::game_edition(initial) == "Boarder Zone" && boarder::data_revision(initial) == "Unverified" &&
            !fs::exists(target / executable), "Import confused the edition marker with recognized release data or copied the program");

    constexpr auto malformed = "invalid_data = {";
    write_file(source / rider, malformed);
    rejected(source, target, "rider.txt at byte");
    require(read_file(target / rider).empty() && read_file(source / rider) == malformed,
            "Reimport with malformed rider data published or changed the source");
    write_file(source / rider, "");

    const auto overlay = fixture.root / "rider-overlay";
    const auto verify_rejected = [](const boarder::Installation& game, std::string_view expected) {
        try {
            boarder::verify_installation(game);
        } catch (const std::runtime_error& error) {
            require(std::string_view(error.what()).contains(expected), error.what());
            return;
        }
        throw std::runtime_error("Verified invalid configuration: " + std::string(expected));
    };
    write_file(target / rider, malformed);
    verify_rejected(initial, (target / rider).string() + " at byte");
    write_file(overlay / rider, "");
    write_file(overlay / rig, malformed);
    verify_rejected(boarder::Installation(target, {overlay}), (overlay / rig).string() + " at byte");
    write_file(overlay / rig, "");
    write_file(overlay / triangle, R"(hx_file=""; hx_mesh_name_lod0="m";)");
    verify_rejected(boarder::Installation(target, {overlay}), "Missing board setting: hx_file");
    write_file(overlay / triangle, triangle_config);
    boarder::verify_installation(boarder::Installation(target, {overlay}));
    write_file(target / rider, "");

    constexpr auto score = "Saved_Data/Village_Halfpipe_Easy_high_scores.txt";
    constexpr auto summary = "Data/Levels/Village/Tracks/Easy/AI_PATHS/Summary.lst";
    constexpr auto path = "Data/Levels/Village/Tracks/Easy/ai_paths/AI_Path_0.dat";
    write_file(target / other_rider, malformed);
    write_file(target / mesh, malformed);
    write_file(target / board, std::string(board_config) + "norm_friction_scale=\"fast\";");
    write_file(target / score, R"({"Rider",1,2,3,4,"day",""})");
    write_file(target / summary, "");
    write_file(target / path, "Truncated AI path");
    const auto has_failure = [](const nlohmann::json& report, std::string_view file) {
        return std::ranges::any_of(report.at("failed_tests"), [&](const auto& failure) {
            return failure.contains("path") && failure.at("path") == boarder::resource_key(file);
        });
    };
    const auto report = boarder::self_test(target, {});
    require(report.at("status") == "FAIL" && has_failure(report, other_rider) && has_failure(report, mesh) &&
            has_failure(report, board) && has_failure(report, path),
            "Self-test missed non-default rider, active board or AI path corruption");
    require(report.at("saves").at("high_score_tables_read") == 1 && !has_failure(report, score),
            "Self-test did not validate a complete saved high score table");
    write_file(target / score, R"({"Rider",1,2,3,4,"day"})");
    const auto bad_score = boarder::self_test(target, {});
    require(has_failure(bad_score, score) && bad_score.at("saves").at("high_score_tables_read") == 0,
            "Self-test accepted a truncated saved high score table");
    fs::remove(target / score);
    fs::remove(target / summary);
    fs::remove(target / path);
    write_file(target / other_rider, "");
    write_file(target / mesh, "");
    write_file(target / board, board_config);

    const auto retained = fixture.root / "retained";
    rejected(source, target, "Installation changed during import", [&](std::string_view phase, auto) {
        if (phase == "Already installed") {
            fs::rename(target, retained);
            write_file(target / entitlement, read_file(retained / entitlement));
            write_file(target / notes, "another managed tree");
        }
        return true;
    });
    require(read_file(target / notes) == "another managed tree" && read_file(retained / payload) == "first",
            "Stale unchanged path replaced or reported success for another installation");
    fs::remove_all(target);
    fs::rename(retained, target);

    const auto local_mod = "Mods/SNOW/Images/custom.txt";
    const auto new_mod = "Mods/Snow/Data/new.txt";
    write_file(target / slot, "live save");
    write_file(target / language, "German\n");
    write_file(target / local_mod, "local overlay");
    write_file(target / notes, "old tree only");
    write_file(source / payload, "newer"); // Same size, different original game data.
    write_file(source / new_mod, "bundled overlay");

    rejected(source, target, "choose Automatic", {}, "French");
    require(read_file(target / language) == "German\n", "Unsupported disc language changed the installed language");
    rejected(source, target, "cancelled", [](std::string_view phase, auto) { return phase != "Ready to install"; });
    require(read_file(target / slot) == "live save" && read_file(target / payload) == "first" && !fs::exists(target / new_mod),
            "Last-checkpoint cancellation changed the existing game");

    rejected(source, target, "Source changed during import", [&](std::string_view phase, auto) {
        if (phase == "Ready to install") {
            write_file(source / payload, "third");
            fs::last_write_time(source / payload, fs::file_time_type{});
        }
        return true;
    });
    require(read_file(target / payload) == "first" && read_file(source / payload) == "third",
            "Publishing stale staged data changed the installation or the edited source");
    rejected(source, target, "Installation changed during import", [&](std::string_view phase, auto) {
        if (phase == "Ready to install") write_file(target / slot, "latest live save");
        return true;
    });
    require(read_file(target / payload) == "first" && read_file(target / slot) == "latest live save",
            "Publishing stale staged saves discarded a newer save");

    boarder::import_game(source, target, {});
    const boarder::Installation repaired(target);
    require(read_file(target / payload) == "third" && read_file(target / slot) == "latest live save" &&
            read_file(target / language) == "German\n" && !fs::exists(target / notes),
            "Repair failed to replace game data or keep the installed save and language");
    const auto& saved_mod = repaired.require(local_mod);
    const auto& bundled_mod = repaired.require(new_mod);
    require(read_file(saved_mod) == "local overlay" && read_file(bundled_mod) == "bundled overlay" &&
            saved_mod.parent_path().parent_path() == bundled_mod.parent_path().parent_path(),
            "Repair split a case-insensitive mod across directories or lost its files");
    const auto previous = previous_installation(target);
    require(read_file(previous / payload) == "first" && read_file(previous / slot) == "latest live save" &&
            read_file(previous / notes) == "old tree only" && read_file(source / slot) == "original save",
            "Repair lost the previous tree, overwrote the original save or moved unrelated files into the new tree");
}

void original_installer(const fs::path& source) {
    Fixture fixture;
    const auto target = fixture.root / "installed";
    const auto preview = boarder::inspect_archive(source);
    require(preview.at("edition") == "Supreme Snowboarding" && preview.at("language") == "English",
            "Original installer was not recognized as the multilingual disc");
    boarder::import_game(source, target, {});
    require(boarder::data_revision(boarder::Installation(target)) == "European disc data",
            "Installed assets did not match the known European fingerprints");
    constexpr auto slot = "Saved_Data/Savegame_91.sav", mod = "Mods/Private/Data/custom.txt";
    write_file(target / slot, "private save");
    write_file(target / mod, "private overlay");
    const auto anchor = fixture.root / "edition-marker";
    fs::create_hard_link(target / "boarderzone-edition.txt", anchor);
    boarder::import_game(source, target, {});
    require(fs::equivalent(target / "boarderzone-edition.txt", anchor),
            "An identical verified original installer replaced the installed tree");

    boarder::import_game(source, target, {}, "French");
    const auto previous = previous_installation(target);
    const boarder::Installation repaired(target);
    require(boarder::inspect_installation(repaired).language == "French" &&
            boarder::data_revision(repaired) == "European disc data" &&
            read_file(target / slot) == "private save" && read_file(target / mod) == "private overlay" &&
            boarder::inspect_installation(boarder::Installation(previous)).language == "English" &&
            fs::equivalent(previous / "boarderzone-edition.txt", anchor),
            "Genuine installer repair failed to retain the old tree or the user data while changing language");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2) original_installer(argv[1]);
        else {
            require(argc == 1, "Usage: test_import [/path/to/original/Setup.exe]");
            exercise();
            repair_transactions();
        }
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#include "diagnostics.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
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
              const boarder::Progress& progress = {}) {
    try {
        boarder::import_game(source, target, progress);
        throw std::logic_error("Invalid import succeeded");
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).contains(reason), "Unexpected failure: " + std::string(error.what()));
    }
    for (const auto& entry : fs::directory_iterator(target.parent_path()))
        require(!entry.path().filename().string().starts_with(target.filename().string() + ".previous."),
                "Failed import left a staging directory");
}

void exercise() {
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
    rejected(source, target, "Multiple game installations");
    require(!fs::exists(target), "Published a rejected archive");
    zip(source, {"Game/BoarderZ.exe", "Game/Other.dll", "Game/Data/Boards/board_types.txt",
                 "Game/Data/Boards/snow.ICB", "Game/Data/Boards/mask.VdA", "Game/Data/Boards/decal.VST",
                 "Game/Mods/Snow/Data/Boards/board_types.txt", "Game/Data/CRACK/unrelated.txt"});
    const auto preview = boarder::inspect_archive(source);
    const auto& resources = preview.at("resources");
    require(preview.at("edition") == "Boarder Zone" && preview.at("files") == 5 && preview.at("bytes") == 5 &&
            resources.back().at("path") == "mods/snow/data/boards/board_types.txt",
            "Archive preview mixed program files with game resources or split an overlay");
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
    fs::remove(sheet);
    rejected(track, target, "matching CUE");
    std::string text;
    std::ifstream(private_file) >> text;
    require(text == "original", "Import wrote outside staging");

    // Real prefixes have unrelated symlinks. A game nested in drive_c should
    // get as far as verification, but the missing resources must not publish.
    auto prefix = fixture.root / "prefix";
    auto boards = prefix / "pfx/drive_c/Games/Boarder Zone/Data/Boards";
    fs::create_directories(boards);
    fs::create_directory_symlink(fixture.root, prefix / "dosdevices");
    std::ofstream(boards / "board_types.txt") << "board { };";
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
} // namespace

int main() {
    try { exercise(); }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#include "cd_audio.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using boarder::read_cd_audio;
constexpr std::uint64_t frame = 2352;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void reject(const fs::path& sheet, const char* reason) {
    try { (void)read_cd_audio(sheet); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error(reason);
}

struct Fixture {
    fs::path root;

    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarderzone-cd-audio-XXXXXX").string();
        require(mkdtemp(pattern.data()), "Cannot create private test folder");
        root = fs::canonical(pattern);
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

void write(const fs::path& path, std::string_view text) {
    std::ofstream output(path, std::ios::binary);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    require(static_cast<bool>(output), "Cannot write test disc file");
}

void check(const boarder::CdSong& song, unsigned number, const fs::path& file,
           std::uint64_t first, std::uint64_t count) {
    require(song.number == number, "CUE track number was lost");
    require(song.file == file, "Did not return the canonical BIN with its actual spelling");
    require(song.range.offset == first * frame && song.range.size == count * frame &&
            song.range.logical_size == count * frame, "Incorrect stored CD audio extent");
}

void mixed_disc() {
    Fixture fixture;
    const auto sheet = fixture.root / "Mixed.CuE", bin = fixture.root / "Disc Image.BiN";
    write(sheet, "FILE \"disc image.bin\" BINARY\n"
                 "TRACK 01 AUDIO\nINDEX 01 00:00:01\n"
                 "TRACK 02 MODE1/2352\nINDEX 00 00:00:03\nINDEX 01 00:00:04\n"
                 "TRACK 03 AUDIO\nINDEX 00 00:00:06\nINDEX 01 00:00:07\nINDEX 02 00:00:08\n"
                 "TRACK 04 AUDIO\nPREGAP 00:02:00\nINDEX 01 00:00:10\n");
    write(bin, "");
    fs::resize_file(bin, 12 * frame);
    const auto songs = read_cd_audio(sheet);
    require(songs.size() == 3, "Mixed-mode selection included a data track or lost audio");
    check(songs[0], 1, bin, 1, 2);
    check(songs[1], 3, bin, 7, 3);
    check(songs[2], 4, bin, 10, 2);

    const auto alias = fixture.root / "DISC IMAGE.BIN";
    write(alias, "");
    fs::resize_file(alias, 12 * frame);
    reject(sheet, "Accepted an ambiguous BIN name");
    fs::remove(alias);

    fs::resize_file(bin, 12 * frame - 1);
    reject(sheet, "Accepted a partial raw frame");
    fs::resize_file(bin, 10 * frame);
    reject(sheet, "Accepted a track whose start is past the last complete frame");
    fs::resize_file(bin, 12 * frame);

    const auto link = fixture.root / "linked.cue";
    fs::create_symlink(sheet, link);
    reject(link, "Accepted a symlink to a CUE sheet");
    fs::create_directory_symlink(fixture.root, fixture.root / "directory-link");
    reject(fixture.root / "directory-link" / sheet.filename(), "Accepted a CUE sheet through a symlinked directory");
    fs::rename(bin, fixture.root / "backing.bin");
    fs::create_symlink(fixture.root / "backing.bin", bin);
    reject(sheet, "Accepted a symlink to the audio BIN");
    fs::remove(bin);
    fs::create_directory(bin);
    reject(sheet, "Accepted a directory as a BIN");
    fs::remove(bin);
    reject(sheet, "Accepted a missing audio BIN");
}

void audio_disc() {
    Fixture fixture;
    const auto sheet = fixture.root / "pure.cue", first = fixture.root / "first.bin", second = fixture.root / "second.bin";
    write(first, "");
    write(second, "");
    fs::resize_file(first, 4 * frame);
    fs::resize_file(second, 2 * frame);
    write(sheet, "FILE first.bin BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"
                 "FILE second.bin BINARY\nTRACK 02 AUDIO\nINDEX 01 00:00:01\n");
    const auto songs = read_cd_audio(sheet);
    require(songs.size() == 2, "Audio-only sheet did not produce both songs");
    check(songs[0], 1, first, 0, 4);
    check(songs[1], 2, second, 1, 1);

    fs::resize_file(second, frame);
    reject(sheet, "Ignored an invalid track in the second BIN");
    fs::resize_file(second, 2 * frame);
    fs::resize_file(first, (60ULL * 75 * 100 - 1) * frame);
    reject(sheet, "Accepted audio BINs totaling more than 100 minutes");

    write(sheet, "FILE missing-data.bin BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\n"
                 "FILE second.bin BINARY\nTRACK 02 AUDIO\nINDEX 01 00:00:00\n");
    const auto separate = read_cd_audio(sheet);
    require(separate.size() == 1, "Separate data-only BIN was required for playback");
    check(separate[0], 2, second, 0, 2);
}

void unsafe_selection() {
    Fixture fixture;
    const auto sheet = fixture.root / "audio.cue", bin = fixture.root / "audio.bin";
    write(bin, "");
    fs::resize_file(bin, frame);
    write(sheet, "FILE audio.bin BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    reject(sheet.filename(), "Accepted a relative CUE path");
    fs::create_directory(fixture.root / "another");
    reject(fixture.root / "another/../audio.cue", "Accepted traversal in the CUE path");
    auto nul = sheet.native();
    nul.append("\0.cue", 5);
    reject(nul, "Accepted NUL in the selected path");

    write(sheet, "FILE ../audio.bin BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    reject(sheet, "Accepted traversal in a referenced filename");
    std::string text = "FILE audio.bin BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    text.push_back('\0');
    write(sheet, text);
    reject(sheet, "Accepted NUL in the CUE contents");

    text.pop_back();
    text += "REM ";
    text.resize(boarder::cue_sheet_limit + 1, 'x');
    write(sheet, text);
    reject(sheet, "Accepted a CUE sheet over the size limit");

    const auto raw = fixture.root / "audio.raw";
    fs::rename(bin, raw);
    write(sheet, "FILE audio.raw BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    reject(sheet, "Accepted an audio companion without a BIN extension");
}
} // namespace

int main() {
    try { mixed_disc(); audio_disc(); unsafe_selection(); }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

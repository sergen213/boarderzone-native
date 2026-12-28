#include "cue_sheet.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::parse_cue_sheet;
using namespace std::string_view_literals;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void reject(auto action, const char* reason) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error(reason);
}

void layouts() {
    auto cooked = parse_cue_sheet(
        "\xef\xbb\xbf" "rem Example\r\nFILE intro.bin BINARY\r\nTRACK 01 AUDIO\r\nINDEX 01 02:00:00\r\n"
        "file \"Piste gelée.bin\" binary\r\n\ttrack 02 mode1/2048\r\n  index 01 01:02:03\r\n"
        "FILE outro.bin BINARY\nTRACK 03 AUDIO\nINDEX 01 00:00:00");
    require(cooked.filename == "Piste gelée.bin" && cooked.frame_size == 2048,
            "Did not select the data file with its original spelling");
    constexpr auto size = 1ULL << 33;
    constexpr auto start = ((60 + 2) * 75 + 3) * 2048ULL;
    auto range = cooked.range(size);
    require(range.offset == start && range.size == size - start && range.logical_size == size - start,
            "Cooked range used disc-relative offsets or truncated a large file");
    reject([&] { cooked.range(start); }, "Accepted an empty data track");
    reject([&] { cooked.range(size - 1); }, "Accepted partial cooked frame");
    std::array<std::byte, 2048> sector{};
    require(cooked.payload_offset(sector) == 0, "Stripped bytes from cooked image");

    auto mixed = parse_cue_sheet(
        "FILE disc.bin BINARY\nTRACK 01 MODE1/2352\nINDEX 00 00:00:00\nINDEX 01 00:02:00\n"
        "INDEX 02 00:03:00\nTRACK 02 AUDIO\nINDEX 00 00:05:00\nINDEX 01 00:07:00\n"
        "TRACK 03 AUDIO\nINDEX 01 00:08:00\n");
    range = mixed.range(601 * 2352);
    require(mixed.frame_size == 2352 && range.offset == 150 * 2352 && range.size == 225 * 2352 &&
            range.logical_size == 225 * 2048, "Included recorded pregap or audio in data");
    reject([&] { mixed.range(600 * 2352); }, "Accepted missing trailing audio");
    reject([&] { mixed.range(650 * 2352 + 1); }, "Accepted partial raw frame");

    auto synthetic = parse_cue_sheet(
        "FILE disc.bin BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\npostgap 00:02:00\n"
        "TRACK 02 MODE2/2352\nPREGAP 00:01:00\nINDEX 01 00:01:74\nPOSTGAP 00:02:00\n"
        "TRACK 03 AUDIO\nPREGAP 00:02:00\nINDEX 01 00:05:00\nPOSTGAP 00:02:00");
    range = synthetic.range(376 * 2352);
    require(range.offset == 149 * 2352 && range.size == 226 * 2352 && range.logical_size == 226 * 2048,
            "Counted synthetic gaps as stored frames");
}

void bad_sheets() {
    for (auto text : {
        "", "FILE disc.bin BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00",
        "TRACK 01 MODE1/2048\nINDEX 01 00:00:00",
        "FILE a BINARY\nFILE b BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00",
        "FILE a BINARY\nTRACK 01 MODE1/2048\nINDEX 00 00:00:00",
        "FILE a BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\nFILE b BINARY",
        "FILE a BINARY\nTRACK 01 AUDIO\nTRACK 02 MODE1/2352\nINDEX 01 00:00:00",
        "FILE a WAVE\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00",
        "FILE a BINARY\nTRACK 01 MODE2/2336\nINDEX 01 00:00:00",
        "FILE a BINARY\nTRACK 01 MODE2/2352\nINDEX 01 00:00:00\nTRACK 02 MODE1/2352\nINDEX 01 00:04:00",
        "FILE a BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\nTRACK 02 AUDIO\nINDEX 01 00:04:00",
        "FILE a BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\nFILE A BINARY\nTRACK 02 AUDIO\nINDEX 01 00:00:00"
    }) reject([&] { parse_cue_sheet(text); }, text);

    for (auto name : {"\"\"", "\"..\"", "../data", "sub/data", "..\\data", "C:disc.bin", "/data",
                      "\"bad\tname\"", "\"unterminated", "two files", "\"disc.bin\"extra"}) {
        auto sheet = std::string("FILE ") + name + " BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00";
        reject([&] { parse_cue_sheet(sheet); }, name);
    }
    for (auto indices : {
        "01 00:60:00", "01 00:00:75", "01 00:00:0", "01 00:00:0x", "01 00:00:00 extra",
        "02 00:00:00", "00 00:00:01\nINDEX 01 00:00:00", "01 00:00:00\nINDEX 01 00:00:01",
        "01 00:00:00\nTRACK 02 AUDIO\nINDEX 00 00:00:00\nINDEX 01 00:02:00",
        "01 00:00:00\nTRACK 03 AUDIO\nINDEX 01 00:02:00", "01 00:00:00\nUNKNOWN 1"
    }) {
        auto sheet = std::string("FILE a BINARY\nTRACK 01 MODE1/2352\nINDEX ") + indices;
        reject([&] { parse_cue_sheet(sheet); }, indices);
    }
    for (auto body : {
        "POSTGAP 00:02:00\nINDEX 01 00:00:00",
        "INDEX 00 00:00:00\nPOSTGAP 00:02:00\nINDEX 01 00:02:00",
        "INDEX 01 00:00:00\nPOSTGAP 00:00:75",
        "INDEX 01 00:00:00\nPOSTGAP 00:02:00\nPOSTGAP 00:02:00",
        "INDEX 01 00:00:00\nPOSTGAP 00:02:00\nINDEX 02 00:02:00",
        "INDEX 01 00:00:00\nPREGAP 00:02:00",
        "PREGAP 00:02:00\nPREGAP 00:02:00\nINDEX 01 00:00:00",
        "PREGAP 00:02:00\nINDEX 00 00:00:00\nINDEX 01 00:02:00"
    }) {
        auto sheet = std::string("FILE a BINARY\nTRACK 01 MODE1/2352\n") + body;
        reject([&] { parse_cue_sheet(sheet); }, body);
    }
    reject([] { parse_cue_sheet("FILE d\0.bin BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00"sv); },
           "Accepted embedded NUL");
    std::string big = "FILE a BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\nREM ";
    big.resize(boarder::cue_sheet_limit + 1, 'x');
    reject([&] { parse_cue_sheet(big); }, "Accepted oversized CUE sheet");
}

void frames() {
    auto mode1 = parse_cue_sheet("FILE a BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00");
    auto mode2 = parse_cue_sheet("FILE a BINARY\nTRACK 01 MODE2/2352\nINDEX 01 00:00:00");
    std::array<std::byte, 2352> frame{};
    for (int i = 1; i <= 10; ++i) frame[i] = std::byte{0xff};
    frame[15] = std::byte{1};
    require(mode1.payload_offset(frame) == 16, "Incorrect Mode 1 payload");
    reject([&] { mode1.payload_offset(std::span(frame).first(2351)); }, "Accepted truncated sector");
    reject([&] { mode2.payload_offset(frame); }, "Accepted wrong sector mode");
    frame[8] = std::byte{};
    reject([&] { mode1.payload_offset(frame); }, "Accepted damaged sector sync");
    frame[8] = std::byte{0xff};
    frame[15] = std::byte{2};
    frame[18] = frame[22] = std::byte{8};
    require(mode2.payload_offset(frame) == 24, "Incorrect XA Form 1 payload");
    frame[16] = std::byte{1};
    reject([&] { mode2.payload_offset(frame); }, "Accepted inconsistent XA subheaders");
    frame[20] = frame[16];
    frame[18] = frame[22] = std::byte{0x28};
    reject([&] { mode2.payload_offset(frame); }, "Accepted XA Form 2 sector");
}
} // namespace

int main() {
    try { layouts(); bad_sheets(); frames(); }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

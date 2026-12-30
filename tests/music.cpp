#include "music.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::string_literals;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-music-" + std::to_string(std::random_device{}()));

    Fixture() { check(fs::create_directory(root), "Cannot create music fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    fs::path write(const std::string& bytes, const char* filename) const {
        auto path = root / filename;
        std::ofstream output(path, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        return path;
    }

    json inspect(const std::string& bytes, const char* filename = "song.adp") const {
        return boarder::inspect_music(write(bytes, filename));
    }

    void reject(const std::string& bytes, std::string_view reason) const {
        try {
            inspect(bytes);
        } catch (const std::runtime_error& error) {
            if (std::string_view(error.what()).contains(reason)) return;
            throw;
        }
        throw std::runtime_error("Accepted corrupt ADP: " + std::string(reason));
    }
};

void music_gain() {
    using boarder::menu_music_gain;
    check(menu_music_gain(0.15624, 1.f) == 0.f && menu_music_gain(0.15625, 1.f) == 1.f / 64,
          "Menu fade crossed its first audible step at the wrong time");
    check(menu_music_gain(0.31249, .5f) == 0.f && menu_music_gain(0.3125, .5f) == 1.f / 64,
          "Menu gain was quantized before applying the saved volume");
    check(menu_music_gain(1.5, 0.f) == 0.f && menu_music_gain(1.5, .75f) == 7.f / 64 &&
          menu_music_gain(2.0, .75f) == 9.f / 64 && menu_music_gain(5.0, .75f) == 9.f / 64,
          "Changing the master or exceeding the fade length changed the menu gain envelope");
    check(boarder::music_stream_gain(.3f, .75f) == 14.f / 64, "Ride music used a different gain scale");
}

void mono_music(const Fixture& fixture) {
    // Nine-byte headers. The first block shares the predictor across both nibbles;
    // the next resets it and exercises both strict negative overflow results.
    const auto path = fixture.write("\x17\x42\x0b\x00\x02\x03\x9c\xff\x00\x79\x4b"
                                    "\x17\x42\x0a\x00\xbe\x03\x00\x00\x58\xff"s, "missing.adp");
    boarder::MusicTrack track(path, 16000, boarder::AdpLayout::mono);
    constexpr std::array expected{-89, -95, -80, -94, -32767, -32768};
    check(std::ranges::equal(track.next(), expected) && track.next().empty(),
          "Mono ADP lost nibble order, predictor state or block framing");
    track.rewind();
    check(std::ranges::equal(track.next(), expected) && track.next().empty(),
          "A mono loop did not restart at the first block");
}

void installed_music_wrap(const Fixture& fixture) {
    auto first = "\x17\x42\x00\x04\x63\x06\x00\x00\x00\x00\x00\x00\x19"s;
    first.resize(1024, '\0');
    const auto second = "\x17\x42\x0e\x00\x6c\x06\x9c\xff\x00\x64\x00\x00\x79\x4b"s;
    const auto header = "\x17\x42\x00\x04\x62\x06\x9c\xff\x00\x64\x00\x00"s;
    constexpr std::size_t payload = 1024 - 12;

    // The tail's final 0x79 leaves (-89, 99) at step indices (8, 0).
    // Decode the first header and its first payload byte (0x19) from that state.
    constexpr std::array carried{-83, 110, -68, 120, -66, 121, -64, 135, -42, 149, -39, 171, -37, 174,
                                 -35, 176, -33, 178, -31, 180, -29, 182, -28, 184, -24, 180};
    for (std::size_t missing : {0u, 1u, 13u, 1011u}) {
        auto tail = header;
        tail.resize(1024 - missing, '\0');
        tail.back() = '\x79';
        boarder::MusicTrack track(fixture.write(first + second + tail, "menu.adp"));
        const auto check_pass = [&](std::size_t before_second) {
            std::size_t frame = 0;
            for (auto pcm = track.next(); !pcm.empty(); pcm = track.next()) {
                for (std::size_t i = 0; i < pcm.size(); i += 2, ++frame) {
                    if (before_second == payload && frame == 0)
                        check(pcm[i] == 1 && pcm[i + 1] == -1, "Menu did not restart at the first block");
                    if (before_second != payload && frame < before_second && frame < carried.size() / 2)
                        check(pcm[i] == carried[2 * frame] && pcm[i + 1] == carried[2 * frame + 1],
                              "Menu wrap lost the tail predictors or skipped the first header bytes");
                    if (frame == before_second)
                        check(pcm[i] == -89 && pcm[i + 1] == 99, "Menu wrap missed the second header");
                    if (frame == before_second + 1)
                        check(pcm[i] == -71 && pcm[i + 1] == 95, "Menu wrap lost the second block state");
                }
            }
            check(frame == before_second + 2 + payload - missing, "Wrong menu frame count across EOF");
        };
        check_pass(payload);
        for (int repeat = 0; repeat < 2; ++repeat) {
            track.wrap_stream();
            check_pass(missing ? missing : payload);
        }
        track.wrap_stream();
        track.rewind();
        check_pass(payload);
    }

    // No second header to resume at: a one-frame file must remain playable on repeat.
    boarder::MusicTrack tiny(fixture.write(header + '\x79', "tiny.adp"));
    for (int pass = 0; pass < 2; ++pass) {
        if (pass) tiny.wrap_stream();
        check(std::ranges::equal(tiny.next(), std::array{-89, 99}) && tiny.next().empty(),
              "Tiny menu track did not restart cleanly");
    }
}

void music(const Fixture& fixture) {
    // Initial predictors -100, +100. Code 7 adds 11 and advances only
    // the left step to 16. Codes 4 and 11 then add 18 and subtract 4.
    const auto short_block = "\x17\x42\x00\x04\x62\x06\x9c\xff\x00\x64\x00\x00\x79\x4b"s;
    const auto menu = fixture.inspect(short_block, "MeNu.ADP");
    check(menu.at("sample_rate") == 22050 && menu.at("frames") == 2, "wrong menu speed or header length");
    check(menu.at("first_frame") == json::array({-89, 99}), "wrong nibble order or rounding");
    check(menu.at("last_frame") == json::array({-71, 95}), "channel state not independent");

    // Start both channels at the highest step, drive both below the negative
    // rail, then back above zero. The original left and right rails differ.
    auto full = "\x17\x42\x00\x04\x13\x06\x00\x00\x58\x00\x00\x58\xff\x77\x77"s;
    full.resize(1024, '\0');
    const auto song = fixture.inspect(full + short_block);
    check(song.at("first_frame") == json::array({-32767, -32768}), "incorrect negative saturation");
    check(song.at("pcm16_range") == json::array({-32768, 32767}), "incorrect PCM range");
    check(song.at("last_frame") == menu.at("last_frame"), "missing block restart");
    check(song.at("blocks") == 2 && song.at("frames") == 1014 && song.at("sample_rate") == 44100 &&
          song.at("duration_seconds") == 1014.0 / 44100, "incorrect duration for final short block");

    // A final header with just one stereo frame is playable, not padding.
    // Looping must return to the first block rather than repeat that frame.
    {
        fixture.inspect(full + short_block.substr(0, 13));
        boarder::MusicTrack loop(fixture.root / "song.adp");
        for (int pass = 0; pass < 2; ++pass) {
            if (pass) loop.rewind();
            const auto first = loop.next();
            check(first.size() == 2024 && first[0] == -32767 && first[1] == -32768,
                  "ADP loop did not start at the first stereo frame");
            const auto tail = loop.next();
            check(tail.size() == 2 && tail[0] == -89 && tail[1] == 99 && loop.next().empty(),
                  "ADP loop lost or padded its last stereo frame");
        }
    }

    // A 1025-byte block straddles two refills. Code 4 must use the step
    // established by code 7 immediately before the split, not a new header.
    auto long_block = short_block;
    long_block[2] = 1;
    long_block[4] = 0x63;
    long_block.insert(12, 1011, '\0');
    auto tiny = short_block;
    tiny[2] = 14;
    tiny[3] = 0;
    tiny[4] = 0x6c;
    const auto mixed = fixture.inspect(long_block + tiny + short_block.substr(0, 13));
    check(mixed.at("blocks") == 3 && mixed.at("frames") == 1016 &&
          mixed.at("last_frame") == menu.at("first_frame"), "ADP lengths or short tail miscounted");

    boarder::MusicTrack split(fixture.root / "song.adp");
    for (int pass = 0; pass < 2; ++pass) {
        if (pass) split.rewind();
        const auto first = split.next();
        check(first.size() == 2024 && first[0] == -100 && first[1] == 100 &&
              first[2022] == -89 && first[2023] == 99, "rewind did not discard partial ADP state");
    }
    const auto rest = split.next();
    check(rest.size() == 8 && rest[0] == -71 && rest[1] == 95 &&
          rest[2] == -89 && rest[3] == 99 && rest[4] == -71 && rest[5] == 95 &&
          rest[6] == -89 && rest[7] == 99 && split.next().empty(),
          "ADP predictors reset at a refill instead of a block boundary");

    // A file size of 1024 + 1 does not imply a one-byte trailing header.
    check(fixture.inspect(long_block).at("frames") == 1013, "valid ADP length rejected as partial header");
    fixture.reject(full + short_block.substr(0, 12), "incomplete");
    fixture.reject(tiny + short_block.substr(0, 5), "incomplete");
    auto broken = short_block;
    broken[6] = 0;
    fixture.reject(full + broken, "checksum");
    broken = short_block;
    broken[11] = 89;
    broken[4] = static_cast<char>(0xbb);
    fixture.reject(broken, "step index");
    for (int length : {0, 11, 12}) {
        broken = tiny;
        broken[2] = static_cast<char>(length);
        broken[4] = static_cast<char>(0x5e + length);
        fixture.reject(tiny + broken, "header");
    }
}
} // namespace

int main() {
    try {
        music(Fixture{});
        mono_music(Fixture{});
        installed_music_wrap(Fixture{});
        music_gain();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

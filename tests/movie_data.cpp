#include "movie_data.hpp"
#include "hms_lzss.hpp"
#include "hms_plane.hpp"

#include <algorithm>
#include <array>
#include <vector>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using nlohmann::json;
using std::string;

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-movie-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create movie fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }

    json inspect(const char* name, const string& bytes) const {
        const auto file = root / name;
        std::ofstream output(file, std::ios::binary);
        output << bytes;
        output.close();
        if (!output) throw std::logic_error("Cannot write movie fixture");
        return boarder::inspect_movie_data(file);
    }
    void reject(const char* name, const string& bytes) const {
        try { inspect(name, bytes); }
        catch (const std::runtime_error&) { return; }
        throw std::logic_error(string("Accepted invalid movie: ") + name);
    }
};

string le(std::uint32_t value, unsigned bytes = 4) {
    string out;
    for (unsigned i = 0; i < bytes; ++i) {
        out += static_cast<char>(value & 255);
        value >>= 8;
    }
    return out;
}

string plane(unsigned id, const string& groups, unsigned count) {
    return "\x20" + le(3 + groups.size()) + "\x10" + le(id, 1) + le(count, 2) + groups;
}
string group(char mode, const string& mask, unsigned bytes) {
    return mode + mask + le(bytes) + le(bytes) + string(bytes, 'x');
}
string frame(unsigned ms, const string& planes) {
    return "\x10" + le(9 + planes.size()) + le(ms) + planes;
}

void menu(const Directory& dir) {
    const auto name = "Menu.HMS";
    const auto header = "HMGM" + le(0x8000) + string(32, '\0') + le(3) + le(0) + le(4) +
                        le(32, 2) + le(32, 2) + string(129, 'x');
    const auto small = group(0x10, "\x80", 64);
    const auto first = frame(33, plane(0, group(0x10, "\xff\xff", 1024), 1) +
                                 plane(1, small, 1) + plane(2, small, 1));
    const auto empty = plane(1, {}, 0) + plane(2, {}, 0);
    const auto a = group(0x30, "\x80\x01", 4);
    const auto b = group(0x10, "\x40\x02", 128);
    const auto prefix = header + first;
    const auto tail = frame(33, plane(0, {}, 0) + empty) + "\xff" + le(0);
    const auto movie = prefix + frame(34, plane(0, a + b, 2) + empty) + tail;
    const auto info = dir.inspect(name, movie);
    if (info.at("duration_ms") != 100 || info.at("min_frame_ms") != 33 || info.at("max_frame_ms") != 34 ||
        info.at("frames") != 3 || info.at("width") != 32 || info.at("unchanged_frames") != 1 ||
        info.at("block_groups") != 5 || info.at("stored_block_bytes") != 1284)
        throw std::logic_error("HMS frame timing or group layout lost");
    dir.reject(name, movie.substr(0, movie.size() - 1));
    dir.reject(name, movie + "x");
    for (auto [offset, value] : {std::pair{4u, 1u}, {40u, UINT32_MAX}, {52u, 32u},
                                {186u, UINT32_MAX}, {190u, 0u}, {195u, 4u}, {210u, UINT32_MAX}})
        dir.reject(name, string(movie).replace(offset, 4, le(value)));
    dir.reject(name, header + frame(33, plane(0, {}, 0) + empty) + first + tail);
    dir.reject(name, string(movie).replace(204, 1, 1, '\x7f'));
    dir.reject(name, prefix + frame(34, plane(0, a + group(0x10, "\x40\x01", 128), 2) + empty) + tail);
    dir.reject(name, prefix + frame(34, plane(0, a, 2) + empty) + tail);
    dir.reject(name, prefix + frame(34, plane(0, a, 1) + plane(2, {}, 0) + plane(1, {}, 0)) + tail);
}

void playback(const Directory& dir) {
    using namespace boarder;
    const auto header = "HMGM" + le(0x8000) + string(32, '\0') + le(4) + le(0) + le(4) +
                        le(32, 2) + le(32, 2) + string(129, '\0');
    const auto fill = [](const string& mask, unsigned size, char value) {
        return '\x10' + mask + le(size) + le(size) + string(size, value);
    };
    const auto chroma = fill("\x80", 64, 32);
    const auto first = frame(66, plane(0, fill("\xff\xff", 1024, 32), 1) +
                                 plane(1, chroma, 1) + plane(2, chroma, 1));
    const auto empty = plane(1, {}, 0) + plane(2, {}, 0);
    const auto update = frame(67, plane(0, fill("\x80\x01", 128, 0), 1) + empty);
    const auto hold = frame(66, plane(0, {}, 0) + empty);
    const auto tail = hold + hold + "\xff" + le(0);
    dir.inspect("loop.hms", header + first + update + tail);
    HmsMovie clip(dir.root / "loop.hms");
    std::array<std::uint8_t, 32 * 32 * 4> pixels{};
    if (!clip.next(pixels) || pixels[0] != 132 || pixels[1] != 130 || pixels[2] != 132 || pixels[3] != 255)
        throw std::logic_error("Neutral HMS frame was not expanded from RGB565");
    if (!clip.next(pixels) || pixels[0] || pixels[8 * 4] != 132 || pixels[pixels.size() - 4])
        throw std::logic_error("HMS update lost unselected tiles or MSB-first order");
    if (clip.next(pixels) || clip.next(pixels) || pixels[0] || !clip.next(pixels) || pixels[0] != 132)
        throw std::logic_error("HMS did not hold and rewind");
    using namespace std::chrono_literals;
    using Step = MenuHmsPlayback::Step;
    auto now = MenuHmsPlayback::Clock::time_point{};
    MenuHmsPlayback timed(dir.root / "loop.hms");
    timed.play(true, now);
    for (unsigned red : {0, 132, 0, 0, 0, 0, 132, 0, 0, 0, 132}) {
        timed.advance(now += 40ms, pixels);
        if (pixels[0] != red) throw std::logic_error("HMS header/rewind changed the menu frame schedule");
    }

    // A distinct third picture is the terminal menu texture. The fourth
    // stored picture must not replace it, even on an overdue update.
    const auto penultimate = frame(66, plane(0, fill("\x80\x01", 128, 63), 1) + empty);
    dir.inspect("once.hms", header + first + update + penultimate + update + "\xff" + le(0));
    MenuHmsPlayback once(dir.root / "once.hms");
    now = {};
    once.play(true, now);
    pixels.fill(91);
    if (once.advance(now += 39ms, pixels) != Step::waiting || pixels[0] != 91)
        throw std::logic_error("Menu movie decoded before the first 40 ms threshold");
    once.play(false, now);
    if (once.advance(now += 1ms, pixels) != Step::changed || pixels[0] != 0)
        throw std::logic_error("Updating the repeat option reset the running movie clock");
    if (once.advance(now += 200ms, pixels) != Step::changed || pixels[0] != 132 ||
        once.advance(now, pixels) != Step::waiting)
        throw std::logic_error("Late menu movie update caught up more than one step");

    once.stop();
    if (once.advance(now += 3s, pixels) != Step::waiting || pixels[0] != 132)
        throw std::logic_error("Explicit stop did not retain the menu movie texture");
    once.play(false, now);
    if (once.advance(now += 39ms, pixels) != Step::waiting ||
        once.advance(now += 1ms, pixels) != Step::changed || pixels[0] != 0 ||
        once.advance(now += 40ms, pixels) != Step::changed || pixels[0] != 255)
        throw std::logic_error("Reactivation did not reset timing and preserve the decoder cursor");
    if (once.advance(now += 40ms, pixels) != Step::held || once.playing() || pixels[0] != 255)
        throw std::logic_error("One-shot menu movie did not stop on the last presented picture");

    once.play(true, now);
    if (once.advance(now += 3s, pixels) != Step::waiting || pixels[0] != 255)
        throw std::logic_error("Changing the repeat flag reactivated a finished menu movie");
    once.stop();
    once.play(true, now);
    if (once.advance(now += 40ms, pixels) != Step::held || pixels[0] != 255 ||
        once.advance(now += 40ms, pixels) != Step::held || pixels[0] != 255 ||
        once.advance(now += 40ms, pixels) != Step::changed || pixels[0] != 132)
        throw std::logic_error("Looping reactivation did not rewind from the retained terminal cursor");
    const auto reject = [](auto action) {
        try { action(); }
        catch (const std::runtime_error&) { return; }
        throw std::logic_error("Invalid HMS payload accepted");
    };
    reject([&] { clip.next(std::span(pixels).first(16)); });
    const auto bad = frame(67, plane(0, fill("\x80\x01", 128, 64), 1) + empty);
    dir.inspect("bad.hms", header + first + bad + tail);
    HmsMovie invalid(dir.root / "bad.hms");
    invalid.next(pixels);
    reject([&] { invalid.next(pixels); });
    MenuHmsPlayback invalid_menu(dir.root / "bad.hms");
    invalid_menu.play(false, now);
    invalid_menu.advance(now += 40ms, pixels);
    invalid_menu.advance(now += 40ms, pixels);
    reject([&] { invalid_menu.advance(now += 40ms, pixels); });

    const std::uint8_t packed[]{32, 0, 0, 0, 3, 'A', 'B', 0xee, 0xff, 0, 9};
    std::array<std::uint8_t, 32> decoded{};
    unpack_hms_group(packed, decoded);
    for (unsigned i = 0; i < decoded.size(); ++i)
        if (decoded[i] != 'A' + i % 2) throw std::logic_error("HMS ring overlap or wraparound lost");
    reject([&] { unpack_hms_group(std::span(packed).first(10), decoded); });

    std::array<std::uint8_t, 128> tiles{};
    for (unsigned i = 0; i < tiles.size(); ++i) tiles[i] = i % 16;
    const auto previous = tiles;
    const std::uint8_t mask[]{0xc0}, swap[]{8, 0, 0xf8, 0}, outside[]{0xff, 0, 0, 0};
    apply_hms_group(tiles, previous, 16, 0x30, mask, swap);
    for (unsigned i = 0; i < tiles.size(); ++i)
        if (tiles[i] != (i + 8) % 16) throw std::logic_error("HMS vectors read from the new frame");
    reject([&] { apply_hms_group(tiles, previous, 16, 0x30, mask, outside); });
}

// Optional private comparison with raw little-endian Hms::getRGBRect output.
void compare_movie(const fs::path& path, const fs::path& reference, unsigned width, unsigned height,
                   unsigned count, auto next) {
    std::ifstream expected(reference, std::ios::binary);
    std::vector<std::uint16_t> original(width * height);
    std::vector<std::uint8_t> rgba(original.size() * 4);
    for (unsigned frame = 0; frame < count; ++frame) {
        next(rgba);
        if (!expected.read(reinterpret_cast<char*>(original.data()), original.size() * 2))
            throw std::runtime_error("Missing original HMS frame");
        for (unsigned i = 0; i < original.size(); ++i) {
            const auto* p = rgba.data() + 4 * i;
            const unsigned rgb = ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3);
            if (rgb != original[i] || p[3] != 255)
                throw std::logic_error(path.string() + ": HMS frame " + std::to_string(frame) + " pixel " +
                    std::to_string(i) + " expected " + std::to_string(original[i]) + " got " + std::to_string(rgb));
        }
    }
    if (expected.peek() != EOF) throw std::logic_error("Unmatched reference frames");
    std::cout << reference.filename() << ": " << count << " frames matched\n";
}

string chunk(const string& id, const string& bytes) {
    return id + le(bytes.size()) + bytes + string(bytes.size() % 2, '\0');
}
string stream(const string& type, unsigned scale, unsigned rate, unsigned sample, const string& format) {
    const auto info = type + string(12, '\0') + le(scale) + le(rate) + le(0) + le(1) + le(0) + le(0) +
                      le(sample) + string(16, '\0');
    return chunk("LIST", "strl" + chunk("strh", info) + chunk("strf", format));
}

void intro(const Directory& dir) {
    const auto name = "intro.avi";
    const auto main = le(50000) + le(0) + le(0) + le(16) + le(1) + le(0) + le(2) + le(0) +
                      le(128) + le(96) + string(16, '\0');
    const auto bitmap = le(40) + le(128) + le(96) + le(1, 2) + le(24, 2) + "IV50" + string(20, '\0');
    const auto wave = le(2, 2) + le(1, 2) + le(8000) + le(16000) + le(8, 2) + le(4, 2) +
                      le(8, 2) + le(4, 2) + le(1, 2) + le(256, 2) + le(0, 2);
    const auto header = chunk("LIST", "hdrl" + chunk("avih", main) + stream("vidsIV50", 1, 20, 0, bitmap) +
                              stream("auds" + le(0), 8, 16000, 8, wave));
    const auto packets = chunk("LIST", "movi" + chunk("00dc", "odd") + chunk("01wb", "12345678"));
    const auto index = chunk("idx1", "00dc" + le(16) + le(4) + le(3) + "01wb" + le(0) + le(16) + le(8));
    const auto file = chunk("RIFF", "AVI " + header + chunk("JUNK", "x") + packets + index + chunk("LIST", "PRMI"));
    const auto info = dir.inspect(name, file);
    if (info.at("width") != 128 || info.at("height") != 96 || info.at("duration_ms") != 50 ||
        info.at("video").at("bytes") != 3 || info.at("audio").at("sample_rate_hz") != 8000 ||
        info.at("audio").at("samples_per_block") != 4 || info.at("audio").at("bytes") != 8)
        throw std::logic_error("AVI timing or padded packet length lost");
    const auto playback = boarder::intro_format(dir.root / name);
    if (playback.frame_us != 50000 || playback.sample_frames != 4 || playback.channels != 1)
        throw std::logic_error("Intro player counted compressed bytes as PCM samples");
    dir.reject(name, file.substr(0, file.size() - 1));
    dir.reject(name, string(file).replace(file.find("movi") - 4, 4, le(UINT32_MAX)));
    dir.reject(name, string(file).replace(file.find("strl") - 4, 4, le(12)));
    dir.reject(name, string(file).replace(file.find("vids") + 24, 4, le(0)));
    dir.reject(name, string(file).replace(file.find("avih") + 24, 4, le(2)));
    dir.reject(name, string(file).replace(file.rfind("strf") + 20, 2, le(0, 2)));
    dir.reject(name, string(file).replace(file.find("auds") + 32, 4, le(2)));
    dir.reject(name, string(file).replace(file.rfind("01wb") + 8, 4, le(15)));
    dir.reject(name, string(file).replace(file.rfind("00dc") + 12, 4, le(4)));
    dir.reject(name, string(file).replace(file.find("00dc"), 4, "02dc"));
    dir.reject(name, chunk("RIFF", "AVI " + header + packets));
}
} // namespace

int main(int argc, char** argv) try {
    Directory temp;
    menu(temp);
    playback(temp);
    intro(temp);
    if (argc == 4) {
        boarder::HmsMovie all(argv[1]);
        compare_movie(argv[1], argv[2], all.width(), all.height(), all.frames(),
                      [&](auto& rgba) { all.next(rgba); });
        using Playback = boarder::MenuHmsPlayback;
        Playback menu(argv[1]);
        auto now = Playback::Clock::time_point{};
        menu.play(true, now);
        compare_movie(argv[1], argv[3], menu.width(), menu.height(), 2 * menu.frames() + 4,
                      [&](auto& rgba) { menu.advance(now += Playback::interval, rgba); });
    } else if (argc != 1) throw std::invalid_argument("Expected MOVIE.hms ALL.rgb565 MENU.rgb565");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

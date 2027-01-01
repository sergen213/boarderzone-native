#include "media.hpp"
#include "render/canvas.h"
#include "render/pass_queries.h"
#include "render/shader_interface.h"

#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::string_literals;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void surface_draw_order() {
    using namespace hr::render;
    // Snow, deferred spray, second paint, board trail, opaque deck,
    // projected shadow, distant blended scenery.
    std::array<DrawItem, 7> draws{};
    draws[1].material.blend = BlendMode::AlphaBlend;
    draws[2].material.blend = BlendMode::Sum;
    draws[3].material.blend = BlendMode::AlphaBlend;
    for (unsigned i : {2u, 3u}) {
        draws[i].submitInOrder = true;
        draws[i].material.depthWrite = false;
    }
    draws[5].material.blend = BlendMode::Modulate;
    draws[6].material.blend = BlendMode::AlphaBlend;
    draws[6].sortDepth = 80;
    std::vector<std::uint32_t> order;
    drawOrder(draws, order);
    check(order == std::vector<std::uint32_t>{0, 2, 3, 4, 5, 6, 1},
          "Surface layers must precede the deck without pulling the remaining blends out of depth order");
    check(!castsShadow(draws[2].material) && !castsShadow(draws[3].material),
          "A blended surface layer cast an opaque shadow");
}

void gpu_pass_times() {
    using namespace hr::render;
    PassQueries queries;
    queries.reserve(GpuPass::scene);
    queries.reserve(GpuPass::shadow);
    queries.reserve(GpuPass::scene);
    std::array<std::uint64_t, PassQueries::maxQueries> stamps{100, 200, 101, 114, 117, 121, 125, 140};
    check(queries.durations(stamps, .25) == std::array{1., 7., 0., 0.},
          "Repeated scene flushes lost time or charged the shadow interval to the scene");
    stamps[7] = 124;
    check(queries.durations(stamps, .25)[1] < 0, "Backwards GPU time became a large positive spike");
    stamps[7] = 140;
    while (queries.reserve(GpuPass::sprites)) {}
    stamps.fill(100);
    check(queries.durations(stamps, .25)[2] < 0, "Published a partial GPU time after exhausting the query pool");
    queries.reset();
    queries.reserve(GpuPass::sprites);
    stamps[1] = stamps[3] = 112;
    check(queries.durations(stamps, .25) == std::array{0., 0., 3., 0.},
          "Reusing a query slot inherited the previous frame's draws");
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-media-" + std::to_string(std::random_device{}()));

    Fixture() { check(fs::create_directory(root), "Cannot create media fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    json inspect(const char* filename, const std::string& bytes) const {
        const auto path = root / filename;
        std::ofstream output(path, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        return boarder::inspect_media(path);
    }

    void reject(const char* filename, const std::string& bytes, std::string_view reason) const {
        try {
            inspect(filename, bytes);
        } catch (const std::runtime_error& error) {
            if (std::string_view(error.what()).contains(reason)) return;
            throw;
        }
        throw std::runtime_error("Accepted corrupt resource: " + std::string(reason));
    }
};

void textures(const Fixture& fixture) {
    std::string image(18, '\0');
    image[2] = 2;
    image[12] = image[14] = 2;
    image[16] = 32;
    image[17] = 8;
    image += "\x01\x02\x03\x00\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\xff"s;
    image += std::string(8, '\0') + "TRUEVISION-XFILE.\0"s;
    const auto rgba = fixture.inspect("corners.TGA", image);
    check(rgba.at("top_left_rgba") == json{10, 9, 8, 11} && rgba.at("bottom_right_rgba") == json{6, 5, 4, 7},
          "TGA read in file order instead of display order");
    check(rgba.at("alpha_range") == json{0, 255}, "TGA alpha range");
    std::array<std::uint8_t, 16> decoded;
    const auto allocate = [&](int width, int height) -> std::span<std::uint8_t> {
        check(width == 2 && height == 2, "TGA decode dimensions");
        return decoded;
    };
    boarder::decode_tga(fixture.root / "corners.TGA", allocate);
    check(decoded == std::array<std::uint8_t, 16>{10, 9, 8, 11, 14, 13, 12, 255, 3, 2, 1, 0, 6, 5, 4, 7},
          "TGA bottom-up BGRA conversion");
    using boarder::TexturePrecision;
    boarder::decode_tga(fixture.root / "corners.TGA", allocate, TexturePrecision::automatic_16);
    check(decoded == std::array<std::uint8_t, 16>{0, 0, 0, 0, 0, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0},
          "RGBA4444 alpha and color truncation");
    std::string opaque(18, '\0');
    opaque[2] = 10;
    opaque[12] = opaque[14] = 2;
    opaque[16] = 24;
    fixture.inspect("opaque.tga", opaque + "\x83\x3f\x83\xe7"s);
    boarder::decode_tga(fixture.root / "opaque.tga", allocate, TexturePrecision::automatic_16);
    check(decoded == std::array<std::uint8_t, 16>{231, 130, 57, 255, 231, 130, 57, 255,
                                                 231, 130, 57, 255, 231, 130, 57, 255},
          "RGB565 repeat packet or replicated low bits");
    boarder::decode_tga(fixture.root / "opaque.tga", allocate, boarder::texture_precision("4444", false));
    check(decoded[0] == 238 && decoded[1] == 136 && decoded[2] == 51 && decoded[3] == 255,
          "Explicit 4444 must override a 24-bit source even in true color");
    std::array<std::uint8_t, 4> mask{63, 131, 231, 127};
    boarder::reduce_color(mask.data(), boarder::texture_precision("1555", true));
    check(mask == std::array<std::uint8_t, 4>{57, 132, 231, 0}, "ARGB1555 one-bit alpha");
    mask[3] = 128;
    boarder::reduce_color(mask.data(), TexturePrecision::argb1555);
    check(mask[3] == 255, "ARGB1555 high bit");
    image.pop_back();
    fixture.reject("corners.tga", image, "trailer");

    std::string palette(18, '\0');
    palette[1] = 1;
    palette[2] = 9;
    palette[3] = 4;
    palette[5] = 2;
    palette[7] = 24;
    palette[12] = 4;
    palette[14] = 1;
    palette[16] = 8;
    palette[17] = 32;
    palette += "\x01\x02\x03\x04\x05\x06"s;
    const auto indexed = fixture.inspect("runs.tGa", palette + "\x81\x04\x01\x04\x05"s);
    check(indexed.at("top_left_rgba") == json{3, 2, 1, 255} && indexed.at("bottom_right_rgba") == json{6, 5, 4, 255},
          "TGA mixed repeat and literal packets");
    fixture.reject("runs.tga", palette + "\x83\x03"s, "outside palette");
    fixture.reject("runs.tga", palette + "\x84\x04"s, "exceeds image");
    auto cross = palette;
    cross[12] = cross[14] = 2;
    cross[17] = 48;
    fixture.inspect("cross.tga", cross + "\x82\x04\x00\x05"s);
    boarder::decode_tga(fixture.root / "cross.tga", allocate);
    check(decoded == std::array<std::uint8_t, 16>{3, 2, 1, 255, 3, 2, 1, 255, 6, 5, 4, 255, 3, 2, 1, 255},
          "TGA right-origin palette run crossing a row");
    const auto palette_pixels = decoded;
    boarder::decode_tga(fixture.root / "cross.tga", allocate, TexturePrecision::automatic_16);
    check(decoded == palette_pixels, "Indexed palette was requantized as RGB565");
    fixture.reject("runs.tga", palette + "\x03\x04\x05"s, "truncated");
    palette[2] = 1;
    palette[3] = 0;
    palette[5] = static_cast<char>(128);
    palette[12] = 26;
    const auto footer = std::string(8, '\0') + "TRUEVISION-XFILE.\0"s;
    fixture.reject("runs.tga", palette + std::string(126 * 3, '\0') + footer, "truncated");
    palette[12] = palette[13] = palette[14] = palette[15] = static_cast<char>(255);
    fixture.reject("runs.tga", palette, "dimensions");

    std::string empty(18, '\0');
    empty[0] = 3;
    empty[2] = 2;
    empty[16] = 24;
    check(fixture.inspect("map.tga", empty + "map").at("empty") == true, "ID-only map misidentified as pixels");
    fixture.reject("map.tga", empty + "ma", "truncated");
}

void packed_and_grayscale_targas(const Fixture& fixture) {
    const auto header = [](char type, char depth, char descriptor) {
        std::string bytes(18, '\0');
        bytes[2] = type;
        bytes[8] = 7;  // Canvas offset does not shift pixels in the decoded image.
        bytes[10] = 9;
        bytes[12] = bytes[14] = 2;
        bytes[16] = depth;
        bytes[17] = descriptor;
        return bytes;
    };
    std::array<std::uint8_t, 16> decoded;
    const auto allocate = [&](int width, int height) -> std::span<std::uint8_t> {
        check(width == 2 && height == 2, "Packed/grayscale TGA dimensions");
        return decoded;
    };
    using boarder::TexturePrecision;
    const auto rgb555 = header(2, 16, 0x10) + "\xf8\x8c\x00\x7c\xe0\x03\x1f\x00"s;
    const auto opaque = fixture.inspect("packed.VdA", rgb555);
    check(opaque.at("top_left_rgba") == json{0, 0, 255, 255} &&
          opaque.at("bottom_right_rgba") == json{25, 58, 197, 255} &&
          opaque.at("alpha_range") == json{255, 255}, "RGB555 inspector expansion or alpha");
    boarder::decode_tga(fixture.root / "packed.VdA", allocate, TexturePrecision::automatic_16);
    check(decoded == std::array<std::uint8_t, 16>{0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255, 25, 58, 197, 255},
          "Bottom-right RGB555 origin, channels or unused high bit");

    const auto argb1555 = header(10, 16, 0x31) + "\x82\xf8\x8c\x00\xe0\x03"s;
    const auto masked = fixture.inspect("masked.VST", argb1555);
    check(masked.at("top_left_rgba") == json{24, 57, 198, 255} &&
          masked.at("alpha_range") == json{0, 255}, "ARGB1555 inspector expansion or alpha range");
    boarder::decode_tga(fixture.root / "masked.VST", allocate);
    check(decoded == std::array<std::uint8_t, 16>{24, 57, 198, 255, 24, 57, 198, 255, 0, 255, 0, 0, 24, 57, 198, 255},
          "Top-right ARGB1555 origin or repeat packet crossing a row");

    const auto grayscale = header(3, 8, 0) + "\x11\x66\xa3\xef"s;
    const auto gray = fixture.inspect("gray.ICb", grayscale);
    check(gray.at("top_left_rgba") == json{163, 163, 163, 255} &&
          gray.at("bottom_right_rgba") == json{102, 102, 102, 255}, "Grayscale inspector corners");
    boarder::decode_tga(fixture.root / "gray.ICb", allocate, TexturePrecision::automatic_16);
    check(decoded == std::array<std::uint8_t, 16>{163, 163, 163, 255, 239, 239, 239, 255, 17, 17, 17, 255, 102, 102, 102, 255},
          "Bottom-left grayscale conversion or unwanted color quantization");

    const auto gray_runs = header(11, 8, 0x20) + "\x81\x61\x01\x00\xff"s;
    fixture.inspect("gray-runs.tga", gray_runs);
    boarder::decode_tga(fixture.root / "gray-runs.tga", allocate);
    check(decoded == std::array<std::uint8_t, 16>{97, 97, 97, 255, 97, 97, 97, 255, 0, 0, 0, 255, 255, 255, 255, 255},
          "Top-left grayscale repeat and literal packets");

    const auto footer = std::string(8, '\0') + "TRUEVISION-XFILE.\0"s;
    fixture.reject("short.vda", rgb555.substr(0, rgb555.size() - 1) + footer, "truncated");
    fixture.reject("short.vst", argb1555.substr(0, argb1555.size() - 1), "truncated");
    fixture.reject("short.icb", grayscale.substr(0, grayscale.size() - 1), "truncated");
    fixture.reject("short.tga", gray_runs.substr(0, gray_runs.size() - 1) + footer, "truncated");
    fixture.reject("overrun.tga", header(11, 8, 0) + "\x84\x61"s, "exceeds image");
    fixture.reject("gray-alpha.icb", header(3, 16, 0), "invalid grayscale TGA header");
}

void texture_mips() {
    using hr::render::buildMipChain;
    using hr::render::MipRounding;
    using Levels = std::vector<std::vector<std::uint8_t>>;

    const std::array<std::uint8_t, 4 * 4 * 4> rgba{
        1, 255, 0, 1,  0, 255, 0, 0,  252, 0, 253, 255,  255, 0, 255, 255,
        0, 255, 0, 0,  0, 255, 0, 0,  255, 0, 255, 255,  255, 0, 255, 255,
        0,   0, 0, 0,  0,   0, 0, 0,    0, 1,   0,   1,    0, 1,   0,   1,
        0,   0, 0, 0,  0,   0, 0, 0,    0, 1,   0,   1,    0, 1,   0,   1,
    };
    const auto round_up = MipRounding::UpForExactHalves;
    check(buildMipChain(4, 4, rgba, round_up) == Levels{
              {1, 255, 0, 1, 255, 0, 255, 255, 0, 0, 0, 0, 0, 1, 0, 1},
              {64, 64, 64, 65}},
          "exact-half mips must round all four byte lanes up at every level");
    check(buildMipChain(4, 4, rgba, MipRounding::Nearest) == Levels{
              {0, 255, 0, 0, 254, 0, 255, 255, 0, 0, 0, 0, 0, 1, 0, 1},
              {64, 64, 64, 64}},
          "nearest-rounded textures must retain their previous mip bytes");

    for (const auto& [width, height] : std::array{std::pair{5u, 4u}, std::pair{4u, 5u}}) {
        std::array<std::uint8_t, 5 * 4 * 4> odd{};
        odd[0] = 1;
        odd[2 * 4] = 2;
        odd[(width == 5 ? 4 : 4 * width) * 4] = 255;
        check(buildMipChain(width, height, odd, round_up) == Levels{
                  {0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
                  {1, 0, 0, 0}},
              "an odd dimension must preserve old rounding and footprint for that level only");
    }

    const std::array<std::uint8_t, 4 * 4> thin{
        0, 255, 1, 0, 1, 254, 0, 1, 254, 1, 255, 254, 255, 0, 254, 255,
    };
    const Levels thin_mips{{1, 255, 1, 1, 255, 1, 255, 255}, {128, 128, 128, 128}};
    check(buildMipChain(1, 4, thin, round_up) == thin_mips &&
          buildMipChain(4, 1, thin, round_up) == thin_mips,
          "one-dimensional mips must still duplicate the edge on the short axis");

    const auto weighted = MipRounding::AlphaWeighted;
    // The left block is a leaf edge against transparent black. On the right,
    // red and blue contribute in a 1:3 ratio, regardless of the hidden white.
    const std::array<std::uint8_t, 4 * 2 * 4> edge{
        0, 255, 0, 253,  0, 0, 0, 0,  255,   0,   0, 32,  0, 2, 255, 96,
        0,   0, 0,   0,  0, 0, 0, 0,  255, 255, 255,  0,  0, 0,   0,  0,
    };
    check(buildMipChain(4, 2, edge, weighted) == Levels{
              {0, 255, 0, 63, 64, 2, 191, 32}, {22, 170, 64, 48}},
          "weighted mips must keep leaf edges bright and use fractional opacity at every level");

    const std::array<std::uint8_t, 5 * 4> strip{
        1, 240, 64, 3,  2, 241, 61, 3,  255, 0, 0, 0,  0, 255, 255, 0,  255, 255, 255, 255,
    };
    const Levels weighted_strip{{2, 241, 63, 3, 0, 0, 0, 0}, {2, 241, 63, 2}};
    check(buildMipChain(5, 1, strip, weighted) == weighted_strip &&
          buildMipChain(1, 5, strip, weighted) == weighted_strip,
          "weighted mips must round ties up, clear invisible blocks and retain thin and odd footprints");
}

void headers(const Fixture& fixture) {
    const auto photo = "\xff\xd8\xff\xe1\0\x06\xff\xc0\xff\xd9"s +
        "\xff\xc0\0\x0b\x08\0\x07\0\x05\x01\x01\x11\0\xff\xda\0\x08\x01\x01\0\0\x3f\0\x34\xff\xd9"s;
    const auto info = fixture.inspect("sample.JPG", photo);
    check(info == json{{"format", "jpeg"}, {"width", 5}, {"height", 7}, {"components", 1},
                       {"pitch_bytes", 5}, {"inspection", "baseline header"}},
          "JPEG thumbnail overrode outer dimensions or grayscale pitch");
    fixture.reject("sample.jpg", photo.substr(0, photo.size() - 1), "end marker");
    fixture.reject("sample.jpg", "\xff\xd8\xff\xe1\0\x01"s, "segment length");
    const auto without_end = photo.substr(0, photo.size() - 2);
    check(fixture.inspect("stuffed.jpg", without_end + "\xff\0\xd9\xff\xd9"s) == info,
          "JPEG parser mistook stuffed entropy data for a marker");
    fixture.reject("stuffed.jpg", without_end + "\xff\0\xd9"s, "end marker");

    // One zero-coefficient block for each CMYK component. The only Huffman
    // code (0) denotes a zero DC difference or end-of-block in its table.
    const auto codes = "\x01"s + std::string(16, '\0');
    const auto tables = "\xff\xd8\xff\xdb\0\x43\0"s + std::string(64, '\x01') +
                        "\xff\xc4\0\x26\0"s + codes + "\x10"s + codes;
    const auto frame = "\0\x14\x08\0\x03\0\x05\x04" "C\x11\0M\x11\0Y\x11\0K\x11\0"s;
    const auto scan = "\xff\xda\0\x0e\x04" "C\0M\0Y\0K\0\0"s;
    const auto sequential = tables + "\xff\xc1"s + frame + scan + "\x3f\0\0\xff\xd9"s;
    check(fixture.inspect("cmyk.jpeg", sequential) ==
              json{{"format", "jpeg"}, {"width", 5}, {"height", 3}, {"components", 4},
                   {"pitch_bytes", 20}, {"inspection", "extended sequential header"}},
          "JPEG SOF1 CMYK description");
    auto progressive = tables + "\xff\xc2"s + frame + scan + "\0\0\x0f"s;
    for (char id : std::string_view("CMYK"))
        progressive += "\xff\xda\0\x08\x01"s + id + "\0\x01\x3f\0\x7f"s;
    check(fixture.inspect("progressive.jpg", progressive + "\xff\xd9"s) ==
              json{{"format", "jpeg"}, {"width", 5}, {"height", 3}, {"components", 4},
                   {"pitch_bytes", 20}, {"inspection", "progressive header"}},
          "JPEG SOF2 CMYK multiscan description");
    fixture.reject("progressive.jpg", progressive + "\xff\xfe\0\x04\xff\xd9"s, "end marker");
    auto invalid_frame = frame;
    invalid_frame[2] = 12;
    fixture.reject("precision.jpg", tables + "\xff\xc1"s + invalid_frame + scan + "\x3f\0\0\xff\xd9"s, "8-bit JPEG");
    invalid_frame = frame;
    invalid_frame[7] = 2;
    fixture.reject("components.jpg", tables + "\xff\xc1"s + invalid_frame + scan + "\x3f\0\0\xff\xd9"s,
                   "frame components");
    fixture.reject("lossless.jpg", tables + "\xff\xc3"s + frame + scan + "\x3f\0\0\xff\xd9"s, "unsupported JPEG marker");
    fixture.reject("arithmetic.jpg", tables + "\xff\xc9"s + frame + scan + "\x3f\0\0\xff\xd9"s,
                   "unsupported JPEG marker");

    auto pcm = "RIFF\x27\0\0\0WAVEfmt \x10\0\0\0\x01\0\x01\0\x11\x2b\0\0\x11\x2b\0\0\x01\0\x08\0"s +
               "data\x03\0\0\0\x80\x81\x82"s;
    check(fixture.inspect("wind.wav", pcm).at("frames") == 3, "Odd WAVE data truncated");
    pcm[32] = 2;
    fixture.reject("wind.wav", pcm, "sample layout");

    auto options = "\x02\0\0\0\x03\0\0\0\0\0\x80\x40\0\0\0\x3f\x01\0\0\0"s;
    check(fixture.inspect("Height_Map.OPT", options).at("strength") == 0.5, "Editor float order");
    fixture.reject("material_map.opt", options, "length");
    options += "\x0c\0\0\0"s;
    check(fixture.inspect("material_map.opt", options).at("material_index") == 12, "Missing material selection");
    options[16] = 3;
    fixture.reject("material_map.opt", options, "selection");
}

void sound(const Fixture& fixture) {
    const auto header = ".snd\0\0\0\x1d\0\0\0\x03\0\0\0\x01\0\0\x56\x22\0\0\0"s;
    const auto stereo = header + "\x02none\0\xff\x80\x7f\x00"s;
    const auto audio = fixture.inspect("tone.Au", stereo);
    check(audio.at("sample_rate") == 22050 && audio.at("frames") == 2 && audio.at("channels") == 2,
          "AU stereo framing");
    check(audio.at("declared_bytes") == 3 && audio.at("decoded_bytes") == 4 && audio.at("trailing_bytes") == 0 &&
          audio.at("pcm16_range") == json{-32124, 32124}, "AU inspection lost the physical final stereo pair");
    auto partial = stereo.substr(0, stereo.size() - 2);
    partial[11] = 1;
    const auto pair = fixture.inspect("tone.au", partial);
    check(pair.at("frames") == 1 && pair.at("pcm16_range") == json{0, 32124},
          "AU inspection dropped a physical pair with no complete declared playback frame");
    fixture.reject("tone.au", stereo.substr(0, stereo.size() - 1), "incomplete AU frame");
    fixture.reject("tone.au", stereo.substr(0, stereo.size() - 2), "sample size");
    const auto mono = fixture.inspect("tone.au", header + "\x01none\0\xff\x7e\xfe\x00"s);
    check(mono.at("frames") == 3 && mono.at("pcm16_range") == json{-8, 8} && mono.at("trailing_bytes") == 1,
          "AU decoded past the mono payload");
    auto bad = stereo;
    bad[15] = 3;
    fixture.reject("tone.au", bad, "mu-law");
}

std::string word(std::uint32_t value) {
    std::string bytes;
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<char>(value >> shift));
    return bytes;
}

std::string number(float value) { return word(std::bit_cast<std::uint32_t>(value)); }

void characters(const Fixture& fixture) {
    const auto end = "SIGN\0SIGN\0"s;
    const auto pose = number(1) + number(2) + number(3) + number(4) + number(5) + number(6);
    const auto keys = number(0) + pose + number(0.04f) + pose;
    const auto skeleton = "BONE\0"s + word(2) + number(0.03f) + "SIGN\0hips\0world\0"s + word(2) + word(1) + keys;
    const auto child = "SIGN\0knee\0hips\0"s + word(2) + word(0);
    const auto clip = fixture.inspect("turn.SKL", skeleton + child + keys + end);
    check(clip.at("root_count") == 1 && clip.at("bones").at(1).at("parent") == "hips" &&
          clip.at("bones").at(0).at("first_transform") == json{1, 2, 3, 4, 5, 6} &&
          clip.at("duration") < clip.at("last_key_time"), "SKL hierarchy or rounded end key");
    fixture.reject("turn.skl", skeleton + "SIGN\0knee\0lost\0"s + word(2) + word(0) + keys + end, "missing SKL parent");
    fixture.reject("turn.skl", skeleton + child + number(0) + pose + number(0) + pose + end, "key time");
    fixture.reject("turn.skl", skeleton + child + number(0) + pose + number(0.08f) + pose + end, "track times");
    fixture.reject("turn.skl", skeleton + child + number(0) + number(std::numeric_limits<float>::infinity()) +
                   keys.substr(8) + end, "non-finite");
    fixture.reject("turn.skl", skeleton + child + keys + "SIGN\0"s, "truncated");

    const auto skin = "SKIN\0"s + word(1) + word(2) + word(0) + "hips\0"s + word(1) + "knee\0SIGN\0leg\0"s + word(3);
    const auto position = number(1) + number(2) + number(3);
    const auto pair = word(0) + position + number(0.25f) + word(0) + word(1) + position + number(0.75f) + word(0);
    const auto part = fixture.inspect("leg.skn", skin + pair + word(1) + position + number(1) + word(1) + end);
    check(part.at("bones").at(1) == "knee" && part.at("parts").at(0).at("vertices") == 2 &&
          part.at("parts").at(0).at("influences") == 3, "SKN blended vertex counted twice");
    fixture.reject("leg.skn", skin + pair + word(2) + position + number(1) + word(1) + end, "bone reference");
    fixture.reject("leg.skn", skin + pair + word(0) + position + number(1) + word(2) + end, "vertex indices");
    fixture.reject("leg.skn", skin + pair + word(0) + position + number(0.5f) + word(1) + end, "sum to one");
    fixture.reject("leg.skn", "SKIN\0"s + word(1) + word(0xffffffffu), "SKN header");
}
} // namespace

int main() try {
    const Fixture fixture;
    textures(fixture);
    packed_and_grayscale_targas(fixture);
    texture_mips();
    surface_draw_order();
    gpu_pass_times();
    headers(fixture);
    sound(fixture);
    characters(fixture);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

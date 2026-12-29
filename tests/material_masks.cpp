#include "material_masks.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <stdlib.h>
#include <utility>

namespace {
using namespace boarder;

struct Scratch {
    fs::path root;
    Scratch() {
        auto name = (fs::temp_directory_path() / "boarder-masks-XXXXXX").string();
        if (!mkdtemp(name.data())) throw std::runtime_error("Cannot create material mask fixture");
        root = name;
    }
    ~Scratch() { std::error_code ignored; fs::remove_all(root, ignored); }
};

void expect(bool success, const char* message) {
    if (!success) throw std::logic_error(message);
}

void rejects(const auto& operation, std::string_view message) {
    try { operation(); }
    catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(message)) return;
        throw;
    }
    throw std::logic_error("Accepted invalid material mask: " + std::string(message));
}

void write(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(bytes.data(), bytes.size());
}

std::string tga_header(unsigned width, unsigned height, bool rle, unsigned channels) {
    std::string bytes(18, '\0');
    bytes[0] = 2;
    bytes[2] = rle ? 10 : 2;
    bytes[12] = static_cast<char>(width);
    bytes[13] = static_cast<char>(width >> 8);
    bytes[14] = static_cast<char>(height);
    bytes[15] = static_cast<char>(height >> 8);
    bytes[16] = static_cast<char>(channels * 8);
    bytes[17] = channels == 4 ? 0x28 : 0x20;
    bytes += "id";
    return bytes;
}

void pixel(std::string& bytes, unsigned value, unsigned channels) {
    bytes += static_cast<char>(value);
    bytes += '\x03';
    bytes += '\xEE';
    if (channels == 4) bytes += '\xD1';
}

void tga(const fs::path& path, unsigned width, unsigned height, const auto& value) {
    auto bytes = tga_header(width, height, false, 3);
    // The authored loader reverses storage rows despite the top-origin flag.
    for (unsigned row = height; row-- > 0;)
        for (unsigned col = 0; col < width; ++col) pixel(bytes, value(col, row), 3);
    write(path, bytes);
}

MaterialBlend sample(const MaterialTiles& tiles, unsigned x, unsigned z) {
    const unsigned tile = (z / 16) * (tiles.columns() / 16) + x / 16;
    return tiles.sample(tile * 256 + (z % 16) * 16 + x % 16);
}

unsigned weight(const MaterialTiles& tiles, unsigned x, unsigned z, unsigned id) {
    const auto blend = sample(tiles, x, z);
    return (blend.first == id ? blend.first_weight : 0) + (blend.second == id ? blend.second_weight : 0);
}

void exact_and_average() {
    Scratch scratch;
    tga(scratch.root / "Asymmetric.TGA", 32, 16, [](unsigned x, unsigned z) { return 31 + 3 * x + 5 * z; });
    const Installation game(scratch.root);
    const std::vector<std::string> masks{"", "asymmetric.tga"};
    const auto exact = import_material_masks(game, masks, 2, 1, nullptr, 32, 16);
    expect(weight(exact, 0, 0, 1) == 31 && weight(exact, 15, 15, 1) == 151 &&
           weight(exact, 16, 0, 1) == 79 && weight(exact, 31, 15, 1) == 199,
           "Exact mask did not use the stored blue channel, reversed rows, and correct tile offsets");

    // Equal X is enough to take the averaging branch, whose upper bound is inclusive.
    const auto averaged = import_material_masks(game, masks, 2, 2, nullptr, 32, 32);
    expect(weight(averaged, 0, 0, 1) == 32 && weight(averaged, 0, 1, 1) == 35 &&
           weight(averaged, 16, 16, 1) == 120 && weight(averaged, 31, 31, 1) == 199,
           "Mixed-axis mask did not take the clipped, truncating rectangle mean");
}

void interpolate() {
    Scratch scratch;
    tga(scratch.root / "small.tga", 2, 2, [](unsigned x, unsigned z) {
        return z ? (x ? 224 : 128) : (x ? 96 : 32);
    });
    tga(scratch.root / "one.tga", 1, 1, [](unsigned, unsigned) { return 77; });
    const Installation game(scratch.root);
    const auto fine = import_material_masks(game, {"", "small.tga"}, 2, 2, nullptr, 32, 32);
    expect(weight(fine, 4, 4, 1) == 74 && weight(fine, 16, 4, 1) == 128 && weight(fine, 31, 31, 1) == 224,
           "Bilinear mask sampling did not use full dimensions or clamp the last source sample");
    const auto single = import_material_masks(game, {"", "one.tga"}, 1, 1, nullptr, 16, 16);
    expect(weight(single, 0, 0, 1) == 77 && weight(single, 15, 15, 1) == 77,
           "Singleton mask axes did not retain their sole sample");
}

void rle() {
    Scratch scratch;
    auto bytes = tga_header(16, 16, true, 4);
    const auto run = [&](unsigned length, unsigned value) {
        bytes += static_cast<char>(0x80 | (length - 1));
        pixel(bytes, value, 4);
    };
    bytes += '\x0e';
    for (unsigned i = 0; i < 15; ++i) pixel(bytes, 33, 4);
    run(3, 90);
    run(128, 125);
    run(110, 125);
    write(scratch.root / "packets.tga", bytes);
    auto invalid = tga_header(1, 1, true, 4);
    invalid += static_cast<char>(0x81);
    pixel(invalid, 20, 4);
    write(scratch.root / "overflow.tga", invalid);
    const Installation game(scratch.root);
    const auto map = import_material_masks(game, {"", "packets.tga"}, 1, 1, nullptr);
    expect(weight(map, 14, 15, 1) == 33 && weight(map, 15, 15, 1) == 90 &&
           weight(map, 1, 14, 1) == 90 && weight(map, 2, 14, 1) == 125,
           "RGBA RLE packet did not span the reversed rows or advance by the full pixel stride");
    rejects([&] { import_material_masks(game, {"overflow.tga"}, 1, 1, nullptr); }, "overflow.tga");
    rejects([&] { import_material_masks(game, {"missing.tga"}, 1, 1, nullptr); }, "missing.tga");
}

MaterialTiles solid_two() {
    std::string packed(16, '\0');
    packed[0] = packed[4] = packed[8] = 1; // One tile, uniform pair.
    packed[12] = static_cast<char>(255);
    packed[14] = 2;
    return MaterialTiles::from_bytes(std::move(packed), 3);
}

void ordered_layers() {
    Scratch scratch;
    tga(scratch.root / "zero.tga", 16, 16, [](unsigned, unsigned) { return 0; });
    tga(scratch.root / "middle.tga", 16, 16, [](unsigned, unsigned) { return 64; });
    tga(scratch.root / "end.tga", 16, 16, [](unsigned, unsigned) { return 120; });
    const Installation game(scratch.root);
    const auto prior = solid_two();
    const std::vector<std::string> named{"zero.tga", "zero.tga", "end.tga"};
    const auto built = import_material_masks(game, named, 1, 1, nullptr);
    const auto retained = import_material_masks(game, named, 1, 1, &prior);
    expect(weight(built, 8, 8, 0) == 135 && weight(built, 8, 8, 2) == 120 &&
           weight(retained, 8, 8, 2) == 255 && weight(prior, 8, 8, 2) == 255,
           "A null first tile and a retained base did not behave differently on zero masks");

    const auto reset = import_material_masks(game, {"zero.tga", "middle.tga", "", "end.tga"}, 1, 1, &prior);
    expect(weight(reset, 8, 8, 0) == 135 && weight(reset, 8, 8, 3) == 120,
           "An interposed empty path did not discard prior paintings and reset to ID zero");
    const auto cleared = import_material_masks(game, {"zero.tga", "middle.tga", ""}, 1, 1, &prior);
    expect(weight(cleared, 8, 8, 0) == 255, "A trailing empty path did not reset the retained tiles");

    const auto overlap = import_material_masks(game, {"", "middle.tga", "end.tga"}, 1, 1, nullptr);
    expect(weight(overlap, 8, 8, 0) == 135 && weight(overlap, 8, 8, 1) == 0 && weight(overlap, 8, 8, 2) == 120,
           "Three-layer overlap did not keep the strongest pair and edited weight");
}

void seam() {
    Scratch scratch;
    tga(scratch.root / "seam.tga", 32, 16, [](unsigned x, unsigned) { return x < 16 ? 255 : 64; });
    const Installation game(scratch.root);
    const auto map = import_material_masks(game, {"", "seam.tga"}, 2, 1, nullptr);
    const auto left = sample(map, 15, 0), right = sample(map, 16, 0);
    expect(left.first == 1 && left.first_weight == 255 && right.first == 1 && right.first_weight == 64 &&
           right.second == 0 && right.second_weight == 191,
           "Import did not carry the newly painted left tile across the seam with both weights intact");
}
} // namespace

int main() try {
    exact_and_average();
    interpolate();
    rle();
    ordered_layers();
    seam();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

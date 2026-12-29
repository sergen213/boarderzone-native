#include "material_mips.hpp"

#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace boarder;
constexpr unsigned palette_size = 5;

void expect(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

std::string word(unsigned value) {
    std::string bytes;
    for (int shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(value >> shift);
    return bytes;
}

std::string uniform(unsigned first, unsigned second, unsigned a = 255, unsigned b = 0) {
    return word(1) + std::string{char(a), char(b), char(first), char(second)};
}

MaterialTiles grid(unsigned columns, unsigned rows, std::initializer_list<std::string_view> tiles) {
    std::string bytes = word(columns) + word(rows);
    for (auto tile : tiles) bytes += tile;
    return MaterialTiles::from_bytes(std::move(bytes), palette_size);
}

MaterialBlend sample(const MaterialTiles& level, unsigned x, unsigned y) {
    const auto tile = y / 16 * (level.columns() / 16) + x / 16;
    return level.sample(256 * tile + 16 * (y % 16) + x % 16);
}

unsigned weight(MaterialBlend blend, unsigned id) {
    return (blend.first == id ? blend.first_weight : 0) + (blend.second == id ? blend.second_weight : 0);
}

void odd_grids() {
    auto bytes = word(3) + word(5);
    const auto tile = uniform(1, 2, 120, 135);
    for (unsigned i = 0; i < 15; ++i) bytes += tile;
    const auto levels = build_material_mips(MaterialTiles::from_bytes(std::move(bytes), palette_size), palette_size);
    const std::array<unsigned, 3> stored_columns{32, 16, 16}, stored_rows{48, 32, 16};
    const std::array<unsigned, 3> logical_columns{24, 12, 6}, logical_rows{40, 20, 10};
    for (unsigned i = 0; i < levels.size(); ++i) {
        const auto& level = levels[i];
        expect(level.columns() == stored_columns[i] && level.rows() == stored_rows[i], "Wrong odd-sized mip storage");
        const auto edge = sample(level, logical_columns[i] - 1, logical_rows[i] - 1);
        expect(weight(edge, 1) == 120 && weight(edge, 2) == 135, "Reduction lost the last logical sample");
        expect(weight(sample(level, logical_columns[i], 0), 0) == 255 &&
               weight(sample(level, 0, logical_rows[i]), 0) == 255, "Odd edge repeated a tile instead of padding with material zero");
    }
}

void strongest_layers() {
    auto tile = word(3) + std::string(256, '\xff') + std::string(256, '\4');
    const auto set = [&](unsigned i, unsigned first, unsigned second, unsigned first_weight = 255) {
        tile[4 + i] = static_cast<char>(first_weight);
        tile[260 + i] = static_cast<char>(first | (second << 4));
    };
    set(0, 3, 0);
    set(1, 2, 0);
    set(16, 1, 0);
    set(17, 1, 0);
    set(2, 1, 0);
    set(3, 1, 0);
    set(18, 1, 3, 202);
    set(19, 2, 3, 178);
    const auto levels = build_material_mips(grid(1, 1, {tile}), palette_size);
    const auto tie = sample(levels[0], 0, 0);
    // ID 1's 510 displaces ID 3, so ID 2's 255 wins the second-place tie.
    expect(weight(tie, 1) == 170 && weight(tie, 2) == 85, "Second-place tie did not follow the in-place swap");
    const auto ratio = sample(levels[0], 1, 0);
    expect(weight(ratio, 1) == 203 && weight(ratio, 2) == 52, "Mip weights saturated, rounded or used an exact rational");
}

void compressed_previous_level() {
    const auto a = uniform(1, 0), b = uniform(2, 0);
    const auto levels = build_material_mips(grid(2, 2, {a, b, a, b}), palette_size);
    const auto packed = sample(levels[0], 0, 0);
    expect(weight(packed, 1) == 255 && weight(packed, 2) == 255, "Historical constant-pair bytes were changed");
    const auto coarse = sample(levels[1], 0, 0);
    expect(weight(coarse, 1) == 127 && weight(coarse, 2) == 128, "Next mip did not reduce the preceding packed bytes");
}

void first_row_reference() {
    auto pair = word(2) + std::string{"\1\2", 2} + std::string(256, '\x80');
    for (unsigned i : {0u, 1u, 16u, 17u}) pair[6 + i] = 0;
    const auto empty = word(0), solid = uniform(1, 0), mix = uniform(1, 2, 128, 127);
    const auto levels = build_material_mips(grid(4, 4, {pair, mix, empty, empty, mix, mix, empty, empty,
                                                         solid, solid, mix, mix, solid, solid, mix, mix}),
                                            palette_size);
    const auto shared = levels[0].tile(0);
    expect(shared[0] == 2 && shared[4] == 1 && shared[5] == 2 && shared[6] == 0,
           "Reference fixture lost its shared-pair zero");
    const auto diagonal = sample(levels[0], 16, 16);
    expect(diagonal.first == 2 && diagonal.first_weight == 127 && diagonal.second == 1,
           "Mip packing did not use the first-row reference's effective primary ID");
}

void no_weight() {
    const auto silent = uniform(1, 2, 0, 0);
    const auto levels = build_material_mips(grid(1, 1, {silent}), palette_size);
    for (const auto& level : levels) {
        const auto fill = sample(level, 0, 0);
        expect(weight(fill, 0) == 255 && fill.second_weight == 0, "An empty sum did not produce a finite material-zero fill");
    }
}
} // namespace

int main() try {
    odd_grids();
    strongest_layers();
    compressed_previous_level();
    first_row_reference();
    no_weight();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

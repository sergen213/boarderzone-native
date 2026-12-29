#include "material_tile.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void expect(bool condition, const char* message) {
    if (!condition) throw std::logic_error(message);
}

void expect_sample(MaterialBlend value, MaterialBlend expected, const char* message) {
    expect(value.first == expected.first && value.second == expected.second &&
           value.first_weight == expected.first_weight && value.second_weight == expected.second_weight, message);
}

void rejects(auto operation) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted malformed material tile");
}

constexpr MaterialBlend solid(unsigned id) { return {id, no_material_layer, 255, 0}; }

void check_uniform_tiles() {
    MaterialTile samples;
    samples.fill(solid(0));
    expect(pack_material_tile(samples, nullptr, 1) == std::string(4, '\0'), "Tag 0 has a payload");
    expect_sample(decode_material_tile(std::string(4, '\0')).back(), {0, 0, 255, 0}, "Empty tile sample");
    samples.fill({no_material_layer, no_material_layer, 0, 0});
    expect(pack_material_tile(samples, nullptr, 1) == std::string(4, '\0'), "No contributing weights is not empty");

    samples.fill(solid(3));
    const auto uniform = pack_material_tile(samples, nullptr, 4);
    expect(uniform == std::string("\1\0\0\0\xff\0\3\0", 8), "Nonzero solid is not tag 1");
    expect_sample(decode_material_tile(uniform).back(), {3, 0, 255, 0}, "Solid payload layout");

    MaterialTile left;
    left.fill({1, 2, 90, 165});
    left.front() = {2, 1, 95, 160};
    for (unsigned i = 0; i < samples.size(); ++i) samples[i] = solid(i % 2 + 1);
    expect(pack_material_tile(samples, nullptr, 3) == std::string("\1\0\0\0\xff\xff\1\2", 8),
           "A missing nonzero ID was incorrectly observed at zero weight");
    const auto tied = pack_material_tile(samples, &left, 3);
    expect(tied == std::string("\1\0\0\0\xff\xff\2\1", 8), "Uniform pair did not use left sample zero");
    expect_sample(decode_material_tile(tied).front(), {2, 1, 255, 255}, "Uniform weights were normalized");
}

void check_shared_tile() {
    MaterialTile samples, left;
    samples.fill(solid(1));
    samples.front() = {2, 1, 180, 75};
    samples.back() = solid(2);
    left.fill({1, 2, 90, 165});
    left.front() = {2, 1, 95, 160};
    std::string expected("\2\0\0\0\2\1", 6);
    expected.resize(262, '\0');
    expected[6] = static_cast<char>(180);
    expected.back() = static_cast<char>(255);
    const auto encoded = pack_material_tile(samples, &left, 3);
    expect(encoded == expected, "Shared pair IDs or row-major weight plane differ");
    const auto decoded = decode_material_tile(encoded);
    expect_sample(decoded.front(), {2, 1, 180, 75}, "Shared sample weight complement");
    expect_sample(decoded[1], {1, 2, 255, 0}, "Zero shared weight did not promote the second ID");
    expect_sample(decoded.back(), {2, 1, 255, 0}, "Last shared sample was not read");

    samples.fill(solid(2));
    samples.front() = solid(0);
    const auto physical_zero = pack_material_tile(samples, nullptr, 3);
    expect(physical_zero.starts_with(std::string_view("\2\0\0\0\0\2\xff\0", 8)),
           "The physical inactive zero slot must mark variation for palette ID zero");

    samples.fill(solid(1));
    samples.front() = solid(2);
    samples[1] = {1, 2, 255, 0};
    MaterialPlane counts;
    counts.fill(1);
    const auto dormant = pack_material_tile(samples, nullptr, 3, counts);
    expect(dormant.starts_with(std::string_view("\2\0\0\0\1\2\0\xff", 8)),
           "An inactive written ID was not observed at its stored weight zero");
}

void check_per_sample_tile() {
    MaterialTile samples, left;
    samples.fill(solid(3));
    samples[0] = {1, 2, 70, 185};
    samples[1] = {1, 3, 100, 155};
    samples[2] = {1, 4, 130, 125};
    samples[3] = {2, 4, 140, 115};
    samples[4] = solid(0);
    samples[5] = {3, 2, 150, 105};
    samples[16] = samples[32] = samples[0];
    samples[17] = {3, 2, 60, 195};
    samples.back() = {12, 15, 0, 101};
    left.fill({0, 0, 255, 0});
    left[15] = left[47] = {2, 1, 90, 165};
    left[31] = {0, 2, 255, 0};
    auto encoded = pack_material_tile(samples, &left, 16);
    expect(encoded.size() == 516 && encoded.starts_with(std::string_view("\3\0\0\0", 4)),
           "Three-plus ID tile is not tag 3");
    expect(static_cast<unsigned char>(encoded[4]) == 185 && static_cast<unsigned char>(encoded[260]) == 0x12,
           "Tag 3 does not store a weight plane followed by low-primary ID nibbles");
    const auto decoded = decode_material_tile(encoded);
    expect_sample(decoded[0], {2, 1, 185, 70}, "The right edge of the left tile did not set row zero order");
    expect_sample(decoded[1], {3, 1, 155, 100}, "The previous secondary ID did not break the pair tie");
    expect_sample(decoded[2], {4, 1, 125, 130}, "The secondary tie must retain its own reference");
    expect_sample(decoded[3], {2, 4, 140, 115}, "An unmatched pair was reordered");
    expect_sample(decoded[5], samples[5], "A zero primary did not disable alignment for the rest of the row");
    expect_sample(decoded[16], samples[16], "A zero primary in the left tile did not disable row alignment");
    expect_sample(decoded[17], samples[17], "Alignment restarted inside a disabled row");
    expect_sample(decoded[32], {2, 1, 185, 70}, "The next left-edge nonzero primary did not restart alignment");
    expect_sample(decoded.back(), {15, 12, 255, 0}, "Tag 3 writer did not swap IDs and promote a zero primary");
    encoded[4 + 255] = 0;
    expect_sample(decode_material_tile(encoded).back(), {15, 12, 0, 255}, "Tag 3 reader reordered authored zero");

    samples.fill(solid(4));
    samples[0] = {1, 2, 255, 0};
    samples[1] = {3, 1, 80, 175};
    MaterialPlane counts;
    counts.fill(1);
    counts[1] = 2;
    const auto counted = decode_material_tile(pack_material_tile(samples, &left, 5, counts));
    expect_sample(counted[1], {1, 3, 175, 80}, "Seam alignment treated a dormant slot as an active layer");
}

void check_invalid_tiles() {
    rejects([] { decode_material_tile(std::string(3, '\0')); });
    rejects([] { decode_material_tile(std::string("\4\0\0\0", 4)); });
    rejects([] { decode_material_tile(std::string("\0\1\0\0", 4)); });
    rejects([] { decode_material_tile(std::string("\2\0\0\0\1\2", 6)); });
    rejects([] { decode_material_tile(std::string(5, '\0')); });
    MaterialTile samples;
    samples.fill(solid(3));
    rejects([&] { pack_material_tile(samples, nullptr, 3); });
    rejects([&] { pack_material_tile(samples, nullptr, 17); });
}
} // namespace

int main() try {
    check_uniform_tiles();
    check_shared_tile();
    check_per_sample_tile();
    check_invalid_tiles();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

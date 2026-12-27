#include "installation.hpp"
#include "terrain_occlusion.hpp"

#include <bit>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-terrain-" + std::to_string(std::random_device{}()));

    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create terrain fixture");
    }

    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void binary(const fs::path& path, std::uint32_t width, std::uint32_t height,
            std::initializer_list<float> samples) {
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    const auto write_word = [&](std::uint32_t word) {
        for (unsigned shift = 0; shift < 32; shift += 8) output.put(static_cast<char>(word >> shift));
    };
    write_word(width);
    write_word(height);
    for (float sample : samples) write_word(std::bit_cast<std::uint32_t>(sample));
}

void tga(const fs::path& path, char side, std::initializer_list<int> bottom_first) {
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    const char header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, side, 0, side, 0, 24, 0};
    output.write(header, sizeof(header));
    for (int sample : bottom_first) {
        output.put(static_cast<char>(sample));
        output.put(0);
        output.put(0);
    }
}

void rle_tga(const fs::path& path, bool top_first, std::initializer_list<int> payload) {
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    const char header[18] = {2, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 3, 0, 24,
                             static_cast<char>(top_first ? 32 : 0)};
    output.write(header, sizeof(header));
    output.write("ID", 2);
    for (int byte : payload) output.put(static_cast<char>(byte));
}

void expect_rejected(const boarder::Installation& installation, std::string_view config,
                     std::string_view expected_error) {
    try {
        boarder::read_terrain(installation, config);
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(expected_error)) return;
        throw;
    }
    throw std::runtime_error("Accepted invalid terrain: " + std::string(expected_error));
}

void horizon_cases() {
    boarder::HeightField grid{5, 5, 1, std::vector<float>(25)};
    for (int z = 0; z < 5; ++z)
        for (int x = 0; x < 5; ++x) grid.heights[5 * z + x] = float(x - 2 * z);
    const boarder::TerrainOcclusion plane(grid);
    for (float z : {0.f, 1.f, 3.5f, 5.f})
        for (float x : {0.f, 1.f, 3.f, 4.5f, 5.f})
            if (plane.visibility(x, z) != 1) throw std::runtime_error("An open planar slope occludes its own sky");

    grid.heights.assign(25, -1);
    grid.heights[12] = 0;
    const boarder::TerrainOcclusion hollow(grid);
    if (std::abs(hollow.visibility(3, 3) - 19.f / 24) > 1e-6f)
        throw std::runtime_error("Depression ignored cardinal or diagonal horizons");
    grid.heights.assign(25, 0);
    grid.heights[12] = -1;
    if (boarder::TerrainOcclusion(grid).visibility(3, 3) != 1)
        throw std::runtime_error("Terrain peak was treated as a valley");
    grid.heights[12] = 0;
    grid.heights[14] = -2;
    if (std::abs(boarder::TerrainOcclusion(grid).visibility(3, 3) - 31.f / 32) > 1e-6f)
        throw std::runtime_error("A higher ridge behind an open neighboring sample was missed");
}

void binary_cases(const fs::path& root) {
    const auto delta = root / "Delta.bin";
    fs::create_directory(root / "Shared");
    std::ofstream(root / "Track.txt") << "// binary_map_file = \"wrong.bin\";\r\n"
        "binary_map_file = \"SHARED\\BASE.bin\"; // resolved from installation root\r\n"
        "binary_map_scale = 0.5; height_map_pixel_size = 4;\r\n"
        "height_map_delta_file = \"delta.BIN\"; height_map_delta_range = {100,-100,0};";
    binary(root / "Shared/base.bin", 3, 2, {8, 2, 0, -8, -2, 3});
    binary(delta, 3, 2, {1, -1, 0, 2, -5, 0.5f});
    const boarder::Installation installation(root);
    const auto base = boarder::read_terrain_base(installation, "track.txt");
    if (base.spacing != 4 || base.heights != std::vector<float>{4, 1, 0, -4, -1, 1.5f})
        throw std::runtime_error("Editor base must include binary scale but not spacing or delta");
    const auto field = boarder::read_terrain(installation, "track.txt");
    if (field.columns != 3 || field.rows != 2 || field.spacing != 4 ||
        field.heights != std::vector<float>{12, 8, 0, -24, 16, 4})
        throw std::runtime_error("Incorrect binary terrain scale, delta or order");

    binary(delta, 2, 3, {1, 2, 3, 4, 5, 6});
    expect_rejected(installation, "track.txt", "dimensions differ");
    binary(delta, 3, 2, {1, 2, 3, 4, 5});
    expect_rejected(installation, "track.txt", "size does not match");
    binary(delta, 3, 2, {1, 2, 3, 4, 5, std::numeric_limits<float>::quiet_NaN()});
    expect_rejected(installation, "track.txt", "non-finite");
    binary(delta, 0x80000000u, 0x80000000u, {});
    expect_rejected(installation, "track.txt", "oversized");

    std::ofstream(root / "Track.txt") << R"(
        binary_map_file = "shared/base.bin"; binary_map_scale = 0.5;
        height_map_pixel_size = 4; height_map_delta_file = "";
    )";
    if (boarder::read_terrain(installation, "track.txt").heights != std::vector<float>{16, 4, 0, -16, -4, 6})
        throw std::runtime_error("Empty displacement filename must skip subtraction but retain spacing");
}

void map_defaults(const fs::path& root) {
    const auto config = root / "Defaults.txt";
    constexpr auto binary_config = R"(binary_map_file = "grid.bin"; height_map_delta_file = "";)";
    std::ofstream(config) << binary_config;
    binary(root / "grid.bin", 2, 1, {3, -2});
    tga(root / "coarse.tga", 2, {0, 255, 128, 0});
    tga(root / "fine.tga", 2, {255, 0, 64, 32});
    const boarder::Installation game(root);
    const auto grid = boarder::read_terrain(game, "defaults.txt");
    if (grid.spacing != 4 || grid.heights != std::vector<float>{12, -8})
        throw std::runtime_error("Omitted spacing and binary scale changed control heights");
    std::ofstream(config) << binary_config << "height_map_pixel_size = 0;";
    expect_rejected(game, "defaults.txt", "must be positive");
    std::ofstream(config) << binary_config << "binary_map_scale = nan;";
    expect_rejected(game, "defaults.txt", "invalid number in binary_map_scale");

    constexpr auto images = R"(binary_map_file = ""; profile_map_file = "coarse.tga";
                               height_map_file = "fine.tga"; height_map_delta_file = "";)";
    std::ofstream(config) << images;
    const auto implicit = boarder::read_terrain(game, "defaults.txt");
    std::ofstream(config) << images << "profile_map_range = {0,-500,0}; height_map_range = {0,-50,0};";
    if (implicit.heights != boarder::read_terrain(game, "defaults.txt").heights)
        throw std::runtime_error("Omitted image ranges changed the profile or detail contribution");
    std::ofstream(config) << images << "profile_map_range = {0,-500};";
    expect_rejected(game, "defaults.txt", "expected three values");
    std::ofstream(config) << images << "height_map_range = {0,-50,nan};";
    expect_rejected(game, "defaults.txt", "invalid number in height_map_range");
}

void image_cases(const fs::path& root) {
    std::ofstream(root / "Images.txt") << R"(
        binary_map_file = "";
        height_map_pixel_size = 2;
        profile_map_file = "profile.tga";
        profile_map_range = {10, -245, 0};
        height_map_file = "detail.tga";
        height_map_range = {5, -250, 0};
        height_map_delta_file = "offset.bin";
    )";
    tga(root / "profile.tga", 2, {60, 126, 0, 30});
    tga(root / "detail.tga", 3, {0, 0, 9, 0, 0, 0, 1, 0, 0});
    binary(root / "offset.bin", 3, 3, {0, 0, 0, 0, 0.25f, 0, 0, 0, 0});
    const boarder::Installation installation(root);
    const auto field = boarder::read_terrain(installation, "images.txt");
    const float expected[] = {28, -10, -30, -50, -122.5f, -158, -90, -178, -240};
    if (field.columns != 3 || field.rows != 3 || field.heights.size() != std::size(expected))
        throw std::runtime_error("Expected terrain at detail resolution");
    for (std::size_t i = 0; i < field.heights.size(); ++i) {
        if (std::abs(field.heights[i] - expected[i]) > 0.0001f)
            throw std::runtime_error("Incorrect TGA blend at index " + std::to_string(i));
    }
    // At the center, 3 * float(1/3) retains a 2^-25 fraction along X
    // but rounds to 1 along Y. The last column and row isolate those taps.
    tga(root / "profile.tga", 3, {255, 255, 255, 0, 0, 255, 0, 0, 255});
    tga(root / "detail.tga", 3, {0, 0, 0, 0, 0, 0, 123, 0, 0});
    const auto precise = boarder::read_terrain(installation, "images.txt");
    if (precise.heights[0] != -216.f || precise.heights[3] != 30.f ||
        precise.heights[4] != 29.4999847412109375f)
        throw std::runtime_error("Profile coordinate or detail range rounded at the wrong stage");

    // Both literal and repeat packets straddle row boundaries. Non-blue bytes
    // differ deliberately; a top-first detail map uses the same sampling order.
    rle_tga(root / "profile.tga", false, {0x88, 0, 33, 44});
    rle_tga(root / "detail.tga", true, {3, 1, 20, 30, 2, 20, 30, 3, 20, 30, 4, 20, 30,
                                        0x83, 5, 20, 30, 0, 6, 20, 30});
    const auto controls = boarder::read_terrain_base(installation, "images.txt");
    if (controls.heights != std::vector<float>{14, 13, 12, 11, 10, 10, 10, 10, 9})
        throw std::runtime_error("Incorrect RLE packet continuation or terrain channel");
    rle_tga(root / "detail.tga", false, {0, 6, 20, 30, 0x83, 5, 20, 30,
                                         3, 4, 20, 30, 1, 20, 30, 2, 20, 30, 3, 20, 30});
    const auto flipped = boarder::read_terrain(installation, "images.txt");
    if (flipped.heights != std::vector<float>{28, 26, 24, 20, 19.5f, 22, 18, 20, 20})
        throw std::runtime_error("Incorrect bottom-first RLE row order or displacement");
    rle_tga(root / "detail.tga", false, {0x87, 5, 0, 0, 0x81, 1, 0, 0});
    expect_rejected(installation, "images.txt", "exceeds image dimensions");
    rle_tga(root / "detail.tga", false, {0x87, 5, 0, 0, 0x80, 1, 0});
    expect_rejected(installation, "images.txt", "short read");
    rle_tga(root / "detail.tga", false, {0x86, 5, 0, 0, 1, 1, 0, 0});
    expect_rejected(installation, "images.txt", "short read");

    tga(root / "detail.tga", 3, {0, 0, 0, 0, 0, 0, 0, 0, 0});
    tga(root / "profile.tga", 2, {60, 126, 0});
    expect_rejected(installation, "images.txt", "truncated");
}
} // namespace

int main() try {
    const Fixture fixture;
    horizon_cases();
    binary_cases(fixture.root);
    image_cases(fixture.root);
    map_defaults(fixture.root);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

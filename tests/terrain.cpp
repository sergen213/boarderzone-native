#include "ground_row.hpp"
#include "installation.hpp"
#include "terrain_occlusion.hpp"

#include <array>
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

void expect_ground_sample(const boarder::GroundSample& actual, double height,
                          double dx, double dz, std::string_view label) {
    // Use the geometric normal, not the original HTL inverse-root approximation.
    const double length = std::sqrt(1 + dx * dx + dz * dz);
    constexpr double normal_tolerance = 2e-4;
    if (!(std::abs(actual.height - height) <= 2e-5 + 2e-6 * std::abs(height) &&
          std::abs(actual.normal.x - dx / length) <= normal_tolerance &&
          std::abs(actual.normal.y + 1 / length) <= normal_tolerance &&
          std::abs(actual.normal.z - dz / length) <= normal_tolerance))
        throw std::runtime_error("Wrong visible terrain sample: " + std::string(label));
}

void expect_untouched(const boarder::GroundSample& actual, std::string_view label) {
    if (actual.height != -999 || actual.normal != glm::vec3{8, 9, 10})
        throw std::runtime_error("Visible terrain overwrote " + std::string(label));
}

void ground_row_cases() {
    constexpr int spacing = 32;
    constexpr std::array profile{0, 6, -2, 18, -10, 12, 7, 2, 9, 0};
    boarder::HeightField grid{profile.size(), 6, spacing, {}};
    for (unsigned z = 0; z < grid.rows; ++z)
        for (int h : profile) grid.heights.push_back(float(h + 2 * int(z)) * spacing);

    using boarder::GroundSample;
    using boarder::sample_ground_row;
    constexpr int origin = 2 * spacing;
    constexpr int z = 3 * spacing;
    constexpr int between_z = z + spacing / 2;
    const auto expect = [&](const GroundSample& sample, double cell_height, double dx,
                            std::string_view label) {
        expect_ground_sample(sample, cell_height * spacing, dx, 2, label);
    };

    // 100c98a0 fixes the Z phase even at between_z: this ramp adds 4 control
    // units, not the 5 added by the fractional kernels at the same Z.
    std::array<GroundSample, 3> integer{};
    sample_ground_row(grid, origin, spacing, between_z, integer);
    expect(integer[0], 11. / 3 + 4, -1, "integer origin");
    expect(integer[1], 8. / 3 + 4, 6, "one control forward");
    expect(integer[2], 10 + 4, -4, "two controls forward");
    std::array<GroundSample, 2> double_stride{};
    sample_ground_row(grid, origin, 2 * spacing, between_z, double_stride);
    expect(double_stride[0], 11. / 3 + 4, -1, "double stride origin");
    expect(double_stride[1], 10 + 4, -4, "double stride advance");

    // 100c9b25 in 100c99d0 blends the third tap twice in the half-height
    // (15/8 for this profile, rather than the symmetric spline's 55/24).
    // 100c9c55 starts the odd tail at the next aligned control.
    std::array<GroundSample, 3> half{};
    sample_ground_row(grid, origin, spacing / 2, between_z, half);
    expect(half[0], 11. / 3 + 5, -1, "half stride origin");
    expect(half[1], 15. / 8 + 5, -11. / 4, "asymmetric half");
    expect(half[2], 8. / 3 + 5, 6, "odd half tail");

    // 100c9d80 emits 0, 1/4, 1/2, 3/4 for a full group, while 100ca2a1,
    // 100ca40c and 100ca53d start remainders at 1/4 on the next control.
    constexpr std::array quarter_heights{11. / 3, 593. / 192, 15. / 8, 371. / 192};
    constexpr std::array quarter_slopes{-1., -51. / 16, -11. / 4, 5. / 16};
    constexpr std::array tail_heights{155. / 32, 49. / 6, 931. / 96};
    constexpr std::array tail_slopes{85. / 8, 21. / 2, 45. / 8};
    const GroundSample untouched{-999, {8, 9, 10}};
    std::array<GroundSample, 8> quarter;
    for (std::size_t tail = 1; tail <= tail_heights.size(); ++tail) {
        quarter.fill(untouched);
        sample_ground_row(grid, origin, spacing / 4, between_z,
                          std::span{quarter}.first(4 + tail));
        for (std::size_t i = 0; i < quarter_heights.size(); ++i)
            expect(quarter[i], quarter_heights[i] + 5, quarter_slopes[i], "full quarter group");
        for (std::size_t i = 0; i < tail; ++i)
            expect(quarter[4 + i], tail_heights[i] + 5, tail_slopes[i], "quarter remainder");
        expect_untouched(quarter[4 + tail], "the end of a short quarter span");
    }

    // Cache fills and right extensions (100adbb0 and 100add00) can sample
    // overlapping complete groups from adjacent aligned origins.
    sample_ground_row(grid, origin, spacing / 4, between_z, quarter);
    std::array<GroundSample, 4> adjacent{};
    sample_ground_row(grid, origin + spacing, spacing / 4, between_z, adjacent);
    expect(adjacent.front(), 8. / 3 + 5, 6, "adjacent aligned start");
    for (std::size_t i = 0; i < adjacent.size(); ++i) {
        const auto& a = adjacent[i];
        const auto& b = quarter[4 + i];
        if (!(std::abs(a.height - b.height) < 2e-5 &&
              std::abs(a.normal.x - b.normal.x) < 2e-5 &&
              std::abs(a.normal.y - b.normal.y) < 2e-5 &&
              std::abs(a.normal.z - b.normal.z) < 2e-5))
            throw std::runtime_error("Overlapping visible terrain row slices disagree");
    }

    // 100c94c7 and 100c9803 call the scalar spline (100ca9f0) at the row edges.
    // The profile has matching end taps so the left edge exercises in-bounds
    // interpolation without depending on how negative tap indices are handled.
    std::array<GroundSample, 3> edge{};
    sample_ground_row(grid, spacing, spacing, z, edge);
    expect(edge[0], 1 + 4, 3, "left scalar probe");
    expect(edge[1], 11. / 3 + 4, -1, "interior after left probe");
    expect(edge[2], 8. / 3 + 4, 6, "left prefix advances once");
    sample_ground_row(grid, 6 * spacing, spacing, z, edge);
    expect(edge[0], 7.5 + 4, 8.5, "interior before right probes");
    expect(edge[1], 7 + 4, -5, "first right scalar probe");
    expect(edge[2], 4 + 4, 1, "second right scalar probe");

    edge.fill(untouched);
    const auto middle = std::span{edge}.subspan(1, 1);
    sample_ground_row(grid, spacing, spacing / 4, between_z, middle.first(0));
    expect_untouched(edge[1], "an empty output span");
    sample_ground_row(grid, spacing, spacing / 4, between_z, middle);
    expect(edge[1], 1 + 5, 3, "one-slot left scalar prefix");
    expect_untouched(edge[0], "the sample before a one-slot span");
    expect_untouched(edge[2], "the sample after a one-slot span");
    // At 100c9689 the negative interior count places this all-scalar tail
    // at the end of the requested run, one stride past its starting X.
    sample_ground_row(grid, 8 * spacing, spacing, z, middle);
    expect(edge[1], 38. / 6 + 4, -1, "right scalar-only span");

    // 100c9748 skips two unsupported 3/4-stride slots, but the remaining
    // right probe still uses the scalar cubic at X = 6.5 cells.
    edge.fill(untouched);
    sample_ground_row(grid, 5 * spacing, 3 * spacing / 4, between_z, edge);
    expect_untouched(edge[0], "the first unsupported interior slot");
    expect_untouched(edge[1], "the second unsupported interior slot");
    expect(edge[2], 143. / 16 + 5, -13. / 8, "scalar tail after unsupported interior");

    // 100ada80 / 100adb2d starts the second block at the same world origin.
    // A wide ramp distinguishes that restart from both clamping and a
    // course-wide repeat of X on separate calls.
    boarder::HeightField wide{272, 6, spacing, {}};
    for (unsigned row = 0; row < wide.rows; ++row)
        for (unsigned col = 0; col < wide.columns; ++col)
            wide.heights.push_back(float((col + 2 * row) * spacing));
    std::array<GroundSample, 257> batch{};
    sample_ground_row(wide, origin, spacing, z, batch);
    expect(batch[0], 5, 1, "batch origin");
    expect(batch[255], 260, 1, "end of the first batch");
    expect(batch[256], 5, 1, "repeated batch origin");
    sample_ground_row(wide, origin + 256 * spacing, spacing, z, middle);
    expect(edge[1], 261, 1, "independent origin beyond the first batch");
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
    ground_row_cases();
    binary_cases(fixture.root);
    image_cases(fixture.root);
    map_defaults(fixture.root);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

#include "new_downhill.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <utility>

namespace boarder {
namespace {
constexpr std::string_view base_file = "height_base.bin";
constexpr std::string_view delta_file = "height_delta.bin";
constexpr std::string_view map_file = "material_map.bin";
constexpr std::string_view palette_file = "land_materials.txt";
// One material sample per world unit, independent of the spline spacing.
constexpr int tile_size = 16;

void append_word(std::string& out, std::uint32_t value) {
    if constexpr (std::endian::native == std::endian::big) value = std::byteswap(value);
    out.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

std::string grid(int columns, int rows) {
    std::string out;
    append_word(out, columns);
    append_word(out, rows);
    return out;
}

std::string base_controls(const DownhillDesign& design, int columns, int rows, int spacing) {
    constexpr int planar_half_width = 48 + 2 * DownhillDesign::spacing;
    std::array<float, DownhillDesign::columns * DownhillDesign::spacing> bank;
    for (int column = 0; column < columns; ++column) {
        // The collision spline is centered one control behind world/spacing.
        // The planar controls include its support on both sides of the run.
        const int x = (column + 1) * spacing;
        const int beyond = std::max(0, std::abs(x - DownhillDesign::center) - planar_half_width);
        bank[column] = 0.0015f * beyond * beyond;
    }
    auto out = grid(columns, rows);
    out.reserve(out.size() + columns * rows * sizeof(float));
    for (int row = 0; row < rows; ++row) {
        const float z = static_cast<float>((row + 1) * spacing);
        for (int column = 0; column < columns; ++column) {
            const float x = static_cast<float>((column + 1) * spacing);
            const float y = design.height(x, z) - bank[column];
            append_word(out, std::bit_cast<std::uint32_t>(y / spacing));
        }
    }
    return out;
}

std::string material_palette() {
    std::string out;
    for (const std::string_view stem : {"snow00", "rock00", "ice00", "powder00", "asphalt00"}) {
        out += "Material_Entry {\n"
               "    Config_Entry {\n"
               "        material_file = \"data/levels/material_configs/";
        out += stem;
        out += "_material.txt\";\n"
               "        blend_map = \"\";\n"
               "        textures = 1;\n"
               "    };\n"
               "    Texture_Entry {\n"
               "        blend_coefficient = 1;\n"
               "        texture_file = \"data/general/ground_textures/";
        out += stem;
        out += ".tga\";\n"
               "    };\n"
               "};\n";
    }
    return out;
}
} // namespace

void add_downhill_terrain(DownhillFiles& files, const DownhillDesign& design, std::string_view directory) {
    // Four spline taps at downhill spacing would round the entire pipe lip
    // away. Keep the same world bounds and paint density on the finer grid.
    const int spacing = design.mode == CourseMode::Halfpipe ? 1 : DownhillDesign::spacing;
    const int refinement = DownhillDesign::spacing / spacing;
    const int columns = DownhillDesign::columns * refinement;
    const int rows = design.rows() * refinement;
    const int material_scale = spacing;
    auto delta = grid(columns, rows);
    delta.append(columns * rows * sizeof(float), '\0');
    const int tile_columns = columns * material_scale / tile_size;
    const int tile_rows = rows * material_scale / tile_size;
    auto map = grid(tile_columns, tile_rows);
    // Each tag-zero tile is solid palette entry zero (Snow). The base map
    // serves every LOD so later Material Brush edits never leave stale mips.
    map.append(tile_columns * tile_rows * sizeof(std::uint32_t), '\0');
    files.push_back({std::string(base_file), base_controls(design, columns, rows, spacing)});
    files.push_back({std::string(delta_file), std::move(delta)});
    files.push_back({std::string(map_file), std::move(map)});
    files.push_back({std::string(palette_file), material_palette()});

    std::string config;
    const auto path = [&](std::string_view key, std::string_view leaf) {
        config += key;
        config += " = \"";
        config += directory;
        config += leaf;
        config += "\";\n";
    };
    path("binary_map_file", base_file);
    path("height_map_delta_file", delta_file);
    path("material_binary_map", map_file);
    path("materials_file", palette_file);
    const auto scale = std::to_string(material_scale);
    config += "height_map_pixel_size = " + std::to_string(spacing) + ";\n";
    config += "binary_map_scale = 1;\nmaterial_map_scale = {" + scale + ',' + scale + ",0};\n";
    files.push_back({"resource_config.txt", std::move(config)});
}
} // namespace boarder

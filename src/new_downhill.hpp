#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace boarder {
// Downhill distances are horizontal world units. The original Y axis points down.
struct DownhillDesign {
    int length = 640;
    int grade = 35; // vertical units per hundred horizontal units
    static constexpr int columns = 128, spacing = 4, center = 256, grid = 112, start = 120;

    int finish() const { return start + length; }
    // Include the runout and round up to complete 32-row terrain blocks.
    int rows() const { return ((finish() + 256 + 127) / 128) * 32; }
    float height(float z) const { return (z - start) * static_cast<float>(grade) / 100.f; }
};

struct DownhillFile {
    std::string leaf, contents;
};
using DownhillFiles = std::vector<DownhillFile>;

// File names are relative to the new course. Paths embedded inside resources
// instead start at the game root, using directory including its trailing slash.
DownhillFiles make_downhill(const DownhillDesign& design, std::string_view directory);
void add_downhill_terrain(DownhillFiles& files, const DownhillDesign& design, std::string_view directory);
void add_downhill_scene(DownhillFiles& files, const DownhillDesign& design);
void add_downhill_routes(DownhillFiles& files, const DownhillDesign& design);
void add_downhill_weather(DownhillFiles& files, const DownhillDesign& design, std::string_view directory);
} // namespace boarder

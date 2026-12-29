#pragma once

#include "installation.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace boarder {
// Downhill distances are horizontal world units. The original Y axis points down.
struct DownhillDesign {
    int length = 640;
    int grade = 35; // vertical units per hundred horizontal units
    CourseMode mode = CourseMode::Downhill;
    static constexpr int columns = 128, spacing = 4, center = 256, grid = 112, start = 120;
    static constexpr int pipe_half_width = 12, ramp_lip = start + 112;
    static constexpr int pipe_lead_in = 28, pipe_runout = 48;
    static constexpr int trick_length = 384, trick_grade = 30;

    int finish() const { return start + length; }
    // Include the runout and round up to complete 32-row terrain blocks.
    int rows() const { return ((finish() + 256 + 127) / 128) * 32; }
    float height(float z) const { return (z - start) * static_cast<float>(grade) / 100.f; }
    float height(float x, float z) const;
};

float big_air_rise(const DownhillDesign& design, float x, float z);
float halfpipe_rise(const DownhillDesign& design, float x, float z);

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
void add_downhill_judge(DownhillFiles& files, const DownhillDesign& design);
void add_downhill_weather(DownhillFiles& files, const DownhillDesign& design, std::string_view directory);
} // namespace boarder

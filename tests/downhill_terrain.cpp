#include "material_brush.hpp"
#include "new_downhill.hpp"
#include "ride_audio.hpp"
#include "ride_surface.hpp"
#include "terrain_brush.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

struct Scratch {
    fs::path path;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "boarder-downhill-terrain-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create downhill terrain fixture");
        path = pattern;
    }
    ~Scratch() { std::error_code ignored; fs::remove_all(path, ignored); }
};

void write(const fs::path& file, std::string_view bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream output(file, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << bytes;
}

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void near(double value, double target, const char* message) {
    expect(std::abs(value - target) < 0.001, message);
}

void write_shared_resources(const fs::path& game) {
    write(game / "data/characters/plrsndcnf.txt", "a=0.25;\n");
    const auto configs = game / "data/levels/material_configs";
    for (const std::string stem : {"snow00", "rock00", "ice00", "powder00", "asphalt00"}) {
        const std::string filename = stem + "_material.txt";
        std::string settings = "material_name=\"" + stem + "\";\n";
        settings += "sound_riding=\"data/snd/" + stem + ".au\";\n";
        if (stem == "snow00") settings += "friction_factor=0.75; snow_depth=0.5;\n";
        if (stem == "ice00") settings += "friction_factor=0.25; snow_depth=0;\n";
        write(configs / filename, settings);
    }
}

void exercise(const fs::path& game, const fs::path& project, std::string_view level,
              const DownhillDesign& design, bool edit) {
    const auto directory = "data/levels/" + std::string(level) + "/tracks/easy/";
    const auto config = directory + "resource_config.txt";
    DownhillFiles files;
    add_downhill_terrain(files, design, directory);
    for (const auto& file : files) write(project / directory / file.leaf, file.contents);
    write(project / directory / "object_data.txt", "Start_Point {loc={256,0,120};};\n");
    write(project / directory / "day/level_data.txt", "Light_Class {ambient_intensity=0.5;};\n");
    const CourseProject course(game, config, project);
    const auto installation = course.current_installation();
    const RideSurface surface(installation, config);
    const RideAudioBank audio(installation, config);
    const auto& grid = surface.terrain();
    const auto center = DownhillDesign::center;
    expect(grid.columns * grid.spacing >= center * 2 && grid.rows * grid.spacing >= design.finish() + 256,
           "Terrain does not cover the course and its runout");
    for (float z : {float(DownhillDesign::grid), float(DownhillDesign::start), design.finish() - 0.625f,
                    design.finish() + 64.375f}) {
        for (float x : {center - 48.f, center + 0.25f, center + 48.f}) {
            const auto sample = surface.sample(x, z);
            near(sample.height, design.height(z), "Collision spline moved off the designed planar slope");
            expect(sample.tile.first == 0 && sample.tile.first_weight == 255,
                   "The riding corridor is not entirely snow");
        }
        const auto left = surface.sample(center - 96, z).height;
        const auto right = surface.sample(center + 96, z).height;
        near(left, right, "Banks are not symmetric in world coordinates");
        expect(left < design.height(z) - 1, "Bank does not rise beyond the planar corridor");
    }
    constexpr int z = DownhillDesign::start + 80;
    const auto snow = surface.sample(center, z);
    near(snow.blended.friction_factor, 0.75, "The riding corridor bypassed snow physics");
    expect(audio.materials.at(snow.tile.first).cues.value().riding.file == "data/snd/snow00.au",
           "The snow tile selects the wrong material audio");
    if (!edit) return;

    TerrainBrush sculpt(course);
    const int x_control = center / DownhillDesign::spacing - 1;
    const int z_control = z / DownhillDesign::spacing - 1;
    sculpt.begin(x_control, z_control, TerrainTool::raise, 1, 6);
    sculpt.end();
    sculpt.save();

    MaterialBrush paint(course);
    const auto& palette = paint.materials();
    expect(palette == std::vector<std::string>{"snow00", "rock00", "ice00", "powder00", "asphalt00"},
           "The editable palette cannot select the supported surface materials");
    paint.begin(snow.column, snow.row, 2, 1);
    paint.end();
    paint.save();

    const RideSurface reopened(course.current_installation(), config);
    const auto ice = reopened.sample(center, z);
    near(ice.height, snow.height - 6 * 4.0 / 9, "The saved height delta did not change collision");
    near(ice.blended.friction_factor, 0.25, "The saved ice edit did not change collision material");
    expect(ice.tile.first_weight == 255 &&
               audio.materials.at(ice.tile.first).cues.value().riding.file == "data/snd/ice00.au",
           "The saved ice edit did not switch the riding cue");
    near(reopened.sample(center + 16, z).blended.friction_factor, 0.75, "Painting ice changed nearby snow");
}
} // namespace

int main() try {
    const Scratch scratch;
    const auto game = scratch.path / "game";
    write_shared_resources(game);
    exercise(game, scratch.path / "short", "test_short", {.length = 384, .grade = 25}, true);
    exercise(game, scratch.path / "long", "test_long", {.length = 1024, .grade = 45}, false);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

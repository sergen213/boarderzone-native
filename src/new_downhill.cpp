#include "new_downhill.hpp"

#include <stdexcept>

namespace boarder {
float DownhillDesign::height(float x, float z) const {
    const float base = height(z);
    if (mode == CourseMode::BigAir) return base - big_air_rise(*this, x, z);
    if (mode == CourseMode::Halfpipe) return base - halfpipe_rise(*this, x, z);
    return base;
}

DownhillFiles make_downhill(const DownhillDesign& design, std::string_view directory) {
    const bool race = design.mode == CourseMode::Downhill;
    if (race) {
        if (design.length != 384 && design.length != 640 && design.length != 1024)
            throw std::invalid_argument("Choose a run length of 384, 640 or 1024 units");
        if (design.grade < 25 || design.grade > 45)
            throw std::invalid_argument("Choose a grade between 25% and 45%");
    } else {
        if (design.mode != CourseMode::BigAir && design.mode != CourseMode::Halfpipe)
            throw std::invalid_argument("Choose Downhill, Big Air or Halfpipe");
        if (design.length != design.trick_length || design.grade != design.trick_grade)
            throw std::invalid_argument("Trick venues need a 384-unit run at a 30% grade");
    }

    DownhillFiles files;
    add_downhill_scene(files, design);
    if (race) {
        add_downhill_routes(files, design);
        add_downhill_weather(files, design, directory);
    } else {
        // Trick events keep objects, judging and weather below the terrain root.
        add_downhill_judge(files, design);
        add_downhill_weather(files, design, std::string(directory) + "easy/");
        for (auto& file : files) file.leaf.insert(0, "easy/");
    }
    // Terrain emits the discoverable Resource_Config.txt last.
    add_downhill_terrain(files, design, directory);
    return files;
}
} // namespace boarder

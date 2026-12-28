#include "new_downhill.hpp"

#include <stdexcept>

namespace boarder {
DownhillFiles make_downhill(const DownhillDesign& design, std::string_view directory) {
    if (design.length != 384 && design.length != 640 && design.length != 1024)
        throw std::invalid_argument("Choose a run length of 384, 640 or 1024 units");
    if (design.grade < 25 || design.grade > 45)
        throw std::invalid_argument("Choose a grade between 25% and 45%");

    DownhillFiles files;
    add_downhill_scene(files, design);
    add_downhill_routes(files, design);
    add_downhill_weather(files, design, directory);
    // Terrain emits the discoverable Resource_Config.txt last.
    add_downhill_terrain(files, design, directory);
    return files;
}
} // namespace boarder

#include "config.hpp"
#include "detail_arguments.hpp"
#include "installation.hpp"
#include "scenery_detail.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(std::string_view text, const OriginalGraphics& expected) {
    if (parse_detail_argument(text) != expected || detail_argument(expected) != text)
        throw std::runtime_error("Incorrect graphics detail encoding: " + std::string(text));
}

void reject(std::string_view text) {
    try {
        parse_detail_argument(text);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted invalid graphics detail: " + std::string(text));
}

void presets() {
    OriginalGraphics graphics;
    check("installed", graphics);
    graphics.preset = GameDetail::low;
    check("low", graphics);
    graphics.preset = GameDetail::standard;
    check("standard", graphics);
    graphics.preset = GameDetail::high;
    check("high", graphics);
    graphics.preset = GameDetail::very_high;
    check("very-high", graphics);
    graphics.preset = GameDetail::custom;
    check("custom", graphics);
}

void overrides() {
    OriginalGraphics graphics;
    graphics.preset = GameDetail::custom;
    graphics.player_lit = false;
    check("custom,player-lit=off", graphics);
    graphics.resolution = TextureResolution::low;
    graphics.depth = TextureDepth::high_color;
    check("custom,resolution=low,depth=16,player-lit=off", graphics);
    if (parse_detail_argument("custom,player-lit=off,depth=16,resolution=low") != graphics)
        throw std::runtime_error("Graphics detail depends on key order");
    graphics.player_shadow = true;
    graphics.player_trail = false;
    graphics.volumetric_shadows = true;
    graphics.snowflakes_lit = false;
    check("custom,resolution=low,depth=16,player-shadow=on,player-trail=off,player-lit=off,"
          "volumetric-shadows=on,snowflakes-lit=off", graphics);
    graphics.custom_base = GameDetail::very_high;
    check("custom,base=very-high,resolution=low,depth=16,player-shadow=on,player-trail=off,player-lit=off,"
          "volumetric-shadows=on,snowflakes-lit=off", graphics);
    graphics.preset = GameDetail::standard;
    if (detail_argument(graphics) != "standard")
        throw std::runtime_error("Inactive Custom settings leaked into the preset argument");

    graphics = {};
    graphics.preset = GameDetail::custom;
    graphics.resolution = TextureResolution::very_low;
    graphics.depth = TextureDepth::indexed;
    check("custom,resolution=very-low,depth=8", graphics);
    graphics.resolution = TextureResolution::medium;
    graphics.depth = TextureDepth::compressed;
    check("custom,resolution=medium,depth=compressed", graphics);
    graphics.resolution = TextureResolution::high;
    graphics.depth = TextureDepth::true_color;
    check("custom,resolution=high,depth=24", graphics);
}

void resource_mipmaps() {
    struct Directory {
        fs::path root;
        Directory() {
            auto pattern = (fs::temp_directory_path() / "boarder-mipmaps-XXXXXX").string();
            if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create mipmap fixture");
            root = pattern;
        }
        ~Directory() { std::error_code error; fs::remove_all(root, error); }
    } temp;
    const auto data = temp.root / "Data";
    const auto system = data / "General" / "System_Classes.txt";
    fs::create_directories(system.parent_path());
    std::ofstream(data / "Detail_Config.txt") << "enable_mipmaps = 0;\n";
    std::ofstream(data / "Low_Config.txt") << "enable_mipmaps = 1;\n";
    const auto quality = [&] { return original_course_quality(Installation(temp.root), parse_detail_argument("low")); };
    const auto level = parse_settings("Level_Data.txt", "Resource_Handler { enable_mipmaps = 0; }");
    if (!quality().enable_mipmaps() || quality().enable_mipmaps(level))
        throw std::runtime_error("Missing system handler did not use the level setting or default on");

    std::ofstream(system) << "On_Screen_Display { enable_mipmaps = 0; }\n"
                            "resource_handler { enable_mipmaps = 0; }\n"
                            "Resource_Handler { Enable_Mipmaps = 0; }\n"
                            "Resource_Handler { enable_mipmaps = 0; }\n";
    if (!quality().enable_mipmaps(level))
        throw std::runtime_error("A later or differently named setting replaced the first system handler's default");

    std::ofstream(system) << "Resource_Handler { enable_mipmaps = 1; enable_mipmaps = 0; }\n"
                            "Resource_Handler { enable_mipmaps = 1; }\n";
    const auto level_on = parse_settings("Level_Data.txt", "Resource_Handler { enable_mipmaps = 1; }");
    if (quality().enable_mipmaps(level_on))
        throw std::runtime_error("A graphics preset, later class, or level setting overrode the system switch");
}
} // namespace

int main() try {
    presets();
    overrides();
    resource_mipmaps();
    for (const auto* invalid : {
             "", "medium", "very_high", "Custom", "installed,depth=16", "low,player-lit=on", "high,base=low",
             "custom,base=installed", "custom,base=custom", "custom,base=low,base=high",
             "custom,", "custom,,depth=8", "custom,depth=8,", "custom,depth", "custom,depth=",
             "custom,=8", "custom,depth=16=8", "custom, depth=16", "custom,depth=32",
             "custom,resolution=very-high", "custom,player-lit=true", "custom,shadow=on",
             "custom,depth=8,depth=8", "custom,resolution=low,depth=16,resolution=high",
             "custom,player-lit=off,player-lit=on", "custom,player-trail=off,player-trail=off"})
        reject(invalid);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

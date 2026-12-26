#include "detail_arguments.hpp"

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
    graphics.preset = GameDetail::standard;
    if (detail_argument(graphics) != "standard")
        throw std::runtime_error("Inactive Custom draft leaked into the preset argument");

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
} // namespace

int main() try {
    presets();
    overrides();
    for (const auto* invalid : {
             "", "medium", "very_high", "Custom", "installed,depth=16", "low,player-lit=on",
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

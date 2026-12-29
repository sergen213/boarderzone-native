#pragma once
#include <optional>

namespace boarder {
// Keep the five original menu choices independent of the native renderer
// presets. Installed defers to this installation's Saved_Data/Defaults.txt.
enum class GameDetail { installed, low, standard, high, very_high, custom };
enum class TextureResolution { very_low, low, medium, high };
enum class TextureDepth { indexed, high_color, true_color, compressed };

struct TextureChoice {
    TextureResolution resolution = TextureResolution::high;
    TextureDepth depth = TextureDepth::true_color;
    bool operator==(const TextureChoice&) const = default;
};

struct OriginalGraphics {
    GameDetail preset = GameDetail::installed;
    // Original menus keep the active preset as the base when switching to Custom.
    // Bare Custom still starts from the installed detail file.
    std::optional<GameDetail> custom_base;
    std::optional<TextureResolution> resolution;
    std::optional<TextureDepth> depth;
    std::optional<bool> player_shadow, player_trail, player_lit, volumetric_shadows, snowflakes_lit;
    bool operator==(const OriginalGraphics&) const = default;
};
} // namespace boarder

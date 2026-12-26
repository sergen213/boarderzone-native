#pragma once
#include <array>
#include <optional>
#include <string_view>

namespace boarder {
// Presentation only. None of these options belong to the fixed-step rider,
 // collision geometry, recorded input or network checksum.
enum class BoardTracks { off, original, persistent };

struct GraphicsQuality {
    int anisotropy = 1, samples = 1;
    std::optional<bool> light_snow = std::nullopt; // Unset uses snowflakes_lit from the installation.
    bool clear_replay_camera = false, smooth_rider = false;
    bool shadows = false, smooth_camera = false;
    bool terrain_occlusion = false, lamp_halos = false;
    bool ray_shadows = false, snow_bounce = false;
    bool drifting_snow = false, clouds = false, mountain_fog = false;
    int visibility_width = 0; // Zero reads the installed game's selected quality.
    bool operator==(const GraphicsQuality&) const = default;
};

struct GraphicsPreset {
    std::string_view key;
    const char* label;
    GraphicsQuality quality;
};

inline constexpr std::array graphics_presets{
    GraphicsPreset{"classic", "Classic", {}},
    GraphicsPreset{"classic-plus", "Classic Plus", {.anisotropy = 4, .samples = 2}},
    GraphicsPreset{"low", "Low", {.anisotropy = 2, .light_snow = false, .smooth_rider = true, .visibility_width = 200}},
    GraphicsPreset{"medium", "Medium", {.anisotropy = 4, .samples = 2, .light_snow = true,
                                        .clear_replay_camera = true, .smooth_rider = true, .visibility_width = 225}},
    GraphicsPreset{"high", "High", {.anisotropy = 8, .samples = 4, .light_snow = true,
                                    .clear_replay_camera = true, .smooth_rider = true, .shadows = true,
                                    .visibility_width = 300}},
    GraphicsPreset{"ultra", "Ultra", {.anisotropy = 16, .samples = 4, .light_snow = true,
        .clear_replay_camera = true, .smooth_rider = true, .shadows = true,
        .terrain_occlusion = true, .lamp_halos = true, .visibility_width = 600}},
    GraphicsPreset{"cinematic", "Cinematic", {.anisotropy = 16, .samples = 4, .light_snow = true,
        .clear_replay_camera = true, .smooth_rider = true, .shadows = true, .smooth_camera = true,
        .terrain_occlusion = true, .lamp_halos = true, .snow_bounce = true, .visibility_width = 900}},
};

// Preserve the previous Enhanced selection without forcing shadows or MSAA.
inline constexpr GraphicsQuality enhanced_quality{.anisotropy = 8, .light_snow = true,
                                                   .clear_replay_camera = true, .smooth_rider = true,
                                                   .visibility_width = 600};
} // namespace boarder

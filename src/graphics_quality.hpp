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
    bool clear_replay_camera = false, smooth_rider = false, smooth_normals = false;
    bool shadows = false, contact_shadows = false, powder_shadows = false, smooth_camera = false;
    bool foliage_mips = false, transparent_mips = false;
    bool terrain_occlusion = false, lamp_halos = true;
    bool ray_shadows = false, snow_bounce = false, snow_glints = false;
    bool drifting_snow = false, clouds = false, mountain_fog = false;
    bool wobble_snow = false, fine_powder = false, deck_clearance = false, fade_ghosts = false;
    int visibility_width = 0; // Zero reads the installed game's selected quality.
    bool ray_occlusion = false;
    int ray_samples = 1; // Per enabled ray effect; changing the budget does not enable any.
    bool bloom = false, auto_exposure = false;
    bool ray_bounce = false, ray_reflections = false, ray_denoise = false;
    bool operator==(const GraphicsQuality&) const = default;
};

struct GraphicsPreset {
    std::string_view key;
    const char* label;
    GraphicsQuality quality;
};

inline constexpr GraphicsQuality enhanced_quality{.anisotropy = 8, .light_snow = true,
    .clear_replay_camera = true, .smooth_rider = true, .smooth_normals = true, .contact_shadows = true,
    .powder_shadows = true,
    .smooth_camera = true,
    .terrain_occlusion = true, .snow_bounce = true, .snow_glints = true,
    .wobble_snow = true, .deck_clearance = true, .fade_ghosts = true, .visibility_width = 600};

inline constexpr std::array graphics_presets{
    GraphicsPreset{"classic", "Classic", {}},
    GraphicsPreset{"classic-plus", "Classic Plus", {.anisotropy = 4, .samples = 2}},
    GraphicsPreset{"enhanced", "Enhanced", enhanced_quality},
    GraphicsPreset{"low", "Low", {.anisotropy = 2, .light_snow = false, .smooth_rider = true, .visibility_width = 200}},
    GraphicsPreset{"medium", "Medium", {.anisotropy = 4, .samples = 2, .light_snow = true,
                                        .clear_replay_camera = true, .smooth_rider = true, .visibility_width = 225}},
    GraphicsPreset{"high", "High", {.anisotropy = 8, .samples = 4, .light_snow = true,
                                    .clear_replay_camera = true, .smooth_rider = true, .shadows = true,
                                    .visibility_width = 300}},
    GraphicsPreset{"ultra", "Ultra", {.anisotropy = 16, .samples = 4, .light_snow = true,
        .clear_replay_camera = true, .smooth_rider = true, .smooth_normals = true, .shadows = true,
        .contact_shadows = true,
        .terrain_occlusion = true, .visibility_width = 600}},
    GraphicsPreset{"cinematic", "Cinematic", {.anisotropy = 16, .samples = 4, .light_snow = true,
        .clear_replay_camera = true, .smooth_rider = true, .smooth_normals = true, .shadows = true,
        .contact_shadows = true,
        .powder_shadows = true, .smooth_camera = true,
        .terrain_occlusion = true, .snow_bounce = true, .snow_glints = true,
        .wobble_snow = true, .fine_powder = true, .deck_clearance = true, .fade_ghosts = true, .visibility_width = 900}},
};

} // namespace boarder

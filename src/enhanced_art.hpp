#pragma once

#include "graphics_quality.hpp"

namespace boarder {
// Launcher and menu pass individual switches, not the preset name. Filtering
// and MSAA alone (including Classic Plus) keep the original artwork.
inline bool use_enhanced_art(const GraphicsQuality& quality, bool skip_art_pack) {
    return !skip_art_pack && quality != GraphicsQuality{.anisotropy = quality.anisotropy, .samples = quality.samples};
}
} // namespace boarder

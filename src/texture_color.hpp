#pragma once

#include <cstdint>
#include <string_view>

namespace boarder {
enum class TexturePrecision { full, automatic_16, rgb565, rgba4444, argb1555 };

// HMG_3DE 1001280b..10012952. Automatic reduction skips indexed and
// already packed sources. Explicit texture formats override the global choice.
constexpr TexturePrecision texture_precision(std::string_view format, bool reduce) {
    if (format.empty() || format == "not_defined")
        return reduce ? TexturePrecision::automatic_16 : TexturePrecision::full;
    if (format == "565") return TexturePrecision::rgb565;
    if (format == "4444") return TexturePrecision::rgba4444;
    if (format == "1555") return TexturePrecision::argb1555;
    return TexturePrecision::full;
}

constexpr TexturePrecision source_precision(TexturePrecision precision, unsigned depth) {
    if (precision != TexturePrecision::automatic_16) return precision;
    if (depth == 32) return TexturePrecision::rgba4444;
    if (depth == 24) return TexturePrecision::rgb565;
    return TexturePrecision::full;
}

// Keep the renderer's RGBA8 interface. SurRender discards the low bits
// on packing and repeats the high bits when unpacking (sr 1000b450/b6b0,
// 1000b160/b7d0). Do both before any filtering or mip generation.
inline void reduce_color(std::uint8_t* rgba, TexturePrecision precision) {
    if (precision == TexturePrecision::rgba4444) {
        for (int i = 0; i < 4; ++i) rgba[i] = (rgba[i] & 0xf0) | (rgba[i] >> 4);
    } else if (precision == TexturePrecision::rgb565 || precision == TexturePrecision::argb1555) {
        const auto five_bits = [](std::uint8_t value) { return (value & 0xf8) | (value >> 5); };
        rgba[0] = five_bits(rgba[0]);
        rgba[2] = five_bits(rgba[2]);
        if (precision == TexturePrecision::rgb565) {
            rgba[1] = (rgba[1] & 0xfc) | (rgba[1] >> 6);
            rgba[3] = 255;
        } else {
            rgba[1] = five_bits(rgba[1]);
            rgba[3] = rgba[3] >= 128 ? 255 : 0;
        }
    }
}
} // namespace boarder

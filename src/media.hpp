#pragma once
#include "texture_color.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>
#include <span>

namespace boarder {
// Decode and validate one external resource. Throws std::runtime_error on failure.
nlohmann::json inspect_media(const std::filesystem::path& path);

// Allocate exactly width * height * 4 writable bytes. Decoding writes straight
// into that storage, in top-down RGBA order. Empty map records are not images.
using AllocateRgba = std::function<std::span<std::uint8_t>(int width, int height)>;
void decode_tga(const std::filesystem::path& path, const AllocateRgba& allocate,
                TexturePrecision precision = TexturePrecision::full);
} // namespace boarder

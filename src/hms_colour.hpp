#pragma once

#include <cstdint>
#include <span>

namespace boarder {
// Full-frame, top-down Y, Cb, Cr in file order. Each chroma plane has one
// sample per 4x4 pixels. The caller supplies validated dimensions and spans.
void hms_to_rgba(std::span<const std::uint8_t> plane0, std::span<const std::uint8_t> plane1,
                 std::span<const std::uint8_t> plane2, unsigned width, std::span<std::uint8_t> rgba);
} // namespace boarder

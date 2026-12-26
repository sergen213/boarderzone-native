#include "hms_colour.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>

namespace boarder {
namespace {
// hmsDecod 0x100036c0: the horizontal tables at 0x10006bdc weight
// neighbours by (4-x, x). Vertical quarters use the already truncated
// midpoint, not a single bilinear sum. The last column and row repeat.
std::array<int, 4> chroma_column(std::span<const std::uint8_t> plane, std::size_t top,
                                 std::size_t bottom, unsigned right_step, int x) {
    const auto horizontal = [&](std::size_t i) {
        return ((4 - x) * plane[i] + x * plane[i + right_step]) / 4;
    };
    const int a = horizontal(top), b = horizontal(bottom);
    const int mid = (a + b) / 2;
    return {a, (a + mid) / 2, mid, (mid + b) / 2};
}

// 0x100018ab builds a 64^3 RGB565 lookup with 0x10003220. These ratios
// reproduce all 64 entries of each table at 0x100067dc..0x10006bdb.
// Signed division truncates toward zero; green divides only after summing.
void write_pixel(int y, int cb, int cr, std::span<std::uint8_t> rgba) {
    if (y > 63) throw std::runtime_error("Invalid HMS luma sample");
    cb -= 32;
    cr -= 32;
    const int r = std::clamp(y + 718 * cr / 512, 0, 63) >> 1;
    const int g = std::clamp(y - (176 * cb + 366 * cr) / 512, 0, 63);
    const int b = std::clamp(y + 907 * cb / 512, 0, 63) >> 1;
    // Expand the stored bits, not the intermediate six-bit red and blue.
    rgba[0] = static_cast<std::uint8_t>((r << 3) | (r >> 2));
    rgba[1] = static_cast<std::uint8_t>((g << 2) | (g >> 4));
    rgba[2] = static_cast<std::uint8_t>((b << 3) | (b >> 2));
    rgba[3] = 255;
}
} // namespace

void hms_to_rgba(std::span<const std::uint8_t> plane0, std::span<const std::uint8_t> plane1,
                 std::span<const std::uint8_t> plane2, unsigned width, std::span<std::uint8_t> rgba) {
    // Main_Menu 0x1001c117 calls Hms::getRGBRect for the whole image,
    // pitch = width. Use its scalar path (EFLAGS.ID clear at 0x100032ce).
    const auto height = plane0.size() / width;
    const auto stride = width / 4;
    for (std::size_t y = 0; y < height; y += 4) {
        const auto down_step = y + 4 < height ? stride : 0;
        for (unsigned x = 0; x < width; x += 4) {
            const auto top = (y / 4) * stride + x / 4;
            const auto bottom = top + down_step;
            const unsigned right_step = x + 4 < width ? 1 : 0;
            if ((plane1[top] | plane2[top]) > 63) throw std::runtime_error("Invalid HMS chroma sample");
            for (int dx = 0; dx < 4; ++dx) {
                const auto cb = chroma_column(plane1, top, bottom, right_step, dx);
                const auto cr = chroma_column(plane2, top, bottom, right_step, dx);
                for (unsigned dy = 0; dy < 4; ++dy) {
                    const auto pixel = (y + dy) * width + x + dx;
                    write_pixel(plane0[pixel], cb[dy], cr[dy], rgba.subspan(4 * pixel, 4));
                }
            }
        }
    }
}
} // namespace boarder

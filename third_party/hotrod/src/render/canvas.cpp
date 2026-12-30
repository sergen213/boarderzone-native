#include "render/canvas.h"

#include <algorithm>
#include <cmath>

namespace hr::render {

Rect fitCanvas(glm::vec2 canvasSize, int winW, int winH)
{
    if (canvasSize.x <= 0 || canvasSize.y <= 0 || winW <= 0 || winH <= 0)
        return {0, 0, std::max(winW, 0), std::max(winH, 0)};
    const double scale = std::min(winW / double(canvasSize.x), winH / double(canvasSize.y));
    const int w = std::min(winW, int(std::lround(canvasSize.x * scale)));
    const int h = std::min(winH, int(std::lround(canvasSize.y * scale)));
    return {(winW - w) / 2, (winH - h) / 2, w, h};
}

glm::vec2 canvasToWindow(glm::vec2 p, glm::vec2 canvasSize, const Rect& r)
{
    return {float(r.x) + p.x * (float(r.w) / canvasSize.x), float(r.y) + p.y * (float(r.h) / canvasSize.y)};
}

std::uint32_t packColor(const glm::vec4& c)
{
    auto b = [](float v) { return std::uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return b(c.r) | b(c.g) << 8 | b(c.b) << 16 | b(c.a) << 24;
}

void appendSpriteQuad(std::vector<SpriteVertex>& out, const Sprite& s, glm::vec2 canvasSize,
                      const Rect& windowRect)
{
    const glm::vec2 a = canvasToWindow(s.pos, canvasSize, windowRect);
    const glm::vec2 b = canvasToWindow(s.pos + s.size, canvasSize, windowRect);
    const std::uint32_t c = packColor(s.color);
    const SpriteVertex tl{a.x, a.y, s.uvMin.x, s.uvMin.y, c}, tr{b.x, a.y, s.uvMax.x, s.uvMin.y, c},
        bl{a.x, b.y, s.uvMin.x, s.uvMax.y, c}, br{b.x, b.y, s.uvMax.x, s.uvMax.y, c};
    out.insert(out.end(), {tl, bl, tr, tr, bl, br});
}

std::vector<std::vector<std::uint8_t>> buildMipChain(std::uint32_t width, std::uint32_t height,
                                                    std::span<const std::uint8_t> rgba, MipRounding rounding)
{
    std::vector<std::vector<std::uint8_t>> levels;
    std::span<const std::uint8_t> src = rgba;
    std::uint32_t w = width, h = height;
    while (w > 1 || h > 1) {
        const std::uint32_t dw = std::max(1u, w / 2), dh = std::max(1u, h / 2);
        std::vector<std::uint8_t> dst(std::size_t(dw) * dh * 4);
        const auto downsample = [&](auto filter) {
            for (std::uint32_t y = 0; y < dh; ++y) {
                const auto* top = src.data() + std::size_t(2 * y) * w * 4;
                const auto* bottom = src.data() + std::size_t(std::min(2 * y + 1, h - 1)) * w * 4;
                for (std::uint32_t x = 0; x < dw; ++x) {
                    const auto left = std::size_t(2 * x) * 4;
                    const auto right = std::size_t(std::min(2 * x + 1, w - 1)) * 4;
                    filter(dst.data() + (std::size_t(y) * dw + x) * 4,
                           top + left, top + right, bottom + left, bottom + right);
                }
            }
        };
        if (rounding == MipRounding::AlphaWeighted) {
            downsample([](auto* out, const auto* a, const auto* b, const auto* c, const auto* d) {
                const unsigned alpha = a[3] + b[3] + c[3] + d[3];
                if (!alpha)
                    return; // Leave the zero-initialized texel transparent black.
                for (int i = 0; i < 3; ++i) {
                    const unsigned sum = a[i] * a[3] + b[i] * b[3] + c[i] * c[3] + d[i] * d[3];
                    out[i] = std::uint8_t((sum + alpha / 2) / alpha);
                }
                out[3] = std::uint8_t((alpha + 2) >> 2);
            });
        } else {
            const unsigned bias = rounding == MipRounding::UpForExactHalves && w == 2 * dw && h == 2 * dh ? 3 : 2;
            downsample([bias](auto* out, const auto* a, const auto* b, const auto* c, const auto* d) {
                for (int i = 0; i < 4; ++i)
                    out[i] = std::uint8_t((a[i] + b[i] + c[i] + d[i] + bias) >> 2);
            });
        }
        levels.push_back(std::move(dst));
        src = levels.back();
        w = dw;
        h = dh;
    }
    return levels;
}

} // namespace hr::render

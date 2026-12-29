#pragma once

#include "powder_field.hpp"
#include "world.hpp"

#include <algorithm>
#include <glm/common.hpp>
#include <optional>
#include <span>
#include <stdexcept>

namespace boarder {
// Keep the texel lattice fixed in world coordinates. A camera move may
// reveal an old track, so compose the window from stamps, not screen history.
class SnowInteraction {
public:
    void invalidate() { last_tick_.reset(); }

    template<class Collect>
    void prepare(CourseScene& scene, render::IRenderer& renderer, glm::vec2 center,
                 double tick, float wind, float snowfall, Collect collect) {
        const auto low = glm::floor(center) - PowderField::extent * .5f;
        if (last_tick_ == tick && low == low_) return;
        low_ = low;
        last_tick_ = tick;
        field_.clear(low, tick, wind, snowfall);
        collect(field_);
        pixels_ = field_.pixels();
        scene.snow_bounds = field_.bounds();
        scene.lighting.snowWindow = glm::vec4(low, field_.active() ? 1.f / PowderField::extent : 0.f,
                                              powder_refill_rate(wind, snowfall));
        // A stale image must not displace the next run's untouched snow.
        scene.snow_field = 0;
        if (!field_.active()) return;
        if (!texture_) {
            render::TextureDesc desc;
            desc.width = desc.height = PowderField::size;
            desc.generateMips = false;
            desc.filter = render::Filter::Linear;
            desc.wrapU = desc.wrapV = render::Wrap::Clamp;
            desc.pixels = pixels_;
            desc.streaming = true;
            desc.debugName = "Snow displacement and packing";
            texture_ = renderer.createTexture(desc);
            if (!texture_) throw std::runtime_error("Cannot upload the snow displacement map");
        } else renderer.updateTexture(texture_, pixels_);
        scene.snow_field = texture_;
    }

    // Metres, positive up, before the terrain's powder weight (scene.vert).
    float rise(glm::vec2 position) const {
        if (!field_.active()) return 0;
        const auto uv = window_uv(position);
        const auto offset = glm::abs(uv - .5f);
        const float border = std::max(offset.x, offset.y);
        // The fade reaches zero before sampling would require clamped texels.
        if (border >= .48f) return 0;
        const float height = sample_height(texel(uv)) - 128.f;
        return (.20f * height / (height < 0.f ? 128.f : 127.f)) * (1.f - glm::smoothstep(.34f, .48f, border));
    }

    // The deck bridges a cut wider than its centre contact, so never bury
    // the boots in a deep hole.
    float settle(glm::vec2 position) const {
        if (!field_.active()) return 0;
        const auto cell = texel(window_uv(position));
        if (cell.x < 0 || cell.y < 0 || cell.x >= side - 1 || cell.y >= side - 1) return 0;
        return std::clamp((128.f - sample_height(cell)) * (.20f / 128.f), 0.f, .065f);
    }

    unsigned active() const { return field_.active(); }
    std::span<const std::uint8_t> pixels() const { return pixels_; }

private:
    static constexpr int side = PowderField::size;
    glm::vec2 window_uv(glm::vec2 position) const { return (position - low_) * (1.f / PowderField::extent); }
    static glm::vec2 texel(glm::vec2 uv) { return uv * float(side) - .5f; }
    float sample_height(glm::vec2 cell) const {
        const auto f = glm::fract(cell);
        const auto row = [&](int z) {
            const auto i = (z * side + int(cell.x)) * 4;
            return glm::mix(float(pixels_[i]), float(pixels_[i + 4]), f.x);
        };
        return glm::mix(row(int(cell.y)), row(int(cell.y) + 1), f.y);
    }

    PowderField field_;
    render::TextureHandle texture_ = 0;
    std::span<const std::uint8_t> pixels_;
    glm::vec2 low_{};
    std::optional<double> last_tick_;
};
} // namespace boarder

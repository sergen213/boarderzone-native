#include "render/shader_interface.h"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

namespace hr::render {

bool blendWritesDepth(BlendMode b)
{
    return b == BlendMode::Opaque || b == BlendMode::AlphaTest ||
           b == BlendMode::AlphaCoverage || b == BlendMode::SumCoverage;
}

bool castsShadow(const Material& m)
{
    return blendWritesDepth(m.blend) && m.depthWrite;
}

bool sceneNeedsShadowMap(const SceneParams& p, std::span<const DrawItem> items)
{
    if (!p.shadows || p.shadowRadius <= 0.0f || glm::dot(p.sun.color, p.sun.color) <= 0.0f)
        return false;
    return std::ranges::any_of(items, [](const DrawItem& d) { return castsShadow(d.material); });
}

glm::mat4 sunLightViewProj(const SceneParams& p)
{
    const float r = p.shadowRadius;
    const glm::vec3 d = glm::normalize(p.sun.direction);
    const glm::vec3 up = std::abs(d.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    glm::mat4 view = glm::lookAt(p.shadowCenter - d * (2.0f * r), p.shadowCenter, up);
    // Snap the light-space origin to whole shadow-map texels so a moving centre does not make edges crawl.
    const float texel = 2.0f * r / kShadowMapSize;
    const glm::vec3 o(view[3]);
    view[3].x = std::round(o.x / texel) * texel;
    view[3].y = std::round(o.y / texel) * texel;
    return glm::ortho(-r, r, -r, r, 0.0f, 4.0f * r) * view;
}

FrameUBO makeFrameUBO(const SceneParams& p, bool shadowMapValid)
{
    FrameUBO f{};
    f.view = p.view;
    f.proj = p.projection;
    f.lightViewProj = shadowMapValid ? sunLightViewProj(p) : glm::mat4(1.0f);
    f.cameraPos = glm::vec4(p.cameraPosition, 1.0f);
    f.ambient = glm::vec4(p.ambient, 0.0f);
    f.sunDir = glm::vec4(glm::normalize(p.sun.direction), 0.0f);
    f.sunColor = glm::vec4(p.sun.color, shadowMapValid ? 1.0f : 0.0f);
    f.fogColor = glm::vec4(p.fogColor, p.fogLevel);
    f.haze = p.haze;
    f.snowWindow = p.snowWindow;
    f.powderOrigin = p.powderOrigin;
    f.secondaryRays = glm::ivec4(p.bounceRays, p.reflectionRays, int(p.denoiseRays), 0);
    f.fogParams = glm::vec4(p.fogStart, p.fogEnd, p.fogEnd > p.fogStart ? 1.0f : 0.0f, float(p.mountainFog));
    // Shadow bias is computed in the shader in world units from the texel size and the light angle (scene.frag
    // sunShadow); y converts world units to the map's depth (range 4r).
    const float r = std::max(p.shadowRadius, 1e-3f);
    f.shadowParams = glm::vec4(1.0f / kShadowMapSize, 1.0f / (4.0f * r), 2.0f * r / kShadowMapSize, p.skyRays);
    const int n = std::min<int>(int(p.points.size()), kMaxPointLights);
    const int ns = std::min<int>(int(p.spots.size()), kMaxSpotLights);
    const unsigned nd = std::min(p.deckCount, kMaxDeckOccluders);
    f.counts = glm::ivec4(n, ns, int(nd), p.shadowRays);
    for (int i = 0; i < n; ++i) {
        f.pointPos[i] = glm::vec4(p.points[i].position, p.points[i].range);
        f.pointColor[i] = glm::vec4(p.points[i].color, 0.0f);
    }
    f.tint = glm::vec4(p.tint, p.shadowStrength);
    for (int i = 0; i < ns; ++i) {
        const SpotLight& s = p.spots[i];
        f.spotPos[i] = glm::vec4(s.position, s.range);
        f.spotDir[i] = glm::vec4(glm::normalize(s.direction), s.cosOuter);
        f.spotColor[i] = glm::vec4(s.color, s.cosInner);
    }
    for (unsigned i = 0; i < nd; ++i)
        f.decks[i] = p.decks[i];
    return f;
}

DrawUBO makeDrawUBO(const DrawItem& item)
{
    const Material& m = item.material;
    DrawUBO d{};
    d.model = item.model;
    d.normalMat = glm::mat4(glm::transpose(glm::inverse(glm::mat3(item.model))));
    d.color = m.color;
    d.specular = glm::vec4(m.specularColor, m.specularPower);
    d.params = glm::vec4(m.envAmount, m.alphaRef, m.lightScale.x, m.lightScale.y);
    const bool coverage = m.blend == BlendMode::AlphaCoverage || m.blend == BlendMode::SumCoverage;
    const int alphaTest = coverage ? 2 : int(m.blend == BlendMode::AlphaTest);
    // Coverage changes the discard/depth policy, not the additive fog or lighting equation.
    const auto shading = m.blend == BlendMode::SumCoverage ? BlendMode::Sum : m.blend;
    d.flags0 = glm::ivec4(alphaTest, m.lit, int(m.fog), int(shading));
    // Receivers of sun shadows and spot lights: lit draws and every depth-writing (opaque / alpha-tested) one.
    d.snowPowder = m.snowPowder;
    const bool coated = m.snowField && m.snowCoatHalfExtent.x > 0.f;
    const float receiver = m.snowReceiver ? 2.f : float(m.contactReceiver);
    const auto snowFieldParams = coated ? -m.snowCoatHalfExtent
                                       : glm::vec2(receiver, float(m.snowField != 0));
    d.snowEffects = glm::vec4(m.powderCloud ? -1.f : float(m.snowRibbon), m.snowClock, snowFieldParams);
    if (m.riderSnow) d.snowEffects.w = -1.f;
    const int second = m.secondTexture && !m.snowPowder && !m.powderCloud ? (m.decalBlend ? 2 : 1) : 0;
    const int env = m.envTexture && !m.snowPowder ? (m.envMapping == EnvMapping::ReflectionLerp ? 2 : 1) : 0;
    d.flags1 = glm::ivec4(second, item.quadInstances ? 3 : int(m.coordinates), env, m.lit || castsShadow(m));
    d.params2 = glm::vec4(m.mipBias, m.minMipLevel, float(int(m.mipFilter)), float(m.vertexColorLit));
    // Unlit ground has no use for the lighting and environment parameters; they
    // carry its maps' transform, marked by a negative specular power.
    if (m.groundLight) {
        d.params = m.groundMap;
        d.specular.w = -1.f;
    }
    if (m.coordinates == TextureCoordinates::Mesh) d.baseOffset = m.baseOffset;
    d.atInfinity = float(m.atInfinity);
    return d;
}

void drawOrder(std::span<const DrawItem> items, std::vector<std::uint32_t>& order)
{
    order.clear();
    order.reserve(items.size());
    const auto isModulated = [](BlendMode blend) {
        return blend == BlendMode::Modulate || blend == BlendMode::InverseModulate;
    };
    const auto immediate = [](const DrawItem& item) {
        return item.submitInOrder || blendWritesDepth(item.material.blend);
    };
    std::size_t modulated = 0;
    for (std::uint32_t i = 0; i < items.size(); ++i) {
        if (immediate(items[i]))
            order.push_back(i);
        else if (isModulated(items[i].material.blend))
            ++modulated;
    }
    if (order.size() == items.size())
        return;

    // Preserve submission order within both groups without another scratch buffer.
    auto nextModulate = order.size();
    const auto firstBlended = nextModulate + modulated;
    auto nextBlended = firstBlended;
    order.resize(items.size());
    for (std::uint32_t i = 0; i < items.size(); ++i) {
        if (!immediate(items[i]))
            order[isModulated(items[i].material.blend) ? nextModulate++ : nextBlended++] = i;
    }
    if (order.size() - firstBlended > 1)
        std::stable_sort(order.begin() + std::ptrdiff_t(firstBlended), order.end(),
                         [&](auto a, auto b) { return items[a].sortDepth > items[b].sortDepth; });
}

} // namespace hr::render

// CPU side of the shared shader interface (src/render/shaders, docs/RENDERING.md). Both backends fill
// their uniform buffers and order their draws ONLY through these functions so the images match.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "render/renderer.h"

namespace hr::render {

inline constexpr int kShadowMapSize = 2048;
inline constexpr int kMaxPointLights = 8;
// kMaxSpotLights: render/renderer.h (SceneParams fills up to it).

// std140 layouts; every member is 16-byte aligned so the C++ layout is identical.
struct FrameUBO {
    glm::mat4 view;
    glm::mat4 proj;
    glm::mat4 lightViewProj;
    glm::vec4 cameraPos;
    glm::vec4 ambient;
    glm::vec4 sunDir;
    glm::vec4 sunColor;     // w = shadow map valid
    glm::vec4 fogColor;     // w = mist layer elevation
    glm::vec4 fogParams;    // start, end, linear fog enabled, mountain fog enabled
    glm::vec4 shadowParams; // 1/size, depth scale, texel width (world units), sky rays
    glm::ivec4 counts;      // x = point lights, y = spot lights, z = deck occluders, w = shadow rays
    glm::vec4 pointPos[kMaxPointLights];   // xyz, range
    glm::vec4 pointColor[kMaxPointLights];
    glm::vec4 tint;                        // rgb time-of-day tint of pre-lit colours, w = shadowStrength
    glm::vec4 spotPos[kMaxSpotLights];     // xyz, range
    glm::vec4 spotDir[kMaxSpotLights];     // xyz normalised, cos outer
    glm::vec4 spotColor[kMaxSpotLights];   // rgb, cos inner
    glm::vec4 haze;
    glm::vec4 snowWindow;
    DeckOccluder decks[kMaxDeckOccluders];
    glm::vec4 powderOrigin;
    glm::ivec4 secondaryRays; // diffuse, glossy, spatial filter, reserved
};
static_assert(sizeof(DeckOccluder) == 3 * 16);
static_assert(sizeof(FrameUBO) == 3 * 64 + 8 * 16 + 32 * kMaxPointLights + 16 + 48 * kMaxSpotLights + 32
                                 + 48 * kMaxDeckOccluders + 32);

struct DrawUBO {
    glm::mat4 model;
    glm::mat4 normalMat;
    glm::vec4 color;
    glm::vec4 specular; // rgb, power
    glm::vec4 params;   // envAmount, alphaRef, ambient scale, diffuse scale
    glm::ivec4 flags0;  // alpha test (0 none, 1 threshold, 2 nonzero), lit, fog, blend
    glm::ivec4 flags1;  // second (0 none, 1 multiply, 2 decal), coordinates, env (0 none, 1 sphere, 2 lerp), receiveShadow
    glm::vec4 params2;  // mipBias, minMipLevel, mipFilter (0 Linear, 1 Point, 2 None), vertexColorLit
    glm::vec2 baseOffset;
    float atInfinity;
    float snowPowder;
    glm::vec4 snowEffects; // ribbon (1) or volume (-1), clock in ticks, then -deck half extents or (contact receiver,
                           // 1 displacement or -1 rider snow).
};
static_assert(sizeof(DrawUBO) == 2 * 64 + 8 * 16);

struct SpritePC {
    glm::vec4 target; // width, height, alphaTest, sharp (1 = sharp-bilinear magnification)
};

// True when this pass renders the sun shadow map (shadows on, sun not black, at least one caster).
bool sceneNeedsShadowMap(const SceneParams& p, std::span<const DrawItem> items);
bool castsShadow(const Material& m);
glm::mat4 sunLightViewProj(const SceneParams& p);

FrameUBO makeFrameUBO(const SceneParams& p, bool shadowMapValid);
DrawUBO makeDrawUBO(const DrawItem& item);

// Opaque, cutout and explicitly ordered draws in submission order, then
// modulate, then remaining blends stable-sorted by sortDepth descending.
void drawOrder(std::span<const DrawItem> items, std::vector<std::uint32_t>& order);

bool blendWritesDepth(BlendMode b);

} // namespace hr::render

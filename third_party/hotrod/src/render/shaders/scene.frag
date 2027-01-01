#version 450
#ifdef RAY_SHADOWS
#extension GL_EXT_ray_query : require
layout(set = 0, binding = 2) uniform accelerationStructureEXT staticWorld;
layout(std430, set = 0, binding = 3) readonly buffer StaticRadiance {
    uint hitColors[];
};
#endif
// Shared by both backends (Vulkan: glslc --target-env=vulkan1.3 predefines VULKAN).
// Equations are specified in docs/RENDERING.md; keep both in sync.
#ifdef VULKAN
#define BIND(s, b, g) set = s, binding = b
#else
#define BIND(s, b, g) binding = g
#endif

struct DeckOccluder {
    vec4 center;
    vec4 across;
    vec4 along;
};

layout(std140, BIND(0, 0, 0)) uniform FrameUBO {
    mat4 view;
    mat4 proj;
    mat4 lightViewProj;
    vec4 cameraPos;
    vec4 ambient;
    vec4 sunDir;
    vec4 sunColor;
    vec4 fogColor;
    vec4 fogParams;
    vec4 shadowParams;
    ivec4 counts;
    vec4 pointPos[8];
    vec4 pointColor[8];
    vec4 tint;
    vec4 spotPos[16];
    vec4 spotDir[16];
    vec4 spotColor[16];
    vec4 haze;
    vec4 snowWindow;
    DeckOccluder decks[16];
    vec4 powderOrigin;
    ivec4 secondaryRays; // diffuse count, glossy count, spatial filter, reserved
} frame;

layout(std140, BIND(1, 0, 1)) uniform DrawUBO {
    mat4 model;
    mat4 normalMat;
    vec4 color;
    vec4 specular;
    vec4 params;
    ivec4 flags0;
    ivec4 flags1;
    vec4 params2;
    vec2 baseOffset;
    float atInfinity;
    float snowPowder;
    vec4 snowEffects;
} draw;

layout(BIND(1, 4, 4)) uniform sampler2D snowField;
layout(BIND(1, 5, 5)) uniform sampler2D powderLight;

layout(BIND(1, 6, 6)) uniform sampler2D groundLight;
layout(BIND(1, 7, 7)) uniform sampler2D groundNormal;
layout(BIND(1, 1, 0)) uniform sampler2D baseTex;
layout(BIND(1, 2, 1)) uniform sampler2D secondTex;
layout(BIND(1, 3, 2)) uniform sampler2D envTex;
layout(BIND(0, 1, 3)) uniform sampler2DShadow shadowMap;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vUv0;
layout(location = 3) in vec2 vUv1;
layout(location = 4) in vec4 vColor;
layout(location = 5) in float vViewDepth;
layout(location = 6) in vec2 vEnvUv;
layout(location = 7) in vec4 vRest;

layout(location = 0) out vec4 outColor;

const int BLEND_ADDITIVE = 3;
const int BLEND_MODULATE = 4;
const int BLEND_SUM = 6;
const int BLEND_INVERSE_MODULATE = 7;
const int BLEND_PREMULTIPLIED = 9;

// The vertex colour and normal, or for course ground under smooth normals the
// baked light and spline normal of the two-metre surface at this pixel, so that
// every detail band shades alike. A negative specular power marks such a draw;
// its otherwise unused params map world XZ into the maps.
vec4 surfaceColor;
vec3 surfaceNormal;

void readSurface()
{
    surfaceColor = vColor;
    surfaceNormal = vNormal;
    if (draw.specular.w >= 0.0)
        return;
    vec2 uv = vWorld.xz * draw.params.xy + draw.params.zw;
    // uv1.y is the paint layer's weight in the baked light.
    surfaceColor.rgb = texture(groundLight, uv).rgb * vUv1.y;
    vec2 n = (texture(groundNormal, uv).rg * 255.0 - 128.0) / 127.0;
    surfaceNormal = vec3(n.x, -sqrt(max(1.0 - dot(n, n), 0.0)), n.y);
}

float sunShadow(vec3 N, vec3 L)
{
    if (frame.sunColor.w < 0.5 || draw.flags1.w == 0)
        return 1.0;
    float ndl = clamp(dot(N, L), 0.0, 1.0);
    float texelW = frame.shadowParams.z; // one map texel in world units
    // A one-texel normal offset, then a depth bias covering the receiver's depth change across the filter footprint
    // (2 texels): it grows with the tangent of the light angle (grazing light on the road).
    vec4 c = frame.lightViewProj * vec4(vWorld + N * texelW, 1.0);
    vec3 p = c.xyz / c.w * 0.5 + 0.5;
    p.y = 1.0 - p.y; // both backends rasterise the shadow map top-down
    if (any(lessThan(p, vec3(0.0))) || any(greaterThan(p, vec3(1.0))))
        return 1.0;
    float tanT = clamp(sqrt(1.0 - ndl * ndl) / max(ndl, 1e-3), 0.0, 6.0);
    float bias = texelW * (1.0 + 2.5 * tanT) * frame.shadowParams.y;
    float texel = frame.shadowParams.x;
    // 4x4 taps of the bilinear comparison sampler at half-texel offsets: soft edges about 4 texels wide.
    float s = 0.0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            s += textureLod(shadowMap, vec3(p.xy + (vec2(x, y) - 1.5) * texel, p.z - bias), 0.0);
    // Fade out over the outer 10 % of the map so its edge never shows.
    vec2 e = abs(p.xy - 0.5) * 2.0;
    return mix(s / 16.0, 1.0, smoothstep(0.9, 1.0, max(e.x, e.y)));
}

// Vertical LOD stitching triangles share the smoothed ground normals.
bool groundSeam()
{
    vec3 face = cross(dFdx(vWorld), dFdy(vWorld));
    return face.y * face.y <= .01 * dot(face, face);
}

#ifdef RAY_SHADOWS
mat2x3 diskBasis(vec3 axis)
{
    vec3 ref = abs(axis.x) < .9 ? vec3(1, 0, 0) : vec3(0, 0, 1);
    vec3 tangent = normalize(cross(axis, ref));
    return mat2x3(tangent, cross(axis, tangent));
}

// Fixed world-space quadrature. Midpoints in squared radius give equal
// area: one ring at 4 samples, two staggered rings at 8.
vec2 diskOffset(int i, int count)
{
    const float d = .61237244; // sqrt(.75 / 2)
    const vec2 disk[8] = vec2[8](
        vec2(.5, 0), vec2(-.5, 0), vec2(0, .5), vec2(0, -.5),
        vec2(d, d), vec2(-d, -d), vec2(d, -d), vec2(-d, d));
    return count == 4 ? disk[i] * 1.41421356 : disk[i];
}

// Binary visibility needs only the first opaque hit.
float sunRay(vec3 L, float fade)
{
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, staticWorld, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
                          0xff, vWorld, 0.025, L, 160.0);
    rayQueryProceedEXT(ray);
    return rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : fade;
}

float staticVisibility(vec3 L)
{
    int count = frame.counts.w;
    if (count == 0)
        return 1.0;
    float fade = smoothstep(160.0, 200.0, vViewDepth);
    if (fade >= 1.0)
        return 1.0;
    if (count == 1)
        return sunRay(L, fade);

    mat2x3 disk = diskBasis(L) * .00471242; // tan(0.27 degrees)
    float visible = 0.0;
    for (int i = 0; i < count; ++i)
        visible += sunRay(normalize(L + disk * diskOffset(i, count)), fade);
    return visible / float(count);
}

float staticSkyLoss(vec3 up)
{
    int count = int(frame.shadowParams.w);
    if (count == 0 || groundSeam())
        return 0.0;
    float fade = smoothstep(48.0, 80.0, vViewDepth);
    if (fade >= 1.0 || vUv1.y <= 0.0)
        return 0.0;

    // Lift clear of the static terrain even in a .20 m powder trench.
    // Use the broad ground normal, never the crust or a camera-facing flip.
    const float reach = 8.0;
    vec3 origin = vWorld + .22 * up;
    mat2x3 disk;
    if (count > 1)
        disk = diskBasis(up);
    float loss = 0.0;
    for (int i = 0; i < count; ++i) {
        vec3 direction = up;
        if (count > 1) {
            // Project the uniform disk onto a cosine-weighted hemisphere.
            vec2 p = diskOffset(i, count);
            direction = disk * p + up * sqrt(1.0 - dot(p, p));
        }
        // Distance needs the closest hit. All geometry is opaque triangles,
        // so traversal completes without yielding any candidate to the shader.
        rayQueryEXT ray;
        rayQueryInitializeEXT(ray, staticWorld, gl_RayFlagsOpaqueEXT, 0xff, origin, .025, direction, reach);
        rayQueryProceedEXT(ray);
        if (rayQueryGetIntersectionTypeEXT(ray, true) != gl_RayQueryCommittedIntersectionNoneEXT)
            loss += 1.0 - smoothstep(0.0, reach, rayQueryGetIntersectionTEXT(ray, true));
    }
    return .5 * (1.0 - fade) * loss / float(count);
}

// The single opaque geometry has one display-space diffuse proxy per
// triangle, in BLAS order. Unlike visibility, we need the nearest hit.
// Return premultiplied linear light and its weight; a miss replaces nothing.
vec4 staticRadiance(vec3 origin, vec3 direction, float reach, bool ground)
{
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, staticWorld, gl_RayFlagsOpaqueEXT, 0xff, origin, .025, direction, reach);
    rayQueryProceedEXT(ray);
    if (rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT)
        return vec4(0.0);
    float t = rayQueryGetIntersectionTEXT(ray, true);
    vec4 hit = unpackUnorm4x8(hitColors[rayQueryGetIntersectionPrimitiveIndexEXT(ray, true)]);
    // The undisplaced terrain may cross the receiving LOD or the lip
    // of a cut. Reject near ground-on-ground hits, not nearby scenery.
    float weight = 1.0 - smoothstep(0.0, reach, t);
    if (ground && hit.a > .5)
        weight *= smoothstep(.4, 1.2, t);
    return vec4(hit.rgb * hit.rgb, 1.0) * weight;
}

// Two adjacent fragment-quad taps, no extra traces or history. Use fine
// differences of pixel parity to orient the differences even if a quad
// starts on an odd pixel. Limit sharing across steep slopes and creases.
vec4 filterRadiance(vec4 center, vec3 normal)
{
    vec2 parity = mod(floor(gl_FragCoord.xy), 2.0);
    vec2 side = (1.0 - 2.0 * parity) * vec2(dFdxFine(parity.x), dFdyFine(parity.y));
    vec3 dx = dFdxFine(vWorld), dy = dFdyFine(vWorld);
    vec3 nx = dFdxFine(normal), ny = dFdyFine(normal);
    vec2 separation = 4.0 * vec2(dot(dx, dx), dot(dy, dy)) + 16.0 * vec2(dot(nx, nx), dot(ny, ny));
    vec2 w = 1.0 - smoothstep(vec2(0.0), vec2(1.0), separation);
    vec4 delta = side.x * w.x * dFdxFine(center) + side.y * w.y * dFdyFine(center);
    // Never bleed a reflection onto an all-miss pixel.
    return center.a > 0.0 ? center + delta / (2.0 + w.x + w.y) : center;
}

vec4 gatherLight(vec3 normal, vec3 axis, bool ground, bool glossy, int count, float amount)
{
    vec4 light = vec4(0.0);
    float fade = 1.0 - smoothstep(48.0, 80.0, vViewDepth);
    if (amount > 0.0 && fade > 0.0) {
        // Lift clear of even the deepest .20 m trench. Use the broad
        // normal, never a camera flip or the sparkling crust on snow.
        vec3 origin = vWorld + normal * (ground ? .22 : .03);
        mat2x3 disk;
        if (count > 1)
            disk = diskBasis(axis);
        for (int i = 0; i < count; ++i) {
            vec3 direction = axis;
            if (count > 1) {
                vec2 p = diskOffset(i, count);
                // Cosine-weighted diffuse hemisphere or a narrow glossy
                // lobe. Keep the entire lobe above the receiver.
                if (glossy)
                    p *= min(ground ? .16 : .08, dot(normal, axis));
                direction = disk * p + axis * sqrt(1.0 - dot(p, p));
            }
            light += staticRadiance(origin, direction, glossy ? 64.0 : 12.0, ground);
        }
        light *= fade / float(count);
    }
    if (frame.secondaryRays.z != 0)
        light = filterRadiance(light, normal);
    return light * amount;
}

// Transfer part of the existing light budget instead of stacking a
// second reflection over the original. Match powder's square/sqrt curve.
vec3 transferLight(vec3 color, vec4 light, vec3 tint)
{
    if (light.a == 0.0)
        return color;
    return sqrt(color * color * (1.0 - light.a) + tint * tint * light.rgb);
}
#endif

// Port headlights: cone lights with quadratic distance falloff and a smooth cone edge.
vec3 spotLight(vec3 N)
{
    vec3 sum = vec3(0.0);
    for (int i = 0; i < frame.counts.y; ++i) {
        vec3 d = frame.spotPos[i].xyz - vWorld;
        float dist = length(d);
        vec3 L = d / max(dist, 1e-4);
        float att = clamp(1.0 - dist / frame.spotPos[i].w, 0.0, 1.0);
        float cone = smoothstep(frame.spotDir[i].w, frame.spotColor[i].w, dot(-L, frame.spotDir[i].xyz));
        sum += frame.spotColor[i].rgb * att * att * cone * max(dot(N, L), 0.0);
    }
    return sum;
}

// D3D8 mip selection (Material::mipFilter): Point = nearest level of lod + bias, None = one fixed level;
// both clamped to minMipLevel (D3DTSS_MAXMIPLEVEL). Linear = the sampler's own trilinear filtering.
vec4 sampleMip(sampler2D t, vec2 uv)
{
    int mode = int(draw.params2.z + 0.5);
    if (mode == 0)
        return texture(t, uv);
    float lod = draw.params2.y;
    if (mode == 1)
        lod = max(floor(textureQueryLod(t, uv).y + draw.params2.x + 0.5), lod);
    return textureLod(t, uv, lod);
}

// Keep additive terrain layers and multiplicative decals from adding a
// second copy of the air light on top of the base terrain.
vec3 throughFog(vec3 rgb, vec3 air, float transmission)
{
    if (draw.flags0.w == BLEND_ADDITIVE || draw.flags0.w == BLEND_SUM || draw.flags0.w == BLEND_INVERSE_MODULATE)
        return rgb * transmission;
    if (draw.flags0.w == BLEND_MODULATE)
        return mix(vec3(1.0), rgb, transmission);
    return mix(air, rgb, transmission);
}

vec3 mountainFog(vec3 rgb, vec3 toEye, float airWeight)
{
    // Denser below the middle of the course (+Y down). Integrate along
    // the eye ray with Simpson's rule instead of marching per fragment.
    float eye = frame.cameraPos.y;
    vec3 heights = vec3(eye, (eye + vWorld.y) * 0.5, vWorld.y) - frame.fogColor.w;
    vec3 density = smoothstep(vec3(-180.0), vec3(100.0), heights);
    float average = dot(density, vec3(1.0, 4.0, 1.0)) / 6.0;
    float path = max(0.0, distance(frame.cameraPos.xyz, vWorld) - 32.0);
    float transmission = max(0.38, exp(-path * mix(0.0004, 0.0022, average)));
    float forward = max(0.0, dot(toEye, frame.sunDir.xyz));
    vec3 air = frame.ambient.rgb + frame.sunColor.rgb * (0.28 + 0.42 * pow(forward, 6.0));
    return throughFog(rgb, min(air, vec3(1.0)) * airWeight, transmission);
}

// FogMode: the panorama takes course fog but has no terrain depth
// for mountain mist or the additional haze layer.
vec3 sceneFog(vec3 rgb, vec3 toEye, float airWeight)
{
    const int FOG_ALL = 2;
    if (draw.flags0.z == FOG_ALL && frame.fogParams.w > 0.5)
        rgb = mountainFog(rgb, toEye, airWeight);
    if (draw.flags0.z != 0 && frame.fogParams.z > 0.5) {
        float f = clamp((frame.fogParams.y - vViewDepth) / (frame.fogParams.y - frame.fogParams.x), 0.0, 1.0);
        rgb = throughFog(rgb, frame.fogColor.rgb * airWeight, f);
    }
    if (draw.flags0.z == FOG_ALL && frame.haze.a > 0.0) {
        float amount = frame.haze.a * clamp((vViewDepth - 30.0) / 270.0, 0.0, 1.0);
        rgb = throughFog(rgb, frame.haze.rgb * airWeight, 1.0 - amount);
    }
    return rgb;
}

// Native adaptation of dxu/wobble-fx snow/docs/snow/ground.mjs (MIT).
// All maps hold linear data. The course is in metres with Y pointing down.
vec2 slopes(vec2 encoded)
{
    return (encoded * 255.0 - 128.0) / 127.0;
}

vec3 crust(vec2 p, vec2 dx, vec2 dy, float rough)
{
    const mat2 turn = mat2(.8, .6, -.6, .8);
    vec3 lumps = textureGrad(secondTex, p / 1.1, dx / 1.1, dy / 1.1).rgb;
    vec3 chips = textureGrad(secondTex, turn * p / .41, turn * dx / .41, turn * dy / .41).rgb;
    vec2 tip = slopes(lumps.xy) * (.085 + .42 * rough) + slopes(chips.xy) * (.05 + .28 * rough);
    vec3 ice = textureGrad(baseTex, p / .30, dx / .30, dy / .30).rgb;
    vec3 arms = textureGrad(baseTex, turn * p / .81, turn * dx / .81, turn * dy / .81).rgb;
    float footprint = max(length(dx), length(dy)) * (512.0 / .30);
    float keep = clamp(sqrt(footprint), 1.0, 2.6);
    tip = tip * 6.0 - keep * (.46 * slopes(ice.xy) + (.10 + .30 * rough) * slopes(arms.xy));
    float gaps = mix(ice.z, arms.z, .15 + .3 * rough);
    return vec3(tip, gaps + (lumps.z - .20) * (.25 + rough));
}

// dxu/wobble-fx noise.mjs: lowbias32 (Chris Wellons, public domain).
uint scramble(uint seed)
{
    seed = (seed ^ (seed >> 16)) * 0x7feb352du;
    seed = (seed ^ (seed >> 15)) * 0x846ca68bu;
    return seed ^ (seed >> 16);
}

// Smooth gradient noise, not the screen-space dither used for final colours.
// Resolve at least two pixels per hill; a one-pixel crust shimmers on turns.
float coatWave(vec2 p, float footprint)
{
    if (footprint >= .5) return 0.0;
    ivec2 cell = ivec2(floor(p));
    vec2 f = fract(p);
    vec2 blend = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float corner[4];
    for (int i = 0; i < 4; ++i) {
        ivec2 offset = ivec2(i & 1, i >> 1);
        uvec2 at = uvec2(cell + offset);
        uint seed = scramble(at.x + scramble(at.y + 0x9e3779b9u));
        float angle = float(scramble(seed + 0x9e3779b9u) >> 8) * (6.2831853 / 16777216.0);
        corner[i] = dot(vec2(cos(angle), sin(angle)), f - vec2(offset));
    }
    float noise = mix(mix(corner[0], corner[1], blend.x), mix(corner[2], corner[3], blend.x), blend.y);
    return 1.5 * noise * (1.0 - smoothstep(.125, .5, footprint));
}

vec2 deckSnow(vec2 uv, vec2 dx, vec2 dy, float footprint)
{
    // The dynamic map has just one mip level. When texels are minified, average
    // four bilinear samples over the projected pixel instead of taking only
    // the sample at its center.
    if (footprint <= 1.0)
        return textureLod(snowField, uv, 0.0).rg;
    float spread = .25 * smoothstep(1.0, 2.0, footprint);
    vec2 diagonal = (dx + dy) * spread;
    vec2 opposite = (dx - dy) * spread;
    return .25 * (textureLod(snowField, uv + diagonal, 0.0).rg
                + textureLod(snowField, uv - diagonal, 0.0).rg
                + textureLod(snowField, uv + opposite, 0.0).rg
                + textureLod(snowField, uv - opposite, 0.0).rg);
}

// Adapted from dxu/wobble-fx snow/docs/world/ball.mjs (MIT).
vec3 coatedDeck(vec3 paint)
{
    const float amountScale = 2.6;
    // The map follows board-local metres, not the paint atlas or world axes.
    mat3 normalMat = mat3(draw.normalMat);
    vec2 local = (transpose(normalMat) * (vWorld - draw.model[3].xyz)).xz;
    vec2 uvScale = -.5 / draw.snowEffects.zw;
    vec2 dx = dFdx(local);
    vec2 dy = dFdy(local);
    vec2 uv = local * uvScale + .5;
    vec2 uvDx = dx * uvScale;
    vec2 uvDy = dy * uvScale;
    vec2 size = vec2(textureSize(snowField, 0));
    float footprint = max(length(uvDx * size), length(uvDy * size));

    // +Y is down in board space: red is the top, green the sole. Blend at
    // the bevel, but don't flip the physical normals with the camera.
    vec3 localNormal = normalize(transpose(mat3(draw.model)) * vNormal);
    float sole = smoothstep(-.42, .42, localNormal.y);
    vec2 face = vec2(1.0 - sole, sole);
    float snow = amountScale * dot(deckSnow(uv, uvDx, uvDy, footprint), face);

    // The retained field already contains the donor's patch pattern. Keep
    // only crust detail here, attenuated when it falls below pixel scale.
    const float crustScale = 14.0 / .30;
    float pixel = max(length(dx), length(dy));
    float chips = coatWave(local * crustScale + 3.0, pixel * crustScale);
    float fluff = .12 + .75 * clamp(.5 + chips, 0.0, 1.0);
    float thickness = snow + (fluff - .45) * .34;
    float spread = min(.10, .5 * fwidth(thickness));
    float coverage = smoothstep(.10 - spread, .34 + spread, thickness) * smoothstep(.0, .10, snow);
    vec3 frost = vec3(.91, .95, 1.0);
    if (coverage > 0.0 && footprint < 1.5) {
        // Central differences of the same linearly filtered local map. Fade
        // the fine normal out as individual texels stop being resolved.
        vec2 left = textureLodOffset(snowField, uv, 0.0, ivec2(-1, 0)).rg;
        vec2 right = textureLodOffset(snowField, uv, 0.0, ivec2(1, 0)).rg;
        vec2 rear = textureLodOffset(snowField, uv, 0.0, ivec2(0, -1)).rg;
        vec2 front = textureLodOffset(snowField, uv, 0.0, ivec2(0, 1)).rg;
        vec3 slope = vec3(dot(right - left, face), 0.0, dot(front - rear, face));
        slope -= localNormal * dot(localNormal, slope);
        float relief = .55 * amountScale * (1.0 - smoothstep(.5, 1.5, footprint));
        vec3 fine = normalize(normalMat * (localNormal - slope * relief));

        // The board's broad lighting is already in vColor. Apply only the
        // relative sun response to the coat; the paint and lamps stay intact.
        vec3 sun = -frame.sunDir.xyz;
        float broad = max(0.0, dot(normalize(vNormal), sun));
        float direct = max(0.0, dot(fine, sun));
        vec3 reference = frame.ambient.rgb + broad * frame.sunColor.rgb + .055;
        vec3 change = (direct - broad) * frame.sunColor.rgb / reference;
        frost *= sqrt(clamp(1.0 + change, vec3(.65), vec3(1.35)));
    }
    return mix(paint, frost, coverage);
}

// coatWave as a solid: clothes turn every way, and a plane would streak on some.
float clothWave(vec3 p, float footprint)
{
    if (footprint >= .5) return 0.0;
    ivec3 cell = ivec3(floor(p));
    vec3 f = fract(p);
    vec3 blend = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float corner[8];
    for (int i = 0; i < 8; ++i) {
        ivec3 offset = ivec3(i & 1, (i >> 1) & 1, i >> 2);
        uvec3 at = uvec3(cell + offset);
        uint seed = scramble(at.x + scramble(at.y + scramble(at.z + 0x9e3779b9u)));
        vec3 slope = vec3((uvec3(seed) >> uvec3(0u, 10u, 20u)) & 1023u) / 511.5 - 1.0;
        corner[i] = dot(slope, f - vec3(offset));
    }
    vec4 along = mix(vec4(corner[0], corner[2], corner[4], corner[6]),
                     vec4(corner[1], corner[3], corner[5], corner[7]), blend.x);
    vec2 across = mix(along.xz, along.yw, blend.y);
    return 1.5 * mix(across.x, across.y, blend.z) * (1.0 - smoothstep(.125, .5, footprint));
}

// Powder clinging to clothes, grown in rest-pose space after the donor's ragged
// cling (world/ball.mjs): opaque flecks, and clumps only where it is caked,
// first in the creases. Between them the cloth is untouched.
vec3 coatedRider(vec3 cloth)
{
    float snow = vUv1.y;
    if (snow <= .05)
        return cloth;
    vec3 rest = vRest.xyz;
    float pixel = max(length(fwidth(rest)), 1e-5);
    float fleck = clothWave(rest * 28.0, pixel * 28.0);
    float clump = clothWave(rest * 11.0 + 13.0, pixel * 11.0) + .35 * clothWave(rest * 37.0 + 5.0, pixel * 37.0);
    // Thresholds by the noise's quantiles: flecks reach about a sixth of the
    // cloth, clumps as much again where caked, and never the whole surface.
    float over = fleck - (.60 - .40 * sqrt(clamp((snow - .05) / .95, 0.0, 1.0)));
    float lump = clump - mix(.62, .20, smoothstep(.30, .85, snow)) + .20 * vRest.w * smoothstep(.2, .6, snow);
    float depth = max(over, lump);
    float coverage = clamp(.5 + depth / max(fwidth(depth), 1e-4), 0.0, 1.0);
    // vColor carries the body's light. Snow is far whiter than cloth under it,
    // and a clump's thin rim is shaded against its crown.
    vec3 frost = vec3(.93, .96, 1.0) * (1.22 * mix(.86, 1.06, smoothstep(0.0, .18, depth)));
    return mix(cloth, frost, coverage);
}

// Smaller than the separate halo sprites. A cell's position and reflecting
// facet stay fixed in world space; only the reflected energy moves with the eye.
float crystalFlash(vec3 up, vec3 view, vec3 sun, vec2 dx, vec2 dy)
{
    const float spacing = .085;
    float footprint = max(length(dx), length(dy)) / spacing;
    if (footprint >= 1.0 || dot(up, sun) < .04 || dot(up, view) < .04)
        return 0.0;
    vec2 p = vWorld.xz / spacing;
    uvec2 cell = uvec2(ivec2(floor(p)));
    uint seed = scramble(cell.x * 0x9e3779b1u ^ cell.y * 0x85ebca77u);
    vec2 where = vec2(seed & 255u, (seed >> 8) & 255u) / 255.0;
    vec2 delta = (fract(p) - (.18 + .64 * where)) * spacing;
    float area = dx.x * dy.y - dy.x * dx.y;
    vec2 pixel = vec2(delta.x * dy.y - delta.y * dy.x, delta.y * dx.x - delta.x * dx.y);
    float radius = dot(pixel, pixel) / max(area * area, 1e-16);
    if (radius >= 2.25) return 0.0;
    vec2 tilt = vec2((seed >> 16) & 255u, seed >> 24) / 127.5 - 1.0;
    vec3 facet = normalize(up + vec3(tilt.x, 0.0, tilt.y));
    float alignment = dot(facet, normalize(sun + view));
    float flash = smoothstep(.982, 1.0, alignment);
    return flash * (1.0 - smoothstep(.08, 2.25, radius)) * (1.0 - smoothstep(.3, 1.0, footprint));
}

float fieldWeight(vec2 uv)
{
    vec2 d = abs(uv - .5);
    return 1.0 - smoothstep(.34, .48, max(d.x, d.y));
}

// Gradients resolve even the small ridges between displaced vertices. A
// positive stored height is a rise, whereas world Y increases downwards.
vec3 contactSnow(vec2 uv, inout vec2 slope, out float bend)
{
    bend = 0.0;
    float weight = fieldWeight(uv);
    if (weight <= 0.0) return vec3(0.0);
    vec4 cell = textureLod(snowField, uv, 0.0);
    float left = textureLodOffset(snowField, uv, 0.0, ivec2(-1, 0)).r;
    float right = textureLodOffset(snowField, uv, 0.0, ivec2(1, 0)).r;
    float rear = textureLodOffset(snowField, uv, 0.0, ivec2(0, -1)).r;
    float front = textureLodOffset(snowField, uv, 0.0, ivec2(0, 1)).r;
    vec2 perMeter = vec2(textureSize(snowField, 0)) * frame.snowWindow.z;
    // Compression flattens the wind crust, not the board's own edge.
    vec3 mark = vec3(cell.r * 2.0 - 256.0 / 255.0, cell.gb) * weight;
    slope *= 1.0 - .8 * smoothstep(.0, .32, mark.y);
    slope += .20 * weight * perMeter * vec2(right - left, front - rear);
    // Change of slope across one texel. A concave wall sees less sky;
    // a loose convex shoulder catches light even under the night fill.
    vec2 curvature = vec2(left + right, front + rear) - 2.0 * cell.r;
    bend = clamp(.40 * weight * dot(perMeter, curvature), -1.0, 1.0);
    return mark;
}

// Adapt the Wobble FX ground's ball/sky occlusion to the displayed deck.
// No sun direction is involved: the shadow map already handles that light.
float deckSkyLoss(vec3 up)
{
    if (draw.snowEffects.z <= 0.0 || frame.counts.z == 0)
        return 0.0;

    if (groundSeam())
        return 0.0;

    const float reach = .30;
    float loss = 0.0;
    for (int i = 0; i < frame.counts.z; ++i) {
        vec3 delta = vWorld - frame.decks[i].center.xyz;
        if (dot(delta, delta) >= frame.decks[i].center.w)
            continue;

        vec4 across = frame.decks[i].across;
        vec4 along = frame.decks[i].along;
        vec2 halfSize = vec2(across.w, along.w);
        float radius = .85 * min(halfSize.x, halfSize.y);
        vec2 inset = halfSize - radius;
        vec2 nearest = vec2(dot(delta, across.xyz), dot(delta, along.xyz));
        vec2 corner = nearest - clamp(nearest, -inset, inset);
        float cornerSquared = dot(corner, corner);
        if (cornerSquared >= (radius + reach) * (radius + reach))
            continue;
        if (cornerSquared > radius * radius)
            nearest -= corner * (1.0 - radius * inversesqrt(cornerSquared));

        vec3 toDeck = across.xyz * nearest.x + along.xyz * nearest.y - delta;
        // Signed separation follows the receiving slope; allow a little
        // intersection with the displaced powder, but not ground above it.
        float below = smoothstep(-.065, -.015, dot(up, toDeck));
        float near = 1.0 - smoothstep(.01, reach, length(toDeck));
        loss = max(loss, .78 * below * near);
    }
    return loss;
}

vec3 powderAtlasSize(sampler2D atlas)
{
    // PowderFlow::pixels packs a Z slice per sheet, with depth equal to width.
    ivec2 size = textureSize(atlas, 0);
    return vec3(size.x, size.y / size.x, size.x);
}

vec3 samplePowderAtlas(sampler2D atlas, vec3 cell, vec3 size)
{
    // Hardware filters X/Y within a sheet. Clamp to texel centers so it
    // never samples the next sheet's Y edge; blend adjacent Z sheets here.
    vec2 xy = clamp(cell.xy, vec2(.5), size.xy - .5);
    float z = clamp(cell.z - .5, 0.0, size.z - 1.0);
    float lower = floor(z);
    float upper = min(lower + 1.0, size.z - 1.0);
    vec2 scale = vec2(size.x, size.y * size.z);
    vec2 a = (xy + vec2(0.0, lower * size.y)) / scale;
    vec2 b = (xy + vec2(0.0, upper * size.y)) / scale;
    return mix(textureLod(atlas, a, 0.0).rgb, textureLod(atlas, b, 0.0).rgb, fract(z));
}

// Wobble FX powder/cloud.mjs: pastCloud. G is integrated sun transmission,
// even at empty cells under the plume. Probe .8 cells above the surface.
float pastCloud(vec3 point)
{
    if (frame.powderOrigin.w <= 0.0)
        return 1.0;
    vec3 size = powderAtlasSize(powderLight);
    vec3 cell = (point - frame.powderOrigin.xyz) * frame.powderOrigin.w;
    vec3 room = min(cell, size - cell);
    float edge = clamp(min(room.x, room.z) * .12, 0.0, 1.0);
    if (edge <= 0.0 || room.y < 0.0)
        return 1.0;
    return mix(1.0, samplePowderAtlas(powderLight, cell - vec3(0.0, .8, 0.0), size).g, edge);
}

vec3 snowSun(float direct, float broad, float transmission)
{
    vec3 soaked = broad * mix(vec3(.60, .78, 1.38), vec3(1.0), smoothstep(.0, .45, direct * transmission));
    return mix(vec3(direct), soaked, vec3(.50, .56, .64)) * transmission;
}

vec3 powderSurface(vec3 up, vec3 view, out vec3 powderLightLoss)
{
    // The broad relief is a normal field, not a second collision mesh.
    const mat2 wind = mat2(.93, -.37, .37, .93);
    vec2 q = wind * vWorld.xz / 25.6;
    vec4 ledge = texture(envTex, q);
    vec4 bank = texture(envTex, q * .397 + .31);
    float loose = draw.snowPowder;
    vec2 rise = transpose(wind) * (slopes(ledge.xy) + .46 * slopes(bank.xy));
    rise *= .72 + .65 * loose;
    vec3 mark = vec3(0.0);
    float bend = 0.0;
    if (draw.snowEffects.w > .5)
        mark = contactSnow((vWorld.xz - frame.snowWindow.xy) * frame.snowWindow.z, rise, bend);
    vec3 drift = normalize(up - vec3(rise.x, 0.0, rise.y) * abs(up.y));
    float openness = ledge.a * mix(.75, 1.0, bank.a);
    float patchiness = smoothstep(.26, .70, mix(ledge.b, bank.b, .35));
    float rough = .10 + .28 * loose + .23 * (1.0 - patchiness);
    rough = clamp(rough * (1.0 - .65 * mark.y) + .37 * mark.z, .05, .94);
    vec3 dx = dFdx(vWorld), dy = dFdy(vWorld);
    float distanceToEye = distance(frame.cameraPos.xyz, vWorld);
    float grain = 1.0 - smoothstep(14.0, 44.0, distanceToEye);
    vec3 tip = vec3(0.0);
    float pits = 1.0;
    if (grain > 0.0) {
        vec3 sides = pow(abs(drift), vec3(5.0)) * vec3(1.0, 1.6, 1.0);
        sides /= sides.x + sides.y + sides.z;
        float gaps = 0.0;
        if (sides.y > .03) {
            vec3 c = crust(vWorld.xz, dx.xz, dy.xz, rough);
            tip.xz += sides.y * c.xy;
            gaps += sides.y * c.z;
        }
        if (sides.x > .03) {
            vec3 c = crust(vWorld.zy, dx.zy, dy.zy, rough);
            tip.zy += sides.x * c.xy;
            gaps += sides.x * c.z;
        }
        if (sides.z > .03) {
            vec3 c = crust(vWorld.xy, dx.xy, dy.xy, rough);
            tip.xy += sides.z * c.xy;
            gaps += sides.z * c.z;
        }
        float closeUp = 1.0 - smoothstep(.35, .95, distanceToEye);
        float detail = grain * (.62 + .55 * patchiness) * (1.0 - 1.6 * mark.y);
        tip *= detail * (1.0 + .35 * closeUp);
        pits = mix(1.0, mix(.50 + .84 * gaps, .40 + 1.02 * gaps, closeUp), .65 * detail);
    }
    vec3 fine = normalize(drift - tip);
    vec3 sun = -frame.sunDir.xyz;
    float direct = max(0.0, dot(fine, sun));
    float broad = max(0.0, dot(drift, sun));
    float incidence = max(0.0, dot(up, sun));
    vec3 arrives = snowSun(direct, broad, 1.0);
    float toward = max(0.0, dot(-view, sun));
    float forward = .90 + 1.25 * pow(toward, 4.0);
    arrives *= forward;
    float visibleSky = openness * (1.0 - deckSkyLoss(up));
    vec3 openSky = visibleSky / (1.0 - vec3(.68, .80, .91) * (1.0 - visibleSky));
    vec3 sky = frame.ambient.rgb * openSky * mix(vec3(.64, .78, 1.06), vec3(1.0), broad);
    vec3 sunshine = frame.sunColor.rgb;
    // surfaceColor already contains slope lighting, authored shadows, lamps, AO
    // and the terrain paint weight. Apply the relative change only, so
    // additive layers contribute exactly zero where their paint weight is zero.
    vec3 reference = frame.ambient.rgb + incidence * sunshine;
    vec3 response = (sky + arrives * sunshine + .055) / (reference + .055);
    float relief = clamp(.12 * (ledge.b - .5) + .075 * (bank.b - .5) + .18 * (drift.y - fine.y), -.22, .14);
    // Translate the relative linear-light response into the course's
    // display-space vertex lighting. Less of the sky reaches a deep cut.
    // A board loads a broad, shallow bed. Resolve centimetre cuts instead
    // of waiting for the depth of a full landing. Keep the groove visible
    // under baked lamps, where perturbing the sun normal alone does nothing.
    float depth = max(0.0, -mark.x);
    float hollow = depth / (depth + .14);
    float grainLight = max(.02, (1.02 + relief) * pits);
    vec3 contactLight = mix(vec3(1.0), vec3(.59, .68, .79), hollow);
    contactLight *= (1.0 - .32 * bend) * (1.0 + .16 * mark.z);
    vec3 color = sqrt(clamp(response, vec3(.28), vec3(1.45)) * grainLight) * contactLight;

    float transmission = pastCloud(vWorld);
    float skyLoss = 0.0;
#ifdef RAY_SHADOWS
    skyLoss = staticSkyLoss(up);
#endif
    powderLightLoss = vec3(0.0);
    if (transmission < 1.0 || skyLoss > 0.0) {
        vec3 shaded = (sky * (1.0 - skyLoss) + snowSun(direct, broad, transmission) * forward * sunshine + .055)
                    / (reference + .055);
        vec3 shadedColor = sqrt(clamp(shaded, vec3(.28), vec3(1.45)) * grainLight) * contactLight;
        // Only the sky loses static visibility; the cloud attenuates sun.
        // Bound the prelit multiplier so baked lamps aren't dimmed.
        powderLightLoss = max(color - shadedColor, vec3(0.0)) * min(surfaceColor.rgb, reference * vUv1.y);
    }
    if (any(greaterThan(draw.specular.rgb, vec3(0.0))) && distanceToEye < 24.0) {
        float exposure = smoothstep(.0, .2, dot(surfaceColor.rgb - frame.ambient.rgb, vec3(.3, .5, .2)));
        float flash = crystalFlash(drift, view, sun, dx.xz, dy.xz);
        color += draw.specular.rgb * (1.6 * flash * exposure * (1.0 - smoothstep(12.0, 24.0, distanceToEye)) * transmission);
    }
    return color;
}

// Wobble FX's repeat-wrapped 96-cube in a 2D atlas. The one-texel
// gutters wrap X and Y inside each tile; blend the two Z tiles explicitly.
vec2 billowTile(float sheet, vec2 xy, vec2 tiles)
{
    return (vec2(mod(sheet, tiles.x), floor(sheet / tiles.x)) + xy) / tiles;
}

vec2 billows(vec3 point)
{
    const float size = 96.0, pitch = size + 2.0;
    vec2 tiles = vec2(textureSize(secondTex, 0)) / pitch;
    vec3 uvw = fract(point);
    float z = uvw.z * size - .5, sheet = floor(z);
    vec2 xy = (1.0 + uvw.xy * size) / pitch;
    vec2 a = billowTile(mod(sheet, size), xy, tiles);
    vec2 b = billowTile(mod(sheet + 1.0, size), xy, tiles);
    return mix(textureLod(secondTex, a, 0.0).rg, textureLod(secondTex, b, 0.0).rg, fract(z));
}

float bumps(vec3 point)
{
    return .42 * billows(point * .85).r + .33 * billows(point * 2.1).g + .25 * billows(point * 5.9).g;
}

float scattering(float cosine, float g)
{
    return (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * cosine, 1.5);
}

float dustOnSheet(vec2 uv, vec2 weight)
{
    // Decode each corner before filtering. Filtering the square roots first
    // would give an isolated corner only 1/8 of its density at the midpoint.
    vec4 roots = textureGather(baseTex, uv);
    vec4 density = roots * roots;
    vec2 rows = mix(density.wx, density.zy, weight.x);
    return mix(rows.x, rows.y, weight.y);
}

float powderDust(vec3 cell, vec3 size)
{
    const float maxDensity = 4.0; // RGBA8 stores sqrt(density / maxDensity).
    vec2 xy = clamp(cell.xy - .5, vec2(0.0), size.xy - 1.0);
    vec2 lowerXY = min(floor(xy), size.xy - 2.0);
    vec2 weight = xy - lowerXY;
    float z = clamp(cell.z - .5, 0.0, size.z - 1.0);
    float lower = floor(z), upper = min(lower + 1.0, size.z - 1.0);
    vec2 atlas = vec2(size.x, size.y * size.z);
    // Gather from the middle of the selected 2x2 block, not the shading
    // coordinate. Even at a texel center, UV rounding cannot select the
    // previous footprint or cross a sheet edge with the non-power-of-two atlas.
    vec2 gatherAt = lowerXY + 1.0;
    float a = dustOnSheet((gatherAt + vec2(0.0, lower * size.y)) / atlas, weight);
    float b = dustOnSheet((gatherAt + vec2(0.0, upper * size.y)) / atlas, weight);
    return maxDensity * mix(a, b, fract(z));
}

vec2 powderStretchTexel(ivec2 texel)
{
    // RG and BA each store one little-endian, biased signed displacement.
    vec4 bytes = round(texelFetch(snowField, texel, 0) * 255.0);
    return (bytes.rb + 256.0 * bytes.ga - 32768.0) * (1.0 / 4096.0);
}

vec2 stretchOnSheet(ivec2 texel, vec2 weight)
{
    vec2 first = mix(powderStretchTexel(texel),
                     powderStretchTexel(texel + ivec2(1, 0)), weight.x);
    vec2 next = mix(powderStretchTexel(texel + ivec2(0, 1)),
                    powderStretchTexel(texel + ivec2(1, 1)), weight.x);
    return mix(first, next, weight.y);
}

vec2 sampleStretchPanel(ivec2 texel, int height, vec3 weight)
{
    return mix(stretchOnSheet(texel, weight.xy),
               stretchOnSheet(texel + ivec2(0, height), weight.xy), weight.z);
}

void samplePowderStretch(vec3 cell, vec3 size, out vec3 a, out vec3 b)
{
    // Cell centers sit at .5. Keep both corners inside the panel and decode
    // each texel before blending; filtering normalized bytes loses precision.
    vec3 centered = clamp(cell - .5, vec3(0.0), size - 1.0);
    ivec3 lower = ivec3(min(floor(centered), size - 2.0));
    vec3 weight = centered - vec3(lower);
    int height = int(size.y);
    ivec2 texel = ivec2(lower.x, lower.y + height * lower.z);
    ivec2 panel = ivec2(int(size.x), 0);
    vec2 axy = sampleStretchPanel(texel, height, weight);
    vec2 az_bx = sampleStretchPanel(texel + panel, height, weight);
    vec2 byz = sampleStretchPanel(texel + 2 * panel, height, weight);
    a = vec3(axy, az_bx.x);
    b = vec3(az_bx.y, byz);
}

float powderSunVisibility(vec3 sun)
{
    // Wobble clouds receive the sun's geometry shadows as well as their
    // own extinction. Sample at the dust position without a surface normal.
    float visible = 1.0;
    if (frame.sunColor.w > .5) {
        vec4 clip = frame.lightViewProj * vec4(vWorld, 1.0);
        vec3 p = clip.xyz / clip.w * .5 + .5;
        p.y = 1.0 - p.y;
        if (all(greaterThanEqual(p, vec3(0.0))) && all(lessThanEqual(p, vec3(1.0)))) {
            p.z -= frame.shadowParams.z * frame.shadowParams.y;
            float texel = frame.shadowParams.x;
            float open = 0.0;
            for (int y = 0; y < 2; ++y)
                for (int x = 0; x < 2; ++x)
                    open += textureLod(shadowMap, p + vec3((vec2(x, y) - .5) * texel, 0.0), 0.0);
            vec2 edge = abs(p.xy - .5) * 2.0;
            visible = mix(open * .25, 1.0, smoothstep(.9, 1.0, max(edge.x, edge.y)));
        }
    }
#ifdef RAY_SHADOWS
    if (visible > 0.0)
        visible = min(visible, staticVisibility(sun));
#endif
    return visible;
}

float powderRayStep(vec3 uvw, vec3 direction, float reach, vec3 powderExtent)
{
    float metresPerDepth = reach / vViewDepth;
    float full = vUv1.y * metresPerDepth;
    vec3 farther = mix(uvw, 1.0 - uvw, greaterThan(direction, vec3(0.0)));
    vec3 inverse = powderExtent / max(abs(direction), vec3(1e-8));
    bvec3 crosses = notEqual(direction, vec3(0.0));
    vec3 before = mix(vec3(full), (1.0 - farther) * inverse, crosses);
    vec3 after = mix(vec3(full), farther * inverse, crosses);
    float nearClip = frame.proj[3][2] / (frame.proj[2][2] - 1.0);
    float farClip = frame.proj[3][2] / (frame.proj[2][2] + 1.0);
    float entry = min(min(before.x, min(before.y, before.z)), (vViewDepth - nearClip) * metresPerDepth);
    float exit = min(min(after.x, min(after.y, after.z)), (farClip - vViewDepth) * metresPerDepth);

    // Split at the midpoint to each neighbouring sample on the ray. With no
    // neighbour that side, use the whole partial interval up to the boundary.
    // This keeps the represented length from changing as a slice crosses it.
    return (entry < full ? max(0.0, entry) : .5 * full) + (exit < full ? max(0.0, exit) : .5 * full);
}

// Wobble FX powder/cloud.mjs. Integrate in view slices so real course
// depth clips the volume at the rider, board, trees and the ground.
vec4 powderVolume()
{
    const float extinction = 9.0; // optical depth per metre at unit dust density
    vec3 uvw = clamp(vec3(vUv0, vUv1.x), 0.0, 1.0);
    vec3 size = powderAtlasSize(baseTex);
    // Slice UVs cover the full field. A negative scale suppresses only
    // the shadow on the ground, not the extinction through the cloud.
    vec3 powderExtent = size * (1.0 / abs(frame.powderOrigin.w));
    vec3 cell = uvw * size;
    vec3 inside = min(uvw, 1.0 - uvw) * powderExtent;
    float dust = powderDust(cell, size) * smoothstep(.0, .55, min(inside.x, inside.z));
    // For dust < .8, the shape term below can only reduce the density:
    // (.8 + (dust - .8) / left) <= dust. Even at maximum shape, .0195
    // times its smoothstep is < .002. Skip both stretch and noise lookups.
    if (dust <= .0195) discard;
    // Two advected fields fade out in turn before their 0.75 s resets.
    vec2 turns = fract(vec2(draw.snowEffects.y / 75.0) + vec2(.0, .5));
    vec2 part = 1.0 - abs(turns * 2.0 - 1.0);
    vec3 stretchA, stretchB;
    samplePowderStretch(cell, size, stretchA, stretchB);
    // The course is Y-down; the reference's noise coordinates are Y-up.
    const vec3 yUp = vec3(1.0, -1.0, 1.0);
    vec3 a = (vWorld + stretchA) * yUp + .43;
    vec3 b = (vWorld + stretchB) * yUp;
    float shape = .40 + (dot(part, vec2(bumps(a), bumps(b))) - .40) / length(part);
    float left = clamp(.5 + (shape - .40) * 3.3, .04, 1.);
    float density = clamp((dust - (1.0 - left) * .80) / left, 0.0, 4.0) * smoothstep(.0, .10, dust);
    if (density <= .002) discard;
    vec3 sunward = -frame.sunDir.xyz;
    vec2 transmission = samplePowderAtlas(baseTex, cell, size).gb;
    float folds = max(.0, bumps((part.x > part.y ? a : b) + sunward * yUp * .07) - .30);
    float through = max(1e-4, transmission.x) * exp(-folds * min(1.0, dust) * 2.4 * extinction * .22);
    vec3 ray = vWorld - frame.cameraPos.xyz;
    float reach = length(ray);
    ray /= reach;
    float c = dot(ray, sunward);
    float bounce = 1.0, strength = .25, scattered = 0.0;
    for (int k = 0; k < 4; ++k) {
        float phase = mix(scattering(c, .74 * bounce), scattering(c, -.2 * bounce), .24);
        scattered += strength * min(5.5, phase) * pow(through, bounce);
        bounce *= .42;
        strength *= .62;
    }
    // Course lights are display-space colors. As on the enhanced surface,
    // apply scattering and sky attenuation in linear light before returning
    // to the display-space framebuffer. Alpha remains optical coverage.
    vec3 sun = frame.sunColor.rgb * frame.sunColor.rgb;
    sun = mix(sun, vec3(dot(sun, vec3(.33))), .30);
    vec3 sky = frame.ambient.rgb * frame.ambient.rgb;
    vec3 light = sun * (scattered * powderSunVisibility(sunward)) + sky * mix(1.10, 1.75, transmission.y);
    float stride = powderRayStep(uvw, ray, reach, powderExtent);
    return vec4(sqrt(light), 1.0 - exp(-density * extinction * stride));
}

void main()
{
    if (draw.snowEffects.x < -.5) {
        vec4 plume = powderVolume() * draw.color * vColor;
        plume.rgb *= frame.tint.rgb;
        // The donor composites in HDR; our slices blend into RGBA8. Roll
        // highlights into its headroom without clipping channels to white.
        const float knee = .75;
        float peak = max(max(plume.r, plume.g), plume.b);
        if (peak > knee) {
            float excess = peak - knee;
            float displayPeak = knee + excess / (1.0 + excess / (1.0 - knee));
            plume.rgb *= displayPeak / peak;
        }
        outColor = plume;
        return;
    }

    readSurface();
    bool powder = draw.snowPowder > 0.0;
    vec3 powderLightLoss = vec3(0.0);
    vec4 tex = powder ? vec4(powderSurface(normalize(surfaceNormal), normalize(frame.cameraPos.xyz - vWorld), powderLightLoss), 1.0)
                      : sampleMip(baseTex, vUv0);
    if (draw.snowEffects.x > .5) {
        // Retain the distant strip, but don't draw a second cut over the
        // actual trench. Age from the contact tick, never wall time.
        float age = max(0.0, draw.snowEffects.y - vUv1.x) * .01;
        float near = fieldWeight((vWorld.xz - frame.snowWindow.xy) * frame.snowWindow.z);
        tex.a *= (1.0 - near) * (1.0 - smoothstep(110.0, 120.0, age))
                 * max(0.0, 1.0 - age * frame.snowWindow.w * 1.4);
    }
    if (draw.snowEffects.z < 0.0)
        tex.rgb = coatedDeck(tex.rgb);
    if (draw.snowEffects.w < -.5)
        tex.rgb = coatedRider(tex.rgb);

#ifdef RAY_SHADOWS
    vec4 indirect = vec4(0.0), glossy = vec4(0.0);
    bool ground = draw.snowEffects.z > .5;
    // Course and rider reflections are separate additive EyeSphere or
    // EyeNormal passes using baseTex, not the generic envTex path.
    bool mapped = draw.flags0.w == BLEND_SUM && (draw.flags1.y == 1 || draw.flags1.y == 2);
    bool snow = draw.snowEffects.z > 1.5;
    bool bounce = ground && frame.secondaryRays.x > 0;
    bool reflectWorld = frame.secondaryRays.y > 0 &&
                        (snow || mapped || (draw.flags1.z != 0 && draw.params.x > 0.0));
    if (bounce || reflectWorld) {
        vec3 up = normalize(surfaceNormal);
        float paint = ground ? vUv1.y : 1.0;
        if (bounce)
            indirect = gatherLight(up, up, true, false, frame.secondaryRays.x, paint > 0.0 ? .25 : 0.0);
        if (reflectWorld) {
            vec3 eye = normalize(frame.cameraPos.xyz - vWorld);
            if (!ground && dot(up, eye) < 0.0)
                up = -up;
            float amount = .65;
            if (snow) {
                float facing = dot(up, eye);
                float lit = dot(surfaceColor.rgb, vec3(.3, .5, .2)) / max(paint, .001);
                amount = .12 * smoothstep(.0, .2, lit) * (1.0 - smoothstep(.0, .65, facing));
                if (facing <= 0.0 || paint <= 0.0)
                    amount = 0.0;
            }
            glossy = gatherLight(up, reflect(-eye, up), ground, true, frame.secondaryRays.y, amount);
        }
        // Keep the face derivative out of the filter's inputs and both
        // derivatives in uniform control flow, before any alpha discard.
        if (ground && groundSeam()) {
            indirect = vec4(0.0);
            glossy = vec4(0.0);
        }
        if (mapped)
            tex.rgb = transferLight(tex.rgb, glossy, vec3(1.0));
    }
#endif
    tex *= draw.color;
    vec4 base = tex * surfaceColor;
    if (draw.flags1.x != 0) {
        vec4 s = sampleMip(secondTex, vUv1);
        if (draw.flags1.x == 2)
            base.rgb = mix(base.rgb, s.rgb, s.a);
        else {
            tex *= s;
            base *= s;
        }
    }
    if (draw.flags0.w == BLEND_PREMULTIPLIED) {
        // Grains arrive fully shaded. Only fogged layers need the eye ray.
        outColor = base;
        if (draw.flags0.z != 0)
            outColor.rgb = sceneFog(base.rgb, normalize(frame.cameraPos.xyz - vWorld), base.a);
        return;
    }
    // Evaluate the geometric seam test before any fragment discards.
    float plainSkyLoss = 0.0;
    if (!powder && draw.snowEffects.z > 0.0) {
        vec3 up = normalize(surfaceNormal);
        plainSkyLoss = deckSkyLoss(up);
#ifdef RAY_SHADOWS
        plainSkyLoss += (1.0 - plainSkyLoss) * staticSkyLoss(up);
#endif
    }
    if ((draw.flags0.x == 1 && base.a < draw.params.y) || (draw.flags0.x == 2 && base.a == 0.0))
        discard;

    vec3 N = normalize(surfaceNormal);
    if (!gl_FrontFacing)
        N = -N;
    vec3 V = normalize(frame.cameraPos.xyz - vWorld);
    vec3 rgb = base.rgb;
    if (powder)
        rgb -= powderLightLoss * draw.color.rgb;
    if (plainSkyLoss > 0.0) {
        // Textured ground has its lights baked together. Subtract the sky's
        // paint-weighted share, leaving the baked sun and lamps in place.
        vec3 sky = tex.rgb * max(frame.ambient.rgb, vec3(0.0)) * vUv1.y;
        rgb -= plainSkyLoss * min(rgb, sky);
    }
#ifdef RAY_SHADOWS
    if (ground) {
        // Apply paint coverage exactly once, including the additive pass.
        rgb = transferLight(rgb, indirect, min(tex.rgb, vec3(1.0)) * vUv1.y);
        rgb = transferLight(rgb, glossy, vec3(vUv1.y));
    }
#endif

    if (draw.flags0.y != 0) {
        vec3 L = -frame.sunDir.xyz;
        float ndl = dot(N, L);
        float power = max(draw.specular.w, 1.0);
        vec3 diffuse = vec3(0.0);
        vec3 spec = vec3(0.0);
        if (ndl > 0.0) {
            // Port sun shadows (tint.w > 0) darken after lighting below: lit level meshes saturate under the sun.
            float sh = frame.tint.w > 0.0 ? 1.0 : sunShadow(N, L);
            diffuse += frame.sunColor.rgb * ndl * sh;
            spec += frame.sunColor.rgb * pow(max(dot(N, normalize(L + V)), 0.0), power) * sh;
        }
        for (int i = 0; i < frame.counts.x; ++i) {
            vec3 d = frame.pointPos[i].xyz - vWorld;
            float dist = length(d);
            vec3 Lp = d / max(dist, 1e-4);
            float att = clamp(1.0 - dist / frame.pointPos[i].w, 0.0, 1.0);
            att *= att;
            float nl = dot(N, Lp);
            if (nl > 0.0) {
                diffuse += frame.pointColor[i].rgb * att * nl;
                spec += frame.pointColor[i].rgb * att * pow(max(dot(N, normalize(Lp + V)), 0.0), power);
            }
        }
        if (draw.params2.w > 0.5) // pre-lit + lights: emissive = diffuse = vertex colour, no ambient
            rgb = tex.rgb * min(vColor.rgb * (vec3(1.0) + diffuse), vec3(1.0));
        else
            rgb *= min(frame.ambient.rgb * draw.params.z + diffuse * draw.params.w, vec3(1.0));
        rgb += draw.specular.rgb * spec;
    }

    if (draw.flags1.z != 0) {
        vec2 euv = vEnvUv; // D3D camera-space reflection vector used directly; the sampler wraps.
        if (draw.flags1.z != 2) {
            // Sphere map lookup with the view-space reflection vector (classic GL_SPHERE_MAP, v = 0 at top).
            vec3 R = mat3(frame.view) * reflect(-V, N);
            float m = max(2.0 * sqrt(R.x * R.x + R.y * R.y + (R.z + 1.0) * (R.z + 1.0)), 1e-5);
            euv = vec2(R.x / m + 0.5, 0.5 - R.y / m);
        }
        vec3 environment = textureLod(envTex, euv, 0.0).rgb;
#ifdef RAY_SHADOWS
        environment = transferLight(environment, glossy, vec3(1.0));
#endif
        if (draw.flags1.z == 2)
            rgb = mix(rgb, environment, draw.params.x);
        else
            rgb += environment * draw.params.x;
    }

    // Port time of day: pre-lit colours (no lights, or vertexColorLit) carry baked daylight and are scaled by the
    // tint. Port sun shadows darken every receiver by tint.w in the shadow map. Headlights light every receiver.
    if (draw.flags0.w != BLEND_ADDITIVE && draw.flags0.w != BLEND_SUM &&
        draw.flags0.w != BLEND_MODULATE && draw.flags0.w != BLEND_INVERSE_MODULATE) {
        if (draw.flags0.y == 0 || draw.params2.w > 0.5)
            rgb *= frame.tint.rgb;
        if (draw.flags1.w != 0 && frame.tint.w > 0.0) {
            float visibility = sunShadow(N, -frame.sunDir.xyz);
#ifdef RAY_SHADOWS
            // Do not darken twice where the two sets of casters overlap.
            if (visibility > 0.0)
                visibility = min(visibility, staticVisibility(-frame.sunDir.xyz));
#endif
            rgb *= 1.0 - frame.tint.w * (1.0 - visibility);
        }
        if (draw.flags1.w != 0 && frame.counts.y > 0)
            rgb += base.rgb * spotLight(N);
    }

    outColor = vec4(sceneFog(rgb, V, 1.0), base.a);
}

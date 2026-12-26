#version 450
#ifdef RAY_SHADOWS
#extension GL_EXT_ray_query : require
layout(set = 0, binding = 2) uniform accelerationStructureEXT staticWorld;
#endif
// Shared by both backends (Vulkan: glslc --target-env=vulkan1.3 predefines VULKAN).
// Equations are specified in docs/RENDERING.md; keep both in sync.
#ifdef VULKAN
#define BIND(s, b, g) set = s, binding = b
#else
#define BIND(s, b, g) binding = g
#endif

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
} draw;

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

layout(location = 0) out vec4 outColor;

const int BLEND_ADDITIVE = 3;
const int BLEND_MODULATE = 4;
const int BLEND_SUM = 6;
const int BLEND_INVERSE_MODULATE = 7;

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
#ifdef VULKAN
    p.y = 1.0 - p.y; // the shadow pass was rasterised with the Vulkan y flip
#endif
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

#ifdef RAY_SHADOWS
// One hard visibility ray. Stop at the first opaque triangle; there are
// no procedural primitives or alpha cutouts in this acceleration structure.
float staticVisibility(vec3 L)
{
    float fade = smoothstep(160.0, 200.0, vViewDepth);
    if (fade >= 1.0)
        return 1.0;
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, staticWorld, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
                          0xff, vWorld, 0.025, L, 160.0);
    rayQueryProceedEXT(ray);
    return rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : fade;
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

vec3 mountainFog(vec3 rgb, vec3 toEye)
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
    return throughFog(rgb, min(air, vec3(1.0)), transmission);
}

void main()
{
    vec4 tex = sampleMip(baseTex, vUv0) * draw.color;
    vec4 base = tex * vColor;
    if (draw.flags1.x != 0) {
        vec4 s = sampleMip(secondTex, vUv1);
        if (draw.flags1.x == 2)
            base.rgb = mix(base.rgb, s.rgb, s.a);
        else {
            tex *= s;
            base *= s;
        }
    }
    if ((draw.flags0.x == 1 && base.a < draw.params.y) || (draw.flags0.x == 2 && base.a == 0.0))
        discard;

    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing)
        N = -N;
    vec3 V = normalize(frame.cameraPos.xyz - vWorld);
    vec3 rgb = base.rgb;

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
        vec3 R = mat3(frame.view) * reflect(-V, N);
        if (draw.flags1.z == 2) {
            // D3D camera-space reflection vector (per vertex, vEnvUv) used directly as (u, v); the sampler wraps.
            rgb = mix(rgb, textureLod(envTex, vEnvUv, 0.0).rgb, draw.params.x);
        } else {
            // Sphere map lookup with the view-space reflection vector (classic GL_SPHERE_MAP, v = 0 at top).
            float m = max(2.0 * sqrt(R.x * R.x + R.y * R.y + (R.z + 1.0) * (R.z + 1.0)), 1e-5);
            vec2 euv = vec2(R.x / m + 0.5, 0.5 - R.y / m);
            rgb += textureLod(envTex, euv, 0.0).rgb * draw.params.x;
        }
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

    // FogMode: the panorama takes course fog but has no terrain depth
    // for mountain mist or the additional haze layer.
    const int FOG_ALL = 2;
    if (draw.flags0.z == FOG_ALL && frame.fogParams.w > 0.5)
        rgb = mountainFog(rgb, V);
    if (draw.flags0.z != 0 && frame.fogParams.z > 0.5) {
        float f = clamp((frame.fogParams.y - vViewDepth) / (frame.fogParams.y - frame.fogParams.x), 0.0, 1.0);
        rgb = throughFog(rgb, frame.fogColor.rgb, f);
    }
    if (draw.flags0.z == FOG_ALL && frame.haze.a > 0.0) {
        float amount = frame.haze.a * clamp((vViewDepth - 30.0) / 270.0, 0.0, 1.0);
        rgb = throughFog(rgb, frame.haze.rgb, 1.0 - amount);
    }
    outColor = vec4(rgb, base.a);
}

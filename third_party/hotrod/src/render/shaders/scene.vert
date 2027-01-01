#version 450
// Shared by both backends: OpenGL compiles it as-is, Vulkan with glslc --target-env=vulkan1.3
// (which predefines VULKAN). Both use zero-to-one depth. GL clip control handles the Y flip.
// Equations/layouts: docs/RENDERING.md.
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
    vec4 cameraPos;    // xyz
    vec4 ambient;      // rgb
    vec4 sunDir;       // xyz normalised, pointing away from the light
    vec4 sunColor;     // rgb, w = 1 when the shadow map is valid
    vec4 fogColor;     // rgb
    vec4 fogParams;    // x start, y end, z = 1 when fog enabled (end > start)
    vec4 shadowParams; // x 1/shadowMapSize, y constant bias, z slope bias (map depth), w normal offset (world)
    ivec4 counts;      // x point lights, y spot lights, z deck occluders
    vec4 pointPos[8];  // xyz position, w range
    vec4 pointColor[8];
    vec4 tint;         // rgb time-of-day tint of pre-lit colours, w shadow strength on pre-lit receivers
    vec4 spotPos[16];   // xyz position, w range
    vec4 spotDir[16];   // xyz direction, w cos outer
    vec4 spotColor[16]; // rgb, w cos inner
    vec4 haze;
    vec4 snowWindow;
    DeckOccluder decks[16];
    vec4 powderOrigin;
    ivec4 secondaryRays;
} frame;

layout(std140, BIND(1, 0, 1)) uniform DrawUBO {
    mat4 model;
    mat4 normalMat;  // transpose(inverse(model)), upper 3x3 used
    vec4 color;
    vec4 specular;   // rgb colour, w power
    vec4 params;     // x envAmount, y alphaRef, zw ambient/diffuse scales
    ivec4 flags0;    // x alphaTest, y lit, z fog, w BlendMode
    ivec4 flags1;    // x second layer, y texture coordinates, z env mapping, w receiveShadow
    vec4 params2;    // mipBias, minMipLevel, mipFilter (0 Linear, 1 Point, 2 None), vertexColorLit
    vec2 baseOffset;
    float atInfinity;
    float snowPowder;
    vec4 snowEffects;
} draw;

layout(BIND(1, 4, 4)) uniform sampler2D snowField;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv0;
layout(location = 3) in vec2 inUv1;
layout(location = 4) in vec4 inColor; // RGBA8 UNORM

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec2 vUv0;
layout(location = 3) out vec2 vUv1;
layout(location = 4) out vec4 vColor;
layout(location = 5) out float vViewDepth;
layout(location = 6) out vec2 vEnvUv; // ReflectionLerp: per-vertex camera-space reflection (D3D TCI), xy
layout(location = 7) out vec4 vRest;  // rider snow: rest-pose metres so patches stay on the cloth, w the creases

const int BLEND_SUM = 6;

void main()
{
    vec3 position = inPos;
    vec2 uv0 = inUv0;
    if (draw.flags1.y == 3) {
#ifdef VULKAN
        int corner = gl_VertexIndex;
#else
        int corner = gl_VertexID;
#endif
        bool right = corner == 1 || corner == 2;
        bool top = corner >= 2;
        vec3 halfUp = vec3(inUv0, inUv1.x);
        position += right ? inNormal : -inNormal;
        position += top ? halfUp : -halfUp;
        uv0 = vec2(right, top);
    }
    vRest = vec4(0.0);
    if (draw.snowEffects.w < -.5) {
        // CoatSkin::rest_texels.
        vec4 texel = texelFetch(snowField, ivec2(int(inUv1.x + .5), 0), 0);
        vRest = vec4(texel.rgb * 2.55, texel.a);
    }
    vec4 world = draw.model * vec4(position, 1.0);
    if (draw.snowEffects.w > .5 && inUv1.x > 0.0) {
        vec2 uv = (world.xz - frame.snowWindow.xy) * frame.snowWindow.z;
        float border = max(abs(uv.x - .5), abs(uv.y - .5));
        float height = textureLod(snowField, uv, 0.0).r * 255.0 - 128.0;
        float rise = .20 * height / (height < 0.0 ? 128.0 : 127.0);
        world.y -= rise * inUv1.x * (1.0 - smoothstep(.34, .48, border));
    }
    vec4 viewPos = frame.view * world;
    vWorld = world.xyz;
    vNormal = mat3(draw.normalMat) * inNormal;
    vUv0 = uv0 + draw.baseOffset;
    vUv1 = inUv1;
    vColor = inColor;
    vViewDepth = -viewPos.z;
    vEnvUv = vec2(0.0);
    // Animated banners transform positions separately from the local normals.
    if (draw.flags1.y == 2) {
        vUv0 = 0.5 + 0.5 * (mat3(frame.view) * inNormal).xy;
        // Envi2 shader 0x0100a033 replaces the cloth's vertex light.
        // Keep the reflection's own tint and opacity in draw.color.
        if (draw.flags0.y == 0 && draw.flags0.w == BLEND_SUM)
            vColor = vec4(1.0);
    }
    if (draw.flags1.y == 1 || draw.flags1.z == 2) {
        vec3 n = normalize(mat3(frame.view) * vNormal);
        vec3 r = reflect(normalize(viewPos.xyz), n);
        vEnvUv = r.xy; // D3D TCI_CAMERASPACEREFLECTIONVECTOR
        // srEnvironmentMapper generates top-down UVs before interpolation.
        if (draw.flags1.y == 1)
            vUv0 = 0.5 + r.xy / max(2.0 * length(r + vec3(0.0, 0.0, 1.0)), 1e-6);
    }
    gl_Position = frame.proj * viewPos;
    if (draw.atInfinity != 0.0)
        gl_Position.z = gl_Position.w;
#ifdef VULKAN
    gl_Position.y = -gl_Position.y;
#endif
    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;
}

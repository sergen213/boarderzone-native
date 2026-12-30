#version 450
// The world snapshot uses the game's display-space RGB, not HDR radiance.
// Keep all sampling local to this submission so a camera cut needs no reset.
#ifdef VULKAN
layout(set = 1, binding = 1) uniform sampler2D world;
layout(push_constant) uniform PostPC {
#else
layout(binding = 0) uniform sampler2D world;
layout(std140, binding = 2) uniform PostPC {
#endif
    vec4 effects; // x = bloom, y = automatic exposure
} pc;

layout(location = 0) out vec4 outColor;

float luminance(vec3 c)
{
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 highlight(vec2 uv, float level)
{
    vec3 light = textureLod(world, uv, level).rgb;
    light *= light;
    return light * smoothstep(0.26, 0.68, luminance(light));
}

vec3 glow(vec2 uv, vec2 texel, float level)
{
    // Interpolate four nearby highlights at this scale. Threshold before
    // combining the taps so a lamp can spill into a darker neighbour.
    vec2 d = texel * exp2(level) * 0.75;
    return 0.25 * (highlight(uv + vec2(d.x, d.y), level) + highlight(uv - vec2(d.x, d.y), level) +
                   highlight(uv + vec2(d.x, -d.y), level) + highlight(uv - vec2(d.x, -d.y), level));
}

void main()
{
    vec2 texel = 1.0 / vec2(textureSize(world, 0));
    vec4 source = texelFetch(world, ivec2(gl_FragCoord.xy), 0);
    vec3 light = source.rgb * source.rgb;
    if (pc.effects.y > 0.5) {
        // Meter the unmodified scene, excluding HUD, using the 1x1 level.
        // A bounded, white-preserving curve keeps bright snow legible.
        vec3 mean = textureLod(world, vec2(0.5), float(textureQueryLevels(world) - 1)).rgb;
        float exposure = clamp(0.32 / (0.14 + luminance(mean * mean)), 0.70, 1.60);
        light = light * exposure / (1.0 + light * (exposure - 1.0));
    }
    if (pc.effects.x > 0.5) {
        vec2 uv = gl_FragCoord.xy * texel;
        vec3 bloom = 0.09 * glow(uv, texel, 1.0) + 0.06 * glow(uv, texel, 2.0) +
                     0.03 * glow(uv, texel, 4.0);
        light += bloom * (1.0 - light);
    }
    outColor = vec4(sqrt(light), source.a);
}

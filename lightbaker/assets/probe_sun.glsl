#ifndef LIGHTBAKER_PROBE_SUN
#define LIGHTBAKER_PROBE_SUN

uniform sampler2D probe_sun_texture;
uniform probe_sun_uniforms
{
    vec4 probe_sun_u;
    vec4 probe_sun_v;
    vec4 probe_sun_depth;
    vec4 probe_sun_radiance; // RGB times intensity, W = inverse resolution or zero
};

float lightbaker_sun_compare(vec2 uv, float depth)
{
    // UNORM16, high byte in R. Compare before filtering so a depth
    // discontinuity cannot invent a blocker between two surfaces.
    vec2 bytes = texture(probe_sun_texture, uv).rg;
    return step(depth, dot(bytes, vec2(256.0, 1.0) / 257.0));
}

float lightbaker_sun_visibility(vec3 position)
{
    vec4 p = vec4(position, 1.0);
    vec2 uv = vec2(dot(probe_sun_u, p), dot(probe_sun_v, p));
    float depth = dot(probe_sun_depth, p);
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) ||
        depth < 0.0 || depth > 1.0)
        return 0.0;

    float texel = probe_sun_radiance.w;
    vec2 pixel = uv / texel - 0.5;
    vec2 base = (floor(pixel) + 0.5) * texel;
    vec2 weight = fract(pixel);
    // Offset by two quantization steps and a fraction of a projected texel.
    depth -= 2.0 / 65535.0 + 0.15 * texel;
    float a = lightbaker_sun_compare(base, depth);
    float b = lightbaker_sun_compare(base + vec2(texel, 0.0), depth);
    float c = lightbaker_sun_compare(base + vec2(0.0, texel), depth);
    float d = lightbaker_sun_compare(base + vec2(texel), depth);
    return mix(mix(a, b, weight.x), mix(c, d, weight.x), weight.y);
}

PBRLightContribution lightbaker_probe_direct(MaterialInfo material, PBRSurface surface)
{
    // Match the static lightmap integrator's diffuse convention (color * intensity * N.L).
    // Only the specular lobe uses the live PBR BRDF.
    vec3 to_sun = -normalize(probe_sun_depth.xyz);
    float cosine = max(dot(surface.worldNormal, to_sun), 0.0);
    float visibility = cosine > 0.0 ? lightbaker_sun_visibility(surface.worldPosition) : 0.0;
    PBRLightSample sun;
    sun.direction = world_to_view_dir(to_sun, var_view);
    sun.radiance = probe_sun_radiance.rgb * visibility;
    PBRLightContribution result = pbr_evaluate_light(material, surface, sun);
    result.diffuse = material.diffuseColor * sun.radiance * cosine;

    // The collection can still contain the baked sun. Keep other highlights
    // but do not add a second, unshadowed highlight for that same direction.
    int count = light_count();
    for (int i = 0; i < MAX_LIGHT_COUNT; ++i)
    {
        if (i >= count)
            break;
        PBRLightSample light;
        sample_light(i, surface.position, var_view, light.direction, light.radiance);
        if (int(lights[i].params.x) == LIGHT_DIRECTIONAL && dot(light.direction, sun.direction) > 0.9999)
            continue;
        result.specular += pbr_evaluate_light(material, surface, light).specular;
    }
    return result;
}

#endif

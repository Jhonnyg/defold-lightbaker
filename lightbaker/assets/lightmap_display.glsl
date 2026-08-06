// The Editor cannot run the project's HDR render script in its scene view.
// Preview atlases therefore store exposure-scaled irradiance with a reversible
// Reinhard encoding. Decode it, apply material albedo in linear lighting space,
// then use the same ACES curve as the runtime fullscreen pass.
const float LIGHTBAKER_PREVIEW_EXPOSURE = 0.35;

vec3 lightbaker_decode_preview(vec3 encoded)
{
    // The encoder never emits one, but guard filtered/quantized texture values.
    return encoded / max(vec3(1.0 / 255.0), vec3(1.0) - encoded);
}

vec3 lightbaker_tone_map_aces(vec3 color)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) /
                 (color * (c * color + d) + e), 0.0, 1.0);
}

vec3 lightbaker_prepare_baked(vec3 sample_color, float preview_encoded)
{
    return preview_encoded > 0.5
        ? lightbaker_decode_preview(sample_color)
        : sample_color;
}

vec3 lightbaker_prepare_dynamic(vec3 dynamic_light, float preview_encoded)
{
    return preview_encoded > 0.5
        ? dynamic_light * LIGHTBAKER_PREVIEW_EXPOSURE
        : dynamic_light;
}

vec3 lightbaker_finish_surface(vec3 linear_surface, float preview_encoded)
{
    return preview_encoded > 0.5
        ? lightbaker_tone_map_aces(linear_surface)
        : linear_surface;
}

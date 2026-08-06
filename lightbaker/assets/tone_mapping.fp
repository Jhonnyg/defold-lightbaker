#version 140

in mediump vec2 var_texcoord0;
out vec4 out_fragColor;

uniform sampler2D scene_color;

uniform tone_mapping_uniforms
{
    // x is a linear exposure multiplier. The remaining components are
    // reserved for future display-transform controls.
    vec4 tone_mapping_params;
};

vec3 tone_map_aces(vec3 color)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) /
                 (color * (c * color + d) + e), 0.0, 1.0);
}

void main()
{
    vec3 linear_hdr = texture(scene_color, var_texcoord0).rgb;
    out_fragColor = vec4(tone_map_aces(linear_hdr * tone_mapping_params.x), 1.0);
}

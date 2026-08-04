#version 140

in vec4 var_position;
in vec3 var_normal;
in vec3 var_world_normal;
in vec2 var_texcoord0;
in mat4 var_view;
out vec4 out_fragColor;

uniform sampler2D tex0;

uniform probe_uniforms
{
    // x: 0 dynamic only, 1 probes only, 2 dynamic + probes.
    // y: 0 solid base_color, 1 tex0 multiplied by base_color.
    // z: display exposure; values <= 0 retain the legacy 1.0 exposure.
    // w: 0 linear output, 1 ACES-style filmic tone mapping.
    vec4 probe_params;
    vec4 probe_sh_r;
    vec4 probe_sh_g;
    vec4 probe_sh_b;
    vec4 base_color;
};

#define MAX_LIGHT_COUNT 8
#include "/builtins/materials/lighting.glsl"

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
    vec3 dynamic_light = ambient_light();
    dynamic_light += diffuse_lambert(normalize(var_normal), var_position.xyz);

    vec3 n = normalize(var_world_normal);
    vec4 sh_basis = vec4(
        0.2820947918,
        0.4886025119 * n.x,
        0.4886025119 * n.y,
        0.4886025119 * n.z);
    vec3 probe_light = max(vec3(
        dot(probe_sh_r, sh_basis),
        dot(probe_sh_g, sh_basis),
        dot(probe_sh_b, sh_basis)), vec3(0.0));

    vec3 lighting = dynamic_light;
    if (probe_params.x > 1.5)
        lighting += probe_light;
    else if (probe_params.x > 0.5)
        lighting = probe_light;

    vec4 albedo = base_color;
    if (probe_params.y > 0.5)
        albedo *= texture(tex0, var_texcoord0);

    float exposure = probe_params.z > 0.0 ? probe_params.z : 1.0;
    vec3 color = albedo.rgb * lighting * exposure;
    if (probe_params.w > 0.5)
        color = tone_map_aces(color);
    out_fragColor = vec4(color, albedo.a);
}

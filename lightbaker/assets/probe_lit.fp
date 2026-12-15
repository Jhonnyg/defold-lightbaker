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
    // z/w are reserved. Exposure and tone mapping belong to the final HDR pass.
    vec4 probe_params;
    vec4 probe_sh_r;
    vec4 probe_sh_g;
    vec4 probe_sh_b;
    vec4 probe_sh_r_l2;
    vec4 probe_sh_g_l2;
    vec4 probe_sh_b_l2;
    // xyz: coefficient 8 for RGB; w: SH order.
    vec4 probe_sh_l2_last;
    vec4 base_color;
};

#define MAX_LIGHT_COUNT 8
#include "/builtins/materials/lighting.glsl"

void main()
{
    vec3 dynamic_light = ambient_light();
    dynamic_light += diffuse_lambert(normalize(var_normal), var_position.xyz, var_view);

    vec3 n = normalize(var_world_normal);
    vec4 sh_basis = vec4(
        0.2820947918,
        0.4886025119 * n.x,
        0.4886025119 * n.y,
        0.4886025119 * n.z);
    vec3 probe_light = vec3(
        dot(probe_sh_r, sh_basis),
        dot(probe_sh_g, sh_basis),
        dot(probe_sh_b, sh_basis));
    if (probe_sh_l2_last.w > 1.5)
    {
        vec4 sh_basis_l2 = vec4(
            1.0925484306 * n.x * n.y,
            1.0925484306 * n.y * n.z,
            0.3153915653 * (3.0 * n.z * n.z - 1.0),
            1.0925484306 * n.x * n.z);
        float sh_basis_8 = 0.5462742153 * (n.x * n.x - n.y * n.y);
        probe_light += vec3(
            dot(probe_sh_r_l2, sh_basis_l2) + probe_sh_l2_last.x * sh_basis_8,
            dot(probe_sh_g_l2, sh_basis_l2) + probe_sh_l2_last.y * sh_basis_8,
            dot(probe_sh_b_l2, sh_basis_l2) + probe_sh_l2_last.z * sh_basis_8);
    }
    probe_light = max(probe_light, vec3(0.0));

    vec3 lighting = dynamic_light;
    if (probe_params.x > 1.5)
        lighting += probe_light;
    else if (probe_params.x > 0.5)
        lighting = probe_light;

    vec4 albedo = base_color;
    if (probe_params.y > 0.5)
        albedo *= texture(tex0, var_texcoord0);

    out_fragColor = vec4(albedo.rgb * lighting, albedo.a);
}

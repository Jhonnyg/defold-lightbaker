#version 140

uniform probe_uniforms
{
    // x: 0 fully dynamic, 1 probe diffuse + dynamic PBR specular,
    //    2 fully dynamic + probe diffuse (diagnostic/additive).
    // y: 0 neutral white diagnostic material, 1 authored PBR base color.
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
};

#define LIGHTBAKER_PROBE
#include "/lightbaker/assets/baked_lighting.glsl"
#include "/lightbaker/assets/probe_pbr.glsl"

out vec4 out_fragColor;

void main()
{
    PBRMaterial inputs = lightbaker_probe_material();
    PBRSurface surface = pbr_sample_surface(inputs, var_texcoord0);
    vec3 n = surface.worldNormal;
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
    out_fragColor = lightbaker_shade(inputs, surface, probe_light, probe_params.x);
}

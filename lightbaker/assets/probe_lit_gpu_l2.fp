#version 140

uniform sampler3D probe_sh_r_texture;
uniform sampler3D probe_sh_g_texture;
uniform sampler3D probe_sh_b_texture;
uniform sampler3D probe_sh_r_l2_texture;
uniform sampler3D probe_sh_g_l2_texture;
uniform sampler3D probe_sh_b_l2_texture;
uniform sampler3D probe_sh_l2_last_texture;

uniform probe_uniforms
{
    vec4 probe_params;
    vec4 probe_sh_r;
    vec4 probe_sh_g;
    vec4 probe_sh_b;
    vec4 probe_volume_min;
    vec4 probe_volume_extent;
    vec4 probe_volume_grid;
    vec4 probe_volume_fallback;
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
    vec4 sh_basis_l2 = vec4(
        1.0925484306 * n.x * n.y,
        1.0925484306 * n.y * n.z,
        0.3153915653 * (3.0 * n.z * n.z - 1.0),
        1.0925484306 * n.x * n.z);
    float sh_basis_8 = 0.5462742153 * (n.x * n.x - n.y * n.y);
    vec3 probe_light;
    vec3 bounds_max = probe_volume_min.xyz + probe_volume_extent.xyz;
    bool inside = all(greaterThanEqual(surface.worldPosition, probe_volume_min.xyz)) &&
                  all(lessThanEqual(surface.worldPosition, bounds_max));
    if (!inside && probe_volume_extent.w < 0.5)
    {
        probe_light = probe_volume_fallback.rgb;
    }
    else
    {
        vec3 normalized_position = clamp(
            (surface.worldPosition - probe_volume_min.xyz) /
                max(probe_volume_extent.xyz, vec3(1.0e-6)),
            vec3(0.0), vec3(1.0));
        vec3 grid = max(probe_volume_grid.xyz, vec3(1.0));
        vec3 uvw = (normalized_position * (grid - vec3(1.0)) + vec3(0.5)) / grid;
        vec4 sh_r = texture(probe_sh_r_texture, uvw);
        vec4 sh_g = texture(probe_sh_g_texture, uvw);
        vec4 sh_b = texture(probe_sh_b_texture, uvw);
        vec4 sh_r_l2 = texture(probe_sh_r_l2_texture, uvw);
        vec4 sh_g_l2 = texture(probe_sh_g_l2_texture, uvw);
        vec4 sh_b_l2 = texture(probe_sh_b_l2_texture, uvw);
        vec3 sh_last = texture(probe_sh_l2_last_texture, uvw).rgb;
        probe_light = max(vec3(
            dot(sh_r, sh_basis) + dot(sh_r_l2, sh_basis_l2) + sh_last.r * sh_basis_8,
            dot(sh_g, sh_basis) + dot(sh_g_l2, sh_basis_l2) + sh_last.g * sh_basis_8,
            dot(sh_b, sh_basis) + dot(sh_b_l2, sh_basis_l2) + sh_last.b * sh_basis_8),
            vec3(0.0));
    }

    out_fragColor = lightbaker_shade(inputs, surface, probe_light, probe_params.x);
}

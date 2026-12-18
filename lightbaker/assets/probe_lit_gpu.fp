#version 140

uniform sampler3D probe_sh_r_texture;
uniform sampler3D probe_sh_g_texture;
uniform sampler3D probe_sh_b_texture;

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
    // probe_volume_min.w enables PV-050 GPU sampling. The other values map
    // world space to the regular coefficient lattice. extent.w contains the
    // ProbeOutsideVolumeMode enum (0 fallback, 1 clamp).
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
    vec3 probe_light;
    if (probe_volume_min.w > 0.5)
    {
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
            // Grid samples live at texture-voxel centers, including both
            // authored bounds. This remap makes hardware trilinear filtering
            // interpolate between probe locations instead of texture edges.
            vec3 grid = max(probe_volume_grid.xyz, vec3(1.0));
            vec3 uvw = (normalized_position * (grid - vec3(1.0)) + vec3(0.5)) / grid;
            vec4 sh_r = texture(probe_sh_r_texture, uvw);
            vec4 sh_g = texture(probe_sh_g_texture, uvw);
            vec4 sh_b = texture(probe_sh_b_texture, uvw);
            probe_light = max(vec3(
                dot(sh_r, sh_basis),
                dot(sh_g, sh_basis),
                dot(sh_b, sh_basis)), vec3(0.0));
        }
    }
    else
    {
        probe_light = max(vec3(
            dot(probe_sh_r, sh_basis),
            dot(probe_sh_g, sh_basis),
            dot(probe_sh_b, sh_basis)), vec3(0.0));
    }

    out_fragColor = lightbaker_shade(inputs, surface, probe_light, probe_params.x);
}

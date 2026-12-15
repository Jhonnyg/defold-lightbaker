#version 140

in vec4 var_position;
in vec3 var_world_position;
in vec3 var_normal;
in vec3 var_world_normal;
in vec2 var_texcoord0;
in mat4 var_view;
out vec4 out_fragColor;

uniform sampler2D tex0;
uniform sampler3D probe_sh_r_texture;
uniform sampler3D probe_sh_g_texture;
uniform sampler3D probe_sh_b_texture;

uniform probe_uniforms
{
    // x: 0 dynamic only, 1 probes only, 2 dynamic + probes.
    // y: 0 solid base_color, 1 tex0 multiplied by base_color.
    // z/w are reserved. Exposure and tone mapping belong to the final HDR pass.
    vec4 probe_params;
    vec4 probe_sh_r;
    vec4 probe_sh_g;
    vec4 probe_sh_b;
    vec4 base_color;
    // probe_volume_min.w enables PV-050 GPU sampling. The other values map
    // world space to the regular coefficient lattice. extent.w contains the
    // ProbeOutsideVolumeMode enum (0 fallback, 1 clamp).
    vec4 probe_volume_min;
    vec4 probe_volume_extent;
    vec4 probe_volume_grid;
    vec4 probe_volume_fallback;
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
    vec3 probe_light;
    if (probe_volume_min.w > 0.5)
    {
        vec3 bounds_max = probe_volume_min.xyz + probe_volume_extent.xyz;
        bool inside = all(greaterThanEqual(var_world_position, probe_volume_min.xyz)) &&
                      all(lessThanEqual(var_world_position, bounds_max));
        if (!inside && probe_volume_extent.w < 0.5)
        {
            probe_light = probe_volume_fallback.rgb;
        }
        else
        {
            vec3 normalized_position = clamp(
                (var_world_position - probe_volume_min.xyz) /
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

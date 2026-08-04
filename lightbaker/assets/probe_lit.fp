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
    vec4 probe_params;
    vec4 probe_sh_r;
    vec4 probe_sh_g;
    vec4 probe_sh_b;
    vec4 base_color;
};

#define MAX_LIGHT_COUNT 8
#include "/builtins/materials/lighting.glsl"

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

    vec4 albedo = texture(tex0, var_texcoord0) * base_color;
    out_fragColor = vec4(albedo.rgb * lighting, albedo.a);
}

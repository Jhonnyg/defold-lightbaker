#version 140

in vec4 var_position;
in vec3 var_normal;
in vec2 var_texcoord0;
in vec2 var_texcoord1;
in mat4 var_view;
out vec4 out_fragColor;

uniform sampler2D lightmap;
uniform sampler2D base_color;

uniform lightmap_uniforms
{
    // x: 0 dynamic only, 1 baked only, 2 dynamic + baked.
    vec4 lightmap_params;
    vec4 base_color_factor;
    // x: 1 for the reversible Editor preview PNG, 0 for runtime HDR.
    vec4 lightmap_display_params;
};

#define MAX_LIGHT_COUNT 8
#include "/builtins/materials/lighting.glsl"
#include "/lightbaker/assets/lightmap_display.glsl"

void main()
{
    vec4 albedo = texture(base_color, var_texcoord0) * base_color_factor;
    // The Sponza foliage and curtains use masked base-color textures. Applying
    // the cutoff to every slot is harmless for its opaque textures (alpha 1).
    if (albedo.a < 0.5)
        discard;

    vec3 dynamic_light = ambient_light();
    dynamic_light += diffuse_lambert(normalize(var_normal), var_position.xyz, var_view);
    dynamic_light = lightbaker_prepare_dynamic(
        dynamic_light, lightmap_display_params.x);

    vec3 baked_light = lightbaker_prepare_baked(
        texture(lightmap, var_texcoord1).rgb, lightmap_display_params.x);
    vec3 lighting = dynamic_light;
    if (lightmap_params.x > 1.5)
        lighting += baked_light;
    else if (lightmap_params.x > 0.5)
        lighting = baked_light;

    vec3 surface = albedo.rgb * lighting;
    out_fragColor = vec4(
        lightbaker_finish_surface(surface, lightmap_display_params.x),
        albedo.a);
}

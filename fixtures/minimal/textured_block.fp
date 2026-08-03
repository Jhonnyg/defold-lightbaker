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
    // x: 0 dynamic only, 1 baked only, 2 dynamic + baked
    vec4 lightmap_params;
    vec4 base_color_factor;
};

#define MAX_LIGHT_COUNT 8
#include "/builtins/materials/lighting.glsl"

void main()
{
    vec3 total = ambient_light();
    total += diffuse_lambert(normalize(var_normal), var_position.xyz);

    vec3 baked = texture(lightmap, var_texcoord1).rgb;
    vec3 shaded = total;
    if (lightmap_params.x > 1.5)
        shaded += baked;
    else if (lightmap_params.x > 0.5)
        shaded = baked;

    vec4 albedo = texture(base_color, var_texcoord0) * base_color_factor;
    out_fragColor = vec4(shaded * albedo.rgb, 1.0);
}

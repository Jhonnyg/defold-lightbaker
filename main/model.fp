#version 140

in vec4 var_position;
in vec3 var_normal;
in vec2 var_texcoord1;
in mat4 var_view;
out vec4 out_fragColor;

uniform sampler2D lightmap;

uniform lightmap_uniforms
{
    // x: 0 dynamic only, 1 baked only, 2 dynamic + baked
    vec4 lightmap_params;
};

#define LIGHT_DIRECTIONAL 0
#define LIGHT_POINT       1
#define LIGHT_SPOT        2

#define MAX_LIGHTS 8

#ifdef EDITOR
uniform Light
{
    vec4 position;
    vec4 color;
    vec4 direction_range;
    vec4 params;
} lights[MAX_LIGHTS];

uniform fs_uniforms
{
    vec4 light_info;
};
#else
struct Light
{
    vec4 position;
    vec4 color;
    vec4 direction_range;
    vec4 params;
};
uniform LightBuffer
{
    vec4  light_info;     // xyz: ambient light, w: number of active lights
    Light lights[MAX_LIGHTS];
};
#endif

vec3 world_to_view_point(vec3 p) { return (var_view * vec4(p, 1.0)).xyz; }
vec3 world_to_view_dir(vec3 d)   { return normalize((var_view * vec4(d, 0.0)).xyz); }

vec3 calc_light(
    int   type,
    vec4  lpos,
    vec4  lcolor,
    vec4  ldir_range,
    vec4  lparams,
    vec3  N,
    vec3  frag_pos)
{
    if (type == LIGHT_DIRECTIONAL)
    {
        vec3 L = -world_to_view_dir(ldir_range.xyz);
        return lcolor.rgb * lparams.y * max(dot(N, L), 0.0);
    }
    else if (type == LIGHT_POINT)
    {
        vec3  to_light = world_to_view_point(lpos.xyz) - frag_pos;
        float dist     = length(to_light);
        float atten    = clamp(1.0 - (dist / ldir_range.w), 0.0, 1.0);
        atten *= atten;
        vec3  L        = normalize(to_light);
        return lcolor.rgb * lparams.y * max(dot(N, L), 0.0) * atten;
    }
    else if (type == LIGHT_SPOT)
    {
        vec3  to_light = world_to_view_point(lpos.xyz) - frag_pos;
        float dist     = length(to_light);
        float atten    = clamp(1.0 - (dist / ldir_range.w), 0.0, 1.0);
        atten *= atten;
        vec3  L        = normalize(to_light);
        vec3  spot_dir = world_to_view_dir(ldir_range.xyz);
        float inner_cos = cos(0.5 * lparams.z - 0.00001);
        float outer_cos = cos(0.5 * lparams.w);
        float spot_i = smoothstep(outer_cos, inner_cos, dot(-L, spot_dir));
        return lcolor.rgb * lparams.y * max(dot(N, L), 0.0) * atten * spot_i;
    }
    return vec3(0.0);
}

void main()
{
    vec3 N        = normalize(var_normal);
    vec3 frag_pos = var_position.xyz;
    int  count    = int(light_info.w);
    vec3 total    = light_info.xyz;

    // Unrolled — each index is a compile-time constant
    if (0 < count)
    total += calc_light(int(lights[0].params.x), lights[0].position, lights[0].color, lights[0].direction_range, lights[0].params, N, frag_pos);
    if (1 < count)
    total += calc_light(int(lights[1].params.x), lights[1].position, lights[1].color, lights[1].direction_range, lights[1].params, N, frag_pos);
    if (2 < count)
    total += calc_light(int(lights[2].params.x), lights[2].position, lights[2].color, lights[2].direction_range, lights[2].params, N, frag_pos);
    if (3 < count)
    total += calc_light(int(lights[3].params.x), lights[3].position, lights[3].color, lights[3].direction_range, lights[3].params, N, frag_pos);
    if (4 < count)
    total += calc_light(int(lights[4].params.x), lights[4].position, lights[4].color, lights[4].direction_range, lights[4].params, N, frag_pos);
    if (5 < count)
    total += calc_light(int(lights[5].params.x), lights[5].position, lights[5].color, lights[5].direction_range, lights[5].params, N, frag_pos);
    if (6 < count)
    total += calc_light(int(lights[6].params.x), lights[6].position, lights[6].color, lights[6].direction_range, lights[6].params, N, frag_pos);
    if (7 < count)
    total += calc_light(int(lights[7].params.x), lights[7].position, lights[7].color, lights[7].direction_range, lights[7].params, N, frag_pos);

    vec3 baked = texture(lightmap, var_texcoord1).rgb;
    vec3 shaded = total;
    if (lightmap_params.x > 1.5)
        shaded += baked;
    else if (lightmap_params.x > 0.5)
        shaded = baked;
    out_fragColor = vec4(shaded, 1.0);
}

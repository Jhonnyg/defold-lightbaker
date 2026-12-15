#version 140

#include "/lightbaker/assets/baked_lighting.glsl"
#include "/lightbaker/assets/lightmap_display.glsl"

in mediump vec2 var_texcoord1;
out vec4 out_fragColor;

uniform sampler2D lightmap;
uniform lightmap_uniforms
{
    vec4 lightmap_params;
    vec4 lightmap_display_params;
    // Base color, metallic-roughness, normal, occlusion.
    vec4 lightbaker_pbr_map_mask;
    vec4 lightbaker_pbr_extra_map_mask; // x: emissive
    vec4 lightbaker_pbr_normal_params;  // x: reconstruct normal Z from XY
};

// A glTF texture flag describes the source mesh. A Defold model may bind
// only some of those maps. Check both flags before sampling each texture.
PBRMaterial lightbaker_sample_material(vec2 uv)
{
    PBRMaterial inputs;
    inputs.alphaCutoff = pbrAlphaCutoffAndDoubleSidedAndIsUnlit.x;
    inputs.doubleSided = pbrAlphaCutoffAndDoubleSidedAndIsUnlit.y > 0.5;
    inputs.unlit = pbrAlphaCutoffAndDoubleSidedAndIsUnlit.z > 0.5;
    inputs.alphaMode = int(pbrAlphaCutoffAndDoubleSidedAndIsUnlit.w);
    inputs.baseColor = pbrMetallicRoughness.baseColorFactor * var_color;
    inputs.metallic = pbrMetallicRoughness.metallicAndRoughnessFactor.x;
    inputs.roughness = pbrMetallicRoughness.metallicAndRoughnessFactor.y;
    inputs.occlusion = 1.0;
    inputs.emissive = vec3(0.0);

    vec2 maps = pbrMetallicRoughness.metallicRoughnessTextures.xy * lightbaker_pbr_map_mask.xy;
    if (maps.x > 0.5)
        inputs.baseColor *= pbr_srgb_to_linear(texture(PbrMetallicRoughness_baseColorTexture, uv));

    if (inputs.unlit)
        return inputs;

    if (maps.y > 0.5)
    {
        vec4 mr = texture(PbrMetallicRoughness_metallicRoughnessTexture, uv);
        inputs.metallic *= mr.b;
        inputs.roughness *= mr.g;
    }
    if (pbrCommonTextures.y > 0.5 && lightbaker_pbr_map_mask.w > 0.5)
    {
        float ao = texture(PbrMaterial_occlusionTexture, uv).r;
        inputs.occlusion = mix(1.0, ao, pbr_saturate(pbrNormalScaleAndOcclusionStrength.y));
    }
    inputs.emissive = pbrEmissiveFactorAndStrength.rgb * pbrEmissiveFactorAndStrength.w;
    if (pbrCommonTextures.z > 0.5 && lightbaker_pbr_extra_map_mask.x > 0.5)
        inputs.emissive *= pbr_srgb_to_linear(texture(PbrMaterial_emissiveTexture, uv)).rgb;

    return inputs;
}

PBRSurface lightbaker_sample_surface(PBRMaterial inputs, vec2 uv)
{
    bool use_normal = lightbaker_pbr_map_mask.z > 0.5 && pbrCommonTextures.x > 0.5;
    if (use_normal && lightbaker_pbr_normal_params.x < 0.5)
        return pbr_sample_surface(inputs, uv);

    vec3 geometric = pbr_normalize(var_normal, vec3(0.0, 0.0, 1.0));
    vec3 shading = geometric;
    if (use_normal && !inputs.unlit && var_has_tangent > 0.5)
    {
        vec2 normal_xy = texture(PbrMaterial_normalTexture, uv).xy * 2.0 - 1.0;
        float normal_z = sqrt(max(1.0 - dot(normal_xy, normal_xy), 0.0));
        vec3 normal = vec3(normal_xy * pbrNormalScaleAndOcclusionStrength.x, normal_z);
        mat3 frame = pbr_create_tangent_frame(geometric, var_tangent, var_bitangent);
        shading = pbr_transform_normal(frame, normal);
    }
    return pbr_create_surface(var_position.xyz, geometric, shading, -var_position.xyz,
                              inputs.doubleSided, gl_FrontFacing, var_view);
}

void main()
{
    PBRMaterial inputs = lightbaker_sample_material(var_texcoord0);
    PBRSurface surface = lightbaker_sample_surface(inputs, var_texcoord0);
    float preview = lightmap_display_params.x;
    vec3 irradiance = vec3(0.0);
    if (!inputs.unlit && lightmap_params.x > 0.5)
        irradiance = lightbaker_prepare_baked(texture(lightmap, var_texcoord1).rgb, preview);

    vec4 color = lightbaker_shade(inputs, surface, irradiance, lightmap_params.x);
    out_fragColor = vec4(lightbaker_finish_surface(color.rgb, preview), color.a);
}

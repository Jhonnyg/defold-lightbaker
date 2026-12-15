#ifndef LIGHTBAKER_PROBE_PBR
#define LIGHTBAKER_PROBE_PBR

PBRMaterial lightbaker_probe_material()
{
    PBRMaterial inputs = pbr_sample_material(var_texcoord0, var_color);
    if (probe_params.y < 0.5)
    {
        // Neutral receiver for inspecting the volume independently of albedo.
        inputs.baseColor = vec4(1.0);
        inputs.metallic = 0.0;
        inputs.roughness = 1.0;
        inputs.emissive = vec3(0.0);
        inputs.occlusion = 1.0;
        inputs.unlit = false;
        inputs.alphaMode = PBR_ALPHA_OPAQUE;
    }
    else if (pbrMetallicRoughness.metallicRoughnessTextures.x < 0.5)
    {
        // A model can bind a base-color override even if its glTF has no map.
        inputs.baseColor *= pbr_srgb_to_linear(texture(PbrMetallicRoughness_baseColorTexture, var_texcoord0));
    }
    return inputs;
}

#endif

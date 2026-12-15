#ifndef LIGHTBAKER_BAKED_LIGHTING
#define LIGHTBAKER_BAKED_LIGHTING

#include "/builtins/materials/gltf_sampling.glsl"
#include "/builtins/materials/gltf_lighting.glsl"

// Both the atlas and the probes store irradiance without the receiver's albedo.
// Return linear HDR so the scene and the editor can apply their own display pass.
vec4 lightbaker_shade(PBRMaterial inputs, PBRSurface surface, vec3 irradiance, float mode)
{
    if ((!inputs.doubleSided && !gl_FrontFacing) || pbr_should_discard_alpha(inputs))
        discard;

    PBRLighting lighting = pbr_create_lighting();
    if (!inputs.unlit)
    {
        MaterialInfo material = pbr_create_material_info(inputs);
        lighting.direct = pbr_evaluate_direct_lighting(material, surface, var_view);
        lighting.indirect = pbr_evaluate_ambient_lighting(material, ambient_light());

        // Mode 0 uses live lighting. A full bake (1) replaces both diffuse
        // terms. A bounce-only bake (2) adds to them. Highlights stay live.
        if (mode > 0.5)
        {
            if (mode < 1.5)
            {
                lighting.direct.diffuse = vec3(0.0);
                lighting.indirect.diffuse = vec3(0.0);
            }
            lighting.indirect.diffuse += material.diffuseColor * max(irradiance, vec3(0.0));
        }
    }

    vec3 color = pbr_compose_lighting(inputs, lighting, inputs.occlusion, inputs.occlusion);
    return vec4(color, pbr_get_alpha(inputs));
}

#endif

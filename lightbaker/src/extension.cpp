// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#define DLIB_LOG_DOMAIN "Lightbaker"

#include <dmsdk/sdk.h>

#include "res_lightmap.h"
#include "res_probevolume.h"

static dmResource::HFactory g_ResourceFactory = 0;

static bool PushModels(
    lua_State* L,
    const dmLightbakerDDF::LightmapModel* models,
    uint32_t model_count,
    const char** invalid_component)
{
    lua_createtable(L, model_count, 0);
    for (uint32_t index = 0; index < model_count; ++index)
    {
        const dmLightbakerDDF::LightmapModel& model = models[index];
        if (model.m_LightmapScaleOffset.m_Count != 4)
        {
            *invalid_component = model.m_ComponentPath;
            lua_pop(L, 1);
            return false;
        }

        lua_createtable(L, 0, 4);
        lua_pushliteral(L, "component_path");
        lua_pushstring(L, model.m_ComponentPath);
        lua_settable(L, -3);
        lua_pushliteral(L, "scale_offset");
        const float* values = model.m_LightmapScaleOffset.m_Data;
        dmScript::PushVector4(L, dmVMath::Vector4(
                                  values[0], values[1], values[2], values[3]));
        lua_settable(L, -3);
        lua_pushliteral(L, "atlas_index");
        lua_pushinteger(L, model.m_AtlasIndex);
        lua_settable(L, -3);
        lua_pushliteral(L, "batchable");
        lua_pushboolean(L, model.m_Batchable);
        lua_settable(L, -3);
        lua_rawseti(L, -2, index + 1);
    }

    return true;
}

static int GetLightmap(lua_State* L)
{
    dmhash_t path = dmScript::CheckHashOrString(L, 1);
    dmLightbaker::LightmapResource* resource = 0;
    dmResource::Result result = dmResource::Get(
        g_ResourceFactory, path, (void**) &resource);
    if (result != dmResource::RESULT_OK)
    {
        return luaL_error(L, "Unable to load lightmap resource (%d)", result);
    }

    const dmLightbakerDDF::Lightmap* ddf = resource->m_DDF;
    lua_createtable(L, 0, 7);
    lua_pushliteral(L, "format_version");
    lua_pushinteger(L, ddf->m_FormatVersion);
    lua_settable(L, -3);

    // Atlas zero remains available through the original flat API.
    lua_pushliteral(L, "texture");
    dmScript::PushHash(L, dmHashString64(ddf->m_Texture));
    lua_settable(L, -3);
    lua_pushliteral(L, "width");
    lua_pushinteger(L, ddf->m_Width);
    lua_settable(L, -3);
    lua_pushliteral(L, "height");
    lua_pushinteger(L, ddf->m_Height);
    lua_settable(L, -3);
    lua_pushliteral(L, "models");
    const char* invalid_component = 0;
    if (!PushModels(
            L,
            ddf->m_Models.m_Data,
            ddf->m_Models.m_Count,
            &invalid_component))
    {
        dmResource::Release(g_ResourceFactory, resource);
        return luaL_error(
            L,
            "Invalid lightmap scale/offset for '%s'",
            invalid_component);
    }

    lua_settable(L, -3);

    lua_pushliteral(L, "batches");
    const uint32_t batch_count = ddf->m_Atlases.m_Count > 0
            ? ddf->m_Atlases.m_Count : 1;
    lua_createtable(L, batch_count, 0);
    for (uint32_t batch_index = 0; batch_index < batch_count; ++batch_index)
    {
        const dmLightbakerDDF::LightmapAtlas* atlas = ddf->m_Atlases.m_Count > 0
                ? &ddf->m_Atlases[batch_index] : 0;
        lua_createtable(L, 0, 5);
        lua_pushliteral(L, "atlas_index");
        lua_pushinteger(L, batch_index);
        lua_settable(L, -3);
        lua_pushliteral(L, "texture");
        dmScript::PushHash(L, dmHashString64(atlas ? atlas->m_Texture : ddf->m_Texture));
        lua_settable(L, -3);
        lua_pushliteral(L, "width");
        lua_pushinteger(L, atlas ? atlas->m_Width : ddf->m_Width);
        lua_settable(L, -3);
        lua_pushliteral(L, "height");
        lua_pushinteger(L, atlas ? atlas->m_Height : ddf->m_Height);
        lua_settable(L, -3);
        lua_pushliteral(L, "models");
        const dmLightbakerDDF::LightmapModel* models = atlas
                ? atlas->m_Models.m_Data : ddf->m_Models.m_Data;
        const uint32_t model_count = atlas
                ? atlas->m_Models.m_Count : ddf->m_Models.m_Count;
        if (!PushModels(L, models, model_count, &invalid_component))
        {
            dmResource::Release(g_ResourceFactory, resource);
            return luaL_error(
                L,
                "Invalid lightmap scale/offset for '%s'",
                invalid_component);
        }

        lua_settable(L, -3);
        lua_rawseti(L, -2, batch_index + 1);
    }

    lua_settable(L, -3);
    dmResource::Release(g_ResourceFactory, resource);
    return 1;
}

template <typename T>
static void PushFloat3(lua_State* L, const T& values)
{
    dmScript::PushVector3(L, dmVMath::Vector3(values[0], values[1], values[2]));
}

// Bricks can reload independently of the volume. Confirm the current layout
// before using it to calculate offsets into the coefficient or depth arrays.
static dmLightbaker::ProbeVolumeResource* AcquireProbeVolume(lua_State* L)
{
    dmhash_t path = dmScript::CheckHashOrString(L, 1);
    dmLightbaker::ProbeVolumeResource* resource = 0;
    ResourceResult result = ResourceGetByHashAndExt(g_ResourceFactory, path,
                                                    dmHashString64("probevolumec"), (void**)&resource);
    if (result != RESOURCE_RESULT_OK)
    {
        luaL_error(L, "Unable to load probe volume resource (%d)", result);
        return 0;
    }

    if (!dmLightbaker::ValidateProbeVolume(resource))
    {
        dmResource::Release(g_ResourceFactory, resource);
        luaL_error(L, "Incompatible probe bricks in volume");
        return 0;
    }

    return resource;
}

static int GetProbeVolume(lua_State* L)
{
    dmLightbaker::ProbeVolumeResource* resource = AcquireProbeVolume(L);
    const dmLightbakerDDF::ProbeVolume* ddf = resource->m_DDF;
    lua_createtable(L, 0, 13);
    lua_pushliteral(L, "format_version");
    lua_pushinteger(L, ddf->m_FormatVersion);
    lua_settable(L, -3);
    lua_pushliteral(L, "source_collection");
    lua_pushstring(L, ddf->m_SourceCollection);
    lua_settable(L, -3);
    lua_pushliteral(L, "bounds_min");
    PushFloat3(L, ddf->m_BoundsMin);
    lua_settable(L, -3);
    lua_pushliteral(L, "bounds_max");
    PushFloat3(L, ddf->m_BoundsMax);
    lua_settable(L, -3);
    lua_pushliteral(L, "spacing");
    PushFloat3(L, ddf->m_Spacing);
    lua_settable(L, -3);
    lua_pushliteral(L, "grid");
    dmScript::PushVector3(L, dmVMath::Vector3(
                              (float) ddf->m_GridX,
                              (float) ddf->m_GridY,
                              (float) ddf->m_GridZ));
    lua_settable(L, -3);
    if (ddf->m_SunShadowResolution)
    {
        lua_createtable(L, 0, 6);
        dmScript::PushHash(L, dmHashString64(ddf->m_SunShadowTexture));
        lua_setfield(L, -2, "texture");
        lua_pushinteger(L, ddf->m_SunShadowResolution);
        lua_setfield(L, -2, "resolution");
        PushFloat3(L, ddf->m_SunRadiance);
        lua_setfield(L, -2, "radiance");
        const char* rows[] = {"u", "v", "depth"};
        for (uint32_t row = 0; row < 3; ++row)
        {
            const float* p = ddf->m_SunProjection.m_Data + 4 * row;
            dmScript::PushVector4(L, dmVMath::Vector4(p[0], p[1], p[2], p[3]));
            lua_setfield(L, -2, rows[row]);
        }
        lua_setfield(L, -2, "sun_shadow");
    }
    lua_pushinteger(L, resource->m_Bricks[0]->m_DDF->m_VisibilityResolution);
    lua_setfield(L, -2, "visibility_resolution");
    lua_pushliteral(L, "brick_count");
    lua_pushinteger(L, ddf->m_Bricks.m_Count);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_order");
    lua_pushinteger(L, ddf->m_ShOrder);
    lua_settable(L, -3);
    lua_pushliteral(L, "fallback_irradiance");
    PushFloat3(L, ddf->m_FallbackIrradiance);
    lua_settable(L, -3);
    lua_pushliteral(L, "intensity");
    lua_pushnumber(L, ddf->m_Intensity);
    lua_settable(L, -3);
    lua_pushliteral(L, "outside_mode");
    lua_pushinteger(L, ddf->m_OutsideVolumeMode);
    lua_settable(L, -3);

    dmResource::Release(g_ResourceFactory, resource);
    return 1;
}

static int SampleProbeVolumeLua(lua_State* L)
{
    dmhash_t path = dmScript::CheckHashOrString(L, 1);
    const dmVMath::Vector3 position = *dmScript::CheckVector3(L, 2);
    dmLightbaker::ProbeVolumeResource* resource = 0;
    dmResource::Result load_result = dmResource::Get(
        g_ResourceFactory, path, (void**) &resource);
    if (load_result != dmResource::RESULT_OK)
    {
        return luaL_error(L, "Unable to load probe volume resource (%d)", load_result);
    }

    dmLightbaker::ProbeInterpolation interpolation;
    const bool sampled = dmLightbaker::SampleProbeVolume(
        resource, position, &interpolation);
    dmResource::Release(g_ResourceFactory, resource);
    if (!sampled)
    {
        return luaL_error(L, "Invalid probe volume runtime data");
    }

    lua_createtable(L, 0, 10);
    lua_pushliteral(L, "sh_r");
    dmScript::PushVector4(L, interpolation.m_SH[0]);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_g");
    dmScript::PushVector4(L, interpolation.m_SH[1]);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_b");
    dmScript::PushVector4(L, interpolation.m_SH[2]);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_r_l2");
    dmScript::PushVector4(L, interpolation.m_SHL2[0]);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_g_l2");
    dmScript::PushVector4(L, interpolation.m_SHL2[1]);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_b_l2");
    dmScript::PushVector4(L, interpolation.m_SHL2[2]);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_l2_last");
    dmScript::PushVector4(L, interpolation.m_SHL2Last);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_order");
    lua_pushinteger(L, interpolation.m_ShOrder);
    lua_settable(L, -3);
    lua_pushliteral(L, "inside");
    lua_pushboolean(L, interpolation.m_Inside);
    lua_settable(L, -3);
    lua_pushliteral(L, "fallback");
    lua_pushboolean(L, interpolation.m_Fallback);
    lua_settable(L, -3);
    return 1;
}

static int GetProbeVolumeTextureData(lua_State* L)
{
    dmhash_t path = dmScript::CheckHashOrString(L, 1);
    dmLightbaker::ProbeVolumeResource* resource = 0;
    dmResource::Result load_result = dmResource::Get(
        g_ResourceFactory, path, (void**) &resource);
    if (load_result != dmResource::RESULT_OK)
    {
        return luaL_error(L, "Unable to load probe volume resource (%d)", load_result);
    }

    dmBuffer::HBuffer buffers[7] = {};
    uint32_t buffer_count = 0;
    if (!dmLightbaker::BuildProbeVolumeTextureBuffers(
            resource, buffers, &buffer_count))
    {
        dmResource::Release(g_ResourceFactory, resource);
        return luaL_error(L, "Unable to create probe-volume texture data");
    }

    const dmLightbakerDDF::ProbeVolume* ddf = resource->m_DDF;
    lua_createtable(L, 0, 12);
    lua_pushliteral(L, "width");
    lua_pushinteger(L, ddf->m_GridX);
    lua_settable(L, -3);
    lua_pushliteral(L, "height");
    lua_pushinteger(L, ddf->m_GridY);
    lua_settable(L, -3);
    lua_pushliteral(L, "depth");
    lua_pushinteger(L, ddf->m_GridZ);
    lua_settable(L, -3);
    lua_pushliteral(L, "bounds_min");
    PushFloat3(L, ddf->m_BoundsMin);
    lua_settable(L, -3);
    lua_pushliteral(L, "bounds_max");
    PushFloat3(L, ddf->m_BoundsMax);
    lua_settable(L, -3);
    lua_pushliteral(L, "fallback_irradiance");
    PushFloat3(L, ddf->m_FallbackIrradiance);
    lua_settable(L, -3);
    lua_pushliteral(L, "intensity");
    lua_pushnumber(L, ddf->m_Intensity);
    lua_settable(L, -3);
    lua_pushliteral(L, "outside_mode");
    lua_pushinteger(L, ddf->m_OutsideVolumeMode);
    lua_settable(L, -3);
    lua_pushliteral(L, "sh_order");
    lua_pushinteger(L, ddf->m_ShOrder);
    lua_settable(L, -3);

    static const char* BUFFER_NAMES[7] = {
        "coefficients_r", "coefficients_g", "coefficients_b",
        "coefficients_r_l2", "coefficients_g_l2", "coefficients_b_l2",
        "coefficients_l2_last"
    };
    for (uint32_t channel = 0; channel < buffer_count; ++channel)
    {
        lua_pushstring(L, BUFFER_NAMES[channel]);
        dmScript::LuaHBuffer lua_buffer(buffers[channel], dmScript::OWNER_LUA);
        dmScript::PushBuffer(L, lua_buffer);
        lua_settable(L, -3);
    }

    dmResource::Release(g_ResourceFactory, resource);
    return 1;
}

// One record per physical probe keeps SH, relocation, validity and depth in
// the same coordinate system. vec4s are padded to std430 alignment.
static int GetProbeVisibilityData(lua_State* L)
{
    dmLightbaker::ProbeVolumeResource* resource = AcquireProbeVolume(L);
    const dmLightbakerDDF::ProbeVolume* volume = resource->m_DDF;
    const uint32_t side = resource->m_Bricks[0]->m_DDF->m_VisibilityResolution;
    if (side == 0)
    {
        dmResource::Release(g_ResourceFactory, resource);
        return 0;
    }

    const bool l2 = volume->m_ShOrder == 2;
    const uint32_t width = l2 ? 9 : 4;
    const uint32_t sh_floats = l2 ? 28 : 12;
    const uint32_t depth_bytes = 12 * side * side;
    const uint32_t stride = (sh_floats + 4) * sizeof(float) + depth_bytes;
    const uint64_t bytes = uint64_t(stride) * volume->m_GridX * volume->m_GridY * volume->m_GridZ;
    if (bytes > UINT32_MAX)
    {
        dmResource::Release(g_ResourceFactory, resource);
        return luaL_error(L, "Probe visibility buffer exceeds the graphics buffer size limit");
    }

    dmArray<uint8_t> payload;
    payload.EnsureSize((uint32_t)bytes);
    uint8_t* cursor = payload.Begin();
    for (uint32_t b = 0; b < resource->m_Bricks.Size(); ++b)
    {
        const dmLightbakerDDF::ProbeBrick* brick = resource->m_Bricks[b]->m_DDF;
        for (uint32_t p = 0; p < brick->m_Validity.m_Count; ++p)
        {
            float record[32] = {};
            for (uint32_t channel = 0; channel < 3; ++channel)
            {
                const float* sh = &brick->m_ShCoefficients[(p * 3 + channel) * width];
                for (uint32_t k = 0; k < 4; ++k)
                {
                    record[channel * 4 + k] = volume->m_Intensity * sh[k];
                    if (l2)
                    {
                        record[12 + channel * 4 + k] = volume->m_Intensity * sh[k + 4];
                    }
                }

                if (l2)
                {
                    record[24 + channel] = volume->m_Intensity * sh[8];
                }

                record[sh_floats + channel] = brick->m_RelocationOffsets[p * 3 + channel];
            }

            const uint32_t validity = brick->m_Validity[p];
            record[sh_floats + 3] = (validity == dmLightbakerDDF::PROBE_VALIDITY_VALID ||
                                     validity == dmLightbakerDDF::PROBE_VALIDITY_RELOCATED ||
                                     validity == dmLightbakerDDF::PROBE_VALIDITY_REPAIRED) ? 1.0f : 0.0f;
            const size_t header = (sh_floats + 4) * sizeof(float);
            memcpy(cursor, record, header);
            memcpy(cursor + header, brick->m_VisibilityDepth.m_Data + size_t(p) * depth_bytes, depth_bytes);
            cursor += stride;
        }
    }

    dmResource::Release(g_ResourceFactory, resource);
    lua_pushlstring(L, (const char*)payload.Begin(), payload.Size());
    return 1;
}

static const luaL_reg LIGHTBAKER_FUNCTIONS[] =
{
    { "get", GetLightmap },
    { "get_probe_volume", GetProbeVolume },
    { "sample_probe_volume", SampleProbeVolumeLua },
    { "get_probe_volume_texture_data", GetProbeVolumeTextureData },
    { "get_probe_visibility_data", GetProbeVisibilityData },
    { 0, 0 }
};

static ExtensionResult InitializeLightbaker(ExtensionParams* params)
{
    g_ResourceFactory = params->m_ResourceFactory;
    luaL_register(params->m_L, "lightbaker", LIGHTBAKER_FUNCTIONS);
    lua_pop(params->m_L, 1);
    return EXTENSION_RESULT_OK;
}

static ExtensionResult FinalizeLightbaker(ExtensionParams* params)
{
    (void) params;
    g_ResourceFactory = 0;
    return EXTENSION_RESULT_OK;
}

static ExtensionResult RegisterLightbaker(HExtension extension)
{
    ExtensionSetInitializeFn(extension, InitializeLightbaker);
    ExtensionSetFinalizeFn(extension, FinalizeLightbaker);
    return EXTENSION_RESULT_OK;
}

DM_DECLARE_EXTENSION(LightbakerExt, RegisterLightbaker, 0)

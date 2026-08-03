#define EXTENSION_NAME LightbakerExt
#define LIB_NAME "LightbakerExt"

#include <dmsdk/sdk.h>

#include "res_lightmap.h"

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
        return luaL_error(L, "Unable to load lightmap resource (%d)", result);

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

static const luaL_reg LIGHTBAKER_FUNCTIONS[] =
{
    {"get", GetLightmap},
    {0, 0}
};

static dmExtension::Result InitializeLightbaker(dmExtension::Params* params)
{
    g_ResourceFactory = params->m_ResourceFactory;
    luaL_register(params->m_L, "lightbaker", LIGHTBAKER_FUNCTIONS);
    lua_pop(params->m_L, 1);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result FinalizeLightbaker(dmExtension::Params* params)
{
    (void) params;
    g_ResourceFactory = 0;
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EXTENSION_NAME,
                     LIB_NAME,
                     0,
                     0,
                     InitializeLightbaker,
                     0,
                     0,
                     FinalizeLightbaker)

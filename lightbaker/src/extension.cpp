#define EXTENSION_NAME LightbakerExt
#define LIB_NAME "LightbakerExt"

#include <dmsdk/sdk.h>

#include "res_lightmap.h"

static dmResource::HFactory g_ResourceFactory = 0;

static int GetLightmap(lua_State* L)
{
    dmhash_t path = dmScript::CheckHashOrString(L, 1);
    dmLightbaker::LightmapResource* resource = 0;
    dmResource::Result result = dmResource::Get(
            g_ResourceFactory, path, (void**) &resource);
    if (result != dmResource::RESULT_OK)
        return luaL_error(L, "Unable to load lightmap resource (%d)", result);

    const dmLightbakerDDF::Lightmap* ddf = resource->m_DDF;
    lua_createtable(L, 0, 5);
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
    lua_createtable(L, ddf->m_Models.m_Count, 0);
    for (uint32_t index = 0; index < ddf->m_Models.m_Count; ++index)
    {
        const dmLightbakerDDF::LightmapModel& model = ddf->m_Models[index];
        lua_createtable(L, 0, 2);
        lua_pushliteral(L, "component_path");
        lua_pushstring(L, model.m_ComponentPath);
        lua_settable(L, -3);
        lua_pushliteral(L, "scale_offset");
        if (model.m_LightmapScaleOffset.m_Count != 4)
        {
            dmResource::Release(g_ResourceFactory, resource);
            return luaL_error(
                    L,
                    "Invalid lightmap scale/offset for '%s'",
                    model.m_ComponentPath);
        }
        const float* values = model.m_LightmapScaleOffset.m_Data;
        dmScript::PushVector4(L, dmVMath::Vector4(
                values[0], values[1], values[2], values[3]));
        lua_settable(L, -3);
        lua_rawseti(L, -2, index + 1);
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

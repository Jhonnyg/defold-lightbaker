#include "res_lightmap.h"

namespace dmLightbaker
{
    static void Release(dmResource::HFactory factory, LightmapResource* resource)
    {
        if (resource->m_Texture)
            dmResource::Release(factory, resource->m_Texture);
        if (resource->m_DDF)
            dmDDF::FreeMessage(resource->m_DDF);
        resource->m_Texture = 0;
        resource->m_DDF = 0;
    }

    static dmResource::Result Acquire(
            dmResource::HFactory factory,
            LightmapResource* resource)
    {
        return dmResource::Get(
                factory,
                resource->m_DDF->m_Texture,
                &resource->m_Texture);
    }

    static dmResource::Result Preload(const dmResource::ResourcePreloadParams* params)
    {
        dmLightbakerDDF::Lightmap* ddf = 0;
        if (dmDDF::LoadMessage(params->m_Buffer, params->m_BufferSize, &ddf) != dmDDF::RESULT_OK)
            return dmResource::RESULT_DDF_ERROR;
        dmResource::PreloadHint(params->m_HintInfo, ddf->m_Texture);
        *params->m_PreloadData = ddf;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result Create(const dmResource::ResourceCreateParams* params)
    {
        LightmapResource* resource = new LightmapResource();
        resource->m_DDF = (dmLightbakerDDF::Lightmap*) params->m_PreloadData;
        dmResource::Result result = Acquire(params->m_Factory, resource);
        if (result == dmResource::RESULT_OK)
        {
            dmResource::SetResource(params->m_Resource, resource);
            dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        }
        else
        {
            Release(params->m_Factory, resource);
            delete resource;
        }
        return result;
    }

    static dmResource::Result Destroy(const dmResource::ResourceDestroyParams* params)
    {
        LightmapResource* resource = (LightmapResource*) dmResource::GetResource(params->m_Resource);
        Release(params->m_Factory, resource);
        delete resource;
        return dmResource::RESULT_OK;
    }

    static dmResource::Result Recreate(const dmResource::ResourceRecreateParams* params)
    {
        dmLightbakerDDF::Lightmap* ddf = 0;
        if (dmDDF::LoadMessage(params->m_Buffer, params->m_BufferSize, &ddf) != dmDDF::RESULT_OK)
            return dmResource::RESULT_DDF_ERROR;
        LightmapResource replacement;
        replacement.m_DDF = ddf;
        dmResource::Result result = Acquire(params->m_Factory, &replacement);
        if (result != dmResource::RESULT_OK)
        {
            Release(params->m_Factory, &replacement);
            return result;
        }
        LightmapResource* resource = (LightmapResource*) dmResource::GetResource(params->m_Resource);
        Release(params->m_Factory, resource);
        resource->m_DDF = replacement.m_DDF;
        resource->m_Texture = replacement.m_Texture;
        replacement.m_DDF = 0;
        replacement.m_Texture = 0;
        dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        return dmResource::RESULT_OK;
    }

    static ResourceResult Register(HResourceTypeContext context, HResourceType type)
    {
        return (ResourceResult) dmResource::SetupType(
                context, type, 0, Preload, Create, 0, Destroy, Recreate);
    }
}

DM_DECLARE_RESOURCE_TYPE(
        ResourceTypeLightmapExt,
        "lightmapc",
        dmLightbaker::Register,
        0);

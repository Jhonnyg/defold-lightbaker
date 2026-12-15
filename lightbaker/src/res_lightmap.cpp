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

#include "res_lightmap.h"
#include "runtime_ddf_compat.h"

#include <dmsdk/gameobject/component.h>

namespace dmLightbaker
{
    static const RuntimeDDFScalarField LIGHTMAP_MODEL_SCALARS[] = {
        { 2, RUNTIME_DDF_FIXED32 },
    };
    static const RuntimeDDFSchema LIGHTMAP_MODEL_WIRE_SCHEMA = {
        LIGHTMAP_MODEL_SCALARS,
        sizeof(LIGHTMAP_MODEL_SCALARS) / sizeof(LIGHTMAP_MODEL_SCALARS[0]),
        0,
        0,
    };
    static const RuntimeDDFMessageField LIGHTMAP_ATLAS_MESSAGES[] = {
        { 4, &LIGHTMAP_MODEL_WIRE_SCHEMA },
    };
    static const RuntimeDDFSchema LIGHTMAP_ATLAS_WIRE_SCHEMA = {
        0,
        0,
        LIGHTMAP_ATLAS_MESSAGES,
        sizeof(LIGHTMAP_ATLAS_MESSAGES) / sizeof(LIGHTMAP_ATLAS_MESSAGES[0]),
    };
    static const RuntimeDDFMessageField LIGHTMAP_MESSAGES[] = {
        { 5, &LIGHTMAP_MODEL_WIRE_SCHEMA },
        { 6, &LIGHTMAP_ATLAS_WIRE_SCHEMA },
    };
    static const RuntimeDDFSchema LIGHTMAP_WIRE_SCHEMA = {
        0,
        0,
        LIGHTMAP_MESSAGES,
        sizeof(LIGHTMAP_MESSAGES) / sizeof(LIGHTMAP_MESSAGES[0]),
    };

    static dmDDF::Result LoadLightmapRuntimeMessage(
        const void* buffer,
        uint32_t buffer_size,
        dmLightbakerDDF::Lightmap** message)
    {
        return LoadRuntimeDDF(
            buffer,
            buffer_size,
            dmLightbakerDDF::Lightmap::m_DDFDescriptor,
            &LIGHTMAP_WIRE_SCHEMA,
            (void**) message);
    }

    static void Release(dmResource::HFactory factory, LightmapResource* resource)
    {
        for (uint32_t index = 0; index < resource->m_Textures.Size(); ++index)
        {
            if (resource->m_Textures[index])
            {
                dmResource::Release(factory, resource->m_Textures[index]);
            }
        }

        resource->m_Textures.SetSize(0);
        if (resource->m_DDF)
        {
            dmDDF::FreeMessage(resource->m_DDF);
        }

        resource->m_DDF = 0;
    }

    static dmResource::Result Acquire(
        dmResource::HFactory factory,
        LightmapResource* resource)
    {
        const dmLightbakerDDF::Lightmap* ddf = resource->m_DDF;
        const uint32_t atlas_count = ddf->m_Atlases.m_Count > 0
                ? ddf->m_Atlases.m_Count : 1;
        resource->m_Textures.SetCapacity(atlas_count);
        for (uint32_t index = 0; index < atlas_count; ++index)
        {
            const char* texture = ddf->m_Atlases.m_Count > 0
                    ? ddf->m_Atlases[index].m_Texture : ddf->m_Texture;
            void* texture_resource = 0;
            dmResource::Result result = dmResource::Get(
                factory, texture, &texture_resource);
            if (result != dmResource::RESULT_OK)
            {
                return result;
            }

            resource->m_Textures.Push(texture_resource);
        }

        return dmResource::RESULT_OK;
    }

    static dmResource::Result Preload(const dmResource::ResourcePreloadParams* params)
    {
        dmLightbakerDDF::Lightmap* ddf = 0;
        if (LoadLightmapRuntimeMessage(
                params->m_Buffer,
                params->m_BufferSize,
                &ddf) != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

        if (ddf->m_Atlases.m_Count > 0)
        {
            for (uint32_t index = 0; index < ddf->m_Atlases.m_Count; ++index)
            {
                dmResource::PreloadHint(params->m_HintInfo, ddf->m_Atlases[index].m_Texture);
            }
        }
        else
        {
            dmResource::PreloadHint(params->m_HintInfo, ddf->m_Texture);
        }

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
        if (LoadLightmapRuntimeMessage(
                params->m_Buffer,
                params->m_BufferSize,
                &ddf) != dmDDF::RESULT_OK)
        {
            return dmResource::RESULT_DDF_ERROR;
        }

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
        resource->m_Textures.Swap(replacement.m_Textures);
        replacement.m_DDF = 0;
        dmResource::SetResourceSize(params->m_Resource, params->m_BufferSize);
        return dmResource::RESULT_OK;
    }

    static ResourceResult Register(HResourceTypeContext context, HResourceType type)
    {
        return (ResourceResult) dmResource::SetupType(
            context, type, 0, Preload, Create, 0, Destroy, Recreate);
    }

    static dmGameObject::CreateResult LightmapComponentCreate(
        const dmGameObject::ComponentCreateParams& params)
    {
        (void) params;
        return dmGameObject::CREATE_RESULT_OK;
    }

    static dmGameObject::CreateResult LightmapComponentDestroy(
        const dmGameObject::ComponentDestroyParams& params)
    {
        (void) params;
        return dmGameObject::CREATE_RESULT_OK;
    }

    static dmGameObject::Result RegisterLightmapComponent(
        const dmGameObject::ComponentTypeCreateCtx* context,
        dmGameObject::HComponentType type)
    {
        (void) context;
        dmGameObject::ComponentTypeSetCreateFn(type, LightmapComponentCreate);
        dmGameObject::ComponentTypeSetDestroyFn(type, LightmapComponentDestroy);
        return dmGameObject::RESULT_OK;
    }

}

DM_DECLARE_RESOURCE_TYPE(
    ResourceTypeLightmapExt,
    "lightmapc",
    dmLightbaker::Register,
    0);

// A lightmap may be attached as a data-only game-object component. The Editor
// build bridge then keeps its prebaked metadata and atlas textures reachable
// from the collection while runtime assignment remains script-driven.
DM_DECLARE_COMPONENT_TYPE(
    ComponentTypeLightmapExt,
    "lightmapc",
    dmLightbaker::RegisterLightmapComponent,
    0);

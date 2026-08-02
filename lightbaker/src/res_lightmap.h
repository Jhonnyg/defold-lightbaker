#ifndef LIGHTBAKER_RES_LIGHTMAP_H
#define LIGHTBAKER_RES_LIGHTMAP_H

#include <dmsdk/sdk.h>

#include "lightmap_ddf.h"

namespace dmLightbaker
{
    struct LightmapResource
    {
        dmLightbakerDDF::Lightmap* m_DDF;
        void* m_Texture;

        LightmapResource() : m_DDF(0), m_Texture(0) {}
    };
}

#endif

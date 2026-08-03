#ifndef LIGHTBAKER_RES_LIGHTMAP_H
#define LIGHTBAKER_RES_LIGHTMAP_H

#include <dmsdk/sdk.h>

#include <vector>

#include "lightmap_ddf.h"

namespace dmLightbaker
{
    struct LightmapResource
    {
        dmLightbakerDDF::Lightmap* m_DDF;
        std::vector<void*> m_Textures;

        LightmapResource() : m_DDF(0) {}
    };
}

#endif

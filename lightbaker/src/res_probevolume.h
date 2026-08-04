#ifndef LIGHTBAKER_RES_PROBEVOLUME_H
#define LIGHTBAKER_RES_PROBEVOLUME_H

#include <dmsdk/sdk.h>

#include <vector>

#include "probevolume_ddf.h"

namespace dmLightbaker
{
    struct ProbeBrickResource
    {
        dmLightbakerDDF::ProbeBrick* m_DDF;

        ProbeBrickResource() : m_DDF(0) {}
    };

    struct ProbeVolumeResource
    {
        dmLightbakerDDF::ProbeVolume* m_DDF;
        std::vector<ProbeBrickResource*> m_Bricks;

        ProbeVolumeResource() : m_DDF(0) {}
    };

    struct ProbeInterpolation
    {
        dmVMath::Vector4 m_SH[3];
        bool m_Inside;
        bool m_Fallback;

        ProbeInterpolation()
        : m_Inside(false)
        , m_Fallback(false)
        {
            m_SH[0] = dmVMath::Vector4(0.0f);
            m_SH[1] = dmVMath::Vector4(0.0f);
            m_SH[2] = dmVMath::Vector4(0.0f);
        }
    };

    bool SampleProbeVolume(
            const ProbeVolumeResource* resource,
            const dmVMath::Vector3& world_position,
            ProbeInterpolation* result);
}

#endif

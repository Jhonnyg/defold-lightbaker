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

#ifndef LIGHTBAKER_RES_PROBEVOLUME_H
#define LIGHTBAKER_RES_PROBEVOLUME_H

#include <dmsdk/dlib/array.h>
#include <dmsdk/sdk.h>

#include "probevolume_ddf.h"

namespace dmLightbaker
{
    struct ProbeBrickResource
    {
        dmLightbakerDDF::ProbeBrick* m_DDF;

        ProbeBrickResource() : m_DDF(0)
        {
        }

    };

    struct ProbeVolumeResource
    {
        dmLightbakerDDF::ProbeVolume* m_DDF;
        dmArray<ProbeBrickResource*>  m_Bricks;
        void*                         m_SunTexture;

        ProbeVolumeResource() : m_DDF(0), m_SunTexture(0)
        {
        }

    };

    struct ProbeInterpolation
    {
        dmVMath::Vector4 m_SH[3];
        dmVMath::Vector4 m_SHL2[3];
        dmVMath::Vector4 m_SHL2Last;
        uint32_t         m_ShOrder;
        bool             m_Inside;
        bool             m_Fallback;

        ProbeInterpolation()
        : m_ShOrder(1)
        , m_Inside(false)
        , m_Fallback(false)
        {
            m_SH[0] = dmVMath::Vector4(0.0f);
            m_SH[1] = dmVMath::Vector4(0.0f);
            m_SH[2] = dmVMath::Vector4(0.0f);
            m_SHL2[0] = dmVMath::Vector4(0.0f);
            m_SHL2[1] = dmVMath::Vector4(0.0f);
            m_SHL2[2] = dmVMath::Vector4(0.0f);
            m_SHL2Last = dmVMath::Vector4(0.0f);
        }

    };

    // Check the grid, SH order and referenced probe bricks before sampling.
    bool ValidateProbeVolume(const ProbeVolumeResource* resource);

    // Interpolate irradiance at a world position. Check m_Fallback on success
    // for positions outside the grid or without usable probes. Invalid data fails.
    bool SampleProbeVolume(
        const ProbeVolumeResource* resource,
        const dmVMath::Vector3& world_position,
        ProbeInterpolation* result);

    // Creates three regular RGBA32F grids for L1 and seven for L2.
    // L2 adds RGB grids for coefficients 4..7 and one RGB grid for coefficient 8.
    // The caller owns the returned buffers and must destroy or transfer them.
    bool BuildProbeVolumeTextureBuffers(
        const ProbeVolumeResource* resource,
        dmBuffer::HBuffer buffers[7],
        uint32_t* buffer_count);
}

#endif

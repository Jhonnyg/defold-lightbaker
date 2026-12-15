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

#include "denoiser.h"

#include <algorithm>
#include <cmath>

#if LIGHTBAKER_HAS_OIDN
#include <OpenImageDenoise/oidn.h>
#endif

namespace lightbaker
{
    namespace
    {
#if LIGHTBAKER_HAS_OIDN
        bool DeviceError(OIDNDevice device, const char* operation, Error* error)
        {
            const char* message = nullptr;
            const OIDNError code = oidnGetDeviceError(device, &message);
            if (code == OIDN_ERROR_NONE)
                return false;
            SetError(error, "OIDN %s failed%s%s", operation, message && *message ? ": " : "", message ? message : "");
            return true;
        }

        OIDNDevice NewCpuDevice(Error* error)
        {
            OIDNDevice device = oidnNewDevice(OIDN_DEVICE_TYPE_CPU);
            if (!device)
            {
                const char* message = nullptr;
                oidnGetDeviceError(nullptr, &message);
                SetError(error, "OIDN CPU device creation failed%s%s", message && *message ? ": " : "", message ? message : "");
                return nullptr;
            }
            oidnCommitDevice(device);
            if (DeviceError(device, "device commit", error))
            {
                oidnReleaseDevice(device);
                return nullptr;
            }
            return device;
        }
#endif
    }

    const char* PreferredDenoiser()
    {
#if LIGHTBAKER_HAS_OIDN
        return "oidn-rtlightmap";
#else
        return "bilateral";
#endif
    }

    bool DenoiserSelfTest(Error* error)
    {
#if LIGHTBAKER_HAS_OIDN
        OIDNDevice device = NewCpuDevice(error);
        if (!device)
            return false;
        oidnReleaseDevice(device);
#else
        (void)error;
#endif
        return true;
    }

    bool DenoiseOidn(uint32_t width,
                     uint32_t height,
                     const std::vector<uint8_t>& valid,
                     std::vector<Vec3>* colors,
                     Error* error)
    {
#if LIGHTBAKER_HAS_OIDN
        static_assert(sizeof(Vec3) == sizeof(float) * 3,
                      "OIDN Float3 input requires tightly packed Vec3 values");
        if (!colors || colors->size() != valid.size() ||
            colors->size() != static_cast<size_t>(width) * height)
        {
            SetError(error, "OIDN input dimensions do not match the lightmap buffers");
            return false;
        }

        OIDNDevice device = NewCpuDevice(error);
        if (!device)
            return false;
        OIDNFilter filter = oidnNewFilter(device, "RTLightmap");
        if (!filter || DeviceError(device, "RTLightmap filter creation", error))
        {
            if (filter)
                oidnReleaseFilter(filter);
            oidnReleaseDevice(device);
            return false;
        }

        std::vector<Vec3> output(colors->size());
        oidnSetSharedFilterImage(filter, "color", colors->data(),
                                 OIDN_FORMAT_FLOAT3, width, height, 0, 0, 0);
        oidnSetSharedFilterImage(filter, "output", output.data(),
                                 OIDN_FORMAT_FLOAT3, width, height, 0, 0, 0);
        oidnCommitFilter(filter);
        bool failed = DeviceError(device, "RTLightmap filter commit", error);
        if (!failed)
        {
            oidnExecuteFilter(filter);
            failed = DeviceError(device, "RTLightmap filter execution", error);
        }

        if (!failed)
        {
            for (size_t index = 0; index < output.size(); ++index)
            {
                if (!valid[index])
                    continue;
                const Vec3& value = output[index];
                if (!std::isfinite(value.x) || !std::isfinite(value.y) ||
                    !std::isfinite(value.z))
                {
                    SetError(error, "OIDN produced a non-finite lightmap texel");
                    failed = true;
                    break;
                }
                (*colors)[index] = {
                    std::max(0.0f, value.x),
                    std::max(0.0f, value.y),
                    std::max(0.0f, value.z)
                };
            }
        }

        oidnReleaseFilter(filter);
        oidnReleaseDevice(device);
        return !failed;
#else
        (void)width;
        (void)height;
        (void)valid;
        (void)colors;
        SetError(error, "OIDN is unavailable for this host platform");
        return false;
#endif
    }
}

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

#ifndef LIGHTBAKER_DENOISER_H
#define LIGHTBAKER_DENOISER_H

#include "scene.h"

#include <cstdint>
#include <vector>

namespace lightbaker
{
    // Return the built-in backend name as a borrowed string literal.
    const char* PreferredDenoiser();

    // Check whether the configured denoising backend can initialize.
    bool DenoiserSelfTest(Error* error);

    // Denoise a width by height linear lightmap in place. The byte mask and
    // colors must each have one entry per texel. Returns false if OIDN is unavailable.
    bool DenoiseOidn(uint32_t width,
                     uint32_t height,
                     const std::vector<uint8_t>& valid,
                     std::vector<Vec3>* colors,
                     Error* error);
}

#endif

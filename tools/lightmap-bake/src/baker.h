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

#ifndef LIGHTBAKER_BAKER_H
#define LIGHTBAKER_BAKER_H

#include "scene.h"

#include <vector>

namespace lightbaker
{
    // Rasterize TEXCOORD_1 and integrate linear light into a padded HDR atlas.
    // The scene and lights stay with the caller. On failure, read error and discard result.
    bool Bake(const Scene& scene,
              const std::vector<Light>& lights,
              const BakeOptions& options,
              BakeResult* result,
              Error* error);

    // Place, trace and filter a world-space probe grid. On success result owns
    // its coefficients, visibility samples and placement statistics.
    bool BakeProbes(const Scene& scene,
                    const std::vector<Light>& lights,
                    const ProbeBakeOptions& options,
                    ProbeBakeResult* result,
                    Error* error);

    // Check front and back face shadow behavior on a small in-memory scene.
    bool ShadowVisibilitySelfTest(Error* error);

    // Write the linear irradiance atlas as a Radiance HDR file.
    bool WriteHdr(const char* path, const BakeResult& result, Error* error);

    // Write a display preview of the atlas without changing the linear result.
    bool WritePreviewPng(const char* path, const BakeResult& result, Error* error);

    // Lay out the grid slices in a PNG for inspecting probe placement and color.
    bool WriteProbePreviewPng(const char* path, const ProbeBakeResult& result, Error* error);
}

#endif

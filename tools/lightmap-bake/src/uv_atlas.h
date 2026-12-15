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

#ifndef LIGHTBAKER_UV_ATLAS_H
#define LIGHTBAKER_UV_ATLAS_H

#include "bake_text.h"

#include <cstdint>

namespace lightbaker
{
    struct UvValidationResult
    {
        uint32_t primitive_count = 0;
        uint32_t missing_uv_primitives = 0;
        uint32_t degenerate_triangles = 0;
        uint32_t overlap_cells = 0;
        char first_issue[256] = {};
    };

    // Pack static primitives into one atlas and write TEXCOORD_1 to the output
    // model. Resolution and padding are in texels. Input geometry is left on disk.
    bool GenerateLightmapUvs(const char* input_path,
                             const char* output_path,
                             uint32_t resolution,
                             uint32_t padding,
                             Error* error);

    // Check the second UV set at the requested resolution. A successful scan
    // can still report overlaps or missing coordinates. Inspect the result counts.
    bool ValidateLightmapUvs(const char* path,
                             uint32_t resolution,
                             UvValidationResult* result,
                             Error* error);
}

#endif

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

#ifndef LIGHTBAKER_PROTO_SCENE_H
#define LIGHTBAKER_PROTO_SCENE_H

#include "scene.h"

#include <vector>

namespace lightbaker
{
    struct ProbeVolumeSummary
    {
        uint32_t format_version = 0;
        uint32_t grid_x = 0;
        uint32_t grid_y = 0;
        uint32_t grid_z = 0;
        uint32_t sh_order = 0;
        uint32_t probe_count = 0;
        uint32_t diagnostic_count = 0;
        uint32_t valid_count = 0;
        uint32_t relocated_count = 0;
        uint32_t repaired_count = 0;
        uint32_t inside_count = 0;
        uint32_t too_close_count = 0;
        uint32_t unrelocatable_count = 0;
        uint32_t failed_relocation_count = 0;
        float maximum_relocation_offset = 0.0f;
        float mean_sample_variance = 0.0f;
        float max_sample_variance = 0.0f;
        uint32_t high_variance_count = 0;
        float coefficient_energy = 0.0f;
        uint64_t filter_visibility_rays = 0;
        uint64_t traced_rays = 0;
    };

    // Read a binary BakeScene and expand its instances, materials and lights
    // into the world-space inputs for a lightmap bake.
    bool LoadBakeScene(const char* path,
                       Scene* scene,
                       std::vector<Light>* lights,
                       BakeOptions* options,
                       Error* error);

    // Read a binary or .textproto probe request. On success source_collection
    // receives a null-terminated resource path for the output and diagnostics.
    bool LoadProbeBakeRequest(const char* path,
                              Scene* scene,
                              std::vector<Light>* lights,
                              ProbeBakeOptions* options,
                              ResourcePath* source_collection,
                              Error* error);

    // Serialize the resolved grid, SH data and diagnostics to a binary probe volume.
    bool WriteProbeVolume(const char* path,
                          const ProbeBakeResult& result,
                          const char* source_collection,
                          Error* error);

    // Check the stored grid dimensions and coefficient counts before reporting statistics.
    bool ReadProbeVolumeSummary(const char* path,
                                ProbeVolumeSummary* summary,
                                Error* error);
}

#endif

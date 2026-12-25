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

#ifndef LIGHTBAKER_REFLECTION_H
#define LIGHTBAKER_REFLECTION_H

#include "transfer.h"
#include "integrator.h"

namespace lightbaker::transfer
{
    // One static box projection and its XZ blend region. Keep separate
    // captures for room-scale and local reflections, or share one (mask 3).
    struct ReflectionProbe
    {
        Vec3 eye;
        uint32_t mask;
        Vec3 lower;
        float min_x;
        Vec3 upper;
        float max_x, min_z, max_z, fade_x, fade_z;
    };

    // Optional companion to a surface bake. The link IDs index that bake's
    // receiver prefix. The publisher supplies its final DGZ1 fingerprint.
    struct Reflections
    {
        const char* output = nullptr;
        uint32_t count = 0;
        ReflectionProbe probes[8] = {};
        uint32_t polished_side = 0;
        uint32_t gap_budget = 0;
        bool fit_eyes = false;
        bool material_aware = false;
        dmArray<uint8_t> bytes;
        uint32_t tag_offset = 0;
    };

    // Check box containment, mask and finite influence ranges for both input formats.
    bool ValidReflectionProbe(const ReflectionProbe& probe);

    // Read the authored boxes and influence regions before tracing the scene.
    bool ReadReflectionLayout(const char* path, Reflections& result, Error* error);

    // Reuse the surface bake's world-space geometry, visibility and samples.
    // Produces the three rough lobes and optionally two sharp lobes per probe.
    void CaptureReflections(const Graph& graph, const Geometry& geometry, const SceneIntegrator& tracer, Reflections& result);

    // Finish the link header and write a new file without replacing an old bake.
    bool SaveReflections(Reflections& result, uint32_t tag, Error* error);
}

#endif

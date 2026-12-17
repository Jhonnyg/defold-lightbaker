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

#ifndef LIGHTBAKER_GLTF_SCENE_H
#define LIGHTBAKER_GLTF_SCENE_H

#include "scene.h"

struct cgltf_data;

namespace lightbaker
{
    // Own the parsed document, its source JSON and all resolved buffers together.
    struct GltfDocument
    {
        cgltf_data* m_Data = 0;

        GltfDocument() = default;
        GltfDocument(const GltfDocument&) = delete;
        GltfDocument& operator=(const GltfDocument&) = delete;
        ~GltfDocument();

        // Load one glTF or GLB for the standalone commands. Collection bakes
        // already receive Bob's compiled meshes through the pipeline plugin.
        bool Load(const char* path, Error* error);
    };

    // Import the active scene in world space. Probe-only bakes may omit UV1.
    bool LoadGltfScene(const char* path, Scene* scene, Error* error, bool require_lightmap_uv = true);
}

#endif

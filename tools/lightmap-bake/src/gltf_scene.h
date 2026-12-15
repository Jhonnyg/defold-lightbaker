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

namespace tinygltf { class Model; }

namespace lightbaker
{
    // Load geometry for both the UV tools and the scene importer, skipping
    // image decoding. The caller retains the model and its buffers.
    bool LoadGltfModel(const char* path, tinygltf::Model* model, Error* error);

    // Load a static .gltf or .glb in world space. Pass false for probe-only
    // geometry that has no lightmap UV set. Unsupported primitives fail the load.
    bool LoadGltfScene(const char* path,
                       Scene* scene,
                       Error* error,
                       bool require_lightmap_uv = true);
}

#endif

#ifndef LIGHTBAKER_GLTF_SCENE_H
#define LIGHTBAKER_GLTF_SCENE_H

#include "scene.h"

#include <string>

namespace lightbaker
{
    bool LoadGltfScene(const std::string& path,
                       Scene* scene,
                       std::string* error,
                       bool require_lightmap_uv = true);
}

#endif

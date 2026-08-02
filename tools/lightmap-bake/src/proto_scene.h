#ifndef LIGHTBAKER_PROTO_SCENE_H
#define LIGHTBAKER_PROTO_SCENE_H

#include "scene.h"

#include <string>
#include <vector>

namespace lightbaker
{
    bool LoadBakeScene(const std::string& path,
                       Scene* scene,
                       std::vector<Light>* lights,
                       BakeOptions* options,
                       std::string* error);
}

#endif

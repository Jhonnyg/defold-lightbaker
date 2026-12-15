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

#ifndef LIGHTBAKER_TRANSFER_LIGHTING_H
#define LIGHTBAKER_TRANSFER_LIGHTING_H

#include "transfer.h"
#include "integrator.h"

namespace dmLightbakerDDF { class SurfaceGIDesc; }

namespace lightbaker::transfer
{
    constexpr uint32_t GROUPS = 3;
    constexpr uint32_t TILE_WORDS = 43;
    struct Tile
    {
        uint8_t depth[100];
        uint16_t color[GROUPS][3][4]; // Direct, bounce, outgoing. Alpha holds distant RGB.
    };
    static_assert(sizeof(Tile) == TILE_WORDS * 4, "DGI4 tile size");

    struct Lighting
    {
        float extent;
        bool distant;
        dmArray<Tile> tiles;
    };

    struct Fixture
    {
        Vec3 position, power, direction;
        float range, clip, outer, inverse_penumbra;
        uint32_t group;
        bool bounce_only;
    };

    struct Rig
    {
        dmArray<Fixture> fixtures;
        dmArray<uint8_t> excluded;
        Vec3 sky;
        float extent = 4;
        uint32_t rays = 0;
        bool smooth = true, exposed = false, distant = false;
    };

    bool Load(const char* path, Geometry* geometry, dmLightbakerDDF::SurfaceGIDesc* settings,
              Rig& rig, std::string* error);
    bool ConfigureRig(const dmLightbakerDDF::SurfaceGIDesc& settings, const Scene& scene,
                      Graph& graph, Rig& rig, std::string* error);
    bool ReadRig(const char* path, const Scene& scene, Graph& graph, Rig& rig, std::string* error);
    bool BakeLighting(const Scene& scene, const Graph& graph, const SceneIntegrator& tracer,
                      const Rig& rig, Lighting& result, std::string* error);
}

#endif

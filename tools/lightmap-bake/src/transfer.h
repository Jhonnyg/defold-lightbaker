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

#ifndef LIGHTBAKER_TRANSFER_H
#define LIGHTBAKER_TRANSFER_H

#include "scene.h"
#include <dmsdk/dlib/array.h>
#ifdef _MSC_VER
// In dmHashTable::Put the nonempty bucket branch guarantees at least
// one iteration initializes prev_entry. MSVC misses that in the 1.14.2 SDK.
#pragma warning(push)
#pragma warning(disable: 4701 4703)
#endif
#include <dmsdk/dlib/hashtable.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace lightbaker::transfer
{
    constexpr uint32_t SAMPLE_COUNT = 8;
    constexpr uint32_t LINK_COUNT = 128;
    constexpr uint32_t MAX_PATCHES = 65535;
    constexpr uint32_t INVALID = 0xffffffffu;

    // Indexed per instance, even for repeated copies of one mesh.
    struct Geometry
    {
        Scene scene;
        dmArray<uint32_t> indices;
        // Exclusive triangle ends for the per-instance material bounds.
        dmArray<uint32_t> primitive_ends;
        uint32_t vertex_count = 0;
    };

    struct Sample
    {
        Vec3 position, geometric, normal, diffuse_over_pi;
        float area;
    };
    struct Patch
    {
        uint64_t key;
        Sample samples[SAMPLE_COUNT];
    };
    struct Vertex
    {
        Vec3 position, normal;
        uint32_t patch;
        float score;
        // Largest incident edge in patch cells. Nonpositive if interpolation is unsafe.
        float span;
    };
    struct Detail
    {
        float scale = 0;
        uint32_t lo[3] = {}, hi[3] = {};
    };

    // ST03 reserves the top bit of the 14-bit X coordinate for fine cells.
    constexpr uint32_t FINE = 8192;
    constexpr uint64_t FINE_KEY = uint64_t(FINE) << 49;

    struct Binding
    {
        uint32_t taps[4];
    };

    struct Graph
    {
        Vec3 origin, upper;
        double spacing;
        Detail detail;
        // Surface receivers form a stable prefix. Remaining rows contribute
        // lighting without introducing new mesh bindings or filter neighbours.
        uint32_t receiver_count = 0;
        dmArray<uint8_t> receiver_only;
        dmArray<Patch> patches;
        dmHashTable64<uint32_t> lookup;
        dmArray<Vertex> vertices;
        // Optional interpolation across small triangles with varying normals.
        dmArray<Binding> smooth;

        // Low 16 bits hold a patch ID, high 16 bits a binary16 weight.
        dmArray<uint32_t> links;
    };

    struct Reflections;

    // Trace static surface links and publish a compressed package. In authored
    // mode the input request supplies spacing, rays and fixture rules. Otherwise
    // lighting is an optional rig path and zero spacing selects automatic sizing.
    // bindings optionally names a new scratch file for Bob's per-placement UVs.
    // smooth_curves enables the four-patch fit on small curved faces.
    // reflections optionally requests a new sidecar from the same scene.
    bool Bake(const char* input, const char* output, uint32_t rays, double spacing,
              const char* lighting, bool authored, const char* bindings, bool smooth_curves,
              Reflections* reflections, Error* error);
    struct Lighting;

    // Stage and publish the graph, including fixed lighting when supplied.
    // A failed write leaves the previous package in place.
    bool WritePackage(const Graph& graph, const Lighting* lighting, const char* output, const char* bindings,
                      Reflections* reflections, Error* error);

    // Nonnegative finite input <= 65504. Round once, including subnormals.
    inline uint32_t Half(double value)
    {
        if (value <= 0) return 0;
        int exponent;
        std::frexp(value, &exponent);
        exponent = std::max(-14, exponent - 1);
        return ((exponent + 14) << 10) + uint32_t(std::nearbyint(std::ldexp(value, 10 - exponent)));
    }
}

#endif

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

#ifndef LIGHTBAKER_INTEGRATOR_H
#define LIGHTBAKER_INTEGRATOR_H

#include "scene.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace lightbaker
{
    struct MaterialSample
    {
        Vec3  base_color;
        Vec3  emissive;
        float alpha = 1.0f;
    };

    struct SurfaceHit
    {
        Vec3     position;
        Vec3     normal;
        Vec2     texcoord;
        uint32_t material = 0;
        uint32_t triangle = 0;
        float    distance = 0.0f;
        bool     back_face = false;
    };

    struct DirectionalSample
    {
        Vec3 direction;

        // Importance-weighted to match a sphere or cosine-hemisphere sample.
        Vec3 radiance;
    };

    struct ProbeRadianceSample
    {
        DirectionalSample sphere;
        DirectionalSample emitter;
    };

    class IntegratorRng
    {
        public:
        // Seed a repeatable random sequence for one sample or job.
        explicit IntegratorRng(uint32_t seed);

        // Advance the generator and return a 32-bit sample.
        uint32_t Next();

        // Return the next sample in [0, 1).
        float    Uniform();

        private:
        uint32_t m_State;
    };

    // Shared world-space transport used by both UV-space lightmaps and probe
    // volumes. It owns the Embree acceleration structure, while rasterization
    // and output encoding remain in their respective bakers.
    class SceneIntegrator
    {
        public:
        SceneIntegrator();
        ~SceneIntegrator();

        SceneIntegrator(const SceneIntegrator&) = delete;
        SceneIntegrator& operator=(const SceneIntegrator&) = delete;

        // Build the ray scene before tracing. The caller must keep both scene and
        // lights alive and unchanged while the integrator is in use.
        bool Build(const Scene& scene,
                   const std::vector<Light>& lights,
                   Error* error);

        // Evaluate the material at its base UV, including texture transforms and wrapping.
        MaterialSample SampleMaterial(uint32_t material_index, const Vec2& uv) const;

        // Return true if alpha testing discards this material sample.
        bool           IsMasked(uint32_t material_index, const Vec2& uv) const;

        // Find the nearest surviving hit in the ray interval. Disable back-face
        // culling for two-sided queries such as probe placement.
        bool Intersect(const Vec3& origin,
                       const Vec3& direction,
                       float near_distance,
                       float far_distance,
                       SurfaceHit* hit,
                       bool cull_back_faces = true) const;

        // Return true if a shadow caster blocks this segment after alpha testing.
        bool Occluded(const Vec3& origin,
                      const Vec3& direction,
                      float near_distance,
                      float far_distance,
                      float* blocker_distance = nullptr) const;

        // Find a surface within maximum_distance world units. Read hit only on success.
        bool ClosestSurface(const Vec3& position,
                            float maximum_distance,
                            SurfaceHit* hit) const;

        // Evaluate visible direct light at a world-space point. Epsilon offsets
        // shadow rays from the surface. The ray count accumulates across calls.
        Vec3 EvaluateDirect(const Vec3& position,
                            const Vec3& normal,
                            float epsilon,
                            uint64_t* ray_count) const;

        // Follow a ray through up to depth further diffuse bounces. Pass per-job
        // random state and a ray counter owned by the calling worker.
        Vec3 TraceRadiance(const Vec3& origin,
                           const Vec3& direction,
                           uint32_t depth,
                           float epsilon,
                           IntegratorRng* rng,
                           uint64_t* ray_count) const;

        // Prepare emissive triangle selection once before starting probe workers.
        void PrepareProbeEmitters();

        // Both directions contribute to one estimate, but must be projected into SH separately.
        ProbeRadianceSample SampleProbe(const Vec3& position, uint32_t depth, float epsilon,
                                        IntegratorRng* rng, uint64_t* ray_count, bool exclude_direct_emission) const;

        // Sample the cosine-weighted hemisphere about the unit surface normal.
        static Vec3 SampleCosineDirection(const Vec3& normal, IntegratorRng* rng);

        // Sample a direction uniformly over the unit sphere.
        static Vec3 SampleSphereDirection(IntegratorRng* rng);

        private:
        enum class RayQuery
        {
            Surface, TwoSidedSurface, Shadow, EmitterVisibility
        };
        bool TraceIntersection(const Vec3& origin, const Vec3& direction, float near_distance,
                               float far_distance, SurfaceHit* hit, RayQuery query,
                               uint32_t emitter_triangle = UINT32_MAX) const;
        DirectionalSample SampleEmitter(const Vec3& origin, const Vec3* receiver_normal,
                                        float epsilon, IntegratorRng* rng,
                                        uint64_t* ray_count) const;
        Vec3 TracePath(const Vec3& origin, const Vec3& direction, uint32_t depth,
                       float epsilon, IntegratorRng* rng, uint64_t* ray_count,
                       float direction_pdf, bool include_hit_emission = true) const;
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}

#endif

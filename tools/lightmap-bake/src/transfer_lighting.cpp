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

#include "transfer_lighting.h"
#include "bake_jobs.h"
#include <cstdio>

namespace lightbaker::transfer
{
    namespace
    {
        constexpr float PI = 3.14159265358979323846f;
        constexpr float MIN_T = 1e-5f;

        struct Fields
        {
            Vec3 direct[GROUPS], bounce[GROUPS], outgoing[GROUPS], distant[GROUPS];
        };

        struct Hemisphere
        {
            Vec3  directions[100];
            float weights[100];

            // Same octahedral map and texel order as the DRP contact shader.
            Hemisphere()
            {
                float sum = 0;
                for (int k = 0; k < 100; ++k)
                {
                    float u = (k % 10 + .5f) * .1f - .5f;
                    float v = (k / 10 + .5f) * .1f - .5f;
                    Vec3 d = { u + v, u - v, 1 - std::abs(u + v) - std::abs(u - v) };
                    float length = Length(d);
                    directions[k] = d / length;
                    // Projected solid angle per square texel.
                    weights[k] = directions[k].z / (length * length * length);
                    sum += weights[k];
                }

                for (float& w : weights)
                {
                    w /= sum;
                }
            }

        };

        struct Solver
        {
            const Scene&           scene;
            const SceneIntegrator& tracer;
            const Rig&             rig;
            const Graph&           graph;
            float                  limit, bias;
            Fields*                fields;
            Tile*                  tiles;
            Hemisphere             hemisphere;

            // Contact visibility and live transfer keep the full geometry.
            // Only fixed-light paths may pass through excluded fixture shells.
            bool FixedHit(Vec3 origin, Vec3 dir, float distance, SurfaceHit& hit) const
            {
                float near = MIN_T;
                while (near < distance && tracer.Intersect(origin, dir, near, distance, &hit, false))
                {
                    if (!rig.excluded[hit.material])
                    {
                        return true;
                    }

                    // Embree can round the returned distance one ULP below the
                    // lower bound on SSE2. Always advance past both values.
                    near = std::nextafter(std::max(near, hit.distance), INFINITY);
                }

                return false;
            }

            float Contact(const Sample& q, Tile& tile) const
            {
                Vec3 n = q.geometric;
                Vec3 t = Normalize(Cross(n, std::abs(n.y) < .9f ? Vec3{ 0, 1, 0 } : Vec3{ 1, 0, 0 }));
                Vec3 b = Cross(n, t);
                Vec3 origin = q.position + n * bias;
                float sky = 0;
                for (int i = 0; i < 100; ++i)
                {
                    Vec3 d = hemisphere.directions[i];
                    SurfaceHit hit;
                    // An obstacle beyond contact range still occludes the sky.
                    if (tracer.Intersect(origin, t * d.x + b * d.y + n * d.z, MIN_T, limit, &hit, false))
                    {
                        tile.depth[i] = uint8_t(std::nearbyint(std::min(hit.distance / rig.extent, 1.f) * 255));
                    }
                    else
                    {
                        tile.depth[i] = 255;
                        sky += hemisphere.weights[i];
                    }
                }

                return sky;
            }

            // Irradiance / pi before receiver albedo. near_clip pulls the
            // shadow endpoint away from the fixture, independent of surface bias.
            void Illuminate(Vec3 p, Vec3 geometric, Vec3 normal, Vec3* direct, Vec3* mixed) const
            {
                Vec3 origin = p + geometric * bias;
                for (uint32_t i = 0; i < rig.fixtures.Size(); ++i)
                {
                    const Fixture& f = rig.fixtures[i];
                    Vec3 delta = f.position - p;
                    float ds = Dot(delta, delta);
                    if (ds >= f.range * f.range || ds <= std::max(1e-8f, f.clip * f.clip) || Dot(geometric, delta) <= 0)
                    {
                        continue;
                    }

                    float d = std::sqrt(ds);
                    Vec3 ray = delta / d;
                    float factor = Dot(normal, ray);
                    if (factor <= 0)
                    {
                        continue;
                    }

                    if (f.inverse_penumbra > 0)
                    {
                        float x = std::clamp((-Dot(ray, f.direction) - f.outer) * f.inverse_penumbra, 0.f, 1.f);
                        if (!x)
                        {
                            continue;
                        }

                        factor *= x * x * (3 - 2 * x);
                    }

                    if (rig.smooth)
                    {
                        float x = d / f.range;
                        float falloff = 1 - x * x * x * x;
                        factor *= falloff * falloff;
                    }

                    delta = f.position - origin;
                    float end = Length(delta);
                    SurfaceHit hit;
                    if (end > f.clip && FixedHit(origin, delta / end, end - f.clip, hit))
                    {
                        continue;
                    }

                    // Mixed fixtures illuminate bounce sources, including explicit
                    // secondary hits, but their direct term is supplied at runtime.
                    Vec3* target = f.bounce_only && mixed ? mixed : direct;
                    target[f.group] += f.power * (factor / (PI * ds));
                }
            }

            static Vec3 Cosine(Vec3 n, float u, float angle)
            {
                Vec3 t = Normalize(Cross(n, std::abs(n.x) < .9f ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 }));
                float r = std::sqrt(u);
                return t * (r * std::cos(angle)) + Cross(n, t) * (r * std::sin(angle)) + n * std::sqrt(1 - u);
            }

            // Trace the fixed bounce at the actual surface hit when requested.
            // Sky misses are direct lighting and never enter the bounce sum.
            float Integrate(const Sample& q, float cell, IntegratorRng& rng, Fields& tap, float& sky) const
            {
                const uint32_t count = rig.rays / SAMPLE_COUNT;
                float offset = rng.Uniform(), phase = rng.Uniform();
                Vec3 origin = q.position + q.geometric * bias;
                float free = 0;
                for (uint32_t k = 0; k < count; ++k)
                {
                    Vec3 dir = Cosine(q.normal, (k + offset) / count, (k * .61803398875f + phase) * (2 * PI));
                    SurfaceHit hit;
                    if (!FixedHit(origin, dir, limit, hit))
                    {
                        free += 1;
                        sky += 1;
                        continue;
                    }

                    free += std::min(hit.distance / cell, 1.f);
                    if (Dot(dir, q.geometric) <= 0)
                    {
                        continue;
                    }

                    const Triangle& tri = scene.triangles[hit.triangle];
                    Vec3 g = Normalize(Cross(tri.position[1] - tri.position[0], tri.position[2] - tri.position[0]));
                    Vec3 n = hit.back_face ? -hit.normal : hit.normal;
                    if (Dot(g, n) <= 0)
                    {
                        n = g;
                    }

                    if (Dot(g, dir) > 0)
                    {
                        g = -g;
                        n = -n;
                    }

                    Vec3 direct[GROUPS] = {};
                    Illuminate(hit.position, g, n, direct, nullptr);
                    if (rig.sky.x || rig.sky.y || rig.sky.z)
                    {
                        float u = rng.Uniform();
                        Vec3 ray = Cosine(n, u, rng.Uniform() * (2 * PI));
                        SurfaceHit blocker;
                        if (!FixedHit(hit.position + g * bias, ray, limit, blocker))
                        {
                            direct[0] += rig.sky;
                        }
                    }

                    Vec3 color = tracer.SampleMaterial(hit.material, hit.texcoord).base_color;
                    float fraction = hit.distance / rig.extent;
                    float x = std::clamp((fraction * fraction - .64f) / .36f, 0.f, 1.f);
                    for (uint32_t group = 0; group < GROUPS; ++group)
                    {
                        Vec3 value = direct[group] * color;
                        tap.bounce[group] += value;
                        if (rig.distant)
                        {
                            tap.distant[group] += value * (x * x * (3 - 2 * x));
                        }
                    }
                }

                sky /= count;
                free /= count;
                return rig.exposed ? free * free + .01f : 1;
            }

            void Solve(uint32_t id) const
            {
                const Patch& patch = graph.patches[id];
                float open = Contact(patch.samples[0], tiles[id]);
                float cell = graph.detail.scale && (patch.key & FINE_KEY) ? 1 / graph.detail.scale : float(graph.spacing);
                // Each receiver owns its sequence. Parallel schedules and
                // variable numbers of secondary hits cannot affect other rows.
                IntegratorRng rng(42u + id * 0x9e3779b9u);
                Fields& result = fields[id];
                result = {};
                float total = 0;
                for (const Sample& q : patch.samples)
                {
                    Fields tap = {};
                    Vec3 mixed[GROUPS] = {};
                    Illuminate(q.position, q.geometric, q.normal, tap.direct, mixed);
                    float sky = 0;
                    float weight = rig.rays ? Integrate(q, cell, rng, tap, sky) : 1;
                    total += weight;
                    for (uint32_t g = 0; g < GROUPS; ++g)
                    {
                        Vec3 incident = tap.direct[g];
                        if (!g)
                        {
                            incident += rig.sky * open;
                        }

                        // Receiver weighting must not alter outgoing power.
                        result.outgoing[g] += (incident + mixed[g]) * q.diffuse_over_pi * PI;
                        Vec3 direct = !g && rig.exposed ? tap.direct[0] + rig.sky * sky : incident;
                        result.direct[g] += direct * weight;
                        result.bounce[g] += tap.bounce[g] * weight;
                        result.distant[g] += tap.distant[g] * weight;
                    }
                }

                for (uint32_t g = 0; g < GROUPS; ++g)
                {
                    result.outgoing[g] = result.outgoing[g] / SAMPLE_COUNT;
                    result.direct[g] = result.direct[g] / total;
                    if (rig.rays)
                    {
                        float scale = SAMPLE_COUNT / (total * rig.rays);
                        result.bounce[g] = result.bounce[g] * scale;
                        result.distant[g] = result.distant[g] * scale;
                    }
                }
            }

        };

        uint64_t LightPatch(const void* context, uint32_t index)
        {
            const Solver* solver = (const Solver*)context;
            solver->Solve(index);
            return 0;
        }

        // Native transfer uses one source patch per nonempty span. Gather
        // using the exact binary16 probabilities the runtime will consume.
        void Project(const uint32_t* links, const Fields* fields, Fields& receiver)
        {
            for (uint32_t i = 0; i < LINK_COUNT; ++i)
            {
                uint32_t half = links[i] >> 16;
                if (!half)
                {
                    continue;
                }

                int exponent = half >> 10;
                float weight = std::ldexp(float((half & 1023) + (exponent ? 1024 : 0)), std::max(1, exponent) - 25);
                const Fields& source = fields[links[i] & 65535];
                for (uint32_t g = 0; g < GROUPS; ++g)
                {
                    receiver.bounce[g] += source.outgoing[g] * weight;
                }
            }
        }

        bool Pack(const Fields& f, Tile& tile)
        {
            for (uint32_t g = 0; g < GROUPS; ++g)
            {
                Vec3 far = f.distant[g];
                const Vec3 rgb[] = { f.direct[g], f.bounce[g], f.outgoing[g] };
                const float extra[] = { far.x, far.y, far.z };
                for (int i = 0; i < 3; ++i)
                {
                    const float row[] = { rgb[i].x, rgb[i].y, rgb[i].z, extra[i] };
                    for (int j = 0; j < 4; ++j)
                    {
                        if (!(row[j] >= 0 && row[j] <= 65504))
                        {
                            return false;
                        }

                        tile.color[g][i][j] = uint16_t(Half(row[j]));
                    }
                }
            }

            return true;
        }

    }

    bool BakeLighting(const Scene& scene, const Graph& graph, const SceneIntegrator& tracer,
                      const Rig& rig, Lighting& result, Error* error)
    {
        uint32_t count = graph.patches.Size();
        result.extent = rig.extent;
        result.distant = rig.distant;
        result.tiles.EnsureSize(count);
        dmArray<Fields> fields;
        fields.EnsureSize(count);
        Solver solver = { scene, tracer, rig, graph, Length(graph.upper - graph.origin) * 1.01f,
                          std::min(.002f, rig.extent * .0005f), fields.Begin(), result.tiles.Begin(), {} };
        RunBakeJobs("FixedLighting", LightPatch, &solver, count, 128);

        for (uint32_t i = 0; i < count; ++i)
        {
            if (!rig.rays)
            {
                Project(graph.links.Begin() + i * LINK_COUNT, fields.Begin(), fields[i]);
            }

            if (!Pack(fields[i], result.tiles[i]))
            {
                SetError(error, "Invalid or out-of-range DGI4 lighting at patch %u", i);
                return false;
            }
        }

        std::printf("DGI4 lighting: %u fixtures, 3 groups, %u fixed rays per patch, contact range %g\n",
                    rig.fixtures.Size(), rig.rays, rig.extent);
        return true;
    }

}

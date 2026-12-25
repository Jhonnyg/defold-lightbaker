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
#include "reflection.h"
#include "lightbaker_ddf.pb.h"
#include "integrator.h"
#include "bake_jobs.h"
#include <dmsdk/dlib/math.h>
#include <dmsdk/dlib/time.h>
#include <dmsdk/dlib/vmath.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lightbaker::transfer
{
    namespace
    {
        constexpr double PI = 3.14159265358979323846;
        constexpr double GOLDEN = 0.6180339887498949;
        constexpr uint32_t MAX_RAYS = 1024;
        constexpr uint32_t BATCH = 128;
        constexpr uint32_t MASK_MIN_SAMPLES = 12;
        constexpr uint32_t MASK_RETRY_SAMPLES = 256;

        struct Face
        {
            Vec3     normal;
            float    area, sample_area;
            uint32_t label, first, count, kept, fallback, corners[3];
        };

        // Keep only a triangle and quadrature index until the final selection.
        struct Point
        {
            uint64_t key;
            uint32_t face, index;
        };

        Vec3 Barycentric(uint32_t i, uint32_t count)
        {
            // Indices after the regular sequence refer to a second, offset
            // sequence for tiny opaque islands on otherwise transparent faces.
            double phase = 0.5;
            if (i >= count)
            {
                i -= count;
                count = MASK_RETRY_SAMPLES;
                phase = 0.125;
            }

            if (count == 1)
            {
                return { 1.f / 3, 1.f / 3, 1.f / 3 };
            }

            double u = std::sqrt((i + 0.5) / count);
            double v = i * GOLDEN + phase;
            v -= std::floor(v);
            return { float(1 - u), float(u * (1 - v)), float(u * v) };
        }

        // Match the reference sample positions, including on patch boundaries.
        float Blend(Vec3 b, float x, float y, float z)
        {
            return std::fma(b.z, z, std::fma(b.y, y, b.x * x));
        }

        Vec3 Mix(const Vec3* v, Vec3 b)
        {
            return { Blend(b, v[0].x, v[1].x, v[2].x),
                     Blend(b, v[0].y, v[1].y, v[2].y),
                     Blend(b, v[0].z, v[1].z, v[2].z) };
        }

        Vec2 Texcoord(const Triangle& tri, Vec3 b)
        {
            const Vec2* uv = tri.texcoord;
            return { Blend(b, uv[0].x, uv[1].x, uv[2].x),
                     Blend(b, uv[0].y, uv[1].y, uv[2].y) };
        }

        bool Finite(Vec3 v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        uint64_t CellCoordinate(float distance, double spacing)
        {
            return (uint64_t)dmMath::Clamp(distance / spacing, 0.0, 16383.0);
        }

        // A patch groups points with the same material and dominant normal
        // inside one spatial cell. The detail grid uses the high bit of X.
        uint64_t Key(const Graph& graph, Vec3 position, uint32_t label)
        {
            Vec3 delta = position - graph.origin;
            const Detail& box = graph.detail;
            if (box.scale)
            {
                Vec3 p = delta * box.scale;
                if (p.x >= box.lo[0] && p.x < box.hi[0] && p.y >= box.lo[1] && p.y < box.hi[1] &&
                    p.z >= box.lo[2] && p.z < box.hi[2])
                {
                    return FINE_KEY | (uint64_t(p.x) << 49) | (uint64_t(p.y) << 35) | (uint64_t(p.z) << 21) | label;
                }
            }

            return (CellCoordinate(delta.x, graph.spacing) << 49) |
                   (CellCoordinate(delta.y, graph.spacing) << 35) |
                   (CellCoordinate(delta.z, graph.spacing) << 21) | label;
        }

        uint32_t Lookup(const Graph& graph, Vec3 position, uint32_t label, uint32_t fallback)
        {
            const uint32_t* id = graph.lookup.Get(Key(graph, position, label));
            return id ? *id : fallback;
        }

        bool Prepare(const Geometry& geo, dmArray<Face>& faces, Graph& graph, Error* error)
        {
            const Scene& scene = geo.scene;
            graph.origin = scene.bounds_min;
            graph.upper = scene.bounds_max;
            Vec3 diagonal = graph.upper - graph.origin;
            float extent = std::max({ diagonal.x, diagonal.y, diagonal.z });
            double total = 0;
            // transfer::Load already limits the input to 36 million indices.
            faces.SetCapacity(uint32_t(scene.triangles.size()));
            for (const Triangle& triangle : scene.triangles)
            {
                if (triangle.material >= (1u << 21) / 6)
                {
                    SetError(error, "Surface transfer requires a 21-bit surface label");
                    return false;
                }

                const Vec3* p = triangle.position;
                for (int c = 0; c < 3; ++c)
                {
                    if (!Finite(p[c]) || !Finite(triangle.normal[c]) ||
                        !std::isfinite(triangle.texcoord[c].x) || !std::isfinite(triangle.texcoord[c].y))
                    {
                        SetError(error, "Non-finite transfer geometry at triangle %u", faces.Size());
                        return false;
                    }
                }

                Face face = {};
                Vec3 a = p[1] - p[0], b = p[2] - p[0];
                const dmVMath::Vector3 cross = dmVMath::Cross(dmVMath::Vector3(a.x, a.y, a.z), dmVMath::Vector3(b.x, b.y, b.z));
                Vec3 g = { cross.getX(), cross.getY(), cross.getZ() };
                float length = Length(g);
                face.area = length * 0.5f;
                if (face.area > 0)
                {
                    face.normal = { g.x / length, g.y / length, g.z / length };
                    if (Dot(face.normal, triangle.normal[0]) < 0)
                    {
                        face.normal = -face.normal;
                    }

                    float dominant = face.normal.x;
                    uint32_t axis = 0;
                    if (std::abs(face.normal.y) > std::abs(dominant))
                    {
                        axis = 1;
                        dominant = face.normal.y;
                    }

                    if (std::abs(face.normal.z) > std::abs(dominant))
                    {
                        axis = 2;
                        dominant = face.normal.z;
                    }

                    face.label = triangle.material * 6 + axis * 2 + (dominant < 0);
                    total += face.area;
                }

                faces.Push(face);
            }

            if (!graph.spacing)
            {
                graph.spacing = std::max(extent / 8192., std::sqrt(total / 16000.));
            }

            if (!(total > 0) || !std::isfinite(total) || !(graph.spacing > 0) ||
                !std::isfinite(graph.spacing) || !std::isfinite(Length(diagonal)) || extent / graph.spacing >= 16383)
            {
                SetError(error, "Invalid transfer area or spacing (maximum 16,383 cells per axis)");
                return false;
            }

            return true;
        }

        bool OverlapsAxis(const Detail& box, uint32_t axis, float x, float y, float z)
        {
            return dmMath::Max(x, dmMath::Max(y, z)) >= box.lo[axis] &&
                   dmMath::Min(x, dmMath::Min(y, z)) < box.hi[axis];
        }

        bool CrossesDetail(const Graph& graph, const Triangle& triangle)
        {
            const Detail& box = graph.detail;
            Vec3 a = (triangle.position[0] - graph.origin) * box.scale;
            Vec3 b = (triangle.position[1] - graph.origin) * box.scale;
            Vec3 c = (triangle.position[2] - graph.origin) * box.scale;
            return OverlapsAxis(box, 0, a.x, b.x, c.x) &&
                   OverlapsAxis(box, 1, a.y, b.y, c.y) &&
                   OverlapsAxis(box, 2, a.z, b.z, c.z);
        }

        bool ComparePoints(const Point& a, const Point& b)
        {
            return a.key != b.key ? a.key < b.key : a.index < b.index;
        }

#include "transfer_refine.inl"

        // Find nearby patches along the mesh, including across changes in
        // dominant projection axis. Never search through a gap to another mesh.
        struct Fit
        {
            uint32_t ids[4];
            float weights[4];
        };

        void Consider(const Graph& graph, const Vertex& v, uint32_t id, Fit& fit)
        {
            if (id == INVALID)
            {
                return;
            }
            const Patch& patch = graph.patches[id];
            if ((patch.key & 0x1fffff) / 6 != (graph.patches[v.patch].key & 0x1fffff) / 6)
            {
                return;
            }

            Vec3 center = {}, normal = {};
            for (const Sample& s : patch.samples)
            {
                center = center + s.position;
                normal = normal + s.normal;
            }
            float cosine = Dot(v.normal, Normalize(normal));
            Vec3 d = (center / float(SAMPLE_COUNT) - v.position) *
                     (patch.key & FINE_KEY ? graph.detail.scale : float(1.0 / graph.spacing));
            float cost = Dot(d, d) + 3.f * (1.f - cosine);
            if (cosine < .55f || cost >= 3.f)
            {
                return;
            }

            float weight = std::exp(-1.6f * cost);
            for (uint32_t j = 0; j < 4; ++j)
            {
                if (fit.weights[j] > 0 && fit.ids[j] == id)
                {
                    break;
                }
                if (weight > fit.weights[j])
                {
                    std::swap(weight, fit.weights[j]);
                    std::swap(id, fit.ids[j]);
                }
            }
        }

        void SmoothCurves(const Geometry& geo, const dmArray<Face>& faces, Graph& graph, const Layout& layout)
        {
            uint32_t count = graph.vertices.Size();
            dmArray<Fit> fits;
            fits.EnsureSize(count);
            graph.smooth.EnsureSize(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                fits[i] = {};
                graph.smooth[i] = {};
            }

            for (uint32_t t = 0; t < faces.Size(); ++t)
            {
                const Face& f = faces[t];
                if (!f.kept)
                {
                    continue;
                }
                const Triangle& tri = geo.scene.triangles[t];
                float alignment = 1.f;
                float edge = 0;
                for (uint32_t k = 0; k < 3; ++k)
                {
                    uint32_t next = (k + 1) % 3;
                    alignment = std::min(alignment, Dot(tri.normal[k], tri.normal[next]));
                    edge = std::max(edge, Length(tri.position[k] - tri.position[next]));
                }
                if (alignment > .9999f || alignment < .5f)
                {
                    continue;
                }

                for (uint32_t k = 0; k < 3; ++k)
                {
                    uint32_t index = geo.indices[t * 3 + k];
                    const Vertex& v = graph.vertices[index];
                    if (v.patch == INVALID || Dot(f.normal, v.normal) < .8f)
                    {
                        continue;
                    }
                    float spacing = graph.patches[v.patch].key & FINE_KEY ? 1.f / graph.detail.scale : float(graph.spacing);
                    if (edge > 1.5f * spacing)
                    {
                        continue;
                    }

                    Fit& fit = fits[index];
                    uint32_t id = layout.independent ? f.fallback : layout.RouteHit(f.fallback, v.position, f.normal, false);
                    Consider(graph, v, id, fit);
                    for (uint32_t j = 0; j < 3; ++j)
                    {
                        Consider(graph, v, graph.vertices[geo.indices[t * 3 + j]].patch, fit);
                    }
                }
            }

            // One more ring gives vertices near a cell boundary the same
            // candidate set on either side. Read the previous fits throughout
            // this pass so triangle traversal order cannot change propagation.
            dmArray<Fit> initial;
            initial.EnsureSize(count);
            std::copy(fits.Begin(), fits.End(), initial.Begin());
            for (uint32_t t = 0; t < faces.Size(); ++t)
            {
                if (!faces[t].kept)
                {
                    continue;
                }
                for (uint32_t k = 0; k < 3; ++k)
                {
                    uint32_t i = geo.indices[t * 3 + k];
                    if (initial[i].weights[0] == 0.f)
                    {
                        continue;
                    }
                    for (uint32_t j = 1; j <= 2; ++j)
                    {
                        const Fit& neighbour = initial[geo.indices[t * 3 + (k + j) % 3]];
                        for (uint32_t q = 0; q < 4 && neighbour.weights[q] > 0.f; ++q)
                        {
                            Consider(graph, graph.vertices[i], neighbour.ids[q], fits[i]);
                        }
                    }
                }
            }

            // UNORM16 weights must add up to exactly one. Keep the strongest
            // tap first for the existing flat surface anchor.
            for (uint32_t i = 0; i < count; ++i)
            {
                const Fit& f = fits[i];
                float sum = f.weights[0] + f.weights[1] + f.weights[2] + f.weights[3];
                if (sum == 0.f)
                {
                    continue;
                }
                uint32_t remaining = 65535;
                Binding& row = graph.smooth[i];
                for (uint32_t j = 1; j < 4 && f.weights[j] > 0; ++j)
                {
                    uint32_t w = uint32_t(f.weights[j] * 65535.f / sum + .5f);
                    row.taps[j] = (w << 16) | f.ids[j];
                    remaining -= w;
                }
                row.taps[0] = (remaining << 16) | f.ids[0];
            }
        }

        bool Place(const Geometry& geo, const SceneIntegrator& tracer, dmArray<Face>& faces,
                   Graph& graph, Layout& layout, bool auto_spacing, Error* error)
        {
            uint32_t count = 0;
            double density = 12.0 / (graph.spacing * graph.spacing);
            for (uint32_t t = 0; t < faces.Size(); ++t)
            {
                Face& f = faces[t];
                f.count = uint32_t(std::min(65536.0, std::ceil(f.area * density)));
                if (graph.detail.scale && f.count < 65536)
                {
                    float scale = graph.detail.scale;
                    float fine = std::ceil(f.area * (12.f * (scale * scale)));
                    if (fine > f.count && CrossesDetail(graph, geo.scene.triangles[t]))
                    {
                        f.count = uint32_t(std::min(65536.f, fine));
                    }
                }

                if (f.count && geo.scene.materials[geo.scene.triangles[t].material].alpha_mode == AlphaMode::Mask)
                {
                    f.count = std::max(MASK_MIN_SAMPLES, f.count);
                }

                count += f.count;
                if (count > 12000000)
                {
                    SetError(error, "More than 12M transfer samples, increase --spacing");
                    return false;
                }
            }

            // Preserve the quadrature index of each survivor in face order.
            // Sorting the cell keys must not change the fallback sample on a face.
            dmArray<uint32_t> samples;
            dmArray<Point> points;
            samples.SetCapacity(count);
            points.SetCapacity(count);
            uint32_t active = 0, recovered = 0, missed = 0;
            for (uint32_t t = 0; t < faces.Size(); ++t)
            {
                Face& f = faces[t];
                f.fallback = INVALID;
                if (!f.count)
                {
                    continue;
                }

                ++active;
                const Triangle& tri = geo.scene.triangles[t];
                const bool mask = geo.scene.materials[tri.material].alpha_mode == AlphaMode::Mask;
                f.first = samples.Size();
                f.sample_area = float(double(f.area) / f.count);
                for (uint32_t i = 0; i < f.count; ++i)
                {
                    if (!mask || !tracer.IsMasked(tri.material, Texcoord(tri, Barycentric(i, f.count))))
                    {
                        samples.Push(i);
                    }
                }

                if (mask && samples.Size() == f.first)
                {
                    uint32_t hits = 0;
                    for (uint32_t i = f.count; i < f.count + MASK_RETRY_SAMPLES; ++i)
                    {
                        if (tracer.IsMasked(tri.material, Texcoord(tri, Barycentric(i, f.count))))
                        {
                            continue;
                        }

                        if (++hits == 1)
                        {
                            samples.Push(i);
                        }
                    }

                    // A recovered point carries only the estimated opaque area.
                    f.sample_area = f.area * (float(hits) / MASK_RETRY_SAMPLES);
                    if (hits)
                    {
                        ++recovered;
                    }
                    else
                    {
                        ++missed;
                    }
                }

                f.kept = samples.Size() - f.first;
                for (uint32_t i = f.first; i < samples.Size(); ++i)
                {
                    points.Push({ 0, t, i });
                }
            }

            count = samples.Size();
            if (!count)
            {
                SetError(error, "No opaque surface samples survived the material masks");
                return false;
            }

            std::printf("Cutouts: %u faces recovered, %u without opaque samples\n", recovered, missed);
            // Large collections may exceed the 16-bit patch budget. As in
            // the Python baker, preserve the original area samples when rebinning.
            uint32_t sites;
            Vec3 size = graph.upper - graph.origin;
            for (;;)
            {
                for (uint32_t i = 0; i < count; ++i)
                {
                    Point& p = points[i];
                    const Face& f = faces[p.face];
                    Vec3 b = Barycentric(samples[p.index], f.count);
                    p.key = Key(graph, Mix(geo.scene.triangles[p.face].position, b), f.label);
                }

                std::sort(points.Begin(), points.End(), ComparePoints);
                sites = 1;
                for (uint32_t i = 1; i < count; ++i)
                {
                    sites += points[i].key != points[i - 1].key;
                }

                if (sites <= MAX_PATCHES)
                {
                    break;
                }

                if (!auto_spacing || graph.spacing >= std::max({ size.x, size.y, size.z }))
                {
                    SetError(error, "More than 65,535 transfer patches, increase --spacing or split the collection");
                    return false;
                }

                graph.spacing *= 1.3;
            }

            graph.patches.SetCapacity(sites);
            graph.lookup.SetCapacity(sites);
            dmArray<uint32_t> ids;
            ids.EnsureSize(count);
            for (uint32_t first = 0; first < count;)
            {
                uint32_t end = first;
                double area = 0;
                Patch patch;
                patch.key = points[first].key;
                graph.lookup.Put(patch.key, graph.patches.Size());
                while (end < count && points[end].key == patch.key)
                {
                    const Point& p = points[end];
                    ids[p.index] = graph.patches.Size();
                    area += faces[p.face].sample_area;
                    ++end;
                }

                // Eight equal-area quantiles in stable, authored triangle order.
                uint32_t i = first;
                double cumulative = faces[points[i].face].sample_area;
                for (uint32_t k = 0; k < SAMPLE_COUNT; ++k)
                {
                    while (i + 1 < end && cumulative < area * (k + 0.5) / SAMPLE_COUNT)
                    {
                        cumulative += faces[points[++i].face].sample_area;
                    }

                    const Point& pt = points[i];
                    const Face& f = faces[pt.face];
                    const Triangle& tri = geo.scene.triangles[pt.face];
                    Vec3 b = Barycentric(samples[pt.index], f.count);
                    Vec3 n = Normalize(Mix(tri.normal, b));
                    Vec3 color = tracer.SampleMaterial(tri.material, Texcoord(tri, b)).base_color;
                    if (!Finite(color) || !std::isfinite(float(area)))
                    {
                        SetError(error, "Invalid transfer material or patch area");
                        return false;
                    }

                    patch.samples[k] = { Mix(tri.position, b), f.normal, Dot(n, f.normal) > 0 ? n : f.normal,
                                         color / float(PI), float(area) };
                }

                graph.patches.Push(patch);
                first = end;
            }

            graph.vertices.EnsureSize(geo.vertex_count);
            for (uint32_t i = 0; i < graph.vertices.Size(); ++i)
            {
                Vertex& v = graph.vertices[i];
                v.score = -1;
                v.patch = INVALID;
            }

            // Off-grid hits fall back to the same face. Use barycentric
            // proximity instead of the centroid for corners of large faces.
            for (uint32_t t = 0; t < faces.Size(); ++t)
            {
                Face& f = faces[t];
                if (!f.kept)
                {
                    continue;
                }

                f.fallback = ids[f.first + f.kept / 2];
                float best[3] = {};
                for (uint32_t i = 0; i < f.kept; ++i)
                {
                    Vec3 b = Barycentric(samples[f.first + i], f.count);
                    float values[3] = { b.x, b.y, b.z };
                    for (int c = 0; c < 3; ++c)
                    {
                        if (values[c] >= best[c])
                        {
                            best[c] = values[c];
                            f.corners[c] = ids[f.first + i];
                        }
                    }
                }
            }

            graph.receiver_count = graph.patches.Size();
            Refine(geo.scene, tracer, faces, ids, graph, layout);
            for (int c = 0; c < 3; ++c)
            {
                for (uint32_t t = 0; t < faces.Size(); ++t)
                {
                    const Face& f = faces[t];
                    if (!f.kept)
                    {
                        continue;
                    }

                    const Triangle& tri = geo.scene.triangles[t];
                    Vertex& v = graph.vertices[geo.indices[t * 3 + c]];
                    float score = f.area * std::max(0.001f, Dot(f.normal, tri.normal[c]));
                    if (score >= v.score)
                    {
                        uint32_t id = layout.independent ? Lookup(graph, tri.position[c], f.label, f.corners[c]) :
                                                          layout.Resolve(graph, tri.position[c], f, f.corners[c], false);
                        v = { tri.position[c], tri.normal[c], id, score, 0.f };
                    }
                }
            }

            // The shader can interpolate on dense meshes. Keep reconstruction
            // on coarse faces and vertices bound across a crease or cell gap.
            // Classify all incident faces so shared vertices have one decision.
            for (uint32_t t = 0; t < faces.Size(); ++t)
            {
                const Face& f = faces[t];
                if (!f.kept)
                {
                    continue;
                }

                const Triangle& tri = geo.scene.triangles[t];
                float edge = 0;
                for (uint32_t c = 0; c < 3; ++c)
                {
                    edge = std::max(edge, Length(tri.position[c] - tri.position[(c + 1) % 3]));
                }

                for (uint32_t c = 0; c < 3; ++c)
                {
                    Vertex& v = graph.vertices[geo.indices[t * 3 + c]];
                    if (v.span < 0.f)
                    {
                        continue;
                    }
                    if (v.patch == INVALID || Dot(f.normal, v.normal) < .9f ||
                        graph.patches[v.patch].key != Key(graph, v.position, f.label))
                    {
                        v.span = -1.f;
                        continue;
                    }

                    bool fine = (graph.patches[v.patch].key & FINE_KEY) != 0;
                    float span = fine ? edge * graph.detail.scale : float(edge / graph.spacing);
                    v.span = std::max(v.span, span);
                }
            }

            std::printf("Transfer: %u triangles, %u area samples, %u patches, spacing %.10g\n",
                        active, count, sites, graph.spacing);
            return true;
        }

        // PCG XSL RR 128/64. Fixed initial states for the reference baker's
        // PCG64(42) ray stream and independent PCG64(155) jitter stream.
        struct Random
        {
            uint64_t hi, lo, add_hi, add_lo;

            double Next()
            {
                constexpr uint64_t multiplier = 0x4385df649fccf645ULL;
                uint64_t a = lo >> 32, b = lo & UINT32_MAX;
                uint64_t c = multiplier >> 32, d = multiplier & UINT32_MAX;
                uint64_t mid = a * d + ((b * d) >> 32);
                uint64_t high = a * c + (mid >> 32) + ((uint32_t(mid) + b * c) >> 32);
                uint64_t next = lo * multiplier + add_lo;
                hi = hi * multiplier + lo * 0x2360ed051fc65da4ULL + high + add_hi + (next < add_lo);
                lo = next;
                uint64_t value = hi ^ lo;
                unsigned shift = unsigned(hi >> 58);
                value = (value >> shift) | (value << ((64 - shift) & 63));
                return double(value >> 11) * 0x1p-53;
            }

        };

        struct Sequence
        {
            double phase[SAMPLE_COUNT], offset[SAMPLE_COUNT];
            Random selector;
        };

        // Group by material/facing first, then by Morton order within a surface.
        uint64_t Order(uint64_t key)
        {
            uint64_t result = (key & 0x1fffff) << 42;
            for (int bit = 0; bit < 14; ++bit)
            {
                for (int axis = 0; axis < 3; ++axis)
                {
                    result |= ((key >> (21 + 14 * axis + bit)) & 1) << (3 * bit + axis);
                }
            }

            return result;
        }

        // Non-negative, finite probabilities in [0,1]. Quantize the significand
        // directly, including subnormals, with ties rounded to even.
        uint32_t Link(uint32_t source, double mass)
        {
            if (mass <= 0)
            {
                return 0;
            }

            return (Half(mass) << 16) | source;
        }

        struct Hit
        {
            uint64_t order;
            uint32_t source, sample;
        };

        bool CompareHits(const Hit& a, const Hit& b)
        {
            return a.order != b.order ? a.order < b.order : a.sample < b.sample;
        }

        // A 2x2 tile in the local face plane covers all four quarters of
        // the sampling interval. Shuffle the quarters per tile to avoid a
        // screen-door pattern. Each patch keeps its own sub-quarter jitter.
        double LinkPhase(uint64_t key, Random selector)
        {
            uint32_t axis = uint32_t(key & 0x1fffff) % 6 / 2;
            uint32_t u = 49 - 14 * ((axis + 1) % 3);
            uint32_t v = 49 - 14 * ((axis + 2) % 3);
            uint32_t quadrant = uint32_t((key >> u) & 1) | uint32_t((key >> v) & 1) << 1;
            uint64_t tile = key & ~((uint64_t(1) << u) | (uint64_t(1) << v));
            // Mix the tile key independently of patch order and job scheduling.
            tile = (tile ^ (tile >> 30)) * 0xbf58476d1ce4e5b9ULL;
            tile = (tile ^ (tile >> 27)) * 0x94d049bb133111ebULL;
            uint32_t rotation = uint32_t(tile ^ (tile >> 31)) & 3;
            return ((quadrant ^ rotation) + selector.Next()) * 0.25;
        }

        // Sum all hits on each source before spending the link budget.
        // Keep heavy sources exactly, then sample the remaining mass once
        // per equal interval, in surface/Morton order. No source needs two
        // slots. A miss contributes zero, even when the row is nearly empty.
        void Compress(Hit* hits, uint32_t n, const double* support, uint32_t per_sample,
                      double phase, uint32_t* row)
        {
            std::fill(row, row + LINK_COUNT, 0);
            std::sort(hits, hits + n, CompareHits);
            double mass[MAX_RAYS];
            uint32_t runs = 0;
            double remaining = 0;
            for (uint32_t i = 0; i < n; ++i)
            {
                if (!runs || hits[i].source != hits[runs - 1].source)
                {
                    hits[runs].source = hits[i].source;
                    mass[runs++] = 0;
                }
                double weight = support[hits[i].sample] / per_sample;
                mass[runs - 1] += weight;
                remaining += weight;
            }
            if (runs <= LINK_COUNT)
            {
                for (uint32_t i = 0; i < runs; ++i)
                {
                    row[i] = Link(hits[i].source, mass[i]);
                }
                return;
            }

            uint32_t used = 0;
            uint32_t previous;
            do
            {
                previous = used;
                double interval = remaining / (LINK_COUNT - used);
                for (uint32_t i = 0; i < runs; ++i)
                {
                    if (mass[i] >= interval)
                    {
                        row[used++] = Link(hits[i].source, mass[i]);
                        remaining -= mass[i];
                        mass[i] = 0;
                    }
                }
            } while (used != previous);

            double interval = remaining / (LINK_COUNT - used);
            double target = phase * interval;
            for (uint32_t i = 0; i < runs && used < LINK_COUNT; ++i)
            {
                target -= mass[i];
                if (target < 0)
                {
                    row[used++] = Link(hits[i].source, interval);
                    target += interval;
                }
            }
        }

        struct TraceWork
        {
            const SceneIntegrator* tracer;
            const Graph*           graph;
            const Layout*          layout;
            const Face*            faces;
            const Sequence*        sequences;
            const uint64_t*        order;
            uint32_t               rays;
            uint32_t*              output;
        };

        uint64_t TracePatch(const void* arg, uint32_t id)
        {
            const TraceWork& work = *static_cast<const TraceWork*>(arg);
            const Graph& graph = *work.graph;
            const uint32_t per_sample = work.rays / SAMPLE_COUNT;
            float limit = 1.01f * Length(graph.upper - graph.origin);
            float bias = float(std::clamp(graph.spacing * .005, 2.e-5, .002));
            Hit hits[MAX_RAYS];
            uint32_t count = 0;
            double support[SAMPLE_COUNT], total = 0;
            const Sequence& seq = work.sequences[id];
            for (uint32_t s = 0; s < SAMPLE_COUNT; ++s)
            {
                const Sample& q = graph.patches[id].samples[s];
                Vec3 origin = q.position + q.geometric * bias;
                Vec3 n = q.normal;
                Vec3 a = Cross(n, std::abs(n.x) < .9f ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 });
                double inv = 1. / std::sqrt(double(a.x) * a.x + double(a.y) * a.y + double(a.z) * a.z);
                double tx = a.x * inv, ty = a.y * inv, tz = a.z * inv;
                double bx = n.y * tz - n.z * ty, by = n.z * tx - n.x * tz, bz = n.x * ty - n.y * tx;
                double openness = 0;
                for (uint32_t k = 0; k < per_sample; ++k)
                {
                    double u = (k + seq.offset[s]) / per_sample;
                    double angle = (k * GOLDEN + seq.phase[s]) * (2 * PI);
                    double x = std::cos(angle) * std::sqrt(u), y = std::sin(angle) * std::sqrt(u);
                    double z = std::sqrt(1 - u);
                    Vec3 direction = { float(tx * x + bx * y + n.x * z), float(ty * x + by * y + n.y * z), float(tz * x + bz * y + n.z * z) };
                    SurfaceHit hit;
                    if (!work.tracer->Intersect(origin, direction, 1e-5f, limit, &hit, false))
                    {
                        openness += 1;
                        continue;
                    }

                    openness += std::min(1.0, Length(hit.position - origin) / graph.spacing);
                    const Face& face = work.faces[hit.triangle];
                    if (Dot(direction, q.geometric) <= 0)
                    {
                        continue;
                    }

                    bool back = Dot(direction, face.normal) >= 0;
                    uint32_t source = work.layout->Resolve(graph, hit.position, face, face.fallback, back);
                    if (source == INVALID)
                    {
                        continue;
                    }

                    hits[count++] = { work.order[source], source, s };
                }

                support[s] = openness / per_sample + .05;
                total += support[s];
            }

            for (double& value : support)
            {
                value = float(value / total);
            }

            Compress(hits, count, support, per_sample, LinkPhase(graph.patches[id].key, seq.selector),
                     work.output + id * LINK_COUNT);
            return 0;
        }

        void Solve(const SceneIntegrator& tracer, const dmArray<Face>& faces, Graph& graph, const Layout& layout, uint32_t rays)
        {
            const uint32_t count = graph.patches.Size();
            graph.links.EnsureSize(count * LINK_COUNT);
            dmArray<Sequence> sequences;
            sequences.EnsureSize(count);
            dmArray<uint64_t> order;
            order.SetCapacity(count);
            Random sampler = { 0xcea44f6798798f2aULL, 0xacbc7c9d68860ac8ULL, 0xfa505436c9a8416eULL, 0x66caf2e28d25abffULL };
            Random selector = { 0xbb22cd7e76a3f17aULL, 0xed5b3e6340065c09ULL, 0x4b075a724f04b334ULL, 0x9cc3cae1c8a7242dULL };
            // Reproduce the reference batch order before scheduling independent
            // rows so worker count and scheduling cannot change the bake.
            for (uint32_t i = 0; i < count;)
            {
                // Appended sources must not shift the random sequence of
                // the last partially filled receiver batch.
                uint32_t limit = i < graph.receiver_count ? graph.receiver_count : count;
                uint32_t end = std::min(i + BATCH, limit);
                for (uint32_t j = i; j < end; ++j)
                {
                    for (double& phase : sequences[j].phase)
                    {
                        phase = sampler.Next();
                    }
                }

                for (uint32_t j = i; j < end; ++j)
                {
                    for (double& offset : sequences[j].offset)
                    {
                        offset = sampler.Next();
                    }

                    sequences[j].selector = selector;
                    for (uint32_t k = 0; k < LINK_COUNT; ++k)
                    {
                        selector.Next();
                    }

                    order.Push(Order(graph.patches[j].key));
                }
                i = end;
            }

            TraceWork work = { &tracer, &graph, &layout, faces.Begin(), sequences.Begin(), order.Begin(), rays, graph.links.Begin() };
            RunBakeJobs("Transfer", TracePatch, &work, count, BATCH);
        }

        // The editor embeds the layout in the request. The CLI can still
        // supply an explicit layout file for independent experiments.
        bool ConfigureReflections(const dmLightbakerDDF::SurfaceGIDesc& settings,
                                  const Scene& scene, Reflections& result, Error* error)
        {
            if (!settings.bake_reflections() || settings.reflection_probes_size() > 8 ||
                settings.reflection_gap_budget() > 7 ||
                (settings.reflection_resolution() != 32 && settings.reflection_resolution() != 64))
            {
                SetError(error, "Expected enabled reflections, up to 8 probes, 0-7 extra probes and 32 or 64 pixels");
                return false;
            }
            result.polished_side = settings.reflection_resolution();
            result.fit_eyes = settings.fit_reflection_probes();
            result.material_aware = settings.material_aware_reflections();
            result.gap_budget = settings.reflection_gap_budget();

            for (const auto& source : settings.reflection_probes())
            {
                ReflectionProbe& p = result.probes[result.count++];
                p = {{source.x(), source.y(), source.z()}, source.mask(),
                     {source.min_x(), source.min_y(), source.min_z()}, source.left(),
                     {source.max_x(), source.max_y(), source.max_z()}, source.right(),
                     source.near_z(), source.far_z(), source.fade_x(), source.fade_z()};
                if (!source.custom_influence())
                {
                    p.min_x = p.lower.x - p.fade_x;
                    p.max_x = p.upper.x + p.fade_x;
                    p.min_z = p.lower.z - p.fade_z;
                    p.max_z = p.upper.z + p.fade_z;
                }
            }

            // A single room needs no authored boxes. Pad flat geometry and
            // place the initial eye at standing height in a tall room.
            if (!result.count)
            {
                Vec3 padding = {.25f, .25f, .25f};
                Vec3 lower = scene.bounds_min - padding;
                Vec3 upper = scene.bounds_max + padding;
                Vec3 eye = (lower + upper) * .5f;
                eye.y = std::min(eye.y, scene.bounds_min.y + 1.65f);
                result.probes[result.count++] = {eye, 3, lower, lower.x - 1, upper, upper.x + 1,
                                                 lower.z - 1, upper.z + 1, 1, 1};
            }
            for (uint32_t i = 0; i < result.count; ++i)
            {
                if (!ValidReflectionProbe(result.probes[i]))
                {
                    SetError(error, "Invalid reflection probe %u. Check its position, box and influence", i + 1);
                    return false;
                }
            }
            return true;
        }

    }

    bool Bake(const char* input, const char* output, uint32_t rays, double spacing,
              const char* lighting, bool authored, const char* bindings, bool smooth_curves,
              Reflections* reflections, Error* error)
    {
        Geometry geometry;
        Rig rig;
        dmLightbakerDDF::SurfaceGIDesc settings;
        if (!Load(input, &geometry, authored ? &settings : nullptr, rig, error))
        {
            return false;
        }

        if (authored)
        {
            rays = settings.transfer_rays();
            spacing = settings.spacing();
            if (reflections && !reflections->count && !ConfigureReflections(settings, geometry.scene, *reflections, error))
                return false;
        }

        if (rays < LINK_COUNT || rays > MAX_RAYS || (rays & (rays - 1)))
        {
            SetError(error, "Expected 128, 256, 512 or 1024 rays per patch");
            return false;
        }

        Graph graph;
        Layout layout;
        graph.spacing = spacing;
        // The shared integrator borrows the light list for its lifetime.
        const std::vector<Light> no_lights;
        SceneIntegrator tracer;
        dmArray<Face> faces;
        if (!Prepare(geometry, faces, graph, error) ||
            (authored && !ConfigureRig(settings, geometry.scene, graph, rig, error)) ||
            (lighting && !ReadRig(lighting, geometry.scene, graph, rig, error)) ||
            !tracer.Build(geometry.scene, no_lights, error) ||
            !Place(geometry, tracer, faces, graph, layout, spacing == 0, error))
        {
            return false;
        }

        if (smooth_curves)
        {
            SmoothCurves(geometry, faces, graph, layout);
        }
        Solve(tracer, faces, graph, layout, rays);
        Lighting result;
        if ((authored || lighting) && !BakeLighting(geometry.scene, graph, tracer, rig, result, error))
        {
            return false;
        }

        if (reflections)
        {
            const uint64_t start = dmTime::GetMonotonicTime();
            CaptureReflections(graph, geometry, tracer, *reflections);
            printf("Reflection capture: %.3f s, %u bytes\n",
                   (dmTime::GetMonotonicTime() - start) * 1.e-6, reflections->bytes.Size());
        }
        return WritePackage(graph, (authored || lighting) ? &result : nullptr, output, bindings, reflections, error);
    }

}

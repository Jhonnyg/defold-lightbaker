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

#include "reflection.h"
#include "bake_jobs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lightbaker::transfer
{
    namespace
    {
        constexpr uint32_t SIDE = 16;
        constexpr uint32_t CAPTURE = 64;
        constexpr uint32_t TAPS = 64;
        constexpr uint32_t FACES = 6;
        constexpr uint32_t DEPTH_COUNT = FACES * (SIDE + 2) * (SIDE + 2);
        constexpr uint32_t BASE_COUNT = 3 * DEPTH_COUNT;
        constexpr uint16_t MISS = 0xffff;
        constexpr double GOLDEN_ANGLE = 2.399963229728653;
        constexpr double LEVELS[] = { .40, .60, .84, .05, .20 };
        static_assert(sizeof(ReflectionProbe) == 64, "RPL4 probe record");

        // One named record per line. Reject trailing fields and non-finite
        // values rather than propagating bad bounds to the fragment shader.
        bool ReadRow(FILE* file, const char* name, float* values, uint32_t count, bool optional_sun = false)
        {
            char line[1024];
            const char* spaces = " \t\r\n";
            while (fgets(line, sizeof(line), file))
            {
                if (!strchr(line, '\n') && !feof(file)) return false;
                char* token = line + strspn(line, spaces);
                if (!*token || *token == '#') continue;
                size_t length = strcspn(token, spaces);
                if (optional_sun && length == 3 && !strncmp(token, "sun", 3))
                {
                    optional_sun = false;
                    continue;
                }
                if (!name || length != strlen(name) || strncmp(token, name, length)) return false;
                token += length;
                for (uint32_t i = 0; i < count; ++i)
                {
                    char* end;
                    values[i] = strtof(token, &end);
                    if (end == token || !std::isfinite(values[i]) || (*end && !strchr(spaces, *end))) return false;
                    token = end;
                }
                return token[strspn(token, spaces)] == 0;
            }
            return !name && feof(file) && !ferror(file);
        }

        bool ReadBoxes(FILE* file, Reflections& result)
        {
            float count;
            if (!ReadRow(file, "probes", &count, 1, true) || count < 1 || count > 8 || count != floorf(count))
                return false;

            result.count = uint32_t(count);
            for (uint32_t i = 0; i < result.count; ++i)
            {
                float eye[4], box[6], area[6];
                if (!ReadRow(file, "probe", eye, 4) || !ReadRow(file, "box", box, 6) ||
                    !ReadRow(file, "influence", area, 6) ||
                    eye[0] < 1 || eye[0] > 3 || eye[0] != floorf(eye[0])) return false;
                result.probes[i] = { { eye[1], eye[2], eye[3] }, uint32_t(eye[0]),
                    { box[0], box[1], box[2] }, area[0], { box[3], box[4], box[5] },
                    area[1], area[2], area[3], area[4], area[5] };
                if (!ValidReflectionProbe(result.probes[i])) return false;
            }
            return ReadRow(file, nullptr, nullptr, 0);
        }

        // Balanced kd-tree over the eight sample sites of each receiver.
        // Transfer-only children duplicate these sites and must stay out.
        struct Site
        {
            Vec3 position;
            uint32_t index;
        };

        float Axis(Vec3 p, uint32_t axis)
        {
            return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
        }

        void Partition(Site* begin, Site* end, uint32_t axis)
        {
            if (end - begin < 2) return;
            Site* mid = begin + (end - begin) / 2;
            std::nth_element(begin, mid, end, [axis](const Site& a, const Site& b) {
                float x = Axis(a.position, axis), y = Axis(b.position, axis);
                return x < y || (x == y && a.index < b.index);
            });
            Partition(begin, mid, (axis + 1) % 3);
            Partition(mid + 1, end, (axis + 1) % 3);
        }

        struct Nearest
        {
            struct Entry { float distance2; uint32_t index; };
            Entry entries[48];
            uint32_t count, limit;
            float radius2;

            void Search(const Site* begin, const Site* end, Vec3 point, uint32_t axis)
            {
                if (begin == end) return;
                const Site* mid = begin + (end - begin) / 2;
                Vec3 delta = point - mid->position;
                float split = Axis(delta, axis);
                uint32_t next = (axis + 1) % 3;
                Search(split < 0 ? begin : mid + 1, split < 0 ? mid : end, point, next);
                float d2 = Dot(delta, delta);
                if (d2 <= radius2)
                {
                    uint32_t j = count;
                    while (j > 0 && (entries[j-1].distance2 > d2 ||
                           (entries[j-1].distance2 == d2 && entries[j-1].index > mid->index)))
                    {
                        if (j < limit) entries[j] = entries[j-1];
                        --j;
                    }
                    if (j < limit) entries[j] = {d2, mid->index};
                    if (count < limit) ++count;
                    if (count == limit) radius2 = entries[limit-1].distance2;
                }
                if (split * split <= radius2)
                    Search(split < 0 ? mid + 1 : begin, split < 0 ? end : mid, point, next);
            }
        };

        struct Capture
        {
            const Scene& scene;
            const SceneIntegrator& tracer;
            const Graph& graph;
            const dmArray<Site>& sites;
            Vec3 eye;
            uint16_t* ids;
            uint8_t* sky;
            uint16_t* moments;
        };

        uint16_t Match(const Capture& ctx, Vec3 point, Vec3 normal, bool rescue)
        {
            Nearest nearest;
            nearest.count = 0;
            nearest.limit = rescue ? 48 : 8;
            nearest.radius2 = rescue ? 2.25f : 1.0f;
            nearest.Search(ctx.sites.Begin(), ctx.sites.End(), point, 0);
            for (uint32_t j = 0; j < nearest.count; ++j)
            {
                uint32_t id = nearest.entries[j].index;
                const Sample& sample = ctx.graph.patches[id / SAMPLE_COUNT].samples[id % SAMPLE_COUNT];
                if (Dot(normal, sample.geometric) < (rescue ? .8f : .55f)) continue;
                float scale = sqrtf(sample.area);
                float reach = rescue ? std::clamp(2.5f * scale, .18f, 1.5f) : std::clamp(1.5f * scale, .10f, 1.0f);
                float distance = sqrtf(nearest.entries[j].distance2);
                Vec3 delta = sample.position - point;
                float offset = fabsf(Dot(normal, delta));
                if (distance > reach || (rescue ? offset > std::min(.045f, .12f * reach) :
                                                 offset >= std::min(.12f, .25f * reach))) continue;
                // The wider search must not jump across thin walls or trim.
                SurfaceHit blocker;
                if (rescue && distance > .001f && ctx.tracer.Intersect(point + normal * .008f,
                        Normalize(delta), 0, distance, &blocker, false)) continue;
                return uint16_t(id / SAMPLE_COUNT);
            }
            return MISS;
        }

        // Face order and axes match the DRP atlas, including its guard band.
        Vec3 Direction(uint32_t face, float x, float y)
        {
            const Vec3 rays[] = { {1,y,-x}, {-1,y,x}, {x,1,-y}, {x,-1,y}, {x,y,1}, {-x,y,-1} };
            return Normalize(rays[face]);
        }

#include "reflection_placement.inl"

        // Each job owns a 4x4 region of the high-resolution capture. Save
        // inverse-distance moments even when the surface has no patch.
        uint64_t TraceDepthTexel(const void* context, uint32_t index)
        {
            const Capture& ctx = *static_cast<const Capture*>(context);
            constexpr int STEP = CAPTURE / SIDE;
            constexpr int WIDTH = SIDE + 2;
            int face = index / (WIDTH * WIDTH);
            int x0 = (int(index % WIDTH) - 1) * STEP;
            int y0 = (int(index / WIDTH % WIDTH) - 1) * STEP;
            double sum = 0, squares = 0;
            for (int y = y0; y < y0 + STEP; ++y)
            for (int x = x0; x < x0 + STEP; ++x)
            {
                Vec3 ray = Direction(face, (2*x+1.f)/CAPTURE - 1, (2*y+1.f)/CAPTURE - 1);
                SurfaceHit hit;
                bool found = ctx.tracer.Intersect(ctx.eye, ray, 0, 1.e30f, &hit, false);
                if (found)
                {
                    double code = 8.0 / (8.0 + hit.distance);
                    sum += code;
                    squares += code * code;
                }
                if (uint32_t(x) >= CAPTURE || uint32_t(y) >= CAPTURE) continue;
                uint32_t pixel = (face * CAPTURE + y) * CAPTURE + x;
                ctx.sky[pixel] = !found;
                uint16_t patch = MISS;
                if (found)
                {
                    const Vec3* v = ctx.scene.triangles[hit.triangle].position;
                    Vec3 normal = Normalize(Cross(v[1] - v[0], v[2] - v[0]));
                    if (Dot(normal, ray) > 0) normal = -normal;
                    patch = Match(ctx, hit.position, normal, false);
                    if (patch == MISS) patch = Match(ctx, hit.position, normal, true);
                }
                ctx.ids[pixel] = patch;
            }
            ctx.moments[2*index] = uint16_t(std::nearbyint(65535 * sum / (STEP * STEP)));
            ctx.moments[2*index+1] = uint16_t(std::nearbyint(65535 * squares / (STEP * STEP)));
            return STEP * STEP;
        }

        uint16_t CaptureIndex(Vec3 d)
        {
            float x = fabsf(d.x), y = fabsf(d.y), z = fabsf(d.z);
            uint32_t face;
            float u, v;
            if (x >= y && x >= z)
            {
                face = d.x < 0 ? 1 : 0;
                u = -d.z / d.x;
                v = d.y / x;
            }
            else if (y >= z)
            {
                face = d.y < 0 ? 3 : 2;
                u = d.x / y;
                v = -d.z / d.y;
            }
            else
            {
                face = d.z < 0 ? 5 : 4;
                u = d.x / d.z;
                v = d.y / z;
            }
            auto pixel = [](float t) { return std::min(uint32_t((t+1) * (CAPTURE/2)), CAPTURE-1); };
            return uint16_t((face * CAPTURE + pixel(v)) * CAPTURE + pixel(u));
        }

#include "reflection_emission.inl"

        // Equal-weight quadrature of GGX * N.L for V=N, in reflected
        // direction space. Cubic bins resolve the very narrow polished peak.
        void Prefilter(double roughness, uint32_t side, uint16_t* lookup)
        {
            static constexpr uint32_t BINS = 8192;
            double cdf[BINS];
            bool polished = roughness < LEVELS[0];
            auto edge = [polished](uint32_t i) {
                double x = 1.0 - double(i) / BINS;
                return 1.0 - (polished ? x*x*x : x);
            };
            double a2 = roughness * roughness * roughness * roughness;
            double sum = 0;
            for (uint32_t i = 0; i < BINS; ++i)
            {
                double lo = edge(i), hi = edge(i+1), mu = (lo + hi) * .5;
                double denom = 1 + (a2 - 1) * (.5 + .5 * mu);
                sum += (hi - lo) * mu / (denom * denom);
                cdf[i] = sum;
            }
            Vec3 taps[TAPS];
            uint32_t bin = 0;
            for (uint32_t i = 0; i < TAPS; ++i)
            {
                double target = (i + .5) * sum / TAPS;
                while (bin+1 < BINS && cdf[bin] < target) ++bin;
                double hi = edge(bin+1), lo = edge(bin);
                double z = polished ? hi : .5 * (hi + lo);
                if (bin)
                {
                    double previous = polished ? lo : .5 * (lo + edge(bin-1));
                    z = previous + (z - previous) * (target - cdf[bin-1]) / (cdf[bin] - cdf[bin-1]);
                }
                double radius = sqrt(1 - z*z);
                taps[i] = { float(radius*cos(i*GOLDEN_ANGLE)), float(radius*sin(i*GOLDEN_ANGLE)), float(z) };
            }

            for (uint32_t face = 0; face < FACES; ++face)
            for (int y = -1; y <= int(side); ++y)
            for (int x = -1; x <= int(side); ++x)
            {
                Vec3 n = Direction(face, (2*x+1.f)/side - 1, (2*y+1.f)/side - 1);
                Vec3 right = Normalize(Cross(fabsf(n.y) > .98f ? Vec3{1,0,0} : Vec3{0,1,0}, n));
                Vec3 up = Cross(n, right);
                for (Vec3 t : taps)
                    *lookup++ = CaptureIndex(n*t.z + right*t.x + up*t.y);
            }
        }

        // The RPL4 reader expects the original dielectric BRDF table.
        void IntegrateBRDF(double roughness, float* table)
        {
            constexpr uint32_t SAMPLES = 1024;
            double a2 = roughness * roughness * roughness * roughness;
            double hz[SAMPLES], hx[SAMPLES];
            for (uint32_t i = 0; i < SAMPLES; ++i)
            {
                double t = (i + .5) / SAMPLES;
                hz[i] = sqrt((1-t) / (1 + (a2-1)*t));
                hx[i] = sqrt(1 - hz[i]*hz[i]) * cos(i * GOLDEN_ANGLE);
            }
            for (uint32_t j = 0; j < 128; ++j)
            {
                double nv = (j + .5) / 128, sum = 0;
                for (uint32_t i = 0; i < SAMPLES; ++i)
                {
                    double vh = sqrt(1 - nv*nv)*hx[i] + nv*hz[i];
                    double nl = std::max(0., 2 * vh * hz[i] - nv);
                    double f = .04 + .96 * pow(1-vh, 5);
                    double denom = nl*sqrt(nv*nv*(1-a2)+a2) + nv*sqrt(nl*nl*(1-a2)+a2);
                    sum += f*2*nl*vh/(hz[i]*denom);
                }
                table[j] = float(sum / SAMPLES);
            }
        }

        template<typename T>
        void Append(dmArray<uint8_t>& bytes, const T* data, uint32_t count)
        {
            uint32_t size = count * sizeof(T);
            uint32_t required = bytes.Size() + size;
            if (required > bytes.Capacity()) bytes.SetCapacity(std::max(required, bytes.Capacity()*2));
            if (size) bytes.PushArray(reinterpret_cast<const uint8_t*>(data), size);
        }

        // RPL7 stores each distinct patch just once in a sharp texel.
        // Leave blocked rays out of the list and count sky separately.
        void WeightedHits(uint16_t* ids, dmArray<uint32_t>& refs)
        {
            std::sort(ids, ids+TAPS);
            for (uint32_t first = 0; first < TAPS && ids[first] != MISS;)
            {
                uint32_t end = first + 1;
                while (end < TAPS && ids[end] == ids[first]) ++end;
                if (refs.Full()) refs.OffsetCapacity(std::max(4096u, refs.Capacity()));
                refs.Push(((end-first) << 16) | ids[first]);
                first = end;
            }
        }
    }

    bool ValidReflectionProbe(const ReflectionProbe& p)
    {
        return p.mask >= 1 && p.mask <= 3 && Inside(p, p.eye) &&
               std::isfinite(p.upper.x - p.lower.x) && std::isfinite(p.upper.y - p.lower.y) &&
               std::isfinite(p.upper.z - p.lower.z) && p.min_x < p.max_x && p.min_z < p.max_z &&
               std::isfinite(p.max_x - p.min_x) && std::isfinite(p.max_z - p.min_z) &&
               p.fade_x > 0 && p.fade_z > 0 && std::isfinite(p.fade_x) && std::isfinite(p.fade_z);
    }

    bool ReadReflectionLayout(const char* path, Reflections& result, Error* error)
    {
        FILE* file = fopen(path, "rb");
        bool valid = file && ReadBoxes(file, result);
        if (file) fclose(file);
        if (!valid) SetError(error, "Expected 1-8 reflection probes with valid boxes and influence regions: %s", path);
        return valid;
    }

    void CaptureReflections(const Graph& graph, const Geometry& geometry, const SceneIntegrator& tracer, Reflections& result)
    {
        const Scene& scene = geometry.scene;
        PlaceProbes(scene, tracer, result);
        ReceiverLayout receivers;
        SelectLevels(geometry, result, receivers);
        dmArray<Site> sites;
        sites.EnsureSize(graph.receiver_count * SAMPLE_COUNT);
        for (uint32_t i = 0; i < sites.Size(); ++i)
            sites[i] = {graph.patches[i/SAMPLE_COUNT].samples[i%SAMPLE_COUNT].position, i};
        Partition(sites.Begin(), sites.End(), 0);

        dmArray<uint8_t>& bytes = result.bytes;
        const uint32_t side = result.polished_side ? result.polished_side : 32;
        const uint32_t level_pixels = FACES * (side + 2) * (side + 2);
        const bool sparse = receivers.mask && receivers.mask != (1u << (2*result.count)) - 1;
        uint32_t levels[MAX_PROBES] = {};
        uint32_t max_levels = 0, sharp_pixels = 0;
        for (uint32_t i = 0; i < result.count; ++i)
        {
            uint32_t bits = (receivers.mask >> (2*i)) & 3;
            levels[i] = (bits & 1) + (bits >> 1);
            max_levels = std::max(max_levels, levels[i]);
            sharp_pixels += levels[i] * level_pixels;
        }

        bytes.SetCapacity(2048 + 24*receivers.count + result.count * (BASE_COUNT * (2*TAPS+1) + DEPTH_COUNT * 4 + 64));
        if (result.material_aware || sharp_pixels)
        {
            // RPL5 carries glossy bounds, RPL7 adds all polished levels,
            // RPL8 selects a subset with two bits per probe.
            uint32_t magic = sparse ? 0x384c5052 : sharp_pixels ? 0x374c5052 : 0x354c5052;
            const uint32_t envelope[] = {magic, receivers.count};
            Append(bytes, envelope, 2);
        }
        for (uint32_t j = 0; j < receivers.count; ++j)
        {
            const Vec3 lo = receivers.bounds[j].lower, hi = receivers.bounds[j].upper;
            const float bounds[] = { lo.x, lo.y, lo.z, hi.x, hi.y, hi.z };
            for (uint32_t i = 0; i < 6; ++i)
            {
                double scaled = double(bounds[i])*64;
                int32_t value = int32_t(std::clamp(i < 3 ? floor(scaled) : ceil(scaled), double(INT32_MIN), double(INT32_MAX)));
                Append(bytes, &value, 1);
            }
        }
        const uint32_t header[] = { 0x344c5052, result.count, SIDE, 0 }; // RPL4
        result.tag_offset = bytes.Size() + 12;
        Append(bytes, header, 4);

        dmArray<uint16_t> lookup, ids, depth;
        dmArray<uint8_t> sky, sky_count, sharp_sky;
        dmArray<uint32_t> offsets, refs;
        lookup.EnsureSize((BASE_COUNT + level_pixels*max_levels) * TAPS);
        ids.EnsureSize(FACES * CAPTURE * CAPTURE);
        sky.EnsureSize(ids.Size());
        depth.EnsureSize(result.count * DEPTH_COUNT * 2);
        sky_count.SetCapacity(result.count * BASE_COUNT);
        if (sharp_pixels)
        {
            sharp_sky.SetCapacity(sharp_pixels);
            offsets.SetCapacity(sharp_pixels + 1);
        }

        uint16_t* next = lookup.Begin();
        for (uint32_t i = 0; i < 3; ++i)
        {
            float table[128];
            IntegrateBRDF(LEVELS[i], table);
            Append(bytes, table, 128);
            Prefilter(LEVELS[i], SIDE, next);
            next += DEPTH_COUNT * TAPS;
        }
        // Keep the .20 kernel last. A single-level probe skips the .05
        // kernel, including when another probe in this file needs both.
        for (uint32_t i = 5-max_levels; i < 5; ++i)
        {
            Prefilter(LEVELS[i], side, next);
            next += level_pixels * TAPS;
        }

        dmArray<uint32_t> emitters;
        for (uint32_t i = 0; i < scene.triangles.size(); ++i)
        {
            const Material& material = scene.materials[scene.triangles[i].material];
            if (Luminance(material.emissive) <= 0) continue;
            if (emitters.Full()) emitters.OffsetCapacity(std::max(128u, emitters.Capacity()));
            emitters.Push(i);
        }
        Emission emission;
        if (emitters.Size())
        {
            emission.base.SetCapacity(result.count * BASE_COUNT);
            emission.sources.SetCapacity(result.count * DEPTH_COUNT * 4);
            emission.sharp.SetCapacity(sharp_pixels);
        }

        for (uint32_t p = 0; p < result.count; ++p)
        {
            const ReflectionProbe& probe = result.probes[p];
            Capture ctx = { scene, tracer, graph, sites, probe.eye, ids.Begin(), sky.Begin(), depth.Begin() + p*DEPTH_COUNT*2 };
            RunBakeJobs("Reflections", TraceDepthTexel, &ctx, DEPTH_COUNT, 32);
            uint32_t escaped = 0, matched = 0;
            for (uint32_t i = 0; i < ids.Size(); ++i)
            {
                escaped += sky[i];
                matched += ids[i] != MISS;
            }
            printf("Reflection probe %u: eye %.7g %.7g %.7g, %u polished levels, matched %u of %u hits, %u sky\n",
                   p+1, probe.eye.x, probe.eye.y, probe.eye.z, levels[p], matched, ids.Size()-escaped, escaped);
            uint32_t sharp = levels[p] * level_pixels;
            const uint16_t* kernel = sharp ? lookup.End() - sharp*TAPS : nullptr;
            if (emitters.Size())
                CaptureEmission(ctx, emitters, kernel, sharp, emission);
            Append(bytes, &probe, 1);
            for (uint32_t i = 0; i < BASE_COUNT + sharp; ++i)
            {
                const uint16_t* filter = i < BASE_COUNT ? lookup.Begin() + i*TAPS : kernel + (i-BASE_COUNT)*TAPS;
                uint16_t row[TAPS];
                uint8_t count = 0;
                for (uint32_t j = 0; j < TAPS; ++j)
                {
                    uint16_t pixel = filter[j];
                    row[j] = ids[pixel];
                    count += sky[pixel];
                }
                if (i < BASE_COUNT)
                {
                    sky_count.Push(count);
                    Append(bytes, row, TAPS);
                }
                else
                {
                    sharp_sky.Push(count);
                    offsets.Push(refs.Size());
                    WeightedHits(row, refs);
                }
            }
        }

        Append(bytes, sky_count.Begin(), sky_count.Size());
        uint32_t flags = sharp_pixels ? 2 | (side << 8) : 0;
        if (sparse) flags |= receivers.mask << 16;
        if (emitters.Size()) flags |= 1;
        Append(bytes, &flags, 1);
        Append(bytes, depth.Begin(), depth.Size());
        Append(bytes, emission.base.Begin(), emission.base.Size());
        Append(bytes, emission.sources.Begin(), emission.sources.Size());
        if (sharp_pixels)
        {
            offsets.Push(refs.Size());
            Append(bytes, sharp_sky.Begin(), sharp_sky.Size());
            Append(bytes, emission.sharp.Begin(), emission.sharp.Size());
            Append(bytes, offsets.Begin(), offsets.Size());
            Append(bytes, refs.Begin(), refs.Size());
        }
    }

    bool SaveReflections(Reflections& result, uint32_t tag, Error* error)
    {
        memcpy(result.bytes.Begin() + result.tag_offset, &tag, sizeof(tag));
        FILE* file = fopen(result.output, "wbx");
        if (!file)
        {
            SetError(error, "Expected a new reflection output file: %s", result.output);
            return false;
        }
        bool ok = fwrite(result.bytes.Begin(), 1, result.bytes.Size(), file) == result.bytes.Size();
        if (fclose(file) != 0 || !ok)
        {
            remove(result.output);
            SetError(error, "Cannot write reflection probes: %s", result.output);
            return false;
        }
        return true;
    }
}

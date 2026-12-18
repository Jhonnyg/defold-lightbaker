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

#include "baker.h"
#include "bake_jobs.h"
#include "denoiser.h"
#include "integrator.h"
#include "probe_filter.h"
#include "probe_placement.h"
#include "probe_sh.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace lightbaker
{
    namespace
    {
        // The Editor scene view cannot run the project's HDR render script.
        // Store exposure-scaled irradiance in a reversible Reinhard encoding;
        // the preview material decodes it, applies albedo, then runs the same
        // ACES display transform as the runtime. This preserves the required
        // lighting -> albedo -> tone-map order instead of tone-mapping the
        // irradiance atlas too early.
        constexpr float PREVIEW_EXPOSURE = 0.35f;

        float EncodePreviewHdr(float value)
        {
            const float color = std::max(0.0f, value) * PREVIEW_EXPOSURE;
            return color / (1.0f + color);
        }

        // Quantize a positive reciprocal depth to IEEE binary16 on every host.
        uint16_t PackDepth(float value)
        {
            if (!(value > 0.0f))
            {
                return 0;
            }

            int exponent;
            const float fraction = std::frexp(std::min(value, 65504.0f), &exponent);
            if (exponent < -13)
            {
                return static_cast<uint16_t>(std::lround(std::ldexp(value, 24)));
            }

            return static_cast<uint16_t>(((exponent + 13) << 10) + std::lround(fraction * 2048.0f));
        }

        void BakeVisibility(const SceneIntegrator& scene, const Vec3& origin, uint32_t size,
                            float epsilon, std::vector<uint8_t>* bytes)
        {
            bytes->resize(6 * size * size * 2);
            for (uint32_t face = 0; face < 6; ++face)
            {
                const uint32_t axis = face / 2;
                for (uint32_t y = 0; y < size; ++y)
                {
                    for (uint32_t x = 0; x < size; ++x)
                    {
                        float d[3];
                        d[axis] = face % 2 ? -1.0f : 1.0f;
                        d[(axis + 1) % 3] = 2.0f * x / (size - 1) - 1.0f;
                        d[(axis + 2) % 3] = 2.0f * y / (size - 1) - 1.0f;
                        const Vec3 direction{ d[0], d[1], d[2] };
                        const float length = Length(direction);
                        SurfaceHit hit;
                        uint16_t depth = 0;
                        if (scene.Intersect(origin, direction / length, epsilon, FLT_MAX, &hit, false))
                        {
                            depth = PackDepth(length / hit.distance);
                        }

                        const size_t offset = 2 * ((face * size + y) * size + x);
                        (*bytes)[offset] = static_cast<uint8_t>(depth);
                        (*bytes)[offset + 1] = static_cast<uint8_t>(depth >> 8);
                    }
                }
            }
        }

        Vec3 AdjustIndirect(const Vec3& indirect, float intensity, float saturation)
        {
            if (intensity == 1.0f && saturation == 1.0f)
            {
                return indirect;
            }

            const float luminance = Luminance(indirect);
            const Vec3 neutral = { luminance, luminance, luminance };
            const Vec3 saturated = neutral + (indirect - neutral) * saturation;
            return Clamp(saturated * intensity, 0.0f, FLT_MAX);
        }

        struct GBufferPixel
        {
            Vec3     position;
            Vec3     normal;
            Vec2     texcoord;
            uint32_t material = 0;
            int32_t  triangle = -1;
            uint16_t coverage = 0;
        };

        float Edge(const Vec2& a, const Vec2& b, float px, float py)
        {
            return (px - a.x) * (b.y - a.y) - (py - a.y) * (b.x - a.x);
        }

        bool Rasterize(const Scene& scene, const SceneIntegrator& integrator,
                       uint32_t width, uint32_t height,
                       std::vector<GBufferPixel>* pixels, Error* error)
        {
            pixels->assign(static_cast<size_t>(width) * height, GBufferPixel{});
            for (size_t triangle_index = 0; triangle_index < scene.triangles.size(); ++triangle_index)
            {
                const Triangle& triangle = scene.triangles[triangle_index];
                // Multi-atlas scenes retain every triangle for visibility, but
                // rasterize only the receivers assigned to this atlas.
                if (!triangle.receives_lightmap)
                {
                    continue;
                }

                Vec2 uv[3];
                for (size_t corner = 0; corner < 3; ++corner)
                {
                    uv[corner] = {
                        triangle.lightmap_uv[corner].x * width,
                        triangle.lightmap_uv[corner].y * height
                    };
                }

                const float area = Edge(uv[0], uv[1], uv[2].x, uv[2].y);
                if (std::abs(area) < 1.0e-8f)
                {
                    continue;
                }

                const int min_x = std::max(0, static_cast<int>(std::floor(std::min({ uv[0].x, uv[1].x, uv[2].x }))));
                const int max_x = std::min(static_cast<int>(width) - 1, static_cast<int>(std::ceil(std::max({ uv[0].x, uv[1].x, uv[2].x }))));
                const int min_y = std::max(0, static_cast<int>(std::floor(std::min({ uv[0].y, uv[1].y, uv[2].y }))));
                const int max_y = std::min(static_cast<int>(height) - 1, static_cast<int>(std::ceil(std::max({ uv[0].y, uv[1].y, uv[2].y }))));
                for (int y = min_y; y <= max_y; ++y)
                {
                    for (int x = min_x; x <= max_x; ++x)
                    {
                        const float px = x + 0.5f;
                        const float py = y + 0.5f;
                        const float e0 = Edge(uv[1], uv[2], px, py);
                        const float e1 = Edge(uv[2], uv[0], px, py);
                        const float e2 = Edge(uv[0], uv[1], px, py);
                        if (!((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)))
                        {
                            continue;
                        }

                        // A shared chart edge may cover the same texel center
                        // from both adjacent triangles. Shade it once, but only
                        // count strict triangle interiors when reporting atlas
                        // overlap.
                        const float edge_epsilon = std::max(1.0e-5f, std::abs(area) * 1.0e-4f);
                        const bool strict_inside =
                            (e0 > edge_epsilon && e1 > edge_epsilon && e2 > edge_epsilon) ||
                            (e0 < -edge_epsilon && e1 < -edge_epsilon && e2 < -edge_epsilon);
                        const float w0 = e0 / area;
                        const float w1 = e1 / area;
                        const float w2 = e2 / area;
                        const Vec2 surface_uv = {
                            triangle.texcoord[0].x * w0 + triangle.texcoord[1].x * w1 +
                            triangle.texcoord[2].x * w2,
                            triangle.texcoord[0].y * w0 + triangle.texcoord[1].y * w1 +
                            triangle.texcoord[2].y * w2
                        };
                        if (integrator.IsMasked(triangle.material, surface_uv))
                        {
                            continue;
                        }

                        GBufferPixel& pixel = (*pixels)[static_cast<size_t>(y) * width + x];
                        if (strict_inside)
                        {
                            ++pixel.coverage;
                        }

                        if (pixel.triangle >= 0)
                        {
                            continue;
                        }

                        pixel.position = triangle.position[0] * w0 + triangle.position[1] * w1 + triangle.position[2] * w2;
                        pixel.normal = Normalize(triangle.normal[0] * w0 + triangle.normal[1] * w1 + triangle.normal[2] * w2);
                        pixel.texcoord = surface_uv;
                        pixel.material = triangle.material;
                        pixel.triangle = static_cast<int32_t>(triangle_index);
                    }
                }
            }

            size_t covered = 0;
            for (const GBufferPixel& pixel : *pixels)
            {
                covered += pixel.triangle >= 0 ? 1 : 0;
            }

            if (covered == 0)
            {
                SetError(error, "UV rasterization covered no texels; validate TEXCOORD_1");
                return false;
            }

            return true;
        }

        void BilateralDenoise(const std::vector<GBufferPixel>& gbuffer,
                              uint32_t width,
                              uint32_t height,
                              uint32_t iterations,
                              std::vector<Vec3>* colors)
        {
            std::vector<Vec3> scratch(colors->size());
            for (uint32_t iteration = 0; iteration < iterations; ++iteration)
            {
                scratch = *colors;
                for (uint32_t y = 0; y < height; ++y)
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        const size_t center_index = static_cast<size_t>(y) * width + x;
                        if (gbuffer[center_index].triangle < 0)
                        {
                            continue;
                        }

                        Vec3 sum;
                        float weight_sum = 0.0f;
                        for (int oy = -1; oy <= 1; ++oy)
                        {
                            for (int ox = -1; ox <= 1; ++ox)
                            {
                                const int nx = static_cast<int>(x) + ox;
                                const int ny = static_cast<int>(y) + oy;
                                if (nx < 0 || ny < 0 || nx >= static_cast<int>(width) || ny >= static_cast<int>(height))
                                {
                                    continue;
                                }

                                const size_t sample_index = static_cast<size_t>(ny) * width + nx;
                                if (gbuffer[sample_index].triangle < 0)
                                {
                                    continue;
                                }

                                const float normal_weight = std::pow(std::max(0.0f, Dot(
                                                                                  gbuffer[center_index].normal, gbuffer[sample_index].normal)), 16.0f);
                                const float position_distance = Length(gbuffer[center_index].position - gbuffer[sample_index].position);
                                const float position_weight = 1.0f / (1.0f + position_distance * 8.0f);
                                const float weight = normal_weight * position_weight;
                                sum += (*colors)[sample_index] * weight;
                                weight_sum += weight;
                            }
                        }

                        if (weight_sum > 0.0f)
                        {
                            scratch[center_index] = sum / weight_sum;
                        }
                    }
                }

                colors->swap(scratch);
            }
        }

        void Dilate(uint32_t width, uint32_t height, uint32_t padding,
                    std::vector<uint8_t>* valid, std::vector<Vec3>* colors)
        {
            std::vector<uint8_t> next_valid(valid->size());
            std::vector<Vec3> next_colors(colors->size());
            for (uint32_t pass = 0; pass < padding; ++pass)
            {
                next_valid = *valid;
                next_colors = *colors;
                for (uint32_t y = 0; y < height; ++y)
                {
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        const size_t index = static_cast<size_t>(y) * width + x;
                        if ((*valid)[index])
                        {
                            continue;
                        }

                        Vec3 sum;
                        float count = 0.0f;
                        const int offsets[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
                        for (const auto& offset : offsets)
                        {
                            const int nx = static_cast<int>(x) + offset[0];
                            const int ny = static_cast<int>(y) + offset[1];
                            if (nx < 0 || ny < 0 || nx >= static_cast<int>(width) || ny >= static_cast<int>(height))
                            {
                                continue;
                            }

                            const size_t neighbor = static_cast<size_t>(ny) * width + nx;
                            if ((*valid)[neighbor])
                            {
                                sum += (*colors)[neighbor];
                                count += 1.0f;
                            }
                        }

                        if (count > 0.0f)
                        {
                            next_colors[index] = sum / count;
                            next_valid[index] = 1;
                        }
                    }
                }

                colors->swap(next_colors);
                valid->swap(next_valid);
            }
        }

        struct LightmapWork
        {
            const SceneIntegrator& m_Integrator;
            const BakeOptions&     m_Options;
            const GBufferPixel*    m_Pixels;
            Vec3*                  m_Output;
            float                  m_Epsilon;
        };

        uint64_t TraceLightmapRow(const void* context, uint32_t y)
        {
            const LightmapWork& work = *(const LightmapWork*)context;
            const SceneIntegrator& integrator = work.m_Integrator;
            const BakeOptions& options = work.m_Options;
            const float epsilon = work.m_Epsilon;
            uint64_t ray_count = 0;
            for (uint32_t x = 0; x < options.width; ++x)
            {
                const size_t index = static_cast<size_t>(y) * options.width + x;
                const GBufferPixel& pixel = work.m_Pixels[index];
                if (pixel.triangle < 0)
                {
                    continue;
                }

                Vec3 direct = integrator.EvaluateDirect(
                    pixel.position, pixel.normal, epsilon, &ray_count);
                Vec3 indirect;
                if (options.bounces > 0)
                {
                    IntegratorRng rng(options.seed ^ (x * 0x9e3779b9u) ^ (y * 0x85ebca6bu));
                    for (uint32_t sample = 0; sample < options.samples; ++sample)
                    {
                        const Vec3 direction = SceneIntegrator::SampleCosineDirection(
                            pixel.normal, &rng);
                        indirect += integrator.TraceRadiance(
                            pixel.position + pixel.normal * epsilon, direction,
                            options.bounces, epsilon, &rng, &ray_count);
                    }

                    indirect = indirect / static_cast<float>(options.samples);
                }

                Vec3 irradiance = direct + indirect;
                const float luminance = Luminance(irradiance);
                if (options.firefly_clamp > 0.0f && luminance > options.firefly_clamp)
                {
                    const float clamp_scale = options.firefly_clamp / luminance;
                    direct = direct * clamp_scale;
                    indirect = indirect * clamp_scale;
                }

                irradiance = direct + AdjustIndirect(
                    indirect, options.indirect_intensity,
                    options.indirect_saturation);
                work.m_Output[index] = Clamp(irradiance, 0.0f, FLT_MAX);
            }

            return ray_count;
        }

        struct SunWork
        {
            const SceneIntegrator& integrator;
            Vec3 origin, step_u, step_v, direction;
            float range;
            uint32_t size;
            uint8_t* depth;
        };

        uint64_t TraceSunRow(const void* context, uint32_t y)
        {
            const SunWork& work = *static_cast<const SunWork*>(context);
            const Vec3 row = work.origin + work.step_v * (y + 0.5f);
            for (uint32_t x = 0; x < work.size; ++x)
            {
                const Vec3 origin = row + work.step_u * (x + 0.5f);
                float distance = work.range;
                work.integrator.Occluded(origin, work.direction, 0.0f, work.range, &distance);
                const uint32_t depth = static_cast<uint32_t>(
                    std::clamp(distance / work.range, 0.0f, 1.0f) * 65535.0f + 0.5f);
                const uint32_t index = 2 * (y * work.size + x);
                work.depth[index] = static_cast<uint8_t>(depth >> 8);
                work.depth[index + 1] = static_cast<uint8_t>(depth);
            }
            return work.size;
        }

        // Orthographic XY covers receivers. Extend the near plane toward the
        // sun to include shadow casters even when they lie outside the volume.
        bool BakeSunShadow(const Scene& scene, const std::vector<Light>& lights,
                           const SceneIntegrator& integrator, const ProbeBakeOptions& options,
                           SunShadowMap& output, Error* error)
        {
            const uint32_t size = options.sun_shadow_resolution;
            if (size < 128 || size > 2048 || (size & (size - 1)) != 0)
            {
                SetError(error, "Sun shadow resolution must be a power of two from 128 to 2048");
                return false;
            }
            const Light* sun = nullptr;
            for (const Light& light : lights)
            {
                if (light.type != LightType::Directional)
                    continue;
                if (sun)
                {
                    SetError(error, "Sun shadows require exactly one directional light, found multiple");
                    return false;
                }
                sun = &light;
            }
            if (!sun)
            {
                SetError(error, "Sun shadows require a directional light in the probe collection");
                return false;
            }

            const Vec3 forward = Normalize(sun->direction);
            const Vec3 up = std::abs(forward.y) < 0.99f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
            const Vec3 right = Normalize(Cross(up, forward));
            const Vec3 axes[] = {right, Cross(forward, right), forward};
            const Vec3 center = (options.sun_bounds_max + options.sun_bounds_min) * 0.5f;
            const Vec3 half = (options.sun_bounds_max - options.sun_bounds_min) * 0.5f;
            Vec3 origin;
            float span[3];
            for (int i = 0; i < 3; ++i)
            {
                const Vec3 axis = axes[i];
                const Vec3 absolute = {std::abs(axis.x), std::abs(axis.y), std::abs(axis.z)};
                const float radius = Dot(absolute, half);
                const float padding = std::max(1.0e-5f, 4.0f * radius / size);
                float start = Dot(axis, center) - radius;
                if (i == 2)
                {
                    const Vec3 scene_center = (scene.bounds_min + scene.bounds_max) * 0.5f;
                    const Vec3 scene_half = (scene.bounds_max - scene.bounds_min) * 0.5f;
                    start = std::min(start, Dot(axis, scene_center) - Dot(absolute, scene_half));
                }
                start -= padding;
                span[i] = Dot(axis, center) + radius + padding - start;
                if (!(span[i] > 0) || !std::isfinite(span[i]))
                {
                    SetError(error, "Invalid sun shadow projection");
                    return false;
                }
                origin += axis * start;
                const Vec3 scaled = axis / span[i];
                output.projection[i] = {scaled.x, scaled.y, scaled.z, -start / span[i]};
            }
            output.radiance = sun->color * sun->intensity;
            output.depth.resize(2 * size * size);
            const SunWork work = {integrator, origin, right * (span[0] / size),
                                  axes[1] * (span[1] / size), forward, span[2], size, output.depth.data()};
            RunBakeJobs("Sun shadows", TraceSunRow, &work, size, 1);
            return true;
        }

        struct ProbeWork
        {
            const SceneIntegrator&  m_Integrator;
            const ProbeBakeOptions& m_Options;
            ProbeSample*            m_Probes;
            float                   m_Epsilon;
        };

        Vec3 ProjectProbeSample(const DirectionalSample& term, float scale, float weight, const ProbeBakeOptions& options, ProbeSample& probe)
        {
            const Vec3 value = AdjustIndirect(term.radiance * scale, options.indirect_intensity, options.indirect_saturation);
            AccumulateProbeRadiance(term.direction, value, weight, options.sh_order, &probe.irradiance_sh);
            return value;
        }

        uint64_t TraceProbe(const void* context, uint32_t index)
        {
            const ProbeWork& work = *(const ProbeWork*)context;
            const SceneIntegrator& integrator = work.m_Integrator;
            const ProbeBakeOptions& options = work.m_Options;
            const uint32_t face_size = options.visibility_resolution;
            const float epsilon = work.m_Epsilon;
            uint64_t ray_count = 0;
            ProbeSample& probe = work.m_Probes[index];
            if (face_size != 0)
            {
                BakeVisibility(integrator, probe.grid_position + probe.relocation_offset,
                               face_size, epsilon, &probe.visibility_depth);
                ray_count += 6u * face_size * face_size;
            }

            if (probe.validity != ProbeValidity::Valid &&
                probe.validity != ProbeValidity::Relocated)
            {
                return ray_count;
            }

            const Vec3 position = probe.grid_position + probe.relocation_offset;
            IntegratorRng rng(options.seed ^ (index * 0x9e3779b9u));
            constexpr float FOUR_PI = 12.56637061435917295385f;
            const float projection_weight = FOUR_PI /
                                            static_cast<float>(options.samples);
            float mean_luminance = 0.0f;
            float luminance_m2 = 0.0f;
            for (uint32_t sample = 0; sample < options.samples; ++sample)
            {
                const ProbeRadianceSample pair = integrator.SampleProbe(
                    position, options.bounces + 1, epsilon, &rng, &ray_count,
                    options.exclude_direct_emission);
                const float luminance = Luminance(pair.sphere.radiance + pair.emitter.radiance);
                float scale = 1.0f;
                if (options.firefly_clamp > 0.0f && luminance > options.firefly_clamp)
                {
                    scale = options.firefly_clamp / luminance;
                }

                // Project each term along its own direction; the light PDF and
                // MIS weights are already folded into the radiance estimates.
                Vec3 value = ProjectProbeSample(pair.sphere, scale, projection_weight, options, probe);
                if (Luminance(pair.emitter.radiance) > 0.0f)
                {
                    value += ProjectProbeSample(pair.emitter, scale, projection_weight, options, probe);
                }

                const float clamped_luminance = Luminance(value);
                const float delta = clamped_luminance - mean_luminance;
                mean_luminance += delta / static_cast<float>(sample + 1);
                luminance_m2 += delta * (clamped_luminance - mean_luminance);
            }

            ConvolveProbeRadianceToIrradiance(
                options.sh_order, &probe.irradiance_sh);
            probe.preview_irradiance = Clamp(
                ProbeAmbientIrradiance(probe.irradiance_sh),
                0.0f, FLT_MAX);
            probe.sample_variance = options.samples > 1
                ? luminance_m2 / static_cast<float>(options.samples - 1)
                : 0.0f;
            return ray_count;
        }

    }

    bool Bake(const Scene& scene,
              const std::vector<Light>& lights,
              const BakeOptions& options,
              BakeResult* result,
              Error* error)
    {
        if (options.width == 0 || options.height == 0 || options.samples == 0)
        {
            SetError(error, "width, height, and samples must be greater than zero");
            return false;
        }

        if (!std::isfinite(options.firefly_clamp) ||
            !std::isfinite(options.indirect_intensity) ||
            !std::isfinite(options.indirect_saturation) ||
            options.firefly_clamp < 0.0f ||
            options.indirect_intensity < 0.0f ||
            options.indirect_saturation < 0.0f)
        {
            SetError(error, "firefly clamp and indirect controls must be finite and non-negative");
            return false;
        }

        SceneIntegrator integrator;
        if (!integrator.Build(scene, lights, error))
        {
            return false;
        }

        std::vector<GBufferPixel> gbuffer;
        if (!Rasterize(scene, integrator, options.width, options.height, &gbuffer, error))
        {
            return false;
        }

        result->width = options.width;
        result->height = options.height;
        result->irradiance.assign(gbuffer.size(), Vec3{});
        result->valid.assign(gbuffer.size(), 0);
        result->covered_texels = 0;
        result->overlap_texels = 0;
        for (size_t index = 0; index < gbuffer.size(); ++index)
        {
            if (gbuffer[index].triangle >= 0)
            {
                result->valid[index] = 1;
                ++result->covered_texels;
            }

            if (gbuffer[index].coverage > 1)
            {
                ++result->overlap_texels;
            }
        }

        const float scene_extent = Length(scene.bounds_max - scene.bounds_min);
        const float epsilon = std::max(1.0e-5f, scene_extent * 1.0e-5f);
        LightmapWork work = { integrator, options, gbuffer.data(), result->irradiance.data(), epsilon };
        result->traced_rays = RunBakeJobs("Lightmap", TraceLightmapRow, &work, options.height, 1);
        result->denoiser = "disabled";
        if (options.denoise_iterations > 0)
        {
            Error denoise_error;
            if (DenoiseOidn(options.width, options.height, result->valid,
                            &result->irradiance, &denoise_error))
            {
                result->denoiser = "oidn-rtlightmap";
            }
            else
            {
                BilateralDenoise(gbuffer, options.width, options.height,
                                 options.denoise_iterations, &result->irradiance);
                result->denoiser = "bilateral-fallback";
            }
        }

        Dilate(options.width, options.height, options.padding, &result->valid, &result->irradiance);
        return true;
    }

    bool BakeProbes(const Scene& scene,
                    const std::vector<Light>& lights,
                    const ProbeBakeOptions& options,
                    ProbeBakeResult* result,
                    Error* error)
    {
        if (options.samples == 0 || (options.sh_order != 1 && options.sh_order != 2) ||
            !std::isfinite(options.indirect_intensity) ||
            !std::isfinite(options.indirect_saturation) ||
            options.indirect_intensity < 0.0f ||
            options.indirect_saturation < 0.0f ||
            options.preview_scale == 0 ||
            options.preview_scale > 4096)
        {
            SetError(error, "probe samples must be positive, SH order must be 1 or 2, indirect controls must be finite and non-negative, and preview scale must be between 1 and 4096");
            return false;
        }

        const uint32_t face_size = options.visibility_resolution;
        if (face_size != 0 && face_size != 16 && face_size != 32)
        {
            SetError(error, "visibility_resolution must be 0, 16 or 32");
            return false;
        }

        ProbeBakeOptions resolved_options;
        if (!ResolveProbeBakeOptions(options, &resolved_options, error))
        {
            return false;
        }

        const uint64_t probe_count_64 = static_cast<uint64_t>(resolved_options.count_x) *
                                        resolved_options.count_y * resolved_options.count_z;
        // The host returns one protobuf message. Reject payloads that would
        // exceed its 2 GiB size limit before allocating or tracing any probes.
        const uint64_t sh_bytes = 12 * (options.sh_order + 1) * (options.sh_order + 1);
        const uint64_t bytes_per_probe = 12u * face_size * face_size + sh_bytes + 32u;
        const uint64_t sun_bytes = 2ull * options.sun_shadow_resolution * options.sun_shadow_resolution;
        if (options.sun_shadow_resolution > 2048 || sun_bytes > 0x7fffffffu ||
            probe_count_64 > (0x7fffffffu - sun_bytes) / bytes_per_probe)
        {
            SetError(error, "probe visibility payload exceeds the host result size limit");
            return false;
        }

        const uint64_t preview_width = static_cast<uint64_t>(resolved_options.count_x) *
                                       resolved_options.count_z * resolved_options.preview_scale;
        constexpr uint64_t PROBE_PREVIEW_PANELS = 4u;
        const uint64_t preview_height = static_cast<uint64_t>(resolved_options.count_y) *
                                        resolved_options.preview_scale * PROBE_PREVIEW_PANELS;
        if (preview_width > 16384u || preview_height > 16384u ||
            preview_width * preview_height > 16777216u)
        {
            SetError(error, "probe preview exceeds the limits of 16384 pixels per axis and 16 megapixels");
            return false;
        }

        SceneIntegrator integrator;
        if (!integrator.Build(scene, lights, error))
        {
            return false;
        }

        result->sun_shadow = {};
        if (options.sun_shadow_resolution &&
            !BakeSunShadow(scene, lights, integrator, options, result->sun_shadow, error))
            return false;

        integrator.PrepareProbeEmitters();

        result->options = resolved_options;
        result->traced_rays = 0;
        result->valid_probes = 0;
        result->relocated_probes = 0;
        result->inside_probes = 0;
        result->too_close_probes = 0;
        result->unrelocatable_probes = 0;
        result->failed_relocation_probes = 0;
        result->repaired_probes = 0;
        result->high_variance_probes = 0;
        result->mean_sample_variance = 0.0f;
        result->max_sample_variance = 0.0f;
        result->filter_visibility_rays = 0;
        if (!PlaceProbeGrid(scene, integrator, resolved_options, &result->probes, error))
        {
            return false;
        }

        for (const ProbeSample& probe : result->probes)
        {
            if (probe.initial_validity == ProbeValidity::InsideGeometry)
            {
                ++result->inside_probes;
            }
            else if (probe.initial_validity == ProbeValidity::TooCloseToGeometry)
            {
                ++result->too_close_probes;
            }

            if (probe.validity == ProbeValidity::Valid)
            {
                ++result->valid_probes;
            }
            else if (probe.validity == ProbeValidity::Relocated)
            {
                ++result->relocated_probes;
            }
            else if (probe.validity == ProbeValidity::NoValidRelocation)
            {
                ++result->unrelocatable_probes;
                ++result->failed_relocation_probes;
            }
        }

        const float scene_extent = Length(scene.bounds_max - scene.bounds_min);
        const float epsilon = std::max(1.0e-5f, scene_extent * 1.0e-5f);
        ProbeWork work = { integrator, resolved_options, result->probes.data(), epsilon };
        result->traced_rays = RunBakeJobs("Probes", TraceProbe, &work, (uint32_t)probe_count_64, 1);
        result->traced_rays += options.sun_shadow_resolution * options.sun_shadow_resolution;
        return RepairAndFilterProbeGrid(
            integrator, resolved_options, result, error);
    }

    bool ShadowVisibilitySelfTest(Error* error)
    {
        Scene scene;
        scene.materials.emplace_back();
        scene.bounds_min = { -1.0f, 0.0f, -1.0f };
        scene.bounds_max = { 1.0f, 2.0f, 1.0f };

        Triangle receiver;
        receiver.position[0] = { -1.0f, 0.0f, -1.0f };
        receiver.position[1] = { 1.0f, 0.0f, -1.0f };
        receiver.position[2] = { 0.0f, 0.0f, 1.0f };
        receiver.lightmap_uv[0] = { 0.0f, 0.0f };
        receiver.lightmap_uv[1] = { 1.0f, 0.0f };
        receiver.lightmap_uv[2] = { 0.5f, 1.0f };
        for (Vec3& normal : receiver.normal)
        {
            normal = { 0.0f, 1.0f, 0.0f };
        }

        scene.triangles.push_back(receiver);

        // The light sees the back face of this single-sided triangle. It must
        // still block a visibility ray, even though a bounce ray would ignore it.
        Triangle occluder;
        occluder.position[0] = { -1.0f, 1.0f, -1.0f };
        occluder.position[1] = { 0.0f, 1.0f, 1.0f };
        occluder.position[2] = { 1.0f, 1.0f, -1.0f };
        for (Vec3& normal : occluder.normal)
        {
            normal = { 0.0f, 1.0f, 0.0f };
        }

        scene.triangles.push_back(occluder);

        Light light;
        light.type = LightType::Point;
        light.position = { 0.0f, 2.0f, 0.0f };
        light.intensity = 1.0f;
        light.range = 10.0f;

        BakeOptions options;
        options.width = 1;
        options.height = 1;
        options.samples = 1;
        options.bounces = 0;
        options.padding = 0;
        options.denoise_iterations = 0;

        BakeResult result;
        if (!Bake(scene, { light }, options, &result, error))
        {
            return false;
        }

        if (result.irradiance.size() != 1 || Luminance(result.irradiance[0]) > 1.0e-6f)
        {
            SetError(error, "two-sided shadow visibility self-test failed");
            return false;
        }

        // With a vertical sun the blocker sits above the entire receiver
        // volume. Its center must shadow the volume only when casting is on.
        Light sun;
        sun.type = LightType::Directional;
        sun.direction = {0, -1, 0};
        sun.intensity = 3.0f;
        const std::vector<Light> lights = {sun};
        ProbeBakeOptions probes;
        probes.sun_shadow_resolution = 128;
        probes.sun_bounds_min = {-1, 0, -1};
        probes.sun_bounds_max = {1, 0.8f, 1};
        for (bool casting : {true, false})
        {
            scene.triangles.back().casts_shadows = casting;
            SceneIntegrator integrator;
            SunShadowMap map;
            if (!integrator.Build(scene, lights, error) ||
                !BakeSunShadow(scene, lights, integrator, probes, map, error))
                return false;
            const Vec4& z = map.projection[2];
            const uint32_t middle = (64 * 128 + 64) * 2;
            const float depth = (256.0f * map.depth[middle] + map.depth[middle + 1]) / 65535.0f;
            if ((z.y * 0.5f + z.w > depth) != casting || map.radiance.x != 3.0f ||
                map.depth[0] != 255 || map.depth[1] != 255)
            {
                SetError(error, "Sun shadow depth or caster exclusion self-test failed");
                return false;
            }
        }

        scene.triangles.back().casts_shadows = false;
        if (!Bake(scene, { light }, options, &result, error))
        {
            return false;
        }

        if (Luminance(result.irradiance[0]) <= 1.0e-6f)
        {
            SetError(error, "non-casting mesh blocked direct light");
            return false;
        }

        return true;
    }

    bool WriteHdr(const char* path, const BakeResult& result, Error* error)
    {
        std::vector<float> pixels(result.irradiance.size() * 3);
        for (size_t index = 0; index < result.irradiance.size(); ++index)
        {
            pixels[index * 3 + 0] = result.irradiance[index].x;
            pixels[index * 3 + 1] = result.irradiance[index].y;
            pixels[index * 3 + 2] = result.irradiance[index].z;
        }

        if (!stbi_write_hdr(path, static_cast<int>(result.width), static_cast<int>(result.height), 3, pixels.data()))
        {
            SetError(error, "failed to write HDR atlas: %s", path);
            return false;
        }

        return true;
    }

    bool WritePreviewPng(const char* path, const BakeResult& result, Error* error)
    {
        std::vector<uint8_t> pixels(result.irradiance.size() * 4);
        for (size_t index = 0; index < result.irradiance.size(); ++index)
        {
            Vec3 color = result.irradiance[index];
            color = {
                EncodePreviewHdr(color.x),
                EncodePreviewHdr(color.y),
                EncodePreviewHdr(color.z)
            };
            pixels[index * 4 + 0] = static_cast<uint8_t>(std::clamp(color.x * 255.0f, 0.0f, 255.0f));
            pixels[index * 4 + 1] = static_cast<uint8_t>(std::clamp(color.y * 255.0f, 0.0f, 255.0f));
            pixels[index * 4 + 2] = static_cast<uint8_t>(std::clamp(color.z * 255.0f, 0.0f, 255.0f));
            pixels[index * 4 + 3] = 255;
        }

        if (!stbi_write_png(path, static_cast<int>(result.width), static_cast<int>(result.height), 4,
                            pixels.data(), static_cast<int>(result.width * 4)))
        {
            SetError(error, "failed to write preview PNG: %s", path);
            return false;
        }

        return true;
    }

    bool WriteProbePreviewPng(const char* path, const ProbeBakeResult& result, Error* error)
    {
        const ProbeBakeOptions& options = result.options;
        const uint32_t scale = std::max(1u, options.preview_scale);
        constexpr uint32_t PANEL_COUNT = 4;
        const uint32_t width = options.count_x * options.count_z * scale;
        const uint32_t panel_height = options.count_y * scale;
        const uint32_t height = panel_height * PANEL_COUNT;
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 255);
        for (uint32_t z = 0; z < options.count_z; ++z)
        {
            for (uint32_t y = 0; y < options.count_y; ++y)
            {
                for (uint32_t x = 0; x < options.count_x; ++x)
                {
                    const size_t probe_index =
                        (static_cast<size_t>(z) * options.count_y + y) * options.count_x + x;
                    const ProbeSample& probe = result.probes[probe_index];
                    for (uint32_t panel = 0; panel < PANEL_COUNT; ++panel)
                    {
                        Vec3 color;
                        if (panel == 0)
                        {
                            color = probe.preview_irradiance;
                            color = { color.x / (1.0f + color.x),
                                      color.y / (1.0f + color.y),
                                      color.z / (1.0f + color.z) };
                            color = { std::pow(std::max(0.0f, color.x), 1.0f / 2.2f),
                                      std::pow(std::max(0.0f, color.y), 1.0f / 2.2f),
                                      std::pow(std::max(0.0f, color.z), 1.0f / 2.2f) };
                        }
                        else if (panel == 1)
                        {
                            switch (probe.validity)
                            {
                                case ProbeValidity::Valid:
                                {
                                    color = { 0.1f, 0.8f, 0.2f };
                                    break;
                                }
                                case ProbeValidity::Relocated:
                                {
                                    color = { 0.0f, 0.8f, 1.0f };
                                    break;
                                }
                                case ProbeValidity::Repaired:
                                {
                                    color = { 0.2f, 0.35f, 1.0f };
                                    break;
                                }
                                case ProbeValidity::InsideGeometry:
                                {
                                    color = { 1.0f, 0.0f, 0.0f };
                                    break;
                                }
                                case ProbeValidity::TooCloseToGeometry:
                                {
                                    color = { 1.0f, 0.5f, 0.0f };
                                    break;
                                }
                                default:
                                {
                                    color = { 1.0f, 0.0f, 1.0f };
                                    break;
                                }
                            }
                        }
                        else if (panel == 2)
                        {
                            const float normalized = options.max_relocation_distance > 0.0f
                                ? std::clamp(Length(probe.relocation_offset) /
                                             options.max_relocation_distance, 0.0f, 1.0f)
                                : 0.0f;
                            color = { normalized, normalized* 0.65f, 0.0f };
                        }
                        else
                        {
                            const float normalized = options.variance_warning_threshold > 0.0f
                                ? std::clamp(probe.sample_variance /
                                             options.variance_warning_threshold, 0.0f, 1.0f)
                                : (probe.sample_variance > 0.0f ? 1.0f : 0.0f);
                            color = { normalized,
                                      1.0f - std::abs(2.0f * normalized - 1.0f),
                                      1.0f - normalized };
                        }

                        const uint8_t rgba[4] = {
                            static_cast<uint8_t>(std::clamp(color.x, 0.0f, 1.0f) * 255.0f + 0.5f),
                            static_cast<uint8_t>(std::clamp(color.y, 0.0f, 1.0f) * 255.0f + 0.5f),
                            static_cast<uint8_t>(std::clamp(color.z, 0.0f, 1.0f) * 255.0f + 0.5f), 255 };
                        const uint32_t tile_x = (z * options.count_x + x) * scale;
                        const uint32_t tile_y = panel * panel_height +
                                                (options.count_y - 1 - y) * scale;
                        for (uint32_t py = 0; py < scale; ++py)
                        {
                            for (uint32_t px = 0; px < scale; ++px)
                            {
                                const size_t pixel =
                                    (static_cast<size_t>(tile_y + py) * width + tile_x + px) * 4;
                                std::memcpy(pixels.data() + pixel, rgba, sizeof(rgba));
                            }
                        }
                    }
                }
            }
        }

        if (!stbi_write_png(path, static_cast<int>(width), static_cast<int>(height),
                            4, pixels.data(), static_cast<int>(width * 4)))
        {
            SetError(error, "failed to write probe slice preview: %s", path);
            return false;
        }

        return true;
    }

}

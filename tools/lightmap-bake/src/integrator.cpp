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

#include "integrator.h"

#include <embree4/rtcore.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace lightbaker
{
    namespace
    {
        constexpr float PI = 3.14159265358979323846f;

        float SrgbToLinear(float value)
        {
            return value <= 0.04045f
                ? value / 12.92f
                : std::pow((value + 0.055f) / 1.055f, 2.4f);
        }

        float WrapCoordinate(float value, TextureWrap wrap)
        {
            if (wrap == TextureWrap::ClampToEdge)
                return std::clamp(value, 0.0f, 1.0f);
            if (wrap == TextureWrap::MirroredRepeat)
            {
                const float cell = std::floor(value);
                const float fraction = value - cell;
                return (static_cast<int64_t>(cell) & 1) == 0 ? fraction : 1.0f - fraction;
            }
            return value - std::floor(value);
        }

        int WrapIndex(int value, int size, TextureWrap wrap)
        {
            if (wrap == TextureWrap::ClampToEdge)
                return std::clamp(value, 0, size - 1);
            const int period = wrap == TextureWrap::MirroredRepeat ? size * 2 : size;
            int index = value % period;
            if (index < 0)
                index += period;
            if (wrap == TextureWrap::MirroredRepeat && index >= size)
                index = period - index - 1;
            return index;
        }

        Vec4 ReadTexel(const Texture& texture, int x, int y,
                       TextureWrap wrap_u, TextureWrap wrap_v)
        {
            x = WrapIndex(x, static_cast<int>(texture.width), wrap_u);
            y = WrapIndex(y, static_cast<int>(texture.height), wrap_v);
            const size_t offset = (static_cast<size_t>(y) * texture.width + x) * texture.channels;
            if (texture.channels == 1)
            {
                const float value = texture.pixels[offset] / 255.0f;
                return {value, value, value, 1.0f};
            }
            float red = texture.pixels[offset] / 255.0f;
            float green = texture.pixels[offset + 1] / 255.0f;
            float blue = texture.pixels[offset + 2] / 255.0f;
            if (texture.srgb)
            {
                red = SrgbToLinear(red);
                green = SrgbToLinear(green);
                blue = SrgbToLinear(blue);
            }
            const float alpha = texture.channels == 4
                ? texture.pixels[offset + 3] / 255.0f : 1.0f;
            return {red, green, blue, alpha};
        }

        Vec4 SampleTexture(const Scene& scene, const TextureBinding& binding, const Vec2& input_uv)
        {
            if (binding.texture < 0 || static_cast<size_t>(binding.texture) >= scene.textures.size())
                return {1.0f, 1.0f, 1.0f, 1.0f};
            const Texture& texture = scene.textures[binding.texture];
            float u = binding.transform[0] * input_uv.x +
                      binding.transform[1] * input_uv.y + binding.transform[2];
            float v = binding.transform[3] * input_uv.x +
                      binding.transform[4] * input_uv.y + binding.transform[5];
            u = WrapCoordinate(u, binding.wrap_u);
            v = WrapCoordinate(v, binding.wrap_v);
            if (binding.nearest)
            {
                const int x = std::min(int(u * texture.width), int(texture.width) - 1);
                const int y = std::min(int(v * texture.height), int(texture.height) - 1);
                return ReadTexel(texture, x, y, binding.wrap_u, binding.wrap_v);
            }
            const float x = u * texture.width - 0.5f;
            const float y = v * texture.height - 0.5f;
            const int x0 = static_cast<int>(std::floor(x));
            const int y0 = static_cast<int>(std::floor(y));
            const float tx = x - x0;
            const float ty = y - y0;
            const Vec4 p00 = ReadTexel(texture, x0, y0, binding.wrap_u, binding.wrap_v);
            const Vec4 p10 = ReadTexel(texture, x0 + 1, y0, binding.wrap_u, binding.wrap_v);
            const Vec4 p01 = ReadTexel(texture, x0, y0 + 1, binding.wrap_u, binding.wrap_v);
            const Vec4 p11 = ReadTexel(texture, x0 + 1, y0 + 1, binding.wrap_u, binding.wrap_v);
            const auto mix = [](float a, float b, float amount) { return a + (b - a) * amount; };
            return {
                mix(mix(p00.x, p10.x, tx), mix(p01.x, p11.x, tx), ty),
                mix(mix(p00.y, p10.y, tx), mix(p01.y, p11.y, tx), ty),
                mix(mix(p00.z, p10.z, tx), mix(p01.z, p11.z, tx), ty),
                mix(mix(p00.w, p10.w, tx), mix(p01.w, p11.w, tx), ty)
            };
        }

        float Smoothstep(float edge0, float edge1, float x)
        {
            if (edge0 == edge1)
                return x >= edge1 ? 1.0f : 0.0f;
            const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        Vec3 ClosestPointOnTriangle(const Vec3& point,
                                    const Vec3& a,
                                    const Vec3& b,
                                    const Vec3& c,
                                    float* barycentric_b,
                                    float* barycentric_c)
        {
            const Vec3 ab = b - a;
            const Vec3 ac = c - a;
            const Vec3 ap = point - a;
            const float d1 = Dot(ab, ap);
            const float d2 = Dot(ac, ap);
            if (d1 <= 0.0f && d2 <= 0.0f)
            {
                *barycentric_b = 0.0f;
                *barycentric_c = 0.0f;
                return a;
            }

            const Vec3 bp = point - b;
            const float d3 = Dot(ab, bp);
            const float d4 = Dot(ac, bp);
            if (d3 >= 0.0f && d4 <= d3)
            {
                *barycentric_b = 1.0f;
                *barycentric_c = 0.0f;
                return b;
            }

            const float vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
            {
                const float v = d1 / (d1 - d3);
                *barycentric_b = v;
                *barycentric_c = 0.0f;
                return a + ab * v;
            }

            const Vec3 cp = point - c;
            const float d5 = Dot(ab, cp);
            const float d6 = Dot(ac, cp);
            if (d6 >= 0.0f && d5 <= d6)
            {
                *barycentric_b = 0.0f;
                *barycentric_c = 1.0f;
                return c;
            }

            const float vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
            {
                const float w = d2 / (d2 - d6);
                *barycentric_b = 0.0f;
                *barycentric_c = w;
                return a + ac * w;
            }

            const float va = d3 * d6 - d5 * d4;
            if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
            {
                const Vec3 bc = c - b;
                const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
                *barycentric_b = 1.0f - w;
                *barycentric_c = w;
                return b + bc * w;
            }

            const float inverse = 1.0f / (va + vb + vc);
            *barycentric_b = vb * inverse;
            *barycentric_c = vc * inverse;
            return a + ab * *barycentric_b + ac * *barycentric_c;
        }

        struct MeshEmitter
        {
            uint32_t triangle;
            Vec3 normal;
            double area_weight;     // Unnormalized probability density per unit area.
            double cumulative_mass;
        };

        double EmitterPdf(const MeshEmitter& emitter, const Vec3& direction,
                          float distance, double total_mass)
        {
            const double cosine = std::abs(Dot(emitter.normal, direction));
            return cosine > 0.0 ? emitter.area_weight / total_mass * distance * distance / cosine : 0.0;
        }

        struct ClosestSurfaceQuery
        {
            const Scene* scene = nullptr;
            const SceneIntegrator* integrator = nullptr;
            Vec3 query_position;
            SurfaceHit hit;
            bool found = false;
        };

        bool ClosestSurfaceCallback(RTCPointQueryFunctionArguments* arguments)
        {
            ClosestSurfaceQuery* query = static_cast<ClosestSurfaceQuery*>(arguments->userPtr);
            if (arguments->primID >= query->scene->triangles.size())
                return false;
            const Triangle& triangle = query->scene->triangles[arguments->primID];
            float barycentric_b = 0.0f;
            float barycentric_c = 0.0f;
            const Vec3 closest = ClosestPointOnTriangle(
                query->query_position,
                triangle.position[0], triangle.position[1], triangle.position[2],
                &barycentric_b, &barycentric_c);
            const float distance = Length(closest - query->query_position);
            if (distance >= arguments->query->radius)
                return false;
            const float barycentric_a = 1.0f - barycentric_b - barycentric_c;
            const Vec2 uv = {
                triangle.texcoord[0].x * barycentric_a +
                    triangle.texcoord[1].x * barycentric_b +
                    triangle.texcoord[2].x * barycentric_c,
                triangle.texcoord[0].y * barycentric_a +
                    triangle.texcoord[1].y * barycentric_b +
                    triangle.texcoord[2].y * barycentric_c
            };
            if (query->integrator->IsMasked(triangle.material, uv))
                return false;
            arguments->query->radius = distance;
            query->hit.position = closest;
            query->hit.normal = Normalize(
                triangle.normal[0] * barycentric_a +
                triangle.normal[1] * barycentric_b +
                triangle.normal[2] * barycentric_c);
            query->hit.texcoord = uv;
            query->hit.material = triangle.material;
            query->hit.triangle = arguments->primID;
            query->hit.distance = distance;
            query->hit.back_face = false;
            query->found = true;
            return true;
        }
    }

    struct SceneIntegrator::Impl
    {
        const Scene* scene = nullptr;
        const std::vector<Light>* lights = nullptr;
        // Both keys are monotonic, so selection by mass and lookup by primitive
        // ID share one compact table, including in scenes with sparse emitters.
        std::vector<MeshEmitter> emitters;
        RTCDevice device = nullptr;
        RTCScene ray_scene = nullptr;

        ~Impl()
        {
            if (ray_scene)
                rtcReleaseScene(ray_scene);
            if (device)
                rtcReleaseDevice(device);
        }
    };

    IntegratorRng::IntegratorRng(uint32_t seed)
    : m_State(seed ? seed : 1u)
    {
    }

    uint32_t IntegratorRng::Next()
    {
        uint32_t value = m_State;
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
        m_State = value;
        return value;
    }

    float IntegratorRng::Uniform()
    {
        return static_cast<float>(Next() & 0x00ffffffu) / static_cast<float>(0x01000000u);
    }

    SceneIntegrator::SceneIntegrator()
    : m_Impl(new Impl())
    {
    }

    SceneIntegrator::~SceneIntegrator() = default;

    bool SceneIntegrator::Build(const Scene& scene,
                                const std::vector<Light>& lights,
                                Error* error)
    {
        m_Impl->scene = &scene;
        m_Impl->lights = &lights;
        m_Impl->device = rtcNewDevice("threads=0");
        if (!m_Impl->device)
        {
            SetError(error, "Embree failed to create a device");
            return false;
        }
        m_Impl->ray_scene = rtcNewScene(m_Impl->device);
        RTCGeometry geometry = rtcNewGeometry(m_Impl->device, RTC_GEOMETRY_TYPE_TRIANGLE);
        float* vertices = static_cast<float*>(rtcSetNewGeometryBuffer(
            geometry, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3,
            sizeof(float) * 3, scene.triangles.size() * 3));
        uint32_t* indices = static_cast<uint32_t*>(rtcSetNewGeometryBuffer(
            geometry, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3,
            sizeof(uint32_t) * 3, scene.triangles.size()));
        if (!vertices || !indices)
        {
            rtcReleaseGeometry(geometry);
            SetError(error, "Embree failed to allocate triangle buffers");
            return false;
        }
        for (size_t triangle = 0; triangle < scene.triangles.size(); ++triangle)
        {
            for (size_t corner = 0; corner < 3; ++corner)
            {
                const Vec3& position = scene.triangles[triangle].position[corner];
                const size_t offset = (triangle * 3 + corner) * 3;
                vertices[offset + 0] = position.x;
                vertices[offset + 1] = position.y;
                vertices[offset + 2] = position.z;
                indices[triangle * 3 + corner] = static_cast<uint32_t>(triangle * 3 + corner);
            }
        }
        rtcCommitGeometry(geometry);
        rtcAttachGeometry(m_Impl->ray_scene, geometry);
        rtcReleaseGeometry(geometry);
        rtcCommitScene(m_Impl->ray_scene);
        if (rtcGetDeviceError(m_Impl->device) != RTC_ERROR_NONE)
        {
            SetError(error, "Embree failed while building the triangle acceleration structure");
            return false;
        }
        return true;
    }

    void SceneIntegrator::PrepareProbeEmitters()
    {
        m_Impl->emitters.clear();
        const Scene& scene = *m_Impl->scene;
        double total_mass = 0.0;
        for (size_t triangle = 0; triangle < scene.triangles.size(); ++triangle)
        {
            const Triangle& face = scene.triangles[triangle];
            const Material& material = scene.materials[std::min<size_t>(face.material, scene.materials.size() - 1)];
            const float strength = Luminance(material.emissive);
            if (!(strength > 0.0f))
            {
                continue;
            }
            const Vec3 cross = Cross(face.position[1] - face.position[0], face.position[2] - face.position[0]);
            const float twice_area = Length(cross);
            if (twice_area <= 1.e-20f)
            {
                continue;
            }

            // Estimate emitted power cheaply for textured triangles. Keep support
            // for bright texels missed by the quadrature; each ray reads the real UV.
            double weight = strength;
            if (material.emissive_texture.texture >= 0)
            {
                weight = 0.0;
                const Vec2& a = face.texcoord[0];
                const Vec2& b = face.texcoord[1];
                const Vec2& c = face.texcoord[2];
                constexpr float points[4][2] = {
                    {1.0f / 3.0f, 1.0f / 3.0f}, {0.6f, 0.2f}, {0.2f, 0.6f}, {0.2f, 0.2f}
                };
                for (const auto& point : points)
                {
                    const Vec2 uv = {a.x + point[0] * (b.x - a.x) + point[1] * (c.x - a.x),
                                     a.y + point[0] * (b.y - a.y) + point[1] * (c.y - a.y)};
                    weight += 0.25 * Luminance(SampleMaterial(face.material, uv).emissive);
                }
                weight = std::max(weight, 0.001 * strength);
            }
            total_mass += weight * (0.5 * twice_area);
            m_Impl->emitters.push_back({static_cast<uint32_t>(triangle), cross / twice_area, weight, total_mass});
        }
    }

    MaterialSample SceneIntegrator::SampleMaterial(uint32_t material_index, const Vec2& uv) const
    {
        const Scene& scene = *m_Impl->scene;
        const Material& material = scene.materials[
            std::min<size_t>(material_index, scene.materials.size() - 1)];
        const Vec4 base = SampleTexture(scene, material.base_color_texture, uv);
        const Vec4 emissive = SampleTexture(scene, material.emissive_texture, uv);
        float diffuse = 1.0f;
        if (material.metallic_factor > 0.0f)
            diffuse -= material.metallic_factor * SampleTexture(scene, material.metallic_texture, uv).x;
        return {
            {material.base_color.x * base.x * diffuse,
             material.base_color.y * base.y * diffuse,
             material.base_color.z * base.z * diffuse},
            {material.emissive.x * emissive.x,
             material.emissive.y * emissive.y,
             material.emissive.z * emissive.z},
            material.base_color.w * base.w
        };
    }

    bool SceneIntegrator::IsMasked(uint32_t material_index, const Vec2& uv) const
    {
        const Scene& scene = *m_Impl->scene;
        const Material& material = scene.materials[
            std::min<size_t>(material_index, scene.materials.size() - 1)];
        return material.alpha_mode == AlphaMode::Mask &&
            material.base_color.w * SampleTexture(scene, material.base_color_texture, uv).w < material.alpha_cutoff;
    }

    bool SceneIntegrator::Intersect(const Vec3& origin,
                                    const Vec3& direction,
                                    float near_distance,
                                    float far_distance,
                                    SurfaceHit* hit,
                                    bool cull_back_faces) const
    {
        return TraceIntersection(origin, direction, near_distance, far_distance, hit,
                                 cull_back_faces ? RayQuery::Surface : RayQuery::TwoSidedSurface);
    }

    bool SceneIntegrator::TraceIntersection(const Vec3& origin, const Vec3& direction,
                                            float near_distance, float far_distance, SurfaceHit* hit,
                                            RayQuery purpose, uint32_t emitter_triangle) const
    {
        const bool cull_back_faces = purpose == RayQuery::Surface || purpose == RayQuery::EmitterVisibility;
        const bool shadow_ray = purpose == RayQuery::Shadow || purpose == RayQuery::EmitterVisibility;
        const Scene& scene = *m_Impl->scene;
        float cursor = near_distance;
        for (size_t attempt = 0; attempt <= scene.triangles.size(); ++attempt)
        {
            RTCRayHit query;
            std::memset(&query, 0, sizeof(query));
            query.ray.org_x = origin.x;
            query.ray.org_y = origin.y;
            query.ray.org_z = origin.z;
            query.ray.dir_x = direction.x;
            query.ray.dir_y = direction.y;
            query.ray.dir_z = direction.z;
            query.ray.tnear = cursor;
            query.ray.tfar = far_distance;
            query.ray.mask = 0xffffffffu;
            query.ray.flags = 0;
            query.hit.geomID = RTC_INVALID_GEOMETRY_ID;
            query.hit.primID = RTC_INVALID_GEOMETRY_ID;
            RTCIntersectArguments arguments;
            rtcInitIntersectArguments(&arguments);
            rtcIntersect1(m_Impl->ray_scene, &query, &arguments);
            if (query.hit.geomID == RTC_INVALID_GEOMETRY_ID)
                return false;
            const Triangle& triangle = scene.triangles[query.hit.primID];
            const float w = 1.0f - query.hit.u - query.hit.v;
            const Vec2 uv = {
                triangle.texcoord[0].x * w + triangle.texcoord[1].x * query.hit.u +
                    triangle.texcoord[2].x * query.hit.v,
                triangle.texcoord[0].y * w + triangle.texcoord[1].y * query.hit.u +
                    triangle.texcoord[2].y * query.hit.v
            };
            Vec3 normal = Normalize(triangle.normal[0] * w +
                                    triangle.normal[1] * query.hit.u +
                                    triangle.normal[2] * query.hit.v);
            const Material& material = scene.materials[
                std::min<size_t>(triangle.material, scene.materials.size() - 1)];
            const bool back_facing = Dot(normal, direction) > 0.0f;
            // A non-casting emitter can still be the sampled light or a radiance hit.
            const bool skip_shadow = shadow_ray && !triangle.casts_shadows && query.hit.primID != emitter_triangle;
            if (skip_shadow || (cull_back_faces && back_facing && !material.double_sided) ||
                IsMasked(triangle.material, uv))
            {
                cursor = query.ray.tfar + std::max(1.0e-5f, query.ray.tfar * 1.0e-5f);
                if (cursor >= far_distance)
                    return false;
                continue;
            }
            hit->position = origin + direction * query.ray.tfar;
            hit->normal = back_facing ? -normal : normal;
            hit->texcoord = uv;
            hit->material = triangle.material;
            hit->triangle = query.hit.primID;
            hit->distance = query.ray.tfar;
            hit->back_face = back_facing;
            return true;
        }
        return false;
    }

    bool SceneIntegrator::Occluded(const Vec3& origin,
                                   const Vec3& direction,
                                   float near_distance,
                                   float far_distance,
                                   float* blocker_distance) const
    {
        SurfaceHit hit;
        if (!TraceIntersection(origin, direction, near_distance, far_distance, &hit, RayQuery::Shadow))
            return false;
        if (blocker_distance)
            *blocker_distance = hit.distance;
        return true;
    }

    bool SceneIntegrator::ClosestSurface(const Vec3& position,
                                         float maximum_distance,
                                         SurfaceHit* hit) const
    {
        if (!(maximum_distance > 0.0f) || !std::isfinite(maximum_distance))
            return false;
        RTCPointQuery point_query;
        point_query.x = position.x;
        point_query.y = position.y;
        point_query.z = position.z;
        point_query.time = 0.0f;
        point_query.radius = maximum_distance;
        RTCPointQueryContext context;
        rtcInitPointQueryContext(&context);
        ClosestSurfaceQuery query;
        query.scene = m_Impl->scene;
        query.integrator = this;
        query.query_position = position;
        rtcPointQuery(m_Impl->ray_scene, &point_query, &context,
                      ClosestSurfaceCallback, &query);
        if (!query.found)
            return false;
        *hit = query.hit;
        return true;
    }

    Vec3 SceneIntegrator::EvaluateDirect(const Vec3& position,
                                         const Vec3& normal,
                                         float epsilon,
                                         uint64_t* ray_count) const
    {
        Vec3 total;
        for (const Light& light : *m_Impl->lights)
        {
            if (light.type == LightType::Ambient)
            {
                total += light.color * light.intensity;
                continue;
            }
            Vec3 direction;
            float maximum_distance = FLT_MAX;
            float attenuation = 1.0f;
            if (light.type == LightType::Directional)
            {
                direction = Normalize(-light.direction);
            }
            else
            {
                const Vec3 to_light = light.position - position;
                const float distance = Length(to_light);
                if (distance <= epsilon || distance >= light.range || light.range <= 0.0f)
                    continue;
                direction = to_light / distance;
                maximum_distance = distance - epsilon;
                attenuation = std::max(0.0f, 1.0f - distance / light.range);
                attenuation *= attenuation;
                if (light.type == LightType::Spot)
                {
                    const float inner_cos = std::cos(0.5f * light.inner_cone - 0.00001f);
                    const float outer_cos = std::cos(0.5f * light.outer_cone);
                    attenuation *= Smoothstep(
                        outer_cos, inner_cos, Dot(-direction, Normalize(light.direction)));
                }
            }
            const float cosine = std::max(0.0f, Dot(normal, direction));
            if (cosine <= 0.0f)
                continue;
            ++(*ray_count);
            if (!Occluded(position + normal * epsilon, direction, epsilon, maximum_distance))
                total += light.color * (light.intensity * cosine * attenuation);
        }
        return total;
    }

    Vec3 SceneIntegrator::SampleCosineDirection(const Vec3& normal, IntegratorRng* rng)
    {
        const float r1 = 2.0f * PI * rng->Uniform();
        const float r2 = rng->Uniform();
        const float r2s = std::sqrt(r2);
        const Vec3 tangent = Normalize(std::abs(normal.x) > 0.5f
            ? Cross({0.0f, 1.0f, 0.0f}, normal)
            : Cross({1.0f, 0.0f, 0.0f}, normal));
        const Vec3 bitangent = Cross(normal, tangent);
        return Normalize(tangent * (std::cos(r1) * r2s) +
                         bitangent * (std::sin(r1) * r2s) +
                         normal * std::sqrt(std::max(0.0f, 1.0f - r2)));
    }

    Vec3 SceneIntegrator::SampleSphereDirection(IntegratorRng* rng)
    {
        const float y = 1.0f - 2.0f * rng->Uniform();
        const float phi = 2.0f * PI * rng->Uniform();
        const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
        return {radius * std::cos(phi), y, radius * std::sin(phi)};
    }

    Vec3 SceneIntegrator::TraceRadiance(const Vec3& origin,
                                        const Vec3& direction,
                                        uint32_t depth,
                                        float epsilon,
                                        IntegratorRng* rng,
                                        uint64_t* ray_count) const
    {
        return TracePath(origin, direction, depth, epsilon, rng, ray_count, 0.0f);
    }

    DirectionalSample SceneIntegrator::SampleEmitter(const Vec3& origin, const Vec3* receiver_normal,
                                                    float epsilon, IntegratorRng* rng,
                                                    uint64_t* ray_count) const
    {
        const auto& emitters = m_Impl->emitters;
        const double total_mass = emitters.back().cumulative_mass;
        const double selection = rng->Uniform() * total_mass;
        const auto emitter = std::upper_bound(emitters.begin(), emitters.end(), selection,
            [](double value, const MeshEmitter& candidate) { return value < candidate.cumulative_mass; });
        const Triangle& face = m_Impl->scene->triangles[emitter->triangle];
        const float root = std::sqrt(rng->Uniform());
        const float u = root * rng->Uniform();
        const Vec3 target = face.position[0] * (1.0f - root) + face.position[1] * u + face.position[2] * (root - u);
        const Vec3 delta = target - origin;
        const float distance = Length(delta);
        if (distance <= epsilon)
        {
            return {};
        }
        const Vec3 direction = delta / distance;
        const double scatter_pdf = receiver_normal
            ? std::max(0.0f, Dot(*receiver_normal, direction)) / PI
            : 1.0f / (4.0f * PI);
        const double light_pdf = EmitterPdf(*emitter, direction, distance, total_mass);
        if (scatter_pdf <= 0.0 || light_pdf <= 0.0)
        {
            return {};
        }

        // Intersect with the same sidedness and alpha tests as the continuation
        // ray. A different first hit means this emitter sample is occluded.
        SurfaceHit hit;
        ++(*ray_count);
        if (!TraceIntersection(origin, direction, epsilon, distance + std::max(epsilon, distance * 1.e-5f),
                               &hit, RayQuery::EmitterVisibility, emitter->triangle) ||
            hit.triangle != emitter->triangle)
        {
            return {};
        }
        // Power-heuristic weight times scatter_pdf / light_pdf.
        const double weight = light_pdf * scatter_pdf / (light_pdf * light_pdf + scatter_pdf * scatter_pdf);
        return {direction, SampleMaterial(hit.material, hit.texcoord).emissive * static_cast<float>(weight)};
    }

    ProbeRadianceSample SceneIntegrator::SampleProbe(const Vec3& position, uint32_t depth, float epsilon,
                                                    IntegratorRng* rng, uint64_t* ray_count, bool exclude_direct_emission) const
    {
        ProbeRadianceSample sample;
        const bool has_emitters = !m_Impl->emitters.empty();
        const float pdf = has_emitters ? 1.0f / (4.0f * PI) : 0.0f;
        sample.sphere.direction = SampleSphereDirection(rng);
        sample.sphere.radiance = TracePath(position, sample.sphere.direction, depth, epsilon, rng, ray_count,
                                           pdf, !exclude_direct_emission);
        // Both sampling strategies can connect the probe straight to a mesh light.
        // Secondary vertices still sample emitters and use their usual MIS weights.
        if (has_emitters && !exclude_direct_emission)
        {
            sample.emitter = SampleEmitter(position, nullptr, epsilon, rng, ray_count);
        }
        return sample;
    }

    Vec3 SceneIntegrator::TracePath(const Vec3& origin, const Vec3& direction, uint32_t depth,
                                    float epsilon, IntegratorRng* rng, uint64_t* ray_count,
                                    float direction_pdf, bool include_hit_emission) const
    {
        ++(*ray_count);
        SurfaceHit hit;
        if (!Intersect(origin, direction, epsilon, FLT_MAX, &hit))
            return {};
        const MaterialSample material = SampleMaterial(hit.material, hit.texcoord);
        Vec3 emission = include_hit_emission ? material.emissive : Vec3{};
        if (direction_pdf > 0.0f && Luminance(emission) > 0.0f)
        {
            const auto& emitters = m_Impl->emitters;
            const auto emitter = std::lower_bound(emitters.begin(), emitters.end(), hit.triangle,
                [](const MeshEmitter& candidate, uint32_t id) { return candidate.triangle < id; });
            if (emitter != emitters.end() && emitter->triangle == hit.triangle)
            {
                const double light_pdf = EmitterPdf(*emitter, direction, hit.distance, emitters.back().cumulative_mass);
                const double scatter_squared = static_cast<double>(direction_pdf) * direction_pdf;
                emission = emission * static_cast<float>(scatter_squared / (scatter_squared + light_pdf * light_pdf));
            }
        }

        Vec3 radiance = emission + material.base_color * EvaluateDirect(hit.position, hit.normal, epsilon, ray_count);
        if (depth > 1)
        {
            const Vec3 bounce_direction = SampleCosineDirection(hit.normal, rng);
            const Vec3 bounce_origin = hit.position + hit.normal * epsilon;
            float bounce_pdf = 0.0f;
            if (direction_pdf > 0.0f)
            {
                bounce_pdf = std::max(0.0f, Dot(hit.normal, bounce_direction)) / PI;
                const DirectionalSample light = SampleEmitter(bounce_origin, &hit.normal, epsilon, rng, ray_count);
                radiance += material.base_color * light.radiance;
            }
            radiance += material.base_color * TracePath(
                bounce_origin, bounce_direction, depth - 1, epsilon, rng, ray_count, bounce_pdf);
        }
        return radiance;
    }
}

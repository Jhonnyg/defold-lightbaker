#include "baker.h"

#include "stb_image_write.h"

#include <embree4/rtcore.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <thread>

namespace lightbaker
{
    namespace
    {
        constexpr float PI = 3.14159265358979323846f;

        struct GBufferPixel
        {
            Vec3 position;
            Vec3 normal;
            uint32_t material = 0;
            int32_t triangle = -1;
            uint16_t coverage = 0;
        };

        struct SurfaceHit
        {
            Vec3 position;
            Vec3 normal;
            uint32_t material = 0;
            uint32_t triangle = 0;
            float distance = 0.0f;
        };

        struct Rng
        {
            uint32_t state;

            explicit Rng(uint32_t seed) : state(seed ? seed : 1u) {}

            uint32_t Next()
            {
                uint32_t value = state;
                value ^= value << 13;
                value ^= value >> 17;
                value ^= value << 5;
                state = value;
                return value;
            }

            float Uniform()
            {
                return static_cast<float>(Next() & 0x00ffffffu) / static_cast<float>(0x01000000u);
            }
        };

        class RayScene
        {
        public:
            RayScene() = default;

            ~RayScene()
            {
                if (m_Scene)
                    rtcReleaseScene(m_Scene);
                if (m_Device)
                    rtcReleaseDevice(m_Device);
            }

            bool Build(const Scene& input, std::string* error)
            {
                m_Input = &input;
                m_Device = rtcNewDevice("threads=0");
                if (!m_Device)
                {
                    *error = "Embree failed to create a device";
                    return false;
                }
                m_Scene = rtcNewScene(m_Device);
                RTCGeometry geometry = rtcNewGeometry(m_Device, RTC_GEOMETRY_TYPE_TRIANGLE);
                float* vertices = static_cast<float*>(rtcSetNewGeometryBuffer(
                    geometry, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3,
                    sizeof(float) * 3, input.triangles.size() * 3));
                uint32_t* indices = static_cast<uint32_t*>(rtcSetNewGeometryBuffer(
                    geometry, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3,
                    sizeof(uint32_t) * 3, input.triangles.size()));
                if (!vertices || !indices)
                {
                    rtcReleaseGeometry(geometry);
                    *error = "Embree failed to allocate triangle buffers";
                    return false;
                }
                for (size_t triangle = 0; triangle < input.triangles.size(); ++triangle)
                {
                    for (size_t corner = 0; corner < 3; ++corner)
                    {
                        const Vec3& p = input.triangles[triangle].position[corner];
                        const size_t offset = (triangle * 3 + corner) * 3;
                        vertices[offset + 0] = p.x;
                        vertices[offset + 1] = p.y;
                        vertices[offset + 2] = p.z;
                        indices[triangle * 3 + corner] = static_cast<uint32_t>(triangle * 3 + corner);
                    }
                }
                rtcCommitGeometry(geometry);
                rtcAttachGeometry(m_Scene, geometry);
                rtcReleaseGeometry(geometry);
                rtcCommitScene(m_Scene);
                if (rtcGetDeviceError(m_Device) != RTC_ERROR_NONE)
                {
                    *error = "Embree failed while building the triangle acceleration structure";
                    return false;
                }
                return true;
            }

            bool Intersect(const Vec3& origin, const Vec3& direction, float near_distance,
                           float far_distance, SurfaceHit* hit) const
            {
                RTCRayHit query;
                std::memset(&query, 0, sizeof(query));
                query.ray.org_x = origin.x;
                query.ray.org_y = origin.y;
                query.ray.org_z = origin.z;
                query.ray.dir_x = direction.x;
                query.ray.dir_y = direction.y;
                query.ray.dir_z = direction.z;
                query.ray.tnear = near_distance;
                query.ray.tfar = far_distance;
                query.ray.mask = 0xffffffffu;
                query.ray.flags = 0;
                query.hit.geomID = RTC_INVALID_GEOMETRY_ID;
                query.hit.primID = RTC_INVALID_GEOMETRY_ID;
                RTCIntersectArguments arguments;
                rtcInitIntersectArguments(&arguments);
                rtcIntersect1(m_Scene, &query, &arguments);
                if (query.hit.geomID == RTC_INVALID_GEOMETRY_ID)
                    return false;
                const Triangle& triangle = m_Input->triangles[query.hit.primID];
                const float w = 1.0f - query.hit.u - query.hit.v;
                hit->position = origin + direction * query.ray.tfar;
                hit->normal = Normalize(triangle.normal[0] * w +
                                        triangle.normal[1] * query.hit.u +
                                        triangle.normal[2] * query.hit.v);
                if (Dot(hit->normal, direction) > 0.0f)
                    hit->normal = -hit->normal;
                hit->material = triangle.material;
                hit->triangle = query.hit.primID;
                hit->distance = query.ray.tfar;
                return true;
            }

            bool Occluded(const Vec3& origin, const Vec3& direction, float near_distance,
                          float far_distance) const
            {
                RTCRay ray;
                std::memset(&ray, 0, sizeof(ray));
                ray.org_x = origin.x;
                ray.org_y = origin.y;
                ray.org_z = origin.z;
                ray.dir_x = direction.x;
                ray.dir_y = direction.y;
                ray.dir_z = direction.z;
                ray.tnear = near_distance;
                ray.tfar = far_distance;
                ray.mask = 0xffffffffu;
                RTCOccludedArguments arguments;
                rtcInitOccludedArguments(&arguments);
                rtcOccluded1(m_Scene, &ray, &arguments);
                return ray.tfar < 0.0f;
            }

        private:
            const Scene* m_Input = nullptr;
            RTCDevice m_Device = nullptr;
            RTCScene m_Scene = nullptr;
        };

        float Edge(const Vec2& a, const Vec2& b, float px, float py)
        {
            return (px - a.x) * (b.y - a.y) - (py - a.y) * (b.x - a.x);
        }

        bool Rasterize(const Scene& scene, uint32_t width, uint32_t height,
                       std::vector<GBufferPixel>* pixels, std::string* error)
        {
            pixels->assign(static_cast<size_t>(width) * height, GBufferPixel{});
            for (size_t triangle_index = 0; triangle_index < scene.triangles.size(); ++triangle_index)
            {
                const Triangle& triangle = scene.triangles[triangle_index];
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
                    continue;
                const int min_x = std::max(0, static_cast<int>(std::floor(std::min({uv[0].x, uv[1].x, uv[2].x}))));
                const int max_x = std::min(static_cast<int>(width) - 1, static_cast<int>(std::ceil(std::max({uv[0].x, uv[1].x, uv[2].x}))));
                const int min_y = std::max(0, static_cast<int>(std::floor(std::min({uv[0].y, uv[1].y, uv[2].y}))));
                const int max_y = std::min(static_cast<int>(height) - 1, static_cast<int>(std::ceil(std::max({uv[0].y, uv[1].y, uv[2].y}))));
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
                            continue;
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
                        GBufferPixel& pixel = (*pixels)[static_cast<size_t>(y) * width + x];
                        if (strict_inside)
                            ++pixel.coverage;
                        if (pixel.triangle >= 0)
                            continue;
                        pixel.position = triangle.position[0] * w0 + triangle.position[1] * w1 + triangle.position[2] * w2;
                        pixel.normal = Normalize(triangle.normal[0] * w0 + triangle.normal[1] * w1 + triangle.normal[2] * w2);
                        pixel.material = triangle.material;
                        pixel.triangle = static_cast<int32_t>(triangle_index);
                    }
                }
            }
            size_t covered = 0;
            for (const GBufferPixel& pixel : *pixels)
                covered += pixel.triangle >= 0 ? 1 : 0;
            if (covered == 0)
            {
                *error = "UV rasterization covered no texels; validate TEXCOORD_1";
                return false;
            }
            return true;
        }

        float Smoothstep(float edge0, float edge1, float x)
        {
            if (edge0 == edge1)
                return x >= edge1 ? 1.0f : 0.0f;
            const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        Vec3 DirectLighting(const RayScene& rays, const std::vector<Light>& lights,
                            const Vec3& position, const Vec3& normal, float epsilon,
                            std::atomic<uint64_t>* ray_count)
        {
            Vec3 total;
            for (const Light& light : lights)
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
                        attenuation *= Smoothstep(outer_cos, inner_cos, Dot(-direction, Normalize(light.direction)));
                    }
                }
                const float cosine = std::max(0.0f, Dot(normal, direction));
                if (cosine <= 0.0f)
                    continue;
                ray_count->fetch_add(1, std::memory_order_relaxed);
                if (!rays.Occluded(position + normal * epsilon, direction, epsilon, maximum_distance))
                    total += light.color * (light.intensity * cosine * attenuation);
            }
            return total;
        }

        Vec3 CosineDirection(const Vec3& normal, Rng* rng)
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

        Vec3 TraceBounce(const Scene& scene, const RayScene& rays, const std::vector<Light>& lights,
                         const Vec3& origin, const Vec3& direction, uint32_t depth,
                         float epsilon, Rng* rng, std::atomic<uint64_t>* ray_count)
        {
            ray_count->fetch_add(1, std::memory_order_relaxed);
            SurfaceHit hit;
            if (!rays.Intersect(origin, direction, epsilon, FLT_MAX, &hit))
                return {};
            const Material& material = scene.materials[std::min<size_t>(hit.material, scene.materials.size() - 1)];
            Vec3 radiance = material.emissive +
                material.base_color * DirectLighting(rays, lights, hit.position, hit.normal, epsilon, ray_count);
            if (depth > 1)
            {
                const Vec3 bounce_direction = CosineDirection(hit.normal, rng);
                radiance += material.base_color * TraceBounce(
                    scene, rays, lights, hit.position + hit.normal * epsilon,
                    bounce_direction, depth - 1, epsilon, rng, ray_count);
            }
            return radiance;
        }

        void Denoise(const std::vector<GBufferPixel>& gbuffer, uint32_t width, uint32_t height,
                     uint32_t iterations, std::vector<Vec3>* colors)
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
                            continue;
                        Vec3 sum;
                        float weight_sum = 0.0f;
                        for (int oy = -1; oy <= 1; ++oy)
                        {
                            for (int ox = -1; ox <= 1; ++ox)
                            {
                                const int nx = static_cast<int>(x) + ox;
                                const int ny = static_cast<int>(y) + oy;
                                if (nx < 0 || ny < 0 || nx >= static_cast<int>(width) || ny >= static_cast<int>(height))
                                    continue;
                                const size_t sample_index = static_cast<size_t>(ny) * width + nx;
                                if (gbuffer[sample_index].triangle < 0)
                                    continue;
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
                            scratch[center_index] = sum / weight_sum;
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
                            continue;
                        Vec3 sum;
                        float count = 0.0f;
                        const int offsets[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                        for (const auto& offset : offsets)
                        {
                            const int nx = static_cast<int>(x) + offset[0];
                            const int ny = static_cast<int>(y) + offset[1];
                            if (nx < 0 || ny < 0 || nx >= static_cast<int>(width) || ny >= static_cast<int>(height))
                                continue;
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
    }

    bool Bake(const Scene& scene,
              const std::vector<Light>& lights,
              const BakeOptions& options,
              BakeResult* result,
              std::string* error)
    {
        if (options.width == 0 || options.height == 0 || options.samples == 0)
        {
            *error = "width, height, and samples must be greater than zero";
            return false;
        }
        std::vector<GBufferPixel> gbuffer;
        if (!Rasterize(scene, options.width, options.height, &gbuffer, error))
            return false;
        RayScene rays;
        if (!rays.Build(scene, error))
            return false;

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
                ++result->overlap_texels;
        }

        const float scene_extent = Length(scene.bounds_max - scene.bounds_min);
        const float epsilon = std::max(1.0e-5f, scene_extent * 1.0e-5f);
        std::atomic<uint32_t> next_row{0};
        std::atomic<uint64_t> ray_count{0};
        const uint32_t worker_count = std::max(1u, std::thread::hardware_concurrency());
        std::vector<std::thread> workers;
        workers.reserve(worker_count);
        for (uint32_t worker = 0; worker < worker_count; ++worker)
        {
            workers.emplace_back([&]() {
                for (;;)
                {
                    const uint32_t y = next_row.fetch_add(1);
                    if (y >= options.height)
                        break;
                    for (uint32_t x = 0; x < options.width; ++x)
                    {
                        const size_t index = static_cast<size_t>(y) * options.width + x;
                        const GBufferPixel& pixel = gbuffer[index];
                        if (pixel.triangle < 0)
                            continue;
                        Vec3 irradiance = DirectLighting(rays, lights, pixel.position, pixel.normal, epsilon, &ray_count);
                        if (options.bounces > 0)
                        {
                            Vec3 indirect;
                            Rng rng(options.seed ^ (x * 0x9e3779b9u) ^ (y * 0x85ebca6bu));
                            for (uint32_t sample = 0; sample < options.samples; ++sample)
                            {
                                const Vec3 direction = CosineDirection(pixel.normal, &rng);
                                indirect += TraceBounce(scene, rays, lights,
                                    pixel.position + pixel.normal * epsilon, direction,
                                    options.bounces, epsilon, &rng, &ray_count);
                            }
                            irradiance += indirect / static_cast<float>(options.samples);
                        }
                        const float luminance = Luminance(irradiance);
                        if (options.firefly_clamp > 0.0f && luminance > options.firefly_clamp)
                            irradiance = irradiance * (options.firefly_clamp / luminance);
                        result->irradiance[index] = Clamp(irradiance, 0.0f, FLT_MAX);
                    }
                }
            });
        }
        for (std::thread& worker : workers)
            worker.join();
        result->traced_rays = ray_count.load();
        Denoise(gbuffer, options.width, options.height, options.denoise_iterations, &result->irradiance);
        Dilate(options.width, options.height, options.padding, &result->valid, &result->irradiance);
        return true;
    }

    bool WriteHdr(const std::string& path, const BakeResult& result, std::string* error)
    {
        std::vector<float> pixels(result.irradiance.size() * 3);
        for (size_t index = 0; index < result.irradiance.size(); ++index)
        {
            pixels[index * 3 + 0] = result.irradiance[index].x;
            pixels[index * 3 + 1] = result.irradiance[index].y;
            pixels[index * 3 + 2] = result.irradiance[index].z;
        }
        if (!stbi_write_hdr(path.c_str(), static_cast<int>(result.width), static_cast<int>(result.height), 3, pixels.data()))
        {
            *error = "failed to write HDR atlas: " + path;
            return false;
        }
        return true;
    }

    bool WritePreviewPng(const std::string& path, const BakeResult& result, std::string* error)
    {
        std::vector<uint8_t> pixels(result.irradiance.size() * 4);
        for (size_t index = 0; index < result.irradiance.size(); ++index)
        {
            Vec3 color = result.irradiance[index];
            color = {color.x / (1.0f + color.x), color.y / (1.0f + color.y), color.z / (1.0f + color.z)};
            color = {
                std::pow(std::max(0.0f, color.x), 1.0f / 2.2f),
                std::pow(std::max(0.0f, color.y), 1.0f / 2.2f),
                std::pow(std::max(0.0f, color.z), 1.0f / 2.2f)
            };
            pixels[index * 4 + 0] = static_cast<uint8_t>(std::clamp(color.x * 255.0f, 0.0f, 255.0f));
            pixels[index * 4 + 1] = static_cast<uint8_t>(std::clamp(color.y * 255.0f, 0.0f, 255.0f));
            pixels[index * 4 + 2] = static_cast<uint8_t>(std::clamp(color.z * 255.0f, 0.0f, 255.0f));
            pixels[index * 4 + 3] = 255;
        }
        if (!stbi_write_png(path.c_str(), static_cast<int>(result.width), static_cast<int>(result.height), 4,
                            pixels.data(), static_cast<int>(result.width * 4)))
        {
            *error = "failed to write preview PNG: " + path;
            return false;
        }
        return true;
    }
}

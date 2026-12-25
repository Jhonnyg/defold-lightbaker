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

#ifndef LIGHTBAKER_SCENE_H
#define LIGHTBAKER_SCENE_H

#include "bake_text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lightbaker
{
    struct Vec2
    {
        float x = 0.0f;
        float y = 0.0f;
    };

    struct Vec3
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    struct Vec4
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 0.0f;
    };

    inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    inline Vec3 operator-(const Vec3& v) { return {-v.x, -v.y, -v.z}; }
    inline Vec3 operator*(const Vec3& a, const Vec3& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
    inline Vec3 operator*(const Vec3& v, float s) { return {v.x * s, v.y * s, v.z * s}; }
    inline Vec3 operator*(float s, const Vec3& v) { return v * s; }
    inline Vec3 operator/(const Vec3& v, float s) { return v * (1.0f / s); }
    inline Vec3& operator+=(Vec3& a, const Vec3& b) { a = a + b; return a; }
    inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline Vec3 Cross(const Vec3& a, const Vec3& b)
    {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
    inline float Length(const Vec3& v) { return std::sqrt(Dot(v, v)); }
    // The fallback for a degenerate direction is world up.
    inline Vec3 Normalize(const Vec3& v)
    {
        const float length = Length(v);
        return length > 1.0e-20f ? v / length : Vec3{0.0f, 1.0f, 0.0f};
    }
    inline Vec3 Clamp(const Vec3& v, float low, float high)
    {
        return {
            std::clamp(v.x, low, high),
            std::clamp(v.y, low, high),
            std::clamp(v.z, low, high)
        };
    }
    // Relative luminance of linear RGB.
    inline float Luminance(const Vec3& v) { return 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z; }

    struct Mat4
    {
        float m[16] = {
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1
        };
    };

    // Compose column-major transforms. The right-hand transform applies first.
    Mat4 Multiply(const Mat4& a, const Mat4& b);

    // Transform a position, including translation.
    Vec3 TransformPoint(const Mat4& matrix, const Vec3& point);

    // Apply the normal transform without translation.
    Vec3 TransformNormal(const Mat4& matrix, const Vec3& normal);

    enum class TextureWrap
    {
        Repeat,
        ClampToEdge,
        MirroredRepeat
    };

    struct Texture
    {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t channels = 4;
        bool srgb = true;
        std::vector<uint8_t> pixels;
    };

    struct TextureBinding
    {
        int32_t texture = -1;
        bool nearest = false;
        TextureWrap wrap_u = TextureWrap::Repeat;
        TextureWrap wrap_v = TextureWrap::Repeat;
        float transform[6] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    };

    enum class AlphaMode
    {
        Opaque,
        Mask
    };

    struct Material
    {
        Vec4 base_color = {1.0f, 1.0f, 1.0f, 1.0f};
        Vec3 emissive = {0.0f, 0.0f, 0.0f};
        TextureBinding base_color_texture;
        TextureBinding emissive_texture;
        TextureBinding metallic_texture;
        uint64_t slot_hash = 0;
        float metallic_factor = 0.0f;
        float minimum_roughness = 0.0f;
        AlphaMode alpha_mode = AlphaMode::Opaque;
        float alpha_cutoff = 0.5f;
        bool double_sided = false;
    };

    struct Triangle
    {
        Vec3 position[3];
        Vec3 normal[3];
        Vec2 texcoord[3];
        Vec2 lightmap_uv[3];
        uint32_t material = 0;
        bool receives_lightmap = true;
        bool casts_shadows = true;
    };

    struct Scene
    {
        std::vector<Triangle> triangles;
        std::vector<Material> materials;
        std::vector<Texture> textures;
        Vec3 bounds_min = {0.0f, 0.0f, 0.0f};
        Vec3 bounds_max = {0.0f, 0.0f, 0.0f};
    };

    enum class LightType
    {
        Ambient,
        Directional,
        Point,
        Spot
    };

    struct Light
    {
        LightType type = LightType::Ambient;
        Vec3 position = {0.0f, 0.0f, 0.0f};
        Vec3 direction = {0.0f, 0.0f, -1.0f};
        Vec3 color = {1.0f, 1.0f, 1.0f};
        float intensity = 1.0f;
        float range = 10.0f;
        float inner_cone = 0.0f;
        float outer_cone = 0.78539816339f;
    };

    struct BakeOptions
    {
        uint32_t width = 512;
        uint32_t height = 512;
        uint32_t samples = 16;
        uint32_t bounces = 1;
        uint32_t padding = 4;
        uint32_t denoise_iterations = 2;
        float firefly_clamp = 32.0f;
        float indirect_intensity = 1.0f;
        float indirect_saturation = 1.0f;
        uint32_t seed = 1;
    };

    struct BakeResult
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<Vec3> irradiance;
        std::vector<uint8_t> valid;
        uint32_t covered_texels = 0;
        uint32_t overlap_texels = 0;
        uint64_t traced_rays = 0;
        const char* denoiser = "disabled";
    };

    // Host representation shared by the probe baker, protobuf writer, and
    // deterministic diagnostic outputs.
    struct ProbeBakeOptions
    {
        Vec3 bounds_min = {-1.0f, 0.25f, -1.0f};
        Vec3 bounds_max = {1.0f, 2.0f, 1.0f};
        uint32_t count_x = 4;
        uint32_t count_y = 4;
        uint32_t count_z = 4;
        float cell_spacing = 0.0f;
        float boundary_margin = 0.0f;
        float minimum_clearance = 0.0f;
        uint32_t classification_rays = 64;
        float backface_threshold = 0.75f;
        bool relocate_obstructed = true;
        float max_relocation_distance = 0.0f;
        uint32_t relocation_attempts = 64;
        uint32_t repair_iterations = 4;
        uint32_t filter_iterations = 1;
        float filter_strength = 0.35f;
        float variance_warning_threshold = 0.25f;
        uint32_t sh_order = 1;
        uint32_t visibility_resolution = 0;
        uint32_t sun_shadow_resolution = 0;
        Vec3 sun_bounds_min;
        Vec3 sun_bounds_max;
        bool exclude_direct_emission = false;
        uint32_t samples = 64;
        uint32_t bounces = 2;
        uint32_t seed = 1;
        float firefly_clamp = 32.0f;
        float indirect_intensity = 1.0f;
        float indirect_saturation = 1.0f;
        uint32_t preview_scale = 16;
    };

    enum class ProbeValidity
    {
        Unknown,
        Valid,
        InsideGeometry,
        TooCloseToGeometry,
        NoValidRelocation,
        Relocated,
        Repaired
    };

    struct ProbeSample
    {
        Vec3 grid_position;
        Vec3 relocation_offset;
        Vec3 preview_irradiance;

        // Internal storage always reserves the L2 maximum. Active coefficients
        // are color-major with a fixed nine-float channel stride.
        std::array<float, 27> irradiance_sh = {};
        std::vector<uint8_t> visibility_depth;
        ProbeValidity validity = ProbeValidity::Unknown;
        ProbeValidity initial_validity = ProbeValidity::Unknown;
        float nearest_distance = 0.0f;
        float backface_fraction = 0.0f;
        float sample_variance = 0.0f;
    };

    struct SunShadowMap
    {
        Vec4 projection[3];
        Vec3 radiance;
        std::vector<uint8_t> depth;
    };

    struct ProbeBakeResult
    {
        ProbeBakeOptions options;
        std::vector<ProbeSample> probes;
        SunShadowMap sun_shadow;
        uint64_t traced_rays = 0;
        uint32_t valid_probes = 0;
        uint32_t relocated_probes = 0;
        uint32_t inside_probes = 0;
        uint32_t too_close_probes = 0;
        uint32_t unrelocatable_probes = 0;
        uint32_t failed_relocation_probes = 0;
        uint32_t repaired_probes = 0;
        uint32_t high_variance_probes = 0;
        float mean_sample_variance = 0.0f;
        float max_sample_variance = 0.0f;
        uint64_t filter_visibility_rays = 0;
    };
}

#endif

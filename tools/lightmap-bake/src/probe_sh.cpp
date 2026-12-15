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

#include "probe_sh.h"

#include <cmath>

namespace lightbaker
{
    namespace
    {
        constexpr float Y00 = 0.28209479177387814f;
        constexpr float Y1 = 0.48860251190291992f;
        constexpr float Y2_XY_YZ_XZ = 1.0925484305920792f;
        constexpr float Y2_ZZ = 0.31539156525252005f;
        constexpr float Y2_XX_YY = 0.5462742152960396f;
        constexpr float SQRT_FOUR_PI = 3.54490770181103205f;

        std::array<float, 9> Basis(const Vec3& direction)
        {
            const Vec3 normalized = Normalize(direction);
            return {
                Y00,
                Y1 * normalized.x,
                Y1 * normalized.y,
                Y1 * normalized.z,
                Y2_XY_YZ_XZ * normalized.x * normalized.y,
                Y2_XY_YZ_XZ * normalized.y * normalized.z,
                Y2_ZZ * (3.0f * normalized.z * normalized.z - 1.0f),
                Y2_XY_YZ_XZ * normalized.x * normalized.z,
                Y2_XX_YY * (normalized.x * normalized.x -
                            normalized.y * normalized.y)
            };
        }

        float Channel(const Vec3& value, uint32_t channel)
        {
            return channel == 0 ? value.x : (channel == 1 ? value.y : value.z);
        }

        bool Near(float actual, float expected, float tolerance)
        {
            return std::abs(actual - expected) <= tolerance;
        }
    }

    uint32_t ProbeSHCoefficientCount(uint32_t sh_order)
    {
        return sh_order == 2 ? 9u : 4u;
    }

    void AccumulateProbeRadiance(const Vec3& direction,
                                 const Vec3& radiance,
                                 float sample_weight,
                                 uint32_t sh_order,
                                 ProbeSHCoefficients* coefficients)
    {
        const std::array<float, 9> basis = Basis(direction);
        const uint32_t coefficient_count = ProbeSHCoefficientCount(sh_order);
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            for (uint32_t coefficient = 0;
                 coefficient < coefficient_count; ++coefficient)
            {
                (*coefficients)[channel * PROBE_SH_MAX_COEFFICIENTS_PER_CHANNEL +
                                coefficient] +=
                    Channel(radiance, channel) * basis[coefficient] * sample_weight;
            }
        }
    }

    void ConvolveProbeRadianceToIrradiance(
        uint32_t sh_order, ProbeSHCoefficients* coefficients)
    {
        // Defold's diffuse materials multiply lighting directly by albedo,
        // without a separate Lambert 1/pi term. Store irradiance/pi so probe
        // receivers use the same normalized cosine convention as lightmaps.
        // These are the physical clamped-cosine band factors divided by pi.
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            const uint32_t offset = channel * PROBE_SH_MAX_COEFFICIENTS_PER_CHANNEL;
            for (uint32_t coefficient = 1; coefficient < 4; ++coefficient)
                (*coefficients)[offset + coefficient] *= 2.0f / 3.0f;
            if (sh_order == 2)
            {
                for (uint32_t coefficient = 4; coefficient < 9; ++coefficient)
                    (*coefficients)[offset + coefficient] *= 1.0f / 4.0f;
            }
        }
    }

    Vec3 EvaluateProbeIrradiance(const ProbeSHCoefficients& coefficients,
                                 uint32_t sh_order,
                                 const Vec3& world_normal)
    {
        const std::array<float, 9> basis = Basis(world_normal);
        const uint32_t coefficient_count = ProbeSHCoefficientCount(sh_order);
        Vec3 result;
        for (uint32_t coefficient = 0;
             coefficient < coefficient_count; ++coefficient)
        {
            result.x += coefficients[coefficient] * basis[coefficient];
            result.y += coefficients[9 + coefficient] * basis[coefficient];
            result.z += coefficients[18 + coefficient] * basis[coefficient];
        }
        return result;
    }

    Vec3 ProbeAmbientIrradiance(const ProbeSHCoefficients& coefficients)
    {
        return {
            coefficients[0] * Y00,
            coefficients[9] * Y00,
            coefficients[18] * Y00
        };
    }

    bool ProbeSphericalHarmonicsSelfTest(Error* error)
    {
        ProbeSHCoefficients constant = {};
        const Vec3 constant_radiance = {1.0f, 0.5f, 2.0f};
        constant[0] = constant_radiance.x * SQRT_FOUR_PI;
        constant[9] = constant_radiance.y * SQRT_FOUR_PI;
        constant[18] = constant_radiance.z * SQRT_FOUR_PI;
        ConvolveProbeRadianceToIrradiance(2, &constant);
        const Vec3 axes[3] = {{1.0f, 0.0f, 0.0f},
                              {0.0f, 1.0f, 0.0f},
                              {0.0f, 0.0f, 1.0f}};
        for (const Vec3& axis : axes)
        {
            const Vec3 value = EvaluateProbeIrradiance(constant, 2, axis);
            if (!Near(value.x, 1.0f, 1.0e-4f) ||
                !Near(value.y, 0.5f, 1.0e-4f) ||
                !Near(value.z, 2.0f, 2.0e-4f))
            {
                SetError(error, "normalized L1/L2 SH constant-radiance reference evaluation failed");
                return false;
            }
        }

        ProbeSHCoefficients directional = {};
        directional[0] = 1.0f / Y00;
        directional[1] = 0.25f / Y1;
        const float positive_x = EvaluateProbeIrradiance(
            directional, 1, {1.0f, 0.0f, 0.0f}).x;
        const float negative_x = EvaluateProbeIrradiance(
            directional, 1, {-1.0f, 0.0f, 0.0f}).x;
        const float positive_y = EvaluateProbeIrradiance(
            directional, 1, {0.0f, 1.0f, 0.0f}).x;
        if (!Near(positive_x, 1.25f, 1.0e-5f) ||
            !Near(negative_x, 0.75f, 1.0e-5f) ||
            !Near(positive_y, 1.0f, 1.0e-5f))
        {
            SetError(error, "L1 SH world-axis coefficient convention failed");
            return false;
        }

        ProbeSHCoefficients quadratic = {};
        quadratic[6] = 1.0f / Y2_ZZ;
        const float positive_z = EvaluateProbeIrradiance(
            quadratic, 2, {0.0f, 0.0f, 1.0f}).x;
        const float equator = EvaluateProbeIrradiance(
            quadratic, 2, {1.0f, 0.0f, 0.0f}).x;
        if (!Near(positive_z, 2.0f, 1.0e-5f) ||
            !Near(equator, -1.0f, 1.0e-5f))
        {
            SetError(error, "L2 SH world-axis coefficient convention failed");
            return false;
        }
        return true;
    }
}

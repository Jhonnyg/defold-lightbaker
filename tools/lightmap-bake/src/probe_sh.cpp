#include "probe_sh.h"

#include <cmath>

namespace lightbaker
{
    namespace
    {
        constexpr float PI = 3.14159265358979323846f;
        constexpr float Y00 = 0.28209479177387814f;
        constexpr float Y1 = 0.48860251190291992f;
        constexpr float SQRT_FOUR_PI = 3.54490770181103205f;

        std::array<float, 4> Basis(const Vec3& direction)
        {
            const Vec3 normalized = Normalize(direction);
            return {Y00, Y1 * normalized.x, Y1 * normalized.y, Y1 * normalized.z};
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

    void AccumulateProbeRadianceL1(const Vec3& direction,
                                   const Vec3& radiance,
                                   float sample_weight,
                                   std::array<float, 12>* coefficients)
    {
        const std::array<float, 4> basis = Basis(direction);
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            for (uint32_t coefficient = 0; coefficient < 4; ++coefficient)
            {
                (*coefficients)[channel * 4 + coefficient] +=
                    Channel(radiance, channel) * basis[coefficient] * sample_weight;
            }
        }
    }

    void ConvolveProbeRadianceToIrradianceL1(
        std::array<float, 12>* coefficients)
    {
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            (*coefficients)[channel * 4] *= PI;
            for (uint32_t coefficient = 1; coefficient < 4; ++coefficient)
                (*coefficients)[channel * 4 + coefficient] *= 2.0f * PI / 3.0f;
        }
    }

    Vec3 EvaluateProbeIrradianceL1(const std::array<float, 12>& coefficients,
                                   const Vec3& world_normal)
    {
        const std::array<float, 4> basis = Basis(world_normal);
        Vec3 result;
        for (uint32_t coefficient = 0; coefficient < 4; ++coefficient)
        {
            result.x += coefficients[coefficient] * basis[coefficient];
            result.y += coefficients[4 + coefficient] * basis[coefficient];
            result.z += coefficients[8 + coefficient] * basis[coefficient];
        }
        return result;
    }

    Vec3 ProbeAmbientIrradianceL1(const std::array<float, 12>& coefficients)
    {
        return {
            coefficients[0] * Y00,
            coefficients[4] * Y00,
            coefficients[8] * Y00
        };
    }

    bool ProbeSphericalHarmonicsSelfTest(std::string* error)
    {
        std::array<float, 12> constant = {};
        const Vec3 constant_radiance = {1.0f, 0.5f, 2.0f};
        constant[0] = constant_radiance.x * SQRT_FOUR_PI;
        constant[4] = constant_radiance.y * SQRT_FOUR_PI;
        constant[8] = constant_radiance.z * SQRT_FOUR_PI;
        ConvolveProbeRadianceToIrradianceL1(&constant);
        const Vec3 axes[3] = {{1.0f, 0.0f, 0.0f},
                              {0.0f, 1.0f, 0.0f},
                              {0.0f, 0.0f, 1.0f}};
        for (const Vec3& axis : axes)
        {
            const Vec3 value = EvaluateProbeIrradianceL1(constant, axis);
            if (!Near(value.x, PI, 1.0e-4f) ||
                !Near(value.y, 0.5f * PI, 1.0e-4f) ||
                !Near(value.z, 2.0f * PI, 2.0e-4f))
            {
                *error = "L1 SH constant-radiance reference evaluation failed";
                return false;
            }
        }

        std::array<float, 12> directional = {};
        directional[0] = 1.0f / Y00;
        directional[1] = 0.25f / Y1;
        const float positive_x = EvaluateProbeIrradianceL1(
            directional, {1.0f, 0.0f, 0.0f}).x;
        const float negative_x = EvaluateProbeIrradianceL1(
            directional, {-1.0f, 0.0f, 0.0f}).x;
        const float positive_y = EvaluateProbeIrradianceL1(
            directional, {0.0f, 1.0f, 0.0f}).x;
        if (!Near(positive_x, 1.25f, 1.0e-5f) ||
            !Near(negative_x, 0.75f, 1.0e-5f) ||
            !Near(positive_y, 1.0f, 1.0e-5f))
        {
            *error = "L1 SH world-axis coefficient convention failed";
            return false;
        }
        return true;
    }
}

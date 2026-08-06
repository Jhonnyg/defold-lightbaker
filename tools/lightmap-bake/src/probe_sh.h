#ifndef LIGHTBAKER_PROBE_SH_H
#define LIGHTBAKER_PROBE_SH_H

#include "scene.h"

#include <array>
#include <string>

namespace lightbaker
{
    constexpr uint32_t PROBE_SH_MAX_COEFFICIENTS_PER_CHANNEL = 9;
    constexpr uint32_t PROBE_SH_MAX_COEFFICIENTS = 27;
    using ProbeSHCoefficients = std::array<float, PROBE_SH_MAX_COEFFICIENTS>;

    uint32_t ProbeSHCoefficientCount(uint32_t sh_order);

    // Projects one uniformly sampled incoming-radiance direction into the
    // documented real L1/L2 basis. sample_weight is normally 4*pi/sample_count.
    void AccumulateProbeRadiance(const Vec3& direction,
                                 const Vec3& radiance,
                                 float sample_weight,
                                 uint32_t sh_order,
                                 ProbeSHCoefficients* coefficients);

    // Applies the normalized clamped-cosine convolution used by Defold's
    // direct albedo multiplication: 1 for L0, 2/3 for L1, and 1/4 for L2.
    void ConvolveProbeRadianceToIrradiance(
        uint32_t sh_order, ProbeSHCoefficients* coefficients);

    Vec3 EvaluateProbeIrradiance(const ProbeSHCoefficients& coefficients,
                                 uint32_t sh_order,
                                 const Vec3& world_normal);
    Vec3 ProbeAmbientIrradiance(const ProbeSHCoefficients& coefficients);

    bool ProbeSphericalHarmonicsSelfTest(std::string* error);
}

#endif

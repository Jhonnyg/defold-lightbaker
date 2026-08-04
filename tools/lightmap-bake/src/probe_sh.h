#ifndef LIGHTBAKER_PROBE_SH_H
#define LIGHTBAKER_PROBE_SH_H

#include "scene.h"

#include <array>
#include <string>

namespace lightbaker
{
    // Projects one uniformly sampled incoming-radiance direction into the
    // documented real L1 basis. sample_weight is normally 4*pi/sample_count.
    void AccumulateProbeRadianceL1(const Vec3& direction,
                                   const Vec3& radiance,
                                   float sample_weight,
                                   std::array<float, 12>* coefficients);

    // Applies the clamped-cosine convolution: pi for L0 and 2*pi/3 for L1.
    void ConvolveProbeRadianceToIrradianceL1(
        std::array<float, 12>* coefficients);

    Vec3 EvaluateProbeIrradianceL1(const std::array<float, 12>& coefficients,
                                   const Vec3& world_normal);
    Vec3 ProbeAmbientIrradianceL1(const std::array<float, 12>& coefficients);

    bool ProbeSphericalHarmonicsSelfTest(std::string* error);
}

#endif

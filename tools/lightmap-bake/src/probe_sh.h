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

#ifndef LIGHTBAKER_PROBE_SH_H
#define LIGHTBAKER_PROBE_SH_H

#include "scene.h"

#include <array>

namespace lightbaker
{
    constexpr uint32_t PROBE_SH_MAX_COEFFICIENTS_PER_CHANNEL = 9;
    constexpr uint32_t PROBE_SH_MAX_COEFFICIENTS = 27;
    using ProbeSHCoefficients = std::array<float, PROBE_SH_MAX_COEFFICIENTS>;

    // Return the number of active coefficients per color channel, four for L1 or nine for L2.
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

    // Evaluate the convolved RGB coefficients along the surface normal.
    Vec3 EvaluateProbeIrradiance(const ProbeSHCoefficients& coefficients,
                                 uint32_t sh_order,
                                 const Vec3& world_normal);

    // Extract the direction-independent irradiance from the constant SH term.
    Vec3 ProbeAmbientIrradiance(const ProbeSHCoefficients& coefficients);

    // Check projection and convolution using known lighting distributions.
    bool ProbeSphericalHarmonicsSelfTest(Error* error);
}

#endif

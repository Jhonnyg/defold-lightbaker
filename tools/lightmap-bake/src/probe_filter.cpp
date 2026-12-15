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

#include "probe_filter.h"

#include "probe_sh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace lightbaker
{
    namespace
    {
        bool Usable(ProbeValidity validity)
        {
            return validity == ProbeValidity::Valid ||
                   validity == ProbeValidity::Relocated ||
                   validity == ProbeValidity::Repaired;
        }

        uint32_t Index(uint32_t x, uint32_t y, uint32_t z,
                       const ProbeBakeOptions& options)
        {
            return (z * options.count_y + y) * options.count_x + x;
        }

        Vec3 SamplePosition(const ProbeSample& probe)
        {
            return probe.grid_position + probe.relocation_offset;
        }

        bool SegmentVisible(const SceneIntegrator& integrator,
                            const Vec3& from,
                            const Vec3& to,
                            float epsilon,
                            uint64_t* ray_count)
        {
            const Vec3 delta = to - from;
            const float distance = Length(delta);
            if (distance <= epsilon * 2.0f)
                return true;
            ++*ray_count;
            return !integrator.Occluded(
                from, delta / distance, epsilon, distance - epsilon);
        }

        void Average(const std::vector<const ProbeSample*>& neighbors,
                     ProbeSHCoefficients* coefficients,
                     float* variance)
        {
            coefficients->fill(0.0f);
            if (variance)
                *variance = 0.0f;
            for (const ProbeSample* neighbor : neighbors)
            {
                for (uint32_t coefficient = 0;
                     coefficient < PROBE_SH_MAX_COEFFICIENTS; ++coefficient)
                    (*coefficients)[coefficient] += neighbor->irradiance_sh[coefficient];
                if (variance)
                    *variance += neighbor->sample_variance;
            }
            const float inverse = 1.0f / static_cast<float>(neighbors.size());
            for (float& coefficient : *coefficients)
                coefficient *= inverse;
            if (variance)
                *variance *= inverse;
        }

        void Repair(const SceneIntegrator& integrator,
                    const ProbeBakeOptions& options,
                    ProbeBakeResult* result)
        {
            const float epsilon = std::max(1.0e-6f, options.minimum_clearance * 1.0e-3f);
            for (uint32_t iteration = 0; iteration < options.repair_iterations; ++iteration)
            {
                const std::vector<ProbeSample> source = result->probes;
                uint32_t repaired_this_iteration = 0;
                for (uint32_t z = 0; z < options.count_z; ++z)
                {
                    for (uint32_t y = 0; y < options.count_y; ++y)
                    {
                        for (uint32_t x = 0; x < options.count_x; ++x)
                        {
                            const uint32_t index = Index(x, y, z, options);
                            if (Usable(source[index].validity))
                                continue;
                            std::vector<const ProbeSample*> visible;
                            std::vector<const ProbeSample*> fallback;
                            for (int dz = -1; dz <= 1; ++dz)
                            {
                                for (int dy = -1; dy <= 1; ++dy)
                                {
                                    for (int dx = -1; dx <= 1; ++dx)
                                    {
                                        if (dx == 0 && dy == 0 && dz == 0)
                                            continue;
                                        const int nx = static_cast<int>(x) + dx;
                                        const int ny = static_cast<int>(y) + dy;
                                        const int nz = static_cast<int>(z) + dz;
                                        if (nx < 0 || ny < 0 || nz < 0 ||
                                            nx >= static_cast<int>(options.count_x) ||
                                            ny >= static_cast<int>(options.count_y) ||
                                            nz >= static_cast<int>(options.count_z))
                                        {
                                            continue;
                                        }
                                        const ProbeSample& neighbor = source[Index(
                                            static_cast<uint32_t>(nx),
                                            static_cast<uint32_t>(ny),
                                            static_cast<uint32_t>(nz), options)];
                                        if (!Usable(neighbor.validity))
                                            continue;
                                        fallback.push_back(&neighbor);
                                        if (SegmentVisible(integrator,
                                                source[index].grid_position,
                                                SamplePosition(neighbor), epsilon,
                                                &result->filter_visibility_rays))
                                        {
                                            visible.push_back(&neighbor);
                                        }
                                    }
                                }
                            }
                            const std::vector<const ProbeSample*>& neighbors =
                                visible.empty() ? fallback : visible;
                            if (neighbors.empty())
                                continue;
                            ProbeSample& destination = result->probes[index];
                            Average(neighbors, &destination.irradiance_sh,
                                    &destination.sample_variance);
                            destination.preview_irradiance = ProbeAmbientIrradiance(
                                destination.irradiance_sh);
                            destination.validity = ProbeValidity::Repaired;
                            ++repaired_this_iteration;
                        }
                    }
                }
                if (repaired_this_iteration == 0)
                    break;
            }
        }

        void Filter(const SceneIntegrator& integrator,
                    const ProbeBakeOptions& options,
                    ProbeBakeResult* result)
        {
            const int offsets[6][3] = {
                {-1, 0, 0}, {1, 0, 0}, {0, -1, 0},
                {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
            const float epsilon = std::max(1.0e-6f, options.minimum_clearance * 1.0e-3f);
            for (uint32_t iteration = 0; iteration < options.filter_iterations; ++iteration)
            {
                const std::vector<ProbeSample> source = result->probes;
                for (uint32_t z = 0; z < options.count_z; ++z)
                {
                    for (uint32_t y = 0; y < options.count_y; ++y)
                    {
                        for (uint32_t x = 0; x < options.count_x; ++x)
                        {
                            const uint32_t index = Index(x, y, z, options);
                            if (!Usable(source[index].validity))
                                continue;
                            std::vector<const ProbeSample*> neighbors;
                            for (const auto& offset : offsets)
                            {
                                const int nx = static_cast<int>(x) + offset[0];
                                const int ny = static_cast<int>(y) + offset[1];
                                const int nz = static_cast<int>(z) + offset[2];
                                if (nx < 0 || ny < 0 || nz < 0 ||
                                    nx >= static_cast<int>(options.count_x) ||
                                    ny >= static_cast<int>(options.count_y) ||
                                    nz >= static_cast<int>(options.count_z))
                                {
                                    continue;
                                }
                                const ProbeSample& neighbor = source[Index(
                                    static_cast<uint32_t>(nx),
                                    static_cast<uint32_t>(ny),
                                    static_cast<uint32_t>(nz), options)];
                                if (!Usable(neighbor.validity) ||
                                    !SegmentVisible(integrator,
                                        SamplePosition(source[index]),
                                        SamplePosition(neighbor), epsilon,
                                        &result->filter_visibility_rays))
                                {
                                    continue;
                                }
                                neighbors.push_back(&neighbor);
                            }
                            if (neighbors.empty())
                                continue;
                            ProbeSHCoefficients average = {};
                            Average(neighbors, &average, nullptr);
                            ProbeSample& destination = result->probes[index];
                            for (uint32_t coefficient = 0;
                                 coefficient < PROBE_SH_MAX_COEFFICIENTS; ++coefficient)
                            {
                                destination.irradiance_sh[coefficient] =
                                    source[index].irradiance_sh[coefficient] *
                                        (1.0f - options.filter_strength) +
                                    average[coefficient] * options.filter_strength;
                            }
                            // Keep Monte Carlo variance untouched so the
                            // diagnostic remains a sampling-quality signal.
                            destination.preview_irradiance = ProbeAmbientIrradiance(
                                destination.irradiance_sh);
                        }
                    }
                }
            }
        }
    }

    bool RepairAndFilterProbeGrid(const SceneIntegrator& integrator,
                                  const ProbeBakeOptions& options,
                                  ProbeBakeResult* result,
                                  Error* error)
    {
        if (result->probes.size() != static_cast<size_t>(options.count_x) *
                options.count_y * options.count_z)
        {
            SetError(error, "probe filter topology is inconsistent");
            return false;
        }
        result->filter_visibility_rays = 0;
        Repair(integrator, options, result);
        Filter(integrator, options, result);

        result->repaired_probes = 0;
        result->unrelocatable_probes = 0;
        result->high_variance_probes = 0;
        result->mean_sample_variance = 0.0f;
        result->max_sample_variance = 0.0f;
        uint32_t usable_count = 0;
        for (const ProbeSample& probe : result->probes)
        {
            if (probe.validity == ProbeValidity::Repaired)
                ++result->repaired_probes;
            else if (!Usable(probe.validity))
                ++result->unrelocatable_probes;
            if (!Usable(probe.validity))
                continue;
            ++usable_count;
            result->mean_sample_variance += probe.sample_variance;
            result->max_sample_variance = std::max(
                result->max_sample_variance, probe.sample_variance);
            if (probe.sample_variance > options.variance_warning_threshold)
                ++result->high_variance_probes;
        }
        if (usable_count > 0)
            result->mean_sample_variance /= static_cast<float>(usable_count);
        return true;
    }
}

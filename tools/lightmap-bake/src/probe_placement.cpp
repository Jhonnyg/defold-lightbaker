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

#include "probe_placement.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>

namespace lightbaker
{
    namespace
    {
        constexpr uint64_t MAX_PROBES = 1000000u;
        constexpr float GOLDEN_ANGLE = 2.39996322972865332f;

        bool Finite(float value)
        {
            return std::isfinite(value);
        }

        float AxisCoordinate(float minimum, float maximum,
                             uint32_t cell, uint32_t count)
        {
            if (count == 1)
                return 0.5f * (minimum + maximum);
            const float fraction = static_cast<float>(cell) /
                static_cast<float>(count - 1);
            return minimum + (maximum - minimum) * fraction;
        }

        uint32_t CountForSpacing(float extent, float spacing)
        {
            const double count = std::ceil(
                static_cast<double>(extent) / static_cast<double>(spacing)) + 1.0;
            return count > static_cast<double>(MAX_PROBES)
                ? static_cast<uint32_t>(MAX_PROBES + 1u)
                : static_cast<uint32_t>(count);
        }

        float ResolvedCellSize(const ProbeBakeOptions& options)
        {
            const Vec3 inner_min = options.bounds_min + Vec3{
                options.boundary_margin, options.boundary_margin, options.boundary_margin};
            const Vec3 inner_max = options.bounds_max - Vec3{
                options.boundary_margin, options.boundary_margin, options.boundary_margin};
            const Vec3 extent = inner_max - inner_min;
            float cell_size = std::numeric_limits<float>::max();
            if (options.count_x > 1)
                cell_size = std::min(cell_size, extent.x / static_cast<float>(options.count_x - 1));
            if (options.count_y > 1)
                cell_size = std::min(cell_size, extent.y / static_cast<float>(options.count_y - 1));
            if (options.count_z > 1)
                cell_size = std::min(cell_size, extent.z / static_cast<float>(options.count_z - 1));
            if (cell_size == std::numeric_limits<float>::max())
                cell_size = std::min(extent.x, std::min(extent.y, extent.z));
            return cell_size;
        }

        bool InsideBounds(const Vec3& point, const ProbeBakeOptions& options)
        {
            return point.x >= options.bounds_min.x && point.x <= options.bounds_max.x &&
                   point.y >= options.bounds_min.y && point.y <= options.bounds_max.y &&
                   point.z >= options.bounds_min.z && point.z <= options.bounds_max.z;
        }

        struct Classification
        {
            ProbeValidity validity = ProbeValidity::Valid;
            SurfaceHit closest;
            bool has_closest = false;
            float backface_fraction = 0.0f;
        };

        Vec3 FibonacciDirection(uint32_t index, uint32_t count);

        Classification Classify(const Scene& scene,
                                const SceneIntegrator& integrator,
                                const ProbeBakeOptions& options,
                                const Vec3& position)
        {
            Classification result;
            const Vec3 combined_min = {
                std::min(scene.bounds_min.x, options.bounds_min.x),
                std::min(scene.bounds_min.y, options.bounds_min.y),
                std::min(scene.bounds_min.z, options.bounds_min.z)};
            const Vec3 combined_max = {
                std::max(scene.bounds_max.x, options.bounds_max.x),
                std::max(scene.bounds_max.y, options.bounds_max.y),
                std::max(scene.bounds_max.z, options.bounds_max.z)};
            const float query_span = Length(combined_max - combined_min);
            const float query_distance = std::max(
                options.minimum_clearance + options.max_relocation_distance,
                query_span);
            result.has_closest = integrator.ClosestSurface(
                position, std::max(query_distance, 1.0f), &result.closest);

            uint32_t backfaces = 0;
            const float epsilon = std::max(1.0e-6f, options.minimum_clearance * 1.0e-3f);
            const float maximum_ray_distance = std::max(1.0f, query_span);
            for (uint32_t ray = 0; ray < options.classification_rays; ++ray)
            {
                SurfaceHit hit;
                const Vec3 direction = FibonacciDirection(ray, options.classification_rays);
                if (integrator.Intersect(position, direction, epsilon,
                                         maximum_ray_distance, &hit, false) && hit.back_face)
                {
                    ++backfaces;
                }
            }
            result.backface_fraction = static_cast<float>(backfaces) /
                static_cast<float>(options.classification_rays);
            if (result.backface_fraction >= options.backface_threshold)
                result.validity = ProbeValidity::InsideGeometry;
            else if (result.has_closest && result.closest.distance < options.minimum_clearance)
                result.validity = ProbeValidity::TooCloseToGeometry;
            return result;
        }

        Vec3 FibonacciDirection(uint32_t index, uint32_t count)
        {
            const float fraction = (static_cast<float>(index) + 0.5f) /
                static_cast<float>(count);
            const float y = 1.0f - 2.0f * fraction;
            const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
            const float angle = GOLDEN_ANGLE * static_cast<float>(index);
            return {std::cos(angle) * radius, y, std::sin(angle) * radius};
        }

        bool TryCandidate(const Scene& scene,
                          const SceneIntegrator& integrator,
                          const ProbeBakeOptions& options,
                          const Vec3& nominal,
                          const Vec3& candidate,
                          Vec3* best_offset,
                          float* best_distance)
        {
            if (!InsideBounds(candidate, options))
                return false;
            const Vec3 offset = candidate - nominal;
            const float distance = Length(offset);
            if (distance > options.max_relocation_distance || distance >= *best_distance)
                return false;
            const Classification classification = Classify(
                scene, integrator, options, candidate);
            if (classification.validity != ProbeValidity::Valid)
                return false;
            *best_offset = offset;
            *best_distance = distance;
            return true;
        }

        bool Relocate(const Scene& scene,
                      const SceneIntegrator& integrator,
                      const ProbeBakeOptions& options,
                      const Vec3& nominal,
                      const Classification& classification,
                      Vec3* relocation_offset)
        {
            float best_distance = std::numeric_limits<float>::max();
            Vec3 best_offset;
            const float clearance = options.minimum_clearance * 1.05f;
            if (classification.has_closest)
            {
                Vec3 normal = Normalize(classification.closest.normal);
                const Vec3 away = nominal - classification.closest.position;
                if (Length(away) > 1.0e-6f)
                    normal = Normalize(away);
                const Vec3 directions[4] = {
                    normal, -normal,
                    Normalize(classification.closest.normal),
                    -Normalize(classification.closest.normal)
                };
                for (const Vec3& direction : directions)
                {
                    const Vec3 candidate = classification.closest.position + direction * clearance;
                    TryCandidate(scene, integrator, options, nominal, candidate,
                                 &best_offset, &best_distance);
                }
            }

            const uint32_t shell_count = std::max(1u, std::min(8u,
                static_cast<uint32_t>(std::sqrt(static_cast<float>(options.relocation_attempts)))));
            for (uint32_t attempt = 0; attempt < options.relocation_attempts; ++attempt)
            {
                const uint32_t shell = attempt % shell_count;
                const float shell_fraction = static_cast<float>(shell + 1) /
                    static_cast<float>(shell_count);
                const float radius = clearance +
                    (options.max_relocation_distance - clearance) * shell_fraction;
                const Vec3 candidate = nominal +
                    FibonacciDirection(attempt, options.relocation_attempts) * radius;
                TryCandidate(scene, integrator, options, nominal, candidate,
                             &best_offset, &best_distance);
            }
            if (best_distance == std::numeric_limits<float>::max())
                return false;
            *relocation_offset = best_offset;
            return true;
        }
    }

    bool ResolveProbeBakeOptions(const ProbeBakeOptions& input,
                                 ProbeBakeOptions* resolved,
                                 Error* error)
    {
        *resolved = input;
        const Vec3 extent = input.bounds_max - input.bounds_min;
        if (!Finite(input.bounds_min.x) || !Finite(input.bounds_min.y) ||
            !Finite(input.bounds_min.z) || !Finite(input.bounds_max.x) ||
            !Finite(input.bounds_max.y) || !Finite(input.bounds_max.z) ||
            extent.x <= 0.0f || extent.y <= 0.0f || extent.z <= 0.0f)
        {
            SetError(error, "probe bounds must be finite and have positive extent on every axis");
            return false;
        }
        if (!Finite(input.boundary_margin) || input.boundary_margin < 0.0f ||
            input.boundary_margin * 2.0f >= extent.x ||
            input.boundary_margin * 2.0f >= extent.y ||
            input.boundary_margin * 2.0f >= extent.z)
        {
            SetError(error, "probe boundary margin must be finite, non-negative, and smaller than half every axis");
            return false;
        }
        const bool any_explicit = input.count_x != 0 || input.count_y != 0 || input.count_z != 0;
        const bool all_explicit = input.count_x != 0 && input.count_y != 0 && input.count_z != 0;
        const bool uses_spacing = input.cell_spacing > 0.0f;
        if (!Finite(input.cell_spacing) || input.cell_spacing < 0.0f ||
            any_explicit != all_explicit || uses_spacing == all_explicit)
        {
            SetError(error, "specify either all three probe grid dimensions or one positive cell spacing");
            return false;
        }
        if (uses_spacing)
        {
            const Vec3 inner_extent = extent - Vec3{
                input.boundary_margin * 2.0f,
                input.boundary_margin * 2.0f,
                input.boundary_margin * 2.0f};
            resolved->count_x = CountForSpacing(inner_extent.x, input.cell_spacing);
            resolved->count_y = CountForSpacing(inner_extent.y, input.cell_spacing);
            resolved->count_z = CountForSpacing(inner_extent.z, input.cell_spacing);
        }
        if (resolved->count_x > MAX_PROBES / resolved->count_y ||
            static_cast<uint64_t>(resolved->count_x) * resolved->count_y >
                MAX_PROBES / resolved->count_z)
        {
            SetError(error, "probe grid exceeds 1000000 probes. Increase spacing or reduce the bounds.");
            return false;
        }
        if (!Finite(input.minimum_clearance) || input.minimum_clearance < 0.0f ||
            !Finite(input.max_relocation_distance) || input.max_relocation_distance < 0.0f ||
            !Finite(input.backface_threshold) || input.backface_threshold <= 0.5f ||
            input.backface_threshold > 1.0f || input.classification_rays < 8 ||
            input.classification_rays > 4096 ||
            (input.relocate_obstructed &&
             (input.relocation_attempts == 0 || input.relocation_attempts > 4096)))
        {
            SetError(error, "invalid probe classification or relocation settings");
            return false;
        }
        if (input.bounces > 16 || input.repair_iterations > 64 ||
            input.filter_iterations > 64 || !Finite(input.filter_strength) ||
            input.filter_strength < 0.0f || input.filter_strength > 1.0f ||
            !Finite(input.variance_warning_threshold) ||
            input.variance_warning_threshold < 0.0f)
        {
            SetError(error, "invalid probe bounce, repair, filter, or variance settings");
            return false;
        }
        const float cell_size = ResolvedCellSize(*resolved);
        if (!(cell_size > 0.0f) || !Finite(cell_size))
        {
            SetError(error, "resolved probe cell size is invalid");
            return false;
        }
        if (resolved->minimum_clearance == 0.0f)
            resolved->minimum_clearance = std::max(1.0e-4f, cell_size * 0.05f);
        if (resolved->max_relocation_distance == 0.0f)
            resolved->max_relocation_distance = cell_size * 0.45f;
        if (resolved->max_relocation_distance < resolved->minimum_clearance)
        {
            SetError(error, "maximum probe relocation distance must be at least the minimum clearance");
            return false;
        }
        return true;
    }

    bool PlaceProbeGrid(const Scene& scene,
                        const SceneIntegrator& integrator,
                        const ProbeBakeOptions& options,
                        std::vector<ProbeSample>* probes,
                        Error* error)
    {
        const uint64_t count_64 = static_cast<uint64_t>(options.count_x) *
            options.count_y * options.count_z;
        if (count_64 == 0 || count_64 > MAX_PROBES)
        {
            SetError(error, "resolved probe grid is empty or too large");
            return false;
        }
        probes->assign(static_cast<size_t>(count_64), ProbeSample{});
        const Vec3 inner_min = options.bounds_min + Vec3{
            options.boundary_margin, options.boundary_margin, options.boundary_margin};
        const Vec3 inner_max = options.bounds_max - Vec3{
            options.boundary_margin, options.boundary_margin, options.boundary_margin};
        for (uint32_t index = 0; index < static_cast<uint32_t>(count_64); ++index)
        {
            const uint32_t x = index % options.count_x;
            const uint32_t yz = index / options.count_x;
            const uint32_t y = yz % options.count_y;
            const uint32_t z = yz / options.count_y;
            ProbeSample& probe = (*probes)[index];
            probe.grid_position = {
                AxisCoordinate(inner_min.x, inner_max.x, x, options.count_x),
                AxisCoordinate(inner_min.y, inner_max.y, y, options.count_y),
                AxisCoordinate(inner_min.z, inner_max.z, z, options.count_z)
            };
            const Classification classification = Classify(
                scene, integrator, options, probe.grid_position);
            probe.validity = classification.validity;
            probe.initial_validity = classification.validity;
            probe.nearest_distance = classification.has_closest
                ? classification.closest.distance : FLT_MAX;
            probe.backface_fraction = classification.backface_fraction;
            if (classification.validity == ProbeValidity::Valid ||
                !options.relocate_obstructed)
            {
                continue;
            }
            if (Relocate(scene, integrator, options, probe.grid_position,
                         classification,
                         &probe.relocation_offset))
            {
                probe.validity = ProbeValidity::Relocated;
            }
            else
            {
                probe.validity = ProbeValidity::NoValidRelocation;
            }
        }
        return true;
    }
}

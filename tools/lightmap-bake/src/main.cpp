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

#include "baker.h"
#ifdef LIGHTBAKER_SURFACE_TRANSFER
#include "reflection.h"
#include <filesystem>
#endif
#include "denoiser.h"
#include "gltf_scene.h"
#include "json_string.h"
#include "proto_scene.h"
#include "probe_diagnostics.h"
#include "probe_sh.h"
#include "uv_atlas.h"

#include <errno.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

#ifndef LIGHTMAP_BAKE_VERSION
#define LIGHTMAP_BAKE_VERSION "0.0.0"
#endif

namespace
{
    using lightbaker::JsonString;

    const char* const TOOL_NAME = "lightmap-bake";
    const float DEGREES_TO_RADIANS = 0.01745329251994329577f;

    void PrintUsage(std::ostream& stream)
    {
        stream
            << "Usage:\n"
            << "  " << TOOL_NAME << " --help | --version | --self-test\n"
            << "  " << TOOL_NAME << " --inspect-glb <scene.glb|scene.gltf>\n"
            << "  " << TOOL_NAME << " --generate-uv <input.glb|input.gltf> <output.glb|output.gltf> [--resolution N] [--padding N]\n"
            << "  " << TOOL_NAME << " --validate-uv <scene.glb|scene.gltf> [--resolution N]\n"
            << "  " << TOOL_NAME << " --bake <scene.glb|scene.gltf> --output <atlas.hdr> --preview <atlas.png> [options]\n"
            << "  " << TOOL_NAME << " --bake-probes <scene.glb|scene.gltf|request.pb|request.textproto>\n"
            << "      --output <volume.probevol> --preview <slices.png> [--diagnostics <report.json>] [options]\n"
            << "  " << TOOL_NAME << " --inspect-probe-volume <volume.probevol>\n"
#ifdef LIGHTBAKER_SURFACE_TRANSFER
            << "  " << TOOL_NAME << " --bake-surface <level.surfacegirequest> --output <level.giz> [--receiver-bindings <new-file>] [--smooth-curves]\n"
            << "      [--reflection-output <new.rpl>] (uses the reflection settings in the request)\n"
            << "      Or supply --reflection-output <new.rpl> --reflection-layout <probes.txt> [--polished-side 32|64]\n"
            << "       [--material-aware] [--fit-eyes] [--cover-gaps 0..7]\n"
            << "  " << TOOL_NAME << " --bake-transfer <scene.bakescene> --output <scene.giz> [--rays 128|256|512|1024] [--spacing F] [--lighting rig.json]\n"
#endif
            << "  " << TOOL_NAME << " --bake-scene <scene.pb> --output <atlas.hdr> --preview <atlas.png>\n"
            << "\nBake options:\n"
            << "  --width N --height N --samples N --bounces N --padding N --seed N\n"
            << "  --denoise-iterations N --firefly-clamp F\n"
            << "  --indirect-intensity F --indirect-saturation F\n"
            << "  --ambient r,g,b,intensity\n"
            << "  --directional dx,dy,dz,r,g,b,intensity\n"
            << "  --point x,y,z,r,g,b,intensity,range\n"
            << "  --spot x,y,z,dx,dy,dz,r,g,b,intensity,range,inner_deg,outer_deg\n"
            << "\nProbe options (GLB input; requests carry their own settings/lights):\n"
            << "  --bounds-min x,y,z --bounds-max x,y,z (--grid x,y,z | --spacing F)\n"
            << "  --sh-order 1|2\n"
            << "  --margin F --minimum-clearance F --classification-rays N\n"
            << "  --backface-threshold F --relocate 0|1 --max-relocation F\n"
            << "  --relocation-attempts N\n"
            << "  --repair-iterations N --filter-iterations N --filter-strength F\n"
            << "  --variance-threshold F\n"
            << "  --samples N --bounces N --seed N --firefly-clamp F --preview-scale N\n"
            << "  --indirect-intensity F --indirect-saturation F\n"
            << "  Probe bakes accept the same ambient/directional/point/spot options.\n"
            << "\nIf no lights are specified, a neutral ambient and directional preview rig is used.\n";
    }

    bool ParseNumber(const char* text, char** end, uint32_t* value)
    {
        errno = 0;
        unsigned long parsed = strtoul(text, end, 10);
        if (text == *end || *text < '0' || *text > '9' || errno == ERANGE || parsed > UINT32_MAX)
            return false;
        *value = (uint32_t)parsed;
        return true;
    }

    bool ParseNumber(const char* text, char** end, float* value)
    {
        *value = strtof(text, end);
        return text != *end && std::isfinite(*value);
    }

    template <typename T>
    bool ParseList(const char* text, size_t count, T* values)
    {
        for (size_t i = 0; i < count; ++i)
        {
            char* end;
            if (!ParseNumber(text, &end, values + i) || *end != (i + 1 == count ? '\0' : ','))
                return false;
            text = end + 1;
        }
        return true;
    }

    bool ParseUnsigned(const char* text, uint32_t* value)
    {
        return ParseList(text, 1, value);
    }

    bool ParseFloat(const char* text, float* value)
    {
        return ParseList(text, 1, value);
    }

    bool NeedValue(int index, int argc, const char* option)
    {
        if (index + 1 < argc)
            return true;
        std::cerr << option << " requires a value\n";
        return false;
    }

    int InspectGltf(const char* path)
    {
        lightbaker::Scene scene;
        lightbaker::Error error = {};
        if (!lightbaker::LoadGltfScene(path, &scene, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout
            << "{\"triangles\":" << scene.triangles.size()
            << ",\"materials\":" << scene.materials.size()
            << ",\"bounds_min\":[" << scene.bounds_min.x << "," << scene.bounds_min.y << "," << scene.bounds_min.z << "]"
            << ",\"bounds_max\":[" << scene.bounds_max.x << "," << scene.bounds_max.y << "," << scene.bounds_max.z << "]"
            << "}\n";
        return 0;
    }

    int InspectProbeVolume(const char* path)
    {
        lightbaker::ProbeVolumeSummary summary;
        lightbaker::Error error = {};
        if (!lightbaker::ReadProbeVolumeSummary(path, &summary, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout
            << "{\"format_version\":" << summary.format_version
            << ",\"grid\":[" << summary.grid_x << "," << summary.grid_y << ","
            << summary.grid_z << "]"
            << ",\"sh_order\":" << summary.sh_order
            << ",\"probes\":" << summary.probe_count
            << ",\"valid\":" << summary.valid_count
            << ",\"relocated\":" << summary.relocated_count
            << ",\"repaired\":" << summary.repaired_count
            << ",\"inside\":" << summary.inside_count
            << ",\"too_close\":" << summary.too_close_count
            << ",\"failed_relocations\":" << summary.failed_relocation_count
            << ",\"unrelocatable\":" << summary.unrelocatable_count
            << ",\"max_relocation_offset\":" << summary.maximum_relocation_offset
            << ",\"mean_variance\":" << summary.mean_sample_variance
            << ",\"max_variance\":" << summary.max_sample_variance
            << ",\"high_variance\":" << summary.high_variance_count
            << ",\"coefficient_energy\":" << summary.coefficient_energy
            << ",\"has_lighting\":"
            << (summary.coefficient_energy > 1.0e-6f ? "true" : "false")
            << ",\"filter_visibility_rays\":" << summary.filter_visibility_rays
            << ",\"diagnostics\":" << summary.diagnostic_count
            << ",\"traced_rays\":" << summary.traced_rays << "}\n";
        return 0;
    }

    int GenerateUvs(int argc, char** argv)
    {
        if (argc < 4)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        uint32_t resolution = 2048;
        uint32_t padding = 4;
        for (int index = 4; index < argc; ++index)
        {
            const char* option = argv[index];
            if ((strcmp(option, "--resolution") == 0 || strcmp(option, "--padding") == 0) && NeedValue(index, argc, option))
            {
                uint32_t* destination = strcmp(option, "--resolution") == 0 ? &resolution : &padding;
                if (!ParseUnsigned(argv[++index], destination))
                {
                    std::cerr << "invalid value for " << option << "\n";
                    return 2;
                }
            }
            else
            {
                std::cerr << "unknown UV generation option: " << option << "\n";
                return 2;
            }
        }
        lightbaker::Error error = {};
        if (!lightbaker::GenerateLightmapUvs(argv[2], argv[3], resolution, padding, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "{\"status\":\"ok\",\"output\":" << JsonString{argv[3]}
                  << ",\"resolution\":" << resolution << ",\"padding\":" << padding << "}\n";
        return 0;
    }

    int ValidateUvs(int argc, char** argv)
    {
        if (argc < 3)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        uint32_t resolution = 512;
        for (int index = 3; index < argc; ++index)
        {
            const char* option = argv[index];
            if (strcmp(option, "--resolution") == 0 && NeedValue(index, argc, option))
            {
                if (!ParseUnsigned(argv[++index], &resolution))
                {
                    std::cerr << "invalid resolution\n";
                    return 2;
                }
            }
            else
            {
                std::cerr << "unknown UV validation option: " << option << "\n";
                return 2;
            }
        }
        lightbaker::UvValidationResult validation;
        lightbaker::Error error = {};
        if (!lightbaker::ValidateLightmapUvs(argv[2], resolution, &validation, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        const bool valid = validation.missing_uv_primitives == 0 &&
                           validation.degenerate_triangles == 0 &&
                           validation.overlap_cells == 0;
        std::cout
            << "{\"status\":\"" << (valid ? "ok" : "invalid")
            << "\",\"primitives\":" << validation.primitive_count
            << ",\"missing_uv_primitives\":" << validation.missing_uv_primitives
            << ",\"degenerate_triangles\":" << validation.degenerate_triangles
            << ",\"overlap_cells\":" << validation.overlap_cells;
        if (validation.first_issue[0])
            std::cout << ",\"first_issue\":\"" << validation.first_issue << "\"";
        std::cout << "}\n";
        return valid ? 0 : 1;
    }

    bool ParseLight(const char* option, const char* text, lightbaker::Light* light)
    {
        float values[13];
        if (strcmp(option, "--ambient") == 0 && ParseList(text, 4, values))
        {
            light->type = lightbaker::LightType::Ambient;
            light->color = {values[0], values[1], values[2]};
            light->intensity = values[3];
            return true;
        }
        if (strcmp(option, "--directional") == 0 && ParseList(text, 7, values))
        {
            light->type = lightbaker::LightType::Directional;
            light->direction = lightbaker::Normalize({values[0], values[1], values[2]});
            light->color = {values[3], values[4], values[5]};
            light->intensity = values[6];
            return true;
        }
        if (strcmp(option, "--point") == 0 && ParseList(text, 8, values))
        {
            light->type = lightbaker::LightType::Point;
            light->position = {values[0], values[1], values[2]};
            light->color = {values[3], values[4], values[5]};
            light->intensity = values[6];
            light->range = values[7];
            return true;
        }
        if (strcmp(option, "--spot") == 0 && ParseList(text, 13, values))
        {
            light->type = lightbaker::LightType::Spot;
            light->position = {values[0], values[1], values[2]};
            light->direction = lightbaker::Normalize({values[3], values[4], values[5]});
            light->color = {values[6], values[7], values[8]};
            light->intensity = values[9];
            light->range = values[10];
            light->inner_cone = values[11] * DEGREES_TO_RADIANS;
            light->outer_cone = values[12] * DEGREES_TO_RADIANS;
            return light->inner_cone <= light->outer_cone;
        }
        return false;
    }

    void AddDefaultLights(std::vector<lightbaker::Light>* lights)
    {
        lightbaker::Light ambient;
        ambient.type = lightbaker::LightType::Ambient;
        ambient.color = {1.0f, 1.0f, 1.0f};
        ambient.intensity = 0.04f;
        lights->push_back(ambient);
        lightbaker::Light directional;
        directional.type = lightbaker::LightType::Directional;
        directional.direction = lightbaker::Normalize({0.4f, -1.0f, -0.2f});
        directional.color = {1.0f, 0.95f, 0.9f};
        directional.intensity = 1.5f;
        lights->push_back(directional);
    }

    void PrintLightmapDiagnostics(const lightbaker::Scene& scene,
                                  const lightbaker::BakeOptions& options,
                                  const lightbaker::BakeResult& result,
                                  const char* output_path,
                                  const char* preview_path)
    {
        std::cout
            << "{\"status\":\"ok\",\"triangles\":" << scene.triangles.size()
            << ",\"covered_texels\":" << result.covered_texels
            << ",\"overlap_texels\":" << result.overlap_texels
            << ",\"traced_rays\":" << result.traced_rays
            << ",\"denoiser\":" << JsonString{result.denoiser}
            << ",\"indirect_intensity\":" << options.indirect_intensity
            << ",\"indirect_saturation\":" << options.indirect_saturation
            << ",\"output\":" << JsonString{output_path}
            << ",\"preview\":" << JsonString{preview_path} << "}\n";
    }

    int BakeScene(int argc, char** argv)
    {
        if (argc < 3)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        lightbaker::BakeOptions options;
        const char* output_path = "";
        const char* preview_path = "";
        std::vector<lightbaker::Light> lights;
        for (int index = 3; index < argc; ++index)
        {
            const char* option = argv[index];
            if (!NeedValue(index, argc, option))
                return 2;
            const char* value = argv[++index];
            if (strcmp(option, "--output") == 0)
                output_path = value;
            else if (strcmp(option, "--preview") == 0)
                preview_path = value;
            else if (strcmp(option, "--width") == 0 && !ParseUnsigned(value, &options.width))
                return 2;
            else if (strcmp(option, "--height") == 0 && !ParseUnsigned(value, &options.height))
                return 2;
            else if (strcmp(option, "--samples") == 0 && !ParseUnsigned(value, &options.samples))
                return 2;
            else if (strcmp(option, "--bounces") == 0 && !ParseUnsigned(value, &options.bounces))
                return 2;
            else if (strcmp(option, "--padding") == 0 && !ParseUnsigned(value, &options.padding))
                return 2;
            else if (strcmp(option, "--seed") == 0 && !ParseUnsigned(value, &options.seed))
                return 2;
            else if (strcmp(option, "--denoise-iterations") == 0 && !ParseUnsigned(value, &options.denoise_iterations))
                return 2;
            else if (strcmp(option, "--firefly-clamp") == 0 && !ParseFloat(value, &options.firefly_clamp))
                return 2;
            else if (strcmp(option, "--indirect-intensity") == 0 &&
                     !ParseFloat(value, &options.indirect_intensity))
                return 2;
            else if (strcmp(option, "--indirect-saturation") == 0 &&
                     !ParseFloat(value, &options.indirect_saturation))
                return 2;
            else if (strcmp(option, "--ambient") == 0 || strcmp(option, "--directional") == 0 || strcmp(option, "--point") == 0 || strcmp(option, "--spot") == 0)
            {
                lightbaker::Light light;
                if (!ParseLight(option, value, &light))
                {
                    std::cerr << "invalid " << option << " specification\n";
                    return 2;
                }
                lights.push_back(light);
            }
            else if (strcmp(option, "--output") != 0 && strcmp(option, "--preview") != 0 &&
                     strcmp(option, "--width") != 0 && strcmp(option, "--height") != 0 && strcmp(option, "--samples") != 0 &&
                     strcmp(option, "--bounces") != 0 && strcmp(option, "--padding") != 0 && strcmp(option, "--seed") != 0 &&
                     strcmp(option, "--denoise-iterations") != 0 && strcmp(option, "--firefly-clamp") != 0 &&
                     strcmp(option, "--indirect-intensity") != 0 && strcmp(option, "--indirect-saturation") != 0)
            {
                std::cerr << "unknown bake option: " << option << "\n";
                return 2;
            }
        }
        if (!*output_path || !*preview_path)
        {
            std::cerr << "--output and --preview are required\n";
            return 2;
        }
        if (lights.empty())
            AddDefaultLights(&lights);

        lightbaker::Scene scene;
        lightbaker::Error error = {};
        if (!lightbaker::LoadGltfScene(argv[2], &scene, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        lightbaker::BakeResult result;
        if (!lightbaker::Bake(scene, lights, options, &result, &error) ||
            !lightbaker::WriteHdr(output_path, result, &error) ||
            !lightbaker::WritePreviewPng(preview_path, result, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        PrintLightmapDiagnostics(scene, options, result, output_path, preview_path);
        return 0;
    }

    int BakeProbeScene(int argc, char** argv)
    {
        if (argc < 3)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        lightbaker::ProbeBakeOptions options;
        const char* output_path = "";
        const char* preview_path = "";
        const char* diagnostics_path = "";
        std::vector<lightbaker::Light> lights;
        bool has_bounds_min = false;
        bool has_bounds_max = false;
        bool has_grid = false;
        bool has_spacing = false;
        bool has_request_override = false;
        for (int index = 3; index < argc; ++index)
        {
            const char* option = argv[index];
            if (!NeedValue(index, argc, option))
                return 2;
            const char* value = argv[++index];
            float floats[3];
            uint32_t integers[3];
            if (strcmp(option, "--output") == 0)
                output_path = value;
            else if (strcmp(option, "--preview") == 0)
                preview_path = value;
            else if (strcmp(option, "--diagnostics") == 0)
                diagnostics_path = value;
            else if (strcmp(option, "--bounds-min") == 0 && ParseList(value, 3, floats))
            {
                options.bounds_min = {floats[0], floats[1], floats[2]};
                has_bounds_min = true;
                has_request_override = true;
            }
            else if (strcmp(option, "--bounds-max") == 0 && ParseList(value, 3, floats))
            {
                options.bounds_max = {floats[0], floats[1], floats[2]};
                has_bounds_max = true;
                has_request_override = true;
            }
            else if (strcmp(option, "--grid") == 0 && ParseList(value, 3, integers))
            {
                options.count_x = integers[0];
                options.count_y = integers[1];
                options.count_z = integers[2];
                has_grid = true;
                has_request_override = true;
            }
            else if (strcmp(option, "--spacing") == 0)
            {
                if (!ParseFloat(value, &options.cell_spacing))
                    return 2;
                options.count_x = 0;
                options.count_y = 0;
                options.count_z = 0;
                has_spacing = true;
                has_request_override = true;
            }
            else if (strcmp(option, "--sh-order") == 0)
            {
                if (!ParseUnsigned(value, &options.sh_order) ||
                    (options.sh_order != 1 && options.sh_order != 2))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--margin") == 0)
            {
                if (!ParseFloat(value, &options.boundary_margin))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--minimum-clearance") == 0)
            {
                if (!ParseFloat(value, &options.minimum_clearance))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--classification-rays") == 0)
            {
                if (!ParseUnsigned(value, &options.classification_rays))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--backface-threshold") == 0)
            {
                if (!ParseFloat(value, &options.backface_threshold))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--relocate") == 0)
            {
                uint32_t enabled = 0;
                if (!ParseUnsigned(value, &enabled) || enabled > 1)
                    return 2;
                options.relocate_obstructed = enabled != 0;
                has_request_override = true;
            }
            else if (strcmp(option, "--max-relocation") == 0)
            {
                if (!ParseFloat(value, &options.max_relocation_distance))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--relocation-attempts") == 0)
            {
                if (!ParseUnsigned(value, &options.relocation_attempts))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--repair-iterations") == 0)
            {
                if (!ParseUnsigned(value, &options.repair_iterations))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--filter-iterations") == 0)
            {
                if (!ParseUnsigned(value, &options.filter_iterations))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--filter-strength") == 0)
            {
                if (!ParseFloat(value, &options.filter_strength))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--variance-threshold") == 0)
            {
                if (!ParseFloat(value, &options.variance_warning_threshold))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--samples") == 0)
            {
                if (!ParseUnsigned(value, &options.samples))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--bounces") == 0)
            {
                if (!ParseUnsigned(value, &options.bounces))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--seed") == 0)
            {
                if (!ParseUnsigned(value, &options.seed))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--preview-scale") == 0 && !ParseUnsigned(value, &options.preview_scale))
                return 2;
            else if (strcmp(option, "--firefly-clamp") == 0)
            {
                if (!ParseFloat(value, &options.firefly_clamp))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--indirect-intensity") == 0)
            {
                if (!ParseFloat(value, &options.indirect_intensity))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--indirect-saturation") == 0)
            {
                if (!ParseFloat(value, &options.indirect_saturation))
                    return 2;
                has_request_override = true;
            }
            else if (strcmp(option, "--ambient") == 0 || strcmp(option, "--directional") == 0 ||
                     strcmp(option, "--point") == 0 || strcmp(option, "--spot") == 0)
            {
                lightbaker::Light light;
                if (!ParseLight(option, value, &light))
                {
                    std::cerr << "invalid " << option << " specification\n";
                    return 2;
                }
                lights.push_back(light);
                has_request_override = true;
            }
            else if (strcmp(option, "--bounds-min") == 0 || strcmp(option, "--bounds-max") == 0 ||
                     strcmp(option, "--grid") == 0)
            {
                std::cerr << "invalid value for " << option << "\n";
                return 2;
            }
            else if (strcmp(option, "--output") != 0 && strcmp(option, "--preview") != 0 &&
                     strcmp(option, "--diagnostics") != 0 &&
                     strcmp(option, "--samples") != 0 && strcmp(option, "--bounces") != 0 &&
                     strcmp(option, "--seed") != 0 && strcmp(option, "--preview-scale") != 0 &&
                     strcmp(option, "--sh-order") != 0 &&
                     strcmp(option, "--firefly-clamp") != 0 &&
                     strcmp(option, "--indirect-intensity") != 0 &&
                     strcmp(option, "--indirect-saturation") != 0 && strcmp(option, "--spacing") != 0 &&
                     strcmp(option, "--margin") != 0 && strcmp(option, "--minimum-clearance") != 0 &&
                     strcmp(option, "--classification-rays") != 0 &&
                     strcmp(option, "--backface-threshold") != 0 && strcmp(option, "--relocate") != 0 &&
                     strcmp(option, "--max-relocation") != 0 &&
                     strcmp(option, "--relocation-attempts") != 0 &&
                     strcmp(option, "--repair-iterations") != 0 &&
                     strcmp(option, "--filter-iterations") != 0 &&
                     strcmp(option, "--filter-strength") != 0 &&
                     strcmp(option, "--variance-threshold") != 0)
            {
                std::cerr << "unknown probe bake option: " << option << "\n";
                return 2;
            }
        }
        if (!*output_path || !*preview_path)
        {
            std::cerr << "--output and --preview are required\n";
            return 2;
        }
        lightbaker::ResourcePath derived;
        if (!*diagnostics_path)
        {
            const char* extension = strrchr(output_path, '.');
            if (extension && strpbrk(extension, "/\\")) extension = nullptr;
            size_t prefix = extension ? (size_t)(extension - output_path) : strlen(output_path);
            if (prefix + sizeof("_diagnostics.json") > sizeof(derived))
            {
                fprintf(stderr, "Diagnostics path is too long\n");
                return 2;
            }
            memcpy(derived, output_path, prefix);
            memcpy(derived + prefix, "_diagnostics.json", sizeof("_diagnostics.json"));
            diagnostics_path = derived;
        }
        if (has_bounds_min != has_bounds_max)
        {
            std::cerr << "--bounds-min and --bounds-max must be specified together\n";
            return 2;
        }
        if (has_grid && has_spacing)
        {
            std::cerr << "--grid and --spacing are mutually exclusive\n";
            return 2;
        }
        lightbaker::Scene scene;
        lightbaker::Error error = {};
        lightbaker::ResourcePath source_collection;
        if (strlen(argv[2]) >= sizeof(source_collection))
        {
            fprintf(stderr, "Source path is too long\n");
            return 2;
        }
        memcpy(source_collection, argv[2], strlen(argv[2]) + 1);
        const char* input_path = argv[2];
        const bool gltf_input =
            lightbaker::HasSuffix(input_path, ".gltf") || lightbaker::HasSuffix(input_path, ".glb");
        if (!gltf_input)
        {
            if (has_request_override)
            {
                std::cerr << "ProbeBakeRequest input cannot be combined with grid, transport, or light overrides\n";
                return 2;
            }
            const uint32_t preview_scale = options.preview_scale;
            if (!lightbaker::LoadProbeBakeRequest(
                    input_path, &scene, &lights, &options, &source_collection, &error))
            {
                std::cerr << error << "\n";
                return 1;
            }
            options.preview_scale = preview_scale;
        }
        else
        {
            if (lights.empty())
                AddDefaultLights(&lights);
            if (!lightbaker::LoadGltfScene(input_path, &scene, &error, false))
            {
                std::cerr << error << "\n";
                return 1;
            }
            if (!has_bounds_min)
            {
                const lightbaker::Vec3 margin = (scene.bounds_max - scene.bounds_min) * 0.05f;
                options.bounds_min = scene.bounds_min + margin;
                options.bounds_max = scene.bounds_max - margin;
            }
        }

        lightbaker::ProbeBakeResult result;
        if (!lightbaker::BakeProbes(scene, lights, options, &result, &error) ||
            !lightbaker::WriteProbeVolume(output_path, result, source_collection, &error) ||
            !lightbaker::WriteProbePreviewPng(preview_path, result, &error) ||
            !lightbaker::WriteProbeDiagnosticsJson(
                diagnostics_path, result, source_collection, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout
            << "{\"status\":\"ok\",\"format_version\":1,\"sh_order\":"
            << result.options.sh_order
            << ",\"triangles\":" << scene.triangles.size()
            << ",\"probes\":" << result.probes.size()
            << ",\"valid\":" << result.valid_probes
            << ",\"relocated\":" << result.relocated_probes
            << ",\"repaired\":" << result.repaired_probes
            << ",\"inside\":" << result.inside_probes
            << ",\"too_close\":" << result.too_close_probes
            << ",\"failed_relocations\":" << result.failed_relocation_probes
            << ",\"unrelocatable\":" << result.unrelocatable_probes
            << ",\"high_variance\":" << result.high_variance_probes
            << ",\"traced_rays\":" << result.traced_rays
            << ",\"indirect_intensity\":" << result.options.indirect_intensity
            << ",\"indirect_saturation\":" << result.options.indirect_saturation
            << ",\"output\":" << JsonString{output_path}
            << ",\"preview\":" << JsonString{preview_path}
            << ",\"diagnostics\":" << JsonString{diagnostics_path} << "}\n";
        return 0;
    }

    int BakeProtoScene(int argc, char** argv)
    {
        if (argc != 7)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        const char* output_path = "";
        const char* preview_path = "";
        for (int index = 3; index < argc; index += 2)
        {
            const char* option = argv[index];
            const char* value = argv[index + 1];
            if (strcmp(option, "--output") == 0)
                output_path = value;
            else if (strcmp(option, "--preview") == 0)
                preview_path = value;
            else
            {
                std::cerr << "unknown bake-scene option: " << option << "\n";
                return 2;
            }
        }
        if (!*output_path || !*preview_path)
        {
            std::cerr << "--output and --preview are required\n";
            return 2;
        }

        lightbaker::Scene scene;
        std::vector<lightbaker::Light> lights;
        lightbaker::BakeOptions options;
        lightbaker::Error error = {};
        if (!lightbaker::LoadBakeScene(argv[2], &scene, &lights, &options, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        lightbaker::BakeResult result;
        if (!lightbaker::Bake(scene, lights, options, &result, &error) ||
            !lightbaker::WriteHdr(output_path, result, &error) ||
            !lightbaker::WritePreviewPng(preview_path, result, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        PrintLightmapDiagnostics(scene, options, result, output_path, preview_path);
        return 0;
    }
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        PrintUsage(std::cerr);
        return 2;
    }
    const char* command = argv[1];
    if (strcmp(command, "--help") == 0 || strcmp(command, "-h") == 0)
    {
        PrintUsage(std::cout);
        return 0;
    }
    if (strcmp(command, "--version") == 0)
    {
        std::cout << TOOL_NAME << " " << LIGHTMAP_BAKE_VERSION << "\n";
        return 0;
    }
    if (strcmp(command, "--self-test") == 0)
    {
        const lightbaker::Vec3 normal = lightbaker::Normalize({0.0f, 2.0f, 0.0f});
        if (std::abs(normal.y - 1.0f) > 1.0e-6f)
            return 1;
        lightbaker::Error error = {};
        if (!lightbaker::ShadowVisibilitySelfTest(&error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        if (!lightbaker::ProbeSphericalHarmonicsSelfTest(&error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        if (!lightbaker::DenoiserSelfTest(&error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "{\"tool\":\"" << TOOL_NAME << "\",\"version\":\""
                  << LIGHTMAP_BAKE_VERSION << "\",\"status\":\"ok\",\"backend\":\"embree\""
                  << ",\"denoiser\":\"" << lightbaker::PreferredDenoiser() << "\"}\n";
        return 0;
    }
    if (strcmp(command, "--inspect-glb") == 0 && argc == 3)
        return InspectGltf(argv[2]);
    if (strcmp(command, "--inspect-probe-volume") == 0 && argc == 3)
        return InspectProbeVolume(argv[2]);
    if (strcmp(command, "--generate-uv") == 0)
        return GenerateUvs(argc, argv);
    if (strcmp(command, "--validate-uv") == 0)
        return ValidateUvs(argc, argv);
    if (strcmp(command, "--bake") == 0)
        return BakeScene(argc, argv);
    if (strcmp(command, "--bake-probes") == 0)
        return BakeProbeScene(argc, argv);
#ifdef LIGHTBAKER_SURFACE_TRANSFER
    if (strcmp(command, "--bake-transfer") == 0 || strcmp(command, "--bake-surface") == 0)
    {
        const bool authored = strcmp(command, "--bake-surface") == 0;
        bool smooth_curves = false;
        bool cover_gaps = false;
        const char* layout = nullptr;
        lightbaker::transfer::Reflections reflections;
        const char* output = nullptr;
        const char* lighting = nullptr;
        const char* bindings = nullptr;
        uint32_t rays = 512;
        float spacing = 0;
        for (int i = 3; i < argc; ++i)
        {
            const char* flag = argv[i];
            if (authored && strcmp(flag, "--smooth-curves") == 0 && !smooth_curves)
            {
                smooth_curves = true;
                continue;
            }
            if (authored && strcmp(flag, "--fit-eyes") == 0 && !reflections.fit_eyes)
            {
                reflections.fit_eyes = true;
                continue;
            }
            if (authored && strcmp(flag, "--material-aware") == 0 && !reflections.material_aware)
            {
                reflections.material_aware = true;
                continue;
            }
            if (i + 1 >= argc)
            {
                PrintUsage(std::cerr);
                return 2;
            }
            const char* value = argv[++i];
            if (!*value) return 2;
            if (strcmp(flag, "--output") == 0 && !output)
                output = value;
            else if (authored && strcmp(flag, "--receiver-bindings") == 0 && !bindings)
                bindings = value;
            else if (authored && strcmp(flag, "--reflection-layout") == 0 && !layout)
                layout = value;
            else if (authored && strcmp(flag, "--reflection-output") == 0 && !reflections.output)
                reflections.output = value;
            else if (authored && strcmp(flag, "--polished-side") == 0 && !reflections.polished_side &&
                     ParseUnsigned(value, &reflections.polished_side) &&
                     (reflections.polished_side == 32 || reflections.polished_side == 64))
                continue;
            else if (authored && strcmp(flag, "--cover-gaps") == 0 && !cover_gaps &&
                     ParseUnsigned(value, &reflections.gap_budget) && reflections.gap_budget <= 7)
                cover_gaps = true;
            else if (authored)
            {
                PrintUsage(std::cerr);
                return 2;
            }
            else if (strcmp(flag, "--lighting") == 0 && !lighting)
                lighting = value;
            else if (strcmp(flag, "--rays") == 0 && ParseUnsigned(value, &rays))
                continue;
            else if (strcmp(flag, "--spacing") == 0 && ParseFloat(value, &spacing) && spacing > 0)
                continue;
            else
            {
                std::cerr << "Invalid transfer option: " << flag << "\n";
                return 2;
            }
        }
        std::error_code ec;
        auto same_path = [](const char* a, const char* b) {
            std::error_code ec;
            return a && b && (std::filesystem::equivalent(a, b, ec) ||
                std::filesystem::absolute(a).lexically_normal() == std::filesystem::absolute(b).lexically_normal());
        };
        if (argc < 5 || !output || same_path(output, argv[2]) || same_path(output, bindings) ||
            (layout && !reflections.output) ||
            (!layout && (reflections.polished_side || reflections.fit_eyes || reflections.material_aware || cover_gaps)) ||
            same_path(output, layout) || same_path(output, reflections.output) || same_path(bindings, reflections.output) ||
            (lighting && std::filesystem::equivalent(output, lighting, ec)) ||
            (rays != 128 && rays != 256 && rays != 512 && rays != 1024))
        {
            PrintUsage(std::cerr);
            return 2;
        }
        lightbaker::Error error = {};
        if ((layout && !lightbaker::transfer::ReadReflectionLayout(layout, reflections, &error)) ||
            !lightbaker::transfer::Bake(argv[2], output, rays, spacing, lighting, authored, bindings,
                                       smooth_curves, reflections.output ? &reflections : nullptr, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        return 0;
    }
#endif
    if (strcmp(command, "--bake-scene") == 0)
        return BakeProtoScene(argc, argv);

    std::cerr << "unknown command: " << command << "\n";
    PrintUsage(std::cerr);
    return 2;
}

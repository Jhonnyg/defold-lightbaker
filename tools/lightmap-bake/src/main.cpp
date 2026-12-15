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
#include "transfer.h"
#include <filesystem>
#endif
#include "denoiser.h"
#include "gltf_scene.h"
#include "proto_scene.h"
#include "probe_diagnostics.h"
#include "probe_sh.h"
#include "uv_atlas.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifndef LIGHTMAP_BAKE_VERSION
#define LIGHTMAP_BAKE_VERSION "0.0.0"
#endif

namespace
{
    const char* const TOOL_NAME = "lightmap-bake";
    const float DEGREES_TO_RADIANS = 0.01745329251994329577f;

    void PrintUsage(std::ostream& stream)
    {
        stream
            << "Usage:\n"
            << "  " << TOOL_NAME << " --help | --version | --self-test\n"
            << "  " << TOOL_NAME << " --inspect-glb <scene.glb>\n"
            << "  " << TOOL_NAME << " --generate-uv <input.glb> <output.glb> [--resolution N] [--padding N]\n"
            << "  " << TOOL_NAME << " --validate-uv <scene.glb> [--resolution N]\n"
            << "  " << TOOL_NAME << " --bake <scene.glb> --output <atlas.hdr> --preview <atlas.png> [options]\n"
            << "  " << TOOL_NAME << " --bake-probes <scene.glb|request.pb|request.textproto>\n"
            << "      --output <volume.probevol> --preview <slices.png> [--diagnostics <report.json>] [options]\n"
            << "  " << TOOL_NAME << " --inspect-probe-volume <volume.probevol>\n"
#ifdef LIGHTBAKER_SURFACE_TRANSFER
            << "  " << TOOL_NAME << " --bake-surface <level.surfacegirequest> --output <level.giz>\n"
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

    bool ParseUnsigned(const std::string& text, uint32_t* value)
    {
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);
        if (!end || *end != '\0' || parsed > 0xfffffffful)
            return false;
        *value = static_cast<uint32_t>(parsed);
        return true;
    }

    bool ParseFloat(const std::string& text, float* value)
    {
        char* end = nullptr;
        *value = std::strtof(text.c_str(), &end);
        return end && *end == '\0' && std::isfinite(*value);
    }

    bool ParseFloatList(const std::string& text, size_t expected, std::vector<float>* values)
    {
        values->clear();
        std::stringstream stream(text);
        std::string token;
        while (std::getline(stream, token, ','))
        {
            float value = 0.0f;
            if (!ParseFloat(token, &value))
                return false;
            values->push_back(value);
        }
        return values->size() == expected;
    }

    bool ParseUnsignedList(const std::string& text, size_t expected, std::vector<uint32_t>* values)
    {
        values->clear();
        std::stringstream stream(text);
        std::string token;
        while (std::getline(stream, token, ','))
        {
            uint32_t value = 0;
            if (!ParseUnsigned(token, &value))
                return false;
            values->push_back(value);
        }
        return values->size() == expected;
    }

    bool NeedValue(int index, int argc, const char* option)
    {
        if (index + 1 < argc)
            return true;
        std::cerr << option << " requires a value\n";
        return false;
    }

    int InspectGltf(const std::string& path)
    {
        lightbaker::Scene scene;
        std::string error;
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

    int InspectProbeVolume(const std::string& path)
    {
        lightbaker::ProbeVolumeSummary summary;
        std::string error;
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
            const std::string option(argv[index]);
            if ((option == "--resolution" || option == "--padding") && NeedValue(index, argc, option.c_str()))
            {
                uint32_t* destination = option == "--resolution" ? &resolution : &padding;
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
        std::string error;
        if (!lightbaker::GenerateLightmapUvs(argv[2], argv[3], resolution, padding, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "{\"status\":\"ok\",\"output\":\"" << argv[3]
                  << "\",\"resolution\":" << resolution << ",\"padding\":" << padding << "}\n";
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
            const std::string option(argv[index]);
            if (option == "--resolution" && NeedValue(index, argc, option.c_str()))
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
        std::string error;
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
        if (!validation.first_issue.empty())
            std::cout << ",\"first_issue\":\"" << validation.first_issue << "\"";
        std::cout << "}\n";
        return valid ? 0 : 1;
    }

    bool ParseLight(const std::string& option, const std::string& text, lightbaker::Light* light)
    {
        std::vector<float> values;
        if (option == "--ambient" && ParseFloatList(text, 4, &values))
        {
            light->type = lightbaker::LightType::Ambient;
            light->color = {values[0], values[1], values[2]};
            light->intensity = values[3];
            return true;
        }
        if (option == "--directional" && ParseFloatList(text, 7, &values))
        {
            light->type = lightbaker::LightType::Directional;
            light->direction = lightbaker::Normalize({values[0], values[1], values[2]});
            light->color = {values[3], values[4], values[5]};
            light->intensity = values[6];
            return true;
        }
        if (option == "--point" && ParseFloatList(text, 8, &values))
        {
            light->type = lightbaker::LightType::Point;
            light->position = {values[0], values[1], values[2]};
            light->color = {values[3], values[4], values[5]};
            light->intensity = values[6];
            light->range = values[7];
            return true;
        }
        if (option == "--spot" && ParseFloatList(text, 13, &values))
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

    int BakeScene(int argc, char** argv)
    {
        if (argc < 3)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        lightbaker::BakeOptions options;
        std::string output_path;
        std::string preview_path;
        std::vector<lightbaker::Light> lights;
        for (int index = 3; index < argc; ++index)
        {
            const std::string option(argv[index]);
            if (!NeedValue(index, argc, option.c_str()))
                return 2;
            const std::string value(argv[++index]);
            if (option == "--output")
                output_path = value;
            else if (option == "--preview")
                preview_path = value;
            else if (option == "--width" && !ParseUnsigned(value, &options.width))
                return 2;
            else if (option == "--height" && !ParseUnsigned(value, &options.height))
                return 2;
            else if (option == "--samples" && !ParseUnsigned(value, &options.samples))
                return 2;
            else if (option == "--bounces" && !ParseUnsigned(value, &options.bounces))
                return 2;
            else if (option == "--padding" && !ParseUnsigned(value, &options.padding))
                return 2;
            else if (option == "--seed" && !ParseUnsigned(value, &options.seed))
                return 2;
            else if (option == "--denoise-iterations" && !ParseUnsigned(value, &options.denoise_iterations))
                return 2;
            else if (option == "--firefly-clamp" && !ParseFloat(value, &options.firefly_clamp))
                return 2;
            else if (option == "--indirect-intensity" &&
                     !ParseFloat(value, &options.indirect_intensity))
                return 2;
            else if (option == "--indirect-saturation" &&
                     !ParseFloat(value, &options.indirect_saturation))
                return 2;
            else if (option == "--ambient" || option == "--directional" || option == "--point" || option == "--spot")
            {
                lightbaker::Light light;
                if (!ParseLight(option, value, &light))
                {
                    std::cerr << "invalid " << option << " specification\n";
                    return 2;
                }
                lights.push_back(light);
            }
            else if (option != "--output" && option != "--preview" &&
                     option != "--width" && option != "--height" && option != "--samples" &&
                     option != "--bounces" && option != "--padding" && option != "--seed" &&
                     option != "--denoise-iterations" && option != "--firefly-clamp" &&
                     option != "--indirect-intensity" && option != "--indirect-saturation")
            {
                std::cerr << "unknown bake option: " << option << "\n";
                return 2;
            }
        }
        if (output_path.empty() || preview_path.empty())
        {
            std::cerr << "--output and --preview are required\n";
            return 2;
        }
        if (lights.empty())
            AddDefaultLights(&lights);

        lightbaker::Scene scene;
        std::string error;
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
        std::cout
            << "{\"status\":\"ok\",\"triangles\":" << scene.triangles.size()
            << ",\"covered_texels\":" << result.covered_texels
            << ",\"overlap_texels\":" << result.overlap_texels
            << ",\"traced_rays\":" << result.traced_rays
            << ",\"denoiser\":\"" << result.denoiser << "\""
            << ",\"indirect_intensity\":" << options.indirect_intensity
            << ",\"indirect_saturation\":" << options.indirect_saturation
            << ",\"output\":\"" << output_path << "\",\"preview\":\"" << preview_path << "\"}\n";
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
        std::string output_path;
        std::string preview_path;
        std::string diagnostics_path;
        std::vector<lightbaker::Light> lights;
        bool has_bounds_min = false;
        bool has_bounds_max = false;
        bool has_grid = false;
        bool has_spacing = false;
        bool has_request_override = false;
        for (int index = 3; index < argc; ++index)
        {
            const std::string option(argv[index]);
            if (!NeedValue(index, argc, option.c_str()))
                return 2;
            const std::string value(argv[++index]);
            std::vector<float> floats;
            std::vector<uint32_t> integers;
            if (option == "--output")
                output_path = value;
            else if (option == "--preview")
                preview_path = value;
            else if (option == "--diagnostics")
                diagnostics_path = value;
            else if (option == "--bounds-min" && ParseFloatList(value, 3, &floats))
            {
                options.bounds_min = {floats[0], floats[1], floats[2]};
                has_bounds_min = true;
                has_request_override = true;
            }
            else if (option == "--bounds-max" && ParseFloatList(value, 3, &floats))
            {
                options.bounds_max = {floats[0], floats[1], floats[2]};
                has_bounds_max = true;
                has_request_override = true;
            }
            else if (option == "--grid" && ParseUnsignedList(value, 3, &integers))
            {
                options.count_x = integers[0];
                options.count_y = integers[1];
                options.count_z = integers[2];
                has_grid = true;
                has_request_override = true;
            }
            else if (option == "--spacing")
            {
                if (!ParseFloat(value, &options.cell_spacing))
                    return 2;
                options.count_x = 0;
                options.count_y = 0;
                options.count_z = 0;
                has_spacing = true;
                has_request_override = true;
            }
            else if (option == "--sh-order")
            {
                if (!ParseUnsigned(value, &options.sh_order) ||
                    (options.sh_order != 1 && options.sh_order != 2))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--margin")
            {
                if (!ParseFloat(value, &options.boundary_margin))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--minimum-clearance")
            {
                if (!ParseFloat(value, &options.minimum_clearance))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--classification-rays")
            {
                if (!ParseUnsigned(value, &options.classification_rays))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--backface-threshold")
            {
                if (!ParseFloat(value, &options.backface_threshold))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--relocate")
            {
                uint32_t enabled = 0;
                if (!ParseUnsigned(value, &enabled) || enabled > 1)
                    return 2;
                options.relocate_obstructed = enabled != 0;
                has_request_override = true;
            }
            else if (option == "--max-relocation")
            {
                if (!ParseFloat(value, &options.max_relocation_distance))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--relocation-attempts")
            {
                if (!ParseUnsigned(value, &options.relocation_attempts))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--repair-iterations")
            {
                if (!ParseUnsigned(value, &options.repair_iterations))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--filter-iterations")
            {
                if (!ParseUnsigned(value, &options.filter_iterations))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--filter-strength")
            {
                if (!ParseFloat(value, &options.filter_strength))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--variance-threshold")
            {
                if (!ParseFloat(value, &options.variance_warning_threshold))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--samples")
            {
                if (!ParseUnsigned(value, &options.samples))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--bounces")
            {
                if (!ParseUnsigned(value, &options.bounces))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--seed")
            {
                if (!ParseUnsigned(value, &options.seed))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--preview-scale" && !ParseUnsigned(value, &options.preview_scale))
                return 2;
            else if (option == "--firefly-clamp")
            {
                if (!ParseFloat(value, &options.firefly_clamp))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--indirect-intensity")
            {
                if (!ParseFloat(value, &options.indirect_intensity))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--indirect-saturation")
            {
                if (!ParseFloat(value, &options.indirect_saturation))
                    return 2;
                has_request_override = true;
            }
            else if (option == "--ambient" || option == "--directional" ||
                     option == "--point" || option == "--spot")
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
            else if (option == "--bounds-min" || option == "--bounds-max" ||
                     option == "--grid")
            {
                std::cerr << "invalid value for " << option << "\n";
                return 2;
            }
            else if (option != "--output" && option != "--preview" &&
                     option != "--diagnostics" &&
                     option != "--samples" && option != "--bounces" &&
                     option != "--seed" && option != "--preview-scale" &&
                     option != "--sh-order" &&
                     option != "--firefly-clamp" &&
                     option != "--indirect-intensity" &&
                     option != "--indirect-saturation" && option != "--spacing" &&
                     option != "--margin" && option != "--minimum-clearance" &&
                     option != "--classification-rays" &&
                     option != "--backface-threshold" && option != "--relocate" &&
                     option != "--max-relocation" &&
                     option != "--relocation-attempts" &&
                     option != "--repair-iterations" &&
                     option != "--filter-iterations" &&
                     option != "--filter-strength" &&
                     option != "--variance-threshold")
            {
                std::cerr << "unknown probe bake option: " << option << "\n";
                return 2;
            }
        }
        if (output_path.empty() || preview_path.empty())
        {
            std::cerr << "--output and --preview are required\n";
            return 2;
        }
        if (diagnostics_path.empty())
        {
            const size_t extension = output_path.rfind('.');
            diagnostics_path = (extension == std::string::npos
                ? output_path : output_path.substr(0, extension)) +
                "_diagnostics.json";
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
        std::string error;
        std::string source_collection(argv[2]);
        const std::string input_path(argv[2]);
        const bool gltf_input =
            (input_path.size() >= 5 && input_path.compare(input_path.size() - 5, 5, ".gltf") == 0) ||
            (input_path.size() >= 4 && input_path.compare(input_path.size() - 4, 4, ".glb") == 0);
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
            << ",\"output\":\"" << output_path << "\",\"preview\":\""
            << preview_path << "\",\"diagnostics\":\""
            << diagnostics_path << "\"}\n";
        return 0;
    }

    int BakeProtoScene(int argc, char** argv)
    {
        if (argc != 7)
        {
            PrintUsage(std::cerr);
            return 2;
        }
        std::string output_path;
        std::string preview_path;
        for (int index = 3; index < argc; index += 2)
        {
            const std::string option(argv[index]);
            const std::string value(argv[index + 1]);
            if (option == "--output")
                output_path = value;
            else if (option == "--preview")
                preview_path = value;
            else
            {
                std::cerr << "unknown bake-scene option: " << option << "\n";
                return 2;
            }
        }
        if (output_path.empty() || preview_path.empty())
        {
            std::cerr << "--output and --preview are required\n";
            return 2;
        }

        lightbaker::Scene scene;
        std::vector<lightbaker::Light> lights;
        lightbaker::BakeOptions options;
        std::string error;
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
        std::cout
            << "{\"status\":\"ok\",\"triangles\":" << scene.triangles.size()
            << ",\"covered_texels\":" << result.covered_texels
            << ",\"overlap_texels\":" << result.overlap_texels
            << ",\"traced_rays\":" << result.traced_rays
            << ",\"denoiser\":\"" << result.denoiser << "\""
            << ",\"indirect_intensity\":" << options.indirect_intensity
            << ",\"indirect_saturation\":" << options.indirect_saturation
            << ",\"output\":\"" << output_path << "\",\"preview\":\"" << preview_path << "\"}\n";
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
    const std::string command(argv[1]);
    if (command == "--help" || command == "-h")
    {
        PrintUsage(std::cout);
        return 0;
    }
    if (command == "--version")
    {
        std::cout << TOOL_NAME << " " << LIGHTMAP_BAKE_VERSION << "\n";
        return 0;
    }
    if (command == "--self-test")
    {
        const lightbaker::Vec3 normal = lightbaker::Normalize({0.0f, 2.0f, 0.0f});
        if (std::abs(normal.y - 1.0f) > 1.0e-6f)
            return 1;
        std::string error;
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
    if (command == "--inspect-glb" && argc == 3)
        return InspectGltf(argv[2]);
    if (command == "--inspect-probe-volume" && argc == 3)
        return InspectProbeVolume(argv[2]);
    if (command == "--generate-uv")
        return GenerateUvs(argc, argv);
    if (command == "--validate-uv")
        return ValidateUvs(argc, argv);
    if (command == "--bake")
        return BakeScene(argc, argv);
    if (command == "--bake-probes")
        return BakeProbeScene(argc, argv);
#ifdef LIGHTBAKER_SURFACE_TRANSFER
    if (command == "--bake-transfer" || command == "--bake-surface")
    {
        const bool authored = command == "--bake-surface";
        if (authored && (argc != 5 || std::string(argv[3]) != "--output"))
        {
            PrintUsage(std::cerr);
            return 2;
        }
        const char* output = nullptr;
        const char* lighting = nullptr;
        uint32_t rays = 512;
        float spacing = 0;
        for (int i = 3; i < argc; i += 2)
        {
            const std::string flag(argv[i]);
            if (i + 1 >= argc)
            {
                PrintUsage(std::cerr);
                return 2;
            }
            if (flag == "--output")
                output = argv[i+1];
            else if (flag == "--lighting" && !lighting && *argv[i+1])
                lighting = argv[i+1];
            else if (flag == "--rays" && ParseUnsigned(argv[i+1], &rays))
                continue;
            else if (flag == "--spacing" && ParseFloat(argv[i+1], &spacing) && spacing > 0)
                continue;
            else
            {
                std::cerr << "Invalid transfer option: " << flag << "\n";
                return 2;
            }
        }
        std::error_code ec;
        if (!output || !*output || std::filesystem::equivalent(output, argv[2], ec) ||
            (lighting && std::filesystem::equivalent(output, lighting, ec)) ||
            (rays != 128 && rays != 256 && rays != 512 && rays != 1024))
        {
            PrintUsage(std::cerr);
            return 2;
        }
        std::string error;
        if (!lightbaker::transfer::Bake(argv[2], output, rays, spacing, lighting, authored, &error))
        {
            std::cerr << error << "\n";
            return 1;
        }
        return 0;
    }
#endif
    if (command == "--bake-scene")
        return BakeProtoScene(argc, argv);

    std::cerr << "unknown command: " << command << "\n";
    PrintUsage(std::cerr);
    return 2;
}

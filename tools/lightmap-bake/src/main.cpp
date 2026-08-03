#include "baker.h"
#include "denoiser.h"
#include "gltf_scene.h"
#include "proto_scene.h"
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
            << "  " << TOOL_NAME << " --bake-scene <scene.pb> --output <atlas.hdr> --preview <atlas.png>\n"
            << "\nBake options:\n"
            << "  --width N --height N --samples N --bounces N --padding N --seed N\n"
            << "  --denoise-iterations N --firefly-clamp F\n"
            << "  --ambient r,g,b,intensity\n"
            << "  --directional dx,dy,dz,r,g,b,intensity\n"
            << "  --point x,y,z,r,g,b,intensity,range\n"
            << "  --spot x,y,z,dx,dy,dz,r,g,b,intensity,range,inner_deg,outer_deg\n"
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
                     option != "--denoise-iterations" && option != "--firefly-clamp")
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
        {
            lightbaker::Light ambient;
            ambient.type = lightbaker::LightType::Ambient;
            ambient.color = {1.0f, 1.0f, 1.0f};
            ambient.intensity = 0.04f;
            lights.push_back(ambient);
            lightbaker::Light directional;
            directional.type = lightbaker::LightType::Directional;
            directional.direction = lightbaker::Normalize({0.4f, -1.0f, -0.2f});
            directional.color = {1.0f, 0.95f, 0.9f};
            directional.intensity = 1.5f;
            lights.push_back(directional);
        }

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
            << ",\"output\":\"" << output_path << "\",\"preview\":\"" << preview_path << "\"}\n";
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
    if (command == "--generate-uv")
        return GenerateUvs(argc, argv);
    if (command == "--validate-uv")
        return ValidateUvs(argc, argv);
    if (command == "--bake")
        return BakeScene(argc, argv);
    if (command == "--bake-scene")
        return BakeProtoScene(argc, argv);

    std::cerr << "unknown command: " << command << "\n";
    PrintUsage(std::cerr);
    return 2;
}

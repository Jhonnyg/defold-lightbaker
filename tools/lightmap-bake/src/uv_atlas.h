#ifndef LIGHTBAKER_UV_ATLAS_H
#define LIGHTBAKER_UV_ATLAS_H

#include <cstdint>
#include <string>

namespace lightbaker
{
    struct UvValidationResult
    {
        uint32_t primitive_count = 0;
        uint32_t missing_uv_primitives = 0;
        uint32_t degenerate_triangles = 0;
        uint32_t overlap_cells = 0;
        std::string first_issue;
    };

    bool GenerateLightmapUvs(const std::string& input_path,
                             const std::string& output_path,
                             uint32_t resolution,
                             uint32_t padding,
                             std::string* error);
    bool ValidateLightmapUvs(const std::string& path,
                             uint32_t resolution,
                             UvValidationResult* result,
                             std::string* error);
}

#endif

#ifndef LIGHTBAKER_PROTO_SCENE_H
#define LIGHTBAKER_PROTO_SCENE_H

#include "scene.h"

#include <string>
#include <vector>

namespace lightbaker
{
    struct ProbeVolumeSummary
    {
        uint32_t format_version = 0;
        uint32_t grid_x = 0;
        uint32_t grid_y = 0;
        uint32_t grid_z = 0;
        uint32_t sh_order = 0;
        uint32_t probe_count = 0;
        uint32_t diagnostic_count = 0;
        uint64_t traced_rays = 0;
    };

    bool LoadBakeScene(const std::string& path,
                       Scene* scene,
                       std::vector<Light>* lights,
                       BakeOptions* options,
                       std::string* error);
    bool LoadProbeBakeRequest(const std::string& path,
                              Scene* scene,
                              std::vector<Light>* lights,
                              ProbeBakeOptions* options,
                              std::string* source_collection,
                              std::string* error);
    bool WriteProbeVolume(const std::string& path,
                          const ProbeBakeResult& result,
                          const std::string& source_collection,
                          std::string* error);
    bool ReadProbeVolumeSummary(const std::string& path,
                                ProbeVolumeSummary* summary,
                                std::string* error);
}

#endif

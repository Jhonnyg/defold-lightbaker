#ifndef LIGHTBAKER_BAKER_H
#define LIGHTBAKER_BAKER_H

#include "scene.h"

#include <string>
#include <vector>

namespace lightbaker
{
    bool Bake(const Scene& scene,
              const std::vector<Light>& lights,
              const BakeOptions& options,
              BakeResult* result,
              std::string* error);
    bool BakeProbes(const Scene& scene,
                    const std::vector<Light>& lights,
                    const ProbeBakeOptions& options,
                    ProbeBakeResult* result,
                    std::string* error);
    bool ShadowVisibilitySelfTest(std::string* error);
    bool WriteHdr(const std::string& path, const BakeResult& result, std::string* error);
    bool WritePreviewPng(const std::string& path, const BakeResult& result, std::string* error);
    bool WriteProbePreviewPng(const std::string& path, const ProbeBakeResult& result, std::string* error);
}

#endif

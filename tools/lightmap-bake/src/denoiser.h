#ifndef LIGHTBAKER_DENOISER_H
#define LIGHTBAKER_DENOISER_H

#include "scene.h"

#include <cstdint>
#include <string>
#include <vector>

namespace lightbaker
{
    const char* PreferredDenoiser();
    bool DenoiserSelfTest(std::string* error);
    bool DenoiseOidn(uint32_t width,
                     uint32_t height,
                     const std::vector<uint8_t>& valid,
                     std::vector<Vec3>* colors,
                     std::string* error);
}

#endif

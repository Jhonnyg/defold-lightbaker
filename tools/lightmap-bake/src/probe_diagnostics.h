#ifndef LIGHTBAKER_PROBE_DIAGNOSTICS_H
#define LIGHTBAKER_PROBE_DIAGNOSTICS_H

#include "scene.h"

#include <string>

namespace lightbaker
{
    bool WriteProbeDiagnosticsJson(const std::string& path,
                                   const ProbeBakeResult& result,
                                   const std::string& source_collection,
                                   std::string* error);
}

#endif

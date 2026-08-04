#ifndef LIGHTBAKER_PROBE_FILTER_H
#define LIGHTBAKER_PROBE_FILTER_H

#include "integrator.h"

#include <string>

namespace lightbaker
{
    bool RepairAndFilterProbeGrid(const SceneIntegrator& integrator,
                                  const ProbeBakeOptions& options,
                                  ProbeBakeResult* result,
                                  std::string* error);
}

#endif

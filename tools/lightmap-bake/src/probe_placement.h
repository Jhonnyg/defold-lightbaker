#ifndef LIGHTBAKER_PROBE_PLACEMENT_H
#define LIGHTBAKER_PROBE_PLACEMENT_H

#include "integrator.h"

#include <string>
#include <vector>

namespace lightbaker
{
    // Resolves either explicit dimensions or cell_spacing and derives the
    // scale-aware classification/relocation defaults.
    bool ResolveProbeBakeOptions(const ProbeBakeOptions& input,
                                 ProbeBakeOptions* resolved,
                                 std::string* error);

    // Emits X-fastest logical-grid samples, classifies their nominal position,
    // and deterministically relocates obstructed probes when enabled.
    bool PlaceProbeGrid(const Scene& scene,
                        const SceneIntegrator& integrator,
                        const ProbeBakeOptions& options,
                        std::vector<ProbeSample>* probes,
                        std::string* error);
}

#endif

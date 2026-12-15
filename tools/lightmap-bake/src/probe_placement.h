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

#ifndef LIGHTBAKER_PROBE_PLACEMENT_H
#define LIGHTBAKER_PROBE_PLACEMENT_H

#include "bake_text.h"

#include "integrator.h"

#include <vector>

namespace lightbaker
{
    // Resolves either explicit dimensions or cell_spacing and derives the
    // scale-aware classification/relocation defaults.
    bool ResolveProbeBakeOptions(const ProbeBakeOptions& input,
                                 ProbeBakeOptions* resolved,
                                 Error* error);

    // Emits X-fastest logical-grid samples, classifies their nominal position,
    // and deterministically relocates obstructed probes when enabled.
    bool PlaceProbeGrid(const Scene& scene,
                        const SceneIntegrator& integrator,
                        const ProbeBakeOptions& options,
                        std::vector<ProbeSample>* probes,
                        Error* error);
}

#endif

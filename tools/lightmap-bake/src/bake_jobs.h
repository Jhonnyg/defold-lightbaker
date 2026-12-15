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

#ifndef LIGHTBAKER_BAKE_JOBS_H
#define LIGHTBAKER_BAKE_JOBS_H

#include <stdint.h>

namespace lightbaker
{
    // One job owns a row, probe or patch. Seed from its index so the output
    // stays the same regardless of worker count or completion order.
    typedef uint64_t (*BakeJob)(const void* context, uint32_t index);

    // Block until all jobs finish and return the sum of their ray counts.
    // Run each index exactly once and join the workers. Returns the sum of job results.
    // The shared context must remain valid until this function returns.
    uint64_t RunBakeJobs(const char* name, BakeJob job, const void* context, uint32_t count, uint32_t jobs_per_worker);
}

#endif

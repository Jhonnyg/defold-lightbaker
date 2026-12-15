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

#include "runtime_ddf_compat.h"

#include <stdio.h>
#include <string.h>

// Capture the exact wire data passed to Defold without linking a game engine.
static const void* g_Original;
static const void* g_Expected;
static uint32_t g_ExpectedSize;

dmDDF::Result dmDDF::LoadMessage(const void* bytes, uint32_t size, const Descriptor*, void**)
{
    if (!g_Expected || size != g_ExpectedSize || memcmp(bytes, g_Expected, size) != 0)
    {
        return RESULT_INTERNAL_ERROR;
    }

    if (g_Original == g_Expected && bytes != g_Original)
    {
        return RESULT_INTERNAL_ERROR;
    }

    return RESULT_OK;
}

namespace dmLightbaker
{
    static bool Check(const uint8_t* input, uint32_t size, const uint8_t* expected, uint32_t expected_size)
    {
        const RuntimeDDFScalarField fields[] = { { 1, RUNTIME_DDF_FIXED32 }, { 2, RUNTIME_DDF_VARINT } };
        const RuntimeDDFSchema child = { fields, 2, 0, 0 };
        const RuntimeDDFMessageField nested = { 3, &child };
        const RuntimeDDFSchema schema = { fields, 2, &nested, 1 };
        g_Original = input;
        g_Expected = expected;
        g_ExpectedSize = expected_size;
        void* message = 0;
        dmDDF::Result result = LoadRuntimeDDF(input, size, 0, &schema, &message);
        return result == (expected ? dmDDF::RESULT_OK : dmDDF::RESULT_WIRE_FORMAT_ERROR);
    }

    // Current probe bricks and unknown fields should pass through without a copy.
    static bool TestUnpacked()
    {
        const uint8_t bytes[] = { 13, 1, 2, 3, 4, 16, 5, 26, 2, 16, 1, 34, 3, 0, 1, 2 };
        return Check(bytes, sizeof(bytes), bytes, sizeof(bytes));
    }

    // Expand packed scalars and update the enclosing length without losing adjacent fields.
    static bool TestLegacy()
    {
        const uint8_t packed[] = { 32, 9, 26, 10, 10, 8, 1, 2, 3, 4, 5, 6, 7, 8, 18, 4, 1, 128, 1, 2, 32, 8 };
        const uint8_t expected[] = { 32, 9, 26, 10, 13, 1, 2, 3, 4, 13, 5, 6, 7, 8, 16, 1, 16, 128, 1, 16, 2, 32, 8 };
        const uint8_t nested[] = { 26, 6, 10, 4, 1, 2, 3, 4 };
        const uint8_t shorter[] = { 26, 5, 13, 1, 2, 3, 4 };
        return Check(packed, sizeof(packed), expected, sizeof(expected)) &&
               Check(nested, sizeof(nested), shorter, sizeof(shorter));
    }

    // A corrupt prefix or incomplete packed item must fail before dmDDF::LoadMessage.
    static bool TestTruncated()
    {
        const uint8_t fixed[] = { 10, 3, 1, 2, 3 };
        const uint8_t varint[] = { 18, 1, 128 };
        const uint8_t nested[] = { 26, 1, 13 };
        const uint8_t length[] = { 34, 3, 0 };
        return Check(fixed, sizeof(fixed), 0, 0) && Check(varint, sizeof(varint), 0, 0) &&
               Check(nested, sizeof(nested), 0, 0) && Check(length, sizeof(length), 0, 0);
    }

}

int main()
{
    if (!dmLightbaker::TestUnpacked() || !dmLightbaker::TestLegacy() || !dmLightbaker::TestTruncated())
    {
        fprintf(stderr, "Runtime DDF compatibility check failed.\n");
        return 1;
    }

    return 0;
}

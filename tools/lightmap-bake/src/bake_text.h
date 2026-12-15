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

#ifndef LIGHTBAKER_BAKE_TEXT_H
#define LIGHTBAKER_BAKE_TEXT_H

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace lightbaker
{
    // Callers own the null-terminated buffers. Only a diagnostic may be truncated.
    typedef char Error[2048];
    typedef char ResourcePath[4096];

    // Report failure without allocating or taking ownership of the input strings.
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    inline void SetError(Error* error, const char* format, ...)
    {
        va_list args;
        va_start(args, format);
        vsnprintf(*error, sizeof(*error), format, args);
        va_end(args);
    }

    // Test a case-sensitive file suffix without constructing a substring.
    inline bool HasSuffix(const char* path, const char* suffix)
    {
        size_t length = strlen(path);
        size_t n = strlen(suffix);
        return length >= n && memcmp(path + length - n, suffix, n) == 0;
    }
}

#endif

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

#include <dmsdk/dlib/array.h>
#include <dmsdk/dlib/math.h>

namespace dmLightbaker
{
    static bool ReadVarint(
        const uint8_t* input,
        uint32_t size,
        uint32_t* cursor,
        uint64_t* value)
    {
        uint64_t result = 0;
        for (uint32_t shift = 0; shift < 70 && *cursor < size; shift += 7)
        {
            const uint8_t byte = input[(*cursor)++];
            if (shift == 63 && byte > 1)
            {
                return false;
            }

            result |= (uint64_t) (byte & 0x7f) << shift;
            if ((byte & 0x80) == 0)
            {
                *value = result;
                return true;
            }
        }

        return false;
    }

    static const RuntimeDDFScalarField* FindScalar(
        const RuntimeDDFSchema* schema,
        uint32_t number)
    {
        for (uint32_t index = 0; index < schema->m_ScalarFieldCount; ++index)
        {
            if (schema->m_ScalarFields[index].m_Number == number)
            {
                return &schema->m_ScalarFields[index];
            }
        }

        return 0;
    }

    static const RuntimeDDFSchema* FindMessage(
        const RuntimeDDFSchema* schema,
        uint32_t number)
    {
        for (uint32_t index = 0; index < schema->m_MessageFieldCount; ++index)
        {
            if (schema->m_MessageFields[index].m_Number == number)
            {
                return schema->m_MessageFields[index].m_Schema;
            }
        }

        return 0;
    }

    // Only legacy packs need scratch space. Keep the original byte stream for
    // current files, including large visibility textures and unknown fields.
    static bool Append(dmArray<uint8_t>& output, const uint8_t* bytes, uint32_t count)
    {
        if (count > UINT32_MAX - output.Size())
        {
            return false;
        }

        if (count > output.Remaining())
        {
            const uint32_t required = output.Size() + count;
            const uint32_t growth = dmMath::Max(64u, output.Capacity() / 2);
            const uint32_t capacity = output.Capacity() + dmMath::Min(growth, UINT32_MAX - output.Capacity());
            output.SetCapacity(dmMath::Max(required, capacity));
        }

        if (count)
        {
            output.PushArray(bytes, count);
        }

        return true;
    }

    static bool AppendVarint(dmArray<uint8_t>& output, uint32_t value)
    {
        uint8_t bytes[5];
        uint32_t count = 0;
        while (value >= 0x80)
        {
            bytes[count++] = (uint8_t)((value & 0x7f) | 0x80);
            value >>= 7;
        }

        bytes[count++] = (uint8_t)value;
        return Append(output, bytes, count);
    }

    static bool UnpackScalars(const RuntimeDDFScalarField& field, const uint8_t* input, uint32_t size, dmArray<uint8_t>& output)
    {
        const bool fixed = field.m_Encoding == RUNTIME_DDF_FIXED32;
        const uint32_t tag = (field.m_Number << 3) | (fixed ? 5 : 0);
        if (fixed && size % 4 != 0)
        {
            return false;
        }

        uint32_t cursor = 0;
        while (cursor < size)
        {
            const uint32_t start = cursor;
            uint64_t ignored;
            if (fixed)
            {
                cursor += 4;
            }
            else if (!ReadVarint(input, size, &cursor, &ignored))
            {
                return false;
            }

            if (!AppendVarint(output, tag) || !Append(output, input + start, cursor - start))
            {
                return false;
            }
        }

        return true;
    }

    static bool NormalizeMessage(const uint8_t* input, uint32_t size, const RuntimeDDFSchema& schema,
                                 dmArray<uint8_t>& output, bool& changed)
    {
        uint32_t cursor = 0;
        uint32_t copy_start = 0;
        changed = false;
        while (cursor < size)
        {
            const uint32_t start = cursor;
            uint64_t tag;
            if (!ReadVarint(input, size, &cursor, &tag) || tag < 8 || tag > UINT32_MAX)
            {
                return false;
            }

            const uint32_t wire_type = tag & 7;
            if (wire_type == 0)
            {
                uint64_t ignored;
                if (!ReadVarint(input, size, &cursor, &ignored))
                {
                    return false;
                }

                continue;
            }

            if (wire_type == 1 || wire_type == 5)
            {
                const uint32_t width = wire_type == 1 ? 8 : 4;
                if (width > size - cursor)
                {
                    return false;
                }

                cursor += width;
                continue;
            }

            // Only length-delimited fields can be packed or nested.
            uint64_t length;
            if (wire_type != 2 || !ReadVarint(input, size, &cursor, &length) || length > size - cursor)
            {
                return false;
            }

            const uint8_t* payload = input + cursor;
            cursor += (uint32_t)length;
            const uint32_t number = (uint32_t)(tag >> 3);
            const RuntimeDDFScalarField* field = FindScalar(&schema, number);
            if (field)
            {
                if (!Append(output, input + copy_start, start - copy_start) ||
                    !UnpackScalars(*field, payload, (uint32_t)length, output))
                {
                    return false;
                }
            }
            else
            {
                const RuntimeDDFSchema* child = FindMessage(&schema, number);
                if (!child)
                {
                    continue;
                }

                dmArray<uint8_t> nested;
                bool child_changed;
                if (!NormalizeMessage(payload, (uint32_t)length, *child, nested, child_changed))
                {
                    return false;
                }

                if (!child_changed)
                {
                    continue;
                }

                if (!Append(output, input + copy_start, start - copy_start) ||
                    !AppendVarint(output, (uint32_t)tag) || !AppendVarint(output, nested.Size()) ||
                    !Append(output, nested.Begin(), nested.Size()))
                {
                    return false;
                }
            }

            copy_start = cursor;
            changed = true;
        }

        return !changed || Append(output, input + copy_start, size - copy_start);
    }

    dmDDF::Result LoadRuntimeDDF(const void* buffer, uint32_t buffer_size, const dmDDF::Descriptor* descriptor,
                                 const RuntimeDDFSchema* schema, void** message)
    {
        dmArray<uint8_t> normalized;
        bool changed;
        if (!buffer || !buffer_size || !NormalizeMessage((const uint8_t*)buffer, buffer_size, *schema, normalized, changed))
        {
            return dmDDF::RESULT_WIRE_FORMAT_ERROR;
        }

        if (changed)
        {
            if (normalized.Empty())
            {
                return dmDDF::RESULT_WIRE_FORMAT_ERROR;
            }

            buffer = normalized.Begin();
            buffer_size = normalized.Size();
        }

        return dmDDF::LoadMessage(buffer, buffer_size, descriptor, message);
    }

}

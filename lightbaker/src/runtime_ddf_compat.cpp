#include "runtime_ddf_compat.h"

#include <stddef.h>
#include <vector>

namespace dmLightbaker
{
    static bool ReadVarint(
            const uint8_t* input,
            size_t size,
            size_t* cursor,
            uint64_t* value)
    {
        uint64_t result = 0;
        for (uint32_t shift = 0; shift < 70 && *cursor < size; shift += 7)
        {
            const uint8_t byte = input[(*cursor)++];
            if (shift == 63 && byte > 1)
                return false;
            result |= (uint64_t) (byte & 0x7f) << shift;
            if ((byte & 0x80) == 0)
            {
                *value = result;
                return true;
            }
        }
        return false;
    }

    static void AppendVarint(uint64_t value, std::vector<uint8_t>* output)
    {
        while (value >= 0x80)
        {
            output->push_back((uint8_t) ((value & 0x7f) | 0x80));
            value >>= 7;
        }
        output->push_back((uint8_t) value);
    }

    static void AppendBytes(
            const uint8_t* bytes,
            size_t count,
            std::vector<uint8_t>* output)
    {
        output->insert(output->end(), bytes, bytes + count);
    }

    static const RuntimeDDFScalarField* FindScalar(
            const RuntimeDDFSchema* schema,
            uint32_t number)
    {
        for (uint32_t index = 0; index < schema->m_ScalarFieldCount; ++index)
        {
            if (schema->m_ScalarFields[index].m_Number == number)
                return &schema->m_ScalarFields[index];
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
                return schema->m_MessageFields[index].m_Schema;
        }
        return 0;
    }

    static bool NormalizeMessage(
            const uint8_t* input,
            size_t size,
            const RuntimeDDFSchema* schema,
            std::vector<uint8_t>* output)
    {
        size_t cursor = 0;
        while (cursor < size)
        {
            uint64_t tag = 0;
            if (!ReadVarint(input, size, &cursor, &tag) || tag == 0)
                return false;
            const uint32_t number = (uint32_t) (tag >> 3);
            const uint32_t wire_type = (uint32_t) (tag & 7);

            if (wire_type == 0)
            {
                const size_t value_start = cursor;
                uint64_t ignored = 0;
                if (!ReadVarint(input, size, &cursor, &ignored))
                    return false;
                AppendVarint(tag, output);
                AppendBytes(input + value_start, cursor - value_start, output);
            }
            else if (wire_type == 1 || wire_type == 5)
            {
                const size_t width = wire_type == 1 ? 8 : 4;
                if (cursor + width > size)
                    return false;
                AppendVarint(tag, output);
                AppendBytes(input + cursor, width, output);
                cursor += width;
            }
            else if (wire_type == 2)
            {
                uint64_t length64 = 0;
                if (!ReadVarint(input, size, &cursor, &length64) ||
                    length64 > size - cursor)
                {
                    return false;
                }
                const size_t length = (size_t) length64;
                const uint8_t* payload = input + cursor;
                cursor += length;

                const RuntimeDDFScalarField* scalar = FindScalar(schema, number);
                if (scalar && scalar->m_Encoding == RUNTIME_DDF_FIXED32)
                {
                    if ((length & 3) != 0)
                        return false;
                    for (size_t offset = 0; offset < length; offset += 4)
                    {
                        AppendVarint(((uint64_t) number << 3) | 5, output);
                        AppendBytes(payload + offset, 4, output);
                    }
                }
                else if (scalar && scalar->m_Encoding == RUNTIME_DDF_VARINT)
                {
                    size_t packed_cursor = 0;
                    while (packed_cursor < length)
                    {
                        const size_t value_start = packed_cursor;
                        uint64_t ignored = 0;
                        if (!ReadVarint(
                                payload, length, &packed_cursor, &ignored))
                        {
                            return false;
                        }
                        AppendVarint((uint64_t) number << 3, output);
                        AppendBytes(
                                payload + value_start,
                                packed_cursor - value_start,
                                output);
                    }
                }
                else
                {
                    const RuntimeDDFSchema* child = FindMessage(schema, number);
                    if (child)
                    {
                        std::vector<uint8_t> normalized_child;
                        if (!NormalizeMessage(
                                payload, length, child, &normalized_child))
                        {
                            return false;
                        }
                        AppendVarint(tag, output);
                        AppendVarint(normalized_child.size(), output);
                        if (!normalized_child.empty())
                        {
                            AppendBytes(
                                    &normalized_child[0],
                                    normalized_child.size(),
                                    output);
                        }
                    }
                    else
                    {
                        AppendVarint(tag, output);
                        AppendVarint(length, output);
                        AppendBytes(payload, length, output);
                    }
                }
            }
            else
            {
                // Groups are not used by the runtime schemas.
                return false;
            }
        }
        return true;
    }

    dmDDF::Result LoadRuntimeDDF(
            const void* buffer,
            uint32_t buffer_size,
            const dmDDF::Descriptor* descriptor,
            const RuntimeDDFSchema* schema,
            void** message)
    {
        std::vector<uint8_t> normalized;
        normalized.reserve(buffer_size);
        if (!NormalizeMessage(
                (const uint8_t*) buffer,
                buffer_size,
                schema,
                &normalized) || normalized.empty())
        {
            return dmDDF::RESULT_WIRE_FORMAT_ERROR;
        }
        return dmDDF::LoadMessage(
                &normalized[0],
                (uint32_t) normalized.size(),
                descriptor,
                message);
    }
}

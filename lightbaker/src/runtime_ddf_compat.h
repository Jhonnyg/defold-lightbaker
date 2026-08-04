#ifndef LIGHTBAKER_RUNTIME_DDF_COMPAT_H
#define LIGHTBAKER_RUNTIME_DDF_COMPAT_H

#include <dmsdk/ddf/ddf.h>

#include <stdint.h>

namespace dmLightbaker
{
    enum RuntimeDDFScalarEncoding
    {
        RUNTIME_DDF_FIXED32,
        RUNTIME_DDF_VARINT,
    };

    struct RuntimeDDFSchema;

    struct RuntimeDDFScalarField
    {
        uint32_t m_Number;
        RuntimeDDFScalarEncoding m_Encoding;
    };

    struct RuntimeDDFMessageField
    {
        uint32_t m_Number;
        const RuntimeDDFSchema* m_Schema;
    };

    struct RuntimeDDFSchema
    {
        const RuntimeDDFScalarField* m_ScalarFields;
        uint32_t m_ScalarFieldCount;
        const RuntimeDDFMessageField* m_MessageFields;
        uint32_t m_MessageFieldCount;
    };

    // dmDDF accepts only the unpacked protobuf representation of repeated
    // scalars. Normalize packed legacy payloads before decoding while leaving
    // current unpacked payloads and unknown fields wire-compatible.
    dmDDF::Result LoadRuntimeDDF(
            const void* buffer,
            uint32_t buffer_size,
            const dmDDF::Descriptor* descriptor,
            const RuntimeDDFSchema* schema,
            void** message);
}

#endif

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

package com.defold.extension.pipeline;

import com.defold.lightbaker.proto.LightbakerDDF.SurfaceGIDesc;
import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.fs.IResource;
import com.dynamo.proto.DdfStruct.Struct;
import com.dynamo.proto.DdfStruct.Value;
import com.google.protobuf.Descriptors.FieldDescriptor;
import com.google.protobuf.Message;

/**
 * Source format boundary shared by Bob and the editor. Both consume the original
 * typed descriptors. The native request and compiled resources have independent
 * versions and never need to understand an authoring migration.
 */
public final class BakeAuthoring {
    private BakeAuthoring() {}

    private static final int LIGHTMAP_VERSION = 1;
    public static final int PROBE_VERSION = 1;
    private static final int SURFACE_VERSION = 2;

    // These are the only controls moved to the dynamic payload in v2. Keep the
    // v1 field numbers, names and defaults forever, including on omitted fields.
    private static final String[] SURFACE_KEYS = {
        "transfer_rays", "fixed_rays", "smooth_falloff", "exposed_receivers", "distant_bounce"
    };

    private static void requireVersion(String extension, int actual, int latest) {
        if (actual < 1 || actual > latest) {
            throw new IllegalArgumentException("Unsupported " + extension + " format_version "
                    + Integer.toUnsignedString(actual) + ". This Lightbaker supports "
                    + (latest == 1 ? "version 1" : "versions 1 to " + latest)
                    + ". Check the source version or update Lightbaker.");
        }
    }

    /** Normalize a parsed source for the form, without modifying the input or writing a file. */
    public static Message read(Message source) {
        if (source instanceof LightmapDesc) {
            requireVersion(".lightmap", ((LightmapDesc) source).getFormatVersion(), LIGHTMAP_VERSION);
        } else if (source instanceof ProbeVolumeDesc) {
            requireVersion(".probevolume", ((ProbeVolumeDesc) source).getFormatVersion(), PROBE_VERSION);
        } else if (source instanceof SurfaceGIDesc) {
            return readSurface((SurfaceGIDesc) source);
        } else {
            throw new IllegalArgumentException("Expected a Lightbaker authoring descriptor");
        }
        return source;
    }

    /** Refuse an incomplete bake if a newer editor wrote controls this baker cannot evaluate. */
    static <T extends Message> T forBake(IResource owner, T source) throws CompileExceptionError {
        try {
            Message normalized = read(source);
            if (normalized instanceof SurfaceGIDesc) {
                Struct extra = ((SurfaceGIDesc) normalized).getSettings();
                if (extra.getFieldsCount() != 0) {
                    throw new IllegalArgumentException("Unknown .surfacegi settings: "
                            + String.join(", ", extra.getFieldsMap().keySet())
                            + ". Check spelling or update Lightbaker before baking.");
                }
            }
            // read() normalizes in the same schema as the source.
            @SuppressWarnings("unchecked")
            T result = (T) normalized;
            return result;
        } catch (IllegalArgumentException e) {
            throw new CompileExceptionError(owner, 0, e.getMessage(), e);
        }
    }

    private static SurfaceGIDesc readSurface(SurfaceGIDesc source) {
        requireVersion(".surfacegi", source.getFormatVersion(), SURFACE_VERSION);
        if (source.getFormatVersion() == 1) {
            if (source.hasSettings()) {
                throw new IllegalArgumentException(".surfacegi settings require format_version 2");
            }
            return source;
        }

        // Preserve unrecognized keys on form edits. Only the five known controls
        // are unpacked. This also keeps false and zero distinct from absence.
        SurfaceGIDesc.Builder typed = source.toBuilder().setFormatVersion(1).clearSettings();
        Struct.Builder extra = source.getSettings().toBuilder();
        for (String key : SURFACE_KEYS) {
            FieldDescriptor field = SurfaceGIDesc.getDescriptor().findFieldByName(key);
            if (source.hasField(field)) {
                throw new IllegalArgumentException("Move " + key + " into settings for .surfacegi version 2");
            }
            Value value = extra.getFieldsMap().get(key);
            if (value != null) {
                typed.setField(field, decode(field, value));
                extra.removeFields(key);
            }
        }
        if (extra.getFieldsCount() != 0) typed.setSettings(extra);
        return typed.build();
    }

    private static Object decode(FieldDescriptor field, Value value) {
        if (field.getJavaType() == FieldDescriptor.JavaType.BOOLEAN) {
            if (value.getKindCase() != Value.KindCase.BOOL) {
                throw new IllegalArgumentException("Expected a boolean for settings." + field.getName());
            }
            return value.getBool();
        }
        double n = value.getNumber();
        if (value.getKindCase() != Value.KindCase.NUMBER || !(n >= 0 && n <= 0xffffffffL) || n != Math.rint(n)) {
            throw new IllegalArgumentException("Expected an unsigned integer for settings." + field.getName());
        }
        return (int) (long) n;
    }

    /** Convert the typed form to the current source representation on an explicit save. */
    public static SurfaceGIDesc writeSurface(SurfaceGIDesc typed) {
        requireVersion(".surfacegi form", typed.getFormatVersion(), 1);
        SurfaceGIDesc.Builder source = typed.toBuilder().setFormatVersion(SURFACE_VERSION).clearSettings();
        Struct.Builder settings = typed.getSettings().toBuilder();
        for (String key : SURFACE_KEYS) {
            FieldDescriptor field = SurfaceGIDesc.getDescriptor().findFieldByName(key);
            if (settings.containsFields(key)) {
                throw new IllegalArgumentException("Duplicate .surfacegi setting: " + key);
            }
            if (typed.hasField(field)) {
                Value.Builder value = Value.newBuilder();
                if (field.getJavaType() == FieldDescriptor.JavaType.BOOLEAN) {
                    value.setBool((Boolean) typed.getField(field));
                } else {
                    value.setNumber(Integer.toUnsignedLong((Integer) typed.getField(field)));
                }
                settings.putFields(key, value.build());
                source.clearField(field);
            }
        }
        if (settings.getFieldsCount() != 0) source.setSettings(settings);
        return source.build();
    }
}

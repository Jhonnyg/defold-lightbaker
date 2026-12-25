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
import com.google.protobuf.Descriptors.Descriptor;
import com.google.protobuf.Descriptors.FieldDescriptor;
import com.google.protobuf.Message;

/**
 * Source format boundary shared by Bob and the editor. Both consume the original
 * typed descriptors. The native request and compiled resources have independent
 * versions and never need to understand an authoring migration.
 */
public final class BakeAuthoring {
    private BakeAuthoring() {}

    static final int TYPED_VERSION = 1;
    public static final int PROBE_VERSION = 2;

    // Only the listed controls migrate. A new field in the native schema cannot
    // silently become a source option. Keep the v1 fields and defaults intact.
    private static final Format LIGHTMAP = new Format(".lightmap", 2, LightmapDesc.getDescriptor(),
            "bake_options", "bake",
            "samples_per_texel", "max_bounces", "random_seed", "denoise_iterations",
            "firefly_clamp", "indirect_intensity", "indirect_saturation");

    private static final Format PROBE = new Format(".probevolume", PROBE_VERSION, ProbeVolumeDesc.getDescriptor(),
            "bake_options", "settings",
            "samples_per_probe", "max_bounces", "random_seed", "firefly_clamp",
            "minimum_clearance", "classification_rays", "backface_threshold", "relocate_obstructed",
            "max_relocation_distance", "relocation_attempts", "repair_iterations", "filter_iterations",
            "filter_strength", "variance_warning_threshold", "indirect_intensity", "indirect_saturation",
            "exclude_direct_emission");

    private static final Format SURFACE = new Format(".surfacegi", 2, SurfaceGIDesc.getDescriptor(),
            "settings", null,
            "transfer_rays", "fixed_rays", "smooth_falloff", "exposed_receivers", "distant_bounce",
            "bake_reflections", "reflection_resolution", "reflection_gap_budget",
            "fit_reflection_probes", "material_aware_reflections", "hybrid_reflections");

    private static final class Format {
        final String extension;
        final int version;
        final FieldDescriptor formatVersion;
        final FieldDescriptor options;
        final FieldDescriptor group;
        final FieldDescriptor[] controls;

        Format(String extension, int version, Descriptor root, String options, String group, String... keys) {
            this.extension = extension;
            this.version = version;
            this.formatVersion = root.findFieldByName("format_version");
            this.options = root.findFieldByName(options);
            this.group = group == null ? null : root.findFieldByName(group);
            Descriptor typed = this.group == null ? root : this.group.getMessageType();
            controls = new FieldDescriptor[keys.length];
            for (int i = 0; i < keys.length; ++i) {
                controls[i] = typed.findFieldByName(keys[i]);
                if (controls[i] == null) throw new IllegalStateException("Missing " + extension + " field " + keys[i]);
            }
        }

        Struct options(Message source) {
            return (Struct) source.getField(options);
        }

        Message controls(Message source) {
            return group == null ? source : (Message) source.getField(group);
        }

        Message.Builder controls(Message.Builder target) {
            return group == null ? target : target.getFieldBuilder(group);
        }
    }

    private static Format format(Message source) {
        if (source instanceof LightmapDesc) return LIGHTMAP;
        if (source instanceof ProbeVolumeDesc) return PROBE;
        if (source instanceof SurfaceGIDesc) return SURFACE;
        throw new IllegalArgumentException("Expected a Lightbaker authoring descriptor");
    }

    /** Normalize a parsed source for the form, without modifying the input or writing a file. */
    public static Message read(Message source) {
        Format format = format(source);
        int version = (Integer) source.getField(format.formatVersion);
        if (version < 1 || version > format.version) {
            throw new IllegalArgumentException("Unsupported " + format.extension + " format_version "
                    + Integer.toUnsignedString(version) + ". This Lightbaker supports versions 1 to "
                    + format.version + ". Check the source version or update Lightbaker.");
        }
        if (version == TYPED_VERSION) {
            if (source.hasField(format.options)) {
                throw new IllegalArgumentException(format.extension + " " + format.options.getName()
                        + " requires format_version 2");
            }
            return source;
        }

        Message.Builder typed = source.toBuilder().setField(format.formatVersion, TYPED_VERSION)
                .clearField(format.options);
        Message original = format.controls(source);
        Struct.Builder extra = format.options(source).toBuilder();
        for (FieldDescriptor field : format.controls) {
            String key = field.getName();
            if (original.hasField(field)) {
                throw new IllegalArgumentException("Move " + key + " into " + format.options.getName()
                        + " for " + format.extension + " version 2");
            }
            Value value = extra.getFieldsMap().get(key);
            if (value != null) {
                format.controls(typed).setField(field, decode(field, value));
                extra.removeFields(key);
            }
        }
        // Unrecognized keys survive form edits. They never reach a native request.
        if (extra.getFieldsCount() != 0) typed.setField(format.options, extra.build());
        return typed.build();
    }

    /** Refuse an incomplete bake if a newer editor wrote controls this baker cannot evaluate. */
    static <T extends Message> T forBake(IResource owner, T source) throws CompileExceptionError {
        try {
            Message normalized = read(source);
            Format format = format(source);
            Struct extra = format.options(normalized);
            if (extra.getFieldsCount() != 0) {
                throw new IllegalArgumentException("Unknown " + format.extension + " settings: "
                        + String.join(", ", extra.getFieldsMap().keySet())
                        + ". Check spelling or update Lightbaker before baking.");
            }
            // read() normalizes in the same schema as the source.
            @SuppressWarnings("unchecked")
            T result = (T) normalized;
            return result;
        } catch (IllegalArgumentException e) {
            throw new CompileExceptionError(owner, 0, e.getMessage(), e);
        }
    }

    private static Object decode(FieldDescriptor field, Value value) {
        double n = value.getNumber();
        switch (field.getType()) {
            case BOOL:
                if (value.getKindCase() != Value.KindCase.BOOL) {
                    throw new IllegalArgumentException("Expected a boolean for " + field.getName());
                }
                return value.getBool();
            case UINT32:
                if (value.getKindCase() != Value.KindCase.NUMBER || n < 0 || n > 0xffffffffL || n != Math.rint(n)) {
                    throw new IllegalArgumentException("Expected an unsigned integer for " + field.getName());
                }
                return (int) (long) n;
            case FLOAT:
                float f = (float) n;
                if (value.getKindCase() != Value.KindCase.NUMBER || !Float.isFinite(f) || (n != 0 && f == 0)) {
                    throw new IllegalArgumentException("Expected a finite float for " + field.getName());
                }
                return f;
            default:
                throw new IllegalStateException("Unsupported bake control " + field.getFullName());
        }
    }

    private static Value encode(FieldDescriptor field, Object setting) {
        Value.Builder value = Value.newBuilder();
        switch (field.getType()) {
            case BOOL:
                return value.setBool((Boolean) setting).build();
            case UINT32:
                return value.setNumber(Integer.toUnsignedLong((Integer) setting)).build();
            case FLOAT:
                if (!Float.isFinite((Float) setting)) {
                    throw new IllegalArgumentException("Expected a finite float for " + field.getName());
                }
                // Keep 0.35 readable in the double-valued Data map and round-trip the exact float.
                return value.setNumber(Double.parseDouble(setting.toString())).build();
            default:
                throw new IllegalStateException("Unsupported bake control " + field.getFullName());
        }
    }

    /** Convert the typed form to the current source representation on an explicit save. */
    public static Message write(Message typed) {
        Format format = format(typed);
        if ((Integer) typed.getField(format.formatVersion) != TYPED_VERSION) {
            throw new IllegalArgumentException("Expected normalized " + format.extension + " settings");
        }
        Message.Builder source = typed.toBuilder().setField(format.formatVersion, format.version)
                .clearField(format.options);
        Struct.Builder options = format.options(typed).toBuilder();
        Message controls = format.controls(typed);
        for (FieldDescriptor field : format.controls) {
            String key = field.getName();
            if (options.containsFields(key)) {
                throw new IllegalArgumentException("Duplicate " + format.extension + " setting: " + key);
            }
            if (controls.hasField(field)) {
                options.putFields(key, encode(field, controls.getField(field)));
                format.controls(source).clearField(field);
            }
        }
        // The probe group is required and keeps its bounds and grid. The optional
        // lightmap group can disappear once the last control moves into the map.
        if (format.group != null && !format.group.isRequired() && !controls.getAllFields().isEmpty()
                && format.controls(source).getAllFields().isEmpty()) {
            source.clearField(format.group);
        }
        if (options.getFieldsCount() != 0) source.setField(format.options, options.build());
        return source.build();
    }

    /** Typed entry point retained for existing Surface GI editor integrations. */
    public static SurfaceGIDesc writeSurface(SurfaceGIDesc typed) {
        return (SurfaceGIDesc) write(typed);
    }
}

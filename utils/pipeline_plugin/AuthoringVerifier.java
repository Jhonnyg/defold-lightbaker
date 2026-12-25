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
import com.dynamo.proto.DdfStruct.Struct;
import com.dynamo.proto.DdfStruct.Value;
import com.google.protobuf.Descriptors.Descriptor;
import com.google.protobuf.Descriptors.FieldDescriptor;
import com.google.protobuf.Message;
import com.google.protobuf.TextFormat;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;
import java.util.TreeMap;

public final class AuthoringVerifier {
    private static void check(boolean ok, String reason) {
        if (!ok) throw new AssertionError(reason);
    }

    // Snapshot the original three authoring schemas, including nested defaults.
    // New optional fields are allowed. Old text names, wire tags and defaults are fixed.
    private static void collect(Descriptor type, Map<String, String> fields) {
        if (!type.getFile().getPackage().equals("dmLightbakerDDF")) return;
        for (FieldDescriptor field : type.getFields()) {
            String name = type.getName() + "." + field.getName();
            String signature = name + " " + field.getNumber() + " "
                    + field.toProto().getLabel().name().substring(6) + " " + field.getType();
            if (field.getJavaType() == FieldDescriptor.JavaType.MESSAGE) {
                signature += " " + field.getMessageType().getName();
            } else if (field.getJavaType() == FieldDescriptor.JavaType.ENUM) {
                signature += " " + field.getEnumType().getName();
                field.getEnumType().getValues().forEach(value -> {
                    String key = field.getEnumType().getName() + "." + value.getName();
                    fields.put(key, key + " " + value.getNumber());
                });
            }
            if (field.hasDefaultValue()) signature += " = " + field.toProto().getDefaultValue();
            if (fields.put(name, signature) == null && field.getJavaType() == FieldDescriptor.JavaType.MESSAGE) {
                collect(field.getMessageType(), fields);
            }
        }
    }

    private static Map<String, String> signatures() {
        Map<String, String> fields = new TreeMap<>();
        collect(LightmapDesc.getDescriptor(), fields);
        collect(ProbeVolumeDesc.getDescriptor(), fields);
        collect(SurfaceGIDesc.getDescriptor(), fields);
        return fields;
    }

    private static void verifyDefaults(Path file) throws Exception {
        Map<String, String> current = signatures();
        for (String expected : Files.readAllLines(file)) {
            String key = expected.substring(0, expected.indexOf(' '));
            String actual = current.remove(key);
            check(expected.equals(actual), "Changed v1 field: " + expected + ", now " + actual);
        }
        for (String addition : current.values()) {
            check(!addition.contains(" REQUIRED "), "New required field breaks v1: " + addition);
        }
    }

    private static void reject(Message source, String diagnostic) throws Exception {
        try {
            BakeAuthoring.forBake(null, source);
            throw new AssertionError("Unexpectedly accepted " + source);
        } catch (CompileExceptionError e) {
            check(e.getMessage().contains(diagnostic), e.getMessage());
        }
    }

    private static void verifyV1(Message.Builder builder, Path path) throws Exception {
        TextFormat.merge(Files.readString(path), builder);
        Message original = builder.build();
        check(original.equals(BakeAuthoring.forBake(null, original)), "Changed " + path);
        for (int version : new int[]{0, 3, -1}) {
            builder.setField(builder.getDescriptorForType().findFieldByName("format_version"), version);
            reject(builder.build(), "format_version");
        }
        migrate(path);
    }

    // Convert only a scratch copy. The native integration test uses this same
    // save path as the editor, then asks Bob to compile the resulting text.
    private static String migrate(Path path) throws Exception {
        Message.Builder builder;
        String name = path.getFileName().toString();
        if (name.endsWith(".lightmap")) builder = LightmapDesc.newBuilder();
        else if (name.endsWith(".probevolume")) builder = ProbeVolumeDesc.newBuilder();
        else if (name.endsWith(".surfacegi") || name.endsWith(".surfacegi.textproto")) builder = SurfaceGIDesc.newBuilder();
        else throw new IllegalArgumentException("Unrecognized descriptor " + path);
        TextFormat.merge(Files.readString(path), builder);
        Message original = BakeAuthoring.forBake(null, builder.build());
        String text = TextFormat.printer().printToString(BakeAuthoring.write(original));
        builder.clear();
        TextFormat.merge(text, builder);
        check(original.equals(BakeAuthoring.forBake(null, builder.build())), "Migration changed " + path);
        return text;
    }

    private static void verifyBakeOptions(Path root) throws Exception {
        Path templates = root.resolve("lightbaker/editor/resources/templates");
        LightmapDesc.Builder lightmap = LightmapDesc.newBuilder();
        TextFormat.merge(Files.readString(templates.resolve("template.lightmap")), lightmap);
        LightmapDesc defaults = BakeAuthoring.forBake(null, lightmap.build());
        check(defaults.getBake().getSamplesPerTexel() == 64 && defaults.getBake().getMaxBounces() == 2,
                "Lightmap template drift");

        ProbeVolumeDesc.Builder probes = ProbeVolumeDesc.newBuilder();
        TextFormat.merge(Files.readString(templates.resolve("template.probevolume")), probes);
        ProbeVolumeDesc volume = BakeAuthoring.forBake(null, probes.build());
        check(volume.getSettings().getSamplesPerProbe() == 64 && volume.getSettings().getMaxBounces() == 2
                && volume.getSettings().getFilterStrength() == 0.35f && volume.getSettings().getRelocateObstructed(),
                "Probe template drift");
        check(volume.getSunShadowResolution() == 0, "Sun shadows must default to off");
        for (int size : new int[]{-1, 1, 64, 384, 4096}) {
            try {
                ProbeVolumeUtil.validateAndResolve(null, volume.toBuilder()
                        .setCollection("/room.collection").setSunShadowResolution(size).build());
                throw new AssertionError("Invalid sun shadow resolution accepted: " + size);
            } catch (CompileExceptionError expected) {
                check(expected.getMessage().contains("sun_shadow_resolution"), "Wrong sun resolution error");
            }
        }

        // Explicit defaults, zero and false must retain presence. Unknown map
        // entries survive saving but cannot influence a bake silently.
        for (Message typed : new Message[]{defaults, volume}) {
            Descriptor type = typed.getDescriptorForType();
            boolean isLightmap = typed instanceof LightmapDesc;
            FieldDescriptor options = type.findFieldByName("bake_options");
            FieldDescriptor group = type.findFieldByName(isLightmap ? "bake" : "settings");
            Message.Builder all = typed.toBuilder();
            Message.Builder controls = all.getFieldBuilder(group);
            for (FieldDescriptor field : group.getMessageType().getFields()) {
                if (field.isRepeated()) continue;
                switch (field.getType()) {
                    case UINT32: controls.setField(field, field.getName().equals("random_seed") ? -1 : 0); break;
                    case FLOAT: controls.setField(field, 0.175f); break;
                    case BOOL: controls.setField(field, false); break;
                    default: throw new AssertionError(field.getFullName());
                }
            }
            Message source = BakeAuthoring.write(all.build());
            Struct map = (Struct) source.getField(options);
            check(map.getFieldsCount() == (isLightmap ? 7 : 17), "Unexpected options in " + type.getName());
            check(all.build().equals(BakeAuthoring.forBake(null, source)), "Lost controls in " + type.getName());
            check(!isLightmap || !source.hasField(group), "Left an empty bake group");
            check(isLightmap || source.hasField(group), "Dropped probe geometry");
            reject(typed.toBuilder().setField(options, map).build(), "version 2");
            reject(source.toBuilder().setField(group, controls.build()).build(), "Move ");
            Value unknown = Value.newBuilder().setStruct(Struct.newBuilder().putFields("off",
                    Value.newBuilder().setBool(false).build())).build();
            Message future = source.toBuilder().setField(options,
                    map.toBuilder().putFields("future", unknown).build()).build();
            check(BakeAuthoring.write(BakeAuthoring.read(future)).equals(future), "Lost nested settings");
            reject(future, "future");
            for (Value bad : new Value[]{unknown, Value.newBuilder().setNumber(Double.NaN).build(),
                    Value.newBuilder().setNumber(Double.MAX_VALUE).build(),
                    Value.newBuilder().setNumber(Double.MIN_VALUE).build()}) {
                reject(source.toBuilder().setField(options,
                        map.toBuilder().putFields("firefly_clamp", bad).build()).build(), "firefly_clamp");
            }
        }
        check(!BakeAuthoring.forBake(null, lightmap.clearBakeOptions().build()).hasBake(), "Invented bake group");
    }

    private static SurfaceGIDesc saveAndReload(SurfaceGIDesc form) throws Exception {
        SurfaceGIDesc source = BakeAuthoring.writeSurface(form);
        check(source.getFormatVersion() == 2, "Expected v2 on save");
        SurfaceGIDesc.Builder parsed = SurfaceGIDesc.newBuilder();
        TextFormat.merge(TextFormat.printer().printToString(source), parsed);
        return parsed.build();
    }

    private static SurfaceGIDesc setting(SurfaceGIDesc source, String key, Value value) {
        return source.toBuilder().setSettings(source.getSettings().toBuilder().putFields(key, value)).build();
    }

    private static void verifySurface(Path root) throws Exception {
        SurfaceGIDesc.Builder builder = SurfaceGIDesc.newBuilder();
        TextFormat.merge(Files.readString(root.resolve("utils/testdata/schema/cornell.surfacegi.textproto")), builder);
        SurfaceGIDesc legacy = builder.build();
        SurfaceGIDesc minimal = saveAndReload(legacy);
        check(!minimal.hasSettings(), "Omitted controls must stay absent");
        check(legacy.equals(BakeAuthoring.forBake(null, minimal)), "Changed Cornell defaults or rules");

        check(!legacy.getBakeReflections() && legacy.getReflectionProbesCount() == 0,
                "Old projects must remain diffuse only");
        SurfaceGIDesc.Builder reflections = legacy.toBuilder().setBakeReflections(true)
                .setReflectionResolution(64).setReflectionGapBudget(0).setFitReflectionProbes(false)
                .setHybridReflections(false).setMaterialAwareReflections(false);
        reflections.addReflectionProbesBuilder().setName("East").setX(1.0f).setMask(2);
        SurfaceGIDesc roundTrip = saveAndReload(reflections.build());
        check(roundTrip.getSettings().getFieldsCount() == 6 && !roundTrip.hasBakeReflections(),
                "Expected reflection controls in the dynamic settings");
        check(reflections.build().equals(BakeAuthoring.forBake(null, roundTrip)), "Changed reflection settings");

        SurfaceGIDesc explicit = legacy.toBuilder().setTransferRays(1024).setFixedRays(0)
                .setSmoothFalloff(false).setExposedReceivers(true).setDistantBounce(false).build();
        SurfaceGIDesc dynamic = saveAndReload(explicit);
        check(dynamic.getSettings().getFieldsCount() == 5 && !dynamic.hasFixedRays(), "Expected five keys");
        check(explicit.equals(BakeAuthoring.forBake(null, dynamic)), "Lost zero, false or field presence");
        check(dynamic.equals(saveAndReload((SurfaceGIDesc) BakeAuthoring.read(dynamic))), "Unstable save");

        Value nested = Value.newBuilder().setStruct(Struct.newBuilder().putFields("opt_in",
                Value.newBuilder().setBool(false).build())).build();
        SurfaceGIDesc future = setting(dynamic, "extra", nested);
        SurfaceGIDesc edit = ((SurfaceGIDesc) BakeAuthoring.read(future)).toBuilder().setSpacing(0.7f).build();
        check(saveAndReload(edit).equals(future.toBuilder().setSpacing(0.7f).build()), "Lost unknown settings");
        reject(future, "extra");
        reject(legacy.toBuilder().setSettings(dynamic.getSettings()).build(), "version 2");
        reject(dynamic.toBuilder().setFixedRays(8).build(), "fixed_rays");
        reject(setting(dynamic, "fixed_rays", nested), "fixed_rays");
        reject(setting(dynamic, "smooth_falloff", Value.newBuilder().setNumber(1).build()), "smooth_falloff");
        for (double n : new double[]{-1, 0.5, 4294967296.0, Double.NaN, Double.POSITIVE_INFINITY}) {
            reject(setting(minimal, "transfer_rays", Value.newBuilder().setNumber(n).build()), "transfer_rays");
        }

        builder.clear();
        TextFormat.merge(Files.readString(root.resolve("lightbaker/editor/resources/templates/template.surfacegi")), builder);
        SurfaceGIDesc template = BakeAuthoring.forBake(null, builder.setCollection(legacy.getCollection()).build());
        check(template.getTransferRays() == 512 && template.getFixedRays() == 256, "Template drift");
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 2 && args[0].equals("--convert")) {
            System.out.print(migrate(Path.of(args[1])));
            return;
        }
        Path root = Path.of(args[0]);
        verifyDefaults(root.resolve("utils/pipeline_plugin/authoring-v1.txt"));
        for (String scene : new String[]{"gallery", "cornell"}) {
            Path dir = root.resolve("examples").resolve(scene);
            verifyV1(LightmapDesc.newBuilder(), dir.resolve(scene + ".lightmap"));
            verifyV1(ProbeVolumeDesc.newBuilder(), dir.resolve(scene + ".probevolume"));
        }
        verifyV1(SurfaceGIDesc.newBuilder(), root.resolve("utils/testdata/schema/cornell.surfacegi.textproto"));
        verifyBakeOptions(root);
        verifySurface(root);
        System.out.println("Verified v1 defaults, source migrations and invalid or future settings");
    }
}

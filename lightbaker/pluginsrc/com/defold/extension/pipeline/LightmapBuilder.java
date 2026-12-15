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

import java.io.IOException;
import java.util.List;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

import com.defold.lightbaker.proto.LightmapDDF.AtlasSettings;
import com.defold.lightbaker.proto.LightmapDDF.Lightmap;
import com.defold.lightbaker.proto.LightmapDDF.LightmapAtlas;
import com.defold.lightbaker.proto.LightmapDDF.LightmapBakeSettings;
import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.defold.lightbaker.proto.LightmapDDF.MaterialOverride;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.ProtoBuilder;
import com.dynamo.bob.ProtoParams;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.pipeline.TextureGenerator;
import com.dynamo.bob.pipeline.TextureGeneratorException;
import com.dynamo.bob.util.TextureUtil;
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;

/**
 * Compiles an author-facing .lightmap descriptor.
 *
 * The baker reads Bob's compiled Rig.MeshSet. Track both the collection sources
 * and compiled model outputs so changing either triggers a new bake.
 */
@ProtoParams(srcClass = LightmapDesc.class, messageClass = Lightmap.class)
@BuilderParams(
        name = "Lightmap",
        inExts = { ".lightmap" },
        outExt = ".lightmapc",
        isCacheble = true)
public final class LightmapBuilder extends ProtoBuilder<LightmapDesc.Builder> {
    private static final int SUPPORTED_DESCRIPTOR_FORMAT_VERSION = 1;
    private static final int RUNTIME_FORMAT_VERSION = 2;
    // Bob does not include extension builder bytecode in task signatures.
    // Bump this whenever bake-scene assembly or output semantics change.
    private static final String PIPELINE_REVISION = "12-indirect-art-controls";

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        LightmapDesc descriptor = getSrcBuilder(input).build();
        SceneDiscovery.Result discovery = SceneDiscovery.scan(project, input, descriptor);

        Task.TaskBuilder taskBuilder = Task.newBuilder(this)
                .setName(params.name())
                .addExtraCacheKey("lightbaker:" + PIPELINE_REVISION)
                .addInput(input)
                .addOutput(input.changeExt(params.outExt()));
        int atlasCount = BakeSceneAssembler.atlasCount(
                descriptor.getAtlas(), discovery.getModelReferences().size());
        for (int atlasIndex = 0; atlasIndex < atlasCount; atlasIndex++) {
            taskBuilder.addOutput(input.changeExt(atlasTextureSuffix(atlasIndex)));
            taskBuilder.addOutput(input.changeExt(atlasPreviewSuffix(atlasIndex)));
            taskBuilder.addOutput(input.changeExt(atlasDiagnosticsSuffix(atlasIndex)));
        }

        // The collection is consumed as source data by SceneDiscovery. Do not
        // create a compiled .collectionc dependency here: a .lightmap may
        // itself be attached to that collection as a data-only component.
        // Discovery plus the explicit material/model dependencies below track
        // every source the bake consumes without introducing that cycle.
        for (IResource dependency : discovery.getDependencies()) {
            taskBuilder.addInput(dependency);
        }

        Set<String> compiledDependencies = new HashSet<>();
        Set<String> sourceTextureDependencies = new HashSet<>();
        for (SceneDiscovery.ModelReference reference : discovery.getModelReferences()) {
            ModelDesc model = ModelExtractor.loadDescriptor(project, input, reference);
            for (String path : ModelExtractor.dependencyPaths(model)) {
                if (compiledDependencies.add(path)) {
                    createSubTask(path, "model dependency", taskBuilder);
                }
            }
            for (String texture : model.getTexturesList()) {
                addSourceTextureInput(taskBuilder, sourceTextureDependencies, texture);
            }
            if (!model.getMaterial().isEmpty()) {
                addSourceTextureInput(
                        taskBuilder, sourceTextureDependencies, model.getMaterial());
            }
            for (com.dynamo.gamesys.proto.ModelProto.Material material
                    : model.getMaterialsList()) {
                addSourceTextureInput(
                        taskBuilder, sourceTextureDependencies, material.getMaterial());
                for (com.dynamo.gamesys.proto.ModelProto.Texture texture
                        : material.getTexturesList()) {
                    addSourceTextureInput(
                            taskBuilder, sourceTextureDependencies, texture.getTexture());
                }
            }
        }
        for (MaterialOverride override : descriptor.getMaterialOverridesList()) {
            if (override.hasBaseColorTexture()) {
                addSourceTextureInput(taskBuilder, sourceTextureDependencies,
                        override.getBaseColorTexture());
            }
        }
        return taskBuilder.build();
    }

    private void addSourceTextureInput(
            Task.TaskBuilder taskBuilder,
            Set<String> paths,
            String path) {
        IResource dependency = project.getResource(path);
        if (dependency != null && paths.add(dependency.getPath())) {
            taskBuilder.addInput(dependency);
        }
    }

    @Override
    public void build(Task task) throws IOException, CompileExceptionError {
        IResource resource = task.firstInput();
        LightmapDesc descriptor = getSrcBuilder(resource).build();
        validate(resource, descriptor);

        SceneDiscovery.Result discovery = SceneDiscovery.scan(project, resource, descriptor);
        List<ModelExtractor.ModelData> models = ModelExtractor.extract(
                project, resource, descriptor, discovery, task);
        BakeSceneAssembler.Result assembled = BakeSceneAssembler.assemble(
                project, resource, descriptor, discovery, models);
        Lightmap.Builder runtime = Lightmap.newBuilder()
                .setFormatVersion(RUNTIME_FORMAT_VERSION);
        for (BakeSceneAssembler.Result.Atlas atlas : assembled.getAtlases()) {
            int atlasIndex = atlas.getIndex();
            HostBaker.Result bake = HostBaker.bake(project, resource, atlas.getScene());
            try {
                TextureGenerator.GenerateResult texture = TextureGenerator.generate(
                        bake.getHdr(), null, false);
                TextureUtil.writeGenerateResultToResource(
                        texture, task.output(atlasOutputIndex(atlasIndex, 0)));
            } catch (TextureGeneratorException exception) {
                throw new CompileExceptionError(resource, 0,
                        "Unable to compile baked HDR atlas " + atlasIndex + ": "
                                + exception.getMessage(), exception);
            }
            task.output(atlasOutputIndex(atlasIndex, 1)).setContent(bake.getPreview());
            task.output(atlasOutputIndex(atlasIndex, 2)).setContent(bake.getDiagnostics());

            String texturePath = ResourceUtil.replaceExt(
                    descriptorPath(resource.getPath()),
                    ".lightmap",
                    atlasTextureSuffix(atlasIndex));
            LightmapAtlas runtimeAtlas = LightmapAtlas.newBuilder()
                    .setTexture(texturePath)
                    .setWidth(atlas.getWidth())
                    .setHeight(atlas.getHeight())
                    .addAllModels(atlas.getRuntimeModels())
                    .build();
            runtime.addAtlases(runtimeAtlas);
            if (atlasIndex == 0) {
                // Keep atlas zero in the original fields for older Lua/native
                // consumers while the new runtime uses explicit batches.
                runtime.setTexture(texturePath)
                        .setWidth(atlas.getWidth())
                        .setHeight(atlas.getHeight())
                        .addAllModels(atlas.getRuntimeModels());
            }
        }
        task.output(0).setContent(runtime.build().toByteArray());
    }

    private static void validate(IResource resource, LightmapDesc builder)
            throws CompileExceptionError {
        if (builder.getFormatVersion() != SUPPORTED_DESCRIPTOR_FORMAT_VERSION) {
            throw new CompileExceptionError(
                    resource,
                    0,
                    String.format(
                            "Unsupported lightmap format_version %d; expected %d",
                            builder.getFormatVersion(),
                            SUPPORTED_DESCRIPTOR_FORMAT_VERSION));
        }

        String collection = builder.getCollection();
        if (!collection.toLowerCase(Locale.ROOT).endsWith(".collection")) {
            throw new CompileExceptionError(
                    resource,
                    0,
                    String.format(
                            "Lightmap collection must reference a .collection resource: '%s'",
                            collection));
        }

        AtlasSettings atlas = builder.getAtlas();
        switch (atlas.getSizingMode()) {
            case ATLAS_SIZING_MODE_FIXED:
                requirePositive(resource, "Atlas width", atlas.getWidth());
                requirePositive(resource, "Atlas height", atlas.getHeight());
                break;
            case ATLAS_SIZING_MODE_TEXEL_DENSITY:
                requirePositiveFinite(
                        resource,
                        "Texels per world unit",
                        atlas.getTexelsPerWorldUnit());
                requirePositive(resource, "Maximum atlas width", atlas.getMaxWidth());
                requirePositive(resource, "Maximum atlas height", atlas.getMaxHeight());
                break;
            default:
                throw error(resource, "Unsupported atlas sizing mode: " + atlas.getSizingMode());
        }

        LightmapBakeSettings bake = builder.getBake();
        requirePositive(resource, "Samples per texel", bake.getSamplesPerTexel());
        requireNonNegativeFinite(resource, "Firefly clamp", bake.getFireflyClamp());
        requireNonNegativeFinite(resource, "Indirect intensity", bake.getIndirectIntensity());
        requireNonNegativeFinite(resource, "Indirect saturation", bake.getIndirectSaturation());

    }

    private static void requirePositive(IResource resource, String name, int value)
            throws CompileExceptionError {
        if (value == 0) {
            throw error(resource, name + " must be greater than zero");
        }
    }

    private static void requirePositiveFinite(IResource resource, String name, float value)
            throws CompileExceptionError {
        if (!Float.isFinite(value) || value <= 0.0f) {
            throw error(resource, name + " must be finite and greater than zero");
        }
    }

    private static void requireNonNegativeFinite(IResource resource, String name, float value)
            throws CompileExceptionError {
        if (!Float.isFinite(value) || value < 0.0f) {
            throw error(resource, name + " must be finite and cannot be negative");
        }
    }

    private static CompileExceptionError error(IResource resource, String message) {
        return new CompileExceptionError(resource, 0, message);
    }

    private static String descriptorPath(String path) {
        return path.startsWith("/") ? path : "/" + path;
    }

    private static int atlasOutputIndex(int atlasIndex, int outputInAtlas) {
        return 1 + atlasIndex * 3 + outputInAtlas;
    }

    private static String atlasTextureSuffix(int atlasIndex) {
        return atlasIndex == 0
                ? "_lightmap.texturec"
                : "_lightmap_" + atlasIndex + ".texturec";
    }

    private static String atlasPreviewSuffix(int atlasIndex) {
        return atlasIndex == 0
                ? "_lightmap_preview.png"
                : "_lightmap_" + atlasIndex + "_preview.png";
    }

    private static String atlasDiagnosticsSuffix(int atlasIndex) {
        return atlasIndex == 0
                ? "_lightmap_diagnostics.json"
                : "_lightmap_" + atlasIndex + "_diagnostics.json";
    }
}

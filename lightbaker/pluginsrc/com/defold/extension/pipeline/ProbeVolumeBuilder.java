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
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolume;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.ProtoBuilder;
import com.dynamo.bob.ProtoParams;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.TextureGenerator;
import com.dynamo.bob.util.TextureUtil;
import com.dynamo.graphics.proto.Graphics.TextureImage;
import com.google.protobuf.ByteString;
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;

/** Cacheable .probevolume build pipeline. */
@ProtoParams(srcClass = ProbeVolumeDesc.class, messageClass = ProbeVolume.class)
@BuilderParams(
        name = "ProbeVolume",
        inExts = { ".probevolume" },
        outExt = ".probevolumec",
        isCacheble = true)
public final class ProbeVolumeBuilder extends ProtoBuilder<ProbeVolumeDesc.Builder> {
    private static final String PIPELINE_REVISION = "5-probe-sun-shadow";

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        ProbeVolumeDesc descriptor = BakeAuthoring.forBake(input, getSrcBuilder(input).build());
        ProbeVolumeUtil.ResolvedGrid grid = ProbeVolumeUtil.validateAndResolve(input, descriptor);
        SceneDiscovery.Result discovery = SceneDiscovery.scan(project, input, descriptor);
        Task.TaskBuilder taskBuilder = Task.newBuilder(this)
                .setName(params.name())
                .addExtraCacheKey("lightbaker-probes:" + PIPELINE_REVISION)
                .addInput(input)
                .addOutput(input.changeExt(params.outExt()));
        for (int brickIndex = 0; brickIndex < grid.brickCount(); brickIndex++) {
            taskBuilder.addOutput(input.changeExt(ProbeVolumeUtil.brickSuffix(brickIndex)));
        }
        taskBuilder.addOutput(input.changeExt(ProbeVolumeUtil.diagnosticsSuffix()));
        taskBuilder.addOutput(input.changeExt(ProbeVolumeUtil.previewSuffix()));
        if (descriptor.getSunShadowResolution() > 0) {
            taskBuilder.addOutput(input.changeExt(ProbeVolumeUtil.SUN_TEXTURE_SUFFIX));
        }

        // The collection is consumed as source data by SceneDiscovery. Do not
        // create a compiled .collectionc dependency here: a .probevolume may
        // itself be attached to that collection as a data-only component.
        // Discovery and addModelDependencies below track the complete source
        // and compiled model dependency set without introducing that cycle.
        for (IResource dependency : discovery.getDependencies()) {
            taskBuilder.addInput(dependency);
        }
        addModelDependencies(input, discovery, taskBuilder);
        return taskBuilder.build();
    }

    @Override
    public void build(Task task) throws IOException, CompileExceptionError {
        IResource input = task.firstInput();
        ProbeVolumeDesc descriptor = BakeAuthoring.forBake(input, getSrcBuilder(input).build());
        ProbeVolumeUtil.ResolvedGrid grid = ProbeVolumeUtil.validateAndResolve(input, descriptor);
        SceneDiscovery.Result discovery = SceneDiscovery.scan(project, input, descriptor);
        List<ModelExtractor.ModelData> models = ModelExtractor.extract(
                project, input, descriptor, discovery, task);
        com.defold.lightbaker.proto.LightbakerDDF.BakeScene scene =
                BakeSceneAssembler.assembleProbeScene(
                        project, input, descriptor, discovery, models);
        ProbeVolumeAssembler.Result assembled = ProbeVolumeAssembler.bake(
                project, input, descriptor, grid, scene);
        task.output(0).setContent(assembled.getVolume().toByteArray());
        for (int index = 0; index < assembled.getBricks().size(); index++) {
            task.output(index + 1).setContent(
                    assembled.getBricks().get(index).getBrick().toByteArray());
        }
        int diagnosticsIndex = 1 + assembled.getBricks().size();
        task.output(diagnosticsIndex).setContent(
                assembled.getDiagnostics());
        task.output(diagnosticsIndex + 1).setContent(assembled.getPreview());
        if (descriptor.getSunShadowResolution() > 0) {
            TextureUtil.writeGenerateResultToResource(
                    sunTexture(assembled.getSunDepth(), descriptor.getSunShadowResolution()),
                    task.output(diagnosticsIndex + 2));
        }
    }

    // Keep the two depth bytes exact on all targets. The native baker already
    // writes rows in increasing texture V. No image flip, sRGB, mipmaps or compression.
    private static TextureGenerator.GenerateResult sunTexture(ByteString depth, int size) {
        byte[] rgba = new byte[size * size * 4];
        for (int i = 0; i < size * size; ++i) {
            rgba[4 * i] = depth.byteAt(2 * i);
            rgba[4 * i + 1] = depth.byteAt(2 * i + 1);
            rgba[4 * i + 3] = (byte) 255;
        }
        TextureGenerator.GenerateResult result = new TextureGenerator.GenerateResult();
        result.imageDatas = new ArrayList<>();
        result.imageDatas.add(rgba);
        result.textureImage = TextureImage.newBuilder()
                .setType(TextureImage.Type.TYPE_2D).setCount(1)
                .addAlternatives(TextureImage.Image.newBuilder()
                        .setWidth(size).setHeight(size).setOriginalWidth(size).setOriginalHeight(size)
                        .setFormat(TextureImage.TextureFormat.TEXTURE_FORMAT_RGBA)
                        .addMipMapOffset(0).addMipMapSize(rgba.length).setDataSize(rgba.length)
                        .addMipMapSizeCompressed(rgba.length).addMipMapDimensions(size).addMipMapDimensions(size))
                .build();
        return result;
    }

    private void addModelDependencies(
            IResource owner,
            SceneDiscovery.Result discovery,
            Task.TaskBuilder taskBuilder) throws IOException, CompileExceptionError {
        Set<String> compiledDependencies = new HashSet<>();
        Set<String> sourceDependencies = new HashSet<>();
        for (SceneDiscovery.ModelReference reference : discovery.getModelReferences()) {
            ModelDesc model = ModelExtractor.loadDescriptor(project, owner, reference);
            for (String path : ModelExtractor.dependencyPaths(model)) {
                if (compiledDependencies.add(path)) {
                    createSubTask(path, "probe model dependency", taskBuilder);
                }
            }
            for (String path : ModelExtractor.materialDependencyPaths(model)) {
                addSourceInput(taskBuilder, sourceDependencies, path);
            }
        }
    }

    private void addSourceInput(
            Task.TaskBuilder taskBuilder,
            Set<String> paths,
            String path) {
        if (path == null || path.isEmpty()) {
            return;
        }
        IResource dependency = project.getResource(path);
        if (dependency != null && dependency.exists() && paths.add(dependency.getPath())) {
            taskBuilder.addInput(dependency);
        }
    }
}

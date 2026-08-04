package com.defold.extension.pipeline;

import java.io.IOException;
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
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;

/** PV-021 through PV-029 cacheable .probevolume build pipeline. */
@ProtoParams(srcClass = ProbeVolumeDesc.class, messageClass = ProbeVolume.class)
@BuilderParams(
        name = "ProbeVolume",
        inExts = { ".probevolume" },
        outExt = ".probevolumec",
        isCacheble = true)
public final class ProbeVolumeBuilder extends ProtoBuilder<ProbeVolumeDesc.Builder> {
    private static final String PIPELINE_REVISION = "2-probe-bricks-f32-l1-ddf-wire";

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        ProbeVolumeDesc descriptor = getSrcBuilder(input).build();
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
        ProbeVolumeDesc descriptor = getSrcBuilder(input).build();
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
            for (String texture : model.getTexturesList()) {
                addSourceInput(taskBuilder, sourceDependencies, texture);
            }
            addSourceInput(taskBuilder, sourceDependencies, model.getMaterial());
            for (com.dynamo.gamesys.proto.ModelProto.Material material
                    : model.getMaterialsList()) {
                addSourceInput(taskBuilder, sourceDependencies, material.getMaterial());
                for (com.dynamo.gamesys.proto.ModelProto.Texture texture
                        : material.getTexturesList()) {
                    addSourceInput(taskBuilder, sourceDependencies, texture.getTexture());
                }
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

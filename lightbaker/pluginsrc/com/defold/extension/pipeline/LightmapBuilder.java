package com.defold.extension.pipeline;

import java.io.IOException;
import java.util.List;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

import com.defold.lightbaker.proto.LightmapDDF.Lightmap;
import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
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
 * This is the Cut 2 pipeline entry point. LB-024 consumes Bob's compiled
 * Rig.MeshSet data and LB-025 makes every source read during traversal, plus
 * every ModelDesc resource output, an explicit task dependency.
 */
@ProtoParams(srcClass = LightmapDesc.class, messageClass = Lightmap.class)
@BuilderParams(
        name = "Lightmap",
        inExts = { ".lightmap" },
        outExt = ".lightmapc",
        isCacheble = true)
public final class LightmapBuilder extends ProtoBuilder<LightmapDesc.Builder> {
    private static final int SUPPORTED_FORMAT_VERSION = 1;

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        LightmapDesc descriptor = getSrcBuilder(input).build();
        SceneDiscovery.Result discovery = SceneDiscovery.scan(project, input, descriptor);

        Task.TaskBuilder taskBuilder = Task.newBuilder(this)
                .setName(params.name())
                .addInput(input)
                .addOutput(input.changeExt(params.outExt()))
                .addOutput(input.changeExt("_lightmap.texturec"))
                .addOutput(input.changeExt("_lightmap_preview.png"))
                .addOutput(input.changeExt("_lightmap_diagnostics.json"));

        // Preserve ProtoBuilder behavior for collection and material-override
        // resources, then add the source files that traversal itself reads.
        createSubTasks(descriptor, taskBuilder);
        for (IResource dependency : discovery.getDependencies()) {
            taskBuilder.addInput(dependency);
        }

        Set<String> compiledDependencies = new HashSet<>();
        for (SceneDiscovery.ModelReference reference : discovery.getModelReferences()) {
            ModelDesc model = ModelExtractor.loadDescriptor(project, input, reference);
            for (String path : ModelExtractor.dependencyPaths(model)) {
                if (compiledDependencies.add(path)) {
                    createSubTask(path, "model dependency", taskBuilder);
                }
            }
        }
        return taskBuilder.build();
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
                resource, descriptor, discovery, models);
        HostBaker.Result bake = HostBaker.bake(project, resource, assembled.getScene());
        try {
            TextureGenerator.GenerateResult texture = TextureGenerator.generate(
                    bake.getHdr(), null, false);
            TextureUtil.writeGenerateResultToResource(texture, task.output(1));
        } catch (TextureGeneratorException exception) {
            throw new CompileExceptionError(resource, 0,
                    "Unable to compile baked HDR atlas: " + exception.getMessage(), exception);
        }
        task.output(2).setContent(bake.getPreview());
        task.output(3).setContent(bake.getDiagnostics());

        String texturePath = ResourceUtil.replaceExt(
                descriptorPath(resource.getPath()),
                ".lightmap",
                "_lightmap.texturec");
        Lightmap runtime = Lightmap.newBuilder()
                .setFormatVersion(SUPPORTED_FORMAT_VERSION)
                .setTexture(texturePath)
                .setWidth(assembled.getWidth())
                .setHeight(assembled.getHeight())
                .addAllModels(assembled.getRuntimeModels())
                .build();
        task.output(0).setContent(runtime.toByteArray());
    }

    private static void validate(IResource resource, LightmapDesc builder)
            throws CompileExceptionError {
        if (builder.getFormatVersion() != SUPPORTED_FORMAT_VERSION) {
            throw new CompileExceptionError(
                    resource,
                    0,
                    String.format(
                            "Unsupported lightmap format_version %d; expected %d",
                            builder.getFormatVersion(),
                            SUPPORTED_FORMAT_VERSION));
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

    }

    private static String descriptorPath(String path) {
        return path.startsWith("/") ? path : "/" + path;
    }
}

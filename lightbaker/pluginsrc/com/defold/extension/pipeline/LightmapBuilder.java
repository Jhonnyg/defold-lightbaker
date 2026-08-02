package com.defold.extension.pipeline;

import java.io.IOException;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.ProtoBuilder;
import com.dynamo.bob.ProtoParams;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;

/**
 * Compiles an author-facing .lightmap descriptor.
 *
 * This is the Cut 2 pipeline entry point. LB-024 consumes Bob's compiled
 * Rig.MeshSet data and LB-025 makes every source read during traversal, plus
 * every ModelDesc resource output, an explicit task dependency.
 */
@ProtoParams(srcClass = LightmapDesc.class, messageClass = LightmapDesc.class)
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
                .addOutput(input.changeExt(params.outExt()));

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
    protected LightmapDesc.Builder transform(
            Task task,
            IResource resource,
            LightmapDesc.Builder builder) throws IOException, CompileExceptionError {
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

        // Run traversal and light extraction during the build so standalone
        // Bob and Editor builds get the same hierarchy/filter diagnostics.
        SceneDiscovery.Result discovery = SceneDiscovery.scan(project, resource, builder.build());
        ModelExtractor.extract(project, resource, builder.build(), discovery, task);

        builder.setCollection(ResourceUtil.replaceExt(
                collection,
                ".collection",
                ".collectionc"));
        return builder;
    }
}

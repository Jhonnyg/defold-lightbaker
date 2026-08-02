package com.defold.extension.pipeline;

import java.io.IOException;
import java.util.Locale;

import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.ProtoBuilder;
import com.dynamo.bob.ProtoParams;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;

/**
 * Compiles an author-facing .lightmap descriptor.
 *
 * This is the Cut 2 pipeline entry point. The current step validates LB-022
 * traversal and LB-023 light extraction; later items add model extraction and
 * bake outputs. The compiled resource remains a provisional binary LightmapDesc
 * with references rewritten to compiled paths.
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
        SceneDiscovery.scan(project, resource, builder.build());

        builder.setCollection(ResourceUtil.replaceExt(
                collection,
                ".collection",
                ".collectionc"));
        return builder;
    }
}

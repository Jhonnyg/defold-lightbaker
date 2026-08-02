package com.defold.lightbaker.verify;

import java.lang.reflect.Method;
import java.nio.file.Path;

import com.dynamo.bob.Builder;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.IResource;

/** Runs Bob's real plugin scan and compiles one descriptor without a full build. */
public final class LightmapPluginVerifier {
    private static final String BUILDER_CLASS =
            "com.defold.extension.pipeline.LightmapBuilder";

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new IllegalStateException(message);
        }
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 1, "Expected the project root as the only argument");
        String root = Path.of(args[0]).toAbsolutePath().normalize().toString();

        try (Project project = new Project(
                new DefaultFileSystem(),
                root,
                "build/lb021-verifier")) {
            project.loadProjectFile();
            project.scanJavaClasses();

            IResource source = project.getResource("fixtures/minimal/minimal.lightmap");
            require(source.exists(), "Missing fixtures/minimal/minimal.lightmap");

            Class<? extends Builder> builderClass = project.getBuilderFromExtension(source);
            require(builderClass != null, "Bob did not register a builder for .lightmap");
            require(BUILDER_CLASS.equals(builderClass.getName()),
                    "Unexpected builder: " + builderClass.getName());

            BuilderParams params = builderClass.getAnnotation(BuilderParams.class);
            require(params != null, "Lightmap builder has no BuilderParams annotation");
            require(".lightmapc".equals(params.outExt()),
                    "Unexpected output extension: " + params.outExt());

            Builder builder = builderClass.getDeclaredConstructor().newInstance();
            builder.setProject(project);
            Task task = Task.newBuilder(builder)
                    .setName(params.name())
                    .addInput(source)
                    .addOutput(source.changeExt(params.outExt()))
                    .build();
            builder.build(task);

            byte[] output = task.output(0).getContent();
            require(output != null && output.length > 0, "Builder emitted an empty .lightmapc");
            require(task.output(0).getPath().endsWith("minimal.lightmapc"),
                    "Unexpected output path: " + task.output(0).getPath());

            ClassLoader pluginLoader = builderClass.getClassLoader();
            Class<?> lightmapDescClass = Class.forName(
                    "com.defold.lightbaker.proto.LightmapDDF$LightmapDesc",
                    true,
                    pluginLoader);
            Method parseFrom = lightmapDescClass.getMethod("parseFrom", byte[].class);
            Object descriptor = parseFrom.invoke(null, (Object) output);
            Method getFormatVersion = lightmapDescClass.getMethod("getFormatVersion");
            Method getCollection = lightmapDescClass.getMethod("getCollection");
            require(((Integer) getFormatVersion.invoke(descriptor)) == 1,
                    "Compiled descriptor has the wrong format version");
            require("/fixtures/minimal/minimal.collectionc".equals(
                            getCollection.invoke(descriptor)),
                    "Compiled collection reference was not rewritten to .collectionc");

            System.out.println("Discovered " + builderClass.getName());
            System.out.println("Compiled " + source.getPath() + " -> " + task.output(0).getPath());
        }
    }
}

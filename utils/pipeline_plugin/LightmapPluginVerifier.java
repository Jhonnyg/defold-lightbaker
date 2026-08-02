package com.defold.lightbaker.verify;

import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import com.dynamo.bob.Builder;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.IResource;
import com.dynamo.gamesys.proto.DataProto.Data;
import com.google.protobuf.Message;
import com.google.protobuf.TextFormat;

/** Runs Bob's real plugin scan and compiles one descriptor without a full build. */
public final class LightmapPluginVerifier {
    private static final String BUILDER_CLASS =
            "com.defold.extension.pipeline.LightmapBuilder";

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new IllegalStateException(message);
        }
    }

    private static Object parseLightmap(ClassLoader pluginLoader, IResource resource)
            throws Exception {
        Class<?> descriptorClass = Class.forName(
                "com.defold.lightbaker.proto.LightmapDDF$LightmapDesc",
                true,
                pluginLoader);
        Message.Builder builder = (Message.Builder) descriptorClass
                .getMethod("newBuilder")
                .invoke(null);
        TextFormat.merge(
                new String(resource.getContent(), StandardCharsets.UTF_8),
                builder);
        return builder.build();
    }

    private static List<?> discover(
            Project project,
            ClassLoader pluginLoader,
            String resourcePath) throws Exception {
        IResource resource = project.getResource(resourcePath);
        require(resource.exists(), "Missing " + resourcePath);
        Object descriptor = parseLightmap(pluginLoader, resource);
        Class<?> discoveryClass = Class.forName(
                "com.defold.extension.pipeline.SceneDiscovery",
                true,
                pluginLoader);
        Object result = discoveryClass
                .getMethod("scan", Project.class, IResource.class, descriptor.getClass())
                .invoke(null, project, resource, descriptor);
        return Arrays.asList(result, resource);
    }

    private static List<?> invokeList(Object target, String method) throws Exception {
        return (List<?>) target.getClass().getMethod(method).invoke(target);
    }

    private static String invokeString(Object target, String method) throws Exception {
        return (String) target.getClass().getMethod(method).invoke(target);
    }

    private static float[] invokeTransform(Object target) throws Exception {
        return (float[]) target.getClass().getMethod("getWorldTransform").invoke(target);
    }

    private static List<String> componentPaths(List<?> instances) throws Exception {
        List<String> paths = new ArrayList<>();
        for (Object instance : instances) {
            paths.add(invokeString(instance, "getComponentPath"));
        }
        return paths;
    }

    private static void requireTranslation(
            Object instance,
            float x,
            float y,
            float z,
            String context) throws Exception {
        float[] transform = invokeTransform(instance);
        require(transform.length == 16, context + " transform must have 16 values");
        float epsilon = 0.0001f;
        require(Math.abs(transform[12] - x) < epsilon
                        && Math.abs(transform[13] - y) < epsilon
                        && Math.abs(transform[14] - z) < epsilon,
                context + " translation mismatch: "
                        + transform[12] + ", " + transform[13] + ", " + transform[14]);
    }

    private static void verifyDiscovery(
            Project project,
            ClassLoader pluginLoader) throws Exception {
        Object minimal = discover(
                project,
                pluginLoader,
                "fixtures/minimal/minimal.lightmap").get(0);
        List<?> minimalModels = invokeList(minimal, "getModelReferences");
        List<?> minimalLights = invokeList(minimal, "getLights");
        require(componentPaths(minimalModels).equals(Arrays.asList("/fixture#model")),
                "Unexpected minimal model discovery: " + componentPaths(minimalModels));
        require(componentPaths(minimalLights).equals(Arrays.asList("/point_light#light")),
                "Unexpected minimal light discovery: " + componentPaths(minimalLights));
        requireTranslation(
                minimalLights.get(0),
                1.360792f,
                2.5f,
                -1.25f,
                "minimal point light");
        Data minimalLight = (Data) minimalLights.get(0)
                .getClass()
                .getMethod("getLight")
                .invoke(minimalLights.get(0));
        require(minimalLight.getTagsList().equals(Arrays.asList("light", "point_light")),
                "Minimal light was not normalized with engine tags");

        Object traversal = discover(
                project,
                pluginLoader,
                "fixtures/traversal/traversal.lightmap").get(0);
        List<?> traversalModels = invokeList(traversal, "getModelReferences");
        List<?> traversalLights = invokeList(traversal, "getLights");
        require(componentPaths(traversalModels).equals(Arrays.asList(
                        "/nested/child#model",
                        "/nested/parent#model")),
                "Nested filtering/order mismatch: " + componentPaths(traversalModels));
        require(componentPaths(traversalLights).equals(Arrays.asList(
                        "/nested/lamp#light",
                        "/nested/referenced_lamp#light")),
                "Nested light discovery mismatch: " + componentPaths(traversalLights));
        requireTranslation(traversalModels.get(0), 16.0f, 0.0f, 0.0f, "child model");
        requireTranslation(traversalModels.get(1), 12.0f, 0.0f, 0.0f, "parent model");
        requireTranslation(traversalLights.get(0), 10.0f, 1.0f, 0.0f, "nested light");
        requireTranslation(
                traversalLights.get(1),
                10.0f,
                0.25f,
                2.0f,
                "referenced nested light");
        require("/fixtures/traversal/test.point_light".equals(
                        invokeString(traversalLights.get(1), "getResourcePath")),
                "Referenced light did not retain its Defold resource path");

        Class<?> discoveryClass = Class.forName(
                "com.defold.extension.pipeline.SceneDiscovery",
                true,
                pluginLoader);
        Method matches = discoveryClass.getMethod("matches", String.class, String.class);
        require((Boolean) matches.invoke(null, "/nested/*#model", "/nested/parent#model"),
                "Single-segment wildcard did not match");
        require(!(Boolean) matches.invoke(
                        null,
                        "/nested/*#model",
                        "/nested/group/parent#model"),
                "Single-segment wildcard crossed a path segment");
        require((Boolean) matches.invoke(
                        null,
                        "/nested/**#model",
                        "/nested/group/parent#model"),
                "Recursive wildcard did not cross path segments");

        Object main = discover(project, pluginLoader, "main/main.lightmap").get(0);
        require(componentPaths(invokeList(main, "getModelReferences")).equals(
                        Arrays.asList("/go3#model")),
                "Sponza include filter did not select /go3#model");
        List<?> mainLights = invokeList(main, "getLights");
        require(componentPaths(mainLights).equals(Arrays.asList(
                        "/go1#ambient_light",
                        "/go4#directional_light",
                        "/go5#point_light",
                        "/go6#spot_light")),
                "Expected all four engine light types in deterministic order: "
                        + componentPaths(mainLights));
        require(Arrays.asList(
                        invokeString(mainLights.get(0), "getLightType"),
                        invokeString(mainLights.get(1), "getLightType"),
                        invokeString(mainLights.get(2), "getLightType"),
                        invokeString(mainLights.get(3), "getLightType"))
                        .equals(Arrays.asList(
                                "ambient_light",
                                "directional_light",
                                "point_light",
                                "spot_light")),
                "Engine light type extraction mismatch");
        for (Object light : mainLights) {
            Data data = (Data) light.getClass().getMethod("getLight").invoke(light);
            require(data.getTagsList().equals(Arrays.asList(
                            "light",
                            invokeString(light, "getLightType"))),
                    "Engine light tags were not normalized: " + data.getTagsList());
        }
        Data spot = (Data) mainLights.get(3)
                .getClass()
                .getMethod("getLight")
                .invoke(mainLights.get(3));
        double outerCone = spot.getData()
                .getStruct()
                .getFieldsMap()
                .get("outer_cone_angle")
                .getNumber();
        require(outerCone >= 0.0 && outerCone <= Math.PI,
                "Spot outer cone was not converted from degrees to radians: " + outerCone);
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

            verifyDiscovery(project, pluginLoader);

            System.out.println("Discovered " + builderClass.getName());
            System.out.println("Compiled " + source.getPath() + " -> " + task.output(0).getPath());
            System.out.println("Verified nested traversal, filters, transforms and Defold lights");
        }
    }
}

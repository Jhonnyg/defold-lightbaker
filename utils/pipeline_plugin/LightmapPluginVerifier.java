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

package com.defold.lightbaker.verify;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.stream.Collectors;

import com.dynamo.bob.Builder;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.ClassLoaderResourceScanner;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.IResource;
import com.dynamo.gamesys.proto.DataProto.Data;
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;
import com.dynamo.render.proto.Material.MaterialDesc;
import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.google.protobuf.Message;
import com.google.protobuf.ByteString;
import com.google.protobuf.TextFormat;

/** Runs Bob's real plugin scan and compiles one descriptor without a full build. */
public final class LightmapPluginVerifier {
    private static final String BUILDER_CLASS =
            "com.defold.extension.pipeline.LightmapBuilder";
    private static final String PROBE_BUILDER_CLASS =
            "com.defold.extension.pipeline.ProbeVolumeBuilder";

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new IllegalStateException(message);
        }
    }

    private static Object parseLightmap(ClassLoader pluginLoader, IResource resource)
            throws Exception {
        return parseLightmap(
                pluginLoader,
                new String(resource.getContent(), StandardCharsets.UTF_8));
    }

    private static Object parseLightmap(ClassLoader pluginLoader, String text)
            throws Exception {
        Class<?> descriptorClass = Class.forName(
                "com.defold.lightbaker.proto.LightmapDDF$LightmapDesc",
                true,
                pluginLoader);
        Message.Builder builder = (Message.Builder) descriptorClass
                .getMethod("newBuilder")
                .invoke(null);
        TextFormat.merge(text, builder);
        return builder.build();
    }

    private static void requireValidationFailure(
            Class<? extends Builder> builderClass,
            IResource resource,
            String descriptorText,
            String expectedMessage) throws Exception {
        Object descriptor = parseLightmap(builderClass.getClassLoader(), descriptorText);
        Method validate = builderClass.getDeclaredMethod(
                "validate",
                IResource.class,
                descriptor.getClass());
        validate.setAccessible(true);
        try {
            validate.invoke(null, resource, descriptor);
            throw new IllegalStateException(
                    "Expected settings validation failure containing: " + expectedMessage);
        } catch (InvocationTargetException exception) {
            Throwable cause = exception.getCause();
            require(cause instanceof com.dynamo.bob.CompileExceptionError,
                    "Expected CompileExceptionError, got " + cause);
            require(cause.getMessage().contains(expectedMessage),
                    "Unexpected settings error: " + cause.getMessage());
        }
    }

    private static void verifySettingsValidation(
            Class<? extends Builder> builderClass,
            IResource resource) throws Exception {
        String prefix = "format_version: 1\n"
                + "collection: \"/examples/cornell/cornell.collection\"\n";
        requireValidationFailure(
                builderClass,
                resource,
                prefix + "atlas { width: 0 height: 64 }\n",
                "Atlas width must be greater than zero");
        requireValidationFailure(
                builderClass,
                resource,
                prefix + "atlas { sizing_mode: ATLAS_SIZING_MODE_TEXEL_DENSITY "
                        + "texels_per_world_unit: 0 max_width: 64 max_height: 64 }\n",
                "Texels per world unit must be finite and greater than zero");
        requireValidationFailure(
                builderClass,
                resource,
                prefix + "bake { samples_per_texel: 0 }\n",
                "Samples per texel must be greater than zero");
        requireValidationFailure(
                builderClass,
                resource,
                prefix + "bake { indirect_intensity: -1 }\n",
                "Indirect intensity must be finite and cannot be negative");
        requireValidationFailure(
                builderClass,
                resource,
                prefix + "bake { indirect_saturation: -1 }\n",
                "Indirect saturation must be finite and cannot be negative");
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

    private static int invokeInt(Object target, String method) throws Exception {
        return (Integer) target.getClass().getMethod(method).invoke(target);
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

    private static List<String> resourcePaths(List<IResource> resources) {
        List<String> paths = new ArrayList<>();
        for (IResource resource : resources) {
            paths.add(resource.getPath());
        }
        return paths;
    }

    private static boolean containsPathEnding(List<String> paths, String suffix) {
        for (String path : paths) {
            if (path.endsWith(suffix)) {
                return true;
            }
        }
        return false;
    }

    private static Task findProducer(Project project, IResource output) {
        for (Task candidate : project.getTasks()) {
            for (IResource candidateOutput : candidate.getOutputs()) {
                if (candidateOutput.equals(output)) {
                    return candidate;
                }
            }
        }
        return null;
    }

    private static void buildMeshSetDependencies(Project project, Task task) throws Exception {
        Set<Task> built = new HashSet<>();
        for (IResource input : task.getInputs()) {
            if (!input.getPath().endsWith(".meshsetc")) {
                continue;
            }
            Task producer = findProducer(project, input);
            require(producer != null, "No producer for " + input.getPath());
            buildRecursively(project, producer, built);
        }
    }

    private static void buildMaterialDependencies(Project project, Task task) throws Exception {
        Set<Task> built = new HashSet<>();
        for (IResource input : task.getInputs()) {
            if (!input.getPath().endsWith(".materialc")) {
                continue;
            }
            Task producer = findProducer(project, input);
            require(producer != null, "No producer for " + input.getPath());
            buildRecursively(project, producer, built);
        }
    }

    private static void buildRecursively(Project project, Task task, Set<Task> built)
            throws Exception {
        if (!built.add(task)) {
            return;
        }
        for (IResource input : task.getInputs()) {
            Task producer = findProducer(project, input);
            if (producer != null) {
                buildRecursively(project, producer, built);
            }
        }
        task.getBuilder().build(task);
    }

    private static void verifyController(Project project) throws Exception {
        IResource source = project.getResource(
                "lightbaker/assets/lightmap_controller.script");
        require(source.exists(), "Missing reusable lightmap controller");
        String controllerText = new String(source.getContent(), StandardCharsets.UTF_8);
        require(controllerText.contains("lightmap_display_params")
                        && controllerText.contains("vmath.vector4(0, 0, 0, 0)"),
                "Runtime controller does not disable the Editor preview decoder");
        Class<? extends Builder> builderClass = project.getBuilderFromExtension(source);
        require(builderClass != null, "Bob did not register the script builder");
        Builder builder = builderClass.getDeclaredConstructor().newInstance();
        builder.setProject(project);
        Task task = builder.create(source);
        require(task.output(0).getPath().endsWith("lightmap_controller.scriptc"),
                "Reusable lightmap controller did not produce a script task");
    }

    private static void verifyInstancedLightmapMaterial(Project project) throws Exception {
        IResource material = project.getResource("lightbaker/assets/lightmapped.material");
        IResource vertexProgram = project.getResource("lightbaker/assets/lightmapped.vp");
        IResource fragmentProgram = project.getResource("lightbaker/assets/lightmapped.fp");
        IResource displayInclude = project.getResource(
                "lightbaker/assets/lightmap_display.glsl");
        require(material.exists() && vertexProgram.exists() && fragmentProgram.exists()
                        && displayInclude.exists(),
                "Missing reusable lightmapped material assets");
        String materialText = new String(material.getContent(), StandardCharsets.UTF_8);
        String vertexText = new String(vertexProgram.getContent(), StandardCharsets.UTF_8);
        String fragmentText = new String(
                fragmentProgram.getContent(), StandardCharsets.UTF_8);
        String displayText = new String(
                displayInclude.getContent(), StandardCharsets.UTF_8);
        require(materialText.contains("name: \"mtx_world\"")
                        && materialText.contains("name: \"mtx_normal\"")
                        && materialText.contains("name: \"lightmap_scale_offset\"")
                        && materialText.contains(
                                "name: \"lightmap_scale_offset_fallback\"")
                        && materialText.contains("step_function: VERTEX_STEP_FUNCTION_INSTANCE"),
                "Reusable lightmapped material is not configured for model instancing");
        require(vertexText.contains("#define PBR_INSTANCED")
                        && vertexText.contains("/builtins/materials/gltf_vertex_inputs.glsl")
                        && vertexText.contains("/builtins/materials/gltf_vertex.glsl")
                        && vertexText.contains("in mediump vec4 lightmap_scale_offset;")
                        && vertexText.contains("lightmap_scale_offset_fallback"),
                "Lightmapped vertex program does not consume the instance attributes");
        require(materialText.contains("name: \"lightmap_display_params\"")
                        && materialText.contains("name: \"lightbaker_pbr_map_mask\"")
                        && materialText.contains("name: \"lightbaker_pbr_normal_params\"")
                        && materialText.contains(
                                "name: \"PbrMetallicRoughness_baseColorTexture\"")
                        && materialText.contains("name: \"PbrMaterial_normalTexture\"")
                        && fragmentText.contains("baked_lighting.glsl")
                        && fragmentText.contains("lightbaker_shade(")
                        && fragmentText.contains("sqrt(max(1.0 - dot(normal_xy, normal_xy)")
                        && fragmentText.contains("lightbaker_prepare_baked")
                        && fragmentText.contains("lightbaker_finish_surface")
                        && displayText.contains("encoded / max")
                        && displayText.contains("lightbaker_tone_map_aces"),
                "Editor preview does not decode HDR before albedo and ACES");
        String lighting = new String(project.getResource(
                "lightbaker/assets/baked_lighting.glsl").getContent(), StandardCharsets.UTF_8);
        require(lighting.contains("/builtins/materials/gltf_sampling.glsl")
                        && lighting.contains("/builtins/materials/gltf_lighting.glsl")
                        && lighting.contains("pbr_evaluate_direct_lighting(")
                        && lighting.contains("lighting.direct.diffuse = vec3(0.0)")
                        && lighting.contains("lighting.indirect.diffuse += material.diffuseColor")
                        && lighting.contains("pbr_compose_lighting("),
                "Baked diffuse should preserve the built-in glTF specular lighting");
    }

    // The controllers bind by texture unit. Check Bob's actual sampler order
    // because a shader can compile successfully with the atlas or SH maps
    // assigned to the wrong units.
    private static void verifyReceiverSamplers(IResource resource) throws Exception {
        MaterialDesc material = MaterialDesc.parseFrom(resource.getContent());
        String path = resource.getPath();
        boolean probe = path.contains("/probe_lit");
        List<String> expected = new ArrayList<>();
        if (!probe) {
            expected.add("lightmap");
        }
        expected.addAll(Arrays.asList(
                "PbrMetallicRoughness_baseColorTexture",
                "PbrMetallicRoughness_metallicRoughnessTexture",
                "PbrMaterial_normalTexture", "PbrMaterial_occlusionTexture",
                "PbrMaterial_emissiveTexture"));
        if (path.contains("/probe_lit_gpu")) {
            expected.addAll(Arrays.asList(
                    "probe_sh_r_texture", "probe_sh_g_texture", "probe_sh_b_texture"));
            if (path.endsWith("_l2.materialc")) {
                expected.addAll(Arrays.asList("probe_sh_r_l2_texture", "probe_sh_g_l2_texture",
                        "probe_sh_b_l2_texture", "probe_sh_l2_last_texture"));
            }
        }
        if (probe) {
            expected.add("probe_sun_texture");
        }
        List<String> actual = new ArrayList<>();
        for (MaterialDesc.Sampler sampler : material.getSamplersList()) {
            actual.add(sampler.getName());
        }
        require(actual.equals(expected), "Unexpected sampler order for " + path + ": " + actual);
    }

    private static void verifyBakedExample(Project project, String name) throws Exception {
        String path = "examples/" + name + "/" + name;
        IResource collection = project.getResource(path + ".collection");
        require(collection.exists(), "Missing collection: " + path);
        String collectionText = new String(collection.getContent(), StandardCharsets.UTF_8);
        // Cornell places its receiver in the collection. Gallery spawns one per ball.
        String receiverText = collectionText;
        if ("gallery".equals(name)) {
            String factory = new String(project.getResource("examples/gallery/ball.factory").getContent(),
                    StandardCharsets.UTF_8);
            require(collectionText.contains("/examples/gallery/ball.factory")
                            && factory.contains("/examples/gallery/ball.go"),
                    "Gallery does not spawn the ball prototype");
            receiverText = new String(project.getResource("examples/gallery/ball.go").getContent(),
                    StandardCharsets.UTF_8);
        }
        require(receiverText.contains("probe_volume_receiver.script")
                        && receiverText.contains(name + ".probevolumec")
                        && collectionText.contains(
                                "component: \\\"/" + path + ".lightmap\\\"")
                        && collectionText.contains(
                                "component: \\\"/" + path + ".probevolume\\\"")
                        && collectionText.contains(
                                "component: \\\"/lightbaker/assets/tone_mapping.model\\\""),
                path + " does not attach its baked lightmap and probe-volume resources");

        Class<? extends Builder> collectionBuilderClass =
                project.getBuilderFromExtension(collection);
        require(collectionBuilderClass != null, "Bob did not register the collection builder");
        Builder collectionBuilder = collectionBuilderClass.getDeclaredConstructor().newInstance();
        collectionBuilder.setProject(project);
        Task collectionTask = collectionBuilder.create(collection);
        boolean probeReachable = false;
        boolean lightmapReachable = false;
        for (IResource gameObject : collectionTask.getInputs()) {
            if (!gameObject.getPath().endsWith(".goc")) {
                continue;
            }
            Task producer = findProducer(project, gameObject);
            if (producer != null) {
                List<String> inputs = resourcePaths(producer.getInputs());
                probeReachable |= containsPathEnding(inputs, name + ".probevolumec");
                lightmapReachable |= containsPathEnding(inputs, name + ".lightmapc");
            }
        }
        require(probeReachable && lightmapReachable,
                path + " build graph does not retain both baked resource types");
    }

    private static void verifyProbeReceiver(Project project) throws Exception {
        IResource material = project.getResource("lightbaker/assets/probe_lit.material");
        IResource gpuMaterial = project.getResource("lightbaker/assets/probe_lit_gpu.material");
        IResource fragment = project.getResource("lightbaker/assets/probe_lit.fp");
        IResource gpuFragment = project.getResource("lightbaker/assets/probe_lit_gpu.fp");
        IResource gpuL2Material = project.getResource(
                "lightbaker/assets/probe_lit_gpu_l2.material");
        IResource gpuL2Fragment = project.getResource(
                "lightbaker/assets/probe_lit_gpu_l2.fp");
        IResource controller = project.getResource(
                "lightbaker/assets/probe_volume_receiver.script");
        IResource hdrRender = project.getResource("lightbaker/assets/hdr.render");
        IResource hdrRenderScript = project.getResource(
                "lightbaker/assets/hdr.render_script");
        IResource toneMappingMaterial = project.getResource(
                "lightbaker/assets/tone_mapping.material");
        IResource toneMappingFragment = project.getResource(
                "lightbaker/assets/tone_mapping.fp");
        IResource toneMappingVertex = project.getResource(
                "lightbaker/assets/tone_mapping.vp");
        IResource toneMappingModel = project.getResource(
                "lightbaker/assets/tone_mapping.model");
        IResource gameProject = project.getResource("game.project");
        IResource nativeVolume = project.getResource(
                "lightbaker/src/res_probevolume.cpp");
        IResource model = project.getResource("examples/cornell/probe_receiver.model");
        require(material.exists() && gpuMaterial.exists() && gpuL2Material.exists()
                        && fragment.exists() && gpuFragment.exists()
                        && gpuL2Fragment.exists()
                        && hdrRender.exists() && hdrRenderScript.exists()
                        && toneMappingMaterial.exists() && toneMappingFragment.exists()
                        && toneMappingVertex.exists() && toneMappingModel.exists()
                        && gameProject.exists()
                        && controller.exists() && nativeVolume.exists()
                        && model.exists(),
                "Missing reusable probe receiver assets");
        String fragmentText = new String(fragment.getContent(), StandardCharsets.UTF_8);
        String gpuFragmentText = new String(gpuFragment.getContent(), StandardCharsets.UTF_8);
        String gpuL2FragmentText = new String(
                gpuL2Fragment.getContent(), StandardCharsets.UTF_8);
        String materialText = new String(material.getContent(), StandardCharsets.UTF_8);
        String gpuMaterialText = new String(gpuMaterial.getContent(), StandardCharsets.UTF_8);
        String controllerText = new String(controller.getContent(), StandardCharsets.UTF_8);
        String hdrRenderScriptText = new String(
                hdrRenderScript.getContent(), StandardCharsets.UTF_8);
        String toneMappingFragmentText = new String(
                toneMappingFragment.getContent(), StandardCharsets.UTF_8);
        String toneMappingVertexText = new String(
                toneMappingVertex.getContent(), StandardCharsets.UTF_8);
        String toneMappingModelText = new String(
                toneMappingModel.getContent(), StandardCharsets.UTF_8);
        String gameProjectText = new String(
                gameProject.getContent(), StandardCharsets.UTF_8);
        String nativeVolumeText = new String(nativeVolume.getContent(), StandardCharsets.UTF_8)
                .replaceAll("\\s+", " ");
        String modelText = new String(model.getContent(), StandardCharsets.UTF_8);
        require(gameProjectText.contains("main_collection = /examples/gallery/gallery.collectionc")
                        || gameProjectText.contains("main_collection = /examples/cornell/cornell.collectionc"),
                "The example must launch the gallery or Cornell box");
        require(fragmentText.contains("probe_sh_r")
                        && fragmentText.contains("probe_sh_g")
                        && fragmentText.contains("probe_sh_b")
                        && fragmentText.contains("baked_lighting.glsl")
                        && fragmentText.contains("0.4886025119")
                        && fragmentText.contains("probe_sh_r_l2")
                        && fragmentText.contains("0.5462742153")
                        && !fragmentText.contains("tone_map_aces")
                        && !fragmentText.contains("probe_params.z")
                        && fragmentText.contains("surface.worldNormal")
                        && materialText.contains("/builtins/materials/gltf_instanced.vp")
                        && materialText.contains(
                                "name: \"PbrMetallicRoughness_baseColorTexture\"")
                        && materialText.contains("x: 3.5449077"),
                "Probe receiver CPU shader does not combine world-space SH with PBR lighting");
        require(!fragmentText.contains("sampler3D")
                        && !materialText.contains("probe_sh_r_texture"),
                "Editor-facing probe material must not expose unsupported sampler3D uniforms");
        require(gpuFragmentText.contains("sampler3D probe_sh_r_texture")
                        && gpuFragmentText.contains("probe_volume_min.w")
                        && gpuFragmentText.contains("texture(probe_sh_r_texture, uvw)")
                        && gpuMaterialText.contains("name: \"probe_sh_r_texture\"")
                        && gpuMaterialText.contains("name: \"probe_sh_g_texture\"")
                        && gpuMaterialText.contains("name: \"probe_sh_b_texture\"")
                        && gpuMaterialText.contains("name: \"probe_volume_min\"")
                        && gpuMaterialText.contains("FILTER_MODE_MIN_LINEAR"),
                "GPU material does not expose the 3D coefficient textures");
        require(gpuL2FragmentText.contains("sampler3D probe_sh_r_l2_texture")
                        && gpuL2FragmentText.contains("sampler3D probe_sh_l2_last_texture")
                        && gpuL2FragmentText.contains("0.5462742153"),
                "GPU material does not evaluate all nine L2 coefficients");
        require(toneMappingFragmentText.contains("tone_map_aces")
                        && toneMappingFragmentText.contains("tone_mapping_params.x")
                        && toneMappingVertexText.contains(
                                "vec4(position.x, position.z, 0.0, 1.0)")
                        && toneMappingVertexText.contains(
                                "vec2(texcoord0.x, 1.0 - texcoord0.y)")
                        && toneMappingModelText.contains("quad_2x2.gltf")
                        && hdrRenderScriptText.contains("TEXTURE_FORMAT_RGBA16F")
                        && hdrRenderScriptText.contains("TEXTURE_FORMAT_RGBA32F")
                        && hdrRenderScriptText.contains("render.set_render_target")
                        && hdrRenderScriptText.contains("render.enable_texture")
                        && hdrRenderScriptText.contains(
                                "{ constants = self.tone_mapping_constants }")
                        && hdrRenderScriptText.contains("set_exposure")
                        && gameProjectText.contains(
                                "render = /lightbaker/assets/hdr.renderc")
                        && gameProjectText.contains("exposure = 0.35"),
                "Global HDR render path does not apply one final exposure and ACES pass");
        require(controllerText.contains("lightbaker.sample_probe_volume")
                        && controllerText.contains("get_probe_volume_texture_data")
                        && controllerText.contains("graphics.TEXTURE_TYPE_3D")
                        && controllerText.contains("graphics.TEXTURE_FORMAT_RGBA32F")
                        && controllerText.contains("prefer_gpu_sampling")
                        && controllerText.contains("resource.material(\"/lightbaker/assets/probe_lit_gpu.material\")")
                        && controllerText.contains("resource.material(\"/lightbaker/assets/probe_lit_gpu_l2.material\")")
                        && controllerText.contains(
                                "go.set(receiver, \"texture\" .. (index + 4), texture)")
                        && !controllerText.contains("go.set(receiver, \"probe_sh_r_texture\"")
                        && controllerText.indexOf(
                                "go.set(receiver, \"texture\" .. (index + 4), texture)")
                                < controllerText.indexOf("go.set(receiver, \"material\",")
                        && controllerText.contains("pcall(go.set, receiver, \"material\", cpu_material)")
                        && controllerText.contains("self.gpu_volume.sh_order")
                        && controllerText.contains("go.get_world_position()")
                        && controllerText.contains("probe_sh_r"),
                "Probe receiver controller does not bind texture units safely with a CPU fallback");
        require(nativeVolumeText.contains(
                        "streams[channel] + probe_index * strides[channel]")
                        && !nativeVolumeText.contains(
                                "(uint8_t*) streams[channel] + probe_index * strides[channel]"),
                "Probe coefficient packing must apply Defold buffer strides as float elements");
        require(modelText.contains("/lightbaker/assets/probe_lit.material"),
                "Animated receiver does not use the reusable probe material");
        verifyBakedExample(project, "cornell");
        verifyBakedExample(project, "gallery");

        Class<? extends Builder> materialBuilderClass =
                project.getBuilderFromExtension(material);
        require(materialBuilderClass != null, "Bob did not register the material builder");
        for (IResource shaderMaterial : Arrays.asList(
                material, gpuMaterial, gpuL2Material, toneMappingMaterial,
                project.getResource("lightbaker/assets/lightmapped.material"))) {
            Builder builder = materialBuilderClass.getDeclaredConstructor().newInstance();
            builder.setProject(project);
            Task materialTask = builder.create(shaderMaterial);
            buildRecursively(project, materialTask, new HashSet<>());
            if (!shaderMaterial.equals(toneMappingMaterial)) {
                verifyReceiverSamplers(materialTask.output(0));
            }
        }

        Class<? extends Builder> renderBuilderClass = project.getBuilderFromExtension(hdrRender);
        require(renderBuilderClass != null, "Bob did not register the render builder");
        Builder renderBuilder = renderBuilderClass.getDeclaredConstructor().newInstance();
        renderBuilder.setProject(project);
        Task renderTask = renderBuilder.create(hdrRender);
        require(renderTask.output(0).getPath().endsWith("hdr.renderc")
                        && containsPathEnding(
                                resourcePaths(renderTask.getInputs()),
                                "lightbaker/assets/hdr.render_scriptc"),
                "HDR render resource did not retain its compiled render script");

        Class<? extends Builder> scriptBuilderClass =
                project.getBuilderFromExtension(controller);
        require(scriptBuilderClass != null, "Bob did not register the script builder");
        Builder scriptBuilder = scriptBuilderClass.getDeclaredConstructor().newInstance();
        scriptBuilder.setProject(project);
        Task scriptTask = scriptBuilder.create(controller);
        require(scriptTask.output(0).getPath().endsWith(
                        "probe_volume_receiver.scriptc"),
                "Probe receiver controller did not produce a script task");
    }

    private static void verifyProbeVolume(Project project) throws Exception {
        IResource source = project.getResource("examples/cornell/cornell.probevolume");
        IResource editorPlugin = project.getResource(
                "lightbaker/editor/src/lightbaker.clj");
        require(source.exists(), "Missing examples/cornell/cornell.probevolume");
        require(editorPlugin.exists(), "Missing typed .probevolume Editor plugin");
        String editorPluginText = new String(
                editorPlugin.getContent(), StandardCharsets.UTF_8);
        require(editorPluginText.contains(
                        "value-count (max (count existing) (inc index))")
                        && editorPluginText.contains(
                                "g/update-property node-id :pb assoc-form-value path 0.0")
                        && editorPluginText.contains("valid-source-bounds?")
                        && editorPluginText.contains(
                                "Keep the scene/form metrics alive"),
                "Probe-volume form edits must preserve repeated XYZ fields and tolerate partial values");
        Class<? extends Builder> builderClass = project.getBuilderFromExtension(source);
        require(builderClass != null, "Bob did not register a builder for .probevolume");
        require(PROBE_BUILDER_CLASS.equals(builderClass.getName()),
                "Unexpected probe builder: " + builderClass.getName());
        BuilderParams params = builderClass.getAnnotation(BuilderParams.class);
        require(params != null && ".probevolumec".equals(params.outExt())
                        && params.isCacheble(),
                "Probe builder must be a cacheable .probevolumec builder");

        Builder builder = builderClass.getDeclaredConstructor().newInstance();
        builder.setProject(project);
        Task task = builder.create(source);
        List<String> inputs = resourcePaths(task.getInputs());
        require(containsPathEnding(inputs, "examples/cornell/cornell.collection")
                        && containsPathEnding(inputs, "examples/cornell/cornell.model")
                        && containsPathEnding(inputs, "examples/cornell/cornell.meshsetc")
                        && containsPathEnding(
                                inputs, "lightbaker/assets/lightmapped.materialc"),
                "Probe volume task dependencies are incomplete: " + inputs);
        require(!containsPathEnding(inputs, "lightmap_neutral.texturec")
                        && !containsPathEnding(inputs, "lightmap_neutral.png"),
                "Probe bake depends on the display-only lightmap: " + inputs);
        require(task.getOutputs().size() == 5,
                "Five Z layers must emit metadata, two bricks, diagnostics, and preview");
        require(task.output(0).getPath().endsWith("cornell.probevolumec")
                        && task.output(1).getPath().endsWith(
                                "cornell_probe_brick_0.probebrickc")
                        && task.output(2).getPath().endsWith(
                                "cornell_probe_brick_1.probebrickc")
                        && task.output(3).getPath().endsWith(
                                "cornell_probe_diagnostics.json")
                        && task.output(4).getPath().endsWith(
                                "cornell_probe_preview.png"),
                "Probe output names are unstable");

        // The primary lightmap task built the same Cornell MeshSet and
        // material dependencies earlier in this verifier. Reuse those output
        // resources here, matching Bob's shared task graph behavior.
        builder.build(task);
        for (IResource output : task.getOutputs()) {
            require(output.getContent() != null && output.getContent().length > 0,
                    "Probe builder emitted an empty output: " + output.getPath());
        }

        ClassLoader loader = builderClass.getClassLoader();
        Class<?> volumeClass = Class.forName(
                "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeVolume", true, loader);
        Object volume = volumeClass.getMethod("parseFrom", byte[].class)
                .invoke(null, (Object) task.output(0).getContent());
        require(((Integer) volumeClass.getMethod("getFormatVersion").invoke(volume)) == 1,
                "Runtime probe metadata has the wrong format version");
        require(((Integer) volumeClass.getMethod("getShOrder").invoke(volume)) == 2,
                "Cornell scene must exercise the L2 quality tier");
        require(((Integer) volumeClass.getMethod("getGridX").invoke(volume)) == 5
                        && ((Integer) volumeClass.getMethod("getGridY").invoke(volume)) == 5
                        && ((Integer) volumeClass.getMethod("getGridZ").invoke(volume)) == 5,
                "Runtime probe metadata has the wrong grid");
        @SuppressWarnings("unchecked")
        List<Object> refs = (List<Object>) volumeClass.getMethod("getBricksList")
                .invoke(volume);
        require(refs.size() == 2, "Runtime metadata must reference two probe bricks");

        Class<?> brickClass = Class.forName(
                "com.defold.lightbaker.proto.ProbeVolumeDDF$ProbeBrick", true, loader);
        int[] expectedDepths = {4, 1};
        for (int index = 0; index < expectedDepths.length; index++) {
            Object brick = brickClass.getMethod("parseFrom", byte[].class)
                    .invoke(null, (Object) task.output(index + 1).getContent());
            int depth = (Integer) brickClass.getMethod("getGridZ").invoke(brick);
            require(depth == expectedDepths[index], "Probe brick has the wrong Z depth");
            int probeCount = 5 * 5 * depth;
            require(((Integer) brickClass.getMethod("getShCoefficientsCount").invoke(brick))
                            == probeCount * 27
                            && ((Integer) brickClass.getMethod("getRelocationOffsetsCount")
                                    .invoke(brick)) == probeCount * 3
                            && ((Integer) brickClass.getMethod("getValidityCount").invoke(brick))
                                    == probeCount
                            && ((Integer) brickClass.getMethod("getInitialValidityCount")
                                    .invoke(brick)) == probeCount
                            && ((Integer) brickClass.getMethod("getSampleVarianceCount")
                                    .invoke(brick)) == probeCount,
                    "Probe brick arrays do not match their topology");
        }
        String diagnostics = new String(task.output(3).getContent(), StandardCharsets.UTF_8);
        require(diagnostics.contains("\"brick_count\": 2")
                        && diagnostics.contains("\"traced_rays\":")
                        && diagnostics.contains("\"cache\":")
                        && diagnostics.contains("\"invalid_percentage\":")
                        && diagnostics.contains("\"runtime_memory_bytes\":")
                        && diagnostics.contains("\"receiver_preview\":")
                        && diagnostics.contains("\"probes\":"),
                "Combined probe diagnostics are incomplete: " + diagnostics);
        byte[] preview = task.output(4).getContent();
        require(preview.length > 8
                        && (preview[0] & 0xff) == 0x89
                        && preview[1] == 'P'
                        && preview[2] == 'N'
                        && preview[3] == 'G',
                "Combined probe preview is not a PNG");
        verifyProbeReceiver(project);
        System.out.println("Compiled " + source.getPath() + " -> " + task.output(0).getPath());
    }

    private static List<?> extractModels(
            Project project,
            ClassLoader pluginLoader,
            IResource source,
            Task task) throws Exception {
        Object descriptor = parseLightmap(pluginLoader, source);
        Object discovery = discover(project, pluginLoader, source.getPath()).get(0);
        Class<?> extractorClass = Class.forName(
                "com.defold.extension.pipeline.ModelExtractor",
                true,
                pluginLoader);
        return (List<?>) extractorClass
                .getMethod(
                        "extract",
                        Project.class,
                        IResource.class,
                        descriptor.getClass(),
                        discovery.getClass(),
                        Task.class)
                .invoke(null, project, source, descriptor, discovery, task);
    }

    private static Object assembleScene(
            Project project, ClassLoader pluginLoader, IResource source, List<?> models)
            throws Exception {
        Object descriptor = parseLightmap(pluginLoader, source);
        Object discovery = discover(project, pluginLoader, source.getPath()).get(0);
        Class<?> assemblerClass = Class.forName(
                "com.defold.extension.pipeline.BakeSceneAssembler",
                true,
                pluginLoader);
        Object assembled = assemblerClass
                .getMethod(
                        "assemble",
                        Project.class,
                        IResource.class,
                        descriptor.getClass(),
                        discovery.getClass(),
                        List.class)
                .invoke(null, project, source, descriptor, discovery, models);
        return assembled.getClass().getMethod("getScene").invoke(assembled);
    }

    private static Task galleryTask(Project project, IResource source) throws Exception {
        Builder builder = project.getBuilderFromExtension(source).getDeclaredConstructor().newInstance();
        builder.setProject(project);
        Task task = builder.create(source);
        require(containsPathEnding(resourcePaths(task.getInputs()), "examples/gallery/orbit.png"),
                source.getPath() + " must track the painting texture");
        return task;
    }

    private static void verifyGalleryTextures(Project project, ClassLoader pluginLoader)
            throws Exception {
        galleryTask(project, project.getResource("examples/gallery/gallery.probevolume"));
        IResource source = project.getResource("examples/gallery/gallery.lightmap");
        Task lightmap = galleryTask(project, source);
        // Both scenes share the lightmapped material already compiled for Cornell.
        buildMeshSetDependencies(project, lightmap);
        List<?> models = extractModels(project, pluginLoader, source, lightmap);
        Object orbit = invokeList(models.get(0), "getMaterials").get(0);
        require(invokeString(orbit, "getSlot").equals("Orbit")
                        && invokeInt(orbit, "getSourceBaseColorTextureIndex") == 0,
                "Gallery painting lost its glTF base-color texture index");
        Object scene = assembleScene(project, pluginLoader, source, models);
        Object painting = invokeList(scene, "getMaterialsList").get(0);
        require((Boolean) painting.getClass().getMethod("hasBaseColorBinding").invoke(painting),
                "Gallery painting image was not bound to the bake material");
        Object binding = painting.getClass().getMethod("getBaseColorBinding").invoke(painting);
        require(binding.getClass().getMethod("getWrapU").invoke(binding).toString().contains("REPEAT"),
                "Gallery painting did not inherit the Defold material sampler settings");
        Object texture = invokeList(scene, "getTexturesList").get(0);
        ByteString pixels = (ByteString) texture.getClass().getMethod("getPixels").invoke(texture);
        require(!pixels.isEmpty() && invokeInt(texture, "getWidth") == 512
                        && invokeString(texture, "getResourcePath").endsWith("examples/gallery/orbit.png"),
                "Gallery painting was not decoded from its Defold model assignment");
    }

    private static void verifyModelExtraction(
            Project project,
            ClassLoader pluginLoader,
            IResource source,
            Task task) throws Exception {
        List<?> models = extractModels(project, pluginLoader, source, task);
        require(models.size() == 1, "Expected one extracted Cornell model");
        Object model = models.get(0);
        require("/fixture#model".equals(invokeString(model, "getComponentPath")),
                "Unexpected extracted model component path");
        require("/examples/cornell/cornell.gltf".equals(
                        invokeString(model, "getMeshResourcePath")),
                "Unexpected extracted mesh resource");

        Object meshSet = model.getClass().getMethod("getMeshSet").invoke(model);
        require(((Integer) meshSet.getClass().getMethod("getModelsCount").invoke(meshSet)) > 0,
                "Compiled MeshSet contains no models");
        Object bakeScene = assembleScene(project, pluginLoader, source, models);
        List<?> bakeLights = (List<?>) bakeScene.getClass()
                .getMethod("getLightsList")
                .invoke(bakeScene);
        require(componentPaths(bakeLights).equals(Arrays.asList(
                        "/ambient_light#light", "/point_light#light")),
                "Bake scene must contain only the collection's engine light components: "
                        + componentPaths(bakeLights));
        require(invokeList(bakeScene, "getTexturesList").isEmpty(),
                "The Cornell room and sphere should use solid base colors");
        Object bakeMesh = ((List<?>) bakeScene.getClass()
                .getMethod("getMeshesList")
                .invoke(bakeScene)).get(0);
        @SuppressWarnings("unchecked")
        List<Float> bakedUv = (List<Float>) bakeMesh.getClass()
                .getMethod("getLightmapUvList")
                .invoke(bakeMesh);
        Object rigModel = meshSet.getClass().getMethod("getModels", int.class)
                .invoke(meshSet, 0);
        Object rigMesh = rigModel.getClass().getMethod("getMeshes", int.class)
                .invoke(rigModel, 0);
        float compiledU = (Float) rigMesh.getClass()
                .getMethod("getTexcoord1", int.class)
                .invoke(rigMesh, 0);
        float compiledV = (Float) rigMesh.getClass()
                .getMethod("getTexcoord1", int.class)
                .invoke(rigMesh, 1);
        require(Math.abs(bakedUv.get(0) - compiledU) < 0.0001f
                        && Math.abs(bakedUv.get(1) - (1.0f - compiledV)) < 0.0001f,
                "Bake UVs did not restore Defold's source-image V convention");
        List<?> materials = invokeList(model, "getMaterials");
        require(materials.size() == 3,
                "Expected the Cornell sphere and box to share the white material");
        List<String> expectedSlots = Arrays.asList(
                "FixtureMaterial", "RedWall", "GreenWall");
        List<List<Float>> expectedColors = Arrays.asList(
                Arrays.asList(0.8f, 0.8f, 0.8f, 1.0f),
                Arrays.asList(0.63f, 0.065f, 0.05f, 1.0f),
                Arrays.asList(0.14f, 0.45f, 0.091f, 1.0f));
        for (int materialIndex = 0; materialIndex < materials.size(); materialIndex++) {
            Object material = materials.get(materialIndex);
            require(expectedSlots.get(materialIndex).equals(invokeString(material, "getSlot")),
                    "Imported Cornell material slot was not retained");
            Object bakeMaterial = material.getClass()
                    .getMethod("getBakeMaterial")
                    .invoke(material);
            @SuppressWarnings("unchecked")
            List<Float> baseColor = (List<Float>) bakeMaterial.getClass()
                    .getMethod("getBaseColorList")
                    .invoke(bakeMaterial);
            require(baseColor.equals(expectedColors.get(materialIndex)),
                    "Cornell material/base color mismatch: " + baseColor);
        }
    }

    private static void verifyComponentTextureSelection(ClassLoader pluginLoader)
            throws Exception {
        ModelDesc.Builder model = ModelDesc.newBuilder();
        TextFormat.merge("mesh: \"/examples/cornell/cornell.gltf\"\n"
                + "materials { name: \"RedWall\" material: \"/lightbaker/assets/lightmapped.material\"\n"
                + "  textures { sampler: \"lightmap\" texture: \"/ignored.png\" }\n"
                + "  textures { sampler: \"PbrMaterial_normalTexture\" texture: \"/normal.png\" }\n"
                + "  textures { sampler: \"PbrMetallicRoughness_metallicRoughnessTexture\" "
                + "texture: \"/metal.png\" }\n"
                + "  textures { sampler: \"PbrMetallicRoughness_baseColorTexture\" "
                + "texture: \"/builtins/assets/images/logo/logo_256.png\" }\n"
                + "  textures { sampler: \"emissive_map\" "
                + "texture: \"/examples/cornell/cornell_lightmap_preview.png\" }\n"
                + "}\n", model);
        Class<?> extractorClass = Class.forName(
                "com.defold.extension.pipeline.ModelExtractor", true, pluginLoader);
        List<?> dependencies = (List<?>) extractorClass.getMethod("dependencyPaths", ModelDesc.class)
                .invoke(null, model.build());
        require(!dependencies.contains("/ignored.png")
                        && dependencies.contains("/examples/cornell/cornell_lightmap_preview.png"),
                "Only the lightmap sampler should be skipped: " + dependencies);
        Method assignedTexture = extractorClass.getDeclaredMethod(
                "assignedTexture", ModelDesc.class, String.class, boolean.class);
        assignedTexture.setAccessible(true);
        require("/builtins/assets/images/logo/logo_256.png".equals(
                        assignedTexture.invoke(null, model.build(), "RedWall", false)),
                "Model component base-color sampler was not selected");
        require("/examples/cornell/cornell_lightmap_preview.png".equals(
                        assignedTexture.invoke(null, model.build(), "RedWall", true)),
                "Model component emissive sampler was not selected");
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
        Object cornell = discover(
                project,
                pluginLoader,
                "examples/cornell/cornell.lightmap").get(0);
        List<?> cornellModels = invokeList(cornell, "getModelReferences");
        List<?> cornellLights = invokeList(cornell, "getLights");
        require(componentPaths(cornellModels).equals(Arrays.asList("/fixture#model")),
                "Unexpected Cornell model discovery: " + componentPaths(cornellModels));
        require(componentPaths(cornellLights).equals(Arrays.asList(
                        "/ambient_light#light", "/point_light#light")),
                "Unexpected Cornell light discovery: " + componentPaths(cornellLights));
        List<List<String>> expectedTags = Arrays.asList(
                Arrays.asList("light", "ambient_light"),
                Arrays.asList("light", "point_light"));
        for (int lightIndex = 0; lightIndex < cornellLights.size(); lightIndex++) {
            Data cornellLight = (Data) cornellLights.get(lightIndex)
                    .getClass()
                    .getMethod("getLight")
                    .invoke(cornellLights.get(lightIndex));
            require(cornellLight.getTagsList().equals(expectedTags.get(lightIndex)),
                    "Cornell light was not normalized with engine tags");
            if (lightIndex == 0) {
                double intensity = cornellLight.getData()
                        .getStruct()
                        .getFieldsMap()
                        .get("intensity")
                        .getNumber();
                require(Math.abs(intensity - 0.03) < 0.000001,
                        "Cornell ambient light did not retain its authored intensity");
            }
        }

        Object traversal = discover(
                project,
                pluginLoader,
                "utils/testdata/traversal/traversal.lightmap").get(0);
        List<?> traversalModels = invokeList(traversal, "getModelReferences");
        List<?> traversalLights = invokeList(traversal, "getLights");
        require(componentPaths(traversalModels).equals(Arrays.asList(
                        "/nested/child#model",
                        "/nested/parent#model")),
                "Nested filtering/order mismatch: " + componentPaths(traversalModels));
        require(componentPaths(traversalLights).equals(Arrays.asList(
                        "/nested/lamp#light",
                        "/nested/referenced_lamp#light",
                        "/test_lights#ambient",
                        "/test_lights#spot",
                        "/test_lights#sun")),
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
        require("/utils/testdata/traversal/test.point_light".equals(
                        invokeString(traversalLights.get(1), "getResourcePath")),
                "Referenced light did not retain its Defold resource path");
        @SuppressWarnings("unchecked")
        List<String> traversalDependencies = resourcePaths((List<IResource>) traversal
                .getClass()
                .getMethod("getDependencies")
                .invoke(traversal));
        require(containsPathEnding(traversalDependencies, "utils/testdata/traversal/root.collection")
                        && containsPathEnding(
                                traversalDependencies,
                                "utils/testdata/traversal/child.collection")
                        && containsPathEnding(traversalDependencies, "utils/testdata/traversal/model.go")
                        && containsPathEnding(traversalDependencies, "utils/testdata/traversal/light.go")
                        && containsPathEnding(
                                traversalDependencies,
                                "utils/testdata/traversal/test.point_light")
                        && containsPathEnding(
                                traversalDependencies,
                                "examples/cornell/cornell.model"),
                "Traversal source dependencies are incomplete: " + traversalDependencies);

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

        List<String> expectedTypes = Arrays.asList(
                "point_light", "point_light", "ambient_light", "spot_light", "directional_light");
        for (int i = 0; i < traversalLights.size(); i++) {
            Object light = traversalLights.get(i);
            String type = expectedTypes.get(i);
            require(type.equals(invokeString(light, "getLightType")),
                    "Unexpected engine light type for " + invokeString(light, "getComponentPath"));
            Data data = (Data) light.getClass().getMethod("getLight").invoke(light);
            require(data.getTagsList().equals(Arrays.asList("light", type)),
                    "Engine light tags were not normalized: " + data.getTagsList());
            if (type.equals("spot_light")) {
                double outerCone = data.getData().getStruct().getFieldsMap()
                        .get("outer_cone_angle").getNumber();
                require(Math.abs(outerCone - Math.toRadians(45)) < 0.000001,
                        "Spot outer cone was not converted from degrees to radians: " + outerCone);
            }
        }
    }

    private static void verifyDenoiserComparison(
            Project project,
            Class<? extends Builder> builderClass) throws Exception {
        List<String> resources = Arrays.asList(
                "utils/testdata/denoising/cornell_oidn.lightmap",
                "utils/testdata/denoising/cornell_no_denoise.lightmap");
        List<String> expectedDenoisers = Arrays.asList(
                "oidn-rtlightmap",
                "disabled");
        for (int index = 0; index < resources.size(); index++) {
            IResource resource = project.getResource(resources.get(index));
            require(resource.exists(), "Missing denoiser fixture " + resources.get(index));
            Builder builder = builderClass.getDeclaredConstructor().newInstance();
            builder.setProject(project);
            Task task = builder.create(resource);
            // The primary Cornell fixture above has already built the shared
            // mesh, material, shader, and texture dependencies.
            builder.build(task);

            String diagnostics = new String(
                    task.output(3).getContent(), StandardCharsets.UTF_8);
            require(diagnostics.contains(
                            "\"denoiser\":\"" + expectedDenoisers.get(index) + "\""),
                    "Unexpected A/B denoiser diagnostics: " + diagnostics);
            require(task.output(2).getContent() != null
                            && task.output(2).getContent().length > 8,
                    "Denoiser comparison did not emit a preview for " + resources.get(index));
        }
    }

    private static void verifyMultiAtlas(
            Project project,
            Class<? extends Builder> builderClass) throws Exception {
        IResource resource = project.getResource(
                "utils/testdata/traversal/multi_atlas.lightmap");
        require(resource.exists(), "Missing multi-atlas fixture");
        Builder builder = builderClass.getDeclaredConstructor().newInstance();
        builder.setProject(project);
        Task task = builder.create(resource);
        require(task.getOutputs().size() == 7,
                "Two atlases must emit metadata plus two output triples");
        require(task.output(1).getPath().endsWith("multi_atlas_lightmap.texturec")
                        && task.output(4).getPath().endsWith(
                                "multi_atlas_lightmap_1.texturec"),
                "Multi-atlas texture output names are unstable");
        require(task.output(2).getPath().endsWith("multi_atlas_lightmap_preview.png")
                        && task.output(5).getPath().endsWith(
                                "multi_atlas_lightmap_1_preview.png"),
                "Multi-atlas preview output names are unstable");
        // The primary Cornell fixture has already built the shared mesh,
        // material, shader, and texture dependencies used by traversal.
        builder.build(task);
        for (int atlasIndex = 0; atlasIndex < 2; atlasIndex++) {
            int textureOutput = 1 + atlasIndex * 3;
            require(task.output(textureOutput).getContent() != null
                            && task.output(textureOutput).getContent().length > 0,
                    "Multi-atlas builder emitted an empty texture");
            require(task.output(textureOutput + 1).getContent() != null
                            && task.output(textureOutput + 1).getContent().length > 8,
                    "Multi-atlas builder emitted an empty preview");
            String diagnostics = new String(
                    task.output(textureOutput + 2).getContent(), StandardCharsets.UTF_8);
            require(diagnostics.contains("\"status\":\"ok\"")
                            && diagnostics.contains("\"denoiser\":\"disabled\""),
                    "Multi-atlas diagnostics are incomplete: " + diagnostics);
        }

        ClassLoader pluginLoader = builderClass.getClassLoader();
        Class<?> lightmapClass = Class.forName(
                "com.defold.lightbaker.proto.LightmapDDF$Lightmap",
                true,
                pluginLoader);
        Object runtime = lightmapClass.getMethod("parseFrom", byte[].class)
                .invoke(null, (Object) task.output(0).getContent());
        @SuppressWarnings("unchecked")
        List<Object> atlases = (List<Object>) lightmapClass
                .getMethod("getAtlasesList")
                .invoke(runtime);
        require(atlases.size() == 2, "Expected two runtime atlas batches");
        List<String> expectedComponents = Arrays.asList(
                "/nested/child#model",
                "/nested/parent#model");
        for (int atlasIndex = 0; atlasIndex < atlases.size(); atlasIndex++) {
            Object atlas = atlases.get(atlasIndex);
            String expectedTexture = atlasIndex == 0
                    ? "/utils/testdata/traversal/multi_atlas_lightmap.texturec"
                    : "/utils/testdata/traversal/multi_atlas_lightmap_1.texturec";
            require(expectedTexture.equals(
                            atlas.getClass().getMethod("getTexture").invoke(atlas)),
                    "Runtime atlas references the wrong compiled texture");
            @SuppressWarnings("unchecked")
            List<Object> models = (List<Object>) atlas.getClass()
                    .getMethod("getModelsList")
                    .invoke(atlas);
            require(models.size() == 1,
                    "Models-per-atlas partitioning produced the wrong batch size");
            Object model = models.get(0);
            require(expectedComponents.get(atlasIndex).equals(
                            model.getClass().getMethod("getComponentPath").invoke(model)),
                    "Runtime atlas model order is not canonical");
            require(((Integer) model.getClass().getMethod("getAtlasIndex").invoke(model))
                            == atlasIndex,
                    "Runtime model has the wrong atlas index");
            require(!((Boolean) model.getClass().getMethod("getBatchable").invoke(model)),
                    "Multi-material traversal fixture must use the uniform fallback");
        }
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 1, "Expected the project root as the only argument");
        String root = Path.of(args[0]).toAbsolutePath().normalize().toString();

        try (Project project = new Project(
                new DefaultFileSystem(),
                root,
                "build/lightbaker-verifier")) {
            project.loadProjectFile();
            // The Gallery camera uses Vantage. Mount the same cached libraries as the bake and preview.
            String[] libraries = project.getProjectProperties().getStringArrayValue("project", "dependencies");
            project.setLibUrls(Arrays.stream(libraries).map(URI::create).collect(Collectors.toList()));
            project.mount(new ClassLoaderResourceScanner());
            project.scanJavaClasses();

            IResource source = project.getResource("examples/cornell/cornell.lightmap");
            require(source.exists(), "Missing examples/cornell/cornell.lightmap");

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
            Task task = builder.create(source);
            List<String> taskInputs = resourcePaths(task.getInputs());
            require(containsPathEnding(taskInputs, "examples/cornell/cornell.collection")
                            && containsPathEnding(taskInputs, "examples/cornell/cornell.model")
                            && containsPathEnding(taskInputs, "examples/cornell/cornell.meshsetc")
                            && containsPathEnding(
                                    taskInputs,
                                    "lightbaker/assets/lightmapped.materialc")
                            && !containsPathEnding(taskInputs, "lightmap_neutral.texturec")
                            && !containsPathEnding(taskInputs, "lightmap_neutral.png"),
                    "Lightmap task dependencies are incomplete: " + taskInputs);

            buildMeshSetDependencies(project, task);
            buildMaterialDependencies(project, task);
            verifyModelExtraction(project, builderClass.getClassLoader(), source, task);
            builder.build(task);

            byte[] output = task.output(0).getContent();
            require(output != null && output.length > 0, "Builder emitted an empty .lightmapc");
            require(task.output(0).getPath().endsWith("cornell.lightmapc"),
                    "Unexpected output path: " + task.output(0).getPath());
            require(task.getOutputs().size() == 4,
                    "Expected metadata, texture, preview, and diagnostics outputs");
            require(task.output(1).getPath().endsWith("cornell_lightmap.texturec"),
                    "Unexpected texture output path: " + task.output(1).getPath());
            require(task.output(1).getContent() != null
                            && task.output(1).getContent().length > 0,
                    "Builder emitted an empty compiled texture");
            require(task.output(2).getPath().endsWith("cornell_lightmap_preview.png"),
                    "Unexpected preview output path: " + task.output(2).getPath());
            byte[] preview = task.output(2).getContent();
            require(preview != null && preview.length > 8
                            && (preview[0] & 0xff) == 0x89
                            && preview[1] == 'P'
                            && preview[2] == 'N'
                            && preview[3] == 'G',
                    "Builder emitted an invalid PNG preview");
            require(task.output(3).getPath().endsWith("cornell_lightmap_diagnostics.json"),
                    "Unexpected diagnostics output path: " + task.output(3).getPath());
            // Parse the published JSON so unescaped Windows paths cannot pass a substring check.
            JsonNode diagnostics = new ObjectMapper().readTree(task.output(3).getContent());
            require("ok".equals(diagnostics.path("status").asText())
                            && diagnostics.path("triangles").isIntegralNumber()
                            && diagnostics.path("overlap_texels").isIntegralNumber()
                            && "oidn-rtlightmap".equals(diagnostics.path("denoiser").asText())
                            && diagnostics.path("output").asText().endsWith(".hdr")
                            && diagnostics.path("preview").asText().endsWith(".png"),
                    "Builder emitted incomplete diagnostics: " + diagnostics);

            ClassLoader pluginLoader = builderClass.getClassLoader();
            Class<?> lightmapClass = Class.forName(
                    "com.defold.lightbaker.proto.LightmapDDF$Lightmap",
                    true,
                    pluginLoader);
            Method parseFrom = lightmapClass.getMethod("parseFrom", byte[].class);
            Object runtime = parseFrom.invoke(null, (Object) output);
            require(((Integer) lightmapClass.getMethod("getFormatVersion").invoke(runtime)) == 2,
                    "Runtime metadata has the wrong format version");
            require("/examples/cornell/cornell_lightmap.texturec".equals(
                            lightmapClass.getMethod("getTexture").invoke(runtime)),
                    "Runtime metadata references the wrong compiled atlas");
            int runtimeWidth = (Integer) lightmapClass.getMethod("getWidth").invoke(runtime);
            int runtimeHeight = (Integer) lightmapClass.getMethod("getHeight").invoke(runtime);
            require(runtimeWidth > 0 && runtimeHeight > 0,
                    "Runtime metadata has the wrong atlas dimensions");
            @SuppressWarnings("unchecked")
            List<Object> runtimeModels = (List<Object>) lightmapClass
                    .getMethod("getModelsList")
                    .invoke(runtime);
            require(runtimeModels.size() == 1, "Expected one runtime model mapping");
            Object runtimeModel = runtimeModels.get(0);
            require("/fixture#model".equals(runtimeModel.getClass()
                            .getMethod("getComponentPath")
                            .invoke(runtimeModel)),
                    "Runtime model mapping has the wrong component path");
            require(((List<?>) runtimeModel.getClass()
                            .getMethod("getLightmapScaleOffsetList")
                            .invoke(runtimeModel)).size() == 4,
                    "Runtime model mapping has an invalid scale/offset");
            require(((List<?>) lightmapClass.getMethod("getAtlasesList")
                            .invoke(runtime)).size() == 1,
                    "Single-atlas metadata did not emit one runtime batch");

            verifyDiscovery(project, pluginLoader);
            verifyComponentTextureSelection(pluginLoader);
            verifyGalleryTextures(project, pluginLoader);
            verifyController(project);
            verifyInstancedLightmapMaterial(project);
            verifySettingsValidation(builderClass, source);
            verifyDenoiserComparison(project, builderClass);
            verifyMultiAtlas(project, builderClass);
            verifyProbeVolume(project);

            System.out.println("Discovered " + builderClass.getName());
            System.out.println("Compiled " + source.getPath() + " -> " + task.output(0).getPath());
            System.out.println(
                    "Verified traversal, lights, lightmaps, probe bricks, probe metadata, GPU/CPU receiver assets, host caches, diagnostics, settings and dependencies");
        }
    }
}

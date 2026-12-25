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
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

import com.defold.lightbaker.proto.LightbakerDDF.SurfaceGIDesc;
import com.dynamo.bob.Project;
import com.dynamo.bob.pipeline.ProtoUtil;
import com.dynamo.gameobject.proto.GameObject.CollectionDesc;
import com.dynamo.gameobject.proto.GameObject.PrototypeDesc;
import com.google.protobuf.TextFormat;

/**
 * Export a playable copy of the authored graph. Native lights have no
 * per-component disable switch on the target engine. Strip only the baked
 * components, preserving game objects, their children and all transforms.
 */
final class SurfaceGIProject {
    private final Map<String, String> files = new LinkedHashMap<>();
    private final Set<String> remove = new HashSet<>();
    private final String folder;
    private int next;
    private final Map<String, SurfaceReceiverMesh> meshes = new LinkedHashMap<>();
    private final Map<String, String> models = new LinkedHashMap<>();
    private final Map<String, String> sources = new LinkedHashMap<>();
    private int vertices;
    private int skipped;
    boolean smoothCurves;
    SurfaceGIDesc descriptor;

    String reflectionPath() {
        return folder + "reflections.rpl";
    }

    // The host iterates every instance, including meshes we cannot rewrite.
    // Always advance the offset, including on the fallback path.
    void bind(Project project, List<ModelExtractor.ModelData> placements) throws Exception {
        Set<String> replaceUV = new HashSet<>();
        for (String id : project.getProjectProperties().getStringValue("drp", "gi_prebind_uv1", "").split(",")) {
            if (!id.trim().isEmpty()) replaceUV.add(id.trim());
        }
        for (var model : placements) {
            int first = vertices;
            for (var node : model.getMeshSet().getModelsList()) {
                for (var mesh : node.getMeshesList()) vertices += mesh.getPositionsCount() / 3;
            }
            String path = model.getMeshResourcePath();
            SurfaceReceiverMesh binding = null;
            if ((path.endsWith(".gltf") || path.endsWith(".glb")) && model.getDescriptor().getSkeleton().isEmpty()
                    && model.getDescriptor().getAnimations().isEmpty()) {
                byte[] source = project.getResource(path).getContent();
                binding = SurfaceReceiverMesh.create(model, source, folder, first, replaceUV);
                if (binding != null && !sources.containsKey(path)) {
                    sources.put(path, hex(MessageDigest.getInstance("SHA-256").digest(source)));
                }
            }
            if (binding == null) {
                ++skipped;
                System.out.println("Surface GI spatial fallback: " + model.getComponentPath()
                        + " (reserved UV1 or unsupported mesh layout)");
                continue;
            }
            String name = folder + "receiver" + meshes.size() + ".gltf";
            meshes.put(name, binding);
            models.put(model.getComponentPath(), TextFormat.printer().printToString(
                    model.getDescriptor().toBuilder().setMesh("/" + name).build()));
        }
    }

    boolean hasBindings() {
        return !meshes.isEmpty();
    }

    void generateBindings(Path path) throws IOException {
        if (vertices <= 0 || vertices > 12000000 || Files.size(path) != 12L + 8L * vertices)
            throw new IOException("Surface GI receiver vertex count does not match the scene");
        ByteBuffer data = ByteBuffer.wrap(Files.readAllBytes(path)).order(ByteOrder.LITTLE_ENDIAN);
        if (data.getInt() != 0x31524244 || data.getInt() != vertices)
            throw new IOException("Invalid DBR1 receiver stream");
        for (var entry : meshes.entrySet()) files.put(entry.getKey(), entry.getValue().generate(data));
    }

    SurfaceGIProject(String stem) {
        folder = stem + "_gi/";
    }

    void omit(String component) {
        remove.add(component);
    }

    private boolean rewrite(PrototypeDesc.Builder go, String path) {
        boolean changed = false;
        for (int i = go.getEmbeddedComponentsCount() - 1; i >= 0; --i) {
            String id = path + "#" + go.getEmbeddedComponents(i).getId();
            String model = models.remove(id);
            if (model != null) {
                go.getEmbeddedComponentsBuilder(i).setData(model);
                changed = true;
            } else if (remove.remove(id)) {
                go.removeEmbeddedComponents(i);
                changed = true;
            }
        }
        for (int i = go.getComponentsCount() - 1; i >= 0; --i) {
            String id = path + "#" + go.getComponents(i).getId();
            String model = models.remove(id);
            if (model != null) {
                String name = folder + "receiver" + next++ + ".model";
                files.put(name, model);
                go.getComponentsBuilder(i).setComponent("/" + name);
                changed = true;
            } else if (remove.remove(id)) {
                go.removeComponents(i);
                changed = true;
            }
        }
        return changed;
    }

    // Only clone branches with baked fixtures or bound receivers. Two instances of the
    // same collection may have different rules and must be visited separately.
    private String collection(Project project, String source, String prefix) throws Exception {
        CollectionDesc.Builder copy = CollectionDesc.newBuilder();
        ProtoUtil.merge(project.getResource(source), copy);
        boolean changed = false;
        for (var instance : copy.getEmbeddedInstancesBuilderList()) {
            PrototypeDesc.Builder go = PrototypeDesc.newBuilder();
            TextFormat.merge(instance.getData(), go);
            if (rewrite(go, prefix + instance.getId())) {
                instance.setData(TextFormat.printer().printToString(go));
                changed = true;
            }
        }
        for (var instance : copy.getInstancesBuilderList()) {
            PrototypeDesc.Builder go = PrototypeDesc.newBuilder();
            ProtoUtil.merge(project.getResource(instance.getPrototype()), go);
            if (rewrite(go, prefix + instance.getId())) {
                String name = folder + "object" + next++ + ".go";
                files.put(name, TextFormat.printer().printToString(go));
                instance.setPrototype("/" + name);
                changed = true;
            }
        }
        for (var child : copy.getCollectionInstancesBuilderList()) {
            String name = collection(project, child.getCollection(), prefix + child.getId() + "/");
            if (!name.equals(child.getCollection())) {
                child.setCollection(name);
                changed = true;
            }
        }
        if (!changed && !prefix.equals("/")) return source;
        String name = folder + (prefix.equals("/") ? "main" : "branch" + next++) + ".collection";
        files.put(name, TextFormat.printer().printToString(copy));
        return "/" + name;
    }

    // Keep display names on one line and within the width of the DRP sliders.
    // The full names always remain available in the authoring resource.
    private static String label(String name, String fallback) {
        String text = name.trim();
        return text.matches("[\\p{L}\\p{N} _.-]{1,20}") ? text : fallback;
    }

    void prepare(Project project, String source, String stem) throws Exception {
        String main = collection(project, source, "/");
        if (!models.isEmpty()) throw new IOException("Cannot place surface receivers: " + models.keySet());
        if (!remove.isEmpty()) throw new IOException("Cannot classify lights: " + remove);
        String resources = project.getProjectProperties().getStringValue("project", "custom_resources", "");
        List<String> paths = new ArrayList<>();
        for (String item : resources.split(",")) {
            if (!item.trim().isEmpty()) paths.add(item.trim());
        }
        String artifact = "/" + stem + ".giz";
        if (!paths.contains(artifact)) paths.add(artifact);
        String reflection = "/" + reflectionPath();
        paths.removeIf(reflection::equals);
        String labels = String.join(",", label(descriptor.getBaseName(), "Base"),
                label(descriptor.getGroupAName(), "A"), label(descriptor.getGroupBName(), "B"));
        String options = labels.equals("Base,A,B") ? "" : "gi_group_labels = " + labels + "\n";
        if (descriptor.getBakeReflections()) {
            paths.add(reflection);
            options += "gi_probe_path = " + reflection + "\n"
                    + "gi_reflections = " + (descriptor.getHybridReflections() ? "auto" : "probes") + "\n"
                    + "gi_reflection_sky_red = " + descriptor.getSkyRed() + "\n"
                    + "gi_reflection_sky_green = " + descriptor.getSkyGreen() + "\n"
                    + "gi_reflection_sky_blue = " + descriptor.getSkyBlue() + "\n"
                    + "gi_reflection_sky_gain = " + descriptor.getSkyIntensity() + "\n";
        }
        files.put(folder + "drp.settings", "[bootstrap]\nmain_collection = " + main + "c\nrender = /drp/drp.renderc\n"
                + "\n[project]\ncustom_resources = " + String.join(",", paths)
                + "\n\n[drp]\ngi_path = " + artifact + "\n" + options);
    }

    // Never claim an author's existing collection directory on the first bake.
    void validateOutput(Path root) throws IOException {
        Path dir = root.resolve(folder);
        if (files.isEmpty() && !descriptor.getBakeReflections() && !Files.exists(dir.resolve("bake.sha256")))
            return;
        if (!dir.getParent().toRealPath().startsWith(root) || Files.isSymbolicLink(dir)
                || Files.isSymbolicLink(dir.resolve("bake.sha256"))
                || (Files.exists(dir) && !Files.isRegularFile(dir.resolve("bake.sha256")))) {
            throw new IOException("Reserved DRP output directory is already in use: " + dir);
        }
    }

    private static String hash(Path path) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        try (var stream = Files.newInputStream(path)) {
            byte[] buffer = new byte[65536];
            for (int n; (n = stream.read(buffer)) != -1;) digest.update(buffer, 0, n);
        }
        return hex(digest.digest());
    }

    private static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder();
        for (byte b : bytes) text.append(String.format("%02x", b));
        return text.toString();
    }

    private static boolean ownsReflection(Path stamp, Path reflection) throws Exception {
        return Files.isRegularFile(stamp) && !Files.isSymbolicLink(reflection) && Files.isRegularFile(reflection)
                && Files.readString(stamp).contains("\nreflections " + hash(reflection) + "\n");
    }

    String settings() {
        return files.get(folder + "drp.settings");
    }

    String finish(Path root, Path request, Path artifact, SurfaceGIPublication publication) throws Exception {
        boolean check = publication == null;
        Path dir = root.resolve(folder);
        Path stamp = dir.resolve("bake.sha256");
        Path reflection = root.resolve(reflectionPath());
        if (files.isEmpty() && !descriptor.getBakeReflections()) {
            // A standalone bake has no DRP settings or receiver files to check.
            if (!check && !Files.exists(dir.resolve("drp.settings")) && ownsReflection(stamp, reflection)) {
                publication.remove(reflection);
                publication.write(stamp, hash(request) + "\n" + hash(artifact) + "\n");
            }
            return "";
        }
        if (!Files.isRegularFile(artifact)) throw new IOException("Missing surface GI package: " + artifact);
        String signature = hash(request) + "\n" + hash(artifact) + "\n";
        if (smoothCurves) signature += "smooth-curves\n";
        if (descriptor.getBakeReflections()) {
            Path probes = check ? reflection : publication.stage(reflection);
            if (!Files.isRegularFile(probes) || Files.isSymbolicLink(probes))
                throw new IOException("Missing reflection data. Bake Surface GI again: " + reflection);
            SurfaceGIReflections.verify(artifact, probes);
            signature += "reflections " + hash(probes) + "\n";
        } else if (!check && ownsReflection(stamp, reflection)) {
            // Remove only an unmodified file published by the preceding bake.
            publication.remove(reflection);
        }
        for (var entry : files.entrySet()) {
            Path path = root.resolve(entry.getKey());
            if (check) {
                if (!Files.isRegularFile(path) || !entry.getValue().equals(Files.readString(path))) {
                    throw new IOException("Missing or stale DRP output: " + path + ". Bake again.");
                }
            } else {
                publication.write(path, entry.getValue());
            }
        }
        if (hasBindings()) {
            StringBuilder manifest = new StringBuilder(signature);
            for (var item : sources.entrySet()) {
                manifest.append(item.getValue()).append(" ").append(item.getKey()).append("\n");
            }
            for (String name : meshes.keySet()) {
                Path path = root.resolve(name);
                if (!check) path = publication.stagedOrOriginal(path);
                if (!Files.isRegularFile(path) || Files.isSymbolicLink(path))
                    throw new IOException("Missing or stale surface GI bake. Bake again: " + name);
                manifest.append(hash(path)).append(" ").append(name).append("\n");
            }
            signature = manifest.toString();
        }
        if (check && (!Files.isRegularFile(stamp) || !signature.equals(Files.readString(stamp)))) {
            throw new IOException("Missing or stale surface GI bake. Bake the .surfacegi resource again.");
        }
        if (!check) publication.write(stamp, signature);
        return (check ? "Verified " : "\nGenerated ") + (files.isEmpty() ? "surface bake" : folder + "drp.settings")
                + (descriptor.getBakeReflections() ? "\nReflection data /" + reflectionPath() : "")
                + (vertices == 0 ? "" : "\nSurface GI placements: " + meshes.size() + " prebound, " + skipped + " spatial");
    }
}

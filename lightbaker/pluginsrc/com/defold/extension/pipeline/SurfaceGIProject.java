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
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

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

    SurfaceGIProject(String stem) {
        folder = stem + "_gi/";
    }

    void omit(String component) {
        remove.add(component);
    }

    private boolean strip(PrototypeDesc.Builder go, String path) {
        boolean changed = false;
        for (int i = go.getEmbeddedComponentsCount() - 1; i >= 0; --i) {
            if (remove.remove(path + "#" + go.getEmbeddedComponents(i).getId())) {
                go.removeEmbeddedComponents(i);
                changed = true;
            }
        }
        for (int i = go.getComponentsCount() - 1; i >= 0; --i) {
            if (remove.remove(path + "#" + go.getComponents(i).getId())) {
                go.removeComponents(i);
                changed = true;
            }
        }
        return changed;
    }

    // Only clone branches that contain baked fixtures. Two instances of the
    // same collection may have different rules and must be visited separately.
    private String collection(Project project, String source, String prefix) throws Exception {
        CollectionDesc.Builder copy = CollectionDesc.newBuilder();
        ProtoUtil.merge(project.getResource(source), copy);
        boolean changed = false;
        for (var instance : copy.getEmbeddedInstancesBuilderList()) {
            PrototypeDesc.Builder go = PrototypeDesc.newBuilder();
            TextFormat.merge(instance.getData(), go);
            if (strip(go, prefix + instance.getId())) {
                instance.setData(TextFormat.printer().printToString(go));
                changed = true;
            }
        }
        for (var instance : copy.getInstancesBuilderList()) {
            PrototypeDesc.Builder go = PrototypeDesc.newBuilder();
            ProtoUtil.merge(project.getResource(instance.getPrototype()), go);
            if (strip(go, prefix + instance.getId())) {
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

    void prepare(Project project, String source, String stem) throws Exception {
        String main = collection(project, source, "/");
        if (!remove.isEmpty()) throw new IOException("Cannot classify lights: " + remove);
        String resources = project.getProjectProperties().getStringValue("project", "custom_resources", "");
        List<String> paths = new ArrayList<>();
        for (String item : resources.split(",")) {
            if (!item.trim().isEmpty()) paths.add(item.trim());
        }
        String artifact = "/" + stem + ".giz";
        if (!paths.contains(artifact)) paths.add(artifact);
        files.put(folder + "drp.settings", "[bootstrap]\nmain_collection = " + main + "c\nrender = /drp/drp.renderc\n"
                + "\n[project]\ncustom_resources = " + String.join(",", paths)
                + "\n\n[drp]\ngi_path = " + artifact + "\n");
    }

    // Never claim an author's existing collection directory on the first bake.
    void validateOutput(Path root) throws IOException {
        if (files.isEmpty()) return;
        Path dir = root.resolve(folder);
        if (!dir.getParent().toRealPath().startsWith(root) || Files.isSymbolicLink(dir)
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
        StringBuilder text = new StringBuilder();
        for (byte b : digest.digest()) text.append(String.format("%02x", b));
        return text.toString();
    }

    String settings() {
        return files.get(folder + "drp.settings");
    }

    static void write(Path path, String content) throws IOException {
        if (Files.exists(path) && Files.readString(path).equals(content)) return;
        Path temp = Files.createTempFile(path.getParent(), "surface-", ".tmp");
        try {
            Files.writeString(temp, content);
            if (Files.exists(path) && Files.getFileStore(path).supportsFileAttributeView("posix")) {
                Files.setPosixFilePermissions(temp, Files.getPosixFilePermissions(path));
            }
            Files.move(temp, path, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
        } finally {
            Files.deleteIfExists(temp);
        }
    }

    String finish(Path root, Path request, Path artifact, boolean check) throws Exception {
        if (files.isEmpty()) return "";
        Path dir = root.resolve(folder);
        Path stamp = dir.resolve("bake.sha256");
        if (!Files.isRegularFile(artifact)) throw new IOException("Missing surface GI package: " + artifact);
        String signature = hash(request) + "\n" + hash(artifact) + "\n";
        if (check) {
            if (!Files.exists(stamp) || !signature.equals(Files.readString(stamp))) {
                throw new IOException("Missing or stale surface GI bake. Bake the .surfacegi resource again.");
            }
        } else {
            Files.createDirectories(dir);
        }
        for (var entry : files.entrySet()) {
            Path path = root.resolve(entry.getKey());
            if (check) {
                if (!Files.isRegularFile(path) || !entry.getValue().equals(Files.readString(path))) {
                    throw new IOException("Missing or stale DRP output: " + path + ". Bake again.");
                }
            } else {
                write(path, entry.getValue());
            }
        }
        if (!check) write(stamp, signature);
        return (check ? "Verified " : "\nGenerated ") + folder + "drp.settings";
    }
}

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
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

/** Apply only the settings owned by Surface GI. Preserve unrelated project edits on restore. */
final class SurfaceGISettings {
    private static final Set<String> OWNED = Set.of("bootstrap.main_collection", "bootstrap.render",
            "project.custom_resources", "drp.gi_path", "drp.gi_source", "drp.gi_enabled",
            "drp.gi_surface", "drp.default_profile");

    private final Path project;
    private final String artifact;
    private final Path previous;
    private final String original;
    private final String newline;
    private final String descriptor;
    private final List<String> lines;

    SurfaceGISettings(Path root, String stem) throws IOException {
        project = root.resolve("game.project");
        previous = root.resolve(stem + "_gi/previous.settings");
        artifact = "/" + stem + ".giz";
        descriptor = "/" + stem + ".surfacegi";
        if (Files.isSymbolicLink(project) || Files.isSymbolicLink(previous.getParent())
                || Files.isSymbolicLink(previous) || !previous.normalize().startsWith(root)) {
            throw new IOException("Expected project-local Surface GI settings.");
        }
        original = Files.readString(project);
        newline = original.contains("\r\n") ? "\r\n" : "\n";
        lines = new ArrayList<>(Arrays.asList(original.split("\\r?\\n", -1)));
    }

    // Keep comments, library declarations, unknown sections and ordering intact.
    // Refuse ambiguous settings instead of editing the wrong occurrence.
    private String setting(String name, boolean change, String value) throws IOException {
        int dot = name.indexOf('.');
        String section = "[" + name.substring(0, dot) + "]";
        String key = name.substring(dot + 1);
        int start = -1;
        int found = -1;
        boolean inside = false;
        for (int i = 0; i < lines.size(); ++i) {
            String line = lines.get(i).trim();
            if (line.startsWith("[")) {
                inside = line.equals(section);
                if (inside) start = i;
            } else if (inside && line.contains("=")) {
                String field = line.substring(0, line.indexOf('=')).trim();
                if (field.startsWith(key + "#") || (field.equals(key) && found != -1)) {
                    throw new IOException("Use one " + name + " entry in game.project before enabling DRP.");
                }
                if (field.equals(key)) found = i;
            }
        }
        String old = found < 0 ? null : lines.get(found).substring(lines.get(found).indexOf('=') + 1).trim();
        if (change && !java.util.Objects.equals(old, value)) {
            if (value == null) {
                lines.remove(found);
            } else if (found >= 0) {
                lines.set(found, key + " = " + value);
            } else {
                if (start < 0) {
                    start = lines.size();
                    lines.add(section);
                    lines.add("");
                }
                lines.add(start + 1, key + " = " + value);
            }
        }
        return old;
    }

    private void save() throws IOException {
        if (!original.equals(Files.readString(project))) {
            throw new IOException("game.project changed during the bake. Save and try again.");
        }
        SurfaceGIProject.write(project, String.join(newline, lines));
    }

    private Map<String, String> desired(String overlay) throws IOException {
        Map<String, String> result = new LinkedHashMap<>();
        String section = "";
        for (String line : overlay.split("\n")) {
            if (line.startsWith("[")) section = line.substring(1, line.length() - 1);
            else if (line.contains("=")) {
                int i = line.indexOf('=');
                result.put(section + "." + line.substring(0, i).trim(), line.substring(i + 1).trim());
            }
        }
        result.put("drp.gi_source", descriptor);
        result.put("drp.gi_enabled", "1");
        result.put("drp.gi_surface", "1");
        if (!"high".equals(setting("drp.default_profile", false, null))) {
            result.put("drp.default_profile", "medium");
        }
        if (!OWNED.containsAll(result.keySet())) throw new IOException("Unexpected DRP setting.");
        return result;
    }

    void validateEnable() throws IOException {
        for (String key : OWNED) setting(key, false, null);
        String source = setting("drp.gi_source", false, null);
        if (source != null && !source.isEmpty() && !source.equals(descriptor)) {
            throw new IOException("Restore the previous Surface GI setup first: " + source);
        }
    }

    String enable(String overlay) throws IOException {
        StringBuilder saved = new StringBuilder();
        for (var entry : desired(overlay).entrySet()) {
            String key = entry.getKey();
            String old = setting(key, true, entry.getValue());
            saved.append(key).append('\t').append(entry.getValue()).append('\t')
                 .append(old == null ? "-" : "+" + old).append('\n');
        }
        if (!Files.exists(previous)) SurfaceGIProject.write(previous, saved.toString());
        save();
        return "\nEnabled Surface GI in game.project. Build normally to play.";
    }

    String restore() throws IOException {
        if (!Files.isRegularFile(previous) || !descriptor.equals(setting("drp.gi_source", false, null))) {
            throw new IOException("No active Surface GI settings to restore for " + descriptor);
        }
        for (String line : Files.readAllLines(previous)) {
            String[] fields = line.split("\t", 3);
            if (fields.length != 3 || !OWNED.contains(fields[0])
                    || !(fields[2].equals("-") || fields[2].startsWith("+"))) {
                throw new IOException("Invalid previous Surface GI settings.");
            }
            String old = fields[2].equals("-") ? null : fields[2].substring(1);
            String current = setting(fields[0], false, null);
            if (fields[1].equals(current)) {
                setting(fields[0], true, old);
            } else if (fields[0].equals("project.custom_resources") && current != null) {
                List<String> paths = new ArrayList<>(Arrays.asList(current.split(",")));
                if (old == null || !Arrays.asList(old.split(",")).contains(artifact)) {
                    paths.removeIf(path -> path.trim().equals(artifact));
                    setting(fields[0], true, String.join(",", paths));
                }
            }
        }
        save();
        Files.delete(previous);
        return "Restored project settings. The baked files remain available.";
    }
}

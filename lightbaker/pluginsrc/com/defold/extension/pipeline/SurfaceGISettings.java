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
            "drp.default_profile", "drp.gi_group_labels", "drp.gi_probe_path", "drp.gi_reflections", "drp.gi_reflection_sky_red",
            "drp.gi_reflection_sky_green", "drp.gi_reflection_sky_blue", "drp.gi_reflection_sky_gain");

    private final Path project;
    private final String artifact;
    private final String reflections;
    private final Path previous;
    private final Path snapshotPath;
    private final String original;
    private final String newline;
    private final String descriptor;
    private final List<String> lines;

    SurfaceGISettings(Path root, String stem) throws IOException {
        project = root.resolve("game.project");
        // The editor treats .settings as a project overlay. Older bakes
        // used that extension for the tab-separated restore data as well.
        snapshotPath = root.resolve(stem + "_gi/previous.tsv");
        Path legacy = snapshotPath.resolveSibling("previous.settings");
        previous = !Files.exists(snapshotPath) && Files.exists(legacy) ? legacy : snapshotPath;
        artifact = "/" + stem + ".giz";
        reflections = "/" + stem + "_gi/reflections.rpl";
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

    private void save(SurfaceGIPublication publication) throws IOException {
        if (!original.equals(Files.readString(project))) {
            throw new IOException("game.project changed during the bake. Save and try again.");
        }
        publication.write(project, String.join(newline, lines));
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
        String profile = setting("drp.default_profile", false, null);
        if (!"high".equals(profile) && !"ultra".equals(profile)) {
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

    private static final class Saved {
        final String applied;
        final String original;

        Saved(String applied, String original) {
            this.applied = applied;
            this.original = original;
        }
    }

    private Map<String, Saved> snapshot() throws IOException {
        Map<String, Saved> saved = new LinkedHashMap<>();
        if (!Files.exists(previous)) return saved;
        for (String line : Files.readAllLines(previous)) {
            String[] fields = line.split("\t", 3);
            if (fields.length != 3 || !OWNED.contains(fields[0]) || saved.containsKey(fields[0])
                    || !(fields[2].equals("-") || fields[2].startsWith("+"))) {
                throw new IOException("Invalid previous Surface GI settings.");
            }
            saved.put(fields[0], new Saved(fields[1], fields[2].equals("-") ? null : fields[2].substring(1)));
        }
        return saved;
    }

    private static boolean contains(String paths, String path) {
        return paths != null && Arrays.stream(paths.split(",")).anyMatch(item -> path.equals(item.trim()));
    }

    // Only the explicit enable action edits game.project. Don't leave an active
    // project pointing at stale or removed probes after a plain bake.
    void checkReflections(String overlay) throws IOException {
        if (!Files.isRegularFile(previous)) return;
        Map<String, String> desired = desired(overlay);
        Map<String, Saved> saved = snapshot();
        boolean enabled = desired.containsKey("drp.gi_probe_path");
        boolean changed = enabled != saved.containsKey("drp.gi_probe_path");
        if (enabled) {
            changed |= !contains(setting("project.custom_resources", false, null), reflections);
            for (var entry : desired.entrySet()) {
                String key = entry.getKey();
                if (key.equals("drp.gi_reflections")) {
                    // A change in the descriptor needs enable. Runtime quality edits do not.
                    Saved mode = saved.get(key);
                    changed |= mode == null || !entry.getValue().equals(mode.applied);
                } else if (key.equals("drp.gi_probe_path") || key.startsWith("drp.gi_reflection_sky_")) {
                    changed |= !entry.getValue().equals(setting(key, false, null));
                }
            }
        }
        if (changed) {
            throw new IOException("Reflection settings changed. Run Bake and Enable Surface GI in DRP again.");
        }
    }

    // Keep resources added after the initial enable, including across re-enables.
    private String beforeEnable(String key, Saved saved, String current) {
        if (saved == null) return current;
        if (!key.equals("project.custom_resources") || saved.applied.equals(current)) return saved.original;
        if (current == null) return null;
        List<String> paths = new ArrayList<>(Arrays.asList(current.split(",")));
        for (String path : List.of(artifact, reflections)) {
            if (contains(saved.applied, path) && !contains(saved.original, path))
                paths.removeIf(item -> path.equals(item.trim()));
        }
        return paths.isEmpty() ? null : String.join(",", paths);
    }

    private void restoreSetting(String key, Saved saved) throws IOException {
        String current = setting(key, false, null);
        if (saved.applied.equals(current) || key.equals("project.custom_resources"))
            setting(key, true, beforeEnable(key, saved, current));
    }

    String enable(String overlay, SurfaceGIPublication publication) throws IOException {
        Map<String, Saved> prior = snapshot();
        StringBuilder saved = new StringBuilder();
        for (var entry : desired(overlay).entrySet()) {
            String key = entry.getKey();
            String current = setting(key, true, entry.getValue());
            String old = beforeEnable(key, prior.remove(key), current);
            saved.append(key).append('\t').append(entry.getValue()).append('\t')
                 .append(old == null ? "-" : "+" + old).append('\n');
        }
        for (var entry : prior.entrySet()) restoreSetting(entry.getKey(), entry.getValue());
        publication.write(snapshotPath, saved.toString());
        if (!previous.equals(snapshotPath)) publication.remove(previous);
        save(publication);
        return "\nEnabled Surface GI in game.project. Build normally to play.";
    }

    String restore() throws IOException {
        if (!Files.isRegularFile(previous) || !descriptor.equals(setting("drp.gi_source", false, null))) {
            throw new IOException("No active Surface GI settings to restore for " + descriptor);
        }
        for (var entry : snapshot().entrySet()) restoreSetting(entry.getKey(), entry.getValue());
        try (SurfaceGIPublication publication = new SurfaceGIPublication(previous.getParent())) {
            save(publication);
            publication.remove(previous);
            publication.publish();
        }
        return "Restored project settings. The baked files remain available.";
    }
}

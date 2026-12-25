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
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Pattern;

import com.defold.lightbaker.proto.LightbakerDDF.SurfaceGIDesc;
import com.defold.lightbaker.proto.LightbakerDDF.SurfaceLightMode;
import com.defold.lightbaker.proto.LightbakerDDF.SurfaceLightRule;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;

/** Inspect component selection without exporting meshes, invoking the host or publishing files. */
final class SurfaceGIPreview {
    private SurfaceGIPreview() {}

    private static void warnUnused(List<String> lines, String field, List<String> paths,
                                   List<Pattern> patterns, List<SceneDiscovery.ModelReference> models) {
        for (int i = 0; i < patterns.size(); ++i) {
            Pattern pattern = patterns.get(i);
            if (models.stream().noneMatch(model -> pattern.matcher(model.getComponentPath()).matches())) {
                lines.add("Warning: " + field + " matched no model: " + paths.get(i));
            }
        }
    }

    private static String lightLabel(SurfaceLightRule rule, String[] groups) {
        if (rule == null) return "Live (no rule)";
        switch (rule.getMode()) {
            case SURFACE_LIGHT_DYNAMIC: return "Live";
            case SURFACE_LIGHT_DISABLED: return "Disabled";
            case SURFACE_LIGHT_MIXED: return "Mixed, bounce only in " + groups[rule.getGroup()];
            case SURFACE_LIGHT_STATIC: return "Static, baked into " + groups[rule.getGroup()];
            default: throw new IllegalArgumentException("Unknown light mode: " + rule.getMode());
        }
    }

    // Check settings that an author can fix without importing geometry. The host still
    // validates scene bounds, material slots, automatic spacing and the patch budget.
    private static void checkSampling(SurfaceGIDesc settings, List<String> errors) {
        int transfer = settings.getTransferRays();
        if (transfer != 128 && transfer != 256 && transfer != 512 && transfer != 1024) {
            errors.add("Choose 128, 256, 512 or 1024 Transfer Rays.");
        }
        int fixed = settings.getFixedRays();
        if (fixed < 0 || fixed > 4096 || fixed % 8 != 0) {
            errors.add("Set Fixed Lighting Rays to a multiple of eight between 0 and 4096.");
        } else if (fixed < 64 && (settings.getExposedReceivers() || settings.getDistantBounce())) {
            errors.add("Prefer Exposed Receivers and Separate Distant Bounce require at least 64 Fixed Lighting Rays.");
        }
        float spacing = settings.getSpacing();
        if (spacing < 0 || !Float.isFinite(spacing)) {
            errors.add("Use positive Patch Spacing or zero for automatic spacing.");
        }
        double detail = settings.getDetailSpacing();
        if (detail == 0) return;
        if (detail < 0 || !Double.isFinite(detail) || (spacing > 0 && detail >= spacing)) {
            errors.add("Use positive Fine Spacing below Patch Spacing or zero to disable Local Detail.");
        }
        if (!(settings.getMinX() < settings.getMaxX() && settings.getMinY() < settings.getMaxY()
                && settings.getMinZ() < settings.getMaxZ())) {
            errors.add("Each Local Detail minimum must be below its maximum.");
        }
    }

    static String describe(Project project, IResource input) throws IOException, CompileExceptionError {
        SurfaceGIDesc settings = SurfaceGIBuilder.descriptor(input);
        // Keep skipped addresses visible, even when a typo filters out the entire scene.
        SceneDiscovery.Result scene = SceneDiscovery.scanForTransfer(project, input, settings.getCollection(),
                List.of(), List.of());
        List<SceneDiscovery.ModelReference> models = scene.getModelReferences();
        List<SceneDiscovery.LightInstance> lights = scene.getLights();
        List<String> includePaths = settings.getIncludeComponentPathsList();
        List<String> excludePaths = settings.getExcludeComponentPathsList();
        List<Pattern> includes = SceneDiscovery.compilePatterns(includePaths, "include_component_paths", input);
        List<Pattern> excludes = SceneDiscovery.compilePatterns(excludePaths, "exclude_component_paths", input);
        List<String> lines = new ArrayList<>();
        List<String> errors = new ArrayList<>();
        List<String> warnings = new ArrayList<>();
        checkSampling(settings, errors);
        lines.add("Surface GI preview for " + settings.getCollection());
        List<String> selected = new ArrayList<>();
        List<String> skipped = new ArrayList<>();
        for (SceneDiscovery.ModelReference model : models) {
            String path = model.getComponentPath();
            if (SceneDiscovery.isIncludedModel(path, includes, excludes)) {
                selected.add("  Bake     " + path);
            } else {
                skipped.add("  Skip     " + path + (SceneDiscovery.matchesAny(excludes, path)
                        ? " (excluded)" : " (outside Include Models)"));
            }
        }
        if (settings.getBakeReflections()) {
            int count = settings.getReflectionProbesCount();
            int extra = Math.min(8 - Math.max(count, 1), settings.getReflectionGapBudget());
            lines.add("Reflections: " + (settings.getHybridReflections() ? "follow GI quality" : "probes only")
                    + ", " + settings.getReflectionResolution() + " px, "
                    + (count == 0 ? "one automatic box" : count + " authored boxes")
                    + ", up to " + extra + " extra, "
                    + (settings.getMaterialAwareReflections() ? "material-aware" : "all levels")
                    + (settings.getFitReflectionProbes() ? ", fitted positions" : ", fixed positions"));
            for (var probe : settings.getReflectionProbesList()) {
                lines.add("  " + probe.getName() + " at " + probe.getX() + ", " + probe.getY() + ", " + probe.getZ());
            }
        } else {
            lines.add("Reflections: off");
        }
        lines.add("Model components");
        warnUnused(warnings, "Include Models", includePaths, includes, models);
        warnUnused(warnings, "Exclude Models", excludePaths, excludes, models);
        lines.addAll(selected);
        lines.addAll(skipped);
        if (selected.isEmpty()) {
            errors.add(models.isEmpty() ? "No model components found. Check the source collection."
                    : "No models selected. Check Include Models and Exclude Models against the addresses above.");
        }

        lines.add("Light components");
        String[] groups = { settings.getBaseName(), settings.getGroupAName(), settings.getGroupBName() };
        String configured = project.getProjectProperties().getStringValue("drp", "gi_source", "");
        boolean integrated = configured.equals("/" + input.getPath());
        int[] rules = null;
        try {
            rules = SurfaceGIBuilder.assignments(input, settings, lights);
        } catch (CompileExceptionError error) {
            // Still list the actual addresses so an invalid rule can be fixed in one pass.
            errors.add(error.getMessage());
        }
        Map<String, Integer> counts = new LinkedHashMap<>();
        boolean mixed = false;
        for (int i = 0; i < lights.size(); ++i) {
            SceneDiscovery.LightInstance light = lights.get(i);
            String label = "";
            if (rules != null) {
                SurfaceLightRule rule = rules[i] < 0 ? null : settings.getLights(rules[i]);
                label = lightLabel(rule, groups);
                counts.merge(label, 1, Integer::sum);
                mixed |= rule != null && rule.getMode() == SurfaceLightMode.SURFACE_LIGHT_MIXED;
            }
            lines.add("  " + light.getComponentPath() + " (" + light.getLightType() + ")  " + label);
        }
        if (mixed) {
            String message = "Mixed lights require manual setup. Choose Static or Dynamic for DRP.";
            if (integrated) errors.add(message);
            else warnings.add("Warning: " + message);
        }
        lines.add("Models: " + selected.size() + " of " + models.size() + " included");
        lines.add("Lights: " + lights.size());
        counts.forEach((label, count) -> lines.add("  " + count + "  " + label));
        boolean sky = settings.getSkyIntensity() > 0
                && (settings.getSkyRed() > 0 || settings.getSkyGreen() > 0 || settings.getSkyBlue() > 0);
        lines.add(sky ? "Sky: baked into " + groups[0] : "Sky: off");
        String spacing = settings.getSpacing() == 0 ? "automatic" : settings.getSpacing() + " world units";
        lines.add("Patch spacing: " + spacing + ", up to 128 links per patch");
        if (settings.getDetailSpacing() > 0) {
            lines.add("Local Detail: " + settings.getDetailSpacing() + " world units");
        }
        if (!project.getResource("/drp/drp.render").exists()) {
            lines.add("DRP renderer unavailable. Install DRP and fetch libraries before enabling it.");
        } else if (integrated) {
            lines.add("DRP uses this Surface GI resource.");
        } else if (!configured.isEmpty()) {
            lines.add("DRP currently uses " + configured);
        } else {
            lines.add("DRP is installed. No Surface GI resource is configured.");
        }
        lines.addAll(warnings);
        if (!errors.isEmpty()) {
            throw new IOException(String.join("\n", lines) + "\nError: " + String.join("\nError: ", errors));
        }
        return String.join("\n", lines);
    }
}

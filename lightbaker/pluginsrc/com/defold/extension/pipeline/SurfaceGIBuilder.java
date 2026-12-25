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
import java.util.List;
import java.util.Collections;
import java.util.regex.Pattern;

import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.defold.lightbaker.proto.LightbakerDDF.SurfaceGIDesc;
import com.defold.lightbaker.proto.LightbakerDDF.SurfaceLightMode;
import com.defold.lightbaker.proto.LightbakerDDF.SurfaceLightRule;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ProtoUtil;

/** Export an explicit bake request. Only the editor command or CLI launches the host. */
@BuilderParams(name = "SurfaceGI", inExts = { ".surfacegi" }, outExt = ".surfacegirequest")
public final class SurfaceGIBuilder extends TransferSceneBuilder {
    static SurfaceGIDesc descriptor(IResource input) throws IOException, CompileExceptionError {
        SurfaceGIDesc.Builder source = SurfaceGIDesc.newBuilder();
        ProtoUtil.merge(input, source);
        if (!source.isInitialized()) {
            throw new CompileExceptionError(input, 0,
                    "Surface GI requires format_version, collection and complete light rules");
        }
        SurfaceGIDesc settings = BakeAuthoring.forBake(input, source.build());
        if (!settings.getCollection().startsWith("/") || !settings.getCollection().endsWith(".collection")) {
            throw new CompileExceptionError(input, 0, "Surface GI requires a /path/to/level.collection");
        }
        String base = settings.getBaseName().trim();
        String a = settings.getGroupAName().trim();
        String b = settings.getGroupBName().trim();
        if (base.isEmpty() || a.isEmpty() || b.isEmpty() || base.equals(a) || base.equals(b) || a.equals(b)) {
            throw new CompileExceptionError(input, 0, "Surface GI group names must be distinct and nonempty");
        }
        SurfaceGIReflections.validate(input, settings);
        return settings;
    }

    private SceneDiscovery.Result scan(IResource input, SurfaceGIDesc settings)
            throws IOException, CompileExceptionError {
        return SceneDiscovery.scanForTransfer(project, input, settings.getCollection(),
                settings.getIncludeComponentPathsList(), settings.getExcludeComponentPathsList());
    }

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        return createExport(input, scan(input, descriptor(input)));
    }

    // Resolve once by component instance, before converting the expensive meshes.
    static int[] assignments(IResource input, SurfaceGIDesc settings,
                             List<SceneDiscovery.LightInstance> lights) throws CompileExceptionError {
        List<String> paths = new ArrayList<>();
        for (SurfaceLightRule rule : settings.getLightsList()) {
            if (Integer.compareUnsigned(rule.getGroup(), 2) > 0 ||
                    !(rule.getNearClip() >= 0 && Float.isFinite(rule.getNearClip()))) {
                throw new CompileExceptionError(input, 0, "Invalid group or near clip for " + rule.getComponent());
            }
            paths.add(rule.getComponent());
        }
        List<Pattern> patterns = SceneDiscovery.compilePatterns(paths, "lights.component", input);
        boolean[] matched = new boolean[paths.size()];
        int[] rules = new int[lights.size()];
        for (int i = 0; i < lights.size(); ++i) {
            SceneDiscovery.LightInstance light = lights.get(i);
            String path = light.getComponentPath();
            rules[i] = -1;
            for (int j = 0; j < patterns.size(); ++j) {
                if (!patterns.get(j).matcher(path).matches()) continue;
                if (rules[i] >= 0) {
                    throw new CompileExceptionError(input, 0, "Overlapping Surface GI rules for " + path
                            + " (" + paths.get(rules[i]) + ", " + paths.get(j) + ")");
                }
                matched[j] = true;
                rules[i] = j;
                SurfaceLightMode mode = settings.getLights(j).getMode();
                if ((mode == SurfaceLightMode.SURFACE_LIGHT_STATIC || mode == SurfaceLightMode.SURFACE_LIGHT_MIXED)
                        && !light.getLightType().equals("point_light") && !light.getLightType().equals("spot_light")) {
                    throw new CompileExceptionError(input, 0, "Only point and spot lights can be baked: " + path);
                }
            }
        }
        for (int j = 0; j < matched.length; ++j) {
            if (!matched[j]) {
                throw new CompileExceptionError(input, 0, "Surface GI light rule matched no component: " + paths.get(j));
            }
        }
        return rules;
    }

    // Use the same path expansion and validation as the native request.
    void prepareRuntime(Task task, String stem, SurfaceGIProject runtime) throws Exception {
        IResource input = task.firstInput();
        SurfaceGIDesc settings = runtime.descriptor;
        SceneDiscovery.Result scene = scan(input, settings);
        int[] rules = assignments(input, settings, scene.getLights());
        for (int i = 0; i < rules.length; ++i) {
            if (rules[i] < 0) continue;
            SurfaceLightMode mode = settings.getLights(rules[i]).getMode();
            String path = scene.getLights().get(i).getComponentPath();
            if (mode == SurfaceLightMode.SURFACE_LIGHT_MIXED) {
                throw new IOException("DRP does not support mixed direct-only fixtures: " + path);
            }
            if (mode != SurfaceLightMode.SURFACE_LIGHT_DYNAMIC) runtime.omit(path);
        }
        runtime.smoothCurves = project.getProjectProperties().getStringValue("drp", "gi_smooth_curves", "0").equals("1");
        if (project.getProjectProperties().getStringValue("drp", "gi_prebind", "0").equals("1")) {
            runtime.bind(project, ModelExtractor.extract(project, input, Collections.emptyList(), scene, task));
        }
        runtime.prepare(project, settings.getCollection(), stem);
    }

    @Override
    public void build(Task task) throws IOException, CompileExceptionError {
        IResource input = task.firstInput();
        SurfaceGIDesc settings = descriptor(input);
        SceneDiscovery.Result scene = scan(input, settings);
        int[] rules = assignments(input, settings, scene.getLights());
        BakeScene.Builder request = assemble(task, settings.getCollection(), scene).setSurfaceGi(settings);
        for (int i = 0; i < rules.length; ++i) {
            if (rules[i] >= 0) request.getLightsBuilder(i).setSurfaceRule(rules[i]);
        }
        task.output(0).setContent(request.build().toByteArray());
    }
}

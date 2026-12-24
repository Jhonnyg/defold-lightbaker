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

import java.io.File;
import java.io.IOException;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;
import java.util.stream.Collectors;

import com.dynamo.bob.ClassLoaderResourceScanner;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.util.Exec;

/**
 * Local entry point for both the editor and CLI. Run just the resource tasks
 * reachable from the descriptor. Project.build would also request an engine
 * build for projects with native extensions.
 */
public final class SurfaceGIBake {
    private SurfaceGIBake() {}

    private static void build(Task task, Map<IResource, Task> producers) throws Exception {
        for (IResource input : task.getInputs()) {
            Task dependency = producers.remove(input);
            if (dependency != null) {
                for (IResource output : dependency.getOutputs()) producers.remove(output);
                build(dependency, producers);
            }
        }
        task.getBuilder().build(task);
    }

    private static void mount(Project project) throws Exception {
        project.loadProjectFile(false);
        String[] libraries = project.getProjectProperties().getStringArrayValue("project", "dependencies");
        project.setLibUrls(Arrays.stream(libraries).map(URI::create).collect(Collectors.toList()));
        // Mount the project's already fetched libraries. No resolve or bundle.
        project.mount(new ClassLoaderResourceScanner());
    }

    // Close Bob and release its scene buffers before launching the native bake.
    private static File export(Path root, String path, SurfaceGIProject runtime, boolean check, boolean enable) throws Exception {
        try (Project project = new Project(new DefaultFileSystem(), root.toString(), "build/surfacegi")) {
            mount(project);
            project.scanJavaClasses();
            File host = HostBaker.findExecutable(project);
            if (!check && !host.isFile()) {
                throw new IOException(HostBaker.missingMessage(project, host));
            }
            if (!check && !host.canExecute() && !host.setExecutable(true)) {
                throw new IOException("Surface GI host is not executable: " + host);
            }
            Task request = project.createTask(project.getResource(path), SurfaceGIBuilder.class);
            Map<IResource, Task> producers = new HashMap<>();
            for (Task task : project.getTasks()) {
                for (IResource output : task.getOutputs()) producers.put(output, task);
            }
            build(request, producers);
            runtime.descriptor = SurfaceGIBuilder.descriptor(request.firstInput());
            String configured = project.getProjectProperties().getStringValue("drp", "gi_source", "");
            if (enable && !project.getResource("/drp/drp.render").exists()) {
                throw new IOException("Install DRP and fetch libraries before enabling Surface GI.");
            }
            if (enable && runtime.descriptor.getBakeReflections()
                    && !project.getResource("/drp/features/gi/relight.compute").exists()) {
                throw new IOException("Install a DRP version with relightable reflection probes or disable Bake Reflections.");
            }
            if (enable || path.equals(configured)) {
                ((SurfaceGIBuilder) request.getBuilder()).prepareRuntime(request,
                        path.substring(1, path.length() - ".surfacegi".length()), runtime);
            } else if (check && !runtime.descriptor.getBakeReflections()) {
                throw new IOException("Set drp.gi_source to " + path + " before checking the DRP bake.");
            }
            return host;
        }
    }

    /** Bake one descriptor. A matching drp.gi_source also produces a runtime collection and Bob settings. */
    public static synchronized String bake(String directory, String descriptor) throws Exception {
        return run(directory, descriptor, "--bake");
    }

    /** Shared editor and CLI operations. Only explicit enable and restore change game.project. */
    public static synchronized String run(String directory, String descriptor, String operation) throws Exception {
        boolean check = operation.equals("--check");
        boolean enable = operation.equals("--enable");
        boolean restore = operation.equals("--restore");
        boolean inspect = operation.equals("--inspect");
        if (!inspect && !check && !enable && !restore && !operation.equals("--bake")) {
            throw new IllegalArgumentException("Expected --inspect, --bake, --check, --enable or --restore");
        }
        Path root = Path.of(directory).toRealPath();
        String path = descriptor.startsWith("/") ? descriptor.substring(1) : descriptor;
        Path input = root.resolve(path).normalize();
        if (path.contains("\n") || path.contains("\r") || path.contains(",") || path.contains("\t")
                || !path.endsWith(".surfacegi") || !input.startsWith(root) || !Files.isRegularFile(input)
                || !input.toRealPath().startsWith(root)) {
            throw new IOException("Expected a writable project-local .surfacegi resource: " + descriptor);
        }
        String stem = root.relativize(input).toString().replace(File.separatorChar, '/');
        stem = stem.substring(0, stem.length() - ".surfacegi".length());
        if (inspect) {
            try (Project project = new Project(new DefaultFileSystem(), root.toString(), "build/surfacegi")) {
                mount(project);
                return SurfaceGIPreview.describe(project, project.getResource("/" + stem + ".surfacegi"));
            }
        }
        SurfaceGISettings settings = new SurfaceGISettings(root, stem);
        if (restore) return settings.restore();
        if (enable) settings.validateEnable();
        Path destination = root.resolve(stem + ".giz");
        SurfaceGIProject runtime = new SurfaceGIProject(stem);
        File host = export(root, "/" + stem + ".surfacegi", runtime, check, enable);
        Path request = root.resolve("build/surfacegi").resolve(stem + ".surfacegirequest");
        runtime.validateOutput(root);
        if (!enable && runtime.settings() != null) settings.checkReflections(runtime.settings());
        if (check) return runtime.finish(root, request, destination, null);
        try (SurfaceGIPublication publication = new SurfaceGIPublication(request.getParent())) {
            Path artifact = publication.stage(destination);
            var args = new ArrayList<>(Arrays.asList(host.getAbsolutePath(), "--bake-surface",
                    request.toString(), "--output", artifact.toString()));
            if (runtime.hasBindings()) {
                args.add("--receiver-bindings");
                args.add(publication.bindings().toString());
            }
            if (runtime.descriptor.getBakeReflections()) {
                args.add("--reflection-output");
                args.add(publication.stage(root.resolve(runtime.reflectionPath())).toString());
            }
            if (runtime.smoothCurves) args.add("--smooth-curves");
            Exec.Result result = Exec.execResult(args.toArray(new String[0]));
            String log = new String(result.stdOutErr, StandardCharsets.UTF_8).trim();
            if (result.ret != 0) throw new IOException("Surface GI bake failed: " + log);
            if (runtime.hasBindings()) runtime.generateBindings(publication.bindings());
            String report = log + "\nPublished /" + stem + ".giz" + runtime.finish(root, request, artifact, publication);
            if (enable) report += settings.enable(runtime.settings(), publication);
            publication.publish();
            return report;
        }
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 2) System.out.println(bake(args[0], args[1]));
        else if (args.length == 3) System.out.println(run(args[1], args[2], args[0]));
        else throw new IllegalArgumentException("Expected [--inspect|--enable|--check|--restore] project root and /path/to/level.surfacegi");
    }
}

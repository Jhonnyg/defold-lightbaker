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

    // Close Bob and release its scene buffers before launching the native bake.
    private static File export(Path root, String path, SurfaceGIProject runtime, boolean check) throws Exception {
        try (Project project = new Project(new DefaultFileSystem(), root.toString(), "build/surfacegi")) {
            project.loadProjectFile(false);
            String[] libraries = project.getProjectProperties().getStringArrayValue("project", "dependencies");
            project.setLibUrls(Arrays.stream(libraries).map(URI::create).collect(Collectors.toList()));
            // Mount the project's already fetched libraries. No resolve or bundle.
            project.mount(new ClassLoaderResourceScanner());
            project.scanJavaClasses();
            File host = HostBaker.findExecutable(project);
            if (!check && (!host.isFile() || (!host.canExecute() && !host.setExecutable(true)))) {
                throw new IOException("Missing or non-executable Surface GI host: " + host);
            }
            Task request = project.createTask(project.getResource(path), SurfaceGIBuilder.class);
            Map<IResource, Task> producers = new HashMap<>();
            for (Task task : project.getTasks()) {
                for (IResource output : task.getOutputs()) producers.put(output, task);
            }
            build(request, producers);
            String configured = project.getProjectProperties().getStringValue("drp", "gi_source", "");
            if (path.equals(configured)) {
                ((SurfaceGIBuilder) request.getBuilder()).prepareRuntime(request.firstInput(),
                        path.substring(1, path.length() - ".surfacegi".length()), runtime);
            } else if (check) {
                throw new IOException("Set drp.gi_source to " + path + " before checking the DRP bake.");
            }
            return host;
        }
    }

    /** Bake one descriptor. A matching drp.gi_source also produces a runtime collection and Bob settings. */
    public static synchronized String bake(String directory, String descriptor) throws Exception {
        return run(directory, descriptor, false);
    }

    private static String run(String directory, String descriptor, boolean check) throws Exception {
        Path root = Path.of(directory).toRealPath();
        String path = descriptor.startsWith("/") ? descriptor.substring(1) : descriptor;
        Path input = root.resolve(path).normalize();
        if (!path.endsWith(".surfacegi") || !input.startsWith(root) || !Files.isRegularFile(input)
                || !input.toRealPath().startsWith(root)) {
            throw new IOException("Expected a writable project-local .surfacegi resource: " + descriptor);
        }
        String stem = root.relativize(input).toString().replace(File.separatorChar, '/');
        stem = stem.substring(0, stem.length() - ".surfacegi".length());
        Path destination = root.resolve(stem + ".giz");
        SurfaceGIProject runtime = new SurfaceGIProject(stem);
        File host = export(root, "/" + stem + ".surfacegi", runtime, check);
        Path request = root.resolve("build/surfacegi").resolve(stem + ".surfacegirequest");
        runtime.validateOutput(root);
        if (check) return runtime.finish(root, request, destination, true);
        Exec.Result result = Exec.execResult(host.getAbsolutePath(), "--bake-surface",
                request.toString(), "--output", destination.toString());
        String log = new String(result.stdOutErr, StandardCharsets.UTF_8).trim();
        if (result.ret != 0) throw new IOException("Surface GI bake failed: " + log);
        return log + "\nPublished /" + stem + ".giz" + runtime.finish(root, request, destination, false);
    }

    public static void main(String[] args) throws Exception {
        boolean check = args.length == 3 && args[0].equals("--check");
        if (!check && args.length != 2) throw new IllegalArgumentException("Expected [--check] project root and /path/to/level.surfacegi");
        System.out.println(check ? run(args[1], args[2], true) : bake(args[0], args[1]));
    }
}

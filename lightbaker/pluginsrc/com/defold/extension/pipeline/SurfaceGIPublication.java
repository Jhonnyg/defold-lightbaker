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
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.Map;

/** Prepare a complete bake before replacing any of the player's resources. */
final class SurfaceGIPublication implements AutoCloseable {
    private final Map<Path, Path> outputs = new LinkedHashMap<>();
    private final Path scratch;
    private boolean keepBackup;

    SurfaceGIPublication(Path build) throws IOException {
        scratch = Files.createTempDirectory(build, "surface-");
    }

    Path bindings() {
        return scratch.resolve("vertices.bin");
    }

    // The host creates new files exclusively. It must never see a previous RPL.
    Path stage(Path target) throws IOException {
        if (Files.isSymbolicLink(target) || (Files.exists(target) && !Files.isRegularFile(target)))
            throw new IOException("Expected a regular Surface GI output: " + target);
        return outputs.computeIfAbsent(target, path -> scratch.resolve(outputs.size() + "-" + path.getFileName()));
    }

    Path stagedOrOriginal(Path path) {
        return outputs.getOrDefault(path, path);
    }

    void write(Path path, String content) throws IOException {
        if (Files.isRegularFile(path) && !Files.isSymbolicLink(path) && Files.readString(path).equals(content))
            return;
        Path temp = stage(path);
        Files.writeString(temp, content);
        if (Files.exists(path) && Files.getFileStore(path).supportsFileAttributeView("posix"))
            Files.setPosixFilePermissions(temp, Files.getPosixFilePermissions(path));
    }

    void remove(Path target) throws IOException {
        stage(target);
        outputs.put(target, null);
    }

    void publish() throws IOException {
        var changed = new ArrayList<Path>();
        try {
            for (var entry : outputs.entrySet()) {
                Path target = entry.getKey();
                Files.createDirectories(target.getParent());
                if (Files.exists(target)) {
                    Files.move(target, scratch.resolve("old-" + changed.size()), StandardCopyOption.ATOMIC_MOVE);
                }
                changed.add(target);
                if (entry.getValue() != null)
                    Files.move(entry.getValue(), target, StandardCopyOption.ATOMIC_MOVE);
            }
        } catch (IOException failure) {
            for (int i = changed.size() - 1; i >= 0; --i) {
                try {
                    Path backup = scratch.resolve("old-" + i);
                    Path target = changed.get(i);
                    if (Files.exists(backup))
                        Files.move(backup, target, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
                    else
                        Files.deleteIfExists(target);
                } catch (IOException rollback) {
                    keepBackup = true;
                    failure.addSuppressed(rollback);
                }
            }
            if (keepBackup) throw new IOException("Recover previous Surface GI files from " + scratch, failure);
            throw failure;
        }
    }

    @Override public void close() throws IOException {
        if (keepBackup) return;
        try (var files = Files.newDirectoryStream(scratch)) {
            for (Path path : files) Files.deleteIfExists(path);
        }
        Files.delete(scratch);
    }
}

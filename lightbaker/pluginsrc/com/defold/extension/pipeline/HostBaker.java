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
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashMap;
import java.util.Map;

import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.util.Exec;

/** Locates and invokes the packaged baker, with an atlas-level content cache. */
public final class HostBaker {
    private static final String CACHE_FORMAT = "lightbaker-atlas-cache-v1";
    private static final String DISABLE_CACHE_ENV = "LIGHTBAKER_CACHE_DISABLE";
    private static final String FORCE_REBAKE_ENV = "LIGHTBAKER_FORCE_REBAKE";
    private static final Map<String, String> ARTIFACT_FINGERPRINTS = new HashMap<>();

    public static final class Result {
        private final byte[] hdr;
        private final byte[] preview;
        private final byte[] diagnostics;

        Result(byte[] hdr, byte[] preview, String diagnostics) {
            this.hdr = hdr;
            this.preview = preview;
            this.diagnostics = (diagnostics + "\n").getBytes(StandardCharsets.UTF_8);
        }

        public byte[] getHdr() {
            return hdr;
        }

        public byte[] getPreview() {
            return preview;
        }

        public byte[] getDiagnostics() {
            return diagnostics;
        }
    }

    private static final class BakeOutput {
        final byte[] hdr;
        final byte[] preview;
        final String diagnostics;

        BakeOutput(byte[] hdr, byte[] preview, String diagnostics) {
            this.hdr = hdr;
            this.preview = preview;
            this.diagnostics = diagnostics;
        }

        Result result(String cacheStatus, String cacheKey) {
            return new Result(hdr, preview,
                    annotateDiagnostics(diagnostics, cacheStatus, cacheKey));
        }
    }

    private HostBaker() {
    }

    public static Result bake(Project project, IResource owner, BakeScene scene)
            throws IOException, CompileExceptionError {
        File executable = findExecutable(project);
        if (!executable.isFile()) {
            throw error(owner, missingMessage(project, executable));
        }
        if (!executable.canExecute() && !executable.setExecutable(true)) {
            throw error(owner, "Host baker is not executable: " + executable);
        }

        byte[] sceneBytes = scene.toByteArray();
        String cacheKey = cacheKey(executable, sceneBytes);
        if (truthy(System.getenv(DISABLE_CACHE_ENV))) {
            return runBaker(project, owner, executable, sceneBytes)
                    .result("disabled", cacheKey);
        }

        try {
            return bakeCached(project, owner, executable, sceneBytes, cacheRoot(project), cacheKey);
        } catch (IOException cacheFailure) {
            // Cache corruption or a read-only build directory must not prevent a bake.
            return runBaker(project, owner, executable, sceneBytes)
                    .result("unavailable", cacheKey);
        }
    }

    private static Result bakeCached(
            Project project,
            IResource owner,
            File executable,
            byte[] sceneBytes,
            Path cacheRoot,
            String cacheKey) throws IOException, CompileExceptionError {
        Path bucket = cacheRoot.resolve(cacheKey.substring(0, 2));
        Path entry = bucket.resolve(cacheKey);
        Path lockPath = bucket.resolve(cacheKey + ".lock");
        Files.createDirectories(bucket);

        boolean force = truthy(System.getenv(FORCE_REBAKE_ENV));
        if (!force) {
            BakeOutput cached = readCache(entry, cacheKey);
            if (cached != null) {
                return cached.result("hit", cacheKey);
            }
        }

        try (FileChannel channel = FileChannel.open(
                    lockPath, StandardOpenOption.CREATE, StandardOpenOption.WRITE);
                FileLock ignored = channel.lock()) {
            // Another Bob process may have published this atlas while we waited.
            if (!force) {
                BakeOutput cached = readCache(entry, cacheKey);
                if (cached != null) {
                    return cached.result("hit", cacheKey);
                }
            }

            BakeOutput baked = runBaker(project, owner, executable, sceneBytes);
            try {
                publishCache(entry, cacheKey, baked);
                return baked.result(force ? "forced" : "miss", cacheKey);
            } catch (IOException publishFailure) {
                // The bake itself is useful even if the cache became read-only.
                return baked.result("unavailable", cacheKey);
            }
        }
    }

    private static BakeOutput runBaker(
            Project project,
            IResource owner,
            File executable,
            byte[] sceneBytes) throws IOException, CompileExceptionError {
        File sceneFile = project.createTempFile("lightbaker-scene-", ".pb");
        File hdrFile = project.createTempFile("lightbaker-atlas-", ".hdr");
        File previewFile = project.createTempFile("lightbaker-preview-", ".png");
        Files.write(sceneFile.toPath(), sceneBytes);

        Exec.Result result = Exec.execResult(
                executable.getAbsolutePath(),
                "--bake-scene",
                sceneFile.getAbsolutePath(),
                "--output",
                hdrFile.getAbsolutePath(),
                "--preview",
                previewFile.getAbsolutePath());
        String output = new String(result.stdOutErr, StandardCharsets.UTF_8).trim();
        if (result.ret != 0) {
            throw error(owner, "Host baker failed (exit " + result.ret + "): " + output);
        }
        if (!hdrFile.isFile() || hdrFile.length() == 0) {
            throw error(owner, "Host baker did not produce an HDR atlas: " + output);
        }
        if (!previewFile.isFile() || previewFile.length() == 0) {
            throw error(owner, "Host baker did not produce a PNG preview: " + output);
        }
        if (output.isEmpty()) {
            throw error(owner, "Host baker did not produce bake diagnostics");
        }
        return new BakeOutput(
                Files.readAllBytes(hdrFile.toPath()),
                Files.readAllBytes(previewFile.toPath()),
                output);
    }

    private static Path cacheRoot(Project project) {
        return new File(
                new File(project.getRootDirectory(), project.getBuildDirectory()),
                ".lightbaker-cache").toPath();
    }

    private static BakeOutput readCache(Path entry, String cacheKey) throws IOException {
        Path complete = entry.resolve("complete");
        Path hdr = entry.resolve("atlas.hdr");
        Path preview = entry.resolve("preview.png");
        Path diagnostics = entry.resolve("diagnostics.json");
        if (!Files.isRegularFile(complete)
                || !cacheKey.equals(new String(
                        Files.readAllBytes(complete), StandardCharsets.UTF_8).trim())
                || !nonEmpty(hdr)
                || !nonEmpty(preview)
                || !nonEmpty(diagnostics)) {
            return null;
        }
        return new BakeOutput(
                Files.readAllBytes(hdr),
                Files.readAllBytes(preview),
                new String(Files.readAllBytes(diagnostics), StandardCharsets.UTF_8).trim());
    }

    private static boolean nonEmpty(Path path) throws IOException {
        return Files.isRegularFile(path) && Files.size(path) > 0;
    }

    private static void publishCache(Path entry, String cacheKey, BakeOutput baked)
            throws IOException {
        Files.createDirectories(entry);
        Path staging = Files.createTempDirectory(entry.getParent(), cacheKey + ".tmp-");
        try {
            Path hdr = staging.resolve("atlas.hdr");
            Path preview = staging.resolve("preview.png");
            Path diagnostics = staging.resolve("diagnostics.json");
            Path complete = staging.resolve("complete");
            Files.write(hdr, baked.hdr);
            Files.write(preview, baked.preview);
            Files.write(diagnostics, baked.diagnostics.getBytes(StandardCharsets.UTF_8));
            Files.write(complete, (cacheKey + "\n").getBytes(StandardCharsets.UTF_8));

            atomicReplace(hdr, entry.resolve("atlas.hdr"));
            atomicReplace(preview, entry.resolve("preview.png"));
            atomicReplace(diagnostics, entry.resolve("diagnostics.json"));
            // The completion marker is the commit point and must move last.
            atomicReplace(complete, entry.resolve("complete"));
        } finally {
            Files.deleteIfExists(staging.resolve("atlas.hdr"));
            Files.deleteIfExists(staging.resolve("preview.png"));
            Files.deleteIfExists(staging.resolve("diagnostics.json"));
            Files.deleteIfExists(staging.resolve("complete"));
            Files.deleteIfExists(staging);
        }
    }

    private static void atomicReplace(Path source, Path destination) throws IOException {
        try {
            Files.move(source, destination,
                    StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } catch (AtomicMoveNotSupportedException ignored) {
            Files.move(source, destination, StandardCopyOption.REPLACE_EXISTING);
        }
    }

    private static String cacheKey(File executable, byte[] sceneBytes) throws IOException {
        MessageDigest digest = sha256();
        digest.update(CACHE_FORMAT.getBytes(StandardCharsets.UTF_8));
        digest.update((byte) 0);
        digest.update(Platform.getHostPlatform().getPair().getBytes(StandardCharsets.UTF_8));
        digest.update((byte) 0);
        digest.update(artifactFingerprint(executable).getBytes(StandardCharsets.UTF_8));
        digest.update((byte) 0);
        digest.update(sceneBytes);
        return hex(digest.digest());
    }

    private static synchronized String artifactFingerprint(File executable) throws IOException {
        File directory = executable.getParentFile();
        File[] files = directory.listFiles(File::isFile);
        if (files == null) {
            throw new IOException("Unable to inspect host baker directory: " + directory);
        }
        Arrays.sort(files, Comparator.comparing(File::getName));

        StringBuilder signature = new StringBuilder(directory.getAbsolutePath());
        for (File file : files) {
            signature.append('|').append(file.getName())
                    .append(':').append(file.length())
                    .append(':').append(file.lastModified());
        }
        String signatureKey = signature.toString();
        String cached = ARTIFACT_FINGERPRINTS.get(signatureKey);
        if (cached != null) {
            return cached;
        }

        MessageDigest digest = sha256();
        for (File file : files) {
            digest.update(file.getName().getBytes(StandardCharsets.UTF_8));
            digest.update((byte) 0);
            digest.update(Files.readAllBytes(file.toPath()));
            digest.update((byte) 0);
        }
        String fingerprint = hex(digest.digest());
        ARTIFACT_FINGERPRINTS.put(signatureKey, fingerprint);
        return fingerprint;
    }

    private static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException impossible) {
            throw new IllegalStateException("SHA-256 is required by the Java runtime", impossible);
        }
    }

    private static String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder(bytes.length * 2);
        for (byte value : bytes) {
            result.append(String.format("%02x", value & 0xff));
        }
        return result.toString();
    }

    private static boolean truthy(String value) {
        return value != null && (value.equals("1")
                || value.equalsIgnoreCase("true")
                || value.equalsIgnoreCase("yes"));
    }

    private static String annotateDiagnostics(
            String diagnostics, String cacheStatus, String cacheKey) {
        String trimmed = diagnostics.trim();
        int end = trimmed.lastIndexOf('}');
        if (trimmed.startsWith("{") && end == trimmed.length() - 1) {
            String separator = trimmed.length() > 2 ? "," : "";
            return trimmed.substring(0, end)
                    + separator + "\"cache\":\"" + cacheStatus + "\""
                    + ",\"cache_key\":\"" + cacheKey + "\"}";
        }
        return "{\"status\":\"ok\",\"cache\":\"" + cacheStatus
                + "\",\"cache_key\":\"" + cacheKey + "\"}";
    }

    static String missingMessage(Project project, File executable) {
        boolean checkout = new File(project.getRootDirectory(),
                "lightbaker/plugins/share/pluginLightbakerExt.jar").isFile();
        String remedy = checkout
                ? "In Assets, right-click game.project and choose Install Lightbaker Host Tool, or run utils/build_host_tool.sh."
                : "Use the defold-lightbaker-<version>.zip release asset and choose Project > Fetch Libraries.";
        return "Missing host baker for " + Platform.getHostPlatform().getPair() + ". " + remedy
                + " Checked " + executable;
    }

    static File findExecutable(Project project) {
        Platform platform = Platform.getHostPlatform();
        String name = platform.isWindows() ? "lightmap-bake.exe" : "lightmap-bake";
        File local = new File(
                project.getRootDirectory(),
                "lightbaker/plugins/bin/" + platform.getPair() + "/" + name);
        if (local.isFile()) {
            return local;
        }
        return new File(
                project.getPluginsDirectory(),
                "lightbaker/plugins/bin/" + platform.getPair() + "/" + name);
    }

    private static CompileExceptionError error(IResource owner, String message) {
        return new CompileExceptionError(owner, 0, message);
    }
}

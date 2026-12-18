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
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.Comparator;

import com.defold.lightbaker.proto.LightbakerDDF.ProbeBakeRequest;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeVolumeData;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.util.Exec;

/** Host invocation with one independent cache entry per probe brick. */
public final class HostProbeBaker {
    private static final String CACHE_FORMAT = "lightbaker-probe-brick-cache-v1";
    private static final String DISABLE_CACHE_ENV = "LIGHTBAKER_CACHE_DISABLE";
    private static final String FORCE_REBAKE_ENV = "LIGHTBAKER_FORCE_REBAKE";

    public static final class Result {
        private final ProbeVolumeData volume;
        private final byte[] preview;
        private final String diagnostics;
        private final String cacheStatus;
        private final String cacheKey;
        private final long elapsedMillis;

        private Result(
                ProbeVolumeData volume,
                byte[] preview,
                String diagnostics,
                String cacheStatus,
                String cacheKey,
                long elapsedMillis) {
            this.volume = volume;
            this.preview = preview;
            this.diagnostics = diagnostics;
            this.cacheStatus = cacheStatus;
            this.cacheKey = cacheKey;
            this.elapsedMillis = elapsedMillis;
        }

        public ProbeVolumeData getVolume() {
            return volume;
        }

        public byte[] getPreview() {
            return preview;
        }

        public String getDiagnostics() {
            return diagnostics;
        }

        public String getCacheStatus() {
            return cacheStatus;
        }

        public String getCacheKey() {
            return cacheKey;
        }

        public long getElapsedMillis() {
            return elapsedMillis;
        }
    }

    private static final class RawResult {
        final byte[] volume;
        final byte[] preview;
        final String diagnostics;

        RawResult(byte[] volume, byte[] preview, String diagnostics) {
            this.volume = volume;
            this.preview = preview;
            this.diagnostics = diagnostics;
        }
    }

    private HostProbeBaker() {
    }

    public static Result bake(Project project, IResource owner, ProbeBakeRequest request)
            throws IOException, CompileExceptionError {
        long started = System.nanoTime();
        Result result = bakeInternal(project, owner, request);
        return new Result(
                result.volume,
                result.preview,
                result.diagnostics,
                result.cacheStatus,
                result.cacheKey,
                Math.max(0L, (System.nanoTime() - started) / 1_000_000L));
    }

    private static Result bakeInternal(Project project, IResource owner, ProbeBakeRequest request)
            throws IOException, CompileExceptionError {
        File executable = HostBaker.findExecutable(project);
        if (!executable.isFile()) {
            throw error(owner, HostBaker.missingMessage(project, executable));
        }
        if (!executable.canExecute() && !executable.setExecutable(true)) {
            throw error(owner, "Host probe baker is not executable: " + executable);
        }
        byte[] requestBytes = request.toByteArray();
        String key = cacheKey(executable, requestBytes);
        if (truthy(System.getenv(DISABLE_CACHE_ENV))) {
            return parse(owner, run(project, owner, executable, requestBytes), "disabled", key);
        }

        Path bucket = cacheRoot(project).resolve(key.substring(0, 2));
        Path entry = bucket.resolve(key);
        Path lock = bucket.resolve(key + ".lock");
        try {
            Files.createDirectories(bucket);
            boolean force = truthy(System.getenv(FORCE_REBAKE_ENV));
            if (!force) {
                RawResult cached = read(entry, key);
                if (cached != null) {
                    return parse(owner, cached, "hit", key);
                }
            }
            try (FileChannel channel = FileChannel.open(
                        lock, StandardOpenOption.CREATE, StandardOpenOption.WRITE);
                    FileLock ignored = channel.lock()) {
                if (!force) {
                    RawResult cached = read(entry, key);
                    if (cached != null) {
                        return parse(owner, cached, "hit", key);
                    }
                }
                RawResult baked = run(project, owner, executable, requestBytes);
                try {
                    publish(entry, key, baked);
                    return parse(owner, baked, force ? "forced" : "miss", key);
                } catch (IOException publishFailure) {
                    return parse(owner, baked, "unavailable", key);
                }
            }
        } catch (IOException cacheFailure) {
            return parse(owner, run(project, owner, executable, requestBytes),
                    "unavailable", key);
        }
    }

    private static RawResult run(
            Project project,
            IResource owner,
            File executable,
            byte[] requestBytes) throws IOException, CompileExceptionError {
        File request = project.createTempFile("lightbaker-probe-request-", ".pb");
        File volume = project.createTempFile("lightbaker-probe-volume-", ".probevol");
        File preview = project.createTempFile("lightbaker-probe-preview-", ".png");
        File diagnostics = project.createTempFile("lightbaker-probe-diagnostics-", ".json");
        Files.write(request.toPath(), requestBytes);
        Exec.Result execution = Exec.execResult(
                executable.getAbsolutePath(),
                "--bake-probes", request.getAbsolutePath(),
                "--output", volume.getAbsolutePath(),
                "--preview", preview.getAbsolutePath(),
                "--diagnostics", diagnostics.getAbsolutePath());
        String output = new String(execution.stdOutErr, StandardCharsets.UTF_8).trim();
        if (execution.ret != 0) {
            throw error(owner, "Host probe baker failed (exit " + execution.ret + "): " + output);
        }
        if (!nonEmpty(volume.toPath()) || !nonEmpty(preview.toPath())
                || !nonEmpty(diagnostics.toPath())) {
            throw error(owner, "Host probe baker omitted an output: " + output);
        }
        return new RawResult(
                Files.readAllBytes(volume.toPath()),
                Files.readAllBytes(preview.toPath()),
                new String(Files.readAllBytes(diagnostics.toPath()), StandardCharsets.UTF_8).trim());
    }

    private static Result parse(
            IResource owner,
            RawResult raw,
            String cacheStatus,
            String cacheKey) throws CompileExceptionError {
        try {
            ProbeVolumeData volume = ProbeVolumeData.parseFrom(raw.volume);
            if (!volume.isInitialized() || volume.getFormatVersion() != 1
                    || (volume.getShOrder() != 1 && volume.getShOrder() != 2)) {
                throw new IOException("unsupported format or SH order");
            }
            return new Result(volume, raw.preview, raw.diagnostics, cacheStatus, cacheKey, 0L);
        } catch (IOException exception) {
            throw error(owner, "Unable to parse host probe output: " + exception.getMessage());
        }
    }

    private static RawResult read(Path entry, String key) throws IOException {
        Path complete = entry.resolve("complete");
        Path volume = entry.resolve("brick.probevol");
        Path preview = entry.resolve("preview.png");
        Path diagnostics = entry.resolve("diagnostics.json");
        if (!nonEmpty(complete)
                || !key.equals(new String(Files.readAllBytes(complete),
                        StandardCharsets.UTF_8).trim())
                || !nonEmpty(volume) || !nonEmpty(preview) || !nonEmpty(diagnostics)) {
            return null;
        }
        return new RawResult(
                Files.readAllBytes(volume),
                Files.readAllBytes(preview),
                new String(Files.readAllBytes(diagnostics), StandardCharsets.UTF_8).trim());
    }

    private static void publish(Path entry, String key, RawResult result) throws IOException {
        Files.createDirectories(entry);
        Files.write(entry.resolve("brick.probevol"), result.volume);
        Files.write(entry.resolve("preview.png"), result.preview);
        Files.write(entry.resolve("diagnostics.json"),
                (result.diagnostics + "\n").getBytes(StandardCharsets.UTF_8));
        // The completion marker is written last and is the cache commit point.
        Files.write(entry.resolve("complete"), (key + "\n").getBytes(StandardCharsets.UTF_8));
    }

    private static boolean nonEmpty(Path path) throws IOException {
        return Files.isRegularFile(path) && Files.size(path) > 0;
    }

    private static Path cacheRoot(Project project) {
        return new File(new File(project.getRootDirectory(), project.getBuildDirectory()),
                ".lightbaker-probe-cache").toPath();
    }

    private static String cacheKey(File executable, byte[] request) throws IOException {
        MessageDigest digest = sha256();
        digest.update(CACHE_FORMAT.getBytes(StandardCharsets.UTF_8));
        File[] artifacts = executable.getParentFile().listFiles(File::isFile);
        if (artifacts == null) {
            throw new IOException("Unable to inspect host baker artifacts");
        }
        Arrays.sort(artifacts, Comparator.comparing(File::getName));
        for (File artifact : artifacts) {
            digest.update(artifact.getName().getBytes(StandardCharsets.UTF_8));
            digest.update((byte) 0);
            digest.update(Files.readAllBytes(artifact.toPath()));
        }
        digest.update(request);
        return hex(digest.digest());
    }

    private static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException impossible) {
            throw new IllegalStateException(impossible);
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

    private static CompileExceptionError error(IResource owner, String message) {
        return new CompileExceptionError(owner, 0, message);
    }
}

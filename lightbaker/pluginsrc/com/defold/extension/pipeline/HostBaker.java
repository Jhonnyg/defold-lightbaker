package com.defold.extension.pipeline;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.util.Exec;

/** Locates and invokes the LB-032 packaged baker for the current host. */
public final class HostBaker {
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

    private HostBaker() {
    }

    public static Result bake(Project project, IResource owner, BakeScene scene)
            throws IOException, CompileExceptionError {
        File executable = findExecutable(project);
        if (!executable.isFile()) {
            throw error(owner, "Missing host baker for " + Platform.getHostPlatform().getPair()
                    + ": " + executable);
        }
        if (!executable.canExecute() && !executable.setExecutable(true)) {
            throw error(owner, "Host baker is not executable: " + executable);
        }

        File sceneFile = project.createTempFile("lightbaker-scene-", ".pb");
        File hdrFile = project.createTempFile("lightbaker-atlas-", ".hdr");
        File previewFile = project.createTempFile("lightbaker-preview-", ".png");
        Files.write(sceneFile.toPath(), scene.toByteArray());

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
        return new Result(
                Files.readAllBytes(hdrFile.toPath()),
                Files.readAllBytes(previewFile.toPath()),
                output);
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

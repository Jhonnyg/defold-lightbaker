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
import java.io.InputStream;
import java.io.OutputStream;
import java.math.BigInteger;
import java.net.URL;
import java.net.URLConnection;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Comparator;
import java.util.Map;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import com.dynamo.bob.Platform;

/** Shared installer for explicit, approved requests from the editor. */
public final class HostInstaller {
    // Pin the compatible published tools, including the native libraries in each archive.
    private static final String VERSION = "0.2.0";
    private static final Map<String, String> SHA256 = Map.of(
            "arm64-linux", "80fef667e4b46c997c279c511ccefa04fab4d358b4224eb1f536f1674011b395",
            "arm64-macos", "90f1a00237347358e84486d2f9c6f3d02c3373be9fa800852c4ebbbfec48d4be",
            "x86_64-linux", "32ed47c41d456ced53484e44d9a80bdcc5936dc841fa5c4ab1a00d63044f69e5",
            "x86_64-macos", "eb5770d61ea082dfaf7f109b9a0525117255df009b3abca3620d84790055bd65",
            "x86_64-win32", "3dd9629280f078ffcd7e1de82139b33dd8b90defb819b4f5d0eee8162f38d705");

    private static final String PLUGIN = "lightbaker/plugins/share/pluginLightbakerExt.jar";

    private HostInstaller() {}

    /** Check both disk locations before the editor looks in its mounted libraries. */
    public static String missingHost(String projectDirectory) {
        Path root = Path.of(projectDirectory);
        String pair = Platform.getHostPlatform().getPair();
        Path relative = Path.of("lightbaker/plugins/bin", pair, executableName(pair));
        if (Files.isRegularFile(root.resolve(relative)) || Files.isRegularFile(root.resolve("build/plugins").resolve(relative))) {
            return null;
        }
        return pair;
    }

    public static String install(String projectDirectory) throws IOException {
        String pair = Platform.getHostPlatform().getPair();
        String expected = SHA256.get(pair);
        if (expected == null) {
            throw new IOException("No Lightbaker host release for " + pair);
        }
        Path root = Path.of(projectDirectory).toRealPath();
        // A library belongs to the dependency manager. Only populate the project's
        // extracted plugin directory when its mounted package lacks the host tool.
        Path base = Files.isRegularFile(root.resolve(PLUGIN)) ? root : root.resolve("build/plugins");
        if (!Files.isRegularFile(base.resolve(PLUGIN)) || !base.resolve(PLUGIN).toRealPath().startsWith(root)) {
            throw new IOException("Fetch the Lightbaker library before installing its native tool.");
        }
        Path plugins = base.resolve("lightbaker/plugins").toRealPath();
        Path bin = Files.createDirectories(plugins.resolve("bin")).toRealPath();
        if (!bin.startsWith(root)) {
            throw new IOException("Lightbaker host directory is outside this project.");
        }
        Path destination = bin.resolve(pair);
        if (Files.isRegularFile(destination.resolve(executableName(pair)))) {
            return "Keeping the existing Lightbaker host in " + destination;
        }
        if (Files.exists(destination, LinkOption.NOFOLLOW_LINKS)) {
            throw new IOException("Incomplete Lightbaker host. Move " + destination + " aside and try again.");
        }

        URL url = new URL("https://github.com/Jhonnyg/defold-lightbaker/releases/download/v"
                + VERSION + "/lightbaker-host-" + pair + ".zip");
        URLConnection connection = url.openConnection();
        connection.setConnectTimeout(15000);
        connection.setReadTimeout(60000);
        try (InputStream input = connection.getInputStream()) {
            installArchive(bin, pair, input, expected);
        } catch (IOException failure) {
            throw new IOException("Could not install " + url + " — " + failure.getMessage(), failure);
        }
        return "Installed Lightbaker " + VERSION + " for " + pair + ". You can now bake.";
    }

    private static String executableName(String pair) {
        return pair.endsWith("-win32") ? "lightmap-bake.exe" : "lightmap-bake";
    }

    static void installArchive(Path bin, String pair, InputStream input, String expected) throws IOException {
        Path staging = Files.createTempDirectory(bin, ".install-");
        try {
            Path archive = staging.resolve("host.zip");
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            // The largest pinned ZIP is under 52 MB. Bound even a chunked response.
            try (OutputStream output = Files.newOutputStream(archive)) {
                int remaining = 64 * 1024 * 1024;
                byte[] buffer = new byte[65536];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    remaining -= count;
                    if (remaining < 0) {
                        throw new IOException("Oversized Lightbaker download");
                    }
                    digest.update(buffer, 0, count);
                    output.write(buffer, 0, count);
                }
            }
            String actual = String.format("%064x", new BigInteger(1, digest.digest()));
            if (!actual.equals(expected)) {
                throw new IOException("Lightbaker download for " + pair + " failed SHA-256 verification. Retry the install.");
            }

            Path payload = Files.createDirectory(staging.resolve("host"));
            String prefix = "lightbaker/plugins/bin/" + pair + "/";
            try (ZipInputStream zip = new ZipInputStream(Files.newInputStream(archive))) {
                ZipEntry entry;
                while ((entry = zip.getNextEntry()) != null) {
                    String name = entry.getName();
                    if (!name.startsWith(prefix) || name.contains("\\") || name.contains(":")) {
                        throw new IOException("Unexpected Lightbaker archive entry: " + name);
                    }
                    Path file = payload.resolve(name.substring(prefix.length())).normalize();
                    if (!file.startsWith(payload)) {
                        throw new IOException("Invalid Lightbaker archive path: " + name);
                    }
                    if (!entry.isDirectory()) {
                        Files.createDirectories(file.getParent());
                        Files.copy(zip, file);
                    }
                }
            }

            Path tool = payload.resolve(executableName(pair));
            if (!Files.isRegularFile(tool) || (!Files.isExecutable(tool) && !tool.toFile().setExecutable(true))) {
                throw new IOException("Missing or unusable baker in the " + pair + " archive.");
            }
            // Publish the complete directory at once, without replacing an existing build.
            Files.move(payload, bin.resolve(pair));
        } catch (NoSuchAlgorithmException impossible) {
            throw new AssertionError(impossible);
        } finally {
            try (Stream<Path> paths = Files.walk(staging)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toArray(Path[]::new)) {
                    Files.delete(path);
                }
            }
        }
    }
}

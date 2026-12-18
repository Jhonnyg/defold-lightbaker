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
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Comparator;
import java.util.Properties;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import com.dynamo.bob.Platform;

/** Shared installer for explicit, approved requests from the editor. */
public final class HostInstaller {
    // Use the copy embedded at plugin build time, never a project override for a download.
    private static final Properties HOSTS = loadHosts();
    static final String TOOL_VERSION = HOSTS.getProperty("tool_version");
    private static final String PLUGIN = "lightbaker/plugins/share/pluginLightbakerExt.jar";

    private HostInstaller() {}

    private static Properties loadHosts() {
        Properties hosts = new Properties();
        try (InputStream input = HostInstaller.class.getResourceAsStream("install.lightbakerhost")) {
            if (input == null) {
                throw new IOException("Missing Lightbaker host versions in the pipeline plugin.");
            }
            hosts.load(input);
            if (!hosts.getProperty("tool_version", "").matches("[0-9]+\\.[0-9]+\\.[0-9]+")
                    || !hosts.getProperty("release_tag", "").matches("v[0-9]+\\.[0-9]+\\.[0-9]+")) {
                throw new IOException("Invalid Lightbaker host versions.");
            }
            return hosts;
        } catch (IOException error) {
            throw new ExceptionInInitializerError(error);
        }
    }

    static String archiveDigest(String pair) {
        return HOSTS.getProperty("sha256." + pair);
    }

    private static Path cache(Path root, String pair) {
        return root.resolve(".internal/lightbaker").resolve(pair);
    }

    // Only the version pinned in this plugin is executable. Never resolve a path
    // from a receipt, the previous version, or a project setting.
    static Path findExecutable(Path root, Path plugins, String pair) {
        Path relative = Path.of("lightbaker/plugins/bin", pair, executableName(pair));
        Path local = root.resolve(relative);
        if (Files.isRegularFile(local)) {
            return local;
        }
        Path packaged = plugins.resolve(relative);
        if (Files.isRegularFile(packaged)) {
            return packaged;
        }
        Path managed = cache(root, pair).resolve(TOOL_VERSION);
        Path tool = managed.resolve(executableName(pair));
        String digest = archiveDigest(pair);
        if (digest != null && Files.isRegularFile(tool, LinkOption.NOFOLLOW_LINKS)
                && hasReceipt(managed, pair, TOOL_VERSION, digest)) {
            return tool;
        }
        return packaged;
    }

    private static String receipt(String pair, String version, String digest) {
        return "format_version=1\nplatform=" + pair + "\ntool_version=" + version
                + "\narchive_sha256=" + digest + "\n";
    }

    private static boolean hasReceipt(Path directory, String pair, String version, String digest) {
        Path file = directory.resolve("install.properties");
        try {
            return Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS) && Files.size(file) < 1024
                    && receipt(pair, version, digest).equals(Files.readString(file));
        } catch (IOException ignored) {
            return false;
        }
    }

    /** Return the platform and versions to display, or null when the editor can proceed offline. */
    public static String[] installRequest(String projectDirectory) throws IOException {
        String pair = Platform.getHostPlatform().getPair();
        Path root = Path.of(projectDirectory);
        if (Files.isRegularFile(findExecutable(root, root.resolve("build/plugins"), pair))) {
            return null;
        }
        Path last = cache(root, pair).resolve("last-installed");
        String previous = null;
        if (Files.isRegularFile(last, LinkOption.NOFOLLOW_LINKS) && Files.size(last) < 64) {
            String value = Files.readString(last).trim();
            if (value.matches("[0-9]+\\.[0-9]+\\.[0-9]+") && !value.equals(TOOL_VERSION)) {
                previous = value;
            }
        }
        return new String[] {pair, TOOL_VERSION, previous};
    }

    public static String install(String projectDirectory) throws IOException {
        String pair = Platform.getHostPlatform().getPair();
        String expected = archiveDigest(pair);
        if (expected == null) {
            throw new IOException("No Lightbaker host release for " + pair);
        }
        Path root = Path.of(projectDirectory).toRealPath();
        Path plugins = root.resolve("build/plugins");
        Path existing = findExecutable(root, plugins, pair);
        if (Files.isRegularFile(existing)) {
            return "Keeping the existing Lightbaker host in " + existing.getParent();
        }
        Path plugin = Files.isRegularFile(root.resolve(PLUGIN)) ? root.resolve(PLUGIN) : plugins.resolve(PLUGIN);
        if (!Files.isRegularFile(plugin) || !plugin.toRealPath().startsWith(root)) {
            throw new IOException("Fetch the Lightbaker library before installing its native tool.");
        }

        // Do not write to plugins/bin (local builds) or build/plugins (Bob extraction).
        Path directory = root;
        for (Path part : root.relativize(cache(root, pair))) {
            directory = directory.resolve(part);
            if (Files.isSymbolicLink(directory)) {
                throw new IOException("Refusing to install through a symbolic link: " + directory);
            }
            Files.createDirectories(directory);
        }
        Path destination = directory.resolve(TOOL_VERSION);
        if (Files.exists(destination, LinkOption.NOFOLLOW_LINKS)) {
            throw new IOException("Unrecognized or incomplete Lightbaker install. Move " + destination + " aside and retry.");
        }

        URL url = new URL("https://github.com/Jhonnyg/defold-lightbaker/releases/download/"
                + HOSTS.getProperty("release_tag") + "/lightbaker-host-" + pair + ".zip");
        URLConnection connection = url.openConnection();
        connection.setConnectTimeout(15000);
        connection.setReadTimeout(60000);
        try (InputStream input = connection.getInputStream()) {
            installArchive(directory, pair, TOOL_VERSION, input, expected);
        } catch (IOException failure) {
            throw new IOException("Could not install " + url + " — " + failure.getMessage(), failure);
        }
        return "Installed Lightbaker " + TOOL_VERSION + " for " + pair + ". You can now bake.";
    }

    private static String executableName(String pair) {
        return pair.endsWith("-win32") ? "lightmap-bake.exe" : "lightmap-bake";
    }

    static void installArchive(Path directory, String pair, String version, InputStream input, String expected) throws IOException {
        Path staging = Files.createTempDirectory(directory, ".install-");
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
            // Publish a complete, immutable version. Keep older tools for offline rollbacks.
            Files.writeString(payload.resolve("install.properties"), receipt(pair, version, actual),
                    StandardOpenOption.CREATE_NEW);
            Path last = Files.writeString(staging.resolve("last-installed"), version + "\n");
            Files.move(payload, directory.resolve(version));
            // This hint is only used for the next update dialog.
            Files.move(last, directory.resolve("last-installed"), StandardCopyOption.REPLACE_EXISTING);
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

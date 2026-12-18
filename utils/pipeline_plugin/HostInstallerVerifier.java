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

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.math.BigInteger;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.Comparator;
import java.util.Properties;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Offline check of the editor download's verification and publication step. */
public final class HostInstallerVerifier {
    private static final String PAIR = "x86_64-linux";
    private static final String ROOT = "lightbaker/plugins/bin/" + PAIR + "/";

    private static byte[] archive(String... names) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            for (String name : names) {
                zip.putNextEntry(new ZipEntry(name));
                zip.write(42);
                zip.closeEntry();
            }
        }
        return bytes.toByteArray();
    }

    private static String digest(byte[] bytes) throws Exception {
        byte[] hash = MessageDigest.getInstance("SHA-256").digest(bytes);
        return String.format("%064x", new BigInteger(1, hash));
    }

    private static void reject(Path bin, byte[] bytes, String hash) throws IOException {
        try {
            HostInstaller.installArchive(bin, PAIR, HostInstaller.TOOL_VERSION, new ByteArrayInputStream(bytes), hash);
            throw new AssertionError("Unexpected install");
        } catch (IOException expected) {
            try (Stream<Path> paths = Files.list(bin)) {
                if (paths.findAny().isPresent()) {
                    throw new AssertionError("Partial install left on disk", expected);
                }
            }
        }
    }

    private static void verifyLookup(Path root) throws IOException {
        String version = HostInstaller.TOOL_VERSION;
        Path plugins = root.resolve("build/plugins");
        Path cache = root.resolve(".internal/lightbaker").resolve(PAIR);
        Path current = Files.createDirectories(cache.resolve(version));
        Path managed = Files.writeString(current.resolve("lightmap-bake"), "managed");
        Path receipt = current.resolve("install.properties");
        Path packaged = plugins.resolve(ROOT).resolve("lightmap-bake");
        Path local = root.resolve(ROOT).resolve("lightmap-bake");
        String expected = "format_version=1\nplatform=" + PAIR + "\ntool_version=" + version
                + "\narchive_sha256=" + HostInstaller.archiveDigest(PAIR) + "\n";
        // Never follow a user-edited path in the hint or accept an unmarked or stale tool.
        Files.writeString(cache.resolve("last-installed"), "../../outside");
        for (String invalid : new String[] {"", expected.replace(PAIR, "arm64-linux"),
                expected.replace(version, "0.0.1"), expected.replace("sha256=", "sha256=0")}) {
            Files.writeString(receipt, invalid);
            if (Files.exists(HostInstaller.findExecutable(root, plugins, PAIR))) {
                throw new AssertionError("Unverified tool selected");
            }
        }
        Files.writeString(receipt, expected);
        if (!managed.equals(HostInstaller.findExecutable(root, plugins, PAIR))) {
            throw new AssertionError("Current offline tool ignored");
        }
        Files.createDirectories(packaged.getParent());
        Files.writeString(packaged, "packaged");
        if (!packaged.equals(HostInstaller.findExecutable(root, plugins, PAIR))) {
            throw new AssertionError("Packaged tool ignored");
        }
        Files.createDirectories(local.getParent());
        Files.writeString(local, "local");
        if (!local.equals(HostInstaller.findExecutable(root, plugins, PAIR))) {
            throw new AssertionError("Local rebuild shadowed");
        }
    }

    public static void main(String[] args) throws Exception {
        // The checked-in plugin and the editor must agree on every host pin.
        Properties pins = new Properties();
        try (InputStream input = Files.newInputStream(Path.of(args[0]))) {
            pins.load(input);
        }
        Properties embedded = new Properties();
        try (InputStream input = HostInstaller.class.getResourceAsStream("install.lightbakerhost")) {
            embedded.load(input);
        }
        if (!pins.equals(embedded)) {
            throw new AssertionError("Rebuild the plugin after changing the native baker pins");
        }
        for (String pair : new String[] {"arm64-macos", "x86_64-macos", "arm64-linux", PAIR, "x86_64-win32"}) {
            if (!HostInstaller.archiveDigest(pair).matches("[0-9a-f]{64}")) {
                throw new AssertionError("Invalid host pin for " + pair);
            }
        }
        String version = HostInstaller.TOOL_VERSION;
        Path bin = Files.createTempDirectory("lightbaker-host-test-");
        try {
            byte[] valid = archive(ROOT + "lightmap-bake", ROOT + "libtest.so", ROOT + "licenses/test.txt");
            reject(bin, valid, "bad checksum");
            for (String bad : new String[] {ROOT + "missing", ROOT + "../escape", "wrong-host/lightmap-bake"}) {
                byte[] invalid = archive(bad);
                reject(bin, invalid, digest(invalid));
            }
            // Updating is side by side. Failed or cancelled downloads must not
            // invalidate an older extension's offline installation.
            String previous = "0.0.1";
            HostInstaller.installArchive(bin, PAIR, previous, new ByteArrayInputStream(valid), digest(valid));
            Path last = bin.resolve("last-installed");
            try {
                HostInstaller.installArchive(bin, PAIR, version, new ByteArrayInputStream(valid), "bad checksum");
                throw new AssertionError("Invalid upgrade allowed");
            } catch (IOException expected) {
                if (!previous.equals(Files.readString(last).trim()) || Files.exists(bin.resolve(version))) {
                    throw new AssertionError("Failed upgrade changed the install", expected);
                }
            }

            HostInstaller.installArchive(bin, PAIR, version, new ByteArrayInputStream(valid), digest(valid));
            Path host = bin.resolve(version);
            if (!Files.isExecutable(bin.resolve(previous).resolve("lightmap-bake"))
                    || !version.equals(Files.readString(last).trim())
                    || !Files.readString(host.resolve("install.properties")).equals(
                            "format_version=1\nplatform=" + PAIR + "\ntool_version=" + version
                            + "\narchive_sha256=" + digest(valid) + "\n")) {
                throw new AssertionError("Missing versioned installation or incorrect receipt");
            }
            if (!Files.isExecutable(host.resolve("lightmap-bake")) || !Files.isRegularFile(host.resolve("libtest.so"))
                    || !Files.isRegularFile(host.resolve("licenses/test.txt"))) {
                throw new AssertionError("Incomplete host");
            }
            Path tool = host.resolve("lightmap-bake");
            Files.writeString(tool, "local");
            try {
                HostInstaller.installArchive(bin, PAIR, version, new ByteArrayInputStream(valid), digest(valid));
                throw new AssertionError("Existing directory replaced");
            } catch (IOException expected) {
                if (!"local".equals(Files.readString(tool))) {
                    throw new AssertionError("Local tool changed", expected);
                }
            }
            verifyLookup(bin.resolve("project"));
            System.out.println("Verified host archive integrity, upgrade, failure recovery and local build priority");
        } finally {
            try (Stream<Path> paths = Files.walk(bin)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toArray(Path[]::new)) {
                    Files.delete(path);
                }
            }
        }
    }
}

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
import java.math.BigInteger;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.Comparator;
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
            HostInstaller.installArchive(bin, PAIR, new ByteArrayInputStream(bytes), hash);
            throw new AssertionError("Unexpected install");
        } catch (IOException expected) {
            try (Stream<Path> paths = Files.list(bin)) {
                if (paths.findAny().isPresent()) {
                    throw new AssertionError("Partial install left on disk", expected);
                }
            }
        }
    }

    public static void main(String[] args) throws Exception {
        Path bin = Files.createTempDirectory("lightbaker-host-test-");
        try {
            byte[] valid = archive(ROOT + "lightmap-bake", ROOT + "libtest.so", ROOT + "licenses/test.txt");
            reject(bin, valid, "bad checksum");
            for (String bad : new String[] {ROOT + "missing", ROOT + "../escape", "wrong-host/lightmap-bake"}) {
                byte[] invalid = archive(bad);
                reject(bin, invalid, digest(invalid));
            }
            HostInstaller.installArchive(bin, PAIR, new ByteArrayInputStream(valid), digest(valid));
            Path host = bin.resolve(PAIR);
            if (!Files.isExecutable(host.resolve("lightmap-bake")) || !Files.isRegularFile(host.resolve("libtest.so"))
                    || !Files.isRegularFile(host.resolve("licenses/test.txt"))) {
                throw new AssertionError("Incomplete host");
            }
            Path tool = host.resolve("lightmap-bake");
            Files.writeString(tool, "local");
            try {
                HostInstaller.installArchive(bin, PAIR, new ByteArrayInputStream(valid), digest(valid));
                throw new AssertionError("Existing directory replaced");
            } catch (IOException expected) {
                if (!"local".equals(Files.readString(tool))) {
                    throw new AssertionError("Local tool changed", expected);
                }
            }
            System.out.println("Verified host archive integrity, installation and local build preservation");
        } finally {
            try (Stream<Path> paths = Files.walk(bin)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toArray(Path[]::new)) {
                    Files.delete(path);
                }
            }
        }
    }
}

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

import com.defold.lightbaker.proto.LightbakerDDF.SurfaceGIDesc;
import com.defold.lightbaker.proto.LightbakerDDF.SurfaceReflectionProbe;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.fs.IResource;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

/** Validate authored reflection settings before exporting geometry and pair the two native outputs. */
public final class SurfaceGIReflections {
    private SurfaceGIReflections() {}

    static void validate(IResource input, SurfaceGIDesc settings) throws CompileExceptionError {
        if (!settings.getBakeReflections()) return;
        int side = settings.getReflectionResolution();
        if (side != 32 && side != 64)
            throw new CompileExceptionError(input, 0, "Choose 32 or 64 pixels for Reflection Resolution.");
        if (settings.getReflectionProbesCount() > 8 || Integer.compareUnsigned(settings.getReflectionGapBudget(), 7) > 0)
            throw new CompileExceptionError(input, 0, "Use up to eight reflection probes and zero to seven extra probes.");
        int index = 0;
        for (var probe : settings.getReflectionProbesList()) {
            ++index;
            if (probe.getMask() < 1 || probe.getMask() > 3 ||
                    !inside(probe.getMinX(), probe.getX(), probe.getMaxX()) ||
                    !inside(probe.getMinY(), probe.getY(), probe.getMaxY()) ||
                    !inside(probe.getMinZ(), probe.getZ(), probe.getMaxZ()) ||
                    !positive(probe.getFadeX()) || !positive(probe.getFadeZ()) ||
                    (probe.getCustomInfluence() &&
                            (!positive(probe.getRight() - probe.getLeft()) || !positive(probe.getFarZ() - probe.getNearZ())))) {
                throw new CompileExceptionError(input, 0, "Reflection probe " + index + " (" + probe.getName()
                        + ") needs a capture inside its box, an ordered influence area and positive fade widths.");
            }
        }
    }

    private static boolean positive(float value) {
        return value > 0 && Float.isFinite(value);
    }

    private static boolean inside(float min, float eye, float max) {
        return min < eye && eye < max && Float.isFinite(max - min);
    }

    private static int word(RandomAccessFile file) throws IOException {
        return Integer.reverseBytes(file.readInt());
    }

    // DRP derives the surface fingerprint from the uncompressed size and
    // the length and trailing checksum of each compressed block.
    static void verify(Path surface, Path reflections) throws IOException {
        try (var gi = new RandomAccessFile(surface.toFile(), "r");
             var probes = new RandomAccessFile(reflections.toFile(), "r")) {
            if (word(gi) != 0x315a4744) throw new IOException("Expected DGZ1 surface data.");
            int tag = word(gi);
            while (gi.getFilePointer() < gi.length()) {
                int length = word(gi);
                if (length < 4 || length > gi.length() - gi.getFilePointer())
                    throw new IOException("Invalid surface data block.");
                gi.seek(gi.getFilePointer() + length - 4);
                tag = tag * 65599 + length + word(gi);
            }
            header(probes);
            if (word(probes) != tag)
                throw new IOException("Reflection probes do not match the surface bake. Bake Surface GI again.");
        }
    }

    // RPL5/7/8 wrap the same RPL4 layout. Leave the file positioned at the surface tag.
    private static int header(RandomAccessFile probes) throws IOException {
        int magic = word(probes);
        if (magic == 0x354c5052 || magic == 0x374c5052 || magic == 0x384c5052) {
            int bounds = word(probes);
            if (bounds < 0 || bounds > 256) throw new IOException("Invalid reflection bounds.");
            probes.seek(8 + 24L * bounds);
            magic = word(probes);
        }
        int count = word(probes);
        if (magic != 0x344c5052 || count < 1 || count > 8 || word(probes) != 16)
            throw new IOException("Invalid reflection layout. Bake Surface GI again.");
        return count;
    }

    private static float coordinate(RandomAccessFile file) throws IOException {
        float value = Float.intBitsToFloat(word(file));
        if (!Float.isFinite(value)) throw new IOException("Invalid reflection coordinate.");
        return value;
    }

    /**
     * Read the last published captures for the editor overlay, including fitted
     * positions and any added coverage. Only the probe rows are populated.
     * This snapshot is independent of unsaved edits and never used as input.
     */
    public static List<SurfaceReflectionProbe> readLayout(String source) throws IOException {
        String stem = source.substring(0, source.length() - ".surfacegi".length());
        Path path = Path.of(new SurfaceGIProject(stem).reflectionPath());
        try (var file = new RandomAccessFile(path.toFile(), "r")) {
            int count = header(file);
            // Skip the tag and three 128-float BRDF tables. Each 64-byte
            // probe is followed by 3 roughness levels of 6 padded faces,
            // each texel storing 64 unsigned short patch indices.
            final long links = 3L * 6 * 18 * 18 * 64 * 2;
            file.seek(file.getFilePointer() + 4 + 3 * 128 * 4);
            if (file.length() - file.getFilePointer() < count * (64 + links))
                throw new IOException("Truncated reflection layout.");
            var layout = new ArrayList<SurfaceReflectionProbe>(count);
            for (int i = 0; i < count; ++i) {
                var probe = SurfaceReflectionProbe.newBuilder();
                probe.setX(coordinate(file)).setY(coordinate(file)).setZ(coordinate(file)).setMask(word(file));
                probe.setMinX(coordinate(file)).setMinY(coordinate(file)).setMinZ(coordinate(file));
                probe.setCustomInfluence(true).setLeft(coordinate(file));
                probe.setMaxX(coordinate(file)).setMaxY(coordinate(file)).setMaxZ(coordinate(file));
                probe.setRight(coordinate(file)).setNearZ(coordinate(file)).setFarZ(coordinate(file));
                probe.setFadeX(coordinate(file)).setFadeZ(coordinate(file));
                layout.add(probe.build());
                file.seek(file.getFilePointer() + links);
            }
            return layout;
        }
    }
}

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

import java.awt.image.BufferedImage;
import javax.imageio.ImageIO;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.zip.Inflater;

/** Independent check of DGI2 and DGI4 offsets and packed transport consumed by DRP. */
public final class TransferPackageVerifier {
    private static void check(boolean ok, String field) {
        if (!ok) throw new IllegalArgumentException("Invalid " + field);
    }

    private static ByteBuffer unpack(Path path) throws Exception {
        ByteBuffer src = ByteBuffer.wrap(Files.readAllBytes(path)).order(ByteOrder.LITTLE_ENDIAN);
        check(src.getInt() == 0x315a4744, "DGZ1 header");
        byte[] bytes = new byte[src.getInt()];
        Inflater inflater = new Inflater();
        try {
            for (int offset = 0; offset < bytes.length; offset += 262144) {
                int length = src.getInt();
                int expected = Math.min(262144, bytes.length - offset);
                inflater.reset();
                inflater.setInput(src.array(), src.position(), length);
                check(inflater.inflate(bytes, offset, expected) == expected &&
                        inflater.finished() && inflater.getRemaining() == 0, "block");
                src.position(src.position() + length);
            }
        } finally {
            inflater.end();
        }
        check(!src.hasRemaining(), "trailing bytes");
        return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
    }

    // Read the same DGZ1 block checksums as the runtime. Two identically
    // sized bakes can assign different IDs to the same surface.
    private static void verifyReflections(Path bake, Path file, String format, int probeCount, int mask,
                                          int polishedSide) throws Exception {
        ByteBuffer compressed = ByteBuffer.wrap(Files.readAllBytes(bake)).order(ByteOrder.LITTLE_ENDIAN);
        int tag = compressed.getInt(4);
        compressed.position(8);
        while (compressed.hasRemaining()) {
            int length = compressed.getInt();
            compressed.position(compressed.position() + length);
            tag = tag * 65599 + length + compressed.getInt(compressed.position() - 4);
        }
        int receivers = unpack(bake).getInt(32);
        ByteBuffer data = ByteBuffer.wrap(Files.readAllBytes(file)).order(ByteOrder.LITTLE_ENDIAN);
        if (!format.equals("RPL4")) {
            for (int i = 0; i < 4; ++i) check(data.get() == format.charAt(i), "reflection envelope");
            int boxes = data.getInt();
            check(boxes >= 0 && boxes <= 256, "reflection bounds");
            if (format.equals("RPL5")) check(boxes == 0, "matte fixture");
            else check(boxes == (mask == 2 ? 4 : 1), "glossy fixture");
            data.position(8 + 24*boxes);
        }
        check(data.getInt() == 0x344c5052 && data.getInt() == probeCount && data.getInt() == 16, "RPL4 header");
        check(data.getInt() == tag, "reflection links belong to a different bake");
        for (int i = 0; i < 384; ++i) check(Float.isFinite(data.getFloat()), "BRDF");
        int depth = 6*18*18;
        int linked = 0;
        int[] misses = new int[probeCount*3*depth];
        for (int probe = 0; probe < probeCount; ++probe) {
            float x = data.getFloat(), y = data.getFloat(), z = data.getFloat();
            check(data.getInt() == (probe == 0 ? 3 : 2), "reflection probe mask");
            if (probeCount == 1) check(x == 0 && y == 1 && z == 0, "authored position");
            if (format.equals("RPL8") && probeCount == 2 && probe == 0)
                check(x < 0, "eye should move toward the red wall");
            check(x > data.getFloat() && y > data.getFloat() && z > data.getFloat(), "eye lower bounds");
            data.getFloat();
            check(x < data.getFloat() && y < data.getFloat() && z < data.getFloat(), "eye upper bounds");
            data.position(data.position() + 20);
            for (int i = 0; i < 3*depth; ++i) {
                for (int k = 0; k < 64; ++k) {
                    int id = data.getShort() & 65535;
                    if (id == 65535) ++misses[probe*3*depth+i];
                    else {
                        check(id < receivers, "reflection patch ID");
                        ++linked;
                    }
                }
            }
        }
        check(linked > 0, "empty reflections");
        for (int count : misses) check((data.get() & 255) <= count, "reflection sky");
        int flags = data.getInt();
        int packed = format.equals("RPL8") ? mask << 16 : 0;
        int expectedFlags = mask == 0 ? 0 : packed | (polishedSide << 8) | 2;
        check((flags & ~1) == expectedFlags, "reflection flags");
        boolean emission = (flags & 1) != 0;
        data.position(data.position() + probeCount * depth * (emission ? 24 : 4));
        if (mask != 0) {
            int side = polishedSide + 2;
            int pixels = Integer.bitCount(mask)*6*side*side;
            int sky = data.position();
            data.position(sky + pixels*(emission ? 5 : 1));
            int offsets = data.position();
            data.position(offsets + 4*(pixels+1));
            int previous = 0;
            check(data.getInt(offsets) == 0, "first offset");
            for (int i = 0; i < pixels; ++i) {
                int end = data.getInt(offsets + 4*(i+1));
                check(end >= previous && end - previous <= 64, "polished offsets");
                int total = data.get(sky+i) & 255;
                for (; previous < end; ++previous) {
                    int word = data.getInt();
                    check((word & 65535) < receivers && (word >>> 16) > 0, "polished reference");
                    total += word >>> 16;
                }
                check(total <= 64, "polished weight");
            }
        }
        check(!data.hasRemaining(), "trailing reflection data");
    }

    private static double probability(int half) {
        check(half <= 0x3c00, "link weight");
        int exponent = half >>> 10;
        return Math.scalb((half & 1023) + (exponent == 0 ? 0.0 : 1024.0), Math.max(1, exponent) - 25);
    }

    private static void verifyTiles(java.nio.IntBuffer g, int offset, int n, boolean fixture, boolean contact, boolean mixed) {
        float range = Float.intBitsToFloat(g.get(offset));
        boolean distant = g.get(15) == 1;
        check(range >= .001f && range <= 10000 && (distant || g.get(15) == 0), "contact header");
        boolean[][] lit = new boolean[3][3];
        boolean hit = false, far = false;
        for (int i = 0; i < n; ++i) {
            int tile = offset + 1 + 43*i;
            for (int k = 0; k < 25; ++k) hit |= g.get(tile+k) != -1;
            for (int k = 0; k < 36; ++k) {
                int value = (g.get(tile+25+k/2) >>> (16*(k%2))) & 65535;
                int group = k/12, field = k/4%3, channel = k%4;
                check(value <= 0x7bff, "nonnegative finite half");
                if (channel == 3) {
                    check(distant || value == 0, "unexpected distant light");
                    far |= value != 0;
                    if (fixture && group != field) check(value == 0, "distant channel cross-talk");
                } else {
                    if (fixture && group != channel) check(value == 0, "lighting channel cross-talk");
                    lit[group][field] |= value != 0;
                }
            }
        }
        if (contact) {
            check(hit && range == 4 && !distant, "default contact");
            for (boolean[] group : lit) {
                check(!group[0] && !group[1] && !group[2], "unexpected fixed lighting");
            }
        }
        if (fixture) {
            check(hit && range == 1, "contact depth");
            check(!distant || (far && g.get(8) != 0), "distant bounce or fine grid");
            for (int i = 0; i < lit.length; i++) {
                boolean[] group = lit[i];
                check(group[0] == !(mixed && i == 2), "unexpected direct lighting in group " + i);
                check(group[1] && group[2], "empty bounce or outgoing field");
            }
        }
        System.out.printf("DGI4 tiles, contact range %g, distant %b%n", range, distant);
    }

    private static void verifyRefinement(java.nio.IntBuffer g, int words, int n, int ids,
                                         Path original, boolean reverse) throws Exception {
        ByteBuffer data = unpack(original);
        data.position(16);
        var base = data.asIntBuffer();
        check(n == base.get(1), "changed patch budget");
        int rows = ids + n;
        int originalRows = base.get(28) + 6 + base.get(29) + n;
        int maxLabel = 0;
        for (int i = 0; i < n; ++i)
            maxLabel = Math.max(maxLabel, base.get(originalRows + 9*i + 2) / 6);

        boolean[] extra = new boolean[n];
        int count = 0;
        for (int i = 0; i < n; ++i) {
            if (g.get(rows + 9*i + 2) / 6 <= maxLabel) continue;
            extra[i] = true;
            ++count;
            if (!reverse) continue;
            // Each back owns its radiance, with the same quadrature points
            // and diffuse reflectance as the front and both normals flipped.
            boolean found = false;
            for (int j = 0; j < n && !found; ++j) {
                if (g.get(rows + 9*j + 2) / 6 > maxLabel) continue;
                found = true;
                for (int k = 0; k < 104; ++k) {
                    int sign = (k % 13 >= 3 && k % 13 < 9) ? Integer.MIN_VALUE : 0;
                    if ((g.get(words + 104*i + k) ^ sign) != g.get(words + 104*j + k)) {
                        found = false;
                        break;
                    }
                }
            }
            check(found, "unpaired back patch");
        }
        check(count > 0, "missing refinement");
        // Verify that the new sources actually participate in transport.
        for (int i = 0; i < n * 128; ++i) {
            int link = g.get(g.get(6) + i);
            if ((link >>> 16) != 0 && extra[g.get(32 + 2*(link & 65535))]) return;
        }
        check(false, "unreachable refinement");
    }

    private static void verifyTransport(java.nio.IntBuffer g, int words, int ids, Path original) throws Exception {
        ByteBuffer data = unpack(original);
        int baseWords = data.getInt(4);
        data.position(16);
        var base = data.asIntBuffer();
        int receivers = g.get(4), n = g.get(1);
        check(g.get(30) == 2 && receivers == base.get(1) && n <= receivers + receivers / 12, "transport budget");
        int rows = ids + n;
        int baseRows = base.get(28) + 6 + base.get(29) + receivers;
        check(g.get(27) == base.get(27) && g.get(18) == base.get(18), "receiver lookup");
        for (int i = 0; i < base.get(28) - base.get(16); ++i)
            check(g.get(g.get(16)+i) == base.get(base.get(16)+i), "changed binding");
        for (int i = 0; i < receivers*104; ++i)
            check(g.get(words+i) == base.get(baseWords+i), "changed receiver sample");
        int divisions = 0;
        double parentArea = 0;
        for (int i = 0; i < receivers; ++i) {
            for (int k = 0; k < 9; ++k) {
                int mask = k == 3 ? ~0x01000000 : -1;
                check((g.get(rows+9*i+k) & mask) == base.get(baseRows+9*i+k), "changed receiver stencil");
            }
            if ((g.get(rows+9*i+3) >>> 24) == 1) {
                ++divisions;
                parentArea += Float.intBitsToFloat(g.get(words+104*i+12));
            }
        }
        int firstChild = n - divisions*2;
        check(divisions > 0 && firstChild > receivers, "missing transport rows");
        double childArea = 0;
        for (int i = receivers; i < n; ++i) {
            check((g.get(rows+9*i+3) >>> 24) == 0, "source marked receiver only");
            if (i >= firstChild) {
                childArea += Float.intBitsToFloat(g.get(words+104*i+12));
                continue;
            }
            check(hasFront(g, words, i, receivers), "unpaired reverse source");
        }
        check(Math.abs(parentArea-childArea) < 1e-5*parentArea, "split area");
        boolean back = false, child = false;
        for (int i = 0; i < n*128; ++i) {
            int link = g.get(g.get(6)+i);
            if ((link >>> 16) == 0) continue;
            int id = g.get(32+2*(link & 65535));
            check((g.get(rows+9*id+3) >>> 24) == 0, "split parent still emits");
            back |= id >= receivers && id < firstChild;
            child |= id >= firstChild;
        }
        check(back && child, "unreachable added sources");
    }

    private static boolean hasFront(java.nio.IntBuffer g, int words, int back, int receivers) {
        for (int j = 0; j < receivers; ++j) {
            int k = 0;
            for (; k < 104; ++k) {
                int sign = (k % 13 >= 3 && k % 13 < 9) ? Integer.MIN_VALUE : 0;
                if ((g.get(words + 104*back + k) ^ sign) != g.get(words + 104*j + k)) break;
            }
            if (k == 104) return true;
        }
        return false;
    }

    // Verify a complete multi-surface bake, including actual nonzero transport.
    public static void main(String[] args) throws Exception {
        if (args[0].equals("--reflections")) {
            verifyReflections(Path.of(args[1]), Path.of(args[2]), args[3],
                    Integer.parseInt(args[4]), Integer.parseInt(args[5]), Integer.parseInt(args[6]));
            return;
        }
        if (args[0].equals("--fixture")) {
            // Different RGB values detect channel swaps and unwanted sRGB decoding.
            BufferedImage image = new BufferedImage(1, 1, BufferedImage.TYPE_INT_ARGB);
            image.setRGB(0, 0, 0xffff4080);
            ImageIO.write(image, "png", Path.of(args[1], "metal.png").toFile());
            image.setRGB(0, 0, 0x00ffffff);
            ImageIO.write(image, "png", Path.of(args[1], "hole.png").toFile());
            return;
        }
        ByteBuffer data = unpack(Path.of(args[0]));
        int version = data.getInt();
        boolean lighting = version == 0x34494744;
        check(lighting || version == 0x32494744, "DGI2 or DGI4 header");
        int words = data.getInt(), samples = data.getInt(), rows = data.getInt();
        var g = data.asIntBuffer();
        int n = g.get(1), groups = g.get(2);
        check(g.get(0) == 0x33305453 && n > 0 && n <= 65535, "ST03");
        check((g.get(30) == 1 && g.get(4) == n) ||
              (g.get(30) == 2 && g.get(4) > 0 && g.get(4) < n), "receiver range");
        check(samples == 104*n && words+samples == g.remaining(), "payload size");
        int links = 32 + groups*2;
        int taps = links + 144*n;
        int lookup = taps + rows*4 + groups;
        int records = lookup + g.get(18) + 2;
        int surface = records + 3*g.get(27);
        int ids = surface + 4 + g.get(29) + 2;
        check(g.get(6) == links && g.get(11) == links+128*n && g.get(10) == taps, "link offsets");
        check(g.get(16) == lookup && g.get(17) == records && g.get(lookup) == 0 &&
                g.get(records-1) == g.get(27) && g.get(28) == surface, "vertex lookup");
        // A vertex tag is the inverse of an edge length rounded up to
        // 1/32 cell. The Cornell scene contains both dense and coarse faces.
        int hints = 0;
        for (int i = records; i < surface; i += 3) {
            int tag = g.get(i+2) >>> 24;
            check(tag == 0 || (tag >= 128 && tag < 255), "adaptive edge tag");
            if (tag != 0) ++hints;
        }
        if (args.length == 2 && args[1].equals("--adaptive")) {
            check(hints > 0 && hints < g.get(27), "expected dense and coarse receivers");
        }
        int end = ids + n*10;
        check(end == (lighting ? g.get(31) : words) && g.get(ids-1) == n, "surface lookup");
        boolean mixed = args.length == 2 && args[1].equals("--mixed");
        boolean fixture = mixed || (args.length == 2 && args[1].equals("--groups"));
        boolean contact = args.length == 2 && args[1].equals("--contact");
        if (lighting) {
            check(words == end+1+43*n, "DGI4 tile offsets");
            verifyTiles(g, end, n, fixture, contact, mixed);
        } else {
            check(!fixture && !contact && g.get(31) == 0 && g.get(15) == 0, "unexpected lighting flags");
        }
        boolean[] seen = new boolean[n];
        // Older packages can have repeated links. Check newly compressed rows on request.
        int[] lastRow = args.length == 2 && args[1].equals("--distinct") ? new int[n] : null;
        double sum = 0;
        for (int i = 0; i < n; ++i) {
            int id = g.get(ids+i);
            check(id >= 0 && id < n && !seen[id], "surface permutation");
            seen[id] = true;
            double mass = 0;
            for (int k = 0; k < 128; ++k) {
                int word = g.get(links+i*128+k), group = word & 65535;
                check(group < groups, "group id");
                if ((word >>> 16) != 0) {
                    int start = g.get(32+group*2);
                    check(start >= 0 && start < n && g.get(33+group*2) == start+1, "source span");
                    if (lastRow != null) {
                        check(lastRow[start] != i + 1, "duplicate source in transfer row");
                        lastRow[start] = i + 1;
                    }
                    mass += probability(word >>> 16);
                }
            }
            check(mass <= 1.001, "hemisphere energy");
            sum += mass;
        }
        check(sum > 0, "all-black transport");
        for (int i = 0; i < samples; i++) {
            float value = Float.intBitsToFloat(g.get(words+i));
            check(Float.isFinite(value) && (i%13 != 12 || value > 0), "sample or area");
        }
        if (args.length == 3 && args[1].equals("--transport")) {
            verifyTransport(g, words, ids, Path.of(args[2]));
        }
        if (args.length == 3 && (args[1].equals("--reverse") || args[1].equals("--refined"))) {
            verifyRefinement(g, words, n, ids, Path.of(args[2]), args[1].equals("--reverse"));
        }
        if (args.length == 2 && args[1].equals("--materials")) {
            int redSamples = 0;
            for (int i = words + 9; i < words + samples; i += 13) {
                double red = Float.intBitsToFloat(g.get(i)) * Math.PI;
                double green = Float.intBitsToFloat(g.get(i + 1)) * Math.PI;
                check(green <= red, "transparent green wall contributed a sample");
                if (red > 2 * green) {
                    check(Math.abs(red - 0.63 * (1 - 0.5 * 128 / 255)) < 1e-6,
                            "red wall diffuse reflectance");
                    redSamples++;
                }
            }
            check(redSamples > 0, "missing metallic red wall");
        }
        System.out.printf("%d patches, %d groups, 128 links, mean transfer %.8f%n", n, groups, sum/n);
    }
}

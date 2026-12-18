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

import java.awt.Color;
import java.awt.Font;
import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import javax.imageio.ImageIO;

import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeBakeRequest;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeBakeSettings;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeData;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeValidity;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeVolumeData;
import com.defold.lightbaker.proto.LightbakerDDF.SunShadowMap;
import com.defold.lightbaker.proto.LightbakerDDF.SunShadowRequest;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeBrick;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeBrickRef;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeCoefficientFormat;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeEditorSettings;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeOutsideVolumeMode;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbePreviewDirection;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeRuntimeSettings;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolume;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.google.protobuf.ByteString;

/** Builds brick requests and compiles the returned probe data and metadata. */
public final class ProbeVolumeAssembler {
    private static final float PREVIEW_EXPOSURE = 0.35f;

    public static final class BrickOutput {
        private final ProbeBrick brick;

        private BrickOutput(ProbeBrick brick) {
            this.brick = brick;
        }

        public ProbeBrick getBrick() {
            return brick;
        }
    }

    public static final class Result {
        private final ProbeVolume volume;
        private final List<BrickOutput> bricks;
        private final byte[] preview;
        private final ByteString sunDepth;
        private final byte[] diagnostics;

        private Result(
                ProbeVolume volume,
                List<BrickOutput> bricks,
                byte[] preview,
                ByteString sunDepth,
                String diagnostics) {
            this.volume = volume;
            this.bricks = Collections.unmodifiableList(new ArrayList<>(bricks));
            this.preview = preview;
            this.sunDepth = sunDepth;
            this.diagnostics = (diagnostics + "\n").getBytes(StandardCharsets.UTF_8);
        }

        public ProbeVolume getVolume() {
            return volume;
        }

        public List<BrickOutput> getBricks() {
            return bricks;
        }

        public byte[] getPreview() {
            return preview;
        }

        ByteString getSunDepth() {
            return sunDepth;
        }

        public byte[] getDiagnostics() {
            return diagnostics;
        }
    }

    private static final class BrickDiagnostic {
        int index;
        int startZ;
        int gridZ;
        int requestStartZ;
        int requestGridZ;
        long tracedRays;
        int valid;
        int relocated;
        int repaired;
        int unusable;
        int highVariance;
        long elapsedMillis;
        int serializedBytes;
        String cacheStatus;
        String cacheKey;
        byte[] preview;
        final List<ProbeDiagnosticEntry> probes = new ArrayList<>();
    }

    private static final class ProbeDiagnosticEntry {
        int index;
        int x;
        int y;
        int z;
        ProbeData probe;
    }

    private ProbeVolumeAssembler() {
    }

    public static Result bake(
            Project project,
            IResource owner,
            ProbeVolumeDesc descriptor,
            ProbeVolumeUtil.ResolvedGrid grid,
            BakeScene scene) throws IOException, CompileExceptionError {
        int shOrder = descriptor.getSettings().getShOrder();
        ProbeCoefficientFormat coefficientFormat = coefficientFormat(shOrder);
        List<BrickOutput> brickOutputs = new ArrayList<>();
        List<BrickDiagnostic> diagnostics = new ArrayList<>();
        ProbeVolume.Builder runtime = ProbeVolume.newBuilder()
                .setFormatVersion(ProbeVolumeUtil.RUNTIME_FORMAT_VERSION)
                .setSourceCollection(descriptor.getCollection())
                .addAllBoundsMin(floats(grid.boundsMin))
                .addAllBoundsMax(floats(grid.boundsMax))
                .setGridX(grid.gridX)
                .setGridY(grid.gridY)
                .setGridZ(grid.gridZ)
                .addAllSpacing(floats(grid.spacing))
                .addAllVolumeTransform(floats(identity()))
                .setBrickDepth(ProbeVolumeUtil.BRICK_DEPTH)
                .setCoefficientFormat(coefficientFormat)
                .setShOrder(shOrder);

        ProbeRuntimeSettings authorRuntime = descriptor.getRuntime();
        if (authorRuntime.getFallbackIrradianceCount() == 3) {
            runtime.addAllFallbackIrradiance(authorRuntime.getFallbackIrradianceList());
        } else {
            runtime.addFallbackIrradiance(0.0f)
                    .addFallbackIrradiance(0.0f)
                    .addFallbackIrradiance(0.0f);
        }
        runtime.setIntensity(authorRuntime.getIntensity())
                .setOutsideVolumeMode(authorRuntime.getOutsideVolumeMode());

        int sunSize = descriptor.getSunShadowResolution();
        ByteString sunDepth = ByteString.EMPTY;
        for (int brickIndex = 0; brickIndex < grid.brickCount(); brickIndex++) {
            int outputStartZ = grid.brickStartZ(brickIndex);
            int outputGridZ = grid.brickGridZ(brickIndex);
            int requestStartZ = grid.gridZ == 1 ? 0 : Math.max(0, outputStartZ - 1);
            int requestEndZ = grid.gridZ == 1
                    ? 1
                    : Math.min(grid.gridZ, outputStartZ + outputGridZ + 1);
            int requestGridZ = requestEndZ - requestStartZ;
            ProbeBakeRequest.Builder request = ProbeBakeRequest.newBuilder()
                    .setFormatVersion(1)
                    .setScene(scene)
                    .setSettings(brickSettings(
                            descriptor.getSettings(), grid, requestStartZ, requestGridZ));
            if (brickIndex == 0 && sunSize > 0) {
                request.setSunShadow(SunShadowRequest.newBuilder()
                        .setResolution(sunSize)
                        .addAllBoundsMin(descriptor.getSettings().getBoundsMinList())
                        .addAllBoundsMax(descriptor.getSettings().getBoundsMaxList()));
            }
            HostProbeBaker.Result baked = HostProbeBaker.bake(project, owner, request.build());
            ProbeVolumeData host = baked.getVolume();
            validateHostBrick(owner, host, grid.gridX, grid.gridY, requestGridZ, shOrder);
            if (request.hasSunShadow()) {
                SunShadowMap sun = host.getSunShadow();
                if (sun.getProjectionCount() != 12 || sun.getRadianceCount() != 3
                        || sun.getDepth().size() != sunSize * sunSize * 2
                        || sun.getProjectionList().stream().anyMatch(v -> !Float.isFinite(v))
                        || sun.getRadianceList().stream().anyMatch(v -> !Float.isFinite(v) || v < 0)) {
                    throw new CompileExceptionError(owner, 0,
                            "Missing or invalid sun shadow map. Update the native Lightbaker tool and rebake.");
                }
                String path = owner.getPath().startsWith("/") ? owner.getPath() : "/" + owner.getPath();
                runtime.setSunShadowTexture(ResourceUtil.replaceExt(
                                path, ".probevolume", ProbeVolumeUtil.SUN_TEXTURE_SUFFIX))
                        .setSunShadowResolution(sunSize)
                        .addAllSunProjection(sun.getProjectionList())
                        .addAllSunRadiance(sun.getRadianceList());
                sunDepth = sun.getDepth();
            }

            int cropStart = outputStartZ - requestStartZ;
            ProbeBrick.Builder payload = ProbeBrick.newBuilder()
                    .setFormatVersion(ProbeVolumeUtil.BRICK_FORMAT_VERSION)
                    .setBrickIndex(brickIndex)
                    .setStartZ(outputStartZ)
                    .setGridX(grid.gridX)
                    .setGridY(grid.gridY)
                    .setGridZ(outputGridZ)
                    .setShOrder(shOrder)
                    .setCoefficientFormat(coefficientFormat);
            BrickDiagnostic diagnostic = new BrickDiagnostic();
            diagnostic.index = brickIndex;
            diagnostic.startZ = outputStartZ;
            diagnostic.gridZ = outputGridZ;
            diagnostic.requestStartZ = requestStartZ;
            diagnostic.requestGridZ = requestGridZ;
            diagnostic.tracedRays = host.getTracedRays();
            diagnostic.cacheStatus = baked.getCacheStatus();
            diagnostic.cacheKey = baked.getCacheKey();
            diagnostic.elapsedMillis = baked.getElapsedMillis();
            diagnostic.preview = baked.getPreview();
            int faceSize = descriptor.getSettings().getVisibilityResolution();
            ByteString.Output depths = ByteString.newOutput();
            int layerSize = grid.gridX * grid.gridY;
            for (int localZ = 0; localZ < outputGridZ; localZ++) {
                int sourceBase = (cropStart + localZ) * layerSize;
                for (int index = 0; index < layerSize; index++) {
                    ProbeData probe = host.getProbes(sourceBase + index);
                    if (probe.getVisibilityDepth().size() != 12 * faceSize * faceSize) {
                        throw new CompileExceptionError(owner, 0, "Host baker returned mismatched probe visibility data");
                    }
                    probe.getVisibilityDepth().writeTo(depths);
                    payload.addAllShCoefficients(probe.getShCoefficientsList());
                    payload.addAllRelocationOffsets(probe.getRelocationOffsetList());
                    payload.addValidity(probe.getValidity().getNumber());
                    payload.addInitialValidity(probe.getInitialValidity().getNumber());
                    payload.addSampleVariance(probe.getSampleVariance());
                    ProbeDiagnosticEntry entry = new ProbeDiagnosticEntry();
                    entry.index = ((outputStartZ + localZ) * grid.gridY
                            + index / grid.gridX) * grid.gridX + index % grid.gridX;
                    entry.x = index % grid.gridX;
                    entry.y = index / grid.gridX;
                    entry.z = outputStartZ + localZ;
                    entry.probe = probe;
                    diagnostic.probes.add(entry);
                    if (probe.getSampleVariance()
                            > descriptor.getSettings().getVarianceWarningThreshold()) {
                        diagnostic.highVariance++;
                    }
                    switch (probe.getValidity()) {
                        case PROBE_VALIDITY_VALID: diagnostic.valid++; break;
                        case PROBE_VALIDITY_RELOCATED: diagnostic.relocated++; break;
                        case PROBE_VALIDITY_REPAIRED: diagnostic.repaired++; break;
                        default: diagnostic.unusable++; break;
                    }
                }
            }
            if (faceSize != 0) {
                payload.setVisibilityResolution(faceSize).setVisibilityDepth(depths.toByteString());
            }
            ProbeBrick brick = payload.build();
            diagnostic.serializedBytes = brick.getSerializedSize();
            brickOutputs.add(new BrickOutput(brick));
            diagnostics.add(diagnostic);
            runtime.addBricks(ProbeBrickRef.newBuilder()
                    .setResourcePath(brickResourcePath(owner, brickIndex))
                    .setBrickIndex(brickIndex)
                    .setStartZ(outputStartZ)
                    .setGridZ(outputGridZ));
        }
        byte[] preview = combinedPreview(owner, descriptor, grid, diagnostics);
        return new Result(runtime.build(), brickOutputs, preview, sunDepth,
                diagnosticsJson(descriptor, grid, diagnostics));
    }

    private static ProbeBakeSettings brickSettings(
            ProbeBakeSettings source,
            ProbeVolumeUtil.ResolvedGrid grid,
            int startZ,
            int countZ) {
        ProbeBakeSettings.Builder settings = source.toBuilder()
                .clearBoundsMin()
                .clearBoundsMax()
                .setGridX(grid.gridX)
                .setGridY(grid.gridY)
                .setGridZ(countZ)
                .setCellSpacing(0.0f)
                .setBoundaryMargin(0.0f);
        settings.addBoundsMin(grid.boundsMin[0]);
        settings.addBoundsMin(grid.boundsMin[1]);
        settings.addBoundsMin(axisRequestMinimum(grid, startZ, countZ));
        settings.addBoundsMax(grid.boundsMax[0]);
        settings.addBoundsMax(grid.boundsMax[1]);
        settings.addBoundsMax(axisRequestMaximum(grid, startZ, countZ));
        return settings.build();
    }

    private static float axisRequestMinimum(
            ProbeVolumeUtil.ResolvedGrid grid, int startZ, int countZ) {
        if (grid.gridZ == 1) {
            return grid.boundsMin[2];
        }
        return grid.boundsMin[2] + grid.spacing[2] * startZ;
    }

    private static float axisRequestMaximum(
            ProbeVolumeUtil.ResolvedGrid grid, int startZ, int countZ) {
        if (grid.gridZ == 1) {
            return grid.boundsMax[2];
        }
        return grid.boundsMin[2] + grid.spacing[2] * (startZ + countZ - 1);
    }

    private static void validateHostBrick(
            IResource owner,
            ProbeVolumeData host,
            int gridX,
            int gridY,
            int gridZ,
            int shOrder) throws CompileExceptionError {
        int expected = gridX * gridY * gridZ;
        if (host.getGridX() != gridX || host.getGridY() != gridY
                || host.getGridZ() != gridZ || host.getProbesCount() != expected) {
            throw new CompileExceptionError(owner, 0,
                    "Host probe brick topology does not match the requested grid");
        }
        for (ProbeData probe : host.getProbesList()) {
            if (probe.getShCoefficientsCount() != coefficientCount(shOrder)
                    || probe.getRelocationOffsetCount() != 3) {
                throw new CompileExceptionError(owner, 0,
                        "Host probe brick contains malformed SH or relocation data");
            }
        }
        if (host.getShOrder() != shOrder) {
            throw new CompileExceptionError(owner, 0,
                    "Host probe brick SH order does not match the descriptor");
        }
    }

    private static String brickResourcePath(IResource owner, int brickIndex) {
        String path = owner.getPath().startsWith("/") ? owner.getPath() : "/" + owner.getPath();
        return ResourceUtil.replaceExt(
                path, ".probevolume", ProbeVolumeUtil.brickSuffix(brickIndex));
    }

    private static String diagnosticsJson(
            ProbeVolumeDesc descriptor,
            ProbeVolumeUtil.ResolvedGrid grid,
            List<BrickDiagnostic> bricks) {
        long rays = 0;
        long elapsedMillis = 0;
        long payloadBytes = 0;
        int valid = 0;
        int relocated = 0;
        int repaired = 0;
        int unusable = 0;
        int highVariance = 0;
        int cacheHits = 0;
        int cacheMisses = 0;
        float maxRelocation = 0.0f;
        float relocationSum = 0.0f;
        int relocatedCount = 0;
        List<ProbeDiagnosticEntry> probes = new ArrayList<>();
        for (BrickDiagnostic brick : bricks) {
            rays += brick.tracedRays;
            elapsedMillis += brick.elapsedMillis;
            payloadBytes += brick.serializedBytes;
            valid += brick.valid;
            relocated += brick.relocated;
            repaired += brick.repaired;
            unusable += brick.unusable;
            highVariance += brick.highVariance;
            if ("hit".equals(brick.cacheStatus)) {
                cacheHits++;
            } else {
                cacheMisses++;
            }
            probes.addAll(brick.probes);
            for (ProbeDiagnosticEntry entry : brick.probes) {
                float distance = relocationDistance(entry.probe);
                maxRelocation = Math.max(maxRelocation, distance);
                if (distance > 0.0f) {
                    relocationSum += distance;
                    relocatedCount++;
                }
            }
        }
        int total = grid.probeCount();
        double invalidPercent = total == 0 ? 0.0 : unusable * 100.0 / total;
        int sunSize = descriptor.getSunShadowResolution();
        long runtimeBytes = payloadBytes + 128L + bricks.size() * 64L + 4L * sunSize * sunSize;
        float[] receiverPosition = receiverPreviewPosition(descriptor, grid);
        float[] receiverIrradiance = sampleReceiver(descriptor, grid, probes, receiverPosition);
        StringBuilder json = new StringBuilder();
        json.append("{\n  \"status\": \"ok\",\n")
                .append("  \"format_version\": 1,\n")
                .append("  \"sh_order\": ").append(descriptor.getSettings().getShOrder())
                .append(",\n")
                .append("  \"source_collection\": \"")
                .append(escape(descriptor.getCollection())).append("\",\n")
                .append("  \"grid\": [").append(grid.gridX).append(',')
                .append(grid.gridY).append(',').append(grid.gridZ).append("],\n")
                .append("  \"bounds_min\": ").append(vectorJson(grid.boundsMin)).append(",\n")
                .append("  \"bounds_max\": ").append(vectorJson(grid.boundsMax)).append(",\n")
                .append("  \"brick_depth\": ").append(ProbeVolumeUtil.BRICK_DEPTH)
                .append(",\n  \"brick_count\": ").append(bricks.size()).append(",\n")
                .append("  \"probe_count\": ").append(total).append(",\n")
                .append("  \"traced_rays\": ").append(rays).append(",\n")
                .append("  \"bake_time_ms\": ").append(elapsedMillis).append(",\n")
                .append("  \"sun_shadow_resolution\": ").append(sunSize).append(",\n")
                .append("  \"runtime_memory_bytes\": ").append(runtimeBytes).append(",\n")
                .append("  \"invalid_percentage\": ").append(format(invalidPercent)).append(",\n")
                .append("  \"counts\": {\"valid\": ").append(valid)
                .append(", \"relocated\": ").append(relocated)
                .append(", \"repaired\": ").append(repaired)
                .append(", \"unusable\": ").append(unusable)
                .append(", \"high_variance\": ").append(highVariance).append("},\n")
                .append("  \"relocation\": {\"maximum\": ").append(format(maxRelocation))
                .append(", \"mean_nonzero\": ")
                .append(format(relocatedCount == 0 ? 0.0 : relocationSum / relocatedCount))
                .append("},\n")
                .append("  \"cache\": {\"hits\": ").append(cacheHits)
                .append(", \"misses\": ").append(cacheMisses).append("},\n")
                .append("  \"preview\": {\"direction\": \"")
                .append(previewDirectionName(descriptor.getEditor().getPreviewDirection()))
                .append("\", \"panels\": [\"irradiance\",\"validity\",\"relocation_distance\",\"sample_variance\"]},\n")
                .append("  \"receiver_preview\": {\"position\": ")
                .append(vectorJson(receiverPosition)).append(", \"irradiance\": ")
                .append(vectorJson(receiverIrradiance)).append("},\n")
                .append("  \"bricks\": [\n");
        for (int index = 0; index < bricks.size(); index++) {
            BrickDiagnostic brick = bricks.get(index);
            json.append("    {\"index\": ").append(brick.index)
                    .append(", \"start_z\": ").append(brick.startZ)
                    .append(", \"grid_z\": ").append(brick.gridZ)
                    .append(", \"request_start_z\": ").append(brick.requestStartZ)
                    .append(", \"request_grid_z\": ").append(brick.requestGridZ)
                    .append(", \"cache\": \"").append(escape(brick.cacheStatus))
                    .append("\", \"cache_key\": \"").append(escape(brick.cacheKey))
                    .append("\", \"traced_rays\": ").append(brick.tracedRays)
                    .append(", \"bake_time_ms\": ").append(brick.elapsedMillis)
                    .append(", \"payload_bytes\": ").append(brick.serializedBytes)
                    .append('}').append(index + 1 == bricks.size() ? "\n" : ",\n");
        }
        json.append("  ],\n  \"probes\": [\n");
        for (int index = 0; index < probes.size(); index++) {
            ProbeDiagnosticEntry entry = probes.get(index);
            ProbeData probe = entry.probe;
            float[] preview = scaleIrradiance(
                    evaluatePreview(descriptor.getEditor(), probe.getShCoefficientsList(),
                            descriptor.getSettings().getShOrder()),
                    descriptor.getRuntime().getIntensity());
            json.append("    {\"index\": ").append(entry.index)
                    .append(", \"grid_position\": ")
                    .append(vectorJson(gridPosition(grid, entry.x, entry.y, entry.z)))
                    .append(", \"relocation_offset\": ")
                    .append(vectorJson(probe.getRelocationOffsetList()))
                    .append(", \"relocation_distance\": ")
                    .append(format(relocationDistance(probe)))
                    .append(", \"validity\": \"").append(validityName(probe.getValidity()))
                    .append("\", \"initial_validity\": \"")
                    .append(validityName(probe.getInitialValidity()))
                    .append("\", \"sample_variance\": ")
                    .append(format(probe.getSampleVariance()))
                    .append(", \"high_variance\": ")
                    .append(probe.getSampleVariance()
                            > descriptor.getSettings().getVarianceWarningThreshold())
                    .append(", \"preview_irradiance\": ").append(vectorJson(preview))
                    .append('}').append(index + 1 == probes.size() ? "\n" : ",\n");
        }
        return json.append("  ]\n}").toString();
    }

    private static byte[] combinedPreview(
            IResource owner,
            ProbeVolumeDesc descriptor,
            ProbeVolumeUtil.ResolvedGrid grid,
            List<BrickDiagnostic> bricks) throws CompileExceptionError {
        try {
            BufferedImage first = ImageIO.read(new ByteArrayInputStream(bricks.get(0).preview));
            if (first == null || first.getHeight() % (grid.gridY * 4) != 0) {
                throw new IOException("host preview has an invalid layout");
            }
            int scale = first.getHeight() / (grid.gridY * 4);
            int width = grid.gridX * grid.gridZ * scale;
            int height = grid.gridY * scale * 4;
            BufferedImage output = new BufferedImage(width, height, BufferedImage.TYPE_INT_ARGB);
            for (BrickDiagnostic brick : bricks) {
                BufferedImage source = ImageIO.read(new ByteArrayInputStream(brick.preview));
                if (source == null || source.getHeight() != height
                        || source.getWidth() != grid.gridX * brick.requestGridZ * scale) {
                    throw new IOException("host brick preview topology does not match its request");
                }
                int cropX = (brick.startZ - brick.requestStartZ) * grid.gridX * scale;
                int copyWidth = brick.gridZ * grid.gridX * scale;
                int destinationX = brick.startZ * grid.gridX * scale;
                for (int y = 0; y < height; y++) {
                    for (int x = 0; x < copyWidth; x++) {
                        output.setRGB(destinationX + x, y, source.getRGB(cropX + x, y));
                    }
                }
                // Re-evaluate the first panel from the retained SH coefficients
                // so the author can choose ambient, axes, or a custom normal
                // without invalidating any host brick cache entry.
                for (ProbeDiagnosticEntry entry : brick.probes) {
                    int argb = previewArgb(scaleIrradiance(
                            evaluatePreview(
                                    descriptor.getEditor(),
                                    entry.probe.getShCoefficientsList(),
                                    descriptor.getSettings().getShOrder()),
                            descriptor.getRuntime().getIntensity()));
                    int tileX = (entry.z * grid.gridX + entry.x) * scale;
                    int tileY = (grid.gridY - 1 - entry.y) * scale;
                    for (int py = 0; py < scale; py++) {
                        for (int px = 0; px < scale; px++) {
                            output.setRGB(tileX + px, tileY + py, argb);
                        }
                    }
                }
            }
            BufferedImage annotated = annotatePreview(output, descriptor);
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            if (!ImageIO.write(annotated, "png", bytes)) {
                throw new IOException("PNG writer is unavailable");
            }
            return bytes.toByteArray();
        } catch (IOException exception) {
            throw new CompileExceptionError(owner, 0,
                    "Unable to assemble probe preview: " + exception.getMessage(), exception);
        }
    }

    private static BufferedImage annotatePreview(
            BufferedImage source,
            ProbeVolumeDesc descriptor) {
        String direction = previewDirectionName(
                descriptor.getEditor().getPreviewDirection()).replace('_', ' ');
        String[] labels = {
            "Irradiance - " + direction + ", exposure 0.35 (Z slices left -> right)",
            "Validity - green valid, cyan relocated, blue repaired, red unusable",
            "Relocation distance - brighter means farther from the nominal grid",
            "Sample variance - warmer means noisier"
        };
        int margin = 14;
        int headerHeight = 26;
        int panelGap = 10;
        int panelHeight = source.getHeight() / labels.length;
        int width = Math.max(source.getWidth() + margin * 2, 680);
        int height = margin * 2
                + labels.length * (headerHeight + panelHeight)
                + (labels.length - 1) * panelGap;
        int panelX = (width - source.getWidth()) / 2;
        BufferedImage annotated = new BufferedImage(width, height, BufferedImage.TYPE_INT_ARGB);
        Graphics2D graphics = annotated.createGraphics();
        try {
            graphics.setColor(new Color(31, 35, 42));
            graphics.fillRect(0, 0, width, height);
            graphics.setRenderingHint(
                    RenderingHints.KEY_TEXT_ANTIALIASING,
                    RenderingHints.VALUE_TEXT_ANTIALIAS_ON);
            graphics.setFont(new Font(Font.SANS_SERIF, Font.BOLD, 13));
            int y = margin;
            for (int panel = 0; panel < labels.length; panel++) {
                graphics.setColor(new Color(225, 230, 238));
                graphics.drawString(labels[panel], margin, y + 18);
                int imageY = y + headerHeight;
                graphics.drawImage(
                        source,
                        panelX, imageY,
                        panelX + source.getWidth(), imageY + panelHeight,
                        0, panel * panelHeight,
                        source.getWidth(), (panel + 1) * panelHeight,
                        null);
                graphics.setColor(new Color(105, 115, 130));
                graphics.drawRect(
                        panelX - 1, imageY - 1,
                        source.getWidth() + 1, panelHeight + 1);
                y = imageY + panelHeight + panelGap;
            }
        } finally {
            graphics.dispose();
        }
        return annotated;
    }

    private static int previewArgb(float[] value) {
        int r = previewChannel(value[0]);
        int g = previewChannel(value[1]);
        int b = previewChannel(value[2]);
        return 0xff000000 | r << 16 | g << 8 | b;
    }

    private static int previewChannel(float value) {
        float exposed = Math.max(0.0f, value * PREVIEW_EXPOSURE);
        float numerator = exposed * (2.51f * exposed + 0.03f);
        float denominator = exposed * (2.43f * exposed + 0.59f) + 0.14f;
        float mapped = Math.max(0.0f, Math.min(1.0f, numerator / denominator));
        float srgb = (float) Math.pow(mapped, 1.0 / 2.2);
        return Math.max(0, Math.min(255, Math.round(srgb * 255.0f)));
    }

    private static float[] evaluatePreview(
            ProbeEditorSettings editor, List<Float> coefficients, int shOrder) {
        float[] normal = previewNormal(editor);
        float y00 = 0.28209479177387814f;
        float y1 = 0.48860251190291992f;
        float[] basis = new float[coefficientCountPerChannel(shOrder)];
        basis[0] = y00;
        if (editor.getPreviewDirection()
                != ProbePreviewDirection.PROBE_PREVIEW_DIRECTION_AMBIENT) {
            basis[1] = y1 * normal[0];
            basis[2] = y1 * normal[1];
            basis[3] = y1 * normal[2];
            if (shOrder == 2) {
                float x = normal[0];
                float y = normal[1];
                float z = normal[2];
                basis[4] = 1.0925484305920792f * x * y;
                basis[5] = 1.0925484305920792f * y * z;
                basis[6] = 0.31539156525252005f * (3.0f * z * z - 1.0f);
                basis[7] = 1.0925484305920792f * x * z;
                basis[8] = 0.5462742152960396f * (x * x - y * y);
            }
        }
        float[] result = new float[3];
        int channelWidth = basis.length;
        for (int channel = 0; channel < 3; channel++) {
            for (int coefficient = 0; coefficient < channelWidth; coefficient++) {
                result[channel] += coefficients.get(channel * channelWidth + coefficient)
                        * basis[coefficient];
            }
            result[channel] = Math.max(0.0f, result[channel]);
        }
        return result;
    }

    private static float[] previewNormal(ProbeEditorSettings editor) {
        switch (editor.getPreviewDirection()) {
            case PROBE_PREVIEW_DIRECTION_POSITIVE_X: return new float[] {1, 0, 0};
            case PROBE_PREVIEW_DIRECTION_POSITIVE_Y: return new float[] {0, 1, 0};
            case PROBE_PREVIEW_DIRECTION_POSITIVE_Z: return new float[] {0, 0, 1};
            case PROBE_PREVIEW_DIRECTION_NEGATIVE_X: return new float[] {-1, 0, 0};
            case PROBE_PREVIEW_DIRECTION_NEGATIVE_Y: return new float[] {0, -1, 0};
            case PROBE_PREVIEW_DIRECTION_NEGATIVE_Z: return new float[] {0, 0, -1};
            case PROBE_PREVIEW_DIRECTION_CUSTOM:
                if (editor.getPreviewNormalCount() == 3) {
                    float x = editor.getPreviewNormal(0);
                    float y = editor.getPreviewNormal(1);
                    float z = editor.getPreviewNormal(2);
                    float length = (float) Math.sqrt(x * x + y * y + z * z);
                    if (length > 1.0e-6f) {
                        return new float[] {x / length, y / length, z / length};
                    }
                }
                return new float[] {0, 1, 0};
            default: return new float[] {0, 1, 0};
        }
    }

    private static float[] receiverPreviewPosition(
            ProbeVolumeDesc descriptor, ProbeVolumeUtil.ResolvedGrid grid) {
        if (descriptor.getEditor().getReceiverPreviewPositionCount() == 3) {
            return new float[] {
                descriptor.getEditor().getReceiverPreviewPosition(0),
                descriptor.getEditor().getReceiverPreviewPosition(1),
                descriptor.getEditor().getReceiverPreviewPosition(2)};
        }
        return new float[] {
            (grid.boundsMin[0] + grid.boundsMax[0]) * 0.5f,
            (grid.boundsMin[1] + grid.boundsMax[1]) * 0.5f,
            (grid.boundsMin[2] + grid.boundsMax[2]) * 0.5f};
    }

    private static float[] sampleReceiver(
            ProbeVolumeDesc descriptor,
            ProbeVolumeUtil.ResolvedGrid grid,
            List<ProbeDiagnosticEntry> probes,
            float[] position) {
        boolean outside = false;
        for (int i = 0; i < 3; i++) {
            outside |= position[i] < grid.boundsMin[i] || position[i] > grid.boundsMax[i];
        }
        if (outside && descriptor.getRuntime().getOutsideVolumeMode()
                == ProbeOutsideVolumeMode.PROBE_OUTSIDE_VOLUME_MODE_FALLBACK) {
            return receiverFallback(descriptor);
        }
        int shOrder = descriptor.getSettings().getShOrder();
        int coefficientCount = coefficientCount(shOrder);
        float[] coefficients = new float[coefficientCount];
        float totalWeight = 0.0f;
        float[] axis = new float[3];
        int[] cell = new int[3];
        for (int i = 0; i < 3; i++) {
            int count = i == 0 ? grid.gridX : (i == 1 ? grid.gridY : grid.gridZ);
            float min = grid.boundsMin[i];
            float spacing = grid.spacing[i];
            float coordinate = count <= 1 || spacing == 0.0f ? 0.0f
                    : Math.max(0.0f, Math.min(count - 1.0f, (position[i] - min) / spacing));
            cell[i] = Math.min(Math.max(0, (int) Math.floor(coordinate)), Math.max(0, count - 2));
            axis[i] = count <= 1 ? 0.0f : coordinate - cell[i];
        }
        for (int dz = 0; dz <= (grid.gridZ > 1 ? 1 : 0); dz++) {
            for (int dy = 0; dy <= (grid.gridY > 1 ? 1 : 0); dy++) {
                for (int dx = 0; dx <= (grid.gridX > 1 ? 1 : 0); dx++) {
                    int x = cell[0] + dx;
                    int y = cell[1] + dy;
                    int z = cell[2] + dz;
                    int index = (z * grid.gridY + y) * grid.gridX + x;
                    ProbeData probe = probes.get(index).probe;
                    if (!usable(probe.getValidity())) {
                        continue;
                    }
                    float weight = (dx == 0 ? 1.0f - axis[0] : axis[0])
                            * (dy == 0 ? 1.0f - axis[1] : axis[1])
                            * (dz == 0 ? 1.0f - axis[2] : axis[2]);
                    for (int c = 0; c < coefficientCount; c++) {
                        coefficients[c] += probe.getShCoefficients(c) * weight;
                    }
                    totalWeight += weight;
                }
            }
        }
        if (!(totalWeight > 0.0f)) {
            return receiverFallback(descriptor);
        }
        List<Float> normalized = new ArrayList<>(coefficientCount);
        for (float coefficient : coefficients) {
            normalized.add(coefficient / totalWeight);
        }
        return scaleIrradiance(
                evaluatePreview(descriptor.getEditor(), normalized, shOrder),
                descriptor.getRuntime().getIntensity());
    }

    private static float[] receiverFallback(ProbeVolumeDesc descriptor) {
        float[] fallback = new float[3];
        if (descriptor.getRuntime().getFallbackIrradianceCount() == 3) {
            fallback[0] = descriptor.getRuntime().getFallbackIrradiance(0);
            fallback[1] = descriptor.getRuntime().getFallbackIrradiance(1);
            fallback[2] = descriptor.getRuntime().getFallbackIrradiance(2);
        }
        return scaleIrradiance(fallback, descriptor.getRuntime().getIntensity());
    }

    private static float[] scaleIrradiance(float[] value, float intensity) {
        return new float[] {
            value[0] * intensity,
            value[1] * intensity,
            value[2] * intensity};
    }

    private static boolean usable(ProbeValidity validity) {
        return validity == ProbeValidity.PROBE_VALIDITY_VALID
                || validity == ProbeValidity.PROBE_VALIDITY_RELOCATED
                || validity == ProbeValidity.PROBE_VALIDITY_REPAIRED;
    }

    private static int coefficientCountPerChannel(int shOrder) {
        return (shOrder + 1) * (shOrder + 1);
    }

    private static int coefficientCount(int shOrder) {
        return coefficientCountPerChannel(shOrder) * 3;
    }

    private static ProbeCoefficientFormat coefficientFormat(int shOrder) {
        return shOrder == 2
                ? ProbeCoefficientFormat.PROBE_COEFFICIENT_FORMAT_FLOAT32_L2
                : ProbeCoefficientFormat.PROBE_COEFFICIENT_FORMAT_FLOAT32_L1;
    }

    private static float[] gridPosition(
            ProbeVolumeUtil.ResolvedGrid grid, int x, int y, int z) {
        return new float[] {
            grid.boundsMin[0] + grid.spacing[0] * x,
            grid.boundsMin[1] + grid.spacing[1] * y,
            grid.boundsMin[2] + grid.spacing[2] * z};
    }

    private static float relocationDistance(ProbeData probe) {
        float x = probe.getRelocationOffset(0);
        float y = probe.getRelocationOffset(1);
        float z = probe.getRelocationOffset(2);
        return (float) Math.sqrt(x * x + y * y + z * z);
    }

    private static String validityName(ProbeValidity validity) {
        return validity.name().replace("PROBE_VALIDITY_", "").toLowerCase(java.util.Locale.ROOT);
    }

    private static String previewDirectionName(ProbePreviewDirection direction) {
        return direction.name().replace("PROBE_PREVIEW_DIRECTION_", "")
                .toLowerCase(java.util.Locale.ROOT);
    }

    private static String vectorJson(float[] values) {
        return "[" + format(values[0]) + ',' + format(values[1]) + ','
                + format(values[2]) + "]";
    }

    private static String vectorJson(List<Float> values) {
        return vectorJson(new float[] {values.get(0), values.get(1), values.get(2)});
    }

    private static String format(double value) {
        return String.format(java.util.Locale.ROOT, "%.9g", value);
    }

    private static String escape(String value) {
        return value.replace("\\", "\\\\").replace("\"", "\\\"");
    }

    private static List<Float> floats(float[] values) {
        List<Float> result = new ArrayList<>(values.length);
        for (float value : values) {
            result.add(value);
        }
        return result;
    }

    private static float[] identity() {
        return new float[] {
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1
        };
    }
}

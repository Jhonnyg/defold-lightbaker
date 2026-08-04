package com.defold.extension.pipeline;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeBakeRequest;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeBakeSettings;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeData;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeValidity;
import com.defold.lightbaker.proto.LightbakerDDF.ProbeVolumeData;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeBrick;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeBrickRef;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeCoefficientFormat;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeRuntimeSettings;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolume;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;

/** PV-026 through PV-029 brick requests, payload compilation, and metadata. */
public final class ProbeVolumeAssembler {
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
        private final byte[] diagnostics;

        private Result(ProbeVolume volume, List<BrickOutput> bricks, String diagnostics) {
            this.volume = volume;
            this.bricks = Collections.unmodifiableList(new ArrayList<>(bricks));
            this.diagnostics = (diagnostics + "\n").getBytes(StandardCharsets.UTF_8);
        }

        public ProbeVolume getVolume() {
            return volume;
        }

        public List<BrickOutput> getBricks() {
            return bricks;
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
        String cacheStatus;
        String cacheKey;
    }

    private ProbeVolumeAssembler() {
    }

    public static Result bake(
            Project project,
            IResource owner,
            ProbeVolumeDesc descriptor,
            ProbeVolumeUtil.ResolvedGrid grid,
            BakeScene scene) throws IOException, CompileExceptionError {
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
                .setCoefficientFormat(
                        ProbeCoefficientFormat.PROBE_COEFFICIENT_FORMAT_FLOAT32_L1)
                .setShOrder(1);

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

        for (int brickIndex = 0; brickIndex < grid.brickCount(); brickIndex++) {
            int outputStartZ = grid.brickStartZ(brickIndex);
            int outputGridZ = grid.brickGridZ(brickIndex);
            int requestStartZ = grid.gridZ == 1 ? 0 : Math.max(0, outputStartZ - 1);
            int requestEndZ = grid.gridZ == 1
                    ? 1
                    : Math.min(grid.gridZ, outputStartZ + outputGridZ + 1);
            int requestGridZ = requestEndZ - requestStartZ;
            ProbeBakeRequest request = ProbeBakeRequest.newBuilder()
                    .setFormatVersion(1)
                    .setScene(scene)
                    .setSettings(brickSettings(
                            descriptor.getSettings(), grid, requestStartZ, requestGridZ))
                    .build();
            HostProbeBaker.Result baked = HostProbeBaker.bake(project, owner, request);
            ProbeVolumeData host = baked.getVolume();
            validateHostBrick(owner, host, grid.gridX, grid.gridY, requestGridZ);

            int cropStart = outputStartZ - requestStartZ;
            ProbeBrick.Builder payload = ProbeBrick.newBuilder()
                    .setFormatVersion(ProbeVolumeUtil.BRICK_FORMAT_VERSION)
                    .setBrickIndex(brickIndex)
                    .setStartZ(outputStartZ)
                    .setGridX(grid.gridX)
                    .setGridY(grid.gridY)
                    .setGridZ(outputGridZ)
                    .setShOrder(1)
                    .setCoefficientFormat(
                            ProbeCoefficientFormat.PROBE_COEFFICIENT_FORMAT_FLOAT32_L1);
            BrickDiagnostic diagnostic = new BrickDiagnostic();
            diagnostic.index = brickIndex;
            diagnostic.startZ = outputStartZ;
            diagnostic.gridZ = outputGridZ;
            diagnostic.requestStartZ = requestStartZ;
            diagnostic.requestGridZ = requestGridZ;
            diagnostic.tracedRays = host.getTracedRays();
            diagnostic.cacheStatus = baked.getCacheStatus();
            diagnostic.cacheKey = baked.getCacheKey();
            int layerSize = grid.gridX * grid.gridY;
            for (int localZ = 0; localZ < outputGridZ; localZ++) {
                int sourceBase = (cropStart + localZ) * layerSize;
                for (int index = 0; index < layerSize; index++) {
                    ProbeData probe = host.getProbes(sourceBase + index);
                    payload.addAllShCoefficients(probe.getShCoefficientsList());
                    payload.addAllRelocationOffsets(probe.getRelocationOffsetList());
                    payload.addValidity(probe.getValidity().getNumber());
                    switch (probe.getValidity()) {
                        case PROBE_VALIDITY_VALID: diagnostic.valid++; break;
                        case PROBE_VALIDITY_RELOCATED: diagnostic.relocated++; break;
                        case PROBE_VALIDITY_REPAIRED: diagnostic.repaired++; break;
                        default: diagnostic.unusable++; break;
                    }
                }
            }
            ProbeBrick brick = payload.build();
            brickOutputs.add(new BrickOutput(brick));
            diagnostics.add(diagnostic);
            runtime.addBricks(ProbeBrickRef.newBuilder()
                    .setResourcePath(brickResourcePath(owner, brickIndex))
                    .setBrickIndex(brickIndex)
                    .setStartZ(outputStartZ)
                    .setGridZ(outputGridZ));
        }
        return new Result(runtime.build(), brickOutputs,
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
            int gridZ) throws CompileExceptionError {
        int expected = gridX * gridY * gridZ;
        if (host.getGridX() != gridX || host.getGridY() != gridY
                || host.getGridZ() != gridZ || host.getProbesCount() != expected) {
            throw new CompileExceptionError(owner, 0,
                    "Host probe brick topology does not match the requested grid");
        }
        for (ProbeData probe : host.getProbesList()) {
            if (probe.getShCoefficientsCount() != 12
                    || probe.getRelocationOffsetCount() != 3) {
                throw new CompileExceptionError(owner, 0,
                        "Host probe brick contains malformed L1 or relocation data");
            }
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
        int valid = 0;
        int relocated = 0;
        int repaired = 0;
        int unusable = 0;
        for (BrickDiagnostic brick : bricks) {
            rays += brick.tracedRays;
            valid += brick.valid;
            relocated += brick.relocated;
            repaired += brick.repaired;
            unusable += brick.unusable;
        }
        StringBuilder json = new StringBuilder();
        json.append("{\n  \"status\": \"ok\",\n")
                .append("  \"format_version\": 1,\n")
                .append("  \"source_collection\": \"")
                .append(escape(descriptor.getCollection())).append("\",\n")
                .append("  \"grid\": [").append(grid.gridX).append(',')
                .append(grid.gridY).append(',').append(grid.gridZ).append("],\n")
                .append("  \"brick_depth\": ").append(ProbeVolumeUtil.BRICK_DEPTH)
                .append(",\n  \"brick_count\": ").append(bricks.size()).append(",\n")
                .append("  \"traced_rays\": ").append(rays).append(",\n")
                .append("  \"counts\": {\"valid\": ").append(valid)
                .append(", \"relocated\": ").append(relocated)
                .append(", \"repaired\": ").append(repaired)
                .append(", \"unusable\": ").append(unusable).append("},\n")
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
                    .append('}').append(index + 1 == bricks.size() ? "\n" : ",\n");
        }
        return json.append("  ]\n}").toString();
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

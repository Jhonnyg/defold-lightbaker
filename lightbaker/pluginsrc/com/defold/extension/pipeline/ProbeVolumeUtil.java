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

import java.util.Locale;

import com.defold.lightbaker.proto.LightbakerDDF.ProbeBakeSettings;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeRuntimeSettings;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeEditorSettings;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbePreviewDirection;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.fs.IResource;

/** Validation and deterministic grid/brick resolution for the editor and Bob. */
public final class ProbeVolumeUtil {
    public static final int DESCRIPTOR_FORMAT_VERSION = BakeAuthoring.TYPED_VERSION;
    public static final int RUNTIME_FORMAT_VERSION = 1;
    public static final int BRICK_FORMAT_VERSION = 1;
    public static final int BRICK_DEPTH = 4;
    public static final long MAX_PROBES = 1_000_000L;

    public static final class ResolvedGrid {
        public final float[] boundsMin;
        public final float[] boundsMax;
        public final float[] spacing;
        public final int gridX;
        public final int gridY;
        public final int gridZ;

        private ResolvedGrid(
                float[] boundsMin,
                float[] boundsMax,
                int gridX,
                int gridY,
                int gridZ) {
            this.boundsMin = boundsMin;
            this.boundsMax = boundsMax;
            this.gridX = gridX;
            this.gridY = gridY;
            this.gridZ = gridZ;
            this.spacing = new float[] {
                axisSpacing(boundsMin[0], boundsMax[0], gridX),
                axisSpacing(boundsMin[1], boundsMax[1], gridY),
                axisSpacing(boundsMin[2], boundsMax[2], gridZ)
            };
        }

        public int probeCount() {
            return gridX * gridY * gridZ;
        }

        public int brickCount() {
            return (gridZ + BRICK_DEPTH - 1) / BRICK_DEPTH;
        }

        public int brickStartZ(int brickIndex) {
            return brickIndex * BRICK_DEPTH;
        }

        public int brickGridZ(int brickIndex) {
            return Math.min(BRICK_DEPTH, gridZ - brickStartZ(brickIndex));
        }
    }

    private ProbeVolumeUtil() {
    }

    public static ResolvedGrid validateAndResolve(IResource owner, ProbeVolumeDesc descriptor)
            throws CompileExceptionError {
        if (descriptor.getFormatVersion() != DESCRIPTOR_FORMAT_VERSION) {
            throw error(owner, String.format(
                    "Unsupported probevolume format_version %d; expected %d",
                    descriptor.getFormatVersion(), DESCRIPTOR_FORMAT_VERSION));
        }
        if (!descriptor.getCollection().toLowerCase(Locale.ROOT).endsWith(".collection")) {
            throw error(owner, "Probe volume collection must reference a .collection resource: '"
                    + descriptor.getCollection() + "'");
        }

        ProbeBakeSettings settings = descriptor.getSettings();
        int sunSize = descriptor.getSunShadowResolution();
        if (sunSize != 0 && (sunSize < 128 || sunSize > 2048 || Integer.bitCount(sunSize) != 1)) {
            throw error(owner, "sun_shadow_resolution must be 0, 128, 256, 512, 1024 or 2048");
        }
        int faceSize = settings.getVisibilityResolution();
        if (faceSize != 0 && faceSize != 16 && faceSize != 32) {
            throw error(owner, "visibility_resolution must be 0, 16 or 32");
        }
        if (settings.getShOrder() != 1 && settings.getShOrder() != 2) {
            throw error(owner, "SH order must be 1 (L1) or 2 (L2)");
        }
        requireNonNegativeFinite(owner, "Indirect intensity", settings.getIndirectIntensity());
        requireNonNegativeFinite(owner, "Indirect saturation", settings.getIndirectSaturation());
        requireVector(owner, "bounds_min", settings.getBoundsMinCount(), 3);
        requireVector(owner, "bounds_max", settings.getBoundsMaxCount(), 3);
        float[] sourceMin = toArray(settings.getBoundsMinList());
        float[] sourceMax = toArray(settings.getBoundsMaxList());
        for (int axis = 0; axis < 3; axis++) {
            requireFinite(owner, "bounds_min", sourceMin[axis]);
            requireFinite(owner, "bounds_max", sourceMax[axis]);
            if (!(sourceMin[axis] < sourceMax[axis])) {
                throw error(owner, "Probe volume bounds must have positive extent on every axis");
            }
        }
        float margin = settings.getBoundaryMargin();
        requireNonNegativeFinite(owner, "Boundary margin", margin);
        float[] innerMin = new float[3];
        float[] innerMax = new float[3];
        for (int axis = 0; axis < 3; axis++) {
            innerMin[axis] = sourceMin[axis] + margin;
            innerMax[axis] = sourceMax[axis] - margin;
            if (!(innerMin[axis] < innerMax[axis])) {
                throw error(owner, "Boundary margin must be smaller than half every bounds axis");
            }
        }

        boolean anyGrid = settings.getGridX() != 0
                || settings.getGridY() != 0
                || settings.getGridZ() != 0;
        boolean allGrid = settings.getGridX() != 0
                && settings.getGridY() != 0
                && settings.getGridZ() != 0;
        float cellSpacing = settings.getCellSpacing();
        requireNonNegativeFinite(owner, "Cell spacing", cellSpacing);
        boolean usesSpacing = cellSpacing > 0.0f;
        if (anyGrid != allGrid || usesSpacing == allGrid) {
            throw error(owner,
                    "Specify either all three probe grid dimensions or one positive cell spacing");
        }
        int gridX = allGrid ? checkedInt(owner, "grid_x", settings.getGridX())
                : countForSpacing(owner, innerMax[0] - innerMin[0], cellSpacing);
        int gridY = allGrid ? checkedInt(owner, "grid_y", settings.getGridY())
                : countForSpacing(owner, innerMax[1] - innerMin[1], cellSpacing);
        int gridZ = allGrid ? checkedInt(owner, "grid_z", settings.getGridZ())
                : countForSpacing(owner, innerMax[2] - innerMin[2], cellSpacing);
        long probeCount = (long) gridX * gridY * gridZ;
        if (probeCount <= 0 || probeCount > MAX_PROBES) {
            throw error(owner, "Probe grid exceeds " + MAX_PROBES + " probes. Increase spacing or reduce the bounds.");
        }

        if (settings.getSamplesPerProbe() == 0) {
            throw error(owner, "Samples per probe must be greater than zero");
        }
        if (settings.getMaxBounces() > 16) {
            throw error(owner, "Probe bounce count cannot exceed 16");
        }
        requireNonNegativeFinite(owner, "Firefly clamp", settings.getFireflyClamp());
        requireNonNegativeFinite(owner, "Minimum clearance", settings.getMinimumClearance());
        requireNonNegativeFinite(owner, "Maximum relocation distance",
                settings.getMaxRelocationDistance());
        if (settings.getClassificationRays() < 8
                || settings.getClassificationRays() > 4096) {
            throw error(owner, "Classification rays must be between 8 and 4096");
        }
        if (!Float.isFinite(settings.getBackfaceThreshold())
                || settings.getBackfaceThreshold() <= 0.5f
                || settings.getBackfaceThreshold() > 1.0f) {
            throw error(owner, "Backface threshold must be finite and in (0.5, 1.0]");
        }
        if (settings.getRelocateObstructed()
                && (settings.getRelocationAttempts() == 0
                        || settings.getRelocationAttempts() > 4096)) {
            throw error(owner, "Relocation attempts must be between 1 and 4096");
        }
        if (settings.getRepairIterations() > 64 || settings.getFilterIterations() > 64) {
            throw error(owner, "Repair and filter iterations cannot exceed 64");
        }
        if (!Float.isFinite(settings.getFilterStrength())
                || settings.getFilterStrength() < 0.0f
                || settings.getFilterStrength() > 1.0f) {
            throw error(owner, "Filter strength must be finite and in [0, 1]");
        }
        requireNonNegativeFinite(owner, "Variance warning threshold",
                settings.getVarianceWarningThreshold());

        ProbeRuntimeSettings runtime = descriptor.getRuntime();
        if (runtime.getFallbackIrradianceCount() != 0
                && runtime.getFallbackIrradianceCount() != 3) {
            throw error(owner, "Fallback irradiance must contain exactly three values when present");
        }
        for (float value : runtime.getFallbackIrradianceList()) {
            requireNonNegativeFinite(owner, "Fallback irradiance", value);
        }
        requireNonNegativeFinite(owner, "Runtime intensity", runtime.getIntensity());

        ProbeEditorSettings editor = descriptor.getEditor();
        if (editor.getPreviewNormalCount() != 0 && editor.getPreviewNormalCount() != 3) {
            throw error(owner, "Custom preview normal must contain exactly three values");
        }
        float previewLengthSq = 0.0f;
        for (float value : editor.getPreviewNormalList()) {
            requireFinite(owner, "Custom preview normal", value);
            previewLengthSq += value * value;
        }
        if (editor.getPreviewDirection() == ProbePreviewDirection.PROBE_PREVIEW_DIRECTION_CUSTOM
                && editor.getPreviewNormalCount() == 3 && !(previewLengthSq > 1.0e-12f)) {
            throw error(owner, "Custom preview normal must have non-zero length");
        }
        if (editor.getReceiverPreviewPositionCount() != 0
                && editor.getReceiverPreviewPositionCount() != 3) {
            throw error(owner, "Receiver preview position must contain exactly three values");
        }
        for (float value : editor.getReceiverPreviewPositionList()) {
            requireFinite(owner, "Receiver preview position", value);
        }
        requireNonNegativeFinite(owner, "Probe diagnostic point size", editor.getProbePointSize());
        requireNonNegativeFinite(owner, "Receiver preview point size", editor.getReceiverPointSize());
        return new ResolvedGrid(innerMin, innerMax, gridX, gridY, gridZ);
    }

    public static String brickSuffix(int brickIndex) {
        return "_probe_brick_" + brickIndex + ".probebrickc";
    }

    static final String SUN_TEXTURE_SUFFIX = "_probe_sun.texturec";

    public static String diagnosticsSuffix() {
        return "_probe_diagnostics.json";
    }

    public static String previewSuffix() {
        return "_probe_preview.png";
    }

    private static int checkedInt(IResource owner, String field, long value)
            throws CompileExceptionError {
        if (value <= 0 || value > Integer.MAX_VALUE) {
            throw error(owner, field + " is outside the supported integer range");
        }
        return (int) value;
    }

    private static int countForSpacing(IResource owner, float extent, float spacing)
            throws CompileExceptionError {
        double value = Math.ceil((double) extent / spacing) + 1.0;
        if (!Double.isFinite(value) || value > MAX_PROBES) {
            throw error(owner, "Cell spacing resolves to an unsupported probe count");
        }
        return (int) value;
    }

    private static float axisSpacing(float minimum, float maximum, int count) {
        return count > 1 ? (maximum - minimum) / (count - 1) : 0.0f;
    }

    private static void requireVector(IResource owner, String name, int actual, int expected)
            throws CompileExceptionError {
        if (actual != expected) {
            throw error(owner, name + " must contain exactly " + expected + " values");
        }
    }

    private static void requireFinite(IResource owner, String name, float value)
            throws CompileExceptionError {
        if (!Float.isFinite(value)) {
            throw error(owner, name + " must contain finite values");
        }
    }

    private static void requireNonNegativeFinite(IResource owner, String name, float value)
            throws CompileExceptionError {
        if (!Float.isFinite(value) || value < 0.0f) {
            throw error(owner, name + " must be finite and non-negative");
        }
    }

    private static float[] toArray(java.util.List<Float> values) {
        float[] result = new float[values.size()];
        for (int index = 0; index < values.size(); index++) {
            result[index] = values.get(index);
        }
        return result;
    }

    private static CompileExceptionError error(IResource owner, String message) {
        return new CompileExceptionError(owner, 0, message);
    }
}

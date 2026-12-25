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

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.regex.Pattern;

import javax.vecmath.Matrix4d;
import javax.vecmath.Quat4d;
import javax.vecmath.Vector3d;

import com.defold.lightbaker.proto.LightbakerDDF.BakeLightInstance;
import com.defold.lightbaker.proto.LightbakerDDF.BakeMaterial;
import com.defold.lightbaker.proto.LightbakerDDF.BakeMesh;
import com.defold.lightbaker.proto.LightbakerDDF.BakeMeshInstance;
import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.defold.lightbaker.proto.LightbakerDDF.BakeSettings;
import com.defold.lightbaker.proto.LightbakerDDF.BakeTextureBinding;
import com.defold.lightbaker.proto.LightmapDDF.AtlasSettings;
import com.defold.lightbaker.proto.LightmapDDF.AtlasSizingMode;
import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.defold.lightbaker.proto.LightmapDDF.LightmapModel;
import com.defold.lightbaker.proto.LightmapDDF.UvGenerationMode;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.proto.DdfMath.Quat;
import com.dynamo.proto.DdfMath.Transform;
import com.dynamo.proto.DdfMath.Vector3;
import com.dynamo.rig.proto.Rig;

/** Builds the BakeScene consumed by the packaged host baker. */
public final class BakeSceneAssembler {
    private BakeSceneAssembler() {
    }

    public static final class Result {
        public static final class Atlas {
            private final int index;
            private final BakeScene scene;
            private final List<LightmapModel> runtimeModels;
            private final int width;
            private final int height;

            private Atlas(
                    int index,
                    BakeScene scene,
                    List<LightmapModel> runtimeModels,
                    int width,
                    int height) {
                this.index = index;
                this.scene = scene;
                this.runtimeModels = Collections.unmodifiableList(
                        new ArrayList<>(runtimeModels));
                this.width = width;
                this.height = height;
            }

            public int getIndex() {
                return index;
            }

            public BakeScene getScene() {
                return scene;
            }

            public List<LightmapModel> getRuntimeModels() {
                return runtimeModels;
            }

            public int getWidth() {
                return width;
            }

            public int getHeight() {
                return height;
            }
        }

        private final List<Atlas> atlases;

        private Result(List<Atlas> atlases) {
            this.atlases = Collections.unmodifiableList(new ArrayList<>(atlases));
        }

        public List<Atlas> getAtlases() {
            return atlases;
        }

        public int getAtlasCount() {
            return atlases.size();
        }

        public Atlas getAtlas(int index) {
            return atlases.get(index);
        }

        // Compatibility accessors used by existing pipeline integrations.
        public BakeScene getScene() {
            return atlases.get(0).getScene();
        }

        public List<LightmapModel> getRuntimeModels() {
            return atlases.get(0).getRuntimeModels();
        }

        public int getWidth() {
            return atlases.get(0).getWidth();
        }

        public int getHeight() {
            return atlases.get(0).getHeight();
        }
    }

    public static Result assemble(
            Project project,
            IResource owner,
            LightmapDesc descriptor,
            SceneDiscovery.Result discovery,
            List<ModelExtractor.ModelData> models) throws CompileExceptionError {
        if (models.isEmpty()) {
            throw error(owner, "Lightmap collection contains no included model components");
        }
        int[] dimensions = atlasDimensions(descriptor.getAtlas());
        int modelsPerAtlas = modelsPerAtlas(descriptor.getAtlas(), models.size());
        int atlasCount = atlasCount(models.size(), modelsPerAtlas);
        List<Result.Atlas> atlases = new ArrayList<>(atlasCount);
        for (int atlasIndex = 0; atlasIndex < atlasCount; atlasIndex++) {
            int firstModel = atlasIndex * modelsPerAtlas;
            int lastModel = Math.min(models.size(), firstModel + modelsPerAtlas);
            atlases.add(assembleAtlas(
                    project,
                    owner,
                    descriptor,
                    discovery,
                    models,
                    dimensions,
                    atlasIndex,
                    firstModel,
                    lastModel));
        }
        return new Result(atlases);
    }

    /** Shares materials/textures/lights without UV1. */
    public static BakeScene assembleProbeScene(
            Project project,
            IResource owner,
            ProbeVolumeDesc descriptor,
            SceneDiscovery.Result discovery,
            List<ModelExtractor.ModelData> models) throws CompileExceptionError {
        return assembleSurfaceScene(project, owner, descriptor.getCollection(),
                descriptor.getShadowExcludeComponentPathsList(), discovery, models, false);
    }

    static BakeScene assembleSurfaceScene(
            Project project,
            IResource owner,
            String collection,
            List<String> shadowExcludePaths,
            SceneDiscovery.Result discovery,
            List<ModelExtractor.ModelData> models,
            boolean transfer) throws CompileExceptionError {
        if (models.isEmpty()) {
            throw error(owner, "Bake scene contains no included contributor models");
        }
        BakeScene.Builder scene = BakeScene.newBuilder()
                .setFormatVersion(1)
                .setSourceCollection(collection);
        TextureExtractor.Table textures = new TextureExtractor.Table(project, owner);
        for (SceneDiscovery.LightInstance light : discovery.getLights()) {
            scene.addLights(BakeLightInstance.newBuilder()
                    .setComponentPath(light.getComponentPath())
                    .addAllWorldTransform(floats(light.getWorldTransform()))
                    .setLight(light.getLight()));
        }
        List<Pattern> shadowExcludes = SceneDiscovery.compilePatterns(
                shadowExcludePaths, "shadow_exclude_component_paths", owner);
        for (ModelExtractor.ModelData model : models) {
            boolean castsShadows = !SceneDiscovery.matchesAny(shadowExcludes, model.getComponentPath());
            int materialBase = scene.getMaterialsCount();
            for (ModelExtractor.MaterialData material : model.getMaterials()) {
                BakeMaterial source = material.getBakeMaterial();
                BakeMaterial.Builder output = source.toBuilder().setId(source.getId());
                BakeTextureBinding baseColor = textures.add(
                        model, material.getBaseColorTexture());
                if (baseColor != null) {
                    output.setBaseColorTexture(baseColor.getTexture());
                    output.setBaseColorBinding(baseColor);
                }
                if (transfer) {
                    addTransferMaterial(owner, model, material, textures, output);
                }
                if (!transfer || (source.getEmissiveStrength() > 0 &&
                        source.getEmissiveColorList().stream().anyMatch(value -> value > 0))) {
                    BakeTextureBinding emissive = textures.add(model, material.getEmissiveTexture());
                    if (emissive != null) {
                        output.setEmissiveBinding(emissive);
                    }
                }
                scene.addMaterials(output.build());
            }

            Matrix4d componentTransform = matrix(model.getWorldTransform());
            Rig.MeshSet meshSet = model.getMeshSet();
            for (int nodeIndex = 0; nodeIndex < meshSet.getModelsCount(); nodeIndex++) {
                Rig.Model node = meshSet.getModels(nodeIndex);
                Matrix4d worldTransform = new Matrix4d();
                worldTransform.mul(componentTransform, transform(node.getLocal()));
                for (int primitiveIndex = 0;
                        primitiveIndex < node.getMeshesCount();
                        primitiveIndex++) {
                    Rig.Mesh source = node.getMeshes(primitiveIndex);
                    int meshIndex = scene.getMeshesCount();
                    scene.addMeshes(createProbeMesh(
                            owner,
                            model,
                            source,
                            nodeIndex,
                            primitiveIndex,
                            materialBase));
                    scene.addMeshInstances(BakeMeshInstance.newBuilder()
                            .setComponentPath(model.getComponentPath())
                            .setMeshIndex(meshIndex)
                            .addAllWorldTransform(floats(toColumnMajor(worldTransform)))
                            .setCastsShadows(castsShadows)
                            .setReceivesLightmap(false));
                }
            }
        }
        scene.addAllTextures(textures.getTextures());
        return scene.build();
    }

    private static void addTransferMaterial(
            IResource owner, ModelExtractor.ModelData model, ModelExtractor.MaterialData slot,
            TextureExtractor.Table textures, BakeMaterial.Builder output) throws CompileExceptionError {
        // Preserve the authored slot for fixed-light shadow exclusions.
        output.setId(slot.getSlot());
        String path = slot.getBaseColorTexture().getComponentMaterial();
        com.dynamo.render.proto.Material.MaterialDesc shader = textures.material(path);
        if (shader != null && shader.getTagsList().contains("drp_cluster_mask")) {
            output.setAlphaMode(com.defold.lightbaker.proto.LightbakerDDF.AlphaMode.ALPHA_MODE_MASK);
        }
        int index = slot.getSourceIndex();
        if (index < 0 || index >= model.getMeshSet().getMaterialsCount()) {
            return;
        }
        Rig.Material imported = model.getMeshSet().getMaterials(index);
        if (!imported.hasPbrMetallicRoughness()) {
            return;
        }
        Rig.PbrMetallicRoughness pbr = imported.getPbrMetallicRoughness();
        output.setMetallicFactor(pbr.getMetallicFactor());
        output.setRoughnessFactor(pbr.getRoughnessFactor());
        ModelExtractor.MaterialData.TextureData map = ModelExtractor.metallicTexture(model, slot.getSlot());
        // A metallic factor of zero still allows a roughness map. Keep
        // narrow lobes available without exporting an extra texture channel.
        if (map != null || pbr.getMetallicRoughnessTexture().hasTexture()
                || imported.hasPbrSpecularGlossiness() || imported.hasClearcoat()
                || imported.hasIor() || imported.hasSpecular() || imported.hasSheen()
                || imported.hasTransmission() || imported.hasVolume() || imported.hasIridescence()
                || imported.getUnlit()) {
            output.setVariableRoughness(true);
        }
        if (pbr.getMetallicFactor() > 0) {
            BakeTextureBinding binding = textures.addMetallic(map);
            if (binding != null) {
                output.setMetallicBinding(binding);
            } else if (pbr.getMetallicRoughnessTexture().hasTexture()) {
                throw error(owner, "Bind the metallic-roughness map to the model component for " + output.getId());
            }
        }
    }

    private static Result.Atlas assembleAtlas(
            Project project,
            IResource owner,
            LightmapDesc descriptor,
            SceneDiscovery.Result discovery,
            List<ModelExtractor.ModelData> models,
            int[] dimensions,
            int atlasIndex,
            int firstModel,
            int lastModel) throws CompileExceptionError {
        BakeScene.Builder scene = BakeScene.newBuilder()
                .setFormatVersion(1)
                .setSourceCollection(descriptor.getCollection())
                .setSettings(bakeSettings(descriptor, dimensions[0], dimensions[1]));
        TextureExtractor.Table textures = new TextureExtractor.Table(project, owner);

        for (SceneDiscovery.LightInstance light : discovery.getLights()) {
            scene.addLights(BakeLightInstance.newBuilder()
                    .setComponentPath(light.getComponentPath())
                    .addAllWorldTransform(floats(light.getWorldTransform()))
                    .setLight(light.getLight()));
        }

        int receiverCount = lastModel - firstModel;
        int gridColumns = Math.max(1, (int) Math.ceil(Math.sqrt(receiverCount)));
        int gridRows = Math.max(1, (receiverCount + gridColumns - 1) / gridColumns);
        List<LightmapModel> runtimeModels = new ArrayList<>();

        for (int modelIndex = 0; modelIndex < models.size(); modelIndex++) {
            ModelExtractor.ModelData model = models.get(modelIndex);
            boolean receivesLightmap = modelIndex >= firstModel && modelIndex < lastModel;
            int localModelIndex = modelIndex - firstModel;
            float scaleU = receivesLightmap ? 1.0f / gridColumns : 1.0f;
            float scaleV = receivesLightmap ? 1.0f / gridRows : 1.0f;
            float offsetU = receivesLightmap
                    ? (localModelIndex % gridColumns) * scaleU : 0.0f;
            float offsetV = receivesLightmap
                    ? (localModelIndex / gridColumns) * scaleV : 0.0f;
            float[] atlasTransform = { scaleU, scaleV, offsetU, offsetV };
            if (receivesLightmap) {
                runtimeModels.add(LightmapModel.newBuilder()
                        .setComponentPath(model.getComponentPath())
                        .addAllLightmapScaleOffset(floats(atlasTransform))
                        .setAtlasIndex(atlasIndex)
                        .setBatchable(isBatchable(model))
                        .build());
            }

            int materialBase = scene.getMaterialsCount();
            for (ModelExtractor.MaterialData material : model.getMaterials()) {
                BakeMaterial source = material.getBakeMaterial();
                BakeMaterial.Builder output = source.toBuilder().setId(source.getId());
                BakeTextureBinding baseColor = textures.add(
                        model, material.getBaseColorTexture());
                if (baseColor != null) {
                    output.setBaseColorTexture(baseColor.getTexture());
                    output.setBaseColorBinding(baseColor);
                }
                BakeTextureBinding emissive = textures.add(
                        model, material.getEmissiveTexture());
                if (emissive != null) {
                    output.setEmissiveBinding(emissive);
                }
                scene.addMaterials(output.build());
            }

            Matrix4d componentTransform = matrix(model.getWorldTransform());
            Rig.MeshSet meshSet = model.getMeshSet();
            for (int nodeIndex = 0; nodeIndex < meshSet.getModelsCount(); nodeIndex++) {
                Rig.Model node = meshSet.getModels(nodeIndex);
                Matrix4d worldTransform = new Matrix4d();
                worldTransform.mul(componentTransform, transform(node.getLocal()));
                for (int primitiveIndex = 0; primitiveIndex < node.getMeshesCount(); primitiveIndex++) {
                    Rig.Mesh source = node.getMeshes(primitiveIndex);
                    BakeMesh mesh = createMesh(
                            owner,
                            descriptor.getUvGeneration(),
                            model,
                            source,
                            nodeIndex,
                            primitiveIndex,
                            materialBase);
                    int meshIndex = scene.getMeshesCount();
                    scene.addMeshes(mesh);
                    scene.addMeshInstances(BakeMeshInstance.newBuilder()
                            .setComponentPath(model.getComponentPath())
                            .setMeshIndex(meshIndex)
                            .addAllWorldTransform(floats(toColumnMajor(worldTransform)))
                            .setReceivesLightmap(receivesLightmap)
                            .addAllLightmapScaleOffset(floats(atlasTransform)));
                }
            }
        }
        scene.addAllTextures(textures.getTextures());
        return new Result.Atlas(
                atlasIndex,
                scene.build(),
                runtimeModels,
                dimensions[0],
                dimensions[1]);
    }

    public static int atlasCount(AtlasSettings atlas, int modelCount) {
        return atlasCount(modelCount, modelsPerAtlas(atlas, modelCount));
    }

    private static int atlasCount(int modelCount, int modelsPerAtlas) {
        return Math.max(1, (modelCount + modelsPerAtlas - 1) / modelsPerAtlas);
    }

    private static int modelsPerAtlas(AtlasSettings atlas, int modelCount) {
        int configured = atlas.getMaxModelsPerAtlas();
        return configured == 0 ? Math.max(1, modelCount) : configured;
    }

    private static boolean isBatchable(ModelExtractor.ModelData model) {
        int renderItems = 0;
        for (Rig.Model node : model.getMeshSet().getModelsList()) {
            renderItems += node.getMeshesCount();
        }
        return renderItems == 1;
    }

    private static BakeMesh createMesh(
            IResource owner,
            UvGenerationMode uvMode,
            ModelExtractor.ModelData model,
            Rig.Mesh source,
            int nodeIndex,
            int primitiveIndex,
            int materialBase) throws CompileExceptionError {
        int vertexCount = source.getPositionsCount() / 3;
        if (vertexCount == 0 || source.getPositionsCount() != vertexCount * 3) {
            throw error(owner, "Invalid positions on " + model.getComponentPath());
        }
        if (source.getNormalsCount() != 0 && source.getNormalsCount() != vertexCount * 3) {
            throw error(owner, "Invalid normals on " + model.getComponentPath());
        }
        int uv0Components = Math.max(2, source.getNumTexcoord0Components());
        int uv1Components = Math.max(2, source.getNumTexcoord1Components());
        boolean hasUv1 = source.getTexcoord1Count() >= vertexCount * uv1Components;
        if (!hasUv1) {
            String policy = uvMode == UvGenerationMode.UV_GENERATION_MODE_REQUIRE_EXISTING
                    ? "requires authored TEXCOORD_1"
                    : "needs a second UV set (TEXCOORD_1). Choose Generate Lightmap UVs on the source mesh and use the generated mesh.";
            throw error(owner, model.getComponentPath() + " " + policy);
        }

        BakeMesh.Builder mesh = BakeMesh.newBuilder()
                .setId(model.getComponentPath() + "/" + nodeIndex + "/" + primitiveIndex)
                .addAllPositions(source.getPositionsList())
                .setMaterialIndex(materialBase + source.getMaterialIndex());
        if (source.getNormalsCount() > 0) {
            mesh.addAllNormals(source.getNormalsList());
        }
        for (int vertex = 0; vertex < vertexCount; vertex++) {
            if (source.getTexcoord0Count() >= (vertex + 1) * uv0Components) {
                mesh.addTexcoord0(source.getTexcoord0(vertex * uv0Components));
                // Defold flips glTF V on import; decoded BakeTexture rows remain
                // in source-image (top-left) order.
                mesh.addTexcoord0(1.0f
                        - source.getTexcoord0(vertex * uv0Components + 1));
            }
            mesh.addLightmapUv(source.getTexcoord1(vertex * uv1Components));
            // Defold's glTF importer flips texture V before writing Rig.MeshSet.
            // TextureGenerator flips image rows when compiling the baked atlas,
            // so restore the source-image convention for the host baker here.
            // The runtime continues to use the imported (flipped) MeshSet UV.
            mesh.addLightmapUv(1.0f
                    - source.getTexcoord1(vertex * uv1Components + 1));
        }
        for (int index : indices(owner, source)) {
            if (index < 0 || index >= vertexCount) {
                throw error(owner, "Mesh index out of range on " + model.getComponentPath());
            }
            mesh.addIndices(index);
        }
        if (mesh.getIndicesCount() == 0 || mesh.getIndicesCount() % 3 != 0) {
            throw error(owner, "Mesh indices must contain triangles on " + model.getComponentPath());
        }
        return mesh.build();
    }

    private static BakeMesh createProbeMesh(
            IResource owner,
            ModelExtractor.ModelData model,
            Rig.Mesh source,
            int nodeIndex,
            int primitiveIndex,
            int materialBase) throws CompileExceptionError {
        int vertexCount = source.getPositionsCount() / 3;
        if (vertexCount == 0 || source.getPositionsCount() != vertexCount * 3) {
            throw error(owner, "Invalid positions on " + model.getComponentPath());
        }
        if (source.getNormalsCount() != 0 && source.getNormalsCount() != vertexCount * 3) {
            throw error(owner, "Invalid normals on " + model.getComponentPath());
        }
        int uv0Components = Math.max(2, source.getNumTexcoord0Components());
        BakeMesh.Builder mesh = BakeMesh.newBuilder()
                .setId(model.getComponentPath() + "/" + nodeIndex + "/" + primitiveIndex)
                .addAllPositions(source.getPositionsList())
                .setMaterialIndex(materialBase + source.getMaterialIndex());
        if (source.getNormalsCount() > 0) {
            mesh.addAllNormals(source.getNormalsList());
        }
        for (int vertex = 0; vertex < vertexCount; vertex++) {
            if (source.getTexcoord0Count() >= (vertex + 1) * uv0Components) {
                mesh.addTexcoord0(source.getTexcoord0(vertex * uv0Components));
                mesh.addTexcoord0(1.0f
                        - source.getTexcoord0(vertex * uv0Components + 1));
            }
        }
        for (int index : indices(owner, source)) {
            if (index < 0 || index >= vertexCount) {
                throw error(owner, "Mesh index out of range on " + model.getComponentPath());
            }
            mesh.addIndices(index);
        }
        if (mesh.getIndicesCount() == 0 || mesh.getIndicesCount() % 3 != 0) {
            throw error(owner, "Mesh indices must contain triangles on "
                    + model.getComponentPath());
        }
        return mesh.build();
    }

    private static List<Integer> indices(IResource owner, Rig.Mesh mesh)
            throws CompileExceptionError {
        ByteBuffer buffer = mesh.getIndices().asReadOnlyByteBuffer().order(ByteOrder.LITTLE_ENDIAN);
        List<Integer> indices = new ArrayList<>();
        if (mesh.getIndicesFormat() == Rig.IndexBufferFormat.INDEXBUFFER_FORMAT_32) {
            if (buffer.remaining() % 4 != 0) {
                throw error(owner, "Malformed 32-bit mesh index buffer");
            }
            while (buffer.hasRemaining()) {
                indices.add(buffer.getInt());
            }
        } else {
            if (buffer.remaining() % 2 != 0) {
                throw error(owner, "Malformed 16-bit mesh index buffer");
            }
            while (buffer.hasRemaining()) {
                indices.add(Short.toUnsignedInt(buffer.getShort()));
            }
        }
        return indices;
    }

    private static BakeSettings bakeSettings(LightmapDesc descriptor, int width, int height) {
        BakeSettings.Builder settings = BakeSettings.newBuilder()
                .setLightmapWidth(width)
                .setLightmapHeight(height)
                .setSamplesPerTexel(descriptor.getBake().getSamplesPerTexel())
                .setMaxBounces(descriptor.getBake().getMaxBounces())
                .setPaddingTexels(descriptor.getAtlas().getPaddingTexels())
                .setRandomSeed(descriptor.getBake().getRandomSeed())
                .setDenoiseIterations(descriptor.getBake().getDenoiseIterations())
                .setFireflyClamp(descriptor.getBake().getFireflyClamp())
                .setIndirectIntensity(descriptor.getBake().getIndirectIntensity())
                .setIndirectSaturation(descriptor.getBake().getIndirectSaturation());
        return settings.build();
    }

    private static int[] atlasDimensions(AtlasSettings atlas) {
        if (atlas.getSizingMode() == AtlasSizingMode.ATLAS_SIZING_MODE_TEXEL_DENSITY) {
            return new int[] { atlas.getMaxWidth(), atlas.getMaxHeight() };
        }
        return new int[] { atlas.getWidth(), atlas.getHeight() };
    }

    private static Matrix4d transform(Transform value) {
        Quat rotation = value.hasRotation() ? value.getRotation() : Quat.getDefaultInstance();
        Vector3 translation = value.hasTranslation()
                ? value.getTranslation()
                : Vector3.getDefaultInstance();
        Vector3 scale = value.hasScale() ? value.getScale() : null;
        Matrix4d matrix = new Matrix4d();
        matrix.set(new Quat4d(rotation.getX(), rotation.getY(), rotation.getZ(), rotation.getW()));
        double sx = scale == null ? 1.0 : scale.getX();
        double sy = scale == null ? 1.0 : scale.getY();
        double sz = scale == null ? 1.0 : scale.getZ();
        matrix.m00 *= sx; matrix.m10 *= sx; matrix.m20 *= sx;
        matrix.m01 *= sy; matrix.m11 *= sy; matrix.m21 *= sy;
        matrix.m02 *= sz; matrix.m12 *= sz; matrix.m22 *= sz;
        matrix.setTranslation(new Vector3d(
                translation.getX(), translation.getY(), translation.getZ()));
        return matrix;
    }

    private static Matrix4d matrix(float[] values) {
        Matrix4d matrix = new Matrix4d();
        matrix.m00 = values[0]; matrix.m10 = values[1];
        matrix.m20 = values[2]; matrix.m30 = values[3];
        matrix.m01 = values[4]; matrix.m11 = values[5];
        matrix.m21 = values[6]; matrix.m31 = values[7];
        matrix.m02 = values[8]; matrix.m12 = values[9];
        matrix.m22 = values[10]; matrix.m32 = values[11];
        matrix.m03 = values[12]; matrix.m13 = values[13];
        matrix.m23 = values[14]; matrix.m33 = values[15];
        return matrix;
    }

    private static float[] toColumnMajor(Matrix4d matrix) {
        return new float[] {
            (float) matrix.m00, (float) matrix.m10, (float) matrix.m20, (float) matrix.m30,
            (float) matrix.m01, (float) matrix.m11, (float) matrix.m21, (float) matrix.m31,
            (float) matrix.m02, (float) matrix.m12, (float) matrix.m22, (float) matrix.m32,
            (float) matrix.m03, (float) matrix.m13, (float) matrix.m23, (float) matrix.m33
        };
    }

    private static List<Float> floats(float[] values) {
        List<Float> result = new ArrayList<>(values.length);
        for (float value : values) {
            result.add(value);
        }
        return result;
    }

    private static CompileExceptionError error(IResource owner, String message) {
        return new CompileExceptionError(owner, 0, message);
    }
}

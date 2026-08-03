package com.defold.extension.pipeline;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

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
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.proto.DdfMath.Quat;
import com.dynamo.proto.DdfMath.Transform;
import com.dynamo.proto.DdfMath.Vector3;
import com.dynamo.rig.proto.Rig;

/** Builds the stable LB-003 BakeScene consumed by the packaged host baker. */
public final class BakeSceneAssembler {
    private BakeSceneAssembler() {
    }

    public static final class Result {
        private final BakeScene scene;
        private final List<LightmapModel> runtimeModels;
        private final int width;
        private final int height;

        private Result(
                BakeScene scene,
                List<LightmapModel> runtimeModels,
                int width,
                int height) {
            this.scene = scene;
            this.runtimeModels = Collections.unmodifiableList(
                    new ArrayList<>(runtimeModels));
            this.width = width;
            this.height = height;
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

    public static Result assemble(
            Project project,
            IResource owner,
            LightmapDesc descriptor,
            SceneDiscovery.Result discovery,
            List<ModelExtractor.ModelData> models) throws CompileExceptionError {
        int[] dimensions = atlasDimensions(descriptor.getAtlas());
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

        int gridColumns = Math.max(1, (int) Math.ceil(Math.sqrt(models.size())));
        int gridRows = Math.max(1, (models.size() + gridColumns - 1) / gridColumns);
        List<LightmapModel> runtimeModels = new ArrayList<>();

        for (int modelIndex = 0; modelIndex < models.size(); modelIndex++) {
            ModelExtractor.ModelData model = models.get(modelIndex);
            float scaleU = 1.0f / gridColumns;
            float scaleV = 1.0f / gridRows;
            float offsetU = (modelIndex % gridColumns) * scaleU;
            float offsetV = (modelIndex / gridColumns) * scaleV;
            float[] atlasTransform = { scaleU, scaleV, offsetU, offsetV };
            runtimeModels.add(LightmapModel.newBuilder()
                    .setComponentPath(model.getComponentPath())
                    .addAllLightmapScaleOffset(floats(atlasTransform))
                    .build());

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
                            .addAllLightmapScaleOffset(floats(atlasTransform)));
                }
            }
        }
        scene.addAllTextures(textures.getTextures());
        return new Result(scene.build(), runtimeModels, dimensions[0], dimensions[1]);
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
                    : "needs generated TEXCOORD_1; run lightmap-bake --generate-uv first (LB-042 will automate this)";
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
                .setFireflyClamp(descriptor.getBake().getFireflyClamp());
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

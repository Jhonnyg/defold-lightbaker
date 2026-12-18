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
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import com.defold.lightbaker.proto.LightbakerDDF.AlphaMode;
import com.defold.lightbaker.proto.LightbakerDDF.BakeMaterial;
import com.defold.lightbaker.proto.LightmapDDF.LightmapDesc;
import com.defold.lightbaker.proto.LightmapDDF.MaterialAlphaMode;
import com.defold.lightbaker.proto.LightmapDDF.MaterialOverride;
import com.defold.lightbaker.proto.ProbeVolumeDDF.ProbeVolumeDesc;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ProtoUtil;
import com.dynamo.gamesys.proto.ModelProto;
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;
import com.dynamo.proto.DdfMath.Vector3;
import com.dynamo.proto.DdfMath.Vector4One;
import com.dynamo.rig.proto.Rig;
import com.dynamo.rig.proto.Rig.MeshSet;
import com.dynamo.rig.proto.Rig.TextureView;
import com.google.protobuf.TextFormat;
import com.google.protobuf.UninitializedMessageException;

/** Extracts model and material data from Bob's compiled Rig.MeshSet. */
public final class ModelExtractor {
    private ModelExtractor() {
    }

    public static final class MaterialData {
        public static final class TextureData {
            private final int sourceIndex;
            private final String sourcePath;
            private final String componentPath;
            private final String componentSampler;
            private final String componentMaterial;
            private final String overridePath;
            private final TextureView textureView;

            private TextureData(
                    int sourceIndex,
                    String sourcePath,
                    String componentPath,
                    String componentSampler,
                    String componentMaterial,
                    String overridePath,
                    TextureView textureView) {
                this.sourceIndex = sourceIndex;
                this.sourcePath = sourcePath;
                this.componentPath = componentPath;
                this.componentSampler = componentSampler;
                this.componentMaterial = componentMaterial;
                this.overridePath = overridePath;
                this.textureView = textureView;
            }

            public int getSourceIndex() {
                return sourceIndex;
            }

            public String getSourcePath() {
                return sourcePath;
            }

            public String getOverridePath() {
                return overridePath;
            }

            public String getComponentPath() {
                return componentPath;
            }

            public String getComponentSampler() {
                return componentSampler;
            }

            public String getComponentMaterial() {
                return componentMaterial;
            }

            public TextureView getTextureView() {
                return textureView;
            }

            public boolean isPresent() {
                return !overridePath.isEmpty() || !componentPath.isEmpty();
            }
        }

        private final String slot;
        private final int sourceIndex;
        private final TextureData baseColorTexture;
        private final TextureData emissiveTexture;
        private final BakeMaterial bakeMaterial;

        private MaterialData(
                String slot,
                int sourceIndex,
                TextureData baseColorTexture,
                TextureData emissiveTexture,
                BakeMaterial bakeMaterial) {
            this.slot = slot;
            this.sourceIndex = sourceIndex;
            this.baseColorTexture = baseColorTexture;
            this.emissiveTexture = emissiveTexture;
            this.bakeMaterial = bakeMaterial;
        }

        public String getSlot() {
            return slot;
        }

        public int getSourceIndex() {
            return sourceIndex;
        }

        /** Index in the imported glTF texture table, or -1 when absent. */
        public int getSourceBaseColorTextureIndex() {
            return baseColorTexture.getSourceIndex();
        }

        /** External source image path when Bob retained one, otherwise empty. */
        public String getSourceBaseColorTexturePath() {
            return baseColorTexture.getSourcePath();
        }

        /** Explicit .lightmap override path, compiled into BakeTexture. */
        public String getOverrideBaseColorTexturePath() {
            return baseColorTexture.getOverridePath();
        }

        public TextureData getBaseColorTexture() {
            return baseColorTexture;
        }

        public TextureData getEmissiveTexture() {
            return emissiveTexture;
        }

        public BakeMaterial getBakeMaterial() {
            return bakeMaterial;
        }
    }

    public static final class ModelData {
        private final SceneDiscovery.ModelReference reference;
        private final ModelDesc descriptor;
        private final MeshSet meshSet;
        private final List<MaterialData> materials;

        private ModelData(
                SceneDiscovery.ModelReference reference,
                ModelDesc descriptor,
                MeshSet meshSet,
                List<MaterialData> materials) {
            this.reference = reference;
            this.descriptor = descriptor;
            this.meshSet = meshSet;
            this.materials = Collections.unmodifiableList(new ArrayList<>(materials));
        }

        public String getComponentPath() {
            return reference.getComponentPath();
        }

        public String getMeshResourcePath() {
            return descriptor.getMesh();
        }

        public float[] getWorldTransform() {
            return reference.getWorldTransform();
        }

        public ModelDesc getDescriptor() {
            return descriptor;
        }

        /** Bob's canonical compiled geometry/material representation. */
        public MeshSet getMeshSet() {
            return meshSet;
        }

        /** Same ordering as MeshSet.materials, including a synthesized default. */
        public List<MaterialData> getMaterials() {
            return materials;
        }
    }

    public static ModelDesc loadDescriptor(
            Project project,
            IResource owner,
            SceneDiscovery.ModelReference reference)
            throws IOException, CompileExceptionError {
        ModelDesc.Builder builder = ModelDesc.newBuilder();
        try {
            if (!reference.getResourcePath().isEmpty()) {
                IResource resource = project.getResource(reference.getResourcePath());
                if (!resource.exists()) {
                    throw error(owner, "Missing model resource: '" + reference.getResourcePath() + "'");
                }
                ProtoUtil.merge(resource, builder);
            } else {
                TextFormat.merge(reference.getEmbeddedData(), builder);
            }
            return builder.build();
        } catch (CompileExceptionError exception) {
            throw exception;
        } catch (IOException | UninitializedMessageException exception) {
            throw error(owner, "Unable to parse model " + reference.getComponentPath()
                    + ": " + exception.getMessage());
        }
    }

    /** Compiled inputs for the bake, excluding display-only lightmaps. */
    public static List<String> dependencyPaths(ModelDesc descriptor) {
        Set<String> paths = new LinkedHashSet<>();
        addPath(paths, descriptor.getMesh());
        addPath(paths, descriptor.getSkeleton());
        addPath(paths, descriptor.getAnimations());
        paths.addAll(materialDependencyPaths(descriptor));
        return new ArrayList<>(paths);
    }

    /** Source textures and materials read by the baker, also used for transfer exports. */
    static Set<String> materialDependencyPaths(ModelDesc descriptor) {
        Set<String> paths = new LinkedHashSet<>();
        addPath(paths, descriptor.getMaterial());
        for (String texture : descriptor.getTexturesList()) {
            addPath(paths, texture);
        }
        for (ModelProto.Material material : descriptor.getMaterialsList()) {
            addPath(paths, material.getMaterial());
            for (ModelProto.Texture texture : material.getTexturesList()) {
                // Match by sampler, not filename: the same image may also supply albedo.
                if (!texture.getSampler().equalsIgnoreCase("lightmap")) {
                    addPath(paths, texture.getTexture());
                }
            }
        }
        return paths;
    }

    public static List<ModelData> extract(
            Project project,
            IResource owner,
            LightmapDesc descriptor,
            SceneDiscovery.Result discovery,
            Task task) throws IOException, CompileExceptionError {
        return extract(
                project,
                owner,
                descriptor.getMaterialOverridesList(),
                discovery,
                task);
    }

    public static List<ModelData> extract(
            Project project,
            IResource owner,
            ProbeVolumeDesc descriptor,
            SceneDiscovery.Result discovery,
            Task task) throws IOException, CompileExceptionError {
        return extract(project, owner, Collections.emptyList(), discovery, task);
    }

    static List<ModelData> extract(
            Project project,
            IResource owner,
            List<MaterialOverride> materialOverrides,
            SceneDiscovery.Result discovery,
            Task task) throws IOException, CompileExceptionError {
        List<ModelData> result = new ArrayList<>();
        Map<String, MeshSet> meshSets = new HashMap<>();
        for (SceneDiscovery.ModelReference reference : discovery.getModelReferences()) {
            ModelDesc modelDesc = loadDescriptor(project, owner, reference);
            IResource meshSource = project.getResource(modelDesc.getMesh());
            String meshSetPath = meshSource.changeExt(".meshsetc").output().getPath();
            IResource meshSetResource = findInput(task, meshSetPath);
            if (meshSetResource == null) {
                throw error(owner, "Missing compiled mesh dependency '" + meshSetPath
                        + "' for " + reference.getComponentPath());
            }
            MeshSet meshSet = meshSets.get(meshSetPath);
            if (meshSet == null) {
                byte[] content = meshSetResource.getContent();
                if (content == null || content.length == 0) {
                    throw error(owner, "Compiled mesh dependency is empty: '" + meshSetPath + "'");
                }
                try {
                    meshSet = MeshSet.parseFrom(content);
                } catch (IOException exception) {
                    throw error(owner, "Unable to parse compiled mesh dependency '" + meshSetPath
                            + "': " + exception.getMessage());
                }
                meshSets.put(meshSetPath, meshSet);
            }

            List<MaterialData> materials = extractMaterials(
                    owner, materialOverrides, reference, modelDesc, meshSet);
            validateMaterialIndices(owner, reference, meshSet, materials.size());
            result.add(new ModelData(reference, modelDesc, meshSet, materials));
        }
        return Collections.unmodifiableList(result);
    }

    private static List<MaterialData> extractMaterials(
            IResource owner,
            List<MaterialOverride> materialOverrides,
            SceneDiscovery.ModelReference reference,
            ModelDesc modelDesc,
            MeshSet meshSet) throws CompileExceptionError {
        List<MaterialData> materials = new ArrayList<>();
        if (meshSet.getMaterialsCount() == 0) {
            materials.add(createMaterial(
                    owner, materialOverrides, reference, modelDesc, null, 0));
        } else {
            for (int index = 0; index < meshSet.getMaterialsCount(); index++) {
                materials.add(createMaterial(
                        owner,
                        materialOverrides,
                        reference,
                        modelDesc,
                        meshSet.getMaterials(index),
                        index));
            }
        }
        return materials;
    }

    private static MaterialData createMaterial(
            IResource owner,
            List<MaterialOverride> materialOverrides,
            SceneDiscovery.ModelReference reference,
            ModelDesc modelDesc,
            Rig.Material source,
            int sourceIndex) throws CompileExceptionError {
        String slot = source == null || source.getName().isEmpty()
                ? "material_" + sourceIndex
                : source.getName();
        float[] baseColor = { 1.0f, 1.0f, 1.0f, 1.0f };
        float[] emissiveColor = { 0.0f, 0.0f, 0.0f };
        float emissiveStrength = 1.0f;
        AlphaMode alphaMode = AlphaMode.ALPHA_MODE_OPAQUE;
        float alphaCutoff = 0.5f;
        boolean doubleSided = false;
        TextureView baseColorTexture = null;
        TextureView emissiveTexture = null;

        if (source != null) {
            if (source.hasPbrMetallicRoughness()) {
                Rig.PbrMetallicRoughness pbr = source.getPbrMetallicRoughness();
                if (pbr.hasBaseColorFactor()) {
                    Vector4One factor = pbr.getBaseColorFactor();
                    baseColor = new float[] {
                        factor.getX(), factor.getY(), factor.getZ(), factor.getW()
                    };
                }
                if (pbr.hasBaseColorTexture()) {
                    baseColorTexture = pbr.getBaseColorTexture();
                }
            } else if (source.hasPbrSpecularGlossiness()) {
                Rig.PbrSpecularGlossiness pbr = source.getPbrSpecularGlossiness();
                if (pbr.hasDiffuseFactor()) {
                    Vector4One factor = pbr.getDiffuseFactor();
                    baseColor = new float[] {
                        factor.getX(), factor.getY(), factor.getZ(), factor.getW()
                    };
                }
                if (pbr.hasDiffuseTexture()) {
                    baseColorTexture = pbr.getDiffuseTexture();
                }
            }
            if (source.hasEmissiveFactor()) {
                Vector3 factor = source.getEmissiveFactor();
                emissiveColor = new float[] { factor.getX(), factor.getY(), factor.getZ() };
            }
            if (source.hasEmissiveTexture()) {
                emissiveTexture = source.getEmissiveTexture();
            }
            if (source.hasEmissiveStrength()) {
                emissiveStrength = source.getEmissiveStrength().getEmissiveStrength();
            }
            if (source.getAlphaMode() == Rig.AlphaMode.ALPHA_MODE_MASK) {
                alphaMode = AlphaMode.ALPHA_MODE_MASK;
            } else if (source.getAlphaMode() == Rig.AlphaMode.ALPHA_MODE_BLEND) {
                alphaMode = null;
            }
            alphaCutoff = source.getAlphaCutoff();
            doubleSided = source.getDoubleSided();
        }

        String overrideTexturePath = "";
        for (MaterialOverride override : materialOverrides) {
            if (!SceneDiscovery.matches(override.getComponentPath(), reference.getComponentPath())
                    || (override.hasMaterialSlot() && !override.getMaterialSlot().equals(slot))) {
                continue;
            }
            if (override.getBaseColorCount() > 0) {
                baseColor = toArray(override.getBaseColorList());
            }
            if (override.hasBaseColorTexture()) {
                overrideTexturePath = override.getBaseColorTexture();
            }
            if (override.getEmissiveColorCount() > 0) {
                emissiveColor = toArray(override.getEmissiveColorList());
            }
            if (override.hasEmissiveStrength()) {
                emissiveStrength = override.getEmissiveStrength();
            }
            if (override.hasAlphaMode()) {
                alphaMode = override.getAlphaMode() == MaterialAlphaMode.MATERIAL_ALPHA_MODE_MASK
                        ? AlphaMode.ALPHA_MODE_MASK
                        : AlphaMode.ALPHA_MODE_OPAQUE;
            }
            if (override.hasAlphaCutoff()) {
                alphaCutoff = override.getAlphaCutoff();
            }
            if (override.hasDoubleSided()) {
                doubleSided = override.getDoubleSided();
            }
        }

        if (alphaMode == null) {
            throw error(owner, "Material '" + slot + "' on " + reference.getComponentPath()
                    + " uses unsupported alpha mode BLEND; override it to OPAQUE or MASK");
        }

        BakeMaterial bakeMaterial = BakeMaterial.newBuilder()
                .setId(reference.getComponentPath() + ":" + slot + ":" + sourceIndex)
                .addAllBaseColor(asList(baseColor))
                .addAllEmissiveColor(asList(emissiveColor))
                .setEmissiveStrength(emissiveStrength)
                .setAlphaMode(alphaMode)
                .setAlphaCutoff(alphaCutoff)
                .setDoubleSided(doubleSided)
                .build();
        MaterialData.TextureData baseColorTextureData = textureData(
                baseColorTexture,
                assignedTexture(modelDesc, slot, false),
                assignedSampler(modelDesc, slot, false),
                assignedMaterial(modelDesc, slot),
                overrideTexturePath);
        MaterialData.TextureData emissiveTextureData = textureData(
                emissiveTexture,
                assignedTexture(modelDesc, slot, true),
                assignedSampler(modelDesc, slot, true),
                assignedMaterial(modelDesc, slot),
                "");
        return new MaterialData(
                slot,
                sourceIndex,
                baseColorTextureData,
                emissiveTextureData,
                bakeMaterial);
    }

    private static MaterialData.TextureData textureData(
            TextureView textureView,
            String componentPath,
            String componentSampler,
            String componentMaterial,
            String overridePath) {
        if (!overridePath.isEmpty()) {
            return new MaterialData.TextureData(
                    -1, "", "", "", "", overridePath, null);
        }
        if (textureView == null || !textureView.hasTexture()) {
            return new MaterialData.TextureData(
                    -1, "", componentPath, componentSampler, componentMaterial, "", textureView);
        }
        return new MaterialData.TextureData(
                textureView.getTexture().getIndex(),
                textureView.getTexture().getPath(),
                componentPath,
                componentSampler,
                componentMaterial,
                "",
                textureView);
    }

    static MaterialData.TextureData metallicTexture(ModelData model, String slot) {
        ModelDesc desc = model.getDescriptor();
        for (ModelProto.Material material : desc.getMaterialsList()) {
            if (!material.getName().equals(slot)) {
                continue;
            }
            for (ModelProto.Texture texture : material.getTexturesList()) {
                if (texture.getSampler().equals("PbrMetallicRoughness_metallicRoughnessTexture")) {
                    return textureData(null, texture.getTexture(), texture.getSampler(), material.getMaterial(), "");
                }
            }
        }
        return null;
    }

    private static String assignedTexture(ModelDesc descriptor, String slot, boolean emissive) {
        ModelProto.Texture texture = assignedTextureEntry(descriptor, slot, emissive);
        if (texture != null) {
            return texture.getTexture();
        }
        if (!emissive && descriptor.getTexturesCount() > 0) {
            return descriptor.getTextures(0);
        }
        return "";
    }

    private static String assignedSampler(ModelDesc descriptor, String slot, boolean emissive) {
        ModelProto.Texture texture = assignedTextureEntry(descriptor, slot, emissive);
        return texture == null ? "" : texture.getSampler();
    }

    private static String assignedMaterial(ModelDesc descriptor, String slot) {
        for (ModelProto.Material material : descriptor.getMaterialsList()) {
            if (material.getName().equals(slot)) {
                return material.getMaterial();
            }
        }
        return descriptor.getMaterial();
    }

    private static ModelProto.Texture assignedTextureEntry(
            ModelDesc descriptor, String slot, boolean emissive) {
        for (ModelProto.Material material : descriptor.getMaterialsList()) {
            if (!material.getName().equals(slot)) {
                continue;
            }
            ModelProto.Texture fallback = null;
            for (ModelProto.Texture texture : material.getTexturesList()) {
                String sampler = texture.getSampler().toLowerCase();
                // Recognize Defold's canonical glTF names before the legacy
                // keyword heuristic. The base-color name itself contains
                // "metallic" and "roughness" as part of its owning struct.
                boolean standardBaseColor = sampler.equals(
                        "pbrmetallicroughness_basecolortexture");
                boolean standardEmissive = sampler.equals(
                        "pbrmaterial_emissivetexture");
                if ((!emissive && standardBaseColor)
                        || (emissive && standardEmissive)) {
                    return texture;
                }
                if (sampler.equals("lightmap") || sampler.contains("normal")
                        || sampler.contains("metal") || sampler.contains("rough")
                        || sampler.contains("occlusion")) {
                    continue;
                }
                boolean isEmissive = sampler.contains("emissive") || sampler.contains("emission");
                if (emissive == isEmissive) {
                    if (emissive || sampler.contains("base") || sampler.contains("albedo")
                            || sampler.contains("diffuse") || sampler.contains("color")) {
                        return texture;
                    }
                    if (fallback == null) {
                        fallback = texture;
                    }
                }
            }
            if (fallback != null) {
                return fallback;
            }
        }
        return null;
    }

    private static void validateMaterialIndices(
            IResource owner,
            SceneDiscovery.ModelReference reference,
            MeshSet meshSet,
            int materialCount) throws CompileExceptionError {
        for (Rig.Model model : meshSet.getModelsList()) {
            for (Rig.Mesh mesh : model.getMeshesList()) {
                if (mesh.getMaterialIndex() >= materialCount) {
                    throw error(owner, "Mesh material index " + mesh.getMaterialIndex()
                            + " is out of range on " + reference.getComponentPath());
                }
            }
        }
    }

    private static IResource findInput(Task task, String path) {
        for (IResource input : task.getInputs()) {
            if (input.getPath().equals(path)) {
                return input;
            }
        }
        return null;
    }

    private static void addPath(Set<String> paths, String path) {
        if (path != null && !path.isEmpty()) {
            paths.add(path);
        }
    }

    private static List<Float> asList(float[] values) {
        List<Float> result = new ArrayList<>(values.length);
        for (float value : values) {
            result.add(value);
        }
        return result;
    }

    private static float[] toArray(List<Float> values) {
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

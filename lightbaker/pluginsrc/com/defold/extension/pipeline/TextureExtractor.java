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

import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import javax.imageio.ImageIO;

import com.defold.lightbaker.proto.LightbakerDDF.BakeTexture;
import com.defold.lightbaker.proto.LightbakerDDF.BakeTextureBinding;
import com.defold.lightbaker.proto.LightbakerDDF.TextureFormat;
import com.defold.lightbaker.proto.LightbakerDDF.TextureWrapMode;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ProtoUtil;
import com.dynamo.render.proto.Material.MaterialDesc;
import com.google.protobuf.ByteString;

/** Decodes the textures actually assigned by Defold model components. */
final class TextureExtractor {
    private TextureExtractor() {
    }

    static final class Table {
        private final Project project;
        private final IResource owner;
        private final Map<String, Integer> indices = new LinkedHashMap<>();
        private final Map<String, Integer> metallicIndices = new LinkedHashMap<>();
        private final Map<String, MaterialDesc> materials = new LinkedHashMap<>();
        private final List<BakeTexture> textures = new ArrayList<>();

        Table(Project project, IResource owner) {
            this.project = project;
            this.owner = owner;
        }

        List<BakeTexture> getTextures() {
            return Collections.unmodifiableList(textures);
        }

        BakeTextureBinding add(
                ModelExtractor.ModelData model,
                ModelExtractor.MaterialData.TextureData reference)
                throws CompileExceptionError {
            return add(reference, false);
        }

        BakeTextureBinding addMetallic(ModelExtractor.MaterialData.TextureData reference)
                throws CompileExceptionError {
            return add(reference, true);
        }

        private BakeTextureBinding add(ModelExtractor.MaterialData.TextureData reference, boolean metallic)
                throws CompileExceptionError {
            if (reference == null || !reference.isPresent()) {
                return null;
            }

            // A .lightmap material override is the most explicit source. The
            // model component's per-slot sampler assignment comes next. glTF
            // images are deliberately not used: Defold does not bind them at
            // runtime unless the model component assigns the image resource.
            String path = !reference.getOverridePath().isEmpty()
                    ? reference.getOverridePath()
                    : reference.getComponentPath();
            Map<String, Integer> table = metallic ? metallicIndices : indices;
            Integer textureIndex = table.get(path);
            if (textureIndex == null) {
                textureIndex = textures.size();
                table.put(path, textureIndex);
                textures.add(decode(path, metallic));
            }

            BakeTextureBinding.Builder binding = BakeTextureBinding.newBuilder()
                    .setTexture(textureIndex);
            applySampler(reference, binding);
            return binding.build();
        }

        private void applySampler(
                ModelExtractor.MaterialData.TextureData reference,
                BakeTextureBinding.Builder binding) throws CompileExceptionError {
            if (reference.getComponentMaterial().isEmpty()
                    || reference.getComponentSampler().isEmpty()) {
                return;
            }
            MaterialDesc material = material(reference.getComponentMaterial());
            if (material == null) {
                return;
            }
            for (MaterialDesc.Sampler sampler : material.getSamplersList()) {
                if (!sampler.getName().equals(reference.getComponentSampler())) {
                    continue;
                }
                binding.setWrapU(wrap(sampler.getWrapU()));
                binding.setWrapV(wrap(sampler.getWrapV()));
                return;
            }
        }

        MaterialDesc material(String path) throws CompileExceptionError {
            if (path.isEmpty()) {
                return null;
            }
            if (materials.containsKey(path)) {
                return materials.get(path);
            }
            IResource resource = project.getResource(path);
            if (resource == null || !resource.exists()) {
                return null;
            }
            MaterialDesc.Builder builder = MaterialDesc.newBuilder();
            try {
                ProtoUtil.merge(resource, builder);
            } catch (IOException exception) {
                throw error("Unable to read material '" + path + "': " + exception.getMessage());
            }
            MaterialDesc result = builder.buildPartial();
            materials.put(path, result);
            return result;
        }

        private BakeTexture decode(String path, boolean metallic) throws CompileExceptionError {
            IResource resource = project.getResource(path);
            if (resource == null || !resource.exists()) {
                throw error("Missing model-component texture resource: '" + path + "'");
            }
            BufferedImage image;
            try {
                image = ImageIO.read(new ByteArrayInputStream(resource.getContent()));
            } catch (IOException exception) {
                throw error("Unable to decode model-component texture '" + path + "': "
                        + exception.getMessage());
            }
            if (image == null) {
                throw error("Unable to decode model-component texture '" + path
                        + "'. LB-050 currently supports PNG and JPEG source images");
            }
            int width = image.getWidth();
            int height = image.getHeight();
            if (width <= 0 || height <= 0 || (long) width * height > Integer.MAX_VALUE / 4L) {
                throw error("Texture dimensions are invalid or too large: '" + path + "'");
            }
            byte[] pixels = new byte[width * height * (metallic ? 1 : 4)];
            int offset = 0;
            if (metallic) {
                // getRGB applies a color conversion to gray and color-managed images.
                // Keep data maps linear. Indexed images need palette expansion first.
                boolean indexed = image.getColorModel() instanceof java.awt.image.IndexColorModel;
                int band = image.getColorModel().getNumColorComponents() >= 3 ? 2 : 0;
                int bits = image.getSampleModel().getSampleSize(indexed ? 0 : band);
                if (!indexed && bits != 8 && bits != 16) {
                    throw error("Expected an 8- or 16-bit metallic map: " + path);
                }
                for (int y = 0; y < height; y++) {
                    for (int x = 0; x < width; x++) {
                        int value = indexed ? image.getRGB(x, y) & 255 : image.getRaster().getSample(x, y, band);
                        pixels[offset++] = (byte) (!indexed && bits == 16 ? (value + 128) / 257 : value);
                    }
                }
            } else {
                int[] row = new int[width];
                for (int y = 0; y < height; y++) {
                    image.getRGB(0, y, width, 1, row, 0, width);
                    for (int argb : row) {
                        pixels[offset++] = (byte) (argb >>> 16);
                        pixels[offset++] = (byte) (argb >>> 8);
                        pixels[offset++] = (byte) argb;
                        pixels[offset++] = (byte) (argb >>> 24);
                    }
                }
            }
            return BakeTexture.newBuilder()
                    .setResourcePath(resource.getPath())
                    .setWidth(width)
                    .setHeight(height)
                    .setFormat(metallic ? TextureFormat.TEXTURE_FORMAT_R8 : TextureFormat.TEXTURE_FORMAT_RGBA8)
                    .setPixels(ByteString.copyFrom(pixels))
                    .setSrgb(!metallic)
                    .build();
        }

        private CompileExceptionError error(String message) {
            return new CompileExceptionError(owner, 0, message);
        }
    }

    private static TextureWrapMode wrap(MaterialDesc.WrapMode value) {
        switch (value) {
            case WRAP_MODE_CLAMP_TO_EDGE:
                return TextureWrapMode.TEXTURE_WRAP_MODE_CLAMP_TO_EDGE;
            case WRAP_MODE_MIRRORED_REPEAT:
                return TextureWrapMode.TEXTURE_WRAP_MODE_MIRRORED_REPEAT;
            default:
                return TextureWrapMode.TEXTURE_WRAP_MODE_REPEAT;
        }
    }
}

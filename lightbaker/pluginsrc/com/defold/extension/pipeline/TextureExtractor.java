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
            Integer textureIndex = indices.get(path);
            if (textureIndex == null) {
                textureIndex = textures.size();
                indices.put(path, textureIndex);
                textures.add(decode(path));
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
            IResource materialResource = project.getResource(reference.getComponentMaterial());
            if (materialResource == null || !materialResource.exists()) {
                return;
            }
            MaterialDesc.Builder material = MaterialDesc.newBuilder();
            try {
                ProtoUtil.merge(materialResource, material);
            } catch (IOException exception) {
                throw error("Unable to read material sampler settings from '"
                        + reference.getComponentMaterial() + "': " + exception.getMessage());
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

        private BakeTexture decode(String path) throws CompileExceptionError {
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
            byte[] rgba = new byte[width * height * 4];
            int offset = 0;
            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) {
                    int argb = image.getRGB(x, y);
                    rgba[offset++] = (byte) ((argb >>> 16) & 0xff);
                    rgba[offset++] = (byte) ((argb >>> 8) & 0xff);
                    rgba[offset++] = (byte) (argb & 0xff);
                    rgba[offset++] = (byte) ((argb >>> 24) & 0xff);
                }
            }
            return BakeTexture.newBuilder()
                    .setResourcePath(resource.getPath())
                    .setWidth(width)
                    .setHeight(height)
                    .setFormat(TextureFormat.TEXTURE_FORMAT_RGBA8)
                    .setPixels(ByteString.copyFrom(rgba))
                    .setSrgb(true)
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

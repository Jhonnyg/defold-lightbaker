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

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Base64;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

import com.dynamo.bob.util.MurmurHash;
import com.dynamo.rig.proto.Rig;
import com.fasterxml.jackson.core.JsonParser;
import com.fasterxml.jackson.core.JsonToken;
import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.ArrayNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import com.fasterxml.jackson.databind.util.RawValue;

/**
 * Adds the host's per-placement receiver stream to a generated glTF copy.
 * The authored asset, its material indices and the original collection stay intact.
 * Unknown layouts stay on the spatial path rather than guessing a vertex mapping.
 */
final class SurfaceReceiverMesh {
    private static final ObjectMapper JSON = new ObjectMapper();
    private final ObjectNode document;
    private final List<ObjectNode> attributes = new ArrayList<>();
    private final List<Integer> counts = new ArrayList<>();
    private final int first;
    private int count;

    private SurfaceReceiverMesh(ObjectNode document, int first) {
        this.document = document;
        this.first = first;
    }

    private static String uri(byte[] data) {
        return "data:application/octet-stream;base64," + Base64.getEncoder().encodeToString(data);
    }

    // Retain the original buffer layout, including embedded images, when moving
    // GLB's JSON and BIN chunks into a generated .gltf.
    private static ObjectNode read(byte[] source, boolean binary) throws IOException {
        if (!binary) return (ObjectNode) JSON.readTree(source);
        ByteBuffer data = ByteBuffer.wrap(source).order(ByteOrder.LITTLE_ENDIAN);
        if (data.remaining() < 20 || data.getInt() != 0x46546c67 || data.getInt() != 2 ||
                data.getInt() != source.length) return null;
        int length = data.getInt();
        if (length <= 0 || data.getInt() != 0x4e4f534a || length > data.remaining()) return null;
        ObjectNode doc = (ObjectNode) JSON.readTree(new ByteArrayInputStream(source, data.position(), length));
        data.position(data.position() + length);
        if (data.hasRemaining()) {
            if (data.remaining() < 8) return null;
            int bin = data.getInt();
            if (bin < 0 || data.getInt() != 0x004e4942 || bin != data.remaining()) return null;
            JsonNode first = doc.path("buffers").path(0);
            int bytes = first.path("byteLength").asInt(-1);
            if (first.has("uri") || bytes < 0 || bytes > bin || bin - bytes > 3) return null;
            ((ObjectNode) first).put("uri", uri(java.util.Arrays.copyOfRange(source, data.position(), data.position() + bytes)));
        }
        return doc;
    }

    // Bob hashes the spelling of names in the glTF JSON, including Unicode
    // escapes. Keep those exact tokens when rewriting a mesh so the generated
    // model still has the same node IDs and material slots after reimport.
    private static void preserveNames(ObjectNode doc, byte[] source, boolean binary, Map<Integer, String> nodeNames)
            throws IOException {
        int start = binary ? 20 : 0;
        int size = binary ? ByteBuffer.wrap(source).order(ByteOrder.LITTLE_ENDIAN).getInt(12) : source.length;
        try (JsonParser parser = JSON.getFactory().createParser(new ByteArrayInputStream(source, start, size))) {
            parser.nextToken();
            while (parser.nextToken() == JsonToken.FIELD_NAME) {
                String key = parser.getCurrentName();
                if (parser.nextToken() != JsonToken.START_ARRAY ||
                        !(key.equals("nodes") || key.equals("meshes") || key.equals("materials"))) {
                    parser.skipChildren();
                    continue;
                }
                int index = 0;
                while (parser.nextToken() == JsonToken.START_OBJECT) {
                    while (parser.nextToken() == JsonToken.FIELD_NAME) {
                        boolean name = parser.getCurrentName().equals("name");
                        if (parser.nextToken() != JsonToken.VALUE_STRING || !name) {
                            parser.skipChildren();
                            continue;
                        }
                        int offset = (int) parser.getTokenLocation().getByteOffset();
                        parser.finishToken();
                        int length = (int) parser.getCurrentLocation().getByteOffset() - offset;
                        String literal = new String(source, start + offset, length, StandardCharsets.UTF_8);
                        if (literal.indexOf('\\') >= 0) {
                            ((ObjectNode) doc.path(key).get(index)).putRawValue("name", new RawValue(literal));
                            if (key.equals("nodes")) nodeNames.put(index, literal.substring(1, literal.length() - 1));
                        }
                    }
                    ++index;
                }
            }
        }
    }

    private static boolean usesSecondUV(JsonNode node) {
        if (node.path("texCoord").asInt() == 1) return true;
        for (JsonNode child : node) if (usesSecondUV(child)) return true;
        return false;
    }

    // Preserve relative references when the generated copy is in a new directory.
    private boolean relocate(String mesh, String folder) {
        Path parent = Path.of(mesh.substring(1)).getParent();
        if (parent == null) parent = Path.of("");
        for (String list : List.of("buffers", "images")) {
            for (JsonNode item : document.path(list)) {
                String url = item.path("uri").asText("");
                if (url.isEmpty() || url.startsWith("data:")) continue;
                if (url.indexOf(':') >= 0 || url.startsWith("/") || url.contains("\\")) return false;
                Path target = parent.resolve(url).normalize();
                if (target.startsWith("..")) return false;
                ((ObjectNode) item).put("uri", Path.of(folder).relativize(target).toString().replace('\\', '/'));
            }
        }
        return true;
    }

    static SurfaceReceiverMesh create(ModelExtractor.ModelData model, byte[] source, String folder,
                                      int first, Set<String> replaceUV) throws IOException {
        String path = model.getMeshResourcePath();
        ObjectNode doc = read(source, path.endsWith(".glb"));
        if (doc == null || doc.has("skins") || doc.has("animations") || usesSecondUV(doc.path("materials")) ||
                !doc.path("meshes").isArray() || !doc.path("buffers").isArray() ||
                !doc.path("accessors").isArray() || !doc.path("bufferViews").isArray()) return null;
        SurfaceReceiverMesh result = new SurfaceReceiverMesh(doc, first);
        if (!result.relocate(path, folder)) return null;

        Map<Integer, String> nodeNames = new HashMap<>();
        preserveNames(doc, source, path.endsWith(".glb"), nodeNames);
        Map<Long, ObjectNode> nodes = new HashMap<>();
        for (int i = 0; i < doc.path("nodes").size(); ++i) {
            JsonNode node = doc.path("nodes").get(i);
            if (!node.has("mesh")) continue;
            if (node.has("skin") || node.path("extensions").has("EXT_mesh_gpu_instancing")) return null;
            long id = MurmurHash.hash64(nodeNames.getOrDefault(i, node.path("name").asText("")));
            if (nodes.put(id, (ObjectNode) node) != null) return null;
        }
        if (nodes.size() != model.getMeshSet().getModelsCount()) return null;
        // Bob preserves primitive order inside each model, but its model order
        // need not be the glTF node order. Split shared meshes by node.
        ArrayNode meshes = JSON.createArrayNode();
        for (Rig.Model compiled : model.getMeshSet().getModelsList()) {
            ObjectNode node = nodes.size() == 1 && model.getMeshSet().getModelsCount() == 1
                    ? nodes.values().iterator().next() : nodes.remove(compiled.getId());
            if (node == null) return null;
            JsonNode original = doc.path("meshes").path(node.path("mesh").asInt(-1));
            if (!original.isObject() || original.path("primitives").size() != compiled.getMeshesCount()) return null;
            ObjectNode copy = original.deepCopy();
            node.put("mesh", meshes.size());
            meshes.add(copy);
            int index = 0;
            for (JsonNode primitive : copy.path("primitives")) {
                if (primitive.has("targets") || primitive.has("extensions") || primitive.path("mode").asInt(4) != 4) return null;
                ObjectNode attrs = (ObjectNode) primitive.get("attributes");
                if (attrs == null || !attrs.has("NORMAL") ||
                        (attrs.has("TEXCOORD_1") && !replaceUV.contains(model.getComponentPath()))) return null;
                Rig.Mesh mesh = compiled.getMeshes(index++);
                int count = doc.path("accessors").path(attrs.path("POSITION").asInt(-1)).path("count").asInt();
                if (count < 1 || count * 3L != mesh.getPositionsCount() || count * 3L != mesh.getNormalsCount()) return null;
                result.attributes.add(attrs);
                result.counts.add(count);
                result.count += count;
            }
        }
        if (result.count == 0) return null;
        doc.set("meshes", meshes);
        return result;
    }

    /** Slice the DBR1 stream in Bob's original order and append float32 UV accessors. */
    String generate(ByteBuffer bindings) throws IOException {
        int start = 12 + first * 8;
        byte[] bytes = new byte[count * 8];
        bindings.position(start);
        bindings.get(bytes);
        ArrayNode buffers = (ArrayNode) document.get("buffers");
        ArrayNode views = (ArrayNode) document.get("bufferViews");
        ArrayNode accessors = (ArrayNode) document.get("accessors");
        int buffer = buffers.size();
        buffers.addObject().put("uri", uri(bytes)).put("byteLength", bytes.length);
        int offset = 0;
        for (int i = 0; i < attributes.size(); ++i) {
            int length = counts.get(i);
            attributes.get(i).put("TEXCOORD_1", accessors.size());
            accessors.addObject().put("bufferView", views.size()).put("componentType", 5126)
                    .put("count", length).put("type", "VEC2");
            views.addObject().put("buffer", buffer).put("byteOffset", offset).put("byteLength", length * 8);
            offset += length * 8;
        }
        return JSON.writeValueAsString(document);
    }
}

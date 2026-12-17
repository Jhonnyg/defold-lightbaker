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

#include "gltf_writer.h"

#include <cgltf.h>
#include <dmsdk/dlib/array.h>
#include <dmsdk/dlib/crypt.h>
#include <google/protobuf/struct.pb.h>
#include <google/protobuf/util/json_util.h>
#include <xatlas.h>

#include <algorithm>
#include <float.h>
#include <string>

namespace lightbaker
{
    namespace
    {
        using google::protobuf::Value;
        using google::protobuf::ListValue;

        // Edit the original JSON rather than reconstructing the scene from a
        // flattened mesh. In particular, keep material extensions and images.
        Value& Field(Value& object, const char* name)
        {
            return (*object.mutable_struct_value()->mutable_fields())[name];
        }

        // All buffer views start at a four-byte boundary, including the first
        // view of each source buffer when merging a multi-buffer glTF into GLB.
        uint8_t* Append(dmArray<uint8_t>& bytes, size_t count)
        {
            uint64_t start = (bytes.Size() + 3ULL) & ~3ULL;
            if (start > UINT32_MAX || count > UINT32_MAX - start)
                return 0;
            uint32_t end = (uint32_t)(start + count);
            if (end > bytes.Capacity())
            {
                uint64_t capacity = std::max<uint64_t>(end, bytes.Capacity() * 3ULL / 2);
                bytes.SetCapacity((uint32_t)std::min<uint64_t>(capacity, UINT32_MAX));
            }
            while (bytes.Size() < start)
                bytes.Push(0);
            bytes.SetSize(end);
            return bytes.Begin() + start;
        }

        bool MergeBuffers(const cgltf_data& data, Value& root, dmArray<uint8_t>& bytes)
        {
            ListValue* views = Field(root, "bufferViews").mutable_list_value();
            if ((size_t)views->values_size() != data.buffer_views_count || data.buffers_count > UINT32_MAX)
                return false;
            dmArray<uint32_t> offsets;
            offsets.SetCapacity((uint32_t)data.buffers_count);
            for (size_t i = 0; i < data.buffers_count; ++i)
            {
                const cgltf_buffer& buffer = data.buffers[i];
                uint8_t* dst = Append(bytes, buffer.size);
                if (!dst || !buffer.data)
                    return false;
                memcpy(dst, buffer.data, buffer.size);
                offsets.Push((uint32_t)(dst - bytes.Begin()));
            }
            for (int i = 0; i < views->values_size(); ++i)
            {
                const cgltf_buffer_view& source = data.buffer_views[i];
                size_t buffer_index = cgltf_buffer_index(&data, source.buffer);
                if (buffer_index >= offsets.Size() || source.offset > source.buffer->size ||
                    source.size > source.buffer->size - source.offset)
                    return false;
                // Append checked that the whole buffer fits in a 32-bit GLB.
                uint32_t offset = offsets[(uint32_t)buffer_index] + (uint32_t)source.offset;
                Value& view = *views->mutable_values(i);
                Field(view, "buffer").set_number_value(0);
                Field(view, "byteOffset").set_number_value(offset);
            }
            return true;
        }

        // A shared position accessor may span the entire model. After splitting
        // by primitive only the referenced vertices contribute to these bounds.
        void SetPositionBounds(Value& accessor, const cgltf_accessor& input, const xatlas::Mesh& mesh)
        {
            float low[3] = {FLT_MAX, FLT_MAX, FLT_MAX};
            float high[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
            for (uint32_t i = 0; i < mesh.vertexCount; ++i)
            {
                float p[3];
                cgltf_accessor_read_float(&input, mesh.vertexArray[i].xref, p, 3);
                for (uint32_t k = 0; k < 3; ++k)
                {
                    low[k] = std::min(low[k], p[k]);
                    high[k] = std::max(high[k], p[k]);
                }
            }
            ListValue* minimum = Field(accessor, "min").mutable_list_value();
            ListValue* maximum = Field(accessor, "max").mutable_list_value();
            for (uint32_t k = 0; k < 3; ++k)
            {
                minimum->add_values()->set_number_value(low[k]);
                maximum->add_values()->set_number_value(high[k]);
            }
        }

        // Append an accessor without modifying any old references. Multiple
        // primitives can share the same source vertices but have different seams.
        struct Writer
        {
            dmArray<uint8_t> m_Bytes;
            ListValue*       m_Accessors;
            ListValue*       m_Views;

            uint8_t* Add(Value& index, Value& accessor, uint32_t count, uint32_t stride, bool indices)
            {
                size_t size = (size_t)count * stride;
                uint8_t* dst = Append(m_Bytes, size);
                if (!dst)
                    return 0;

                Field(accessor, "count").set_number_value(count);
                Field(accessor, "byteOffset").set_number_value(0);
                Field(accessor, "bufferView").set_number_value(m_Views->values_size());
                Value& view = *m_Views->add_values();
                Field(view, "buffer").set_number_value(0);
                Field(view, "byteOffset").set_number_value((uint32_t)(dst - m_Bytes.Begin()));
                Field(view, "byteLength").set_number_value((uint32_t)size);
                Field(view, "target").set_number_value(indices ? 34963 : 34962);
                if (!indices)
                    Field(view, "byteStride").set_number_value(stride);

                index.set_number_value(m_Accessors->values_size());
                m_Accessors->add_values()->Swap(&accessor);
                return dst;
            }

            bool WritePrimitive(const cgltf_data& data, const cgltf_primitive& source, Value& primitive,
                                const xatlas::Atlas& atlas, const xatlas::Mesh& mesh)
            {
                Value& attributes = Field(primitive, "attributes");
                for (size_t i = 0; i < source.attributes_count; ++i)
                {
                    const cgltf_attribute& attribute = source.attributes[i];
                    if (strcmp(attribute.name, "TEXCOORD_1") == 0)
                        continue;

                    const cgltf_accessor& input = *attribute.data;
                    Value accessor = m_Accessors->values((int)cgltf_accessor_index(&data, &input));
                    accessor.mutable_struct_value()->mutable_fields()->erase("min");
                    accessor.mutable_struct_value()->mutable_fields()->erase("max");
                    if (attribute.type == cgltf_attribute_type_position)
                        SetPositionBounds(accessor, input, mesh);

                    const uint8_t* src = cgltf_buffer_view_data(input.buffer_view) + input.offset;
                    uint32_t size = (uint32_t)cgltf_calc_size(input.type, input.component_type);
                    uint32_t stride = (size + 3) & ~3u;
                    uint8_t* dst = Add(Field(attributes, attribute.name), accessor, mesh.vertexCount, stride, false);
                    if (!dst)
                        return false;
                    for (uint32_t j = 0; j < mesh.vertexCount; ++j)
                    {
                        uint32_t original = mesh.vertexArray[j].xref;
                        if (original >= input.count)
                            return false;
                        memcpy(dst, src + original * input.stride, size);
                        memset(dst + size, 0, stride - size);
                        dst += stride;
                    }
                }

                Value uv;
                Field(uv, "componentType").set_number_value(5126); // FLOAT
                Field(uv, "type").set_string_value("VEC2");
                uint8_t* dst = Add(Field(attributes, "TEXCOORD_1"), uv, mesh.vertexCount, 2 * sizeof(float), false);
                if (!dst)
                    return false;
                for (uint32_t i = 0; i < mesh.vertexCount; ++i)
                {
                    const float st[] = {mesh.vertexArray[i].uv[0] / atlas.width, mesh.vertexArray[i].uv[1] / atlas.height};
                    memcpy(dst, st, sizeof(st));
                    dst += sizeof(st);
                }

                Value indices;
                Field(indices, "componentType").set_number_value(5125); // UNSIGNED_INT
                Field(indices, "type").set_string_value("SCALAR");
                dst = Add(Field(primitive, "indices"), indices, mesh.indexCount, sizeof(uint32_t), true);
                if (!dst)
                    return false;
                memcpy(dst, mesh.indexArray, sizeof(uint32_t) * mesh.indexCount);
                return true;
            }
        };

        // A protobuf Struct is a hash map. Emit keys in a stable order so
        // regenerating UVs never changes an asset just because the process restarted.
        bool WriteJson(const Value& value, std::string* json)
        {
            if (value.has_struct_value())
            {
                const auto& fields = value.struct_value().fields();
                dmArray<const std::string*> keys;
                keys.SetCapacity((uint32_t)fields.size());
                for (const auto& field : fields)
                    keys.Push(&field.first);
                if (keys.Size() > 1)
                    std::sort(keys.Begin(), keys.End(), [](const auto* a, const auto* b) { return *a < *b; });

                json->push_back('{');
                for (uint32_t i = 0; i < keys.Size(); ++i)
                {
                    if (i)
                        json->push_back(',');
                    Value key;
                    key.set_string_value(*keys[i]);
                    if (!WriteJson(key, json))
                        return false;
                    json->push_back(':');
                    if (!WriteJson(fields.at(*keys[i]), json))
                        return false;
                }
                json->push_back('}');
                return true;
            }
            if (value.has_list_value())
            {
                const ListValue& list = value.list_value();
                json->push_back('[');
                for (int i = 0; i < list.values_size(); ++i)
                {
                    if (i)
                        json->push_back(',');
                    if (!WriteJson(list.values(i), json))
                        return false;
                }
                json->push_back(']');
                return true;
            }
            return google::protobuf::util::MessageToJsonString(value, json).ok();
        }

        bool Save(Value& root, const dmArray<uint8_t>& bytes, const char* path)
        {
            bool binary = HasSuffix(path, ".glb");
            ListValue* buffers = Field(root, "buffers").mutable_list_value();
            buffers->clear_values();
            Value& buffer = *buffers->add_values();
            Field(buffer, "byteLength").set_number_value(bytes.Size());
            if (!binary)
            {
                uint64_t capacity = (bytes.Size() + 2ULL) / 3 * 4 + 1;
                if (capacity > UINT32_MAX)
                    return false;
                dmArray<uint8_t> encoded;
                uint32_t size = (uint32_t)capacity;
                encoded.SetCapacity(size);
                encoded.SetSize(size);
                if (!dmCrypt::Base64Encode(bytes.Begin(), bytes.Size(), encoded.Begin(), &size))
                    return false;
                Value& uri = Field(buffer, "uri");
                uri.set_string_value("data:application/octet-stream;base64,");
                uri.mutable_string_value()->append((const char*)encoded.Begin(), size);
            }

            // Protobuf owns its JSON output string. Geometry stays in dmArray.
            std::string json;
            if (!WriteJson(root, &json))
                return false;
            if (binary)
            {
                while (json.size() % 4)
                    json.push_back(' ');
            }
            uint64_t bin_size = (bytes.Size() + 3ULL) & ~3ULL;
            uint64_t total = 28 + json.size() + bin_size;
            if (binary && total > UINT32_MAX)
                return false;

            FILE* file = fopen(path, "wb");
            if (!file)
                return false;
            bool ok = true;
            if (binary)
            {
                // GLB 2.0 chunks are little-endian on all supported baker hosts.
                const uint32_t header[] = {0x46546c67, 2, (uint32_t)total, (uint32_t)json.size(), 0x4e4f534a};
                ok = fwrite(header, sizeof(header), 1, file) == 1;
            }
            ok = ok && fwrite(json.data(), 1, json.size(), file) == json.size();
            if (binary)
            {
                const uint32_t bin[] = {(uint32_t)bin_size, 0x004e4942};
                const uint32_t zero = 0;
                size_t padding = (size_t)bin_size - bytes.Size();
                ok = ok && fwrite(bin, sizeof(bin), 1, file) == 1 &&
                     fwrite(bytes.Begin(), 1, bytes.Size(), file) == bytes.Size() &&
                     fwrite(&zero, 1, padding, file) == padding;
            }
            return fclose(file) == 0 && ok;
        }
    }

    bool WriteLightmappedGltf(const cgltf_data& data, const xatlas::Atlas& atlas, const char* path, Error* error)
    {
        Value root;
        if (!google::protobuf::util::JsonStringToMessage({data.json, data.json_size}, &root).ok())
        {
            SetError(error, "Cannot read original glTF metadata");
            return false;
        }
        Writer writer;
        writer.m_Accessors = Field(root, "accessors").mutable_list_value();
        writer.m_Views = Field(root, "bufferViews").mutable_list_value();
        ListValue* meshes = Field(root, "meshes").mutable_list_value();
        if ((size_t)meshes->values_size() != data.meshes_count ||
            (size_t)writer.m_Accessors->values_size() != data.accessors_count ||
            !MergeBuffers(data, root, writer.m_Bytes))
        {
            SetError(error, "Cannot merge glTF buffers into a single output file");
            return false;
        }
        uint32_t index = 0;
        for (int i = 0; i < meshes->values_size(); ++i)
        {
            const cgltf_mesh& mesh = data.meshes[i];
            ListValue* primitives = Field(*meshes->mutable_values(i), "primitives").mutable_list_value();
            if ((size_t)primitives->values_size() != mesh.primitives_count)
            {
                SetError(error, "Unexpected primitive count in mesh %d", i);
                return false;
            }
            for (int j = 0; j < primitives->values_size(); ++j)
            {
                if (!writer.WritePrimitive(data, mesh.primitives[j], *primitives->mutable_values(j), atlas, atlas.meshes[index++]))
                {
                    SetError(error, "Cannot remap attributes for mesh %d primitive %d", i, j);
                    return false;
                }
            }
        }
        if (!Save(root, writer.m_Bytes, path))
        {
            SetError(error, "Cannot write generated glTF: %s", path);
            return false;
        }
        return true;
    }
}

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

#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "tiny_gltf.h"

#include "gltf_scene.h"

#include <cfloat>
#include <cstring>
#include <functional>
#include <limits>
#include <sstream>

namespace lightbaker
{
    namespace
    {
        bool SkipImageData(tinygltf::Image*, int, std::string*, std::string*,
                           int, int, const unsigned char*, int, void*)
        {
            return true;
        }

        bool LoadModel(const std::string& path, tinygltf::Model* model, std::string* error)
        {
            tinygltf::TinyGLTF loader;
            loader.SetImageLoader(SkipImageData, nullptr);
            std::string warnings;
            std::string loader_error;
            const bool binary = path.size() >= 4 && path.substr(path.size() - 4) == ".glb";
            const bool loaded = binary
                ? loader.LoadBinaryFromFile(model, &loader_error, &warnings, path)
                : loader.LoadASCIIFromFile(model, &loader_error, &warnings, path);
            if (!loaded)
            {
                *error = loader_error.empty() ? "failed to load glTF: " + path : loader_error;
                return false;
            }
            if (!warnings.empty())
                *error = warnings;
            return true;
        }

        size_t ComponentSize(int component_type)
        {
            switch (component_type)
            {
                case TINYGLTF_COMPONENT_TYPE_BYTE:
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE: return 1;
                case TINYGLTF_COMPONENT_TYPE_SHORT:
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: return 2;
                case TINYGLTF_COMPONENT_TYPE_INT:
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
                case TINYGLTF_COMPONENT_TYPE_FLOAT: return 4;
                case TINYGLTF_COMPONENT_TYPE_DOUBLE: return 8;
                default: return 0;
            }
        }

        size_t ComponentCount(int type)
        {
            switch (type)
            {
                case TINYGLTF_TYPE_SCALAR: return 1;
                case TINYGLTF_TYPE_VEC2: return 2;
                case TINYGLTF_TYPE_VEC3: return 3;
                case TINYGLTF_TYPE_VEC4:
                case TINYGLTF_TYPE_MAT2: return 4;
                case TINYGLTF_TYPE_MAT3: return 9;
                case TINYGLTF_TYPE_MAT4: return 16;
                default: return 0;
            }
        }

        const unsigned char* AccessorElement(const tinygltf::Model& model,
                                             const tinygltf::Accessor& accessor,
                                             size_t index,
                                             size_t* stride)
        {
            if (accessor.bufferView < 0 || static_cast<size_t>(accessor.bufferView) >= model.bufferViews.size())
                return nullptr;
            const tinygltf::BufferView& view = model.bufferViews[accessor.bufferView];
            if (view.buffer < 0 || static_cast<size_t>(view.buffer) >= model.buffers.size())
                return nullptr;
            const size_t packed_stride = ComponentSize(accessor.componentType) * ComponentCount(accessor.type);
            *stride = accessor.ByteStride(view);
            if (*stride == 0)
                *stride = packed_stride;
            const size_t offset = view.byteOffset + accessor.byteOffset + index * *stride;
            const tinygltf::Buffer& buffer = model.buffers[view.buffer];
            if (offset + packed_stride > buffer.data.size())
                return nullptr;
            return buffer.data.data() + offset;
        }

        double ReadComponent(const unsigned char* data, int component_type, bool normalized)
        {
            switch (component_type)
            {
                case TINYGLTF_COMPONENT_TYPE_BYTE:
                {
                    int8_t value;
                    std::memcpy(&value, data, sizeof(value));
                    return normalized ? std::max(-1.0, static_cast<double>(value) / 127.0) : value;
                }
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                {
                    uint8_t value;
                    std::memcpy(&value, data, sizeof(value));
                    return normalized ? static_cast<double>(value) / 255.0 : value;
                }
                case TINYGLTF_COMPONENT_TYPE_SHORT:
                {
                    int16_t value;
                    std::memcpy(&value, data, sizeof(value));
                    return normalized ? std::max(-1.0, static_cast<double>(value) / 32767.0) : value;
                }
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
                {
                    uint16_t value;
                    std::memcpy(&value, data, sizeof(value));
                    return normalized ? static_cast<double>(value) / 65535.0 : value;
                }
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
                {
                    uint32_t value;
                    std::memcpy(&value, data, sizeof(value));
                    return normalized ? static_cast<double>(value) / 4294967295.0 : value;
                }
                case TINYGLTF_COMPONENT_TYPE_FLOAT:
                {
                    float value;
                    std::memcpy(&value, data, sizeof(value));
                    return value;
                }
                case TINYGLTF_COMPONENT_TYPE_DOUBLE:
                {
                    double value;
                    std::memcpy(&value, data, sizeof(value));
                    return value;
                }
                default: return 0.0;
            }
        }

        bool ReadVector(const tinygltf::Model& model, int accessor_index, size_t index,
                        size_t required_components, double* values)
        {
            if (accessor_index < 0 || static_cast<size_t>(accessor_index) >= model.accessors.size())
                return false;
            const tinygltf::Accessor& accessor = model.accessors[accessor_index];
            if (index >= accessor.count || ComponentCount(accessor.type) < required_components || accessor.sparse.isSparse)
                return false;
            size_t stride = 0;
            const unsigned char* data = AccessorElement(model, accessor, index, &stride);
            (void)stride;
            if (!data)
                return false;
            const size_t component_size = ComponentSize(accessor.componentType);
            for (size_t component = 0; component < required_components; ++component)
                values[component] = ReadComponent(data + component * component_size,
                                                  accessor.componentType,
                                                  accessor.normalized);
            return true;
        }

        bool ReadIndex(const tinygltf::Model& model, int accessor_index, size_t index, uint32_t* value)
        {
            double number = 0.0;
            if (!ReadVector(model, accessor_index, index, 1, &number) || number < 0.0 ||
                number > static_cast<double>(std::numeric_limits<uint32_t>::max()))
                return false;
            *value = static_cast<uint32_t>(number);
            return true;
        }

        std::string PrimitiveName(const tinygltf::Node& node, int mesh_index, size_t primitive_index)
        {
            std::ostringstream stream;
            stream << (node.name.empty() ? "node" : node.name)
                   << "/mesh_" << mesh_index << "/primitive_" << primitive_index;
            return stream.str();
        }
    }

    Mat4 Multiply(const Mat4& a, const Mat4& b)
    {
        Mat4 result;
        for (int column = 0; column < 4; ++column)
        {
            for (int row = 0; row < 4; ++row)
            {
                result.m[column * 4 + row] = 0.0f;
                for (int inner = 0; inner < 4; ++inner)
                    result.m[column * 4 + row] += a.m[inner * 4 + row] * b.m[column * 4 + inner];
            }
        }
        return result;
    }

    Mat4 NodeTransform(const std::vector<double>& matrix,
                       const std::vector<double>& translation,
                       const std::vector<double>& rotation,
                       const std::vector<double>& scale)
    {
        Mat4 result;
        if (matrix.size() == 16)
        {
            for (size_t i = 0; i < 16; ++i)
                result.m[i] = static_cast<float>(matrix[i]);
            return result;
        }
        const float tx = translation.size() == 3 ? static_cast<float>(translation[0]) : 0.0f;
        const float ty = translation.size() == 3 ? static_cast<float>(translation[1]) : 0.0f;
        const float tz = translation.size() == 3 ? static_cast<float>(translation[2]) : 0.0f;
        const float sx = scale.size() == 3 ? static_cast<float>(scale[0]) : 1.0f;
        const float sy = scale.size() == 3 ? static_cast<float>(scale[1]) : 1.0f;
        const float sz = scale.size() == 3 ? static_cast<float>(scale[2]) : 1.0f;
        float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
        if (rotation.size() == 4)
        {
            qx = static_cast<float>(rotation[0]);
            qy = static_cast<float>(rotation[1]);
            qz = static_cast<float>(rotation[2]);
            qw = static_cast<float>(rotation[3]);
        }
        const float xx = qx * qx, yy = qy * qy, zz = qz * qz;
        const float xy = qx * qy, xz = qx * qz, yz = qy * qz;
        const float wx = qw * qx, wy = qw * qy, wz = qw * qz;
        result.m[0] = (1.0f - 2.0f * (yy + zz)) * sx;
        result.m[1] = (2.0f * (xy + wz)) * sx;
        result.m[2] = (2.0f * (xz - wy)) * sx;
        result.m[3] = 0.0f;
        result.m[4] = (2.0f * (xy - wz)) * sy;
        result.m[5] = (1.0f - 2.0f * (xx + zz)) * sy;
        result.m[6] = (2.0f * (yz + wx)) * sy;
        result.m[7] = 0.0f;
        result.m[8] = (2.0f * (xz + wy)) * sz;
        result.m[9] = (2.0f * (yz - wx)) * sz;
        result.m[10] = (1.0f - 2.0f * (xx + yy)) * sz;
        result.m[11] = 0.0f;
        result.m[12] = tx;
        result.m[13] = ty;
        result.m[14] = tz;
        result.m[15] = 1.0f;
        return result;
    }

    Vec3 TransformPoint(const Mat4& matrix, const Vec3& point)
    {
        return {
            matrix.m[0] * point.x + matrix.m[4] * point.y + matrix.m[8] * point.z + matrix.m[12],
            matrix.m[1] * point.x + matrix.m[5] * point.y + matrix.m[9] * point.z + matrix.m[13],
            matrix.m[2] * point.x + matrix.m[6] * point.y + matrix.m[10] * point.z + matrix.m[14]
        };
    }

    Vec3 TransformNormal(const Mat4& matrix, const Vec3& normal)
    {
        const Vec3 c0 = {matrix.m[0], matrix.m[1], matrix.m[2]};
        const Vec3 c1 = {matrix.m[4], matrix.m[5], matrix.m[6]};
        const Vec3 c2 = {matrix.m[8], matrix.m[9], matrix.m[10]};
        const Vec3 r0 = Cross(c1, c2);
        const Vec3 r1 = Cross(c2, c0);
        const Vec3 r2 = Cross(c0, c1);
        const float determinant = Dot(c0, r0);
        if (std::abs(determinant) < 1.0e-20f)
            return Normalize(normal);
        return Normalize((r0 * normal.x + r1 * normal.y + r2 * normal.z) / determinant);
    }

    bool LoadGltfScene(const std::string& path,
                       Scene* scene,
                       std::string* error,
                       bool require_lightmap_uv)
    {
        tinygltf::Model model;
        if (!LoadModel(path, &model, error))
            return false;
        scene->triangles.clear();
        scene->materials.clear();
        scene->textures.clear();
        for (const tinygltf::Material& input : model.materials)
        {
            Material material;
            const std::vector<double>& color = input.pbrMetallicRoughness.baseColorFactor;
            if (color.size() >= 3)
                material.base_color = {
                    static_cast<float>(color[0]),
                    static_cast<float>(color[1]),
                    static_cast<float>(color[2]),
                    color.size() >= 4 ? static_cast<float>(color[3]) : 1.0f
                };
            if (input.emissiveFactor.size() >= 3)
                material.emissive = {static_cast<float>(input.emissiveFactor[0]), static_cast<float>(input.emissiveFactor[1]), static_cast<float>(input.emissiveFactor[2])};
            material.double_sided = input.doubleSided;
            scene->materials.push_back(material);
        }
        if (scene->materials.empty())
            scene->materials.push_back(Material{});

        Vec3 bounds_min = {FLT_MAX, FLT_MAX, FLT_MAX};
        Vec3 bounds_max = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
        const int scene_index = model.defaultScene >= 0 ? model.defaultScene : (model.scenes.empty() ? -1 : 0);
        if (scene_index < 0)
        {
            *error = "glTF has no scene";
            return false;
        }

        std::function<bool(int, const Mat4&)> visit;
        visit = [&](int node_index, const Mat4& parent) -> bool {
            if (node_index < 0 || static_cast<size_t>(node_index) >= model.nodes.size())
            {
                *error = "node index out of range";
                return false;
            }
            const tinygltf::Node& node = model.nodes[node_index];
            if (node.skin >= 0)
            {
                *error = "only static meshes can be baked. Exclude the skinned node: " + node.name;
                return false;
            }
            const Mat4 world = Multiply(parent, NodeTransform(node.matrix, node.translation, node.rotation, node.scale));
            if (node.mesh >= 0)
            {
                if (static_cast<size_t>(node.mesh) >= model.meshes.size())
                {
                    *error = "mesh index out of range";
                    return false;
                }
                const tinygltf::Mesh& mesh = model.meshes[node.mesh];
                for (size_t primitive_index = 0; primitive_index < mesh.primitives.size(); ++primitive_index)
                {
                    const tinygltf::Primitive& primitive = mesh.primitives[primitive_index];
                    if (primitive.mode != TINYGLTF_MODE_TRIANGLES && primitive.mode != -1)
                    {
                        *error = "non-triangle primitive is unsupported: " + PrimitiveName(node, node.mesh, primitive_index);
                        return false;
                    }
                    const auto position_it = primitive.attributes.find("POSITION");
                    const auto uv_it = primitive.attributes.find("TEXCOORD_1");
                    const auto normal_it = primitive.attributes.find("NORMAL");
                    if (position_it == primitive.attributes.end() ||
                        (require_lightmap_uv && uv_it == primitive.attributes.end()))
                    {
                        *error = require_lightmap_uv
                            ? "primitive is missing POSITION or TEXCOORD_1: " +
                                PrimitiveName(node, node.mesh, primitive_index)
                            : "primitive is missing POSITION: " +
                                PrimitiveName(node, node.mesh, primitive_index);
                        return false;
                    }
                    if (primitive.indices < 0 || static_cast<size_t>(primitive.indices) >= model.accessors.size())
                    {
                        *error = "non-indexed primitive is unsupported: " + PrimitiveName(node, node.mesh, primitive_index);
                        return false;
                    }
                    const tinygltf::Accessor& index_accessor = model.accessors[primitive.indices];
                    if (index_accessor.count % 3 != 0)
                    {
                        *error = "triangle index count is not divisible by three";
                        return false;
                    }
                    for (size_t index = 0; index < index_accessor.count; index += 3)
                    {
                        Triangle triangle;
                        triangle.material = primitive.material >= 0 && static_cast<size_t>(primitive.material) < scene->materials.size()
                            ? static_cast<uint32_t>(primitive.material) : 0;
                        triangle.source = PrimitiveName(node, node.mesh, primitive_index);
                        const bool has_normals = normal_it != primitive.attributes.end();
                        for (size_t corner = 0; corner < 3; ++corner)
                        {
                            uint32_t vertex_index = 0;
                            double position[3] = {};
                            double uv[2] = {};
                            double normal[3] = {};
                            if (!ReadIndex(model, primitive.indices, index + corner, &vertex_index) ||
                                !ReadVector(model, position_it->second, vertex_index, 3, position) ||
                                (uv_it != primitive.attributes.end() &&
                                 !ReadVector(model, uv_it->second, vertex_index, 2, uv)) ||
                                (has_normals && !ReadVector(model, normal_it->second, vertex_index, 3, normal)))
                            {
                                *error = "invalid accessor data in " + triangle.source;
                                return false;
                            }
                            triangle.position[corner] = TransformPoint(world, {
                                static_cast<float>(position[0]),
                                static_cast<float>(position[1]),
                                static_cast<float>(position[2])
                            });
                            if (uv_it != primitive.attributes.end())
                            {
                                triangle.lightmap_uv[corner] = {
                                    static_cast<float>(uv[0]), static_cast<float>(uv[1])};
                            }
                            if (has_normals)
                            {
                                triangle.normal[corner] = TransformNormal(world, {
                                    static_cast<float>(normal[0]),
                                    static_cast<float>(normal[1]),
                                    static_cast<float>(normal[2])
                                });
                            }
                            bounds_min.x = std::min(bounds_min.x, triangle.position[corner].x);
                            bounds_min.y = std::min(bounds_min.y, triangle.position[corner].y);
                            bounds_min.z = std::min(bounds_min.z, triangle.position[corner].z);
                            bounds_max.x = std::max(bounds_max.x, triangle.position[corner].x);
                            bounds_max.y = std::max(bounds_max.y, triangle.position[corner].y);
                            bounds_max.z = std::max(bounds_max.z, triangle.position[corner].z);
                        }
                        if (!has_normals)
                        {
                            const Vec3 face_normal = Normalize(Cross(triangle.position[1] - triangle.position[0],
                                                                    triangle.position[2] - triangle.position[0]));
                            triangle.normal[0] = triangle.normal[1] = triangle.normal[2] = face_normal;
                        }
                        scene->triangles.push_back(triangle);
                    }
                }
            }
            for (int child : node.children)
            {
                if (!visit(child, world))
                    return false;
            }
            return true;
        };

        const Mat4 identity;
        for (int root_node : model.scenes[scene_index].nodes)
        {
            if (!visit(root_node, identity))
                return false;
        }
        if (scene->triangles.empty())
        {
            *error = "glTF scene contains no bakeable triangles";
            return false;
        }
        scene->bounds_min = bounds_min;
        scene->bounds_max = bounds_max;
        return true;
    }
}

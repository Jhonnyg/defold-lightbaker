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

#include "gltf_scene.h"

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <cfloat>
#include <dmsdk/dlib/array.h>

namespace lightbaker
{
    GltfDocument::~GltfDocument()
    {
        cgltf_free(m_Data);
    }

    bool GltfDocument::Load(const char* path, Error* error)
    {
        cgltf_free(m_Data);
        m_Data = 0;
        cgltf_options options = {};
        cgltf_result result = cgltf_parse_file(&options, path, &m_Data);
        if (result != cgltf_result_success)
        {
            SetError(error, "Cannot parse glTF %s (cgltf error %d)", path, int(result));
            return false;
        }

        // These views need Bob's decompression step. Never treat compressed
        // data or a missing fallback buffer as raw vertex bytes.
        for (size_t i = 0; i < m_Data->buffer_views_count; ++i)
        {
            const cgltf_buffer_view& view = m_Data->buffer_views[i];
            if (view.has_meshopt_compression || !view.buffer ||
                view.offset > view.buffer->size || view.size > view.buffer->size - view.offset)
            {
                SetError(error, "Expected an uncompressed, valid buffer view at index %zu", i);
                return false;
            }
        }
        for (size_t i = 0; i < m_Data->accessors_count; ++i)
        {
            const cgltf_accessor& a = m_Data->accessors[i];
            size_t size = cgltf_calc_size(a.type, a.component_type);
            size_t alignment = cgltf_component_size(a.component_type);
            if (!size || !alignment || a.is_sparse || !a.buffer_view || !a.count || a.count > UINT32_MAX ||
                a.stride < size || a.stride % alignment || a.offset % alignment || a.buffer_view->offset % alignment ||
                a.offset > a.buffer_view->size || size > a.buffer_view->size - a.offset ||
                a.count - 1 > (a.buffer_view->size - a.offset - size) / a.stride)
            {
                SetError(error, "Expected a dense, in-bounds glTF accessor at index %zu", i);
                return false;
            }
        }
        for (size_t i = 0; i < m_Data->meshes_count; ++i)
        {
            const cgltf_mesh& mesh = m_Data->meshes[i];
            for (size_t j = 0; j < mesh.primitives_count; ++j)
            {
                const cgltf_primitive& p = mesh.primitives[j];
                if (p.type != cgltf_primitive_type_triangles || p.has_draco_mesh_compression ||
                    !p.indices || p.indices->count % 3 || p.targets_count)
                {
                    SetError(error, "Expected static, uncompressed indexed triangles in mesh %zu primitive %zu", i, j);
                    return false;
                }
            }
        }

        result = cgltf_load_buffers(&options, m_Data, path);
        if (result == cgltf_result_success)
            result = cgltf_validate(m_Data);
        if (result != cgltf_result_success)
        {
            SetError(error, "Cannot resolve or validate glTF buffers for %s (cgltf error %d)", path, int(result));
            return false;
        }
        return true;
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

    static bool AddMesh(const cgltf_data* data, const cgltf_mesh& mesh, const Mat4& world,
                        bool require_uv, Scene* scene, Error* error)
    {
        for (size_t i = 0; i < mesh.primitives_count; ++i)
        {
            const cgltf_primitive& primitive = mesh.primitives[i];
            const cgltf_accessor* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
            const cgltf_accessor* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
            const cgltf_accessor* uv = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 1);
            if (!positions || positions->type != cgltf_type_vec3 || (normals && normals->type != cgltf_type_vec3) ||
                (require_uv && !uv) || (uv && uv->type != cgltf_type_vec2))
            {
                SetError(error, "Invalid POSITION, NORMAL or TEXCOORD_1 in mesh %zu primitive %zu",
                         cgltf_mesh_index(data, &mesh), i);
                return false;
            }

            for (size_t j = 0; j < primitive.indices->count; j += 3)
            {
                Triangle triangle;
                triangle.material = primitive.material ? (uint32_t)cgltf_material_index(data, primitive.material) : 0;
                for (uint32_t k = 0; k < 3; ++k)
                {
                    size_t index = cgltf_accessor_read_index(primitive.indices, j + k);
                    float p[3], n[3], st[2];
                    if (index >= positions->count || !cgltf_accessor_read_float(positions, index, p, 3) ||
                        (normals && !cgltf_accessor_read_float(normals, index, n, 3)) ||
                        (uv && !cgltf_accessor_read_float(uv, index, st, 2)))
                    {
                        SetError(error, "Cannot read vertex %zu in primitive %zu", index, i);
                        return false;
                    }
                    Vec3 point = TransformPoint(world, {p[0], p[1], p[2]});
                    triangle.position[k] = point;
                    if (uv)
                        triangle.lightmap_uv[k] = {st[0], st[1]};
                    if (normals)
                        triangle.normal[k] = TransformNormal(world, {n[0], n[1], n[2]});
                    Vec3& low = scene->bounds_min;
                    Vec3& high = scene->bounds_max;
                    low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
                    high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
                }
                if (!normals)
                {
                    Vec3 face = Normalize(Cross(triangle.position[1] - triangle.position[0],
                                                triangle.position[2] - triangle.position[0]));
                    triangle.normal[0] = triangle.normal[1] = triangle.normal[2] = face;
                }
                scene->triangles.push_back(triangle);
            }
        }
        return true;
    }

    bool LoadGltfScene(const char* path, Scene* scene, Error* error, bool require_lightmap_uv)
    {
        GltfDocument document;
        if (!document.Load(path, error))
            return false;

        const cgltf_data* data = document.m_Data;
        if (!data->scenes_count || data->nodes_count > UINT32_MAX)
        {
            SetError(error, "Expected a glTF scene with a valid node count");
            return false;
        }

        scene->triangles.clear();
        scene->materials.clear();
        scene->textures.clear();
        scene->bounds_min = {FLT_MAX, FLT_MAX, FLT_MAX};
        scene->bounds_max = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (size_t i = 0; i < data->materials_count; ++i)
        {
            const cgltf_material& input = data->materials[i];
            const float* color = input.pbr_metallic_roughness.base_color_factor;
            Material material;
            material.base_color = {color[0], color[1], color[2], color[3]};
            material.emissive = {input.emissive_factor[0], input.emissive_factor[1], input.emissive_factor[2]};
            material.double_sided = input.double_sided;
            scene->materials.push_back(material);
        }
        if (scene->materials.empty())
            scene->materials.push_back(Material{});

        const cgltf_scene* active = data->scene ? data->scene : data->scenes;
        dmArray<const cgltf_node*> pending;
        if (active->nodes_count > data->nodes_count)
        {
            SetError(error, "Invalid glTF root nodes");
            return false;
        }
        pending.SetCapacity((uint32_t)data->nodes_count);
        // Keep source order so triangle IDs and seeded bakes remain stable.
        for (size_t i = active->nodes_count; i; --i)
            pending.Push(active->nodes[i - 1]);
        while (!pending.Empty())
        {
            const cgltf_node* node = pending.Back();
            pending.Pop();
            if (node->skin)
            {
                SetError(error, "Exclude skinned nodes from static bakes");
                return false;
            }
            if (node->mesh)
            {
                Mat4 world;
                cgltf_node_transform_world(node, world.m);
                if (!AddMesh(data, *node->mesh, world, require_lightmap_uv, scene, error))
                    return false;
            }
            if (node->children_count > pending.Capacity() - pending.Size())
            {
                SetError(error, "Invalid glTF node hierarchy");
                return false;
            }
            for (size_t i = node->children_count; i; --i)
                pending.Push(node->children[i - 1]);
        }
        if (scene->triangles.empty())
        {
            SetError(error, "glTF scene contains no bakeable triangles");
            return false;
        }
        return true;
    }
}

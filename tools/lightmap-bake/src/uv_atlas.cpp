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

#include "uv_atlas.h"
#include "gltf_scene.h"
#include "gltf_writer.h"

#include <cgltf.h>
#include <dmsdk/dlib/array.h>
#include <xatlas.h>

namespace lightbaker
{
    namespace
    {
        bool AddPrimitive(xatlas::Atlas* atlas, const cgltf_primitive& primitive, Error* error)
        {
            const cgltf_accessor* position = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
            if (!position || position->type != cgltf_type_vec3 ||
                position->component_type != cgltf_component_type_r_32f || position->count > UINT32_MAX / 3)
            {
                SetError(error, "xatlas requires float POSITION data");
                return false;
            }
            dmArray<float> positions;
            positions.SetCapacity((uint32_t)position->count * 3);
            positions.SetSize(positions.Capacity());
            if (cgltf_accessor_unpack_floats(position, positions.Begin(), positions.Size()) != positions.Size())
            {
                SetError(error, "Cannot read glTF positions");
                return false;
            }

            // Reject non-finite coordinates before chart generation.
            for (uint32_t i = 0; i < positions.Size(); ++i)
            {
                if (!std::isfinite(positions[i]))
                {
                    SetError(error, "Non-finite glTF position");
                    return false;
                }
            }

            // Almost collinear triangles can break chart generation.
            dmArray<uint32_t> indices;
            indices.SetCapacity((uint32_t)primitive.indices->count);
            for (size_t i = 0; i < primitive.indices->count; i += 3)
            {
                uint32_t ia = (uint32_t)cgltf_accessor_read_index(primitive.indices, i);
                uint32_t ib = (uint32_t)cgltf_accessor_read_index(primitive.indices, i + 1);
                uint32_t ic = (uint32_t)cgltf_accessor_read_index(primitive.indices, i + 2);
                const float* a = positions.Begin() + ia * 3;
                const float* b = positions.Begin() + ib * 3;
                const float* c = positions.Begin() + ic * 3;
                const double abx = static_cast<double>(b[0]) - a[0];
                const double aby = static_cast<double>(b[1]) - a[1];
                const double abz = static_cast<double>(b[2]) - a[2];
                const double acx = static_cast<double>(c[0]) - a[0];
                const double acy = static_cast<double>(c[1]) - a[1];
                const double acz = static_cast<double>(c[2]) - a[2];
                const double bcx = static_cast<double>(c[0]) - b[0];
                const double bcy = static_cast<double>(c[1]) - b[1];
                const double bcz = static_cast<double>(c[2]) - b[2];
                const double cross_x = aby * acz - abz * acy;
                const double cross_y = abz * acx - abx * acz;
                const double cross_z = abx * acy - aby * acx;
                const double cross_squared = cross_x * cross_x + cross_y * cross_y + cross_z * cross_z;
                const double ab_squared = abx * abx + aby * aby + abz * abz;
                const double ac_squared = acx * acx + acy * acy + acz * acz;
                const double bc_squared = bcx * bcx + bcy * bcy + bcz * bcz;
                const double longest_edge_squared = std::max({ab_squared, ac_squared, bc_squared});
                if (longest_edge_squared == 0.0 ||
                    cross_squared <= longest_edge_squared * longest_edge_squared * 1.0e-12)
                {
                    continue;
                }
                indices.Push(ia);
                indices.Push(ib);
                indices.Push(ic);
            }
            if (indices.Empty())
            {
                SetError(error, "xatlas input primitive contains no non-degenerate triangles");
                return false;
            }

            // AddMesh copies both arrays. Release them before reading the next primitive.
            xatlas::MeshDecl mesh;
            mesh.vertexPositionData = positions.Begin();
            mesh.vertexCount = (uint32_t)position->count;
            mesh.vertexPositionStride = sizeof(float) * 3;
            mesh.indexData = indices.Begin();
            mesh.indexCount = indices.Size();
            mesh.indexFormat = xatlas::IndexFormat::UInt32;
            xatlas::AddMeshError status = xatlas::AddMesh(atlas, mesh);
            if (status != xatlas::AddMeshError::Success)
            {
                SetError(error, "xatlas rejected primitive: %s", xatlas::StringForEnum(status));
                return false;
            }
            return true;
        }

        float Edge(float ax, float ay, float bx, float by, float px, float py)
        {
            return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
        }

        bool Pack(xatlas::Atlas* atlas, const cgltf_data& data, uint32_t resolution, uint32_t padding, Error* error)
        {
            size_t count = 0;
            for (size_t i = 0; i < data.meshes_count; ++i)
            {
                const cgltf_mesh& mesh = data.meshes[i];
                for (size_t j = 0; j < mesh.primitives_count; ++j)
                {
                    if (!AddPrimitive(atlas, mesh.primitives[j], error))
                        return false;
                    ++count;
                }
            }
            if (!count)
            {
                SetError(error, "glTF contains no triangle primitives");
                return false;
            }
            xatlas::PackOptions pack;
            pack.resolution = resolution;
            pack.padding = padding;
            xatlas::Generate(atlas, xatlas::ChartOptions(), pack);
            if (atlas->atlasCount != 1 || atlas->meshCount != count || !atlas->width || !atlas->height)
            {
                SetError(error, "xatlas could not fit the scene into one atlas");
                return false;
            }
            return true;
        }
    }

    bool GenerateLightmapUvs(const char* input_path, const char* output_path,
                             uint32_t resolution, uint32_t padding, Error* error)
    {
        if (!resolution || resolution > 16384 || padding > (resolution - 1) / 2)
        {
            SetError(error, "Choose an atlas resolution from 1 to 16384 and leave room for padding");
            return false;
        }
        GltfDocument document;
        if (!document.Load(input_path, error))
            return false;
        if (document.m_Data->skins_count)
        {
            SetError(error, "Generate lightmap UVs on a static model without skins");
            return false;
        }
        xatlas::Atlas* atlas = xatlas::Create();
        bool written = Pack(atlas, *document.m_Data, resolution, padding, error) &&
                       WriteLightmappedGltf(*document.m_Data, *atlas, output_path, error);
        xatlas::Destroy(atlas);
        return written;
    }

    bool ValidateLightmapUvs(const char* path, uint32_t resolution, UvValidationResult* result, Error* error)
    {
        if (!resolution || resolution > 16384)
        {
            SetError(error, "Choose a UV validation resolution from 1 to 16384");
            return false;
        }
        GltfDocument document;
        if (!document.Load(path, error))
            return false;
        const cgltf_data& model = *document.m_Data;
        *result = UvValidationResult{};
        dmArray<int32_t> coverage;
        coverage.SetCapacity(resolution * resolution);
        coverage.SetSize(coverage.Capacity());
        std::fill(coverage.Begin(), coverage.End(), -1);
        int32_t triangle_id = 0;
        for (size_t mesh_index = 0; mesh_index < model.meshes_count; ++mesh_index)
        {
            const cgltf_mesh& mesh = model.meshes[mesh_index];
            for (size_t primitive_index = 0; primitive_index < mesh.primitives_count; ++primitive_index)
            {
                const cgltf_primitive& primitive = mesh.primitives[primitive_index];
                ++result->primitive_count;
                const cgltf_accessor* uv = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 1);
                if (!uv)
                {
                    ++result->missing_uv_primitives;
                    if (!result->first_issue[0])
                        snprintf(result->first_issue, sizeof(result->first_issue),
                                 "mesh %zu primitive %zu is missing TEXCOORD_1", mesh_index, primitive_index);
                    continue;
                }
                for (size_t index = 0; index < primitive.indices->count; index += 3, ++triangle_id)
                {
                    float st[3][2];
                    for (size_t j = 0; j < 3; ++j)
                    {
                        size_t vertex = cgltf_accessor_read_index(primitive.indices, index + j);
                        if (uv->type != cgltf_type_vec2 || !cgltf_accessor_read_float(uv, vertex, st[j], 2) ||
                            !(st[j][0] >= 0 && st[j][0] <= 1 && st[j][1] >= 0 && st[j][1] <= 1))
                        {
                            SetError(error, "Invalid lightmap UV at vertex %zu in mesh %zu", vertex, mesh_index);
                            return false;
                        }
                    }
                    const float ax = st[0][0] * resolution, ay = st[0][1] * resolution;
                    const float bx = st[1][0] * resolution, by = st[1][1] * resolution;
                    const float cx = st[2][0] * resolution, cy = st[2][1] * resolution;
                    const float area = Edge(ax, ay, bx, by, cx, cy);
                    if (std::abs(area) < 1.0e-6f)
                    {
                        ++result->degenerate_triangles;
                        if (!result->first_issue[0])
                        {
                            snprintf(result->first_issue, sizeof(result->first_issue),
                            "mesh %zu primitive %zu triangle %zu has zero-area lightmap UVs", size_t(mesh_index), size_t(primitive_index), size_t(index / 3));
                        }
                        continue;
                    }
                    const int min_x = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}))));
                    const int max_x = std::min(static_cast<int>(resolution) - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx}))));
                    const int min_y = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}))));
                    const int max_y = std::min(static_cast<int>(resolution) - 1, static_cast<int>(std::ceil(std::max({ay, by, cy}))));
                    for (int y = min_y; y <= max_y; ++y)
                    {
                        for (int x = min_x; x <= max_x; ++x)
                        {
                            const float px = x + 0.5f, py = y + 0.5f;
                            const float e0 = Edge(ax, ay, bx, by, px, py);
                            const float e1 = Edge(bx, by, cx, cy, px, py);
                            const float e2 = Edge(cx, cy, ax, ay, px, py);
                            // Exclude triangle boundaries from overlap ownership.
                            // Adjacent triangles in one chart intentionally share
                            // edges, and a texel center can land exactly on one.
                            // Scale the tolerance with triangle area because
                            // edge-function values are not normalized.
                            const float edge_epsilon = std::max(1.0e-5f, std::abs(area) * 1.0e-4f);
                            if ((e0 > edge_epsilon && e1 > edge_epsilon && e2 > edge_epsilon) ||
                                (e0 < -edge_epsilon && e1 < -edge_epsilon && e2 < -edge_epsilon))
                            {
                                int32_t& cell = coverage[y * resolution + x];
                                if (cell >= 0 && cell != triangle_id)
                                {
                                    ++result->overlap_cells;
                                    if (!result->first_issue[0])
                                    {
                                        snprintf(result->first_issue, sizeof(result->first_issue),
                                        "mesh %zu primitive %zu overlaps another triangle at texel %d,%d", size_t(mesh_index), size_t(primitive_index), int(x), int(y));
                                    }
                                    cell = -2;
                                }
                                else if (cell == -1)
                                {
                                    cell = triangle_id;
                                }
                            }
                        }
                    }
                }
            }
        }
        return true;
    }
}

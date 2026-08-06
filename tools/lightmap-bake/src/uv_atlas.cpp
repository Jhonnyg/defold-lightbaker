#include "uv_atlas.h"

#include "tiny_gltf.h"
#include "xatlas.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <vector>

namespace lightbaker
{
    namespace
    {
        struct InputPrimitive
        {
            size_t mesh_index = 0;
            size_t primitive_index = 0;
            std::vector<float> positions;
            std::vector<uint32_t> indices;
        };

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

        const unsigned char* Element(const tinygltf::Model& model,
                                     const tinygltf::Accessor& accessor,
                                     size_t index,
                                     size_t* packed_size)
        {
            if (accessor.bufferView < 0 || static_cast<size_t>(accessor.bufferView) >= model.bufferViews.size())
                return nullptr;
            const tinygltf::BufferView& view = model.bufferViews[accessor.bufferView];
            if (view.buffer < 0 || static_cast<size_t>(view.buffer) >= model.buffers.size() || accessor.sparse.isSparse)
                return nullptr;
            *packed_size = ComponentSize(accessor.componentType) * ComponentCount(accessor.type);
            size_t stride = accessor.ByteStride(view);
            if (stride == 0)
                stride = *packed_size;
            const size_t offset = view.byteOffset + accessor.byteOffset + index * stride;
            const tinygltf::Buffer& buffer = model.buffers[view.buffer];
            return offset + *packed_size <= buffer.data.size() ? buffer.data.data() + offset : nullptr;
        }

        bool ReadIndices(const tinygltf::Model& model, int accessor_index, std::vector<uint32_t>* indices)
        {
            if (accessor_index < 0 || static_cast<size_t>(accessor_index) >= model.accessors.size())
                return false;
            const tinygltf::Accessor& accessor = model.accessors[accessor_index];
            if (accessor.type != TINYGLTF_TYPE_SCALAR)
                return false;
            indices->resize(accessor.count);
            for (size_t i = 0; i < accessor.count; ++i)
            {
                size_t size = 0;
                const unsigned char* data = Element(model, accessor, i, &size);
                if (!data)
                    return false;
                switch (accessor.componentType)
                {
                    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                        (*indices)[i] = *data;
                        break;
                    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
                    {
                        uint16_t value;
                        std::memcpy(&value, data, sizeof(value));
                        (*indices)[i] = value;
                        break;
                    }
                    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
                        std::memcpy(&(*indices)[i], data, sizeof(uint32_t));
                        break;
                    default:
                        return false;
                }
            }
            return true;
        }

        bool ReadFloatAttribute(const tinygltf::Model& model, int accessor_index,
                                size_t components, std::vector<float>* values)
        {
            if (accessor_index < 0 || static_cast<size_t>(accessor_index) >= model.accessors.size())
                return false;
            const tinygltf::Accessor& accessor = model.accessors[accessor_index];
            if (accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT ||
                ComponentCount(accessor.type) < components)
                return false;
            values->resize(accessor.count * components);
            for (size_t i = 0; i < accessor.count; ++i)
            {
                size_t size = 0;
                const unsigned char* data = Element(model, accessor, i, &size);
                if (!data)
                    return false;
                std::memcpy(values->data() + i * components, data, components * sizeof(float));
            }
            return true;
        }

        bool RemoveDegenerateTriangles(InputPrimitive* primitive, std::string* error)
        {
            std::vector<uint32_t> filtered;
            filtered.reserve(primitive->indices.size());
            const size_t vertex_count = primitive->positions.size() / 3;
            for (size_t index = 0; index < primitive->indices.size(); index += 3)
            {
                const uint32_t ia = primitive->indices[index + 0];
                const uint32_t ib = primitive->indices[index + 1];
                const uint32_t ic = primitive->indices[index + 2];
                if (ia >= vertex_count || ib >= vertex_count || ic >= vertex_count)
                {
                    *error = "xatlas input contains an out-of-range index";
                    return false;
                }
                const float* a = primitive->positions.data() + ia * 3;
                const float* b = primitive->positions.data() + ib * 3;
                const float* c = primitive->positions.data() + ic * 3;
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
                filtered.push_back(ia);
                filtered.push_back(ib);
                filtered.push_back(ic);
            }
            if (filtered.empty())
            {
                *error = "xatlas input primitive contains no non-degenerate triangles";
                return false;
            }
            primitive->indices = std::move(filtered);
            return true;
        }

        size_t AlignBuffer(tinygltf::Buffer* buffer, size_t alignment)
        {
            while (buffer->data.size() % alignment != 0)
                buffer->data.push_back(0);
            return buffer->data.size();
        }

        int AppendRawAccessor(tinygltf::Model* model,
                              const tinygltf::Accessor& source,
                              const std::vector<uint32_t>& vertex_xrefs)
        {
            tinygltf::Buffer& buffer = model->buffers[0];
            const size_t offset = AlignBuffer(&buffer, 4);
            const size_t element_size = ComponentSize(source.componentType) * ComponentCount(source.type);
            for (uint32_t xref : vertex_xrefs)
            {
                size_t source_size = 0;
                const unsigned char* data = Element(*model, source, xref, &source_size);
                if (!data || source_size != element_size)
                    return -1;
                buffer.data.insert(buffer.data.end(), data, data + element_size);
            }
            tinygltf::BufferView view;
            view.buffer = 0;
            view.byteOffset = offset;
            view.byteLength = vertex_xrefs.size() * element_size;
            model->bufferViews.push_back(view);
            tinygltf::Accessor accessor;
            accessor.bufferView = static_cast<int>(model->bufferViews.size() - 1);
            accessor.byteOffset = 0;
            accessor.componentType = source.componentType;
            accessor.normalized = source.normalized;
            accessor.count = vertex_xrefs.size();
            accessor.type = source.type;
            accessor.minValues = source.minValues;
            accessor.maxValues = source.maxValues;
            model->accessors.push_back(accessor);
            return static_cast<int>(model->accessors.size() - 1);
        }

        int AppendFloat2Accessor(tinygltf::Model* model, const std::vector<float>& values)
        {
            if (values.size() < 2 || values.size() % 2 != 0)
                return -1;
            tinygltf::Buffer& buffer = model->buffers[0];
            const size_t offset = AlignBuffer(&buffer, 4);
            const unsigned char* bytes = reinterpret_cast<const unsigned char*>(values.data());
            buffer.data.insert(buffer.data.end(), bytes, bytes + values.size() * sizeof(float));
            tinygltf::BufferView view;
            view.buffer = 0;
            view.byteOffset = offset;
            view.byteLength = values.size() * sizeof(float);
            model->bufferViews.push_back(view);
            tinygltf::Accessor accessor;
            accessor.bufferView = static_cast<int>(model->bufferViews.size() - 1);
            accessor.componentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
            accessor.count = values.size() / 2;
            accessor.type = TINYGLTF_TYPE_VEC2;
            // Defold runs the Khronos glTF validator before importing a model.
            // Accessor bounds must describe the observed values exactly; the
            // normalized atlas domain [0,1] is not a valid substitute when
            // padding means no vertex reaches an edge.
            double minimum_u = values[0];
            double minimum_v = values[1];
            double maximum_u = values[0];
            double maximum_v = values[1];
            for (size_t index = 2; index < values.size(); index += 2)
            {
                minimum_u = std::min(minimum_u, static_cast<double>(values[index]));
                minimum_v = std::min(minimum_v, static_cast<double>(values[index + 1]));
                maximum_u = std::max(maximum_u, static_cast<double>(values[index]));
                maximum_v = std::max(maximum_v, static_cast<double>(values[index + 1]));
            }
            accessor.minValues = {minimum_u, minimum_v};
            accessor.maxValues = {maximum_u, maximum_v};
            model->accessors.push_back(accessor);
            return static_cast<int>(model->accessors.size() - 1);
        }

        int AppendIndexAccessor(tinygltf::Model* model, const uint32_t* indices, size_t count)
        {
            tinygltf::Buffer& buffer = model->buffers[0];
            const size_t offset = AlignBuffer(&buffer, 4);
            const unsigned char* bytes = reinterpret_cast<const unsigned char*>(indices);
            buffer.data.insert(buffer.data.end(), bytes, bytes + count * sizeof(uint32_t));
            tinygltf::BufferView view;
            view.buffer = 0;
            view.byteOffset = offset;
            view.byteLength = count * sizeof(uint32_t);
            view.target = TINYGLTF_TARGET_ELEMENT_ARRAY_BUFFER;
            model->bufferViews.push_back(view);
            tinygltf::Accessor accessor;
            accessor.bufferView = static_cast<int>(model->bufferViews.size() - 1);
            accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT;
            accessor.count = count;
            accessor.type = TINYGLTF_TYPE_SCALAR;
            model->accessors.push_back(accessor);
            return static_cast<int>(model->accessors.size() - 1);
        }

        float Edge(float ax, float ay, float bx, float by, float px, float py)
        {
            return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
        }
    }

    bool GenerateLightmapUvs(const std::string& input_path,
                             const std::string& output_path,
                             uint32_t resolution,
                             uint32_t padding,
                             std::string* error)
    {
        tinygltf::Model model;
        if (!LoadModel(input_path, &model, error))
            return false;
        if (model.buffers.empty())
            model.buffers.emplace_back();

        std::vector<InputPrimitive> inputs;
        xatlas::Atlas* atlas = xatlas::Create();
        for (size_t mesh_index = 0; mesh_index < model.meshes.size(); ++mesh_index)
        {
            for (size_t primitive_index = 0; primitive_index < model.meshes[mesh_index].primitives.size(); ++primitive_index)
            {
                const tinygltf::Primitive& primitive = model.meshes[mesh_index].primitives[primitive_index];
                if (primitive.mode != TINYGLTF_MODE_TRIANGLES && primitive.mode != -1)
                {
                    xatlas::Destroy(atlas);
                    *error = "xatlas input contains a non-triangle primitive";
                    return false;
                }
                const auto position = primitive.attributes.find("POSITION");
                InputPrimitive input;
                input.mesh_index = mesh_index;
                input.primitive_index = primitive_index;
                if (position == primitive.attributes.end() ||
                    !ReadFloatAttribute(model, position->second, 3, &input.positions) ||
                    !ReadIndices(model, primitive.indices, &input.indices) ||
                    input.indices.size() % 3 != 0)
                {
                    xatlas::Destroy(atlas);
                    *error = "xatlas requires indexed float POSITION data";
                    return false;
                }
                if (!RemoveDegenerateTriangles(&input, error))
                {
                    xatlas::Destroy(atlas);
                    return false;
                }
                xatlas::MeshDecl declaration;
                declaration.vertexPositionData = input.positions.data();
                declaration.vertexCount = static_cast<uint32_t>(input.positions.size() / 3);
                declaration.vertexPositionStride = sizeof(float) * 3;
                declaration.indexData = input.indices.data();
                declaration.indexCount = static_cast<uint32_t>(input.indices.size());
                declaration.indexFormat = xatlas::IndexFormat::UInt32;
                const xatlas::AddMeshError add_result = xatlas::AddMesh(atlas, declaration,
                                                                       static_cast<uint32_t>(model.meshes.size()));
                if (add_result != xatlas::AddMeshError::Success)
                {
                    *error = std::string("xatlas rejected primitive: ") + xatlas::StringForEnum(add_result);
                    xatlas::Destroy(atlas);
                    return false;
                }
                inputs.push_back(std::move(input));
            }
        }
        if (inputs.empty())
        {
            xatlas::Destroy(atlas);
            *error = "glTF contains no triangle primitives";
            return false;
        }

        xatlas::ChartOptions chart_options;
        xatlas::PackOptions pack_options;
        pack_options.resolution = resolution;
        pack_options.padding = padding;
        pack_options.bruteForce = false;
        xatlas::Generate(atlas, chart_options, pack_options);
        if (atlas->atlasCount != 1 || atlas->meshCount != inputs.size())
        {
            xatlas::Destroy(atlas);
            *error = "xatlas could not fit the scene into one atlas";
            return false;
        }

        for (size_t output_index = 0; output_index < inputs.size(); ++output_index)
        {
            const InputPrimitive& input = inputs[output_index];
            const xatlas::Mesh& output = atlas->meshes[output_index];
            tinygltf::Primitive& primitive = model.meshes[input.mesh_index].primitives[input.primitive_index];
            const std::map<std::string, int> old_attributes = primitive.attributes;
            std::vector<uint32_t> xrefs(output.vertexCount);
            std::vector<float> uv(output.vertexCount * 2);
            for (uint32_t vertex = 0; vertex < output.vertexCount; ++vertex)
            {
                xrefs[vertex] = output.vertexArray[vertex].xref;
                uv[vertex * 2 + 0] = output.vertexArray[vertex].uv[0] / static_cast<float>(atlas->width);
                uv[vertex * 2 + 1] = output.vertexArray[vertex].uv[1] / static_cast<float>(atlas->height);
            }
            primitive.attributes.clear();
            for (const auto& attribute : old_attributes)
            {
                const tinygltf::Accessor source = model.accessors[attribute.second];
                const int accessor = AppendRawAccessor(&model, source, xrefs);
                if (accessor < 0)
                {
                    xatlas::Destroy(atlas);
                    *error = "failed to duplicate attribute " + attribute.first;
                    return false;
                }
                primitive.attributes[attribute.first] = accessor;
            }
            primitive.attributes["TEXCOORD_1"] = AppendFloat2Accessor(&model, uv);
            primitive.indices = AppendIndexAccessor(&model, output.indexArray, output.indexCount);
        }
        xatlas::Destroy(atlas);

        tinygltf::TinyGLTF writer;
        std::string write_error;
        const bool binary_output = output_path.size() >= 4 && output_path.substr(output_path.size() - 4) == ".glb";
        if (!writer.WriteGltfSceneToFile(&model, output_path, false, true, false, binary_output))
        {
            *error = "failed to write generated glTF: " + output_path;
            return false;
        }
        return true;
    }

    bool ValidateLightmapUvs(const std::string& path,
                             uint32_t resolution,
                             UvValidationResult* result,
                             std::string* error)
    {
        tinygltf::Model model;
        if (!LoadModel(path, &model, error))
            return false;
        *result = UvValidationResult{};
        std::vector<int32_t> coverage(static_cast<size_t>(resolution) * resolution, -1);
        int32_t triangle_id = 0;
        for (size_t mesh_index = 0; mesh_index < model.meshes.size(); ++mesh_index)
        {
            const tinygltf::Mesh& mesh = model.meshes[mesh_index];
            for (size_t primitive_index = 0; primitive_index < mesh.primitives.size(); ++primitive_index)
            {
                const tinygltf::Primitive& primitive = mesh.primitives[primitive_index];
                ++result->primitive_count;
                const auto uv_attribute = primitive.attributes.find("TEXCOORD_1");
                if (uv_attribute == primitive.attributes.end())
                {
                    ++result->missing_uv_primitives;
                    if (result->first_issue.empty())
                    {
                        std::ostringstream message;
                        message << "mesh " << mesh_index << " primitive " << primitive_index
                                << " is missing TEXCOORD_1";
                        result->first_issue = message.str();
                    }
                    continue;
                }
                std::vector<float> uv;
                std::vector<uint32_t> indices;
                if (!ReadFloatAttribute(model, uv_attribute->second, 2, &uv) ||
                    !ReadIndices(model, primitive.indices, &indices) || indices.size() % 3 != 0)
                {
                    *error = "invalid TEXCOORD_1 or index accessor";
                    return false;
                }
                for (size_t index = 0; index < indices.size(); index += 3, ++triangle_id)
                {
                    const uint32_t ia = indices[index + 0], ib = indices[index + 1], ic = indices[index + 2];
                    if (ia * 2 + 1 >= uv.size() || ib * 2 + 1 >= uv.size() || ic * 2 + 1 >= uv.size())
                    {
                        *error = "UV index out of range";
                        return false;
                    }
                    const float ax = uv[ia * 2] * resolution, ay = uv[ia * 2 + 1] * resolution;
                    const float bx = uv[ib * 2] * resolution, by = uv[ib * 2 + 1] * resolution;
                    const float cx = uv[ic * 2] * resolution, cy = uv[ic * 2 + 1] * resolution;
                    const float area = Edge(ax, ay, bx, by, cx, cy);
                    if (std::abs(area) < 1.0e-6f)
                    {
                        ++result->degenerate_triangles;
                        if (result->first_issue.empty())
                        {
                            std::ostringstream message;
                            message << "mesh " << mesh_index << " primitive " << primitive_index
                                    << " triangle " << (index / 3) << " has zero-area lightmap UVs";
                            result->first_issue = message.str();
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
                                int32_t& cell = coverage[static_cast<size_t>(y) * resolution + x];
                                if (cell >= 0 && cell != triangle_id)
                                {
                                    ++result->overlap_cells;
                                    if (result->first_issue.empty())
                                    {
                                        std::ostringstream message;
                                        message << "mesh " << mesh_index << " primitive " << primitive_index
                                                << " overlaps another triangle at texel " << x << "," << y;
                                        result->first_issue = message.str();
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

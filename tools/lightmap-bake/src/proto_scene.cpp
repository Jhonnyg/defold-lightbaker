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

#include "proto_scene.h"
#ifdef LIGHTBAKER_SURFACE_TRANSFER
#include <dmsdk/dlib/hash.h>
#endif
#include <google/protobuf/io/zero_copy_stream_impl.h>
#ifdef LIGHTBAKER_SURFACE_TRANSFER
#include "transfer_lighting.h"
#include <charconv>
#include <cstdlib>
#endif

#include "probe_sh.h"

#include "lightbaker_ddf.pb.h"

#include <google/protobuf/text_format.h>

#include <cmath>
#include <fstream>
#include <limits>

namespace lightbaker
{
    namespace
    {
        Mat4 ReadMatrix(const google::protobuf::RepeatedField<float>& values)
        {
            Mat4 matrix;
            if (values.size() == 16)
            {
                for (int index = 0; index < 16; ++index)
                    matrix.m[index] = values.Get(index);
            }
            return matrix;
        }

        bool Number(const dmStructDDF::Struct& fields, const char* name, float* value)
        {
            const auto found = fields.fields().find(name);
            if (found == fields.fields().end() || !found->second.has_number())
                return false;
            *value = static_cast<float>(found->second.number());
            return true;
        }

        bool Color(const dmStructDDF::Struct& fields, Vec3* color)
        {
            const auto found = fields.fields().find("color");
            if (found == fields.fields().end() || !found->second.has_list())
                return false;
            const dmStructDDF::ListValue& list = found->second.list();
            if (list.values_size() != 3)
                return false;
            for (int index = 0; index < 3; ++index)
            {
                if (!list.values(index).has_number())
                    return false;
            }
            color->x = static_cast<float>(list.values(0).number());
            color->y = static_cast<float>(list.values(1).number());
            color->z = static_cast<float>(list.values(2).number());
            return true;
        }

        bool HasTag(const dmGameSystemDDF::Data& data, const char* tag)
        {
            for (const auto& value : data.tags())
            {
                if (value == tag)
                    return true;
            }
            return false;
        }

        TextureWrap ConvertWrap(dmLightbakerDDF::TextureWrapMode value)
        {
            switch (value)
            {
                case dmLightbakerDDF::TEXTURE_WRAP_MODE_CLAMP_TO_EDGE:
                    return TextureWrap::ClampToEdge;
                case dmLightbakerDDF::TEXTURE_WRAP_MODE_MIRRORED_REPEAT:
                    return TextureWrap::MirroredRepeat;
                default:
                    return TextureWrap::Repeat;
            }
        }

        bool ReadBinding(const dmLightbakerDDF::BakeTextureBinding& source,
                         size_t texture_count,
                         TextureBinding* binding,
                         Error* error)
        {
            if (source.texture() >= texture_count)
            {
                SetError(error, "Bake material references an invalid texture");
                return false;
            }
            if (source.uv_transform_size() != 0 && source.uv_transform_size() != 6)
            {
                SetError(error, "Bake texture UV transform must contain six values");
                return false;
            }
            binding->texture = static_cast<int32_t>(source.texture());
            binding->wrap_u = ConvertWrap(source.wrap_u());
            binding->wrap_v = ConvertWrap(source.wrap_v());
            if (source.uv_transform_size() == 6)
            {
                for (int index = 0; index < 6; ++index)
                {
                    if (!std::isfinite(source.uv_transform(index)))
                    {
                        SetError(error, "Non-finite texture UV transform");
                        return false;
                    }
                    binding->transform[index] = source.uv_transform(index);
                }
            }
            return true;
        }

        bool ConvertLight(const dmLightbakerDDF::BakeLightInstance& source,
                          Light* light,
                          Error* error)
        {
            if (!source.has_light() || !source.light().has_data() ||
                !source.light().data().has_struct_())
            {
                SetError(error, "Bake light has no Defold struct payload: %s", source.component_path().c_str());
                return false;
            }
            const dmGameSystemDDF::Data& data = source.light();
            const dmStructDDF::Struct& fields = data.data().struct_();
            if (HasTag(data, "ambient_light"))
                light->type = LightType::Ambient;
            else if (HasTag(data, "directional_light"))
                light->type = LightType::Directional;
            else if (HasTag(data, "point_light"))
                light->type = LightType::Point;
            else if (HasTag(data, "spot_light"))
                light->type = LightType::Spot;
            else
            {
                SetError(error, "Unsupported Defold light type: %s", source.component_path().c_str());
                return false;
            }
            if (!Color(fields, &light->color) || !Number(fields, "intensity", &light->intensity))
            {
                SetError(error, "Invalid Defold light color/intensity: %s", source.component_path().c_str());
                return false;
            }
            const Mat4 transform = ReadMatrix(source.world_transform());
            light->position = TransformPoint(transform, {0.0f, 0.0f, 0.0f});
            light->direction = Normalize(TransformNormal(transform, {0.0f, 0.0f, -1.0f}));
            if (light->type == LightType::Point || light->type == LightType::Spot)
                Number(fields, "range", &light->range);
            if (light->type == LightType::Spot)
            {
                Number(fields, "inner_cone_angle", &light->inner_cone);
                Number(fields, "outer_cone_angle", &light->outer_cone);
            }
            return true;
        }
    }

#ifdef LIGHTBAKER_SURFACE_TRANSFER
    // The DRP reference reader serializes transform scalars as shortest
    // round-trip decimals and applies them to float vertices in double.
    // Even an ulp of scale error changes the facing of tiny 45-degree
    // triangles, which in turn shifts the ray sequence for subsequent cells.
    static double TransferCoefficient(float value)
    {
        char text[48];
        auto out = std::to_chars(text, text + sizeof(text) - 1, value, std::chars_format::general);
        if (out.ec != std::errc{})
            return value;
        // Xcode 16 has floating-point to_chars but lacks its from_chars overload.
        *out.ptr = '\0';
        char* end;
        double result = std::strtod(text, &end);
        return end == out.ptr ? result : value;
    }

#endif
    bool ConvertBakeScene(const dmLightbakerDDF::BakeScene& source,
                          bool require_lightmap_uv,
                          Scene* scene,
                          std::vector<Light>* lights,
                          BakeOptions* options,
                          Error* error, bool transfer_sampling = false)
    {
        if (source.format_version() != 1 || (options && !source.has_settings()))
        {
            SetError(error, "Unsupported or incomplete BakeScene");
            return false;
        }

        if (options)
        {
            const dmLightbakerDDF::BakeSettings& settings = source.settings();
            options->width = settings.lightmap_width();
            options->height = settings.lightmap_height();
            options->samples = settings.samples_per_texel();
            options->bounces = settings.max_bounces();
            options->padding = settings.padding_texels();
            options->seed = settings.random_seed();
            options->denoise_iterations = settings.denoise_iterations();
            options->firefly_clamp = settings.firefly_clamp();
            options->indirect_intensity = settings.indirect_intensity();
            options->indirect_saturation = settings.indirect_saturation();
            if (!std::isfinite(options->firefly_clamp) ||
                !std::isfinite(options->indirect_intensity) ||
                !std::isfinite(options->indirect_saturation) ||
                options->firefly_clamp < 0.0f ||
                options->indirect_intensity < 0.0f ||
                options->indirect_saturation < 0.0f)
            {
                SetError(error, "BakeScene firefly clamp and indirect controls must be finite and non-negative");
                return false;
            }
        }

        scene->textures.clear();
        for (const dmLightbakerDDF::BakeTexture& source_texture : source.textures())
        {
            const uint32_t channels = source_texture.format() == dmLightbakerDDF::TEXTURE_FORMAT_R8 ? 1u :
                source_texture.format() == dmLightbakerDDF::TEXTURE_FORMAT_RGB8 ? 3u : 4u;
            const uint64_t expected = static_cast<uint64_t>(source_texture.width()) *
                source_texture.height() * channels;
            if (source_texture.width() == 0 || source_texture.height() == 0 ||
                source_texture.width() > 0x3fffffffu || source_texture.height() > 0x3fffffffu ||
                expected != source_texture.pixels().size())
            {
                SetError(error, "Malformed BakeTexture: %s", source_texture.resource_path().c_str());
                return false;
            }
            Texture texture;
            texture.width = source_texture.width();
            texture.height = source_texture.height();
            texture.channels = channels;
            texture.srgb = source_texture.srgb();
            texture.pixels.assign(source_texture.pixels().begin(), source_texture.pixels().end());
            scene->textures.push_back(std::move(texture));
        }

        scene->materials.clear();
        for (const dmLightbakerDDF::BakeMaterial& source_material : source.materials())
        {
            Material material;
            if (source_material.base_color_size() >= 3)
            {
                material.base_color = {
                    source_material.base_color(0),
                    source_material.base_color(1),
                    source_material.base_color(2),
                    source_material.base_color_size() >= 4
                        ? source_material.base_color(3) : 1.0f
                };
            }
            if (source_material.emissive_color_size() >= 3)
            {
                const float strength = source_material.emissive_strength();
                material.emissive = {
                    source_material.emissive_color(0) * strength,
                    source_material.emissive_color(1) * strength,
                    source_material.emissive_color(2) * strength
                };
            }
            if (source_material.has_base_color_binding())
            {
                if (!ReadBinding(source_material.base_color_binding(), scene->textures.size(),
                                 &material.base_color_texture, error))
                    return false;
            }
            else if (source_material.has_base_color_texture())
            {
                if (source_material.base_color_texture() >= scene->textures.size())
                {
                    SetError(error, "Bake material references an invalid base-color texture");
                    return false;
                }
                material.base_color_texture.texture =
                    static_cast<int32_t>(source_material.base_color_texture());
            }
            if (source_material.has_emissive_binding() &&
                !ReadBinding(source_material.emissive_binding(), scene->textures.size(),
                             &material.emissive_texture, error))
                return false;
            material.alpha_mode = source_material.alpha_mode() ==
                dmLightbakerDDF::ALPHA_MODE_MASK ? AlphaMode::Mask : AlphaMode::Opaque;
            material.alpha_cutoff = source_material.alpha_cutoff();
            material.double_sided = source_material.double_sided();
#ifdef LIGHTBAKER_SURFACE_TRANSFER
            if (transfer_sampling)
            {
                // Older exporters used /component:slot:source index. New IDs are slot names.
                const char* id = source_material.id().c_str();
                const char* first = strchr(id, ':');
                const char* last = strrchr(id, ':');
                material.slot_hash = id[0] == '/' && first && first < last
                    ? dmHashBuffer64(first + 1, (uint32_t)(last - first - 1)) : dmHashString64(id);
            }
#endif
            float roughness = source_material.roughness_factor();
            if (!(roughness >= 0 && roughness <= 1))
            {
                SetError(error, "Invalid roughness factor: %s", source_material.id().c_str());
                return false;
            }
            material.minimum_roughness = source_material.variable_roughness() ||
                source_material.has_metallic_binding() ? 0.f : roughness;
            material.metallic_factor = source_material.metallic_factor();
            if (!(material.metallic_factor >= 0 && material.metallic_factor <= 1) ||
                !(material.alpha_cutoff >= 0 && std::isfinite(material.alpha_cutoff)) ||
                !std::isfinite(material.base_color.w))
            {
                SetError(error, "Invalid metallic factor, alpha or alpha cutoff: %s", source_material.id().c_str());
                return false;
            }
            if (source_material.has_metallic_binding())
            {
                if (!ReadBinding(source_material.metallic_binding(), scene->textures.size(),
                                 &material.metallic_texture, error))
                    return false;
                const Texture& map = scene->textures[material.metallic_texture.texture];
                if (map.channels != 1 || map.srgb)
                {
                    SetError(error, "Metallic binding must reference a linear R8 texture: %s", source_material.id().c_str());
                    return false;
                }
            }
            scene->materials.push_back(material);
        }
        if (scene->materials.empty())
            scene->materials.push_back(Material{});

        scene->triangles.clear();
        for (const dmLightbakerDDF::BakeMeshInstance& instance : source.mesh_instances())
        {
            if (instance.mesh_index() >= static_cast<uint32_t>(source.meshes_size()))
            {
                SetError(error, "BakeMeshInstance references an invalid mesh");
                return false;
            }
            const dmLightbakerDDF::BakeMesh& mesh = source.meshes(instance.mesh_index());
            if (mesh.positions_size() % 3 != 0 || mesh.indices_size() % 3 != 0 ||
                (require_lightmap_uv &&
                 mesh.lightmap_uv_size() / 2 < mesh.positions_size() / 3))
            {
                SetError(error, "Malformed BakeMesh: %s", mesh.id().c_str());
                return false;
            }
            if (mesh.material_index() < static_cast<uint32_t>(scene->materials.size()))
            {
                const Material& material = scene->materials[mesh.material_index()];
                const bool needs_uv = material.base_color_texture.texture >= 0 ||
                    material.emissive_texture.texture >= 0 || material.metallic_texture.texture >= 0;
                if (needs_uv && mesh.texcoord_0_size() / 2 < mesh.positions_size() / 3)
                {
                    SetError(error, "Textured BakeMesh is missing TEXCOORD_0: %s", mesh.id().c_str());
                    return false;
                }
            }
            const Mat4 transform = ReadMatrix(instance.world_transform());
#ifdef LIGHTBAKER_SURFACE_TRANSFER
            double world[16];
            if (transfer_sampling)
                for (int i = 0; i < 16; ++i)
                    world[i] = TransferCoefficient(transform.m[i]);
#endif
            const float scale_u = instance.lightmap_scale_offset_size() == 4
                    ? instance.lightmap_scale_offset(0) : 1.0f;
            const float scale_v = instance.lightmap_scale_offset_size() == 4
                    ? instance.lightmap_scale_offset(1) : 1.0f;
            const float offset_u = instance.lightmap_scale_offset_size() == 4
                    ? instance.lightmap_scale_offset(2) : 0.0f;
            const float offset_v = instance.lightmap_scale_offset_size() == 4
                    ? instance.lightmap_scale_offset(3) : 0.0f;
            for (int triangle_index = 0; triangle_index < mesh.indices_size(); triangle_index += 3)
            {
                Triangle triangle;
                triangle.material = mesh.material_index();
                triangle.casts_shadows = instance.casts_shadows();
                triangle.receives_lightmap = instance.receives_lightmap();
                if (triangle.material >= scene->materials.size())
                {
                    SetError(error, "BakeMesh references an invalid material: %s", mesh.id().c_str());
                    return false;
                }
                for (int corner = 0; corner < 3; ++corner)
                {
                    const uint32_t vertex = mesh.indices(triangle_index + corner);
                    if (vertex >= static_cast<uint32_t>(mesh.positions_size() / 3))
                    {
                        SetError(error, "BakeMesh index is out of range: %s", mesh.id().c_str());
                        return false;
                    }
                    Vec3 position = {
                        mesh.positions(vertex * 3),
                        mesh.positions(vertex * 3 + 1),
                        mesh.positions(vertex * 3 + 2)
                    };
                    Vec3 normal = {0.0f, 1.0f, 0.0f};
                    if (vertex * 3 + 2 < static_cast<uint32_t>(mesh.normals_size()))
                    {
                        normal = {
                            mesh.normals(vertex * 3),
                            mesh.normals(vertex * 3 + 1),
                            mesh.normals(vertex * 3 + 2)
                        };
                    }
#ifdef LIGHTBAKER_SURFACE_TRANSFER
                    if (transfer_sampling)
                    {
                        auto apply = [&](int row) {
                            return float(world[row]*position.x + world[4+row]*position.y +
                                         world[8+row]*position.z + world[12+row]);
                        };
                        triangle.position[corner] = {apply(0), apply(1), apply(2)};
                    }
                    else
#endif
                        triangle.position[corner] = TransformPoint(transform, position);
                    triangle.normal[corner] = Normalize(TransformNormal(transform, normal));
                    if (vertex * 2 + 1 < static_cast<uint32_t>(mesh.texcoord_0_size()))
                    {
                        triangle.texcoord[corner] = {
                            mesh.texcoord_0(vertex * 2),
                            mesh.texcoord_0(vertex * 2 + 1)
                        };
                    }
                    if (vertex * 2 + 1 < static_cast<uint32_t>(mesh.lightmap_uv_size()))
                    {
                        triangle.lightmap_uv[corner] = {
                            mesh.lightmap_uv(vertex * 2) * scale_u + offset_u,
                            mesh.lightmap_uv(vertex * 2 + 1) * scale_v + offset_v
                        };
                    }
                }
                scene->triangles.push_back(triangle);
            }
        }
        if (scene->triangles.empty())
        {
            SetError(error, "BakeScene contains no triangles");
            return false;
        }

        scene->bounds_min = {
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()
        };
        scene->bounds_max = {
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max()
        };
        for (const Triangle& triangle : scene->triangles)
        {
            for (const Vec3& position : triangle.position)
            {
                scene->bounds_min.x = std::min(scene->bounds_min.x, position.x);
                scene->bounds_min.y = std::min(scene->bounds_min.y, position.y);
                scene->bounds_min.z = std::min(scene->bounds_min.z, position.z);
                scene->bounds_max.x = std::max(scene->bounds_max.x, position.x);
                scene->bounds_max.y = std::max(scene->bounds_max.y, position.y);
                scene->bounds_max.z = std::max(scene->bounds_max.z, position.z);
            }
        }

        lights->clear();
        for (const dmLightbakerDDF::BakeLightInstance& source_light : source.lights())
        {
            Light light;
            if (!ConvertLight(source_light, &light, error))
                return false;
            lights->push_back(light);
        }
        return true;
    }

    bool LoadBakeScene(const char* path,
                       Scene* scene,
                       std::vector<Light>* lights,
                       BakeOptions* options,
                       Error* error)
    {
        std::ifstream input(path, std::ios::binary);
        dmLightbakerDDF::BakeScene source;
        if (!input || !source.ParseFromIstream(&input))
        {
            SetError(error, "Failed to parse BakeScene protobuf: %s", path);
            return false;
        }
        return ConvertBakeScene(source, true, scene, lights, options, error);
    }

#ifdef LIGHTBAKER_SURFACE_TRANSFER
    static bool ReadSurfaceLights(const dmLightbakerDDF::BakeScene& source, transfer::Rig& rig, Error* error)
    {
        const auto& settings = source.surface_gi();
        if (settings.format_version() != 1)
        {
            SetError(error, "Unsupported Surface GI version");
            return false;
        }
        uint32_t counts[transfer::GROUPS] = {};
        uint32_t mixed = 0, disabled = 0, dynamic = 0;
        rig.fixtures.SetCapacity(source.lights_size());
        for (const auto& instance : source.lights())
        {
            auto invalid = [&](const char* reason) {
                SetError(error, "%s: %s", instance.component_path().c_str(), reason);
                return false;
            };
            if (!instance.has_surface_rule())
            {
                ++dynamic;
                continue;
            }
            if (instance.surface_rule() >= uint32_t(settings.lights_size()))
                return invalid("unknown Surface GI light rule");
            const auto& rule = settings.lights(instance.surface_rule());
            if (rule.mode() == dmLightbakerDDF::SURFACE_LIGHT_DYNAMIC) { ++dynamic; continue; }
            if (rule.mode() == dmLightbakerDDF::SURFACE_LIGHT_DISABLED) { ++disabled; continue; }
            if (rule.group() >= transfer::GROUPS || instance.world_transform_size() != 16)
                return invalid("invalid group or transform");
            Light light;
            if (!ConvertLight(instance, &light, error))
                return false;
            if (light.type != LightType::Spot && light.type != LightType::Point)
                return invalid("expected a point or spot light");
            // Match Defold's local -Z axis and minimum absolute scale for range.
            const auto& m = instance.world_transform();
            Vec3 x{m[0],m[1],m[2]}, y{m[4],m[5],m[6]}, z{m[8],m[9],m[10]};
            float scale = std::min({Length(x), Length(y), Length(z)});
            if (!(scale > 0 && std::isfinite(scale)) ||
                !std::isfinite(Length(light.position)) || !(light.intensity >= 0) ||
                !(light.color.x >= 0 && light.color.y >= 0 && light.color.z >= 0))
                return invalid("invalid transform, intensity or color");
            transfer::Fixture fixture = {};
            fixture.position = light.position;
            fixture.power = light.color * light.intensity;
            fixture.group = rule.group();
            fixture.clip = rule.near_clip();
            fixture.range = light.range * scale;
            fixture.bounce_only = rule.mode() == dmLightbakerDDF::SURFACE_LIGHT_MIXED;
            if (!std::isfinite(Length(fixture.power)) || !std::isfinite(fixture.range * fixture.range) ||
                !(fixture.clip >= 0 && fixture.clip < fixture.range))
                return invalid("invalid power or near clip outside scaled light range");
            if (light.type == LightType::Spot)
            {
                if (!(light.outer_cone > 0 && light.outer_cone <= 3.14159266f &&
                      light.inner_cone >= 0 && light.inner_cone <= light.outer_cone))
                    return invalid("invalid spotlight angles");
                fixture.direction = light.direction;
                fixture.outer = std::cos(.5f * light.outer_cone);
                fixture.inverse_penumbra = 1.f / std::max(1e-6f, std::cos(.5f * light.inner_cone) - fixture.outer);
            }
            rig.fixtures.Push(fixture);
            ++counts[fixture.group];
            mixed += fixture.bounce_only;
        }
        std::printf("Surface GI: %s=%u, %s=%u, %s=%u (%u bounce only), %u dynamic, %u disabled\n",
                    settings.base_name().c_str(), counts[0], settings.group_a_name().c_str(), counts[1],
                    settings.group_b_name().c_str(), counts[2], mixed, dynamic, disabled);
        return true;
    }

    bool transfer::Load(const char* path, Geometry* geometry, dmLightbakerDDF::SurfaceGIDesc* settings,
                        Rig& rig, Error* error)
    {
        std::ifstream input(path, std::ios::binary);
        dmLightbakerDDF::BakeScene source;
        if (!input || !source.ParseFromIstream(&input))
        {
            SetError(error, "Cannot parse transfer BakeScene: %s", path);
            return false;
        }
        // Keep the original indices for DRP's vertex fallback. The ray scene
        // is expanded in exactly this instance and triangle order.
        uint64_t vertices = 0, indices = 0;
        for (const auto& instance : source.mesh_instances())
        {
            if (instance.mesh_index() >= static_cast<uint32_t>(source.meshes_size()) ||
                (instance.world_transform_size() && instance.world_transform_size() != 16))
            {
                SetError(error, "Invalid transfer instance: %s", instance.component_path().c_str());
                return false;
            }
            const auto& mesh = source.meshes(instance.mesh_index());
            if (mesh.normals_size() != mesh.positions_size() || !mesh.indices_size())
            {
                SetError(error, "Surface transfer requires indexed geometry with normals: %s", mesh.id().c_str());
                return false;
            }
            vertices += mesh.positions_size() / 3;
            indices += mesh.indices_size();
            if (vertices > 12000000 || indices > 36000000)
            {
                SetError(error, "Transfer geometry exceeds the single-collection limit");
                return false;
            }
        }
        if (source.has_surface_gi() != (settings != nullptr))
        {
            SetError(error, "Use --bake-surface with a .surfacegirequest or --bake-transfer with a .bakescene");
            return false;
        }
        if (settings)
        {
            if (!ReadSurfaceLights(source, rig, error)) return false;
            settings->Swap(source.mutable_surface_gi());
        }
        // Never inject fixed lights into the light-independent transfer graph.
        source.clear_lights();
        std::vector<Light> lights;
        if (!ConvertBakeScene(source, false, &geometry->scene, &lights, nullptr, error, true))
            return false;
        // A cutout must give the same answer for placement, albedo and ray hits.
        // Match DRP's point samples here. Lightmaps and probes stay bilinear.
        for (Material& material : geometry->scene.materials)
        {
            material.base_color_texture.nearest = true;
            material.metallic_texture.nearest = true;
        }
        geometry->indices.SetCapacity(static_cast<uint32_t>(indices));
        geometry->primitive_ends.SetCapacity(source.mesh_instances_size());
        for (const auto& instance : source.mesh_instances())
        {
            const auto& mesh = source.meshes(instance.mesh_index());
            for (uint32_t index : mesh.indices())
                geometry->indices.Push(geometry->vertex_count + index);
            geometry->vertex_count += mesh.positions_size() / 3;
            geometry->primitive_ends.Push(geometry->indices.Size() / 3);
        }
        return true;
    }
#endif

    bool LoadProbeBakeRequest(const char* path,
                              Scene* scene,
                              std::vector<Light>* lights,
                              ProbeBakeOptions* options,
                              ResourcePath* source_collection,
                              Error* error)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            SetError(error, "Failed to open ProbeBakeRequest: %s", path);
            return false;
        }
        dmLightbakerDDF::ProbeBakeRequest request;
        google::protobuf::io::IstreamInputStream stream(&input);
        const bool parsed = HasSuffix(path, ".textproto")
            ? google::protobuf::TextFormat::Parse(&stream, &request)
            : request.ParseFromZeroCopyStream(&stream);
        if (!parsed || !request.IsInitialized() || request.format_version() != 1)
        {
            SetError(error, "Unsupported or malformed ProbeBakeRequest: %s", path);
            return false;
        }
        const dmLightbakerDDF::ProbeBakeSettings& settings = request.settings();
        if (settings.bounds_min_size() != 3 || settings.bounds_max_size() != 3)
        {
            SetError(error, "ProbeBakeRequest bounds must contain exactly three values");
            return false;
        }
        for (int component = 0; component < 3; ++component)
        {
            if (!std::isfinite(settings.bounds_min(component)) ||
                !std::isfinite(settings.bounds_max(component)))
            {
                SetError(error, "ProbeBakeRequest bounds must be finite");
                return false;
            }
        }
        options->bounds_min = {
            settings.bounds_min(0), settings.bounds_min(1), settings.bounds_min(2)};
        options->bounds_max = {
            settings.bounds_max(0), settings.bounds_max(1), settings.bounds_max(2)};
        options->count_x = settings.grid_x();
        options->count_y = settings.grid_y();
        options->count_z = settings.grid_z();
        options->samples = settings.samples_per_probe();
        options->bounces = settings.max_bounces();
        options->seed = settings.random_seed();
        options->firefly_clamp = settings.firefly_clamp();
        options->indirect_intensity = settings.indirect_intensity();
        options->indirect_saturation = settings.indirect_saturation();
        options->cell_spacing = settings.cell_spacing();
        options->boundary_margin = settings.boundary_margin();
        options->minimum_clearance = settings.minimum_clearance();
        options->classification_rays = settings.classification_rays();
        options->backface_threshold = settings.backface_threshold();
        options->relocate_obstructed = settings.relocate_obstructed();
        options->max_relocation_distance = settings.max_relocation_distance();
        options->relocation_attempts = settings.relocation_attempts();
        options->repair_iterations = settings.repair_iterations();
        options->filter_iterations = settings.filter_iterations();
        options->filter_strength = settings.filter_strength();
        options->variance_warning_threshold = settings.variance_warning_threshold();
        options->sh_order = settings.sh_order();
        if (request.has_sun_shadow())
        {
            const auto& sun = request.sun_shadow();
            if (sun.bounds_min_size() != 3 || sun.bounds_max_size() != 3)
            {
                SetError(error, "Missing sun shadow receiver bounds");
                return false;
            }
            for (int i = 0; i < 3; ++i)
            {
                if (!std::isfinite(sun.bounds_min(i)) || !std::isfinite(sun.bounds_max(i)) ||
                    sun.bounds_min(i) >= sun.bounds_max(i))
                {
                    SetError(error, "Invalid sun shadow receiver bounds");
                    return false;
                }
            }
            options->sun_shadow_resolution = sun.resolution();
            options->sun_bounds_min = {sun.bounds_min(0), sun.bounds_min(1), sun.bounds_min(2)};
            options->sun_bounds_max = {sun.bounds_max(0), sun.bounds_max(1), sun.bounds_max(2)};
        }
        options->visibility_resolution = settings.visibility_resolution();
        options->exclude_direct_emission = settings.exclude_direct_emission();
        if (!std::isfinite(options->firefly_clamp) || options->firefly_clamp < 0.0f ||
            !std::isfinite(options->indirect_intensity) ||
            !std::isfinite(options->indirect_saturation) ||
            options->indirect_intensity < 0.0f ||
            options->indirect_saturation < 0.0f ||
            !std::isfinite(options->cell_spacing) ||
            !std::isfinite(options->boundary_margin) ||
            !std::isfinite(options->minimum_clearance) ||
            !std::isfinite(options->backface_threshold) ||
            !std::isfinite(options->max_relocation_distance) ||
            !std::isfinite(options->filter_strength) ||
            !std::isfinite(options->variance_warning_threshold))
        {
            SetError(error, "ProbeBakeRequest floating-point settings must be finite");
            return false;
        }
        const auto& collection = request.scene().source_collection();
        if (collection.size() >= sizeof(*source_collection))
        {
            SetError(error, "Probe source collection path is too long");
            return false;
        }
        memcpy(*source_collection, collection.c_str(), collection.size() + 1);
        return ConvertBakeScene(request.scene(), false, scene, lights, nullptr, error);
    }

    bool WriteProbeVolume(const char* path,
                          const ProbeBakeResult& result,
                          const char* source_collection,
                          Error* error)
    {
        const uint64_t expected_probes = static_cast<uint64_t>(result.options.count_x) *
            result.options.count_y * result.options.count_z;
        if (expected_probes != result.probes.size())
        {
            SetError(error, "ProbeBakeResult topology is inconsistent");
            return false;
        }
        dmLightbakerDDF::ProbeVolumeData output;
        output.set_format_version(1);
        output.set_source_collection(source_collection);
        output.add_bounds_min(result.options.bounds_min.x);
        output.add_bounds_min(result.options.bounds_min.y);
        output.add_bounds_min(result.options.bounds_min.z);
        output.add_bounds_max(result.options.bounds_max.x);
        output.add_bounds_max(result.options.bounds_max.y);
        output.add_bounds_max(result.options.bounds_max.z);
        output.set_grid_x(result.options.count_x);
        output.set_grid_y(result.options.count_y);
        output.set_grid_z(result.options.count_z);
        output.set_sh_order(result.options.sh_order);
        output.set_traced_rays(result.traced_rays);
        output.set_samples_per_probe(result.options.samples);
        output.set_max_bounces(result.options.bounces);
        output.set_boundary_margin(result.options.boundary_margin);
        output.set_minimum_clearance(result.options.minimum_clearance);
        output.set_max_relocation_distance(result.options.max_relocation_distance);
        output.set_repair_iterations(result.options.repair_iterations);
        output.set_filter_iterations(result.options.filter_iterations);
        output.set_filter_strength(result.options.filter_strength);
        output.set_repaired_probes(result.repaired_probes);
        output.set_mean_sample_variance(result.mean_sample_variance);
        output.set_max_sample_variance(result.max_sample_variance);
        output.set_high_variance_probes(result.high_variance_probes);
        output.set_filter_visibility_rays(result.filter_visibility_rays);
        if (!result.sun_shadow.depth.empty())
        {
            auto* sun = output.mutable_sun_shadow();
            for (const Vec4& row : result.sun_shadow.projection)
            {
                sun->add_projection(row.x);
                sun->add_projection(row.y);
                sun->add_projection(row.z);
                sun->add_projection(row.w);
            }
            sun->add_radiance(result.sun_shadow.radiance.x);
            sun->add_radiance(result.sun_shadow.radiance.y);
            sun->add_radiance(result.sun_shadow.radiance.z);
            sun->set_depth(result.sun_shadow.depth.data(), result.sun_shadow.depth.size());
        }
        output.set_failed_relocations(result.failed_relocation_probes);
        const auto convert_validity = [](ProbeValidity validity) {
            switch (validity)
            {
                case ProbeValidity::Valid:
                    return dmLightbakerDDF::PROBE_VALIDITY_VALID;
                case ProbeValidity::InsideGeometry:
                    return dmLightbakerDDF::PROBE_VALIDITY_INSIDE_GEOMETRY;
                case ProbeValidity::TooCloseToGeometry:
                    return dmLightbakerDDF::PROBE_VALIDITY_TOO_CLOSE_TO_GEOMETRY;
                case ProbeValidity::NoValidRelocation:
                    return dmLightbakerDDF::PROBE_VALIDITY_NO_VALID_RELOCATION;
                case ProbeValidity::Relocated:
                    return dmLightbakerDDF::PROBE_VALIDITY_RELOCATED;
                case ProbeValidity::Repaired:
                    return dmLightbakerDDF::PROBE_VALIDITY_REPAIRED;
                default:
                    return dmLightbakerDDF::PROBE_VALIDITY_UNKNOWN;
            }
        };
        for (const ProbeSample& sample : result.probes)
        {
            dmLightbakerDDF::ProbeData* probe = output.add_probes();
            probe->add_grid_position(sample.grid_position.x);
            probe->add_grid_position(sample.grid_position.y);
            probe->add_grid_position(sample.grid_position.z);
            probe->add_relocation_offset(sample.relocation_offset.x);
            probe->add_relocation_offset(sample.relocation_offset.y);
            probe->add_relocation_offset(sample.relocation_offset.z);
            probe->set_validity(convert_validity(sample.validity));
            probe->set_initial_validity(convert_validity(sample.initial_validity));
            const uint32_t coefficient_count = ProbeSHCoefficientCount(
                result.options.sh_order);
            for (uint32_t channel = 0; channel < 3; ++channel)
            {
                const uint32_t offset = channel *
                    PROBE_SH_MAX_COEFFICIENTS_PER_CHANNEL;
                for (uint32_t coefficient = 0;
                     coefficient < coefficient_count; ++coefficient)
                {
                    probe->add_sh_coefficients(
                        sample.irradiance_sh[offset + coefficient]);
                }
            }
            probe->set_sample_variance(sample.sample_variance);
            if (!sample.visibility_depth.empty())
            {
                probe->set_visibility_depth(sample.visibility_depth.data(), sample.visibility_depth.size());
            }
        }
        char message[256];
        dmLightbakerDDF::ProbeDiagnostic* diagnostic = output.add_diagnostics();
        diagnostic->set_severity(dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV005_UNIFORM_GRID");
        snprintf(message, sizeof(message), "Placed %zu probes with boundary margin %f",
                 result.probes.size(), result.options.boundary_margin);
        diagnostic->set_message(message);
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(
            result.inside_probes > 0 || result.too_close_probes > 0
                ? dmLightbakerDDF::PROBE_DIAGNOSTIC_WARNING
                : dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV006_CLASSIFICATION");
        snprintf(message, sizeof(message), "Classified %u inside and %u too-close probes",
                 result.inside_probes, result.too_close_probes);
        diagnostic->set_message(message);
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(
            result.unrelocatable_probes > 0
                ? dmLightbakerDDF::PROBE_DIAGNOSTIC_WARNING
                : dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV007_RELOCATION");
        snprintf(message, sizeof(message), "Relocated %u probes; %u had no valid relocation",
                 result.relocated_probes, result.failed_relocation_probes);
        diagnostic->set_message(message);
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV008_DIRECT_IRRADIANCE");
        diagnostic->set_message(
            "Direct surface lighting and emissive radiance were sampled for every usable probe");
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code(result.options.sh_order == 2 ? "PV055_L2_SH" : "PV009_L1_SH");
        diagnostic->set_message(result.options.sh_order == 2
            ? "Stored cosine-convolved L2 irradiance as 9 coefficients per RGB channel"
            : "Stored cosine-convolved L1 irradiance as RGB [L00,L1x,L1y,L1z]");
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV010_INDIRECT_BOUNCES");
        snprintf(message, sizeof(message), "Traced %u additional diffuse indirect bounces",
                 result.options.bounces);
        diagnostic->set_message(message);
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(
            result.unrelocatable_probes > 0
                ? dmLightbakerDDF::PROBE_DIAGNOSTIC_WARNING
                : dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV011_REPAIR_FILTER");
        snprintf(message, sizeof(message), "Repaired %u probes and applied %u geometry-aware filter iterations",
                 result.repaired_probes, result.options.filter_iterations);
        diagnostic->set_message(message);
        diagnostic = output.add_diagnostics();
        diagnostic->set_severity(
            result.high_variance_probes > 0
                ? dmLightbakerDDF::PROBE_DIAGNOSTIC_WARNING
                : dmLightbakerDDF::PROBE_DIAGNOSTIC_INFO);
        diagnostic->set_code("PV012_VARIANCE");
        snprintf(message, sizeof(message), "%u probes exceed the sample-variance warning threshold",
                 result.high_variance_probes);
        diagnostic->set_message(message);

        std::ofstream stream(path, std::ios::binary);
        if (!stream || !output.SerializeToOstream(&stream) || !stream)
        {
            SetError(error, "Failed to write ProbeVolumeData: %s", path);
            return false;
        }
        return true;
    }

    bool ReadProbeVolumeSummary(const char* path,
                                ProbeVolumeSummary* summary,
                                Error* error)
    {
        std::ifstream stream(path, std::ios::binary);
        dmLightbakerDDF::ProbeVolumeData input;
        if (!stream || !input.ParseFromIstream(&stream) || !input.IsInitialized() ||
            input.format_version() != 1)
        {
            SetError(error, "Unsupported or malformed ProbeVolumeData: %s", path);
            return false;
        }
        constexpr uint64_t MAX_PROBES = 1000000u;
        if (input.grid_x() == 0 || input.grid_y() == 0 || input.grid_z() == 0 ||
            input.grid_x() > MAX_PROBES / input.grid_y() ||
            static_cast<uint64_t>(input.grid_x()) * input.grid_y() >
                MAX_PROBES / input.grid_z() ||
            (input.sh_order() != 1 && input.sh_order() != 2))
        {
            SetError(error, "ProbeVolumeData grid or SH order exceeds supported limits: %s", path);
            return false;
        }
        const uint64_t expected_probes = static_cast<uint64_t>(input.grid_x()) *
            input.grid_y() * input.grid_z();
        const uint64_t order_width = static_cast<uint64_t>(input.sh_order()) + 1u;
        const uint64_t coefficients_per_probe = order_width * order_width * 3u;
        if (input.bounds_min_size() != 3 || input.bounds_max_size() != 3 ||
            expected_probes != static_cast<uint64_t>(input.probes_size()))
        {
            SetError(error, "ProbeVolumeData topology is inconsistent: %s", path);
            return false;
        }
        for (const dmLightbakerDDF::ProbeData& probe : input.probes())
        {
            if (probe.grid_position_size() != 3 ||
                probe.relocation_offset_size() != 3 ||
                static_cast<uint64_t>(probe.sh_coefficients_size()) != coefficients_per_probe)
            {
                SetError(error, "ProbeVolumeData contains a malformed probe: %s", path);
                return false;
            }
        }
        summary->format_version = input.format_version();
        summary->grid_x = input.grid_x();
        summary->grid_y = input.grid_y();
        summary->grid_z = input.grid_z();
        summary->sh_order = input.sh_order();
        summary->probe_count = static_cast<uint32_t>(input.probes_size());
        summary->diagnostic_count = static_cast<uint32_t>(input.diagnostics_size());
        summary->traced_rays = input.traced_rays();
        summary->valid_count = 0;
        summary->relocated_count = 0;
        summary->repaired_count = 0;
        summary->inside_count = 0;
        summary->too_close_count = 0;
        summary->unrelocatable_count = 0;
        summary->failed_relocation_count = input.failed_relocations();
        summary->maximum_relocation_offset = 0.0f;
        summary->mean_sample_variance = input.mean_sample_variance();
        summary->max_sample_variance = input.max_sample_variance();
        summary->high_variance_count = input.high_variance_probes();
        summary->coefficient_energy = 0.0f;
        summary->filter_visibility_rays = input.filter_visibility_rays();
        for (const dmLightbakerDDF::ProbeData& probe : input.probes())
        {
            const float offset_length = std::sqrt(
                probe.relocation_offset(0) * probe.relocation_offset(0) +
                probe.relocation_offset(1) * probe.relocation_offset(1) +
                probe.relocation_offset(2) * probe.relocation_offset(2));
            summary->maximum_relocation_offset = std::max(
                summary->maximum_relocation_offset, offset_length);
            for (float coefficient : probe.sh_coefficients())
                summary->coefficient_energy += std::abs(coefficient);
            switch (probe.initial_validity())
            {
                case dmLightbakerDDF::PROBE_VALIDITY_INSIDE_GEOMETRY:
                    ++summary->inside_count;
                    break;
                case dmLightbakerDDF::PROBE_VALIDITY_TOO_CLOSE_TO_GEOMETRY:
                    ++summary->too_close_count;
                    break;
                default:
                    break;
            }
            switch (probe.validity())
            {
                case dmLightbakerDDF::PROBE_VALIDITY_VALID:
                    ++summary->valid_count;
                    break;
                case dmLightbakerDDF::PROBE_VALIDITY_RELOCATED:
                    ++summary->relocated_count;
                    break;
                case dmLightbakerDDF::PROBE_VALIDITY_REPAIRED:
                    ++summary->repaired_count;
                    break;
                case dmLightbakerDDF::PROBE_VALIDITY_NO_VALID_RELOCATION:
                    ++summary->unrelocatable_count;
                    break;
                default:
                    break;
            }
        }
        return true;
    }
}

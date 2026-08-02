#include "proto_scene.h"

#include "lightbaker_ddf.pb.h"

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
            for (const std::string& value : data.tags())
            {
                if (value == tag)
                    return true;
            }
            return false;
        }

        bool ConvertLight(const dmLightbakerDDF::BakeLightInstance& source,
                          Light* light,
                          std::string* error)
        {
            if (!source.has_light() || !source.light().has_data() ||
                !source.light().data().has_struct_())
            {
                *error = "Bake light has no Defold struct payload: " + source.component_path();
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
                *error = "Unsupported Defold light type: " + source.component_path();
                return false;
            }
            if (!Color(fields, &light->color) || !Number(fields, "intensity", &light->intensity))
            {
                *error = "Invalid Defold light color/intensity: " + source.component_path();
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

    bool LoadBakeScene(const std::string& path,
                       Scene* scene,
                       std::vector<Light>* lights,
                       BakeOptions* options,
                       std::string* error)
    {
        std::ifstream input(path, std::ios::binary);
        dmLightbakerDDF::BakeScene source;
        if (!input || !source.ParseFromIstream(&input))
        {
            *error = "Failed to parse BakeScene protobuf: " + path;
            return false;
        }
        if (source.format_version() != 1 || !source.has_settings())
        {
            *error = "Unsupported or incomplete BakeScene";
            return false;
        }

        const dmLightbakerDDF::BakeSettings& settings = source.settings();
        options->width = settings.lightmap_width();
        options->height = settings.lightmap_height();
        options->samples = settings.samples_per_texel();
        options->bounces = settings.max_bounces();
        options->padding = settings.padding_texels();
        options->seed = settings.random_seed();
        options->denoise_iterations = settings.denoise_iterations();
        options->firefly_clamp = settings.firefly_clamp();

        scene->materials.clear();
        for (const dmLightbakerDDF::BakeMaterial& source_material : source.materials())
        {
            Material material;
            if (source_material.base_color_size() >= 3)
            {
                material.base_color = {
                    source_material.base_color(0),
                    source_material.base_color(1),
                    source_material.base_color(2)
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
            material.double_sided = source_material.double_sided();
            scene->materials.push_back(material);
        }
        if (scene->materials.empty())
            scene->materials.push_back(Material{});

        scene->triangles.clear();
        for (const dmLightbakerDDF::BakeMeshInstance& instance : source.mesh_instances())
        {
            if (instance.mesh_index() >= static_cast<uint32_t>(source.meshes_size()))
            {
                *error = "BakeMeshInstance references an invalid mesh";
                return false;
            }
            const dmLightbakerDDF::BakeMesh& mesh = source.meshes(instance.mesh_index());
            if (mesh.positions_size() % 3 != 0 || mesh.indices_size() % 3 != 0 ||
                mesh.lightmap_uv_size() / 2 < mesh.positions_size() / 3)
            {
                *error = "Malformed BakeMesh: " + mesh.id();
                return false;
            }
            const Mat4 transform = ReadMatrix(instance.world_transform());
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
                triangle.source = mesh.id();
                if (triangle.material >= scene->materials.size())
                {
                    *error = "BakeMesh references an invalid material: " + mesh.id();
                    return false;
                }
                for (int corner = 0; corner < 3; ++corner)
                {
                    const uint32_t vertex = mesh.indices(triangle_index + corner);
                    if (vertex * 3 + 2 >= static_cast<uint32_t>(mesh.positions_size()))
                    {
                        *error = "BakeMesh index is out of range: " + mesh.id();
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
                    triangle.position[corner] = TransformPoint(transform, position);
                    triangle.normal[corner] = Normalize(TransformNormal(transform, normal));
                    triangle.lightmap_uv[corner] = {
                        mesh.lightmap_uv(vertex * 2) * scale_u + offset_u,
                        mesh.lightmap_uv(vertex * 2 + 1) * scale_v + offset_v
                    };
                }
                scene->triangles.push_back(triangle);
            }
        }
        if (scene->triangles.empty())
        {
            *error = "BakeScene contains no triangles";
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
        if (settings.environment_color_size() == 3)
        {
            Light environment;
            environment.type = LightType::Ambient;
            environment.color = {
                settings.environment_color(0),
                settings.environment_color(1),
                settings.environment_color(2)
            };
            environment.intensity = 1.0f;
            lights->push_back(environment);
        }
        for (const dmLightbakerDDF::BakeLightInstance& source_light : source.lights())
        {
            Light light;
            if (!ConvertLight(source_light, &light, error))
                return false;
            lights->push_back(light);
        }
        return true;
    }
}

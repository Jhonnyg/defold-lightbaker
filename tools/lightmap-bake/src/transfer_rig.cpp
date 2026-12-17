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

#include "transfer_lighting.h"
#include "lightbaker_ddf.pb.h"
#include <google/protobuf/struct.pb.h>
#include <google/protobuf/util/json_util.h>
#include <fstream>
#include <dmsdk/dlib/hash.h>

namespace lightbaker::transfer
{
    namespace
    {
        using google::protobuf::Struct;
        using google::protobuf::Value;

        const Value& Get(const Struct& object, const char* field)
        {
            auto it = object.fields().find(field);
            return it == object.fields().end() ? Value::default_instance() : it->second;
        }

        bool Present(const Value& value)
        {
            return value.kind_case() != Value::KIND_NOT_SET;
        }

        double Number(const Struct& object, const char* key, double fallback = NAN)
        {
            const Value& value = Get(object, key);
            if (!Present(value))
            {
                return fallback;
            }

            return value.kind_case() == Value::kNumberValue ? value.number_value() : NAN;
        }

        bool Flag(const Struct& object, const char* key, bool& result)
        {
            const Value& value = Get(object, key);
            if (!Present(value))
            {
                return true;
            }

            result = value.bool_value();
            return value.kind_case() == Value::kBoolValue;
        }

        bool Vector(const Value& value, Vec3& result, bool color = false)
        {
            const google::protobuf::RepeatedPtrField<Value>& list = value.list_value().values();
            if (list.size() != 3)
            {
                return false;
            }

            for (const Value& v : list)
            {
                if (v.kind_case() != Value::kNumberValue || !std::isfinite(float(v.number_value())) ||
                    (color && v.number_value() < 0))
                {
                    return false;
                }
            }

            result = { float(list[0].number_value()), float(list[1].number_value()), float(list[2].number_value()) };
            return true;
        }

        bool ReadFixture(const Struct& object, Fixture& f)
        {
            const auto& type = Get(object, "type").string_value();
            double group = Number(object, "group");
            float intensity = float(Number(object, "intensity"));
            f.range = float(Number(object, "range"));
            f.clip = float(Number(object, "near_clip", .01));
            if (!(group >= 0 && group < GROUPS && group == std::floor(group)) ||
                !(intensity >= 0 && std::isfinite(intensity)) ||
                !(f.clip >= 0 && f.clip < f.range && std::isfinite(f.range * f.range)) ||
                !Vector(Get(object, "position"), f.position) || !Vector(Get(object, "color"), f.power, true))
            {
                return false;
            }

            f.group = uint32_t(group);
            f.power = f.power * intensity;
            if (!std::isfinite(f.power.x) || !std::isfinite(f.power.y) || !std::isfinite(f.power.z))
            {
                return false;
            }

            if (type == "point")
            {
                return true;
            }

            double angle = Number(object, "angle"), penumbra = Number(object, "penumbra", 0);
            if (type != "spot" || !Vector(Get(object, "direction"), f.direction) ||
                !(angle > 0 && angle < 1.5707963267948966 && penumbra >= 0 && penumbra <= 1))
            {
                return false;
            }

            float length = Length(f.direction);
            if (!(length > 1e-12f && std::isfinite(length)))
            {
                return false;
            }

            f.direction = f.direction / length;
            f.outer = float(std::cos(angle));
            f.inverse_penumbra = float(1 / std::max(1e-6, (1 - f.outer) * penumbra));
            return true;
        }

        bool SnapBounds(Detail& detail, int axis, double lo, double hi, double origin)
        {
            detail.lo[axis] = uint32_t(std::clamp(std::floor((lo - origin) * detail.scale), 0., double(FINE - 1)));
            detail.hi[axis] = uint32_t(std::clamp(std::ceil((hi - origin) * detail.scale), 0., double(FINE - 1)));
            return lo < hi && detail.lo[axis] < detail.hi[axis];
        }

        bool RigError(Error* error, const char* path, const char* message)
        {
            SetError(error, "%s%s%s", path ? path : "", path ? ": " : "", message);
            return false;
        }

        bool ReadDetail(double step, Vec3 lo, Vec3 hi, Graph& graph)
        {
            Vec3 size = graph.upper - graph.origin;
            if (!(step > 0 && step < graph.spacing && std::max({ size.x, size.y, size.z }) / step < FINE - 1) ||
                !std::isfinite(Length(lo)) || !std::isfinite(Length(hi)))
            {
                return false;
            }

            Detail& detail = graph.detail;
            detail.scale = float(1 / step);
            if (!(detail.scale > 0 && std::isfinite(detail.scale * detail.scale * 12)))
            {
                return false;
            }

            return SnapBounds(detail, 0, lo.x, hi.x, graph.origin.x) && SnapBounds(detail, 1, lo.y, hi.y, graph.origin.y) &&
                   SnapBounds(detail, 2, lo.z, hi.z, graph.origin.z);
        }

    }

    bool ReadRig(const char* path, const Scene& scene, Graph& graph, Rig& rig, Error* error)
    {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const std::streamoff bytes = input.tellg();
        if (bytes <= 0 || bytes > 16 * 1024 * 1024)
        {
            return RigError(error, path, "Expected a lighting JSON file up to 16 MiB");
        }

        dmArray<char> text;
        text.SetCapacity((uint32_t)bytes + 1);
        text.SetSize(text.Capacity());
        text[text.Size() - 1] = 0;
        if (!input.seekg(0).read(text.Begin(), bytes))
        {
            return RigError(error, path, "Cannot read rig");
        }

        Value value;
        const bool parsed = google::protobuf::util::JsonStringToMessage({text.Begin(), size_t(bytes)}, &value).ok();
        if (!parsed || value.kind_case() != Value::kStructValue)
        {
            return RigError(error, path, "Expected a JSON lighting object");
        }

        const Struct& object = value.struct_value();
        dmLightbakerDDF::SurfaceGIDesc settings;
        const Value& sky = Get(object, "sky");
        Vec3 color;
        if (Present(sky) && !Vector(sky, color, true))
        {
            return RigError(error, path, "Invalid sky RGB");
        }

        settings.set_sky_red(color.x);
        settings.set_sky_green(color.y);
        settings.set_sky_blue(color.z);
        settings.set_contact_range(float(Number(object, "contact_range", 4)));
        const Value& falloff = Get(object, "falloff");
        if (Present(falloff) && falloff.string_value() != "smooth" && falloff.string_value() != "hard")
        {
            return RigError(error, path, "Expected smooth or hard falloff");
        }

        settings.set_smooth_falloff(falloff.string_value() != "hard");
        double rays = Number(object, "fixed_rays", 0);
        if (!(rays >= 0 && rays <= 4096 && std::fmod(rays, 8) == 0))
        {
            return RigError(error, path, "fixed_rays must be a multiple of eight in [0,4096]");
        }

        settings.set_fixed_rays(uint32_t(rays));
        bool exposed = false, distant = false;
        if (!Flag(object, "exposed_receivers", exposed) || !Flag(object, "distant_bounce", distant))
        {
            return RigError(error, path, "exposed_receivers and distant_bounce must be booleans");
        }

        settings.set_exposed_receivers(exposed);
        settings.set_distant_bounce(distant);
        const Value& box = Get(object, "detail");
        if (Present(box))
        {
            Vec3 lo, hi;
            double step = Number(box.struct_value(), "spacing");
            if (!(step > 0) || !Vector(Get(box.struct_value(), "min"), lo) || !Vector(Get(box.struct_value(), "max"), hi))
            {
                return RigError(error, path, "Invalid detail box or spacing");
            }

            settings.set_detail_spacing(step);
            settings.set_min_x(lo.x);
            settings.set_min_y(lo.y);
            settings.set_min_z(lo.z);
            settings.set_max_x(hi.x);
            settings.set_max_y(hi.y);
            settings.set_max_z(hi.z);
        }

        const Value& lights = Get(object, "lights");
        if (Present(lights) && lights.kind_case() != Value::kListValue)
        {
            return RigError(error, path, "Expected a lights array");
        }

        rig.fixtures.SetCapacity(lights.list_value().values_size());
        for (const Value& light : lights.list_value().values())
        {
            Fixture f = {};
            if (!ReadFixture(light.struct_value(), f))
            {
                SetError(error, "%s: Invalid point or spot fixture at index %u", path, rig.fixtures.Size());
                return false;
            }

            rig.fixtures.Push(f);
        }

        const Value& excluded = Get(object, "shadow_exclude");
        if (Present(excluded) && excluded.kind_case() != Value::kListValue)
        {
            return RigError(error, path, "Expected a shadow_exclude array");
        }

        for (const Value& slot : excluded.list_value().values())
        {
            settings.add_shadow_exclude(slot.string_value());
        }

        return ConfigureRig(settings, scene, graph, rig, error);
    }

    bool ConfigureRig(const dmLightbakerDDF::SurfaceGIDesc& settings, const Scene& scene,
                      Graph& graph, Rig& rig, Error* error)
    {
        Vec3 color{ settings.sky_red(), settings.sky_green(), settings.sky_blue() };
        rig.sky = color * settings.sky_intensity();
        if (!(color.x >= 0 && color.y >= 0 && color.z >= 0 && settings.sky_intensity() >= 0) ||
            !std::isfinite(Length(rig.sky)))
        {
            return RigError(error, 0, "Invalid sky RGB or intensity");
        }

        rig.extent = settings.contact_range();
        if (!(rig.extent >= .001f && rig.extent <= 10000))
        {
            return RigError(error, 0, "Invalid contact_range");
        }

        rig.smooth = settings.smooth_falloff();
        rig.rays = settings.fixed_rays();
        rig.exposed = settings.exposed_receivers();
        rig.distant = settings.distant_bounce();
        if (rig.rays > 4096 || rig.rays % SAMPLE_COUNT)
        {
            return RigError(error, 0, "fixed_rays must be a multiple of eight in [0,4096]");
        }

        if ((rig.exposed || rig.distant) && rig.rays < 64)
        {
            return RigError(error, 0, "exposed_receivers and distant_bounce require 64+ fixed rays");
        }

        if (settings.detail_spacing() != 0 &&
            !ReadDetail(settings.detail_spacing(), { settings.min_x(), settings.min_y(), settings.min_z() },
                        { settings.max_x(), settings.max_y(), settings.max_z() }, graph))
        {
            return RigError(error, 0, "Invalid detail box or spacing (use finer spacing than the outer grid and under 8191 cells per axis)");
        }

        if (scene.materials.size() > UINT32_MAX)
            return RigError(error, 0, "Too many materials for surface transfer");
        rig.excluded.EnsureSize(uint32_t(scene.materials.size()));
        std::fill(rig.excluded.Begin(), rig.excluded.End(), 0);
        for (const auto& slot : settings.shadow_exclude())
        {
            if (slot.empty())
            {
                return RigError(error, 0, "Expected nonempty shadow_exclude names");
            }

            const uint64_t slot_hash = dmHashString64(slot.c_str());
            bool found = false;
            for (uint32_t i = 0; i < scene.materials.size(); ++i)
            {
                if (scene.materials[i].slot_hash == slot_hash)
                {
                    rig.excluded[i] = 1;
                    found = true;
                }
            }

            if (!found)
            {
                SetError(error, "Unknown shadow_exclude material %s", slot.c_str());
                return false;
            }
        }

        for (const Triangle& tri : scene.triangles)
        {
            if (!rig.excluded[tri.material])
            {
                return true;
            }
        }

        return RigError(error, 0, "shadow_exclude removes the entire scene");
    }

}

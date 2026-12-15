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

#include "probe_diagnostics.h"

#include <fstream>
#include <iomanip>
#include <locale>

namespace lightbaker
{
    namespace
    {
        const char* ValidityName(ProbeValidity validity)
        {
            switch (validity)
            {
                case ProbeValidity::Valid: return "valid";
                case ProbeValidity::InsideGeometry: return "inside_geometry";
                case ProbeValidity::TooCloseToGeometry: return "too_close";
                case ProbeValidity::NoValidRelocation: return "no_valid_relocation";
                case ProbeValidity::Relocated: return "relocated";
                case ProbeValidity::Repaired: return "repaired";
                default: return "unknown";
            }
        }

        void WriteEscaped(std::ostream& escaped, const char* value)
        {
            while (*value)
            {
                unsigned char character = *value++;
                switch (character)
                {
                    case '\\': escaped << "\\\\"; break;
                    case '"': escaped << "\\\""; break;
                    case '\b': escaped << "\\b"; break;
                    case '\f': escaped << "\\f"; break;
                    case '\n': escaped << "\\n"; break;
                    case '\r': escaped << "\\r"; break;
                    case '\t': escaped << "\\t"; break;
                    default:
                        if (character < 0x20)
                        {
                            escaped << "\\u" << std::hex << std::setw(4)
                                    << std::setfill('0') << static_cast<uint32_t>(character)
                                    << std::dec << std::setfill(' ');
                        }
                        else
                        {
                            escaped << static_cast<char>(character);
                        }
                        break;
                }
            }
        }

        void Vec3Json(std::ostream& stream, const Vec3& value)
        {
            stream << '[' << value.x << ',' << value.y << ',' << value.z << ']';
        }
    }

    bool WriteProbeDiagnosticsJson(const char* path,
                                   const ProbeBakeResult& result,
                                   const char* source_collection,
                                   Error* error)
    {
        std::ofstream stream(path, std::ios::binary);
        if (!stream)
        {
            SetError(error, "failed to open probe diagnostics JSON: %s", path);
            return false;
        }
        stream.imbue(std::locale::classic());
        stream << std::setprecision(9);
        const ProbeBakeOptions& options = result.options;
        stream << "{\n"
               << "  \"format_version\": 1,\n"
               << "  \"sh_order\": " << options.sh_order << ",\n"
               << "  \"sh_basis\": \""
               << (options.sh_order == 2
                    ? "real_l2_color_major_l00_l1x_l1y_l1z_l2xy_l2yz_l2zz_l2xz_l2xx_minus_yy"
                    : "real_l1_color_major_l00_l1x_l1y_l1z")
               << "\",\n"
               << "  \"source_collection\": \"";
        WriteEscaped(stream, source_collection);
        stream << "\",\n"
               << "  \"grid\": [" << options.count_x << ',' << options.count_y
               << ',' << options.count_z << "],\n"
               << "  \"bounds_min\": ";
        Vec3Json(stream, options.bounds_min);
        stream << ",\n  \"bounds_max\": ";
        Vec3Json(stream, options.bounds_max);
        stream << ",\n"
               << "  \"counts\": {\"total\": " << result.probes.size()
               << ", \"valid\": " << result.valid_probes
               << ", \"relocated\": " << result.relocated_probes
               << ", \"repaired\": " << result.repaired_probes
               << ", \"inside\": " << result.inside_probes
               << ", \"too_close\": " << result.too_close_probes
               << ", \"failed_relocations\": " << result.failed_relocation_probes
               << ", \"unrelocatable\": " << result.unrelocatable_probes << "},\n"
               << "  \"sampling\": {\"samples_per_probe\": " << options.samples
               << ", \"indirect_bounces\": " << options.bounces
               << ", \"random_seed\": " << options.seed
               << ", \"firefly_clamp\": " << options.firefly_clamp
               << ", \"indirect_intensity\": " << options.indirect_intensity
               << ", \"indirect_saturation\": " << options.indirect_saturation
               << ", \"traced_rays\": " << result.traced_rays << "},\n"
               << "  \"placement\": {\"boundary_margin\": " << options.boundary_margin
               << ", \"minimum_clearance\": " << options.minimum_clearance
               << ", \"max_relocation_distance\": " << options.max_relocation_distance
               << ", \"classification_rays\": " << options.classification_rays
               << ", \"filter_visibility_rays\": " << result.filter_visibility_rays << "},\n"
               << "  \"filter\": {\"repair_iterations\": " << options.repair_iterations
               << ", \"filter_iterations\": " << options.filter_iterations
               << ", \"filter_strength\": " << options.filter_strength << "},\n"
               << "  \"variance\": {\"mean\": " << result.mean_sample_variance
               << ", \"max\": " << result.max_sample_variance
               << ", \"warning_threshold\": " << options.variance_warning_threshold
               << ", \"high_variance_probes\": " << result.high_variance_probes << "},\n"
               << "  \"preview_panels\": [\"irradiance\",\"validity\","
                  "\"relocation_distance\",\"sample_variance\"],\n"
               << "  \"probes\": [\n";
        for (size_t index = 0; index < result.probes.size(); ++index)
        {
            const ProbeSample& probe = result.probes[index];
            stream << "    {\"index\": " << index
                   << ", \"validity\": \"" << ValidityName(probe.validity)
                   << "\", \"initial_validity\": \""
                   << ValidityName(probe.initial_validity) << "\", \"grid_position\": ";
            Vec3Json(stream, probe.grid_position);
            stream << ", \"relocation_offset\": ";
            Vec3Json(stream, probe.relocation_offset);
            stream << ", \"relocation_distance\": " << Length(probe.relocation_offset)
                   << ", \"sample_variance\": " << probe.sample_variance << '}';
            stream << (index + 1 == result.probes.size() ? "\n" : ",\n");
        }
        stream << "  ]\n}\n";
        if (!stream)
        {
            SetError(error, "failed to write probe diagnostics JSON: %s", path);
            return false;
        }
        return true;
    }
}

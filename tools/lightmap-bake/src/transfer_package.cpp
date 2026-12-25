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
#include "reflection.h"
#include <algorithm>
#include <dmsdk/dlib/time.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <zlib.h>

namespace lightbaker::transfer
{
    namespace
    {
        constexpr uint32_t BLOCK_SIZE = 256 * 1024;
        constexpr uint32_t HEADER_WORDS = 32;
        constexpr uint32_t STENCIL_WORDS = 9;

        // ST03 layout read by DRP shaders. Offsets are in 32-bit words.
        struct TransferHeader
        {
            uint32_t m_Magic;               // 0
            uint32_t m_PatchCount;          // 1
            uint32_t m_GroupCount;          // 2
            uint32_t m_Reserved;            // 3
            uint32_t m_SiteCount;           // 4
            uint32_t m_GroupOffset;         // 5
            uint32_t m_LinkOffset;          // 6
            uint32_t m_LinkEnd;             // 7
            uint32_t m_DetailScale;         // 8
            uint32_t m_DetailX;             // 9
            uint32_t m_RowOffset;           // 10
            uint32_t m_HighBitsOffset;      // 11
            uint32_t m_AreaOffset;          // 12
            uint32_t m_DetailY;             // 13
            uint32_t m_DetailZ;             // 14
            uint32_t m_Distant;             // 15
            uint32_t m_VertexIndexOffset;   // 16
            uint32_t m_VertexOffset;        // 17
            uint32_t m_VertexMask;          // 18
            uint32_t m_VertexScale;         // 19
            uint32_t m_OriginX;             // 20
            uint32_t m_OriginY;             // 21
            uint32_t m_OriginZ;             // 22
            uint32_t m_CenterX;             // 23
            uint32_t m_CenterY;             // 24
            uint32_t m_CenterZ;             // 25
            uint32_t m_Radius;              // 26
            uint32_t m_VertexCount;         // 27
            uint32_t m_SurfaceOffset;       // 28
            uint32_t m_SurfaceMask;         // 29
            uint32_t m_SurfaceVersion;      // 30
            uint32_t m_LightingOffset;      // 31
        };
        static_assert(sizeof(TransferHeader) == HEADER_WORDS * sizeof(uint32_t), "ST03 header layout");

        uint32_t Bits(float f)
        {
            uint32_t v;
            std::memcpy(&v, &f, sizeof(v));
            return v;
        }

        // Must match the 32-bit finalizer in the DRP receiver shader.
        uint32_t Bucket(uint32_t xy, uint32_t z, uint32_t mask)
        {
            uint32_t k = xy ^ (z * 0x9e3779b9u);
            k = (k ^ (k >> 16)) * 0x7feb352du;
            k = (k ^ (k >> 15)) * 0x846ca68bu;
            return (k ^ (k >> 16)) & mask;
        }

        uint32_t Mask(uint32_t count)
        {
            uint32_t n = 1;
            while (n < count)
            {
                n <<= 1;
            }

            return n - 1;
        }

        uint32_t PackSignedByte(float value)
        {
            return uint32_t(int(std::nearbyint(std::clamp(value, -1.f, 1.f) * 127)) & 255);
        }

        uint32_t PackNormal(Vec3 n)
        {
            return PackSignedByte(n.x) | (PackSignedByte(n.y) << 8) | (PackSignedByte(n.z) << 16);
        }

        float RoundedAxis(float value)
        {
            return std::nearbyint(value * 127) / 127.f;
        }

        struct Record
        {
            uint32_t xy, z_row, normal;
        };

        static_assert(sizeof(Record) == 12, "Each DRP vertex record occupies three words");

        bool CompareRecords(const Record& a, const Record& b)
        {
            return memcmp(&a, &b, sizeof(Record)) < 0;
        }

        bool EqualRecords(const Record& a, const Record& b)
        {
            // On little-endian hosts the hint sorts last. Keep the lowest
            // (most conservative) hint for duplicate vertex bindings.
            return a.xy == b.xy && a.z_row == b.z_row && ((a.normal ^ b.normal) & 0x00ffffffu) == 0;
        }

        // Preserve the bytewise ordering used by existing packages.
        bool ByteOrder(uint32_t a, uint32_t b)
        {
            return std::memcmp(&a, &b, 4) < 0;
        }

        void BindVertices(const Graph& graph, TransferHeader& header, dmArray<Binding>& rows, dmArray<Record>& records)
        {
            Vec3 diagonal = graph.upper - graph.origin;
            Vec3 center = (graph.upper + graph.origin) * .5f;
            float extent = std::max({ diagonal.x, diagonal.y, diagonal.z });
            Vec3 a = graph.origin, b = graph.upper;
            float peak = std::max({ std::abs(a.x), std::abs(a.y), std::abs(a.z), std::abs(b.x), std::abs(b.y), std::abs(b.z) });
            double step = std::max({ extent / 65530., peak * 1.e-5, 1.e-7 });
            float pad = float(step * 2);
            Vec3 origin = graph.origin - Vec3{ pad, pad, pad };
            float scale = float(1. / step);
            header.m_VertexScale = Bits(scale);
            header.m_OriginX = Bits(origin.x);
            header.m_OriginY = Bits(origin.y);
            header.m_OriginZ = Bits(origin.z);
            header.m_CenterX = Bits(center.x);
            header.m_CenterY = Bits(center.y);
            header.m_CenterZ = Bits(center.z);
            header.m_Radius = Bits(Length(diagonal) * .51f);
            dmArray<uint32_t> anchors;
            anchors.SetCapacity(graph.vertices.Size());
            for (const Vertex* v = graph.vertices.Begin(); v != graph.vertices.End(); ++v)
            {
                anchors.Push(v->patch == INVALID ? 0 : (0xffff0000u | v->patch));
            }

            std::sort(anchors.Begin(), anchors.End(), ByteOrder);
            anchors.SetSize(uint32_t(std::unique(anchors.Begin(), anchors.End()) - anchors.Begin()));
            rows.SetCapacity(anchors.Size() + std::min(graph.smooth.Size(), 65536u - anchors.Size()));
            for (const uint32_t* anchor = anchors.Begin(); anchor != anchors.End(); ++anchor)
            {
                rows.Push({ { *anchor, 0, 0, 0 } });
            }

            records.SetCapacity(graph.vertices.Size());
            for (const Vertex* v = graph.vertices.Begin(); v != graph.vertices.End(); ++v)
            {
                if (v->patch == INVALID)
                {
                    continue;
                }

                const uint32_t* match = std::lower_bound(anchors.Begin(), anchors.End(), 0xffff0000u | v->patch, ByteOrder);
                uint32_t row = uint32_t(match - anchors.Begin());
                Vec3 p = (v->position - origin) * scale;
                // Encode the maximum edge in 1/32-cell steps in the spare
                // normal byte. 128..254 are tagged, zero keeps the full path.
                uint32_t hint = 0;
                if (v->span > 0.f && v->span <= 127.f / 32.f)
                {
                    hint = 255u - uint32_t(std::ceil(v->span * 32.f));
                }
                // 127 marks a curved vertex. At the 16-bit row limit keep
                // the existing single patch binding for the remaining vertices.
                if (graph.smooth.Size() && !rows.Full())
                {
                    const Binding& binding = graph.smooth[uint32_t(v - graph.vertices.Begin())];
                    if (binding.taps[0])
                    {
                        hint = 127;
                        if (binding.taps[1] || (binding.taps[0] & 65535u) != v->patch)
                        {
                            row = rows.Size();
                            rows.Push(binding);
                        }
                    }
                }
                uint32_t normal = PackNormal(v->normal) | (hint << 24);
                // Include adjacent cells around quantization boundaries.
                for (uint32_t x = uint32_t(p.x - .04f); x <= uint32_t(p.x + .04f); ++x)
                {
                    for (uint32_t y = uint32_t(p.y - .04f); y <= uint32_t(p.y + .04f); ++y)
                    {
                        for (uint32_t z = uint32_t(p.z - .04f); z <= uint32_t(p.z + .04f); ++z)
                        {
                            if (records.Full())
                            {
                                records.OffsetCapacity(records.Capacity() / 2 + 1);
                            }

                            records.Push({ x | (y << 16), z | (row << 16), normal });
                        }
                    }
                }
            }

            std::sort(records.Begin(), records.End(), CompareRecords);
            records.SetSize(uint32_t(std::unique(records.Begin(), records.End(), EqualRecords) - records.Begin()));
        }

        // Count each bucket, then insert backwards to preserve the original
        // order of records with the same hash. The extra entry ends the last run.
        void BeginIndex(uint32_t* offsets, uint32_t mask)
        {
            for (uint32_t i = 1; i <= mask; ++i)
            {
                offsets[i] += offsets[i - 1];
            }

            offsets[mask + 1] = offsets[mask];
        }

        uint32_t SurfaceBucket(const uint32_t* record, uint32_t mask)
        {
            return Bucket(record[0], record[1] ^ record[2] * 0x85ebca6bu, mask);
        }

        void IndexVertices(uint32_t* offsets, uint32_t mask, uint32_t* out, const dmArray<Record>& vertices)
        {
            for (uint32_t i = 0; i < vertices.Size(); ++i)
            {
                const Record& v = vertices[i];
                ++offsets[Bucket(v.xy, v.z_row & 65535, mask)];
            }

            BeginIndex(offsets, mask);
            for (uint32_t i = vertices.Size(); i > 0; --i)
            {
                const Record& v = vertices[i - 1];
                const uint32_t dest = --offsets[Bucket(v.xy, v.z_row & 65535, mask)];
                memcpy(out + dest * 3, &v, sizeof(Record));
            }
        }

        struct Plane
        {
            double center[3];
            Vec3   normal;
        };

        double Distance(const Plane& a, const Plane& b)
        {
            return std::abs((b.center[0] - a.center[0]) * a.normal.x +
                            (b.center[1] - a.center[1]) * a.normal.y +
                            (b.center[2] - a.center[2]) * a.normal.z);
        }

        void Surfaces(const Graph& graph, uint32_t mask, uint32_t* out)
        {
            out[0] = Bits(graph.origin.x);
            out[1] = Bits(graph.origin.y);
            out[2] = Bits(graph.origin.z);
            out[3] = Bits(float(1. / graph.spacing));
            uint32_t count = graph.patches.Size();
            uint32_t* ids = out + 4 + mask + 2;
            uint32_t* records = ids + count;
            dmArray<Plane> planes;
            planes.SetCapacity(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                Plane p = {};
                for (const Sample& s : graph.patches[i].samples)
                {
                    p.center[0] += s.position.x;
                    p.center[1] += s.position.y;
                    p.center[2] += s.position.z;
                    p.normal += s.geometric;
                }

                p.center[0] = (p.center[0] / SAMPLE_COUNT - graph.origin.x) / graph.spacing;
                p.center[1] = (p.center[1] / SAMPLE_COUNT - graph.origin.y) / graph.spacing;
                p.center[2] = (p.center[2] / SAMPLE_COUNT - graph.origin.z) / graph.spacing;
                if (graph.detail.scale && (graph.patches[i].key & FINE_KEY))
                {
                    for (double& value : p.center)
                    {
                        value *= graph.spacing * graph.detail.scale;
                    }

                    p.center[0] += FINE;
                }

                p.normal = Normalize(p.normal);
                planes.Push(p);
            }

            for (uint32_t i = 0; i < count; ++i)
            {
                uint32_t* row = records + i * STENCIL_WORDS;
                uint64_t key = graph.patches[i].key;
                int xyz[3] = { int(key >> 49), int((key >> 35) & 16383), int((key >> 21) & 16383) };
                uint32_t label = key & 0x1fffffu;
                int axis = label % 6 / 2;
                const Plane& p = planes[i];
                row[0] = xyz[0] | (xyz[1] << 14);
                row[1] = xyz[2];
                row[2] = label;
                row[3] = PackNormal(p.normal);
                // Bit 24 marks the original receiver of two source children.
                // Exclude it from area sums that already include the children.
                if (i < graph.receiver_only.Size() && graph.receiver_only[i])
                    row[3] |= 0x01000000u;
                row[4] = Bits(float((p.center[0] - xyz[0]) * RoundedAxis(p.normal.x) +
                                    (p.center[1] - xyz[1]) * RoundedAxis(p.normal.y) +
                                    (p.center[2] - xyz[2]) * RoundedAxis(p.normal.z)));
                // Project the 3x3 stencil into the face plane. Keep the nearest
                // compatible plane within 0.2 cells at each of its eight taps.
                int slot = 0;
                for (int v = -1; v <= 1; ++v)
                {
                    for (int u = -1; u <= 1; ++u)
                    {
                        if (!u && !v)
                        {
                            continue;
                        }

                        double best = .2;
                        uint32_t neighbor = 65535;
                        for (int depth : { 0, -1, 1 })
                        {
                            int c[3] = { xyz[0], xyz[1], xyz[2] };
                            c[axis] += depth;
                            c[(axis + 1) % 3] += u;
                            c[(axis + 2) % 3] += v;
                            if (unsigned(c[0]) > 16383 || unsigned(c[1]) > 16383 || unsigned(c[2]) > 16383)
                            {
                                continue;
                            }

                            if (graph.detail.scale && ((c[0] ^ xyz[0]) & FINE))
                            {
                                continue;
                            }

                            uint64_t k = (uint64_t(c[0]) << 49) | (uint64_t(c[1]) << 35) | (uint64_t(c[2]) << 21) | label;
                            const uint32_t* j = graph.lookup.Get(k);
                            if (!j || Dot(p.normal, planes[*j].normal) <= .96f)
                            {
                                continue;
                            }

                            double error = std::max(Distance(p, planes[*j]), Distance(planes[*j], p));
                            if (error < best)
                            {
                                best = error;
                                neighbor = *j;
                            }
                        }

                        row[5 + slot / 2] |= neighbor << (16 * (slot % 2));
                        ++slot;
                    }
                }
            }

            uint32_t* offsets = out + 4;
            for (uint32_t i = 0; i < count; ++i)
            {
                ++offsets[SurfaceBucket(records + i * STENCIL_WORDS, mask)];
            }

            BeginIndex(offsets, mask);
            for (uint32_t i = count; i > 0; --i)
            {
                uint32_t bucket = SurfaceBucket(records + (i - 1) * STENCIL_WORDS, mask);
                ids[--offsets[bucket]] = i - 1;
            }
        }

        struct ReceiverUV
        {
            float row_hint;
            float signature;
        };
        static_assert(sizeof(ReceiverUV) == 8, "DBR1 uses two floats per vertex");

        // Resolve duplicates in the same order as gi_find_row. In particular a
        // crease can have several records at one position with different hints.
        ReceiverUV Receiver(const Vertex& vertex, const uint32_t* g, uint32_t tag)
        {
            if (vertex.patch == INVALID)
            {
                return {};
            }

            float grid[4];
            memcpy(grid, g + 19, sizeof(grid));
            Vec3 p = (vertex.position - Vec3{ grid[1], grid[2], grid[3] }) * grid[0];
            uint32_t xy = uint32_t(p.x) | (uint32_t(p.y) << 16);
            uint32_t z = uint32_t(p.z);
            uint32_t bucket = g[16] + Bucket(xy, z, g[18]);
            const uint32_t* best = nullptr;
            float score = .65f;
            for (uint32_t j = g[bucket]; j < g[bucket + 1]; ++j)
            {
                const uint32_t* record = g + g[17] + j * 3;
                if (record[0] != xy || (record[1] & 65535) != z)
                {
                    continue;
                }

                uint32_t packed = record[2];
                Vec3 normal = { int8_t(packed) / 127.f, int8_t(packed >> 8) / 127.f, int8_t(packed >> 16) / 127.f };
                float candidate = Dot(normal, vertex.normal);
                if (candidate > score)
                {
                    best = record;
                    score = candidate;
                }
            }

            if (!best)
            {
                return {};
            }

            // Match receiver_vertex.glsl. Both integers fit exactly in a float.
            // A changed pose or a different graph must take the spatial path.
            uint32_t code = ((best[1] >> 16) << 8) | (best[2] >> 24);
            uint32_t key = Bucket(xy ^ PackNormal(vertex.normal), z ^ code ^ (tag & 0x7fffff), 0x3fffff);
            return { code / 256.f, -float(0x400000 + key) };
        }

        // Scratch stream in BakeScene mesh-instance order. Bob alone owns the
        // generated assets. Never overwrite another request or authored file.
        bool SaveBindings(const Graph& graph, const uint32_t* g, uint32_t tag, const char* path)
        {
            FILE* file = std::fopen(path, "wbx");
            if (!file)
            {
                return false;
            }

            uint32_t header[] = { 0x31524244, graph.vertices.Size(), tag }; // DBR1
            bool ok = std::fwrite(header, sizeof(header), 1, file) == 1;
            const uint32_t batch = 1024;
            ReceiverUV values[batch];
            uint32_t bound = 0;
            for (uint32_t i = 0; ok && i < graph.vertices.Size(); i += batch)
            {
                uint32_t count = std::min(batch, graph.vertices.Size() - i);
                for (uint32_t j = 0; j < count; ++j)
                {
                    values[j] = Receiver(graph.vertices[i + j], g, tag);
                    bound += values[j].signature != 0;
                }
                ok = std::fwrite(values, sizeof(ReceiverUV), count, file) == count;
            }

            if (std::fclose(file) != 0 || !ok)
            {
                std::remove(path);
                return false;
            }

            std::printf("Surface GI binding candidates: %u of %u vertices, %u spatial fallbacks\n",
                        bound, graph.vertices.Size(), graph.vertices.Size() - bound);
            return true;
        }

        // Each stream can be inflated independently by drp/features/gi/package.lua.
        bool Save(const dmArray<uint32_t>& words, const char* path, const Graph& graph, const char* bindings,
                  Reflections* reflections, Error* error)
        {
            uint32_t bytes = words.Size() * 4;
            uint32_t prefix[2] = { 0x315a4744, bytes }; // DGZ1
            uint32_t tag = bytes;
            const uint64_t stamp = dmTime::GetTime();
            char staged[sizeof(ResourcePath) + 32];
            int path_length = snprintf(staged, sizeof(staged), "%s.%llu.tmp", path, (unsigned long long)stamp);
            if (path_length < 0 || (size_t)path_length >= sizeof(staged))
            {
                SetError(error, "Transfer output path too long");
                return false;
            }
            FILE* file = std::fopen(staged, "wbx");
            if (!file)
            {
                SetError(error, "Cannot open output: %s", staged);
                return false;
            }

            dmArray<uint8_t> block;
            block.SetCapacity(uint32_t(compressBound(BLOCK_SIZE)));
            bool ok = std::fwrite(prefix, 1, sizeof(prefix), file) == sizeof(prefix);
            const uint8_t* src = reinterpret_cast<const uint8_t*>(words.Begin());
            while (ok && bytes)
            {
                uint32_t n = std::min(bytes, BLOCK_SIZE);
                uLongf size = block.Capacity();
                ok = compress2(block.Begin(), &size, src, n, 3) == Z_OK;
                uint32_t length = uint32_t(size);
                ok = ok && std::fwrite(&length, 4, 1, file) == 1 &&
                     std::fwrite(block.Begin(), 1, length, file) == length;
                if (ok && (bindings || reflections))
                {
                    // Same DGZ1 fingerprint as DRP's package reader.
                    uint32_t checksum;
                    memcpy(&checksum, block.Begin() + length - 4, sizeof(checksum));
                    tag = tag * 65599u + length + checksum;
                }
                bytes -= n;
                src += n;
            }

            ok = std::fclose(file) == 0 && ok;
            if (ok && bindings && !SaveBindings(graph, words.Begin() + 4, tag, bindings))
            {
                std::remove(staged);
                SetError(error, "Cannot write receiver bindings: %s", bindings);
                return false;
            }
            if (ok && reflections && !SaveReflections(*reflections, tag, error))
            {
                if (bindings) std::remove(bindings);
                std::remove(staged);
                return false;
            }
            std::error_code ec;
            if (ok)
            {
                std::filesystem::rename(staged, path, ec);
            }

            if (!ok || ec)
            {
                if (ok && reflections) std::remove(reflections->output);
                if (ok && bindings) std::remove(bindings);
                std::remove(staged);
                SetError(error, "Cannot publish transfer package: %s", path);
                return false;
            }

            return true;
        }

    }

    bool WritePackage(const Graph& graph, const Lighting* lighting, const char* output, const char* bindings,
                      Reflections* reflections, Error* error)
    {
        const uint32_t count = graph.patches.Size();
        const uint32_t endian = 1;
        if (*reinterpret_cast<const uint8_t*>(&endian) != 1)
        {
            SetError(error, "Surface transfer requires a little-endian host");
            return false;
        }

        // Group zero pads unused links. Each other group references one hit patch.
        dmArray<uint32_t> group;
        group.EnsureSize(count);
        std::fill(group.Begin(), group.End(), 0);
        bool padding = false;
        for (const uint32_t* p = graph.links.Begin(); p != graph.links.End(); ++p)
        {
            if (*p >> 16)
            {
                group[*p & 65535] = 1;
            }
            else
            {
                padding = true;
            }
        }

        uint32_t groups = padding;
        for (uint32_t i = 0; i < count; ++i)
        {
            group[i] = group[i] ? groups++ : INVALID;
        }

        TransferHeader header = {};
        dmArray<Binding> rows;
        dmArray<Record> vertices;
        BindVertices(graph, header, rows, vertices);
        header.m_Magic = 0x33305453; // ST03
        header.m_PatchCount = count;
        header.m_SiteCount = graph.receiver_count;
        header.m_GroupCount = groups;
        header.m_GroupOffset = HEADER_WORDS;
        header.m_LinkOffset = header.m_GroupOffset + 2 * groups;
        header.m_LinkEnd = header.m_HighBitsOffset = header.m_LinkOffset + count * LINK_COUNT;
        // The format reserves four additional group bits per link. Single
        // patch groups fit in 16 bits, so those words stay zero.
        header.m_RowOffset = header.m_HighBitsOffset + count * 16;
        header.m_AreaOffset = header.m_RowOffset + 4 * rows.Size();
        header.m_VertexIndexOffset = header.m_AreaOffset + groups;
        header.m_VertexMask = Mask((vertices.Size() + 1) / 2);
        header.m_VertexOffset = header.m_VertexIndexOffset + header.m_VertexMask + 2;
        header.m_VertexCount = vertices.Size();
        header.m_SurfaceOffset = header.m_VertexOffset + 3 * vertices.Size();
        header.m_SurfaceMask = Mask(2 * count);
        header.m_SurfaceVersion = count == graph.receiver_count ? 1 : 2;
        uint32_t words = header.m_SurfaceOffset + 4 + header.m_SurfaceMask + 2 + count * (STENCIL_WORDS + 1);
        if (graph.detail.scale)
        {
            header.m_DetailScale = Bits(graph.detail.scale);
            header.m_DetailX = graph.detail.lo[0] | (graph.detail.hi[0] << 16);
            header.m_DetailY = graph.detail.lo[1] | (graph.detail.hi[1] << 16);
            header.m_DetailZ = graph.detail.lo[2] | (graph.detail.hi[2] << 16);
        }

        if (lighting)
        {
            header.m_Distant = lighting->distant;
            header.m_LightingOffset = words;
            words += 1 + count * TILE_WORDS;
        }

        uint32_t samples = count * SAMPLE_COUNT * 13;
        dmArray<uint32_t> data;
        data.SetCapacity(4 + words + samples);
        data.SetSize(data.Capacity());
        std::fill(data.Begin(), data.End(), 0);
        data[0] = lighting ? 0x34494744 : 0x32494744; // DGI4 or DGI2
        data[1] = words;
        data[2] = samples;
        data[3] = rows.Size();
        uint32_t* g = data.Begin() + 4;
        memcpy(g, &header, sizeof(header));
        if (lighting)
        {
            g[header.m_LightingOffset] = Bits(lighting->extent);
            std::memcpy(g + header.m_LightingOffset + 1, lighting->tiles.Begin(), count * sizeof(Tile));
        }

        uint32_t* dst = g + words;
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t id = group[i];
            if (id != INVALID)
            {
                g[header.m_GroupOffset + 2 * id] = i;
                g[header.m_GroupOffset + 2 * id + 1] = i + 1;
                g[header.m_AreaOffset + id] = Bits(graph.patches[i].samples[0].area);
            }

            for (const Sample& s : graph.patches[i].samples)
            {
                for (Vec3 v : { s.position, s.geometric, s.normal, s.diffuse_over_pi })
                {
                    *dst++ = Bits(v.x);
                    *dst++ = Bits(v.y);
                    *dst++ = Bits(v.z);
                }

                *dst++ = Bits(s.area);
            }
        }

        for (uint32_t i = 0; i < graph.links.Size(); ++i)
        {
            uint32_t link = graph.links[i];
            if (link >> 16)
            {
                g[header.m_LinkOffset + i] = (link & 0xffff0000u) | group[link & 65535];
            }
        }

        for (uint32_t i = 0; i < rows.Size(); ++i)
        {
            std::memcpy(g + header.m_RowOffset + 4 * i, rows[i].taps, sizeof(rows[i].taps));
        }

        IndexVertices(g + header.m_VertexIndexOffset, header.m_VertexMask, g + header.m_VertexOffset, vertices);
        Surfaces(graph, header.m_SurfaceMask, g + header.m_SurfaceOffset);
        std::printf("%s: %u source groups, %u links per patch, %u binding rows, %u vertex records\n",
                    lighting ? "DGI4" : "DGI2", groups, LINK_COUNT, rows.Size(), vertices.Size());
        return Save(data, output, graph, bindings, reflections, error);
    }

}

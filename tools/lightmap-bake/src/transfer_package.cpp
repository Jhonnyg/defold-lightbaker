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
#include <algorithm>
#include <chrono>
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

        uint32_t Bits(float f)
        {
            uint32_t v;
            std::memcpy(&v,&f,sizeof(v));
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
            while (n < count) n <<= 1;
            return n - 1;
        }

        uint32_t PackNormal(Vec3 n)
        {
            auto snorm = [](float x) {
                return uint32_t(int(std::nearbyint(std::clamp(x,-1.f,1.f)*127)) & 255);
            };
            return snorm(n.x) | (snorm(n.y)<<8) | (snorm(n.z)<<16);
        }

        struct Record
        {
            uint32_t xy, z_row, normal;
        };

        // Python's reference encoder sorts fixed-size records bytewise.
        bool ByteOrder(uint32_t a, uint32_t b)
        {
            return std::memcmp(&a,&b,4)<0;
        }

        void BindVertices(const Graph& graph, uint32_t* header, dmArray<uint32_t>& rows, dmArray<Record>& records)
        {
            Vec3 diagonal = graph.upper-graph.origin;
            Vec3 center = (graph.upper+graph.origin)*.5f;
            float extent = std::max({diagonal.x,diagonal.y,diagonal.z});
            Vec3 a = graph.origin, b = graph.upper;
            float peak = std::max({std::abs(a.x),std::abs(a.y),std::abs(a.z),std::abs(b.x),std::abs(b.y),std::abs(b.z)});
            double step = std::max({extent/65530.,peak*1.e-5,1.e-7});
            float pad = float(step*2);
            Vec3 origin = graph.origin-Vec3{pad,pad,pad};
            float scale = float(1./step);
            header[19] = Bits(scale);
            header[20] = Bits(origin.x);
            header[21] = Bits(origin.y);
            header[22] = Bits(origin.z);
            header[23] = Bits(center.x);
            header[24] = Bits(center.y);
            header[25] = Bits(center.z);
            header[26] = Bits(Length(diagonal)*.51f);
            rows.SetCapacity(graph.vertices.Size());
            for (const Vertex* v = graph.vertices.Begin(); v != graph.vertices.End(); ++v)
                rows.Push(v->patch == INVALID ? 0 : (0xffff0000u | v->patch));
            std::sort(rows.Begin(),rows.End(),ByteOrder);
            rows.SetSize(std::unique(rows.Begin(),rows.End())-rows.Begin());

            records.SetCapacity(graph.vertices.Size());
            for (const Vertex* v = graph.vertices.Begin(); v != graph.vertices.End(); ++v)
            {
                if (v->patch == INVALID) continue;
                uint32_t row = std::lower_bound(rows.Begin(),rows.End(),0xffff0000u | v->patch,ByteOrder)-rows.Begin();
                Vec3 p = (v->position-origin)*scale;
                // Include adjacent cells around quantization boundaries.
                for (uint32_t x = uint32_t(p.x-.04f); x <= uint32_t(p.x+.04f); ++x)
                    for (uint32_t y = uint32_t(p.y-.04f); y <= uint32_t(p.y+.04f); ++y)
                        for (uint32_t z = uint32_t(p.z-.04f); z <= uint32_t(p.z+.04f); ++z)
                        {
                            if (records.Full())
                                records.OffsetCapacity(records.Capacity()/2 + 1);
                            records.Push({x | (y<<16), z | (row<<16), PackNormal(v->normal)});
                        }
            }
            static_assert(sizeof(Record) == 12);
            std::sort(records.Begin(),records.End(),[](const Record& a, const Record& b){
                return std::memcmp(&a,&b,sizeof(Record))<0;
            });
            records.SetSize(std::unique(records.Begin(),records.End(),[](const Record& a, const Record& b){
                return !std::memcmp(&a,&b,sizeof(Record));
            })-records.Begin());
        }

        // Build a prefix index with stable insertion order inside each bucket.
        template<class Hash, class Store>
        void Index(uint32_t* offsets, uint32_t mask, uint32_t count, Hash hash, Store store)
        {
            std::fill(offsets,offsets+mask+2,0);
            for (uint32_t i = 0; i < count; ++i)
                ++offsets[hash(i)+1];
            for (uint32_t i = 1; i <= mask+1; ++i)
                offsets[i] += offsets[i-1];
            for (uint32_t i = count; i > 0; --i)
                store(--offsets[hash(i-1)+1],i-1);
            for (uint32_t i = 0; i <= mask; ++i)
                offsets[i] = offsets[i+1];
            offsets[mask+1] = count;
        }

        struct Plane
        {
            double center[3];
            Vec3 normal;
        };

        double Distance(const Plane& a, const Plane& b)
        {
            return std::abs((b.center[0]-a.center[0])*a.normal.x +
                            (b.center[1]-a.center[1])*a.normal.y +
                            (b.center[2]-a.center[2])*a.normal.z);
        }

        void Surfaces(const Graph& graph, uint32_t mask, uint32_t* out)
        {
            out[0] = Bits(graph.origin.x);
            out[1] = Bits(graph.origin.y);
            out[2] = Bits(graph.origin.z);
            out[3] = Bits(float(1./graph.spacing));
            uint32_t count = graph.patches.Size();
            uint32_t* ids = out+4+mask+2;
            uint32_t* records = ids+count;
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
                p.center[0] = (p.center[0]/SAMPLE_COUNT - graph.origin.x)/graph.spacing;
                p.center[1] = (p.center[1]/SAMPLE_COUNT - graph.origin.y)/graph.spacing;
                p.center[2] = (p.center[2]/SAMPLE_COUNT - graph.origin.z)/graph.spacing;
                if (graph.detail.scale && (graph.patches[i].key & FINE_KEY))
                {
                    for (double& value : p.center)
                        value *= graph.spacing * graph.detail.scale;
                    p.center[0] += FINE;
                }
                p.normal = Normalize(p.normal);
                planes.Push(p);
            }
            for (uint32_t i = 0; i < count; ++i)
            {
                uint32_t* row = records+i*STENCIL_WORDS;
                uint64_t key = graph.patches[i].key;
                int xyz[3] = {int(key>>49), int((key>>35)&16383), int((key>>21)&16383)};
                uint32_t label = key & 0x1fffffu;
                int axis = label%6/2;
                const Plane& p = planes[i];
                row[0] = xyz[0] | (xyz[1]<<14);
                row[1] = xyz[2];
                row[2] = label;
                row[3] = PackNormal(p.normal);
                auto round_axis = [](float n) { return std::nearbyint(n*127)/127.f; };
                row[4] = Bits(float((p.center[0]-xyz[0])*round_axis(p.normal.x) +
                                    (p.center[1]-xyz[1])*round_axis(p.normal.y) +
                                    (p.center[2]-xyz[2])*round_axis(p.normal.z)));
                // Project the 3x3 stencil into the face plane. Keep the nearest
                // compatible plane within 0.2 cells at each of its eight taps.
                int slot = 0;
                for (int v = -1; v <= 1; ++v)
                    for (int u = -1; u <= 1; ++u)
                    {
                        if (!u && !v) continue;
                        double best = .2;
                        uint32_t neighbor = 65535;
                        for (int depth : {0,-1,1})
                        {
                            int c[3] = {xyz[0],xyz[1],xyz[2]};
                            c[axis] += depth;
                            c[(axis+1)%3] += u;
                            c[(axis+2)%3] += v;
                            if (unsigned(c[0])>16383 || unsigned(c[1])>16383 || unsigned(c[2])>16383) continue;
                            if (graph.detail.scale && ((c[0] ^ xyz[0]) & FINE)) continue;
                            uint64_t k = (uint64_t(c[0])<<49) | (uint64_t(c[1])<<35) | (uint64_t(c[2])<<21) | label;
                            const uint32_t* j = graph.lookup.Get(k);
                            if (!j || Dot(p.normal,planes[*j].normal)<=.96f) continue;
                            double error = std::max(Distance(p,planes[*j]),Distance(planes[*j],p));
                            if (error < best) { best = error; neighbor = *j; }
                        }
                        row[5+slot/2] |= neighbor << (16*(slot%2));
                        ++slot;
                    }
            }
            Index(out+4,mask,count,[&](uint32_t i){
                const uint32_t* r = records+i*STENCIL_WORDS;
                return Bucket(r[0],r[1] ^ r[2]*0x85ebca6bu,mask);
            },[&](uint32_t dest,uint32_t i){ids[dest]=i;});
        }

        // Each stream can be inflated independently by drp/features/gi/package.lua.
        bool Save(const dmArray<uint32_t>& words, const char* path, std::string* error)
        {
            uint32_t bytes = words.Size()*4;
            uint32_t prefix[2] = {0x315a4744,bytes}; // DGZ1
            auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            std::string staged = std::string(path) + "." + std::to_string(stamp) + ".tmp";
            FILE* file = std::fopen(staged.c_str(),"wbx");
            if (!file)
            {
                *error = "Cannot open output: " + staged;
                return false;
            }
            dmArray<uint8_t> block;
            block.SetCapacity(compressBound(BLOCK_SIZE));
            bool ok = std::fwrite(prefix,1,sizeof(prefix),file) == sizeof(prefix);
            const uint8_t* src = reinterpret_cast<const uint8_t*>(words.Begin());
            while (ok && bytes)
            {
                uint32_t n = std::min(bytes,BLOCK_SIZE);
                uLongf size = block.Capacity();
                ok = compress2(block.Begin(),&size,src,n,3) == Z_OK;
                uint32_t length = uint32_t(size);
                ok = ok && std::fwrite(&length,4,1,file) == 1 &&
                     std::fwrite(block.Begin(),1,length,file) == length;
                bytes -= n;
                src += n;
            }
            ok = std::fclose(file) == 0 && ok;
            std::error_code ec;
            if (ok) std::filesystem::rename(staged,path,ec);
            if (!ok || ec)
            {
                std::remove(staged.c_str());
                *error = std::string("Cannot publish transfer package: ")+path;
                return false;
            }
            return true;
        }
    }

    bool WritePackage(const Graph& graph, const Lighting* lighting, const char* output, std::string* error)
    {
        const uint32_t count = graph.patches.Size();
        const uint32_t endian = 1;
        if (*reinterpret_cast<const uint8_t*>(&endian) != 1)
        {
            *error = "Surface transfer requires a little-endian host";
            return false;
        }
        // Group zero pads unused links. Each other group references one hit patch.
        dmArray<uint32_t> group;
        group.SetCapacity(count);
        group.SetSize(count);
        std::fill(group.Begin(),group.End(),0);
        bool padding = false;
        for (const uint32_t* p = graph.links.Begin(); p != graph.links.End(); ++p)
        {
            if (*p >> 16) group[*p & 65535] = 1;
            else padding = true;
        }
        uint32_t groups = padding;
        for (uint32_t i = 0; i < count; ++i)
            group[i] = group[i] ? groups++ : INVALID;

        uint32_t h[HEADER_WORDS] = {};
        dmArray<uint32_t> rows;
        dmArray<Record> vertices;
        BindVertices(graph,h,rows,vertices);
        h[0] = 0x33305453; // ST03
        h[1] = h[4] = count;
        h[2] = groups;
        h[5] = HEADER_WORDS;
        h[6] = h[5]+2*groups;
        h[7] = h[11] = h[6]+count*LINK_COUNT;
        // The format reserves four additional group bits per link. Single
        // patch groups fit in 16 bits, so those words stay zero.
        h[10] = h[11]+count*16;
        h[12] = h[10]+4*rows.Size();
        h[16] = h[12]+groups;
        h[18] = Mask((vertices.Size()+1)/2);
        h[17] = h[16]+h[18]+2;
        h[27] = vertices.Size();
        h[28] = h[17]+3*vertices.Size();
        h[29] = Mask(2*count);
        h[30] = 1;
        uint32_t words = h[28]+4+h[29]+2+count*(STENCIL_WORDS+1);
        if (graph.detail.scale)
        {
            h[8] = Bits(graph.detail.scale);
            const int axis[3] = {9,13,14};
            for (int i = 0; i < 3; ++i)
                h[axis[i]] = graph.detail.lo[i] | (graph.detail.hi[i] << 16);
        }
        if (lighting)
        {
            h[15] = lighting->distant;
            h[31] = words;
            words += 1 + count * TILE_WORDS;
        }
        uint32_t samples = count*SAMPLE_COUNT*13;
        dmArray<uint32_t> data;
        data.SetCapacity(4+words+samples);
        data.SetSize(data.Capacity());
        std::fill(data.Begin(),data.End(),0);
        data[0] = lighting ? 0x34494744 : 0x32494744; // DGI4 or DGI2
        data[1] = words;
        data[2] = samples;
        data[3] = rows.Size();
        uint32_t* g = data.Begin()+4;
        std::copy(h,h+HEADER_WORDS,g);
        if (lighting)
        {
            g[h[31]] = Bits(lighting->extent);
            std::memcpy(g + h[31] + 1, lighting->tiles.Begin(), count * sizeof(Tile));
        }
        uint32_t* dst = g+words;
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t id = group[i];
            if (id != INVALID)
            {
                g[h[5]+2*id] = i;
                g[h[5]+2*id+1] = i+1;
                g[h[12]+id] = Bits(graph.patches[i].samples[0].area);
            }
            for (const Sample& s : graph.patches[i].samples)
            {
                for (Vec3 v : {s.position,s.geometric,s.normal,s.diffuse_over_pi})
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
            if (link >> 16) g[h[6]+i] = (link & 0xffff0000u) | group[link & 65535];
        }
        for (uint32_t i = 0; i < rows.Size(); ++i)
            g[h[10]+4*i] = rows[i];
        Index(g+h[16],h[18],vertices.Size(),[&](uint32_t i){
            return Bucket(vertices[i].xy,vertices[i].z_row&65535,h[18]);
        },[&](uint32_t dest,uint32_t i){
            std::memcpy(g+h[17]+dest*3,&vertices[i],sizeof(Record));
        });
        Surfaces(graph,h[29],g+h[28]);
        std::printf("%s: %u source groups, %u links per patch, %u binding rows, %u vertex records\n",
                    lighting ? "DGI4" : "DGI2", groups,LINK_COUNT,rows.Size(),vertices.Size());
        return Save(data,output,error);
    }
}

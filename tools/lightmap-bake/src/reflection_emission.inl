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

// Included by reflection.cpp. Small luminous triangles can lie entirely
// between capture rays. Integrate their visible solid angles independently
// of the surface lookup, with no additional inverse-square attenuation.
struct EmitterSample
{
    Vec3 direction, flux;
    float inverse_range;
};

struct Emission
{
    dmArray<uint32_t> base, sharp;
    dmArray<uint16_t> sources;
};

struct Radiance
{
    double rgb[3];
    double moment[4];
};

struct Integration
{
    const Capture& ctx;
    dmArray<EmitterSample> samples;
    dmArray<Radiance> filtered;
    dmArray<Vec3> cube;
};

static double Kernel(double mu, double roughness)
{
    double a2 = roughness * roughness * roughness * roughness;
    double d = 1 + (a2 - 1) * (.5 + .5 * mu);
    return mu / (d * d);
}

struct EmissionBatch
{
    const EmitterSample* samples;
    uint32_t count;
    Radiance* filtered;
};

static uint64_t FilterEmission(const void* context, uint32_t i)
{
    const EmissionBatch& work = *static_cast<const EmissionBatch*>(context);
    const uint32_t w = SIDE + 2;
    float x = (2 * int(i % w) - 1.f) / SIDE - 1;
    float y = (2 * int(i / w % w) - 1.f) / SIDE - 1;
    Vec3 axis = Direction(i / (w*w), x, y);
    for (uint32_t j = 0; j < work.count; ++j)
    {
        const EmitterSample& s = work.samples[j];
        double mu = std::min(1.f, Dot(axis, s.direction));
        if (mu <= 0) continue;
        for (uint32_t k = 0; k < 3; ++k)
        {
            double weight = Kernel(mu, LEVELS[k]);
            Radiance& output = work.filtered[k*DEPTH_COUNT+i];
            output.rgb[0] += weight * s.flux.x;
            output.rgb[1] += weight * s.flux.y;
            output.rgb[2] += weight * s.flux.z;
            if (k == 2)
            {
                double energy = weight * Luminance(s.flux);
                output.moment[0] += energy * s.direction.x;
                output.moment[1] += energy * s.direction.y;
                output.moment[2] += energy * s.direction.z;
                output.moment[3] += energy * s.inverse_range;
            }
        }
    }
    return 0;
}

static void FlushEmission(Integration& work)
{
    if (!work.samples.Size()) return;
    EmissionBatch batch = {work.samples.Begin(), work.samples.Size(), work.filtered.Begin()};
    RunBakeJobs("Emitter", FilterEmission, &batch, DEPTH_COUNT, 32);
    work.samples.SetSize(0);
}

static float Span(float a, float b, float c)
{
    return std::max({a,b,c}) - std::min({a,b,c});
}

struct Corner { Vec3 point; Vec2 uv; };

static Corner Midpoint(Corner a, Corner b)
{
    return {(a.point+b.point)*.5f, {(a.uv.x+b.uv.x)*.5f, (a.uv.y+b.uv.y)*.5f}};
}

static void SampleEmitter(Integration& work, uint32_t id, const Material& material,
                          Corner a, Corner b, Corner c, uint32_t level, bool fine)
{
    Vec3 x = Normalize(a.point), y = Normalize(b.point), z = Normalize(c.point);
    float width = std::max({Span(x.x,y.x,z.x), Span(x.y,y.y,z.y), Span(x.z,y.z,z.z)});
    bool texture = material.emissive_texture.texture >= 0 &&
        std::max(Span(a.uv.x,b.uv.x,c.uv.x), Span(a.uv.y,b.uv.y,c.uv.y)) > .125f;
    if (level && (texture || width > (fine ? .006f : .04f)))
    {
        Corner ab = Midpoint(a,b), bc = Midpoint(b,c), ca = Midpoint(c,a);
        SampleEmitter(work,id,material,a,ab,ca,level-1,fine);
        SampleEmitter(work,id,material,ab,b,bc,level-1,fine);
        SampleEmitter(work,id,material,ca,bc,c,level-1,fine);
        SampleEmitter(work,id,material,ab,bc,ca,level-1,fine);
        return;
    }

    double det = Dot(x, Cross(y-x,z-x));
    if (material.double_sided ? fabs(det) <= 1.e-15 : det >= -1.e-15) return;
    Vec3 center = (a.point+b.point+c.point)/3.f;
    float distance = Length(center);
    if (distance <= 1.e-5f) return;
    Vec3 ray = center / distance;
    SurfaceHit hit;
    if (!work.ctx.tracer.Intersect(work.ctx.eye, ray, 0, 1.e30f, &hit, false) || hit.triangle != id) return;

    double omega = 2*atan2(fabs(det), 1.0 + Dot(x,y) + Dot(y,z) + Dot(z,x));
    Vec3 flux = work.ctx.tracer.SampleMaterial(hit.material, hit.texcoord).emissive * float(omega);
    if (fine)
    {
        work.cube[CaptureIndex(ray)] += flux;
    }
    else
    {
        work.samples.Push({ray, flux, 1.f/distance});
        if (work.samples.Full()) FlushEmission(work);
    }
}

static uint32_t RGB9E5(Vec3 rgb)
{
    rgb = Clamp(rgb, 0, 65408);
    float peak = std::max({rgb.x, rgb.y, rgb.z, 1.f/65536});
    int exponent;
    frexpf(peak, &exponent);
    exponent += 15;
    if (ldexpf(peak, 24-exponent) >= 511.5f && exponent < 31) ++exponent;
    float scale = ldexpf(1, 24-exponent);
    return uint32_t(rgb.x*scale+.5f) | (uint32_t(rgb.y*scale+.5f) << 9) |
           (uint32_t(rgb.z*scale+.5f) << 18) | (uint32_t(exponent) << 27);
}

static double CubeArea(int x, int y)
{
    double u = 2.*x/CAPTURE - 1, v = 2.*y/CAPTURE - 1;
    return atan2(u*v, sqrt(u*u+v*v+1));
}

static void CaptureEmission(const Capture& ctx, const dmArray<uint32_t>& faces,
                            const uint16_t* sharp_lookup, uint32_t sharp_count, Emission& out)
{
    Integration work = {ctx, {}, {}, {}};
    // Limit temporary storage even for scenes with many emissive triangles.
    work.samples.SetCapacity(32768);
    work.filtered.EnsureSize(BASE_COUNT);
    memset(work.filtered.Begin(), 0, BASE_COUNT*sizeof(Radiance));
    if (sharp_lookup)
    {
        work.cube.EnsureSize(FACES*CAPTURE*CAPTURE);
        std::fill(work.cube.Begin(), work.cube.End(), Vec3{});
    }
    for (uint32_t i = 0; i < faces.Size(); ++i)
    {
        const Triangle& tri = ctx.scene.triangles[faces[i]];
        const Material& material = ctx.scene.materials[tri.material];
        Corner v[3];
        for (int j = 0; j < 3; ++j)
            v[j] = {tri.position[j] - ctx.eye, tri.texcoord[j]};
        SampleEmitter(work, faces[i], material, v[0], v[1], v[2], 6, false);
        if (sharp_lookup)
            SampleEmitter(work, faces[i], material, v[0], v[1], v[2], 8, true);
    }
    FlushEmission(work);

    for (uint32_t k = 0; k < 3; ++k)
    {
        double norm = 0;
        for (int j = 0; j < 8192; ++j)
            norm += Kernel((j+.5)/8192, LEVELS[k]);
        norm *= 6.283185307179586 / 8192;
        for (uint32_t j = 0; j < DEPTH_COUNT; ++j)
        {
            const Radiance& r = work.filtered[k*DEPTH_COUNT+j];
            out.base.Push(RGB9E5({float(r.rgb[0]/norm), float(r.rgb[1]/norm), float(r.rgb[2]/norm)}));
            if (k != 2) continue;
            // Direction and harmonic distance for depth-aware highlights.
            double energy = std::max(1.e-15, .2126*r.rgb[0] + .7152*r.rgb[1] + .0722*r.rgb[2]);
            for (int m = 0; m < 4; ++m)
            {
                double value = r.moment[m] / energy;
                value = m == 3 ? 8*value/(1+8*value) : .5 + .5*value;
                out.sources.Push(uint16_t(std::nearbyint(std::clamp(value,0.,1.) * 65535)));
            }
        }
    }
    if (!sharp_lookup) return;

    // Integrate within a capture bin before filtering narrow lobes.
    for (int y = 0; y < int(CAPTURE); ++y)
    for (int x = 0; x < int(CAPTURE); ++x)
    {
        double area = CubeArea(x+1,y+1) - CubeArea(x,y+1) - CubeArea(x+1,y) + CubeArea(x,y);
        for (uint32_t face = 0; face < FACES; ++face)
            work.cube[(face*CAPTURE+y)*CAPTURE+x] = work.cube[(face*CAPTURE+y)*CAPTURE+x] / float(area);
    }
    for (uint32_t i = 0; i < sharp_count; ++i)
    {
        Vec3 rgb;
        for (uint32_t j = 0; j < TAPS; ++j)
            rgb += work.cube[sharp_lookup[i*TAPS + j]];
        out.sharp.Push(RGB9E5(rgb / TAPS));
    }
}

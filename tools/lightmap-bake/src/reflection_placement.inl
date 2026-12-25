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

// Included by reflection.cpp. Survey only the authored probes. Newly added
// probes cover gaps without expanding the search recursively into the world.
constexpr uint32_t SURVEY_SIDE = 32;
constexpr uint32_t SURVEY_RAYS = 6 * SURVEY_SIDE * SURVEY_SIDE;
constexpr uint32_t MAX_PROBES = 8;

struct SurveyHit
{
    Vec3 point;
    double weight;
    uint32_t probe, group;
};

struct Centroid
{
    double x, y, z, weight;
    uint32_t count;

    void Add(Vec3 point, double w)
    {
        x += point.x * w;
        y += point.y * w;
        z += point.z * w;
        weight += w;
        ++count;
    }

    Vec3 Center() const
    {
        return {float(x/weight), float(y/weight), float(z/weight)};
    }
};

static bool Inside(const ReflectionProbe& p, Vec3 point)
{
    return point.x > p.lower.x && point.x < p.upper.x &&
           point.y > p.lower.y && point.y < p.upper.y &&
           point.z > p.lower.z && point.z < p.upper.z;
}

static void Survey(const Scene& scene, const SceneIntegrator& tracer, const ReflectionProbe& p,
                   uint32_t index, Centroid* target, dmArray<SurveyHit>* hits)
{
    for (uint32_t face = 0; face < FACES; ++face)
    for (uint32_t y = 0; y < SURVEY_SIDE; ++y)
    for (uint32_t x = 0; x < SURVEY_SIDE; ++x)
    {
        Vec3 ray = Direction(face, (2*x+1.f)/SURVEY_SIDE - 1, (2*y+1.f)/SURVEY_SIDE - 1);
        SurfaceHit hit;
        if (!tracer.Intersect(p.eye, ray, 0, 1.e30f, &hit, false)) continue;
        const Material& m = scene.materials[hit.material];
        float priority = std::max(0.f, 1 - 2*m.minimum_roughness) * (1 + 3*m.metallic_factor);
        // Corners of a cube face subtend less solid angle than its center.
        double major = std::max({fabsf(ray.x), fabsf(ray.y), fabsf(ray.z)});
        double angle = major * major * major;
        Vec3 q = hit.position;
        if (hits)
        {
            hits->Push({q, angle * (1 + priority), index, INVALID});
        }
        // A visible receiver can be in the fade region outside the
        // projection box. Only the fitted eye must stay inside the box.
        else if (priority > 0 && p.min_x < q.x && q.x < p.max_x && p.min_z < q.z && q.z < p.max_z)
        {
            target->Add(q, angle * priority);
        }
    }
}

static void FitEye(const Scene& scene, const SceneIntegrator& tracer, ReflectionProbe& p)
{
    Centroid target = {};
    Survey(scene, tracer, p, 0, &target, nullptr);
    if (!target.count) return;
    Vec3 shift = (target.Center() - p.eye) * float(.25 * std::min(1., target.weight / (.01*SURVEY_RAYS)));
    float distance = Length(shift);
    if (distance < .001f) return;
    Vec3 size = p.upper - p.lower;
    float clearance = std::min(.15f, .05f * std::min({size.x, size.y, size.z}));
    Vec3 ray = shift / distance;
    SurfaceHit hit;
    if (tracer.Intersect(p.eye, ray, 0, distance + clearance, &hit, false))
        distance = std::min(distance, hit.distance - clearance);
    if (distance < .001f) return;
    Vec3 candidate = p.eye + ray * distance;
    if (Inside(p, candidate) && !tracer.ClosestSurface(candidate, clearance, &hit))
        p.eye = candidate;
}

// Assign an uncovered hit to the nearest local influence boundary in XZ.
// Reconsider all hits after a new box is added, including gaps between boxes.
static uint32_t GapGroup(const Reflections& layout, Vec3 point)
{
    uint32_t group = INVALID;
    float nearest = INFINITY;
    for (uint32_t i = 0; i < layout.count; ++i)
    {
        const ReflectionProbe& p = layout.probes[i];
        if (!(p.mask & 2)) continue;
        float gaps[] = {p.min_x - point.x, point.x - p.max_x, p.min_z - point.z, point.z - p.max_z};
        uint32_t side = 0;
        for (uint32_t j = 1; j < 4; ++j)
            if (gaps[j] > gaps[side]) side = j;
        if (gaps[side] <= 0) return INVALID;
        if (gaps[side] < nearest)
        {
            nearest = gaps[side];
            group = 4*i + side;
        }
    }
    return group;
}

static float Percentile(const dmArray<float>& values, double fraction)
{
    double point = (values.Size()-1) * fraction;
    uint32_t first = uint32_t(point);
    uint32_t last = std::min(first+1, values.Size()-1);
    return float(values[first] + (point-first) * (values[last]-values[first]));
}

static bool AddProbe(const SceneIntegrator& tracer, const dmArray<SurveyHit>& hits,
                     uint32_t group, const Centroid& centroid, Reflections& layout)
{
    struct Candidate { float distance2; uint32_t index; };
    dmArray<Candidate> candidates;
    candidates.SetCapacity(centroid.count);
    Vec3 target = centroid.Center();
    for (uint32_t i = 0; i < hits.Size(); ++i)
    {
        if (hits[i].group != group) continue;
        Vec3 delta = hits[i].point - target;
        candidates.Push({Dot(delta, delta), i});
    }
    std::sort(candidates.Begin(), candidates.End(), [](const Candidate& a, const Candidate& b) {
        return a.distance2 < b.distance2 || (a.distance2 == b.distance2 && a.index < b.index);
    });

    // A centroid can be inside a wall. Stay on a known unobstructed ray.
    for (uint32_t i = 0; i < candidates.Size(); ++i)
    {
        const SurveyHit& hit = hits[candidates[i].index];
        const ReflectionProbe& parent = layout.probes[hit.probe];
        Vec3 eye = parent.eye + (hit.point - parent.eye)*.75f;
        SurfaceHit blocker;
        if (tracer.ClosestSurface(eye, .15f, &blocker)) continue;

        // Trim the outer one percent to avoid stretching the projection
        // over distant outliers. Preserve the parent probe's fade widths.
        dmArray<float> values;
        values.EnsureSize(candidates.Size());
        float low[3], high[3];
        for (uint32_t axis = 0; axis < 3; ++axis)
        {
            for (uint32_t k = 0; k < values.Size(); ++k)
                values[k] = Axis(hits[candidates[k].index].point, axis);
            std::sort(values.Begin(), values.End());
            low[axis] = Percentile(values, .01);
            high[axis] = Percentile(values, .99);
        }
        Vec3 lower = {std::min(low[0], eye.x)-.25f, std::min(low[1], eye.y)-.25f, std::min(low[2], eye.z)-.25f};
        Vec3 upper = {std::max(high[0], eye.x)+.25f, std::max(high[1], eye.y)+.25f, std::max(high[2], eye.z)+.25f};
        layout.probes[layout.count++] = {eye, 2, lower, low[0]-parent.fade_x, upper, high[0]+parent.fade_x,
                                         low[2]-parent.fade_z, high[2]+parent.fade_z, parent.fade_x, parent.fade_z};
        return true;
    }
    return false;
}

static void PlaceProbes(const Scene& scene, const SceneIntegrator& tracer, Reflections& layout)
{
    if (layout.fit_eyes)
        for (uint32_t i = 0; i < layout.count; ++i)
            FitEye(scene, tracer, layout.probes[i]);

    uint32_t limit = std::min(MAX_PROBES, layout.count + layout.gap_budget);
    if (limit == layout.count) return;
    dmArray<SurveyHit> hits;
    hits.SetCapacity(layout.count * SURVEY_RAYS);
    for (uint32_t i = 0; i < layout.count; ++i)
        if (layout.probes[i].mask & 2)
            Survey(scene, tracer, layout.probes[i], i, nullptr, &hits);

    while (layout.count < limit)
    {
        Centroid groups[MAX_PROBES*4] = {};
        for (uint32_t i = 0; i < hits.Size(); ++i)
        {
            SurveyHit& hit = hits[i];
            hit.group = GapGroup(layout, hit.point);
            if (hit.group != INVALID)
                groups[hit.group].Add(hit.point, hit.weight);
        }
        // A blocked candidate must not consume another group's slot.
        for (;;)
        {
            uint32_t best = 0;
            for (uint32_t i = 1; i < layout.count*4; ++i)
                if (groups[i].weight > groups[best].weight) best = i;
            if (groups[best].weight < .001*SURVEY_RAYS) return;
            if (AddProbe(tracer, hits, best, groups[best], layout)) break;
            groups[best].weight = 0;
        }
    }
}

// Keep per-primitive bounds for screen trace culling. Collapse only the
// exported bounds after level selection if the runtime limit is exceeded.
struct ReceiverBounds
{
    Vec3 lower, upper;

    void Include(Vec3 p)
    {
        lower = {std::min(lower.x,p.x), std::min(lower.y,p.y), std::min(lower.z,p.z)};
        upper = {std::max(upper.x,p.x), std::max(upper.y,p.y), std::max(upper.z,p.z)};
    }
};

struct ReceiverLayout
{
    uint32_t mask = 0;
    uint32_t count = 0;
    ReceiverBounds bounds[256];
};

static void SelectLevels(const Geometry& geometry, const Reflections& layout, ReceiverLayout& receivers)
{
    const Scene& scene = geometry.scene;
    if (!layout.material_aware)
    {
        if (layout.polished_side)
        {
            receivers.mask = (1u << (2*layout.count))-1;
            receivers.bounds[receivers.count++] = {scene.bounds_min, scene.bounds_max};
        }
        return;
    }

    ReceiverBounds combined = {};
    uint32_t first = 0;
    for (uint32_t i = 0; i < geometry.primitive_ends.Size(); ++i)
    {
        uint32_t begin = first;
        first = geometry.primitive_ends[i];
        const Triangle& triangle = scene.triangles[begin];
        float roughness = scene.materials[triangle.material].minimum_roughness;
        if (roughness >= .5f) continue;
        ReceiverBounds box = {triangle.position[0], triangle.position[0]};
        for (uint32_t j = begin; j < first; ++j)
            for (Vec3 point : scene.triangles[j].position)
                box.Include(point);
        if (!receivers.count) combined = box;
        combined.Include(box.lower);
        combined.Include(box.upper);
        if (receivers.count < 256) receivers.bounds[receivers.count] = box;
        ++receivers.count;

        // A probe that needs the .05 lobe also needs .20 for interpolation.
        if (roughness >= .4f) continue;
        for (uint32_t j = 0; j < layout.count; ++j)
        {
            const ReflectionProbe& p = layout.probes[j];
            if (box.lower.x <= p.max_x && box.upper.x >= p.min_x &&
                box.lower.z <= p.max_z && box.upper.z >= p.min_z)
                receivers.mask |= (roughness < .2f ? 3u : 2u) << (2*j);
        }
    }
    if (receivers.count > 256)
    {
        receivers.bounds[0] = combined;
        receivers.count = 1;
    }
}

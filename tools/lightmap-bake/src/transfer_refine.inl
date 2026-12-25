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


// Bake-only routing. Preserve the original cell IDs for off-grid triangle
// fallbacks, even after recycling a slot for a different surface.
struct Division
{
    Vec3 position, normal, origin;
    float threshold;

    bool Second(Vec3 p, Vec3 n) const
    {
        return Dot(position, p - origin) + Dot(normal, n) > threshold;
    }
};

struct Route
{
    uint32_t first, second, back;
    Division cut;
};

struct Layout
{
    dmHashTable64<uint32_t> cells;
    dmArray<Route> routes;
    bool independent = false;

    uint32_t RouteHit(uint32_t id, Vec3 p, Vec3 normal, bool back) const
    {
        if (id == INVALID || routes.Empty())
            return back ? INVALID : id;
        const Route& r = routes[id];
        if (back)
            return r.back;
        return r.second != INVALID && r.cut.Second(p, normal) ? r.second : r.first;
    }

    uint32_t Resolve(const Graph& graph, Vec3 p, const Face& face, uint32_t fallback, bool back) const
    {
        if (routes.Empty())
            return back ? INVALID : Lookup(graph, p, face.label, fallback);

        const uint32_t* cell = cells.Get(Key(graph, p, face.label));
        return RouteHit(cell ? *cell : fallback, p, face.normal, back);
    }
};

constexpr uint32_t SKY_TESTS = 12;
constexpr uint32_t PILOT_RAYS = 8;
struct PatchStats
{
    Vec3 center, normal;
    float sky[SKY_TESTS], albedo, variance, split_score, reverse_light;
    Division cut;
    uint32_t back_hits[SAMPLE_COUNT * PILOT_RAYS];
    uint32_t demand;
    bool keep_cell;
};

struct Survey
{
    const SceneIntegrator* tracer;
    const Graph* graph;
    const Face* faces;
    const Scene* scene;
    PatchStats* stats;
    Vec3 sky[SKY_TESTS];
    float bias, limit;
    bool sides, adaptive;
};

static float CellSize(const Graph& graph, uint64_t key)
{
    return graph.detail.scale && (key & FINE_KEY) ? 1.f / graph.detail.scale : float(graph.spacing);
}

// Search for a repeatable spatial/normal partition, using representative
// samples to score lighting contrast across several possible sun directions.
// No camera, current sun direction or asset names participate in the fit.
static void FindDivision(const Patch& patch, float cell, const float light[][SKY_TESTS], PatchStats& stats)
{
    for (uint32_t a = 0; a < SAMPLE_COUNT; ++a)
    {
        const Sample& u = patch.samples[a];
        for (uint32_t b = a + 1; b < SAMPLE_COUNT; ++b)
        {
            const Sample& v = patch.samples[b];
            Vec3 dp = (v.position - u.position) / cell;
            Vec3 dn = v.geometric - u.geometric;
            if (Dot(dp, dp) + Dot(dn, dn) < .02f)
                continue;
            Division cut = { dp / cell, dn, (u.position + v.position) * .5f, 0 };
            uint32_t count = 0;
            float sky[SKY_TESTS] = {};
            Vec3 p = {}, n = {};
            for (uint32_t i = 0; i < SAMPLE_COUNT; ++i)
            {
                const Sample& q = patch.samples[i];
                if (!cut.Second(q.position, q.geometric))
                    continue;
                p += q.position - stats.center;
                n += q.geometric - stats.normal;
                for (uint32_t j = 0; j < SKY_TESTS; ++j)
                    sky[j] += light[i][j] - stats.sky[j];
                ++count;
            }
            if (!count || count == SAMPLE_COUNT)
                continue;
            float contrast = 0;
            for (float value : sky)
                contrast += value * value;
            float score = (contrast / SKY_TESTS + .12f * Dot(n, n) + .035f * Dot(p, p) / (cell * cell))
                          / (count * (SAMPLE_COUNT - count));
            if (score > stats.split_score)
            {
                stats.split_score = score;
                stats.cut = cut;
            }
        }
    }
}

static uint64_t SurveyPatch(const void* ptr, uint32_t id)
{
    const Survey& w = *static_cast<const Survey*>(ptr);
    const Graph& graph = *w.graph;
    const Patch& patch = graph.patches[id];
    PatchStats& st = w.stats[id];
    st = {};
    std::fill_n(st.back_hits, SAMPLE_COUNT * PILOT_RAYS, INVALID);
    float light[SAMPLE_COUNT][SKY_TESTS] = {};
    const Material& material = w.scene->materials[(patch.key & 0x1fffff) / 6];
    for (uint32_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        const Sample& q = patch.samples[i];
        st.center += q.position / float(SAMPLE_COUNT);
        st.normal += q.geometric / float(SAMPLE_COUNT);
        st.albedo += Dot(q.diffuse_over_pi, {.2126f,.7152f,.0722f}) * (float(PI) / SAMPLE_COUNT);
        Vec3 start = q.position + q.geometric * w.bias;
        for (uint32_t j = 0; j < SKY_TESTS; ++j)
        {
            Vec3 dir = w.sky[j];
            if (Dot(q.geometric, dir) > 0)
            {
                if (!w.tracer->Occluded(start, dir, 1.e-5f, w.limit))
                    light[i][j] = std::max(0.f, Dot(q.normal, dir));
                st.sky[j] += light[i][j] / SAMPLE_COUNT;
            }
            else if (w.sides && material.double_sided &&
                     !w.tracer->Occluded(q.position - q.geometric * w.bias, dir, 1.e-5f, w.limit))
            {
                st.reverse_light += std::max(0.f, -Dot(q.normal, dir)) / (SKY_TESTS * SAMPLE_COUNT);
            }
        }

        if (!w.sides)
            continue;
        // A visible reverse side must be reachable from an actual receiver.
        // Solid walls cannot be turned into transmitters by the material flag.
        Vec3 x = Normalize(Cross(q.normal, std::abs(q.normal.x) < .9f ? Vec3{1,0,0} : Vec3{0,1,0}));
        Vec3 y = Cross(q.normal, x);
        for (uint32_t k = 0; k < PILOT_RAYS; ++k)
        {
            float u = (k + .5f) / PILOT_RAYS;
            double a = (k + i * PILOT_RAYS) * (GOLDEN * 2 * PI);
            Vec3 dir = (x * float(std::cos(a)) + y * float(std::sin(a))) * std::sqrt(u) + q.normal * std::sqrt(1 - u);
            SurfaceHit hit;
            if (Dot(dir, q.geometric) <= 0 || !w.tracer->Intersect(start, dir, 1.e-5f, w.limit, &hit, false))
                continue;
            const Face& face = w.faces[hit.triangle];
            if (Dot(dir, face.normal) > 0 && w.scene->materials[hit.material].double_sided)
                st.back_hits[i * PILOT_RAYS + k] = Lookup(graph, hit.position, face.label, face.fallback);
        }
    }
    for (const auto& tap : light)
        for (uint32_t j = 0; j < SKY_TESTS; ++j)
            st.variance += (tap[j] - st.sky[j]) * (tap[j] - st.sky[j]) / (SAMPLE_COUNT * SKY_TESTS);
    if (w.adaptive)
        FindDivision(patch, CellSize(graph, patch.key), light, st);
    return 0;
}

struct Exchange
{
    uint32_t id, other;
    float cost;
};

static bool Cheaper(const Exchange& a, const Exchange& b)
{
    if (a.cost != b.cost) return a.cost < b.cost;
    if (a.id != b.id) return a.id < b.id;
    return a.other < b.other;
}

// Only trade a slot between nearby, coplanar patches of the same material
// and level. Prefer tiny slivers with nearly identical visibility.
static Exchange MergeCandidate(const Graph& graph, const PatchStats* stats, uint32_t id)
{
    const PatchStats& a = stats[id];
    const Patch& patch = graph.patches[id];
    Exchange best = { id, INVALID, 1.f };
    if (a.keep_cell || a.variance > .012f || Dot(a.normal, a.normal) < .96f)
        return best;
    float cell = CellSize(graph, patch.key);
    for (uint32_t axis = 0; axis < 3; ++axis)
    {
        int shift = 49 - 14 * axis;
        int coord = int(patch.key >> shift) & 16383;
        for (int step : { -1, 1 })
        {
            if (unsigned(coord + step) > 16383)
                continue;
            uint64_t key = patch.key + uint64_t(step) * (uint64_t(1) << shift);
            if (graph.detail.scale && ((key ^ patch.key) & FINE_KEY))
                continue;
            const uint32_t* other = graph.lookup.Get(key);
            if (!other)
                continue;
            const PatchStats& b = stats[*other];
            Vec3 delta = (a.center - b.center) / cell;
            if (b.keep_cell || b.variance > .012f || Dot(a.normal,b.normal) < .96f || std::abs(Dot(delta,a.normal)) > .08f ||
                std::abs(Dot(delta,b.normal)) > .08f || Dot(delta,delta) > 1.65f)
                continue;
            float cost = a.variance + b.variance;
            for (uint32_t k = 0; k < SKY_TESTS; ++k)
                cost += (a.sky[k] - b.sky[k]) * (a.sky[k] - b.sky[k]) / SKY_TESTS;
            if (cost > .022f)
                continue;
            float area = patch.samples[0].area;
            float other_area = graph.patches[*other].samples[0].area;
            if (area > other_area)
                continue;
            cost += .001f * Dot(delta,delta) + .002f * std::min(1.f, area / (cell * cell));
            if (cost < best.cost)
                best = { id, *other, cost };
        }
    }
    return best;
}

static void MergeSamples(Patch& destination, const Patch& other)
{
    const float a = destination.samples[0].area;
    const float b = other.samples[0].area;
    uint32_t keep = uint32_t(SAMPLE_COUNT * a / (a + b) + .5f);
    Patch old = destination;
    for (uint32_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        const Sample& q = i < keep ? old.samples[(2*i+1)*SAMPLE_COUNT/(2*keep)] :
                                    other.samples[(2*(i-keep)+1)*SAMPLE_COUNT/(2*(SAMPLE_COUNT-keep))];
        destination.samples[i] = q;
        destination.samples[i].area = a + b;
    }
}

static void SplitSamples(Patch& a, Patch& b, const Division& cut)
{
    Sample samples[2][SAMPLE_COUNT];
    uint32_t count[2] = {};
    for (const Sample& q : a.samples)
    {
        uint32_t side = cut.Second(q.position, q.geometric);
        samples[side][count[side]++] = q;
    }
    for (uint32_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        a.samples[i] = samples[0][i * count[0] / SAMPLE_COUNT];
        b.samples[i] = samples[1][i * count[1] / SAMPLE_COUNT];
        a.samples[i].area *= float(count[0]) / SAMPLE_COUNT;
        b.samples[i].area *= float(count[1]) / SAMPLE_COUNT;
    }
}

// Keep source-only rows out of graph.lookup. Only traced rays can pick
// these rows. Every receiver retains its samples and original neighbours.
static void AppendTransport(const Scene& scene, const PatchStats* stats, Graph& graph, Layout& layout,
                            const char* mode)
{
    const uint32_t count = graph.receiver_count;
    const uint32_t extra = std::min(count / 12u, MAX_PATCHES - count);
    dmArray<Exchange> backs, splits;
    backs.SetCapacity(count);
    splits.SetCapacity(count);
    layout.independent = true;
    layout.routes.EnsureSize(count);
    layout.cells.SetCapacity(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        layout.cells.Put(graph.patches[i].key, i);
        layout.routes[i] = { i, INVALID, INVALID, {} };
        const PatchStats& s = stats[i];
        if (s.demand)
        {
            float score = s.albedo * (s.reverse_light + .005f) * std::sqrt(float(s.demand));
            backs.Push({ i, 1, -score });
        }
        if (s.split_score > .001f)
            splits.Push({ i, 0, -s.split_score });
    }
    if (backs.Size()) std::sort(backs.Begin(), backs.End(), Cheaper);
    if (splits.Size()) std::sort(splits.Begin(), splits.End(), Cheaper);

    // Independent quotas let the same candidates run alone or together.
    // Two front children replace the parent as emitters. Back faces keep
    // their own orientation and cannot feed light through a partition.
    uint32_t label = uint32_t(scene.materials.size());
    const uint32_t max_label = (1u << 21) / 6;
    graph.patches.SetCapacity(count + extra);
    graph.receiver_only.EnsureSize(count);
    std::fill_n(graph.receiver_only.Begin(), count, 0);
    uint32_t reverse = 0, divided = 0;
    for (; reverse < std::min(backs.Size(), extra - 2 * (extra / 4)) && label < max_label; ++reverse)
    {
        uint32_t id = backs[reverse].id;
        Patch back = graph.patches[id];
        for (Sample& s : back.samples)
        {
            s.normal = -s.normal;
            s.geometric = -s.geometric;
        }
        uint32_t axis = uint32_t(back.key & 0x1fffff) % 6;
        back.key = (back.key & ~uint64_t(0x1fffff)) | (label++ * 6 + (axis ^ 1));
        layout.routes[id].back = graph.patches.Size();
        graph.patches.Push(back);
    }
    for (; divided < std::min(splits.Size(), extra / 4) && label + 1 < max_label; ++divided)
    {
        uint32_t id = splits[divided].id;
        Route& route = layout.routes[id];
        route.first = graph.patches.Size();
        route.second = route.first + 1;
        route.cut = stats[id].cut;
        graph.receiver_only[id] = 1;
        Patch a = graph.patches[id], b = {};
        SplitSamples(a, b, route.cut);
        uint32_t axis = uint32_t(a.key & 0x1fffff) % 6;
        uint64_t cell = a.key & ~uint64_t(0x1fffff);
        a.key = cell | (label++ * 6 + axis);
        b.key = cell | (label++ * 6 + axis);
        graph.patches.Push(a);
        graph.patches.Push(b);
    }
    std::printf("Transfer survey %s: %u receivers, %u reverse patches, %u divisions, %u total\n",
                mode, count, reverse, divided, graph.patches.Size());
}

static void Refine(const Scene& scene, const SceneIntegrator& tracer, const dmArray<Face>& faces,
                   const dmArray<uint32_t>& ids, Graph& graph, Layout& layout)
{
    const char* mode = std::getenv("LIGHTBAKER_TRANSFER_EXPERIMENT");
    if (!mode)
        return;
    bool both = !std::strcmp(mode, "transport-both");
    bool reverse = both || !std::strcmp(mode, "transport-sides");
    bool split = both || !std::strcmp(mode, "transport-split");
    bool sides = reverse || !std::strcmp(mode, "sides") || !std::strcmp(mode, "combined");
    bool adaptive = split || !std::strcmp(mode, "adaptive") || !std::strcmp(mode, "combined");
    if (!sides && !adaptive)
        return;

    const uint32_t count = graph.patches.Size();
    dmArray<PatchStats> stats;
    stats.EnsureSize(count);
    Survey survey = {};
    survey.tracer = &tracer;
    survey.graph = &graph;
    survey.faces = faces.Begin();
    survey.scene = &scene;
    survey.stats = stats.Begin();
    survey.bias = float(std::clamp(graph.spacing * .005, 2.e-5, .002));
    survey.limit = 1.01f * Length(graph.upper - graph.origin);
    survey.sides = sides;
    survey.adaptive = adaptive;
    for (uint32_t k = 0; k < SKY_TESTS; ++k)
    {
        double y = (k + .5) / SKY_TESTS;
        double a = k * GOLDEN * 2 * PI;
        survey.sky[k] = { float(std::cos(a) * std::sqrt(1-y*y)), float(y), float(std::sin(a) * std::sqrt(1-y*y)) };
    }
    RunBakeJobs("Transfer survey", SurveyPatch, &survey, count, BATCH);
    for (uint32_t i = 0; i < count; ++i)
        for (uint32_t id : stats[i].back_hits)
            if (id != INVALID) ++stats[id].demand;

    if (reverse || split)
    {
        AppendTransport(scene, stats.Begin(), graph, layout, mode);
        return;
    }

    // On large triangles the fragment shader looks up the original
    // material and cell at each pixel. Removing that key creates holes
    // where shading falls back to interpolation between distant vertices.
    // Leave those receivers intact, including fine cells at detail borders.
    for (uint32_t t = 0; t < faces.Size(); ++t)
    {
        const Face& f = faces[t];
        if (!f.kept)
            continue;
        const Triangle& tri = scene.triangles[t];
        float edge = 0.f;
        for (uint32_t c = 0; c < 3; ++c)
            edge = std::max(edge, Length(tri.position[c] - tri.position[(c + 1) % 3]));
        for (uint32_t k = 0; k < f.kept; ++k)
        {
            uint32_t site = ids[f.first + k];
            if (edge > CellSize(graph, graph.patches[site].key))
                stats[site].keep_cell = true;
        }
    }

    dmArray<Exchange> donors, requests;
    donors.SetCapacity(count);
    requests.SetCapacity(count * 2);
    layout.routes.EnsureSize(count);
    layout.cells.SetCapacity(count);
    uint32_t candidates = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const Patch& patch = graph.patches[i];
        layout.cells.Put(patch.key, i);
        layout.routes[i] = { i, INVALID, INVALID, {} };
        const PatchStats& s = stats[i];
        Exchange pair = MergeCandidate(graph, stats.Begin(), i);
        if (pair.other != INVALID)
            donors.Push(pair);
        if (s.demand)
        {
            ++candidates;
            // Spend reverse slots where other receivers can see the back
            // and that back can return appreciable diffuse light.
            float score = s.albedo * (s.reverse_light + .005f) * std::sqrt(float(s.demand));
            requests.Push({ i, 1, -score });
        }
        if (!s.keep_cell && s.split_score > .001f)
            requests.Push({ i, 0, -s.split_score });
    }
    if (donors.Size()) std::sort(donors.Begin(), donors.End(), Cheaper);
    if (requests.Size()) std::sort(requests.Begin(), requests.End(), Cheaper);

    // Keep all untouched IDs stable. Never reuse either participant of a
    // previous exchange. Child labels are private to the original cell so
    // filters cannot bridge the split along an old neighbour path.
    dmArray<uint8_t> used;
    used.EnsureSize(count);
    std::fill_n(used.Begin(), count, 0);
    uint32_t next = 0, backs = 0, splits = 0;
    uint32_t label = uint32_t(scene.materials.size());
    for (uint32_t i = 0; i < requests.Size(); ++i)
    {
        const Exchange& request = requests[i];
        uint32_t src = request.id;
        if (used[src])
            continue;
        while (next < donors.Size() && (used[donors[next].id] || used[donors[next].other]))
            ++next;
        if (next == donors.Size() || label + 2 >= (1u << 21) / 6)
            break;
        if (-request.cost < donors[next].cost)
            break;
        if (donors[next].id == src || donors[next].other == src)
        {
            ++next;
            continue;
        }
        const Exchange& donor = donors[next++];
        uint32_t slot = donor.id;
        Patch& a = graph.patches[src];
        Patch& b = graph.patches[slot];
        MergeSamples(graph.patches[donor.other], b);
        layout.routes[slot].first = donor.other;
        used[slot] = used[donor.other] = used[src] = 1;
        graph.lookup.Erase(b.key);
        uint64_t cell = a.key & ~uint64_t(0x1fffff);
        uint32_t axis = uint32_t(a.key & 0x1fffff) % 6;
        Route& route = layout.routes[src];
        if (request.other)
        {
            route.back = slot;
            b = a;
            for (Sample& q : b.samples)
            {
                q.normal = -q.normal;
                q.geometric = -q.geometric;
            }
            axis ^= 1;
            ++backs;
        }
        else
        {
            route.cut = stats[src].cut;
            route.second = slot;
            SplitSamples(a, b, route.cut);
            graph.lookup.Erase(a.key);
            a.key = cell | (label++ * 6 + axis);
            graph.lookup.Put(a.key, src);
            ++splits;
        }
        b.key = cell | (label++ * 6 + axis);
        graph.lookup.Put(b.key, slot);
    }
    std::printf("Transfer survey %s: %u potential backs, %u merge candidates, %u reverse patches, %u divisions, %u total\n",
                mode, candidates, donors.Size(), backs, splits, count);
}

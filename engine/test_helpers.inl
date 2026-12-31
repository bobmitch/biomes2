namespace {

void write_bmp24(const char* path, int w, int h, const std::vector<uint8_t>& rgb) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    const int row = (w * 3 + 3) & ~3;
    const uint32_t size = 54u + uint32_t(row * h);
    uint8_t hd[54] = {'B', 'M'};
    auto put32 = [&](int at, uint32_t v) { for (int k = 0; k < 4; ++k) hd[at + k] = uint8_t(v >> (8 * k)); };
    put32(2, size); put32(10, 54); put32(14, 40); put32(18, uint32_t(w)); put32(22, uint32_t(h));
    hd[26] = 1; hd[28] = 24;
    std::fwrite(hd, 1, 54, f);
    std::vector<uint8_t> line(size_t(row), 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t* c = &rgb[(size_t(y) * w + x) * 3];
            line[size_t(x) * 3] = c[2]; line[size_t(x) * 3 + 1] = c[1]; line[size_t(x) * 3 + 2] = c[0];
        }
        std::fwrite(line.data(), 1, line.size(), f);
    }
    std::fclose(f);
}

// Distance in plan from p to the segment a-b.
float plan_dist(const float p[3], const float a[3], const float b[3]) {
    const float sx = b[0] - a[0], sz = b[2] - a[2], l2 = sx * sx + sz * sz;
    float u = l2 > 1e-6f ? ((p[0] - a[0]) * sx + (p[2] - a[2]) * sz) / l2 : 0.0f;
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    const float dx = p[0] - (a[0] + sx * u), dz = p[2] - (a[2] + sz * u);
    return std::sqrt(dx * dx + dz * dz);
}

// Plan distance between segments p-q and a-b (sampled; fine for a check).
float seg_dist(const float p[3], const float q[3], const float a[3], const float b[3]) {
    float best = 1e30f;
    for (int i = 0; i <= 64; ++i) {
        const float u = float(i) / 64.0f;
        const float x[3] = {p[0] + (q[0] - p[0]) * u, 0.0f, p[2] + (q[2] - p[2]) * u};
        best = (std::min)(best, plan_dist(x, a, b));
    }
    return best;
}

}  // namespace

// For the tests that fell a tree.
// THE WAY A TREE LEANS, which is the way a cut one goes over
// (felling.cpp's topple_lean). False if it stands too straight to
// say.
bool tree_lean(const worldgen::TreeInstance& t, float& ux, float& uz) {
    float q[4];
    engine::tree_standing_rotation(t, q);
    // up rotated by q: v + 2w(q x v) + 2 q x (q x v), v = +y
    const float tx = -2.0f * q[2], tz = 2.0f * q[0];   // 2 (q x up)
    const float lx = q[3] * tx + q[1] * tz, lz = q[3] * tz - q[1] * tx;
    const float l = std::sqrt(lx * lx + lz * lz);
    if (l < 0.01f) return false;
    ux = lx / l; uz = lz / l;
    return true;
}
// THE WHOLE FALL CLEAR: no other trunk within `side` metres of the
// line it comes down along, over its height and a little more. A
// trunk in that corridor turns the falling tree aside or holds it up
// off the ground for good; crowns carry no collision.
bool fall_clear(const std::vector<worldgen::TreeInstance>& all, size_t self, float ux, float uz,
                     float length, float side) {
    for (size_t j = 0; j < all.size(); ++j) {
        if (j == self) continue;
        const float ex = all[j].x - all[self].x, ez = all[j].z - all[self].z;
        const float along = ex * ux + ez * uz;
        if (along < -1.0f || along > length + 2.0f) continue;
        if (std::fabs(-ex * uz + ez * ux) < side) return false;
    }
    return true;
}

namespace {
struct ProgressCheck {
    FILE* f;
    int fails = 0;
    void operator()(bool ok, const std::string& what) {
        std::fprintf(f, "  [%s] %s\n", ok ? "ok" : "FAIL", what.c_str());
        if (!ok) ++fails;
    }
};

std::string ws_text(const char* key) {
    const engine::progress::WorldState::Value* v = g_world_state.get(key);
    if (!v) return "(nil)";
    if (v->type == engine::progress::WorldState::Value::String) return v->str;
    if (v->type == engine::progress::WorldState::Value::Bool) return v->b ? "true" : "false";
    char b[64];
    std::snprintf(b, sizeof b, "%g", v->num);
    return b;
}

void write_text(const std::string& path, const std::string& text) {
    if (FILE* w = std::fopen(path.c_str(), "w")) {
        std::fputs(text.c_str(), w);
        std::fclose(w);
    }
}

std::string read_text(const std::string& path) {
    std::string out;
    if (FILE* r = std::fopen(path.c_str(), "r")) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, r)) > 0) out.append(buf, n);
        std::fclose(r);
    }
    return out;
}

// Stand the player at (x, z) on the ground, looking up at the sky so the
// crosshair is on nothing a pick could take first.
void stand_at(float x, float z) {
    g_walk = true;
    g_feet[0] = x;
    g_feet[2] = z;
    g_feet[1] = g_world.ground_below(x, z, g_world.ground().height(x, z) + 30.0f);
    g_camera.x = x;
    g_camera.y = g_feet[1] + 1.6f;
    g_camera.z = z;
    g_camera.pitch = 1.4f;
}

const engine::progress::SiteInfo* nearest_site(const char* kind, float x, float z) {
    const engine::progress::SiteInfo* best = nullptr;
    float bd = 1e30f;
    for (const engine::progress::SiteInfo& s : g_site_info) {
        if (s.kind_name != kind) continue;
        const float d = (s.x - x) * (s.x - x) + (s.z - z) * (s.z - z);
        if (d < bd) { bd = d; best = &s; }
    }
    return best;
}

// Is the point `below` metres under the generated ground dug out (air)?
bool dug_at(float x, float z, float below) {
    const float y = g_world.ground().height(x, z) - below;
    return g_world.edited_density(x, y, z) <= 0.0f;
}

int item_count(const char* id) {
    const int it = g_items.find(id);
    return it < 0 ? -1 : g_surv.inventory().count_of(it);
}
}  // namespace

bool read_bmp24(const char* path, int& w, int& h, std::vector<uint8_t>& rgb) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    uint8_t hd[54];
    if (std::fread(hd, 1, 54, f) != 54 || hd[0] != 'B' || hd[1] != 'M' || hd[28] != 24) {
        std::fclose(f);
        return false;
    }
    auto get32 = [&](int at) { uint32_t v = 0; for (int k = 0; k < 4; ++k) v |= uint32_t(hd[at + k]) << (8 * k); return v; };
    const uint32_t off = get32(10);
    w = int(get32(18));
    const int32_t sh = int32_t(get32(22));
    h = sh < 0 ? -sh : sh;
    const int row = (w * 3 + 3) & ~3;
    rgb.assign(size_t(w) * h * 3, 0);
    std::fseek(f, long(off), SEEK_SET);
    std::vector<uint8_t> line(static_cast<size_t>(row), uint8_t(0));
    for (int r = 0; r < h; ++r) {
        if (std::fread(line.data(), 1, line.size(), f) != line.size()) break;
        const int y = sh < 0 ? r : h - 1 - r;
        for (int x = 0; x < w; ++x) {
            uint8_t* c = &rgb[(size_t(y) * w + x) * 3];
            c[0] = line[size_t(x) * 3 + 2]; c[1] = line[size_t(x) * 3 + 1]; c[2] = line[size_t(x) * 3];
        }
    }
    std::fclose(f);
    return true;
}

// Drop the character just above the real ground rather than at a literal
// height. The literal was the trivial field's: against the generated world
// it put the capsule 180 m in the air over one spot and inside a hill over
// another, and every measurement downstream was then of a long fall.
struct Spawn {
    static float above(float x, float z) {
        return g_world.ground().height(x, z) + 2.0f;
    }
};

// Layer 9 in a report: what is resident and drawn, the largest outcrop, and
// the nearest outcrop and boulder over 2 m to (x, z), for a --cam. With
// `probe` (a mode where physics runs): colliders round each of those two and
// a ray straight down its axis, which must hit a PROP near the mesh's top --
// not the terrain under it, and not nothing.
void write_rock_report(FILE* f, float x, float z, bool probe) {
    // The nearest standing trees, for framing a tree still with a --cam:
    // --pick marches the terrain and never hits a trunk.
    {
        std::vector<std::pair<float, const worldgen::TreeInstance*> > close;
        for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) {
            const float dx = t.x - x, dz = t.z - z;
            close.push_back(std::make_pair(dx * dx + dz * dz, &t));
        }
        const size_t k = (std::min)(close.size(), size_t(6));
        std::partial_sort(close.begin(), close.begin() + k, close.end(),
                          [](const std::pair<float, const worldgen::TreeInstance*>& a,
                             const std::pair<float, const worldgen::TreeInstance*>& b) { return a.first < b.first; });
        const std::vector<worldgen::TreeSpecies>& sp = g_world.ground().table().trees.species;
        const std::vector<worldgen::TreeInstance>& st = g_world.tree_field().standing();
        const std::vector<float>& sl = g_world.tree_field().standing_slope();
        auto slope_of = [&](const worldgen::TreeInstance* t) {
            const size_t i = size_t(t - st.data());
            return i < st.size() && 2 * i + 1 < sl.size() ? std::sqrt(sl[2 * i] * sl[2 * i] + sl[2 * i + 1] * sl[2 * i + 1])
                                                          : 0.0f;
        };
        for (size_t i = 0; i < k; ++i) {
            const worldgen::TreeInstance& t = *close[i].second;
            std::fprintf(f, "  tree %s (variant %u): (%.1f, %.1f, %.1f) %.1f m tall, %.0f m away, ground slope %.2f\n",
                         t.species < sp.size() ? sp[t.species].name.c_str() : "?", unsigned(t.variant % 4u),
                         t.x, t.y, t.z, t.height, std::sqrt(close[i].first), slope_of(&t));
        }
        // And the tallest-and-steepest within 300 m: the subject for a look at
        // the root flare bent onto a hillside (trees.hlsl's flare_bend).
        const worldgen::TreeInstance* best = nullptr;
        float best_s = 0.0f, best_score = 0.0f;
        for (size_t i = 0; i < close.size(); ++i) {
            if (close[i].first > 300.0f * 300.0f || close[i].second->height < 10.0f) continue;
            // Scored by how far the flare reaches down the slope: slope x size
            // x the species' roots (a birch has almost none, a beech the most).
            const float s = slope_of(close[i].second);
            const float score = s * close[i].second->height * g_renderer.trees().look(close[i].second->species).roots;
            if (score > best_score) { best_score = score; best_s = s; best = close[i].second; }
        }
        if (best) {
            const size_t bi = size_t(best - st.data());
            std::fprintf(f, "  steepest big rooted tree: %s (%.1f, %.1f, %.1f) %.1f m tall, ground slope %.2f (dh/dx %.2f, dh/dz %.2f)\n",
                         best->species < sp.size() ? sp[best->species].name.c_str() : "?",
                         best->x, best->y, best->z, best->height, best_s, sl[2 * bi], sl[2 * bi + 1]);
        }
    }
    const std::vector<worldgen::RockInstance>& rs = g_world.rock_field().rocks();
    const worldgen::RockTable& rt = g_world.ground().table().rocks;
    const size_t nk = rt.kinds.size();
    std::vector<size_t> per(nk, 0);
    double big = 0.0;
    for (const worldgen::RockInstance& r : rs) {
        if (r.kind < nk) ++per[r.kind];
        big = (std::max)(big, double(r.size));
    }
    std::string counts;
    for (size_t k = 0; k < nk; ++k) {
        if (!per[k]) continue;
        char one[80];
        std::snprintf(one, sizeof(one), "%s%zu %s", counts.empty() ? "" : ", ", per[k], rt.kinds[k].name.c_str());
        counts += one;
    }
    std::fprintf(f, "rocks: %zu resident (%s; largest %.1f m), %zu drawn, %zu triangles, %zu colliders\n",
                 rs.size(), counts.empty() ? "none" : counts.c_str(), big, g_renderer.rocks().drawn(),
                 g_renderer.rocks().triangles(), g_renderer.rocks().colliders());
    // The nearest of every kind that is resident at all: with nine ore kinds
    // beside the two plain ones, "the nearest outcrop" is no longer the
    // interesting line -- which ORE is within walking distance is.
    for (size_t kind = 0; kind < nk; ++kind) {
        const bool boulder = g_renderer.rocks().kind_is_boulder(int(kind));
        const worldgen::RockInstance* best = nullptr;
        const worldgen::RockInstance* lg = nullptr;
        float bd = 1e30f;
        for (const worldgen::RockInstance& r : rs) {
            if (size_t(r.kind) != kind) continue;
            if (!lg || r.size > lg->size) lg = &r;
            if (boulder && r.size < 2.0f) continue;
            const float dx = r.x - x, dz = r.z - z;
            if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; best = &r; }
        }
        if (lg) std::fprintf(f, "  largest %s: (%.1f, %.1f, %.1f) %.1f m across\n",
                             rt.kinds[kind].name.c_str(), lg->x, lg->y, lg->z, lg->size);
        if (!best) continue;
        std::fprintf(f, "  nearest %s%s: (%.1f, %.1f, %.1f) %.1f m across, %.0f m away\n",
                     rt.kinds[kind].name.c_str(), boulder ? " >2 m" : "",
                     best->x, best->y, best->z, best->size, std::sqrt(bd));
        if (!probe) continue;
        g_renderer.rocks().sync_colliders(&g_physics, rs, g_world.rock_field().version() + 1000u + kind,
                                          best->x, best->z);
        const engine::RockModel& rm = g_renderer.rocks().model(engine::rock_model(g_renderer.rocks().kind_family(best->kind), best->variant));
        const float top = best->y + rm.height * best->size;
        const float from[3] = {best->x, top + 30.0f, best->z};
        const float down[3] = {0.0f, -1.0f, 0.0f};
        int prop = 0;
        const float hit = g_physics.probe_ray(from, down, 80.0f, prop);
        std::fprintf(f, "    collision: ray down its axis hits %s at y %.2f; mesh top %.2f (tilted up to 8 deg); "
                        "%zu rock colliders, %d shapes%s%s\n",
                     hit < 0.0f ? "NOTHING" : (prop ? "a prop" : "TERRAIN"), hit < 0.0f ? 0.0f : from[1] - hit, top,
                     g_renderer.rocks().colliders(), g_renderer.rocks().shapes_built(),
                     g_physics.prop_error().empty() ? "" : ", last shape error: ", g_physics.prop_error().c_str());
    }
}

// For the tests: a 4 x 4 m room of 2 m walls round `foot`, `sides` of its four
// (+x, -x, +z, -z in turn) and a flat ceiling if `roof`. The pieces' ids.
std::vector<uint32_t> test_shelter(const float foot[3], int sides, bool roof) {
    std::vector<uint32_t> ids;
    const int wall = g_pieces.find("wood_wall_2x2"), deck = g_pieces.find("wood_floor_2x2");
    if (wall < 0 || deck < 0) return ids;
    const float flat[4] = {0, 0, 0, 1}, turned[4] = {0, 0.70710678f, 0, 0.70710678f};
    for (int k = 0; k < sides; ++k)
        for (int h = -1; h <= 1; h += 2) {
            const float off = (k & 1) ? -2.0f : 2.0f;
            const float at[3] = {foot[0] + (k < 2 ? off : float(h)), foot[1], foot[2] + (k < 2 ? float(h) : off)};
            ids.push_back(g_structures.place(wall, at, k < 2 ? turned : flat, 0.0, true));
        }
    for (int k = 0; roof && k < 4; ++k) {
        const float at[3] = {foot[0] + ((k & 1) ? 1.0f : -1.0f), foot[1] + 2.0f, foot[2] + ((k & 2) ? 1.0f : -1.0f)};
        ids.push_back(g_structures.place(deck, at, flat, 0.0, false));
    }
    return ids;
}

void test_unshelter(std::vector<uint32_t>& ids) {
    for (uint32_t id : ids) g_structures.remove(id);
    ids.clear();
}

// --lights <n>, and --lights-report: n campfires on the ground round the
// camera, from a fixed sequence so a still is repeatable. 64 go within 60 m
// and the disc grows with the count, so density stays that of a large camp:
// 255 crammed into the same disc overflowed every cluster, which measured a
// test mistake rather than the engine.
void scatter_lights(int n) {
    const float rmax = 60.0f * std::sqrt((std::max)(float(n), 64.0f) / 64.0f);
    const engine::SeedGround& wg = g_world.ground();
    uint32_t h = 0x9e3779b9u;
    for (int i = 0; i < n; ++i) {
        h = h * 1664525u + 1013904223u;
        const float a = float(h >> 8) / 16777216.0f * 6.2831853f;
        h = h * 1664525u + 1013904223u;
        const float r = 8.0f + float(h >> 8) / 16777216.0f * (rmax - 8.0f);
        engine::LocalLight l = engine::make_campfire();
        l.pos[0] = g_camera.x + r * std::cos(a);
        l.pos[2] = g_camera.z + r * std::sin(a);
        l.pos[1] = wg.height(l.pos[0], l.pos[2]) + 0.5f;
        g_renderer.add_light(l);
    }
}

// THE SAME WAIT FOR A TEST. A mode that starts at the spawn begins in a world
// that is there: terrain and its colliders, trees, rocks, and the navmesh
// (which a player need not wait for and a creature test does). Each used to
// count its own warm-up frames, and a count is not a wait -- with vsync off
// ninety of them are over before the workers have placed a tree. Rendered
// with no body, so nobody falls through ground that has not arrived; the
// camera is put back. A mode that then moves somewhere else waits there
// itself. BIOMES_TEST_COLD=1 skips it: the A/B for "was it the loading".
void load_world_for_test_at(float x, float z, float ground);
void load_world_for_test() { load_world_for_test_at(g_spawn.x, g_spawn.z, g_spawn.ground); }

// ... and round anywhere else a test goes to.
void load_world_for_test_at(float x, float z, float ground) {
    if (std::getenv("BIOMES_TEST_COLD")) return;
    const engine::Camera was = g_camera;
    const bool vs = g_renderer.vsync();
    g_renderer.set_vsync(false);
    g_camera.x = x;
    g_camera.y = ground + 1.7f;
    g_camera.z = z;
    const double t0 = engine::startup_now_ms();
    int steady = 0, frames = 0;
    while (steady < kWorldSteady && engine::startup_now_ms() - t0 < 60000.0) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        if (copy_wanted()) {                             // --draw-mirror: it has to be told first,
            link_frame(0.0f, 0.0f);
            copy_host_frame(0.0f);                       // and the navmesh waits for the host's own trees
        }
        sync_physics_terrain();
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), 0.0f, v);
        g_renderer.render(v);
        if (g_nav_ok) g_nav.update(x, z, kNavRadius);
        steady = world_streamed() && (!g_nav_ok || g_nav.settled()) ? steady + 1 : 0;
        ++frames;
    }
    sync_physics_terrain();   // the last frame's: each chunk's heights are handed over once
    g_camera = was;
    g_renderer.set_vsync(vs);
    if (FILE* f = std::fopen("build/startup.txt", "a")) {
        std::fprintf(f, "           test world loaded round (%.0f, %.0f): %d frames, %.1f s%s\n", double(x), double(z), frames,
                     (engine::startup_now_ms() - t0) * 0.001, steady < kWorldSteady ? " -- GAVE UP WAITING" : "");
        std::fclose(f);
    }
}

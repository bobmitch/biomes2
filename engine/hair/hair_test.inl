// ---------------------------------------------------------------------------
// --hair-test [look|phys|cost] (docs/adr-029): strand hair on the player and on
// the creatures whose rows ask for it. Included by main.cpp, which it drives.
//
//   phys   the guides READ BACK and measured: lengths kept, out of the skull,
//          settling in a calm, streaming down a wind, hanging back from a start,
//          heavier wet, the same at 30 and 144 frames a second.
//   look   stills, build/hair_*.bmp; with --hair-only <word> just those whose
//          name holds it.
//   cost   the GPU's time on a head filling the view, at --res.
//
// build/hair_test.txt; the exit code is the number of failures.
// ---------------------------------------------------------------------------
namespace {

struct HairRig {
    float t = 0.0f;
    float yaw = 0.0f, pitch = 0.0f, dist = 1.0f, up = 1.62f;   // the camera, round the head
    float speed = 0.0f;              // what the animator is told
    bool  swim = false;
    void camera(engine::Camera& c) const {
        c.yaw = yaw;
        c.pitch = pitch;
        float f[3], r[3], u[3];
        c.basis(f, r, u);
        c.x = g_feet[0] - f[0] * dist;
        c.y = g_feet[1] + up - f[1] * dist;
        c.z = g_feet[2] - f[2] * dist;
    }
    void pose(float dt) {
        engine::LocomotionInput in;
        in.dt = dt;
        in.time = t;
        in.speed = speed;
        in.grounded = !swim;
        in.swimming = swim;
        in.torch = g_renderer.carried_torch();
        g_anim.update(in);
        publish_character();
    }
    // One frame of play, `move` metres a second.
    void frame(float dt, float mx = 0.0f, float mz = 0.0f, float turn = 0.0f) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        t += dt;
        g_feet[0] += mx * dt;
        g_feet[2] += mz * dt;
        g_char_yaw += turn * dt;
        pose(dt);
        engine::Camera c = g_camera;
        camera(c);
        engine::ViewConstants v = {};
        fill_view(c, g_res_w, g_res_h, t, v);
        g_renderer.render(v);
    }
    void run(float seconds, float dt = 1.0f / 60.0f, float mx = 0.0f, float mz = 0.0f, float turn = 0.0f) {
        for (int i = 0, n = int(seconds / dt + 0.5f); i < n; ++i) frame(dt, mx, mz, turn);
    }
    // A still of this instant: the simulation does not run on under it.
    bool shot(const std::string& name) {
        engine::Camera c = g_camera;
        camera(c);
        engine::ViewConstants v = {};
        fill_view(c, g_res_w, g_res_h, t, v);
        std::string err;
        g_renderer.set_post_dt_override(0.0f);
        const bool ok = g_renderer.capture(v, ("build/hair_" + name + ".bmp").c_str(), err);
        g_renderer.set_post_dt_override(-1.0f);
        return ok;
    }
};

struct HairMeasure {
    int   points = 0, guides = 0;
    float stretch = 0.0f, stretch_p99 = 0.0f;   // the worst segment's error, a share
    float inside = 0.0f;                        // the deepest a point is in the skull, m
    int   nans = 0;
    float tip_off[3] = {0, 0, 0};               // the tips' mean offset from the groom's shape
    float sag = 0.0f;                           // ... and its mean length
    std::vector<float> pos;
};

bool hair_measure(uint64_t id, const engine::hair::GroomMesh& gm, HairMeasure& out) {
    std::vector<float> rest;
    out = HairMeasure();
    if (!g_renderer.hair().read_guides(id, out.pos, rest, out.points)) return false;
    const int P = out.points, G = int(out.pos.size() / 3) / P;
    out.guides = G;
    float head[12];
    if (!g_renderer.hair().head_matrix(id, head)) return false;
    // Its inverse, to ask the skull's own field.
    const float s2 = head[0] * head[0] + head[4] * head[4] + head[8] * head[8];
    std::vector<float> err;
    for (int g = 0; g < G; ++g)
        for (int i = 0; i < P; ++i) {
            const float* p = &out.pos[size_t(g * P + i) * 3];
            if (!(p[0] == p[0] && p[1] == p[1] && p[2] == p[2])) { ++out.nans; continue; }
            if (i + 1 < P) {
                const float* q = p + 3;
                const float l = std::sqrt((q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]));
                const float want = gm.guide_rest[size_t(g * P + i) * 4 + 3] * std::sqrt(s2);
                err.push_back(std::fabs(l / want - 1.0f));
            }
            if (i >= 2) {
                float d[3] = {p[0] - head[3], p[1] - head[7], p[2] - head[11]}, b[3];
                for (int c = 0; c < 3; ++c) b[c] = (head[c] * d[0] + head[4 + c] * d[1] + head[8 + c] * d[2]) / s2;
                out.inside = (std::max)(out.inside, -gm.sdf.at(b));
            }
            if (i == P - 1) {
                const float* r = &rest[size_t(g * P + i) * 3];
                float l = 0.0f;
                for (int c = 0; c < 3; ++c) { out.tip_off[c] += (p[c] - r[c]) / float(G); l += (p[c] - r[c]) * (p[c] - r[c]); }
                out.sag += std::sqrt(l) / float(G);
            }
        }
    std::sort(err.begin(), err.end());
    if (!err.empty()) { out.stretch = err.back(); out.stretch_p99 = err[err.size() * 99 / 100]; }
    return true;
}

float hair_moved(const HairMeasure& a, const HairMeasure& b) {   // rms, m, less any shift of the head
    if (a.pos.size() != b.pos.size() || a.pos.empty()) return 1e9f;
    double s = 0.0;
    for (size_t i = 0; i < a.pos.size(); ++i) s += double(a.pos[i] - b.pos[i]) * double(a.pos[i] - b.pos[i]);
    return float(std::sqrt(s / double(a.pos.size() / 3)));
}

// How far the hair is into the body AS DRAWN: the mesh posed and baked on the CPU.
struct HairInBody {
    struct Part { float share = 0.0f, p999 = 0.0f, worst = 0.0f; };   // of points past 2 mm; metres
    Part guides, strands;       // the neck and all below it
    Part gskull, sskull;
};
bool hair_in_body(uint64_t id, const engine::CharacterModel& model, const engine::hair::GroomMesh& gm, HairInBody& out) {
    std::vector<float> g, rest, s, bones;
    int P = 0;
    float head[12], c[3];
    if (!g_renderer.hair().read_guides(id, g, rest, P) || !g_renderer.hair().read_strands(id, s, P, bones) || bones.empty() ||
        !g_renderer.hair().head_matrix(id, head)) return false;
    for (int r = 0; r < 3; ++r) c[r] = head[r * 4] * gm.centre[0] + head[r * 4 + 1] * gm.centre[1] + head[r * 4 + 2] * gm.centre[2] + head[r * 4 + 3];
    engine::hair::Sdf F;
    engine::hair::posed_field(model, bones.data(), c, 0.46f, 0.005f, F);
    const float s2 = head[0] * head[0] + head[4] * head[4] + head[8] * head[8];
    auto measure = [&](const std::vector<float>& p, HairInBody::Part& body, HairInBody::Part& skull) {
        std::vector<float> d[2];
        size_t n = 0;
        for (size_t i = 0; i < p.size() / 3; ++i) {
            if (int(i % size_t(P)) < 3) continue;       // the roots lie in the skin
            ++n;
            const float q[3] = {p[i * 3] - c[0], p[i * 3 + 1] - c[1], p[i * 3 + 2] - c[2]};
            if (std::fabs(q[0]) > 0.45f || std::fabs(q[1]) > 0.45f || std::fabs(q[2]) > 0.45f) continue;
            const float in = -F.at(q);
            if (in < 0.002f) continue;
            const float h[3] = {p[i * 3] - head[3], p[i * 3 + 1] - head[7], p[i * 3 + 2] - head[11]};
            float b[3];
            for (int k = 0; k < 3; ++k) b[k] = (head[k] * h[0] + head[4 + k] * h[1] + head[8 + k] * h[2]) / s2;
            d[gm.sdf.at(b) < 0.0f ? 1 : 0].push_back(in);
        }
        for (int k = 0; k < 2; ++k) {
            HairInBody::Part& o = k ? skull : body;
            o = HairInBody::Part();
            std::sort(d[k].begin(), d[k].end());
            o.share = float(d[k].size()) / float((std::max)(n, size_t(1)));
            if (!d[k].empty()) o.worst = d[k].back();
            const size_t past = n / 1000;
            if (d[k].size() > past) o.p999 = d[k][d[k].size() - 1 - past];
        }
    };
    measure(g, out.guides, out.gskull);
    measure(s, out.strands, out.sskull);
    return true;
}

}  // namespace

int run_hair_test(const engine::TestRun& args) {
    const std::string& cl = args.hl;
    int fails = 0;
    FILE* f = nullptr;
    auto check = [&](bool ok, const char* fmt, auto... a) {
        std::fprintf(f, "%s  ", ok ? "ok  " : "FAIL");
        std::fprintf(f, fmt, a...);
        std::fprintf(f, "\n");
        std::fflush(f);
        if (!ok) ++fails;
    };
    std::string what;
    {
        char tok[32] = {};
        if (std::sscanf(cl.c_str() + cl.find("--hair-test") + 11, " %31s", tok) == 1 && tok[0] != '-') what = tok;
    }
    f = std::fopen(("build/hair_test" + (what.empty() ? what : "_" + what) + ".txt").c_str(), "w");
    if (!f) return 1;
    std::string only;
    {
        char tok[64] = {};
        const size_t at = cl.find("--hair-only ");
        if (at != std::string::npos && std::sscanf(cl.c_str() + at + 12, "%63s", tok) == 1) only = tok;
    }
    if (what == "look") g_renderer.set_trees(false);   // in the sun, not in a wood's shade
    const bool phys = what.empty() || what == "phys", look = what.empty() || what == "look", cost = what == "cost";

    g_renderer.set_vsync(false);   // simulated time: nothing here waits for a display

    // Whose hair: the player's, or a creature's (--hair-kind) stood in their place.
    g_walk = true;
    g_cam_dist = g_cam_dist_now = 4.5f;
    const float sx = g_spawn.x, sz = g_spawn.z;
    g_physics.place_character(sx, g_world.ground().height(sx, sz) + 2.0f, sz);
    g_physics.character_position(g_feet);
    g_char_yaw = 0.0f;
    engine::Weather& W = g_world.weather();
    if (cl.find("--wind ") == std::string::npos) W.set_wind(0.5f);
    W.set_heading(0.0f);
    HairRig rig;
    for (int i = 0; i < 200; ++i) {
        step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
        rig.frame(1.0f / 60.0f);
    }
    g_physics.character_position(g_feet);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    engine::HairSystem& H = g_renderer.hair();
    const uint64_t me = engine::CharacterRenderer::kPlayerHairId;
    std::fprintf(f, "%s\n%.1f MB\n", g_renderer.hair_note().c_str(), double(H.bytes()) / 1048576.0);
    check(H.ready() && g_renderer.player_groom() >= 0, "the player's groom was grown");
    check(H.wearing(me), "the player is wearing it");
    for (size_t k = 0; k < g_creature_table.kinds.size(); ++k)
        if (!g_creature_table.kinds[k].hair.empty())
            check(g_kind_groom[k] >= 0, "%s wears %s", g_creature_table.kinds[k].id.c_str(), g_creature_table.kinds[k].hair.c_str());
    if (fails) { std::fclose(f); g_renderer.shutdown(); g_physics.shutdown(); return fails; }
    const engine::hair::GroomMesh gm = *H.mesh(g_renderer.player_groom());
    auto settle = [&](float s) { rig.speed = 0.0f; rig.run(s); };
    auto reset = [&] {
        for (int k = 0; k < 3; ++k) g_feet[k] = home[k];
        g_char_yaw = 0.0f;
        rig.speed = 0.0f;
        rig.swim = false;
        H.settings().wet = -1.0f;
        W.set_wind(0.0f);
        rig.run(0.1f);
    };

    // Into the nearest water of three to six metres; gives the sea's level.
    auto to_sea = [&]() {
        const float sl = g_world.ground().params().sea_level;
        float best = 1e9f, at[2] = {home[0], home[2]};
        for (int i = 0; i < 40000; ++i) {
            const float r = 6.0f * std::sqrt(float(i)), a = 2.399963f * float(i);
            const float x = home[0] + r * std::cos(a), z = home[2] + r * std::sin(a);
            const float d = sl - g_world.ground().height(x, z);
            if (d > 3.0f && d < 6.0f && r < best) { best = r; at[0] = x; at[1] = z; break; }
        }
        g_feet[0] = at[0]; g_feet[2] = at[1];
        rig.swim = true;
        std::fprintf(f, "in the sea %.0f m off\n", best);
        return sl;
    };

    // --hair-test body: in what the player does, how much of it is in them.
    if (what == "body") {
        std::fprintf(f, "\nIN THE BODY AS DRAWN: %% of points over 2 mm deep, 99.9th percentile and deepest (mm)\n");
        std::fprintf(f, "%-12s  %-23s %-23s %-23s %-23s\n", "", "guides, body", "strands, body", "guides, skull", "strands, skull");
        const struct { const char* n; float speed; bool swim, torch; float turn; } acts[] = {
            {"standing", 0.0f, false, false, 0.0f}, {"walking", 1.4f, false, false, 0.0f}, {"jogging", 5.0f, false, false, 0.0f},
            {"sprinting", 8.0f, false, false, 0.0f}, {"torch", 0.0f, false, true, 0.0f}, {"turning", 0.0f, false, false, 6.0f},
            {"swimming", 2.0f, true, false, 0.0f}};
        for (const auto& A : acts) {
            reset();
            rig.speed = A.speed;
            rig.swim = A.swim;
            g_renderer.set_carried_torch(A.torch);
            HairInBody m;
            float v[12] = {};
            const int kShots = 6;
            rig.run(1.2f, 1.0f / 60.0f, 0.0f, 0.0f, A.turn);
            for (int k = 0; k < kShots; ++k) {
                rig.run(0.17f, 1.0f / 60.0f, 0.0f, 0.0f, A.turn);
                hair_in_body(me, g_renderer.character().model(), gm, m);
                const HairInBody::Part* q[4] = {&m.guides, &m.strands, &m.gskull, &m.sskull};
                for (int j = 0; j < 4; ++j) {
                    v[j * 3] += 100.0f * q[j]->share / float(kShots);
                    v[j * 3 + 1] = (std::max)(v[j * 3 + 1], 1000.0f * q[j]->p999);
                    v[j * 3 + 2] = (std::max)(v[j * 3 + 2], 1000.0f * q[j]->worst);
                }
            }
            // Hands and feet fly; what the eye would find is a lock in a shoulder.
            std::fprintf(f, "%s%-12s", v[0] < 0.1f && v[3] < 0.5f && v[9] < 0.1f ? "" : (++fails, "FAIL "), A.n);
            for (int j = 0; j < 4; ++j) std::fprintf(f, "  %5.2f%% %5.1f %6.1f  ", double(v[j * 3]), double(v[j * 3 + 1]), double(v[j * 3 + 2]));
            std::fprintf(f, "\n");
            std::fflush(f);
        }
        g_renderer.set_carried_torch(false);

        // SOMETHING WORN: the body's own mesh, its chest and shoulders let out by
        // four centimetres, as a jerkin would be. The hair has to come out with it.
        reset();
        {
            const engine::CharacterModel& M = g_renderer.character().model();
            engine::CharacterModel coat;
            coat.joints = M.joints;
            coat.vertices = M.vertices;
            const std::string over[] = {"spine_02", "spine_03", "clavicle_l", "clavicle_r", "upperarm_l", "upperarm_r"};
            auto on = [&](const engine::CharacterVertex& v) {
                int w = 0;
                for (int k = 0; k < 4; ++k) for (const std::string& n : over) if (M.joints[v.joints[k]].name == n) w += v.weights[k];
                return w > 200;
            };
            for (engine::CharacterVertex& v : coat.vertices) for (int k = 0; k < 3; ++k) v.pos[k] += 0.04f * v.nrm[k];
            for (size_t t = 0; t < M.indices.size(); t += 3)
                if (on(M.vertices[M.indices[t]]) && on(M.vertices[M.indices[t + 1]]) && on(M.vertices[M.indices[t + 2]]))
                    coat.indices.insert(coat.indices.end(), {M.indices[t], M.indices[t + 1], M.indices[t + 2]});
            // How near the shoulders' skin the strands come, bare and dressed.
            auto near_skin = [&] {
                std::vector<float> g, rest, s, bones;
                int P = 0;
                float head[12], c[3];
                H.read_guides(me, g, rest, P);
                H.read_strands(me, s, P, bones);
                H.head_matrix(me, head);
                for (int r = 0; r < 3; ++r) c[r] = head[r * 4] * gm.centre[0] + head[r * 4 + 1] * gm.centre[1] + head[r * 4 + 2] * gm.centre[2] + head[r * 4 + 3];
                engine::hair::Sdf F;
                engine::CharacterModel part = M;
                part.indices.clear();
                for (size_t i = 0; i < coat.indices.size(); ++i) part.indices.push_back(coat.indices[i]);
                engine::hair::posed_field(part, bones.data(), c, 0.46f, 0.005f, F);
                std::vector<float> d;
                for (size_t i = 0; i < g.size() / 3; ++i) {
                    const float q[3] = {g[i * 3] - c[0], g[i * 3 + 1] - c[1], g[i * 3 + 2] - c[2]};
                    const float v = F.at(q);
                    if (v > -0.02f && v < 0.08f) d.push_back(v);
                }
                std::sort(d.begin(), d.end());
                return d.empty() ? 0.0f : d[d.size() / 5];
            };
            settle(2.0f);
            const float bare = near_skin();
            engine::hair::BodySurface both;
            std::string why;
            const auto t0 = std::chrono::steady_clock::now();
            const bool made = engine::hair::add_surface(M, M, "Head", both, why) && engine::hair::add_surface(M, coat, "Head", both, why);
            const int s = made ? H.add_surface(both, why) : -1;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            check(s >= 0, "a jerkin over the body: %d points in %.0f ms %s", int(both.points.size()), ms, why.c_str());
            H.wear(me, s);
            settle(2.0f);
            const float dressed = near_skin();
            check(dressed > bare + 0.025f, "the hair lies on it: %.1f mm off the shoulders' skin, %.1f bare", 1000.0f * dressed, 1000.0f * bare);
            H.wear(me, -1);
            settle(3.0f);
            const float off = near_skin();
            check(off < bare + 0.004f, "... and on the skin again with it off: %.1f mm", 1000.0f * off);
        }
    }

    if (phys) {
        HairMeasure a, b;
        W.set_wind(0.0f);
        settle(4.0f);
        hair_measure(me, gm, a);
        std::fprintf(f, "\nPHYSICS: %d guides of %d points\n", a.guides, a.points);
        check(a.nans == 0, "no point is not a number (%d)", a.nans);
        check(a.stretch_p99 < 0.02f && a.stretch < 0.10f, "lengths are kept: 99th percentile %.2f%%, worst %.1f%%",
              100.0f * a.stretch_p99, 100.0f * a.stretch);
        check(a.inside < 0.004f, "nothing in the skull: deepest %.1f mm", 1000.0f * a.inside);
        // Held still by the pose: the idle breathes, so freeze it.
        const float t_keep = rig.t;
        auto still = [&](float s) {
            for (int i = 0; i < int(s * 60.0f); ++i) {
                rig.t += 1.0f / 60.0f;
                engine::Camera c = g_camera;
                rig.camera(c);
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, rig.t, v);
                g_renderer.render(v);
            }
        };
        (void)t_keep;
        still(3.0f);
        hair_measure(me, gm, a);
        still(0.5f);
        hair_measure(me, gm, b);
        check(hair_moved(a, b) < 0.0006f, "a still head in a calm: the hair is at rest (%.3f mm rms in half a second)",
              1000.0f * hair_moved(a, b));
        {
            // Who is still moving, and whether it dies away.
            int busy = 0;
            float worst = 0.0f, up = 0.0f;
            for (int g = 0; g < b.guides; ++g) {
                float m = 0.0f;
                for (int i = 0; i < b.points; ++i)
                    for (int c = 0; c < 3; ++c) m = (std::max)(m, std::fabs(a.pos[size_t(g * b.points + i) * 3 + size_t(c)] - b.pos[size_t(g * b.points + i) * 3 + size_t(c)]));
                if (m > 0.001f) { ++busy; up += b.pos[size_t(g * b.points + b.points - 1) * 3 + 1] - g_feet[1]; }
                worst = (std::max)(worst, m);
            }
            HairMeasure c0, c1;
            still(4.0f);
            hair_measure(me, gm, c0);
            still(0.5f);
            hair_measure(me, gm, c1);
            std::fprintf(f, "      %d guides moved over a millimetre (worst %.1f mm, their tips %.2f m up); four seconds on, %.3f mm rms\n", busy,
                         1000.0f * worst, busy ? up / float(busy) : 0.0f, 1000.0f * hair_moved(c0, c1));
        }
        const HairMeasure calm = b;
        check(calm.sag < 0.045f, "it holds its style: tips %.1f cm from the groom's shape (%.1f %.1f %.1f)", 100.0f * calm.sag,
              100.0f * calm.tip_off[0], 100.0f * calm.tip_off[1], 100.0f * calm.tip_off[2]);

        // --hair-only sea: the water alone, while tuning it.
        const bool sea_only = only == "sea";
        if (!sea_only) {
        W.set_heading(0.0f);   // towards +x
        float last = 0.0f;
        for (float w : {5.0f, 12.0f}) {
            W.set_wind(w);
            still(2.0f);
            float mean = 0.0f, worst_in = 0.0f, st = 0.0f;
            for (int i = 0; i < 6; ++i) {
                still(0.25f);
                hair_measure(me, gm, b);
                mean += (b.tip_off[0] - calm.tip_off[0]) / 6.0f;
                worst_in = (std::max)(worst_in, b.inside);
                st = (std::max)(st, b.stretch_p99);
            }
            check(mean > last + 0.004f, "in %.0f m/s of wind the tips stream %.1f cm down it (more than the last)", w, 100.0f * mean);
            check(worst_in < 0.006f && st < 0.04f, "... out of the skull (%.1f mm) and their own length (%.2f%%)", 1000.0f * worst_in, 100.0f * st);
            last = mean;
        }
        W.set_wind(0.0f);
        still(3.0f);

        // A start: the head goes, the hair is left behind, then catches up.
        hair_measure(me, gm, a);
        rig.speed = 5.0f;
        for (int i = 0; i < 9; ++i) rig.frame(1.0f / 60.0f, 0.0f, 5.0f);
        hair_measure(me, gm, b);
        check(b.tip_off[2] - a.tip_off[2] < -0.008f, "a start at 5 m/s leaves the tips %.1f cm behind", -100.0f * (b.tip_off[2] - a.tip_off[2]));
        check(b.stretch_p99 < 0.05f && b.inside < 0.006f, "... lengths %.2f%%, skull %.1f mm", 100.0f * b.stretch_p99, 1000.0f * b.inside);
        // Running, against running on the spot: the same stride, no air going past.
        float back[2] = {0, 0};
        for (int moving = 1; moving >= 0; --moving) {
            rig.run(1.0f, 1.0f / 60.0f, 0.0f, 5.0f * float(moving));
            for (int i = 0; i < 24; ++i) {
                rig.run(0.05f, 1.0f / 60.0f, 0.0f, 5.0f * float(moving));
                hair_measure(me, gm, b);
                back[moving] += b.tip_off[2] / 24.0f;
            }
        }
        check(back[1] < back[0] - 0.006f, "running, its own wind holds them back %.1f cm (%.1f against %.1f on the spot)",
              100.0f * (back[0] - back[1]), 100.0f * back[1], 100.0f * back[0]);
        // A spin.
        rig.speed = 0.0f;
        rig.run(0.6f, 1.0f / 60.0f, 0.0f, 0.0f, 10.0f);
        hair_measure(me, gm, b);
        check(b.nans == 0 && b.stretch_p99 < 0.06f && b.inside < 0.008f, "a fast turn: lengths %.2f%%, skull %.1f mm",
              100.0f * b.stretch_p99, 1000.0f * b.inside);

        // Wet: heavier and closer. Dry again it comes back.
        reset();
        still(3.0f);
        hair_measure(me, gm, a);
        H.settings().wet = 1.0f;
        still(3.0f);
        hair_measure(me, gm, b);
        check(b.tip_off[1] < a.tip_off[1] - 0.002f, "wet, the tips hang %.1f cm lower", 100.0f * (a.tip_off[1] - b.tip_off[1]));
        {
            // The body of it, not its ends: a third of the way down, how far it has
            // sunk towards the head.
            float sunk = 0.0f;
            for (int g = 0; g < a.guides; ++g) {
                const size_t i = size_t(g * a.points + a.points / 3) * 3 + 1;
                sunk += (a.pos[i] - b.pos[i]) / float(a.guides);
            }
            check(sunk > 0.008f, "... and its body has sunk %.1f cm", 100.0f * sunk);
            // In a wind, wet and dry.
            float blown[2] = {0, 0};
            for (int w = 1; w >= 0; --w) {
                H.settings().wet = float(w);
                W.set_wind(0.0f);
                still(3.0f);
                HairMeasure c;
                hair_measure(me, gm, c);
                W.set_wind(9.0f);
                still(2.0f);
                for (int i = 0; i < 8; ++i) { still(0.25f); hair_measure(me, gm, b); blown[w] += (b.tip_off[0] - c.tip_off[0]) / 8.0f; }
            }
            check(blown[1] < 0.6f * blown[0], "9 m/s of wind moves it %.1f cm wet and %.1f dry", 100.0f * blown[1], 100.0f * blown[0]);
            W.set_wind(0.0f);
        }
        H.settings().wet = -1.0f;
        H.set_wetness(me, 0.0f);
        still(4.0f);
        hair_measure(me, gm, b);
        check(hair_moved(a, b) < 0.006f, "dry again, it goes back (%.1f mm rms)", 1000.0f * hair_moved(a, b));

        // The close-up detail changed as an option is, frames in flight and all.
        {
            const int was = H.settings().detail;
            const UINT64 held = H.bytes();
            UINT64 low = held;
            for (int i = 0; i < 12; ++i) { H.settings().detail = i & 1; still(1.0f / 60.0f); low = (std::min)(low, H.bytes()); }
            H.settings().detail = was;
            still(0.2f);
            hair_measure(me, gm, b);
            check(H.bytes() == held && low < held && b.nans == 0, "its close-up detail changes under it: %.0f MB, %.0f at the lowest",
                  double(held) / 1048576.0, double(low) / 1048576.0);
        }

        // Rain on it, then the table again under it (F12).
        reset();
        g_world.set_rain(1.0f);
        still(3.0f);
        float wet = 0.0f;
        for (const engine::HairSystem::Report& q : H.report()) if (q.id == me) wet = q.wet;
        g_world.set_rain(-1.0f);
        check(wet > 0.05f && wet < 0.4f, "three seconds of downpour wet it %.2f", wet);
        std::string rerr;
        const bool again = g_renderer.reload_hair(rerr);
        still(1.0f);
        check(again && H.wearing(me), "hair.json reloaded under it: still worn %s", rerr.c_str());

        }

        // UNDER WATER, upright and still, wholly in it: it lifts, it never quite
        // rests, and it goes with the water -- streaming behind a swimmer, on past
        // the face when they stop.
        {
            reset();
            const float sl = to_sea();
            rig.swim = false;
            g_feet[1] = sl - 2.8f;
            rig.run(0.2f);
            still(6.0f);
            HairMeasure u0, u1;
            float lift = 0.0f, speed = 0.0f, fore = 0.0f;
            hair_measure(me, gm, u0);
            for (int i = 0; i < 12; ++i) {
                still(0.25f);
                hair_measure(me, gm, u1);
                speed += hair_moved(u0, u1) / 0.25f / 12.0f;
                lift += (u1.tip_off[1] - calm.tip_off[1]) / 12.0f;
                fore += u1.tip_off[2] / 12.0f;
                u0 = u1;
            }
            check(lift > 0.05f, "under water the tips float %.1f cm higher than they hang", 100.0f * lift);
            check(speed > 0.015f && speed < 0.25f, "... and drift, at %.1f cm/s", 100.0f * speed);
            // With the water dead still nothing should move it but its own settling:
            // what does is the solver's.
            H.settings().water = 0.0f;
            still(6.0f);
            float idle = 0.0f;
            hair_measure(me, gm, u0);
            for (int i = 0; i < 6; ++i) { still(0.25f); hair_measure(me, gm, u1); idle += hair_moved(u0, u1) / 0.25f / 6.0f; u0 = u1; }
            H.settings().water = 1.0f;
            check(idle < 0.02f, "... and in dead still water it comes to rest: %.1f cm/s", 100.0f * idle);
            still(3.0f);
            check(u1.nans == 0 && u1.stretch_p99 < 0.05f && u1.inside < 0.006f, "... lengths %.2f%%, skull %.1f mm",
                  100.0f * u1.stretch_p99, 1000.0f * u1.inside);
            for (int i = 0; i < 90; ++i) { g_feet[2] += 1.6f / 60.0f; publish_character(); still(1.0f / 59.0f); }
            hair_measure(me, gm, u1);
            check(u1.tip_off[2] - fore < -0.05f, "swimming at 1.6 m/s it streams %.1f cm behind", -100.0f * (u1.tip_off[2] - fore));
            still(0.8f);
            hair_measure(me, gm, u1);
            const float past = u1.tip_off[2] - fore;
            check(past > 0.02f, "stopped, it drifts on %.1f cm past where it floated", 100.0f * past);
            // Up through the surface, over a second, and dried: it comes down, and lies
            // as it did.
            for (int i = 0; i < 60; ++i) { g_feet[1] += 2.1f / 60.0f; publish_character(); still(1.0f / 59.0f); }
            H.settings().wet = 0.0f;
            still(4.0f);
            H.settings().wet = -1.0f;
            hair_measure(me, gm, u1);
            float dn = 0.0f;
            for (int c = 0; c < 3; ++c) dn += (u1.tip_off[c] - calm.tip_off[c]) * (u1.tip_off[c] - calm.tip_off[c]);
            check(std::sqrt(dn) < 0.04f && u1.sag < calm.sag + 0.05f && u1.inside < 0.006f,
                  "out of the water it hangs again: tips %.1f cm from where they were, %.1f cm from the style (%.1f before)",
                  100.0f * std::sqrt(dn), 100.0f * u1.sag, 100.0f * calm.sag);
        }

        if (!sea_only) {
        // The same start at three frame rates: how far back the tips are thrown.
        // The furthest, not a moment's: they swing fast, and a frame's delay is
        // centimetres of it.
        float thrown[3] = {0, 0, 0};
        const float hz[3] = {30.0f, 60.0f, 144.0f};
        for (int k = 0; k < 3; ++k) {
            reset();
            still(2.5f);
            hair_measure(me, gm, a);
            for (int i = 0, n = int(0.5f * hz[k] + 0.5f); i < n; ++i) {
                rig.t += 1.0f / hz[k];
                g_feet[2] += 3.0f / hz[k];
                publish_character();
                engine::Camera c = g_camera;
                rig.camera(c);
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, rig.t, v);
                g_renderer.render(v);
                if (k < 2 || i % 3 == 0) {
                    hair_measure(me, gm, b);
                    thrown[k] = (std::max)(thrown[k], a.tip_off[2] - b.tip_off[2]);
                }
            }
        }
        check(std::fabs(thrown[0] - thrown[1]) < 0.15f * thrown[1] + 0.003f && std::fabs(thrown[2] - thrown[1]) < 0.15f * thrown[1] + 0.003f,
              "30, 60 and 144 frames a second agree: a start throws the tips %.1f, %.1f, %.1f cm back", 100.0f * thrown[0],
              100.0f * thrown[1], 100.0f * thrown[2]);
        }
        reset();
    }

    if (look) {
        std::fprintf(f, "\nSTILLS\n");
        const float kPi = 3.1415927f;
        auto want = [&](const char* n) { return only.empty() || std::string(n).find(only) != std::string::npos; };
        auto take = [&](const char* n, float yaw, float pitch, float dist, float up) {
            if (only != "fire" && !want(n)) return;
            rig.yaw = yaw; rig.pitch = pitch; rig.dist = dist; rig.up = up;
            rig.run(0.2f);
            const bool ok = rig.shot(n);
            const std::vector<engine::HairSystem::Report>& R = H.report();
            std::fprintf(f, "%-14s %s", n, ok ? "" : "FAILED");
            for (const engine::HairSystem::Report& q : R)
                std::fprintf(f, " [%d of %d strands, stride %d, radius %.0f px, 1/%d, wet %.2f]", q.strands, q.total, q.stride, q.px,
                             q.downscale, q.wet);
            std::fprintf(f, "\n");
            std::fflush(f);
            if (!ok) ++fails;
        };
        const float hour = g_renderer.time_of_day();
        if (only.empty() || want("day")) {
            reset();
            settle(2.0f);
            take("day_front", kPi, 0.0f, 0.75f, 1.60f);
            take("day_three", kPi * 0.78f, -0.05f, 0.75f, 1.60f);
            take("day_left", -kPi * 0.5f, 0.0f, 0.75f, 1.60f);
            take("day_right", kPi * 0.5f, 0.0f, 0.75f, 1.60f);
            take("day_back", 0.0f, -0.05f, 0.75f, 1.60f);
            take("day_top", 0.35f, -0.9f, 0.8f, 1.64f);
            take("day_play", 0.35f, -0.2f, 4.5f, 1.55f);
            take("day_far", 0.35f, -0.1f, 14.0f, 1.3f);
        }
        // No sun on it: under a closed sky, in the shade of a wood, at dusk, by the
        // moon, in the rain. Each without the sky's sheen (_0) and with it (_1).
        if (only.compare(0, 5, "shade") == 0) {   // --hair-only shade, or shade_wood and so on
            const struct { const char* n; float hour, storm; bool trees; float wet; } at[] = {
                {"overcast", 12.0f, 0.92f, false, 0.0f}, {"wood", 10.0f, 0.0f, true, 0.0f}, {"dusk", 20.0f, 0.0f, false, 0.0f},
                {"moon", 23.0f, 0.0f, false, 0.0f}, {"rain", 12.0f, 0.92f, false, 1.0f}};
            for (const auto& q : at) {
                if (only.size() > 6 && only.compare(6, std::strlen(q.n), q.n) != 0) continue;
                reset();
                g_renderer.set_trees(q.trees);
                g_renderer.set_time_of_day(q.hour);
                g_world.set_rain(0.0f);
                H.settings().wet = q.wet;
                H.settings().sim = false;
                W.set_storm(q.storm);
                rig.run(1.0f);
                const float ys[] = {kPi, kPi * 0.6f, 0.35f}, ds[] = {0.75f, 0.9f, 2.2f};
                const float was = H.settings().sheen;
                for (int v = 0; v < 3; ++v)
                    for (int m = 0; m < 2; ++m) {
                        H.settings().sheen = m ? was : 0.0f;
                        const std::string n = std::string("shade_") + q.n + "_" + char('0' + v) + "_" + char('0' + m);
                        take(n.c_str(), ys[v], -0.05f, ds[v], 1.60f);
                    }
                H.settings().sheen = was;
            }
            H.settings().sim = true;
            g_world.set_rain(-1.0f);
            g_renderer.set_trees(false);
            g_renderer.set_time_of_day(hour);
        }
        if (want("wind")) {
            reset();
            W.set_wind(12.0f);
            settle(2.5f);
            take("wind_front", kPi, 0.0f, 0.9f, 1.60f);
            take("wind_side", -kPi * 0.5f, 0.0f, 0.9f, 1.60f);
        }
        if (want("run")) {
            reset();
            rig.speed = 5.0f;
            rig.yaw = -kPi * 0.5f; rig.dist = 1.4f; rig.up = 1.5f; rig.pitch = 0.0f;
            rig.run(1.0f, 1.0f / 60.0f, 0.0f, 5.0f);
            rig.shot("run_side");
            reset();
            rig.yaw = kPi; rig.dist = 0.9f; rig.up = 1.6f;
            rig.run(0.35f, 1.0f / 60.0f, 0.0f, 0.0f, 9.0f);
            rig.yaw = g_char_yaw + kPi;
            rig.shot("run_turn");
        }
        if (want("wet")) {
            reset();
            H.settings().wet = 1.0f;
            settle(2.5f);
            take("wet_front", kPi * 0.85f, 0.0f, 0.75f, 1.60f);
            take("wet_back", 0.3f, 0.0f, 0.75f, 1.60f);
            // Dry, soaked and half dry, in the same turn and the same wind.
            for (int k = 0; k < 3; ++k) {
                const float wetness[3] = {0.0f, 1.0f, 0.5f};
                const std::string tag = std::to_string(int(100.0f * wetness[k]));
                reset();
                H.settings().wet = wetness[k];
                settle(2.5f);
                rig.yaw = kPi; rig.dist = 0.9f; rig.up = 1.6f; rig.pitch = 0.0f;
                rig.shot("wet_still_" + tag);
                rig.run(0.35f, 1.0f / 60.0f, 0.0f, 0.0f, 9.0f);
                rig.yaw = g_char_yaw + kPi;
                rig.shot("wet_turn_" + tag);
            }
            H.settings().wet = -1.0f;
            H.set_wetness(me, 0.0f);
        }
        if (want("low")) {
            // A low sun, before it and behind it.
            reset();
            g_renderer.set_time_of_day(17.6f);
            settle(1.5f);
            float sd[3], moon[3];
            engine::Sky::light_dirs(17.6f, sd, moon);
            const float to_sun = std::atan2(sd[0], sd[2]);
            g_char_yaw = to_sun + kPi * 0.8f;
            settle(1.5f);
            take("low_back", to_sun, 0.02f, 0.75f, 1.60f);
            take("low_front", to_sun + kPi, 0.02f, 0.75f, 1.60f);
            g_renderer.set_time_of_day(hour);
        }
        if (want("night")) {
            reset();
            g_renderer.set_time_of_day(23.0f);
            g_renderer.set_carried_torch(true);
            settle(1.5f);
            take("night_front", kPi, 0.0f, 0.75f, 1.60f);
            take("night_back", 0.3f, 0.0f, 0.9f, 1.60f);
            g_renderer.set_carried_torch(false);
            g_renderer.set_time_of_day(hour);
        }
        // By firelight, from where it is played: --hair-only fire. Nothing, the torch
        // carried, a campfire behind the player and one before them.
        if (only == "fire") {
            reset();
            if (cl.find("--time ") == std::string::npos) g_renderer.set_time_of_day(23.0f);
            H.settings().sim = false;
            for (int k = 0; k < 4; ++k) {
                g_renderer.set_carried_torch(k == 1);
                g_renderer.clear_lights();
                if (k > 1) {
                    engine::LocalLight l;
                    l.pos[0] = g_feet[0] + 0.5f;
                    l.pos[2] = g_feet[2] + (k == 2 ? -1.8f : 1.8f);
                    l.pos[1] = g_world.ground_below(l.pos[0], l.pos[2], g_feet[1] + 2.0f) + 0.62f;
                    l.color[0] = 1.0f; l.color[1] = 0.58f; l.color[2] = 0.25f;
                    l.lumens = 1500.0f; l.range = 30.0f; l.flicker = 0.0f;
                    g_renderer.add_light(l);
                }
                settle(1.0f);
                const std::string n = "fire_" + std::to_string(k);
                take((n + "_play").c_str(), 0.35f, -0.2f, 4.5f, 1.55f);
                take((n + "_back").c_str(), 0.2f, -0.1f, 1.4f, 1.60f);
                take((n + "_right").c_str(), 1.2f, -0.1f, 1.4f, 1.60f);
                take((n + "_left").c_str(), -1.2f, -0.1f, 1.4f, 1.60f);
            }
            g_renderer.set_carried_torch(false);
            g_renderer.clear_lights();
            H.settings().sim = true;
            g_renderer.set_time_of_day(hour);
        }
        if (!only.empty() && want("shimmer")) {
            // Consecutive raw frames of a held pose in a light air, strands and
            // then the sculpted hair: tools/profile/hair_shimmer.py reads them.
            for (int on = 1; on >= 0; --on)
                for (int near_ = 0; near_ < 2; ++near_) {
                    reset();
                    H.settings().on = on != 0;
                    rig.yaw = 0.35f; rig.dist = near_ ? 1.4f : 4.5f; rig.up = 1.6f; rig.pitch = -0.1f;
                    settle(1.5f);
                    g_renderer.set_capture_raw(true);
                    for (int i = 0; i < 8; ++i) {
                        rig.t += 1.0f / 60.0f;
                        engine::Camera c = g_camera;
                        rig.camera(c);
                        engine::ViewConstants v = {};
                        fill_view(c, g_res_w, g_res_h, rig.t, v);
                        std::string err;
                        char p[96];
                        std::snprintf(p, sizeof p, "build/hair_shimmer_%s_%s_%d.bmp", on ? "strands" : "sculpted", near_ ? "near" : "play", i);
                        g_renderer.capture(v, p, err);
                    }
                    g_renderer.set_capture_raw(false);
                }
            H.settings().on = true;
        }
        if (want("sea")) {
            // In the water: swimming with the head out, and wholly under, seen
            // from over the surface and from beneath it.
            reset();
            const float sl = to_sea();
            const float drop[2] = {1.30f, 2.0f};
            for (int k = 0; k < 2; ++k) {
                g_feet[1] = sl - drop[k];
                rig.yaw = -kPi * 0.5f; rig.pitch = -0.35f; rig.dist = 2.0f; rig.up = drop[k] + 0.1f;
                rig.run(2.5f);
                take(k ? "sea_under" : "sea_swim", -kPi * 0.6f, -0.35f, 2.0f, drop[k] + 0.1f);
            }
            take("sea_eye_under", -kPi * 0.6f, 0.0f, 1.6f, 1.2f);
            // Hanging in it, upright; swimming; and stopping.
            rig.swim = false;
            g_feet[1] = sl - 2.6f;
            rig.yaw = -kPi * 0.7f; rig.pitch = 0.0f; rig.dist = 1.1f; rig.up = 1.62f;
            rig.run(4.0f);
            for (int i = 0; i < 4; ++i) {
                rig.run(1.2f);
                rig.shot("sea_float_" + std::to_string(i));
            }
            rig.yaw = -kPi * 0.5f;
            rig.run(1.5f, 1.0f / 60.0f, 0.0f, 1.6f);
            rig.shot("sea_going");
            rig.run(0.5f);
            rig.shot("sea_stop_0");
            rig.run(0.7f);
            rig.shot("sea_stop_1");
            rig.yaw = -kPi * 0.6f; rig.pitch = -0.2f; rig.dist = 1.3f;
            for (int i = 0; i < 60; ++i) { g_feet[1] += 1.7f / 60.0f; rig.frame(1.0f / 60.0f); }
            rig.shot("sea_out_0");
            rig.run(3.0f);
            rig.shot("sea_out_1");
        }
        for (size_t k = 0; k < g_creature_table.kinds.size(); ++k) {
            const engine::mobs::CreatureKind& K = g_creature_table.kinds[k];
            if (K.hair.empty() || !(only.empty() || K.id.find(only) != std::string::npos)) continue;
            reset();
            const float s = K.scale;
            const float at[3] = {home[0] + 4.0f, g_world.ground_below(home[0] + 4.0f, home[2], home[1] + 3.0f), home[2]};
            const uint32_t id = g_creatures.spawn_at(int(k), at, 0.0f, 12.0 * 3600.0, 0);
            const float keep[3] = {g_feet[0], g_feet[1], g_feet[2]};
            const float head = K.quadruped() ? K.body.height + 0.1f : 1.60f * s;
            const float fore = K.quadruped() ? K.body.length * 0.75f : 0.0f;   // its head is ahead of its feet
            // The camera is the rig's, about the creature's feet.
            auto cam = [&](const char* tag, float yaw, float dist, bool shoot) {
                engine::Camera c = g_camera;
                for (int j = 0; j < (shoot ? 12 : 120); ++j) {
                    rig.t += 1.0f / 60.0f;
                    publish_character();
                    publish_creatures(1.0f / 60.0f, at);
                    c.yaw = yaw; c.pitch = 0.0f;
                    float fw[3], r[3], u[3];
                    c.basis(fw, r, u);
                    c.x = at[0] - fw[0] * dist; c.y = at[1] + head - fw[1] * dist; c.z = at[2] + fore - fw[2] * dist;
                    engine::ViewConstants v = {};
                    fill_view(c, g_res_w, g_res_h, rig.t, v);
                    g_renderer.render(v);
                    if (shoot && j == 11) {
                        std::string err;
                        g_renderer.set_post_dt_override(0.0f);
                        g_renderer.capture(v, ("build/hair_" + K.id + "_" + tag + ".bmp").c_str(), err);
                        g_renderer.set_post_dt_override(-1.0f);
                    }
                }
            };
            cam("", kPi, 1.0f * s, false);
            bool worn = false;
            for (const engine::HairSystem::Report& q : H.report()) worn = worn || q.groom == g_kind_groom[k];
            check(worn, "%s: its strands are up", K.id.c_str());
            cam("front", kPi * (K.quadruped() ? 0.8f : 1.0f), (K.quadruped() ? 1.2f : 1.0f) * s, true);
            cam("side", K.quadruped() ? kPi * 0.5f : -kPi * 0.6f, 1.0f * s, true);
            cam("body", kPi * 0.85f, 3.0f * s, true);
            g_creatures.kill(id);
            publish_creatures(1.0f / 60.0f, at);
            for (int j = 0; j < 3; ++j) g_feet[j] = keep[j];
        }
    }

    if (cost) {
        std::fprintf(f, "\nCOST at %d x %d\n", int(g_res_w), int(g_res_h));
        reset();
        settle(1.0f);
        const struct { const char* n; float dist, up, pitch; } at[] = {{"close up", 0.75f, 1.6f, 0.0f}, {"in play", 4.5f, 1.55f, -0.2f}, {"far", 14.0f, 1.3f, -0.1f}, {"sunk", 2.5f, 1.6f, 0.0f}};
        for (const auto& q : at) {
            if (std::string(q.n) == "sunk") { g_feet[1] = to_sea() - 2.6f; }
            rig.yaw = 0.35f; rig.dist = q.dist; rig.up = q.up; rig.pitch = q.pitch;
            for (int on = 1; on >= 0; --on) {
                H.settings().on = on != 0;
                rig.run(0.4f);
                // The live profile's own windows: the frame's true time with no
                // barriers between passes, then pass by pass.
                g_renderer.set_live_profile(true);
                const double t0 = wall_s();
                while (wall_s() - t0 < 2.2) {
                    const double a = wall_s();
                    rig.frame(1.0f / 60.0f);
                    g_renderer.live_profile_tick(wall_s() - a);
                }
                const engine::Renderer::LiveGpu& lg = g_renderer.live_gpu();
                std::fprintf(f, "%-9s hair %s: GPU frame %.3f ms\n", q.n, on ? "on " : "off", lg.frame_ms);
                if (on)
                    for (const auto& pass : lg.passes)
                        if (pass.first.find("hair") != std::string::npos) std::fprintf(f, "    %-20s %.3f\n", pass.first.c_str(), pass.second.first);
                g_renderer.set_live_profile(false);
            }
        }
        H.settings().on = true;
    }
    std::fprintf(f, fails ? "\nFAILED: %d\n" : "\nALL PASSED: %d failed\n", fails);
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return fails;
}

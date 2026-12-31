// --nav-report (ADR-007, phase 3): the navmesh round the spawn. Tiles built
// and their cost, how much walkable land the mesh covers, trunks kept out, a
// path across the meadow, a swim, a log laid across that path, a dig under
// the mesh; build/nav_report.txt and a top-down map, build/nav_report.bmp.
int run_nav_report(const engine::TestRun& args) {
    const char* cmdline = args.cmdline;
    std::remove("build/nav_report.txt");
    FILE* f = std::fopen("build/nav_report.txt", "w");
    if (!f) return 1;
    // --nav-from x z: run the whole report somewhere other than the spawn,
    // as --walk-from walks there. The mode reads g_spawn in a dozen places
    // and all of them mean "where this report is centred", so aiming the
    // global is the change rather than threading a point through each.
    {
        const std::string ncl = cmdline ? cmdline : "";
        const size_t nf = ncl.find("--nav-from");
        float ax = 0.0f, az = 0.0f;
        if (nf != std::string::npos && std::sscanf(ncl.c_str() + nf + 10, "%f %f", &ax, &az) == 2) {
            g_spawn.x = ax; g_spawn.z = az;
            g_spawn.ground = g_world.ground().height(ax, az);
        }
    }
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[400];
    check(g_nav_ok, "the navmesh started");
    if (!g_nav_ok) { std::fclose(f); return fails; }
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.table().sea_level;
    const float kR = 224.0f;   // the report reaches further than play (192 m) for the swim
    using engine::nav::kFlagWalk;
    using engine::nav::kFlagWade;
    using engine::nav::kFlagSwim;
    const unsigned short kGround = kFlagWalk | kFlagWade, kAll = kFlagWalk | kFlagWade | kFlagSwim;

    // Stand at the spawn; stream the world, physics, trees and rocks, and the tiles.
    g_walk = true;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    auto settle = [&](int min_frames, int max_frames) {
        LARGE_INTEGER fq, a, b;
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&a);
        int i = 0;
        for (; i < max_frames; ++i) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, float(i) / 60.0f, v);
            g_renderer.render(v);
            g_nav.update(g_spawn.x, g_spawn.z, kR);
            if (i >= min_frames && g_nav.settled()) break;
        }
        QueryPerformanceCounter(&b);
        return std::make_pair(i, double(b.QuadPart - a.QuadPart) * 1000.0 / double(fq.QuadPart));
    };
    const auto first = settle(60, 20000);
    const engine::nav::NavWorld::Stats st0 = g_nav.stats();
    std::fprintf(f, "\nA. tiles within %.0f m of the spawn (%.0f, %.1f, %.0f)\n", kR, g_spawn.x, g_spawn.ground, g_spawn.z);
    std::snprintf(buf, sizeof buf, "      %zu tiles with polys, %zu empty, %lld polys; built %zu, failed %zu; "
                  "%.0f ms a tile (max %.0f), %.0f thousand field samples a tile; settled in %d frames, %.1f s",
                  st0.tiles, st0.empty, st0.polys, st0.built, st0.failed, st0.built ? st0.ms_total / double(st0.built) : 0.0,
                  st0.ms_max, st0.built ? double(st0.samples) / double(st0.built) / 1000.0 : 0.0, first.first,
                  first.second / 1000.0);
    std::fprintf(f, "%s\n", buf);
    check(g_nav.settled() && st0.failed == 0 && st0.tiles > 0, "every tile built " + st0.last_error);

    // B. Coverage: dry, gentle land within 100 m.
    std::fprintf(f, "\nB. coverage\n");
    uint64_t hs = 0x9E3779B97F4A7C15ull;
    auto rnd = [&]() { hs ^= hs << 13; hs ^= hs >> 7; hs ^= hs << 17; return float(hs >> 40) / float(1u << 24); };
    int land = 0, on = 0, near_trunk = 0;
    std::vector<std::array<float, 3> > onmesh;
    const auto& trees = g_world.tree_field().standing();
    for (int i = 0; i < 4000 && land < 2000; ++i) {
        const float a = rnd() * 6.2831853f, r = 100.0f * std::sqrt(rnd());
        const float x = g_spawn.x + std::sin(a) * r, z = g_spawn.z + std::cos(a) * r;
        const float y = wg.height(x, z);
        if (y < sea + 0.3f) continue;
        const float gx = (wg.height(x + 1.0f, z) - wg.height(x - 1.0f, z)) * 0.5f;
        const float gz = (wg.height(x, z + 1.0f) - wg.height(x, z - 1.0f)) * 0.5f;
        if (gx * gx + gz * gz > 0.5f) continue;   // under ~35 degrees
        bool trunk = false;
        for (const worldgen::TreeInstance& t : trees)
            if ((t.x - x) * (t.x - x) + (t.z - z) * (t.z - z) < 2.25f) { trunk = true; break; }
        if (trunk) { ++near_trunk; continue; }
        ++land;
        const float p[3] = {x, y, z}, ext[3] = {0.75f, 1.5f, 0.75f};
        float q[3];
        if (g_nav.nearest(p, ext, kGround, q) && std::fabs(q[0] - x) < 0.75f && std::fabs(q[2] - z) < 0.75f) {
            ++on;
            onmesh.push_back({q[0], q[1], q[2]});
        }
    }
    std::snprintf(buf, sizeof buf, "%d of %d points on dry ground under 35 degrees (and 1.5 m from a trunk) are on the mesh: %.1f%%",
                  on, land, land ? 100.0 * on / land : 0.0);
    check(land > 0 && on * 100 >= land * 75, buf);

    // C. Trunks: no tree's axis is on the mesh.
    std::fprintf(f, "\nC. trunks\n");
    int tested = 0, through = 0;
    float worst = 1e30f;   // the least clearance past the trunk, over every tree
    for (const worldgen::TreeInstance& t : trees) {
        const float dx = t.x - g_spawn.x, dz = t.z - g_spawn.z;
        if (dx * dx + dz * dz > 100.0f * 100.0f) continue;
        const engine::TreeLook& lk = g_renderer.trees().look(t.species);
        const float tr = g_renderer.trees().model(t.species, t.variant).trunk_radius * t.height / lk.nominal_height;
        const float p[3] = {t.x, t.y, t.z}, ext[3] = {tr + 0.5f, 1.5f, tr + 0.5f};
        float q[3];
        ++tested;
        if (g_nav.nearest(p, ext, kAll, q)) {
            const float d = std::sqrt((q[0] - t.x) * (q[0] - t.x) + (q[2] - t.z) * (q[2] - t.z));
            worst = (std::min)(worst, d - tr);
            if (d < tr + 0.2f) {
                if (through < 12) {
                    unsigned char ar = 0;
                    float q2[3];
                    g_nav.nearest(p, ext, kAll, q2, &ar);
                    int gathered = 0;
                    engine::nav::TileInput ti;
                    ti.tx = int(std::floor(t.x / 64.0f)); ti.tz = int(std::floor(t.z / 64.0f)); ti.size = 64.0f;
                    g_sim.gather(ti);
                    for (const auto& o : ti.obstacles) if (!o.capsule && o.a[0] == t.x && o.a[2] == t.z) gathered = 1;
                    std::fprintf(f, "      tree %u species %u at (%.2f, %.2f, %.2f) r %.2f: mesh at (%.2f, %.2f, %.2f) %.2f m off, area %d, gathered %d, ground %.2f\n",
                                 t.id, unsigned(t.species), t.x, t.y, t.z, tr, q[0], q[1], q[2], d, int(ar), gathered,
                                 g_world.ground_below(t.x, t.z, t.y + 10.0f));
                }
                ++through;
            }
        }
    }
    std::snprintf(buf, sizeof buf, "the mesh keeps 0.2 m clear of every trunk: %d of %d trees within 100 m nearer; "
                  "least clearance %.2f m past the bark (the agent is 0.4 m)", through, tested, worst);
    check(tested > 0 && through == 0, buf);

    // D. Paths across the meadow, 80 m in eight directions.
    std::fprintf(f, "\nD. paths, 80 m from the spawn\n");
    const float start[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
    std::vector<float> best_path;
    float best_end[3] = {0, 0, 0};
    int complete_n = 0, sane = 0;
    for (int k = 0; k < 8; ++k) {
        const float a = float(k) * 0.78539816f;
        const float b[3] = {g_spawn.x + std::sin(a) * 80.0f, 0.0f, g_spawn.z + std::cos(a) * 80.0f};
        float bb[3] = {b[0], wg.height(b[0], b[2]), b[2]};
        std::vector<float> pts;
        float len = 0.0f;
        bool complete = false;
        const bool ok = g_nav.path(start, bb, kGround, pts, &len, &complete);
        std::fprintf(f, "      %3.0f deg: %s, %zu corners, %.1f m (%.2f x straight)\n", a * 57.29578f,
                     !ok ? "no path" : (complete ? "complete" : "partial"), pts.size() / 3, len, len / 80.0f);
        if (ok && complete) {
            ++complete_n;
            if (len < 80.0f * 2.0f) ++sane;
            if (best_path.empty()) { best_path = pts; std::memcpy(best_end, bb, sizeof best_end); }
        }
    }
    check(complete_n > 0 && sane == complete_n,
          std::to_string(complete_n) + " of 8 reach their target, each under twice the straight line");

    // E. A swim: the nearest deep water, from the spawn's land.
    std::fprintf(f, "\nE. a swim\n");
    float water[3] = {0, 0, 0};
    bool found = false;
    for (float r = 8.0f; r < 190.0f && !found; r += 4.0f)
        for (int k = 0; k < 32 && !found; ++k) {
            const float a = float(k) * 0.19634954f;
            const float x = g_spawn.x + std::sin(a) * r, z = g_spawn.z + std::cos(a) * r;
            if (wg.height(x, z) < sea - 2.5f) {
                // 12 m on into the deep, if it stays deep.
                const float x2 = x + std::sin(a) * 12.0f, z2 = z + std::cos(a) * 12.0f;
                const bool deeper = wg.height(x2, z2) < sea - 2.5f;
                water[0] = deeper ? x2 : x; water[1] = sea; water[2] = deeper ? z2 : z;
                found = true;
            }
        }
    std::vector<float> swim_path;
    if (!found) {
        std::fprintf(f, "      no deep water within 190 m of the spawn: not tested\n");
    } else {
        float len = 0.0f, len2 = 0.0f;
        bool c_all = false, c_ground = false;
        std::vector<float> p2;
        const bool ok = g_nav.path(start, water, kAll, swim_path, &len, &c_all);
        g_nav.path(start, water, kGround, p2, &len2, &c_ground);
        unsigned char area = 0;
        float q[3];
        const float ext[3] = {1.0f, 2.0f, 1.0f};
        g_nav.nearest(water, ext, kAll, q, &area);
        std::snprintf(buf, sizeof buf, "to (%.0f, %.0f), %.0f m of water under it: amphibious %s (%.0f m), on foot %s; the water's area %d (swim %d)",
                      water[0], water[2], sea - wg.height(water[0], water[2]), ok && c_all ? "complete" : "NOT complete",
                      len, c_ground ? "complete" : "stops short", int(area), int(engine::nav::kAreaSwim));
        check(ok && c_all && !c_ground && area == engine::nav::kAreaSwim, buf);
    }

    // F. A log laid across the first complete path: rebuilt, the path goes round.
    std::fprintf(f, "\nF. a log across the path\n");
    std::vector<float> log_path;
    engine::nav::Obstacle log;
    if (best_path.size() >= 6) {
        // Half way along the path's first long leg.
        size_t leg = 0;
        float leg_len = 0.0f;
        for (size_t i = 0; i + 1 < best_path.size() / 3; ++i) {
            const float* p = &best_path[i * 3];
            const float* q = &best_path[i * 3 + 3];
            const float l = std::sqrt((q[0] - p[0]) * (q[0] - p[0]) + (q[2] - p[2]) * (q[2] - p[2]));
            if (l > leg_len) { leg_len = l; leg = i; }
        }
        const float* p = &best_path[leg * 3];
        const float* q = &best_path[leg * 3 + 3];
        const float mx = 0.5f * (p[0] + q[0]), mz = 0.5f * (p[2] + q[2]);
        const float dx = (q[0] - p[0]) / leg_len, dz = (q[2] - p[2]) / leg_len;
        const float gy = wg.height(mx, mz);
        log.capsule = true;
        log.r = 0.35f;
        // Lying level on the highest ground under it, as a log comes to rest.
        log.a[0] = mx - dz * 5.0f; log.a[2] = mz + dx * 5.0f;
        log.b[0] = mx + dz * 5.0f; log.b[2] = mz - dx * 5.0f;
        float top = -1e30f;
        for (int k = 0; k <= 40; ++k) {
            const float u = float(k) / 40.0f;
            top = (std::max)(top, g_world.ground_below(log.a[0] + (log.b[0] - log.a[0]) * u,
                                                          log.a[2] + (log.b[2] - log.a[2]) * u, gy + 20.0f));
        }
        log.a[1] = log.b[1] = top + log.r;
        (void)gy;
        float before = 0.0f;
        for (size_t i = 0; i + 1 < best_path.size() / 3; ++i)
            before = (std::max)(before, -seg_dist(&best_path[i * 3], &best_path[i * 3 + 3], log.a, log.b));
        g_nav_extra.assign(1, log);
        float lo[3], hi[3];
        for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(log.a[k], log.b[k]) - 1.0f; hi[k] = (std::max)(log.a[k], log.b[k]) + 1.0f; }
        g_nav.invalidate_box(lo, hi);
        const size_t built0 = g_nav.stats().built;
        const double ms0 = g_nav.stats().ms_total;
        const auto re = settle(1, 20000);
        const size_t rebuilt = g_nav.stats().built - built0;
        float len = 0.0f;
        bool complete = false;
        g_nav.path(start, best_end, kGround, log_path, &len, &complete);
        float clear = 1e30f;
        for (size_t i = 0; i + 1 < log_path.size() / 3; ++i)
            clear = (std::min)(clear, seg_dist(&log_path[i * 3], &log_path[i * 3 + 3], log.a, log.b));
        std::snprintf(buf, sizeof buf, "a 10 m log (r 0.35) across it at (%.0f, %.0f): %zu tiles rebuilt in %.0f ms (%.0f ms a tile), "
                      "the path %s, %.1f m, its nearest pass %.2f m from the log's axis",
                      mx, mz, rebuilt, re.second, rebuilt ? (g_nav.stats().ms_total - ms0) / double(rebuilt) : 0.0,
                      complete ? "complete" : "NOT complete", len, clear);
        check(rebuilt > 0 && complete && clear >= log.r + 0.3f, buf);
    } else {
        check(false, "no path to lay a log across");
    }

    // G. A dig under the mesh: the tile sees the hole.
    std::fprintf(f, "\nG. a dig\n");
    if (!onmesh.empty()) {
        // An on-mesh point 25-60 m from the spawn, away from the log.
        float pt[3] = {onmesh[0][0], onmesh[0][1], onmesh[0][2]};
        for (const auto& o : onmesh) {
            const float dx = o[0] - g_spawn.x, dz = o[2] - g_spawn.z, d = std::sqrt(dx * dx + dz * dz);
            if (d > 25.0f && d < 60.0f && plan_dist(o.data(), log.a, log.b) > 12.0f) { pt[0] = o[0]; pt[1] = o[1]; pt[2] = o[2]; break; }
        }
        g_world.dig(pt[0], pt[1] - 1.0f, pt[2], 3.0f, -4.0f, 1);
        nav_invalidate_around(pt, 5.0f);
        const auto re = settle(1, 20000);
        const float ext[3] = {0.3f, 8.0f, 0.3f};
        float q[3];
        const bool still = g_nav.nearest(pt, ext, kAll, q) && std::fabs(q[0] - pt[0]) < 0.3f && std::fabs(q[2] - pt[2]) < 0.3f;
        std::snprintf(buf, sizeof buf, "a 3 m sphere dug 1 m under (%.1f, %.1f, %.1f): rebuilt in %.0f ms; the mesh there %s",
                      pt[0], pt[1], pt[2], re.second,
                      still ? (std::string("drops to ") + std::to_string(q[1] - pt[1]).substr(0, 5) + " m").c_str() : "is gone (unwalkable)");
        check(!still || q[1] < pt[1] - 2.0f, buf);
    }

    // H. WHAT THE PLAYER HAS BUILT (ADR-009 decision 8, phase 3).
    // A hut on open ground: the mesh must go ROUND its walls and IN at its
    // doorway. Before this a creature walked through a wall, because the
    // tile's obstacle list held trunks, rocks, stumps and logs and nothing
    // a player had made.
    //
    // The pieces are rasterised as HULL TRIANGLES, not stamped as
    // obstacles: a wall is not a cylinder, and a box stamped as a solid
    // prism fills the air under a roof. Rasterising also means NO
    // INFLATION, which is what makes the doorway passable at all -- the
    // obstacles above are widened by a whole 0.5 m cell because a thin
    // trunk can fall between two cell centres, and a 2 m doorway widened
    // half a metre either side and then eroded by the agent's own 0.5 m
    // has nothing left of it.
    std::fprintf(f, "\nH. a hut\n");
    {
        // Flattest open ground 12-30 m from the spawn that is on the mesh
        // and clear of the log and the dig.
        float site[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
        float flattest = 1e30f;
        for (const auto& o : onmesh) {
            const float dx = o[0] - g_spawn.x, dz = o[2] - g_spawn.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d < 12.0f || d > 30.0f) continue;
            if (plan_dist(o.data(), log.a, log.b) < 14.0f) continue;
            float lo = 1e30f, hi = -1e30f;
            for (int k = 0; k < 9; ++k) {
                const float ox = float(k % 3 - 1) * 3.0f, oz = float(k / 3 - 1) * 3.0f;
                const float y = wg.height(o[0] + ox, o[2] + oz);
                lo = (std::min)(lo, y);
                hi = (std::max)(hi, y);
            }
            if (hi - lo < flattest) { flattest = hi - lo; site[0] = o[0]; site[1] = o[1]; site[2] = o[2]; }
        }
        const float hy = wg.height(site[0], site[2]);
        const int t_floor = g_pieces.find("wood_floor_2x2");
        const int t_wall = g_pieces.find("wood_wall_2x2");
        const int t_roof = g_pieces.find("wood_roof_2x2");
        auto yaw_q = [](float deg, float q[4]) {
            const float r = deg * 3.14159265f / 180.0f;
            q[0] = 0.0f; q[1] = std::sin(r * 0.5f); q[2] = 0.0f; q[3] = std::cos(r * 0.5f);
        };
        if (t_floor < 0 || t_wall < 0 || t_roof < 0) {
            check(false, "the hut's piece types exist");
        } else {
            const float top = hy + 0.12f;
            // TWO COURSES OF WALL and the roof above them, which is the
            // hut someone can stand up in -- and which one course is NOT:
            // the lower-course variant is measured at the end of this
            // section, and its inside carries no mesh at all.
            std::vector<uint32_t> hut, course2;
            uint32_t door[2] = {0, 0};
            auto wall_ring = [&](float base, int course) {
                for (int side = 0; side < 4; ++side)
                    for (int half = 0; half < 2; ++half) {
                        const float al = half ? 1.0f : -1.0f;
                        float p[3], q[4];
                        if (side == 0) { p[0] = site[0] + al; p[2] = site[2] - 2.0f; yaw_q(0.0f, q); }
                        else if (side == 1) { p[0] = site[0] + al; p[2] = site[2] + 2.0f; yaw_q(0.0f, q); }
                        else if (side == 2) { p[0] = site[0] - 2.0f; p[2] = site[2] + al; yaw_q(90.0f, q); }
                        else { p[0] = site[0] + 2.0f; p[2] = site[2] + al; yaw_q(90.0f, q); }
                        p[1] = base;
                        const uint32_t id = g_structures.place(t_wall, p, q, 0.0);
                        // The north wall's left half is the DOORWAY, in
                        // both courses: held back so it can be taken away.
                        if (side == 0 && half == 0) door[course] = id;
                        else if (course) course2.push_back(id);
                        else hut.push_back(id);
                    }
            };
            float q0[4];
            yaw_q(0.0f, q0);
            for (int i = 0; i < 4; ++i) {
                const float px = site[0] + ((i & 1) ? 1.0f : -1.0f), pz = site[2] + ((i & 2) ? 1.0f : -1.0f);
                const float p[3] = {px, wg.height(px, pz), pz};
                hut.push_back(g_structures.place(t_floor, p, q0, 0.0));
            }
            wall_ring(top, 0);
            wall_ring(top + 2.0f, 1);
            for (int r = 0; r < 2; ++r) {
                float p[3], q[4];
                yaw_q(r ? 180.0f : 0.0f, q);
                p[0] = site[0];
                p[1] = top + 4.0f;
                p[2] = site[2] + (r ? 1.0f : -1.0f);
                course2.push_back(g_structures.place(t_roof, p, q, 0.0));
            }

            const float inside[3] = {site[0], hy + 0.3f, site[2]};
            const float outside[3] = {site[0], hy, site[2] - 7.0f};
            const float ext[3] = {0.45f, 2.0f, 0.45f};
            // On the mesh AT this point, not merely the nearest poly:
            // Detour returns the closest point of any poly overlapping the
            // search box, which for an enclosed room is one outside it.
            auto on_mesh_at = [&](const float p[3], float out[3]) {
                if (!g_nav.nearest(p, ext, kGround, out)) return false;
                return std::fabs(out[0] - p[0]) < 0.6f && std::fabs(out[2] - p[2]) < 0.6f;
            };

            // Walled up to start with, so "no way in" is measured first.
            const size_t built0 = g_nav.stats().built;
            build_world_changed();
            const auto re = settle(1, 20000);
            const size_t rebuilt = g_nav.stats().built - built0;
            {
                std::vector<float> pts;
                float len = 0.0f;
                bool complete = false;
                const bool reaches = g_nav.path(outside, inside, kGround, pts, &len, &complete) && complete;
                float q[3];
                const bool floor_on_mesh = on_mesh_at(inside, q);
                std::snprintf(buf, sizeof buf,
                              "sealed, 4 m across, two courses of wall and a roof, at (%.0f, %.0f): %zu "
                              "tiles rebuilt in %.0f ms; a path in from 7 m out is %s, and its floor is %s",
                              site[0], site[2], rebuilt, re.second,
                              reaches ? "COMPLETE" : "not complete",
                              floor_on_mesh ? "on the mesh (an island)" : "off the mesh");
                check(rebuilt > 0 && !reaches, buf);
            }

            // The doorway, both courses: a 2 m x 4 m opening.
            {
                const size_t b1 = g_nav.stats().built;
                for (int c = 0; c < 2; ++c)
                    if (door[c]) g_structures.remove(door[c]);
                build_world_changed();
                const auto re2 = settle(1, 20000);
                std::vector<float> dpts;
                float dlen = 0.0f;
                bool dcomplete = false;
                const bool ok = g_nav.path(outside, inside, kGround, dpts, &dlen, &dcomplete);
                const float straight = 7.0f;
                float q[3];
                const bool floor_on_mesh = on_mesh_at(inside, q);
                const float* endp = dpts.empty() ? outside : &dpts[dpts.size() - 3];
                const float miss = std::sqrt((endp[0] - inside[0]) * (endp[0] - inside[0]) +
                                             (endp[2] - inside[2]) * (endp[2] - inside[2]));
                std::snprintf(buf, sizeof buf,
                              "the doorway opened (%zu tiles, %.0f ms): the floor is %s and the path in is "
                              "%s, %.1f m against %.1f m straight, ending %.2f m from the middle",
                              g_nav.stats().built - b1, re2.second,
                              floor_on_mesh ? "on the mesh" : "OFF the mesh",
                              ok && dcomplete ? "complete" : "NOT complete", dlen, straight, miss);
                check(ok && dcomplete && floor_on_mesh && dlen > straight && miss < 0.6f, buf);

                // ... and it goes THROUGH the doorway and not through a
                // wall: no sampled point of it stands on the ring of walls
                // anywhere but the doorway's own half of the north side.
                int through_wall = 0;
                for (size_t i = 0; i + 5 < dpts.size(); i += 3) {
                    const float* a = &dpts[i];
                    const float* b = &dpts[i + 3];
                    for (int k = 0; k <= 40; ++k) {
                        const float u = float(k) / 40.0f;
                        const float px = a[0] + (b[0] - a[0]) * u, pz = a[2] + (b[2] - a[2]) * u;
                        const float ex = std::fabs(px - site[0]), ez = std::fabs(pz - site[2]);
                        const bool on_ring = (ex > 1.7f && ex < 2.3f && ez < 2.3f) ||
                                             (ez > 1.7f && ez < 2.3f && ex < 2.3f);
                        const bool in_door = pz < site[2] - 1.5f && px < site[0];
                        if (on_ring && !in_door) ++through_wall;
                    }
                }
                std::snprintf(buf, sizeof buf,
                              "and it crosses the ring of walls only at the doorway (%d sampled points of "
                              "it stand on a wall elsewhere)",
                              through_wall);
                check(through_wall == 0, buf);
            }

            // ONE COURSE AND A ROOF: the --build-test hut, and a hut a
            // creature cannot get into however wide its door. Reported,
            // not asserted -- it is a fact about Recast's quantisation
            // and the eaves, not about this wiring (docs/gaps.md).
            {
                const size_t b2 = g_nav.stats().built;
                for (uint32_t id : course2)
                    if (id) g_structures.remove(id);
                course2.clear();
                for (int r = 0; r < 2; ++r) {
                    float p[3], q[4];
                    yaw_q(r ? 180.0f : 0.0f, q);
                    p[0] = site[0];
                    p[1] = top + 2.0f;
                    p[2] = site[2] + (r ? 1.0f : -1.0f);
                    course2.push_back(g_structures.place(t_roof, p, q, 0.0));
                }
                build_world_changed();
                settle(1, 20000);
                std::vector<float> pts;
                float len = 0.0f;
                bool complete = false;
                const bool ok = g_nav.path(outside, inside, kGround, pts, &len, &complete);
                float q[3];
                std::fprintf(f, "      one course and the roof on top of it (the --build-test hut), "
                                "doorway still open, %zu tiles: the floor is %s and the path in is %s\n",
                             g_nav.stats().built - b2, on_mesh_at(inside, q) ? "on the mesh" : "OFF the mesh",
                             ok && complete ? "complete" : "NOT complete");
            }

            for (uint32_t id : course2)
                if (id) g_structures.remove(id);
            for (uint32_t id : hut)
                if (id) g_structures.remove(id);
            build_world_changed();
            settle(1, 20000);

            // --- a STAIR, and whether anything but the player can use one --
            // The other half of "a slope for the GI, or for the navmesh
            // too": a stair's hull is its STEPS, so what Recast gets is a
            // flight of flat treads with risers between them.
            //
            // AND THE SHALLOW ONE IS THE ONLY ONE THAT FITS, which is a
            // fact about the navmesh and not about the stair. Recast's
            // `rcFilterLedgeSpans` calls a span a ledge when the heights
            // of its walkable NEIGHBOURS span more than one climb, and on
            // a ramp or a flight the two neighbours along the slope sit
            // one cell up and one cell down -- so the rule is 2 x (the
            // rise over a 0.5 m cell) <= the 0.5 m climb, which is a slope
            // of atan(0.5) = 26.57 degrees. The 2 x 2 x 1 stair is 26.57
            // degrees exactly and passes; a 2 m climb over a 2 m run is 45
            // and cannot, at any slope angle -- `rcMarkWalkableTriangles`
            // would refuse its plate as well (it is called at 45 here and
            // tests `norm.y > cos(45)` strictly), and raising either limit
            // reaches every 45 degree ROOF too. The player still walks up
            // it: Jolt's character is built for steps and has no such
            // rule. A creature would need an off-mesh connection, which is
            // what Detour has them for and what nothing here reads yet.
            std::fprintf(f, "\nH2. a stair\n");
            for (int q = 0; q < 2; ++q) {
                const char* sid_name = q ? "wood_stair_2x2x2" : "wood_stair_2x2x1";
                const int t_stair = g_pieces.find(sid_name);
                if (t_stair < 0) { check(false, "the stair's piece type exists"); continue; }
                const engine::build::PieceDef& sd = g_pieces[t_stair];
                const float climb = sd.rise > 0.0f ? sd.rise : sd.h;
                const float sy = wg.height(site[0], site[2]);
                const float sp[3] = {site[0], sy, site[2]};
                float qr[4];
                yaw_q(0.0f, qr);
                const size_t b3 = g_nav.stats().built;
                const uint32_t stid = g_structures.place(t_stair, sp, qr, 0.0);
                build_world_changed();
                const auto rs = settle(1, 20000);
                // The middle of the TOP tread, and open ground short of
                // the foot. `nearest` has to find the mesh AT the top, not
                // the nearest poly to it -- which for a stair is the
                // ground underneath.
                const float head[3] = {site[0], sy + climb, site[2] + 0.5f * sd.h - 0.2f};
                const float foot[3] = {site[0], sy, site[2] - 0.5f * sd.h - 3.0f};
                float onstair[3];
                const bool top_on_mesh = g_nav.nearest(head, ext, kGround, onstair) &&
                                         std::fabs(onstair[0] - head[0]) < 0.8f &&
                                         std::fabs(onstair[2] - head[2]) < 0.8f &&
                                         onstair[1] > sy + climb - 0.6f;
                std::vector<float> pts;
                float len = 0.0f;
                bool complete = false;
                const bool up = top_on_mesh &&
                                g_nav.path(foot, onstair, kGround, pts, &len, &complete) && complete;
                std::snprintf(buf, sizeof buf,
                              "%s (%.0f m of climb over %.0f, %d steps): %zu tiles rebuilt in "
                              "%.0f ms; its top tread is %s (%.2f m up against %.2f asked), and a "
                              "path to it from 3 m short of the foot is %s, %.1f m long",
                              sid_name, double(climb), double(sd.h), sd.steps,
                              g_nav.stats().built - b3, rs.second,
                              top_on_mesh ? "ON THE MESH" : "off the mesh",
                              double(onstair[1] - sy), double(climb),
                              up ? "COMPLETE" : "NOT complete", double(len));
                // Only the shallow one is asserted, for the reason above;
                // the steep one is REPORTED, because the day the agent's
                // climb or the cell size changes this is where it shows.
                if (q == 0) check(up, buf);
                else std::fprintf(f, "  (not asserted) %s\n", buf);
                if (stid) g_structures.remove(stid);
                build_world_changed();
                settle(1, 20000);
            }
        }
    }

    // I. The map: 256 m round the spawn at 0.5 m a pixel.
    {
        const int N = 512;
        const float m_px = 0.5f, x0 = g_spawn.x - 128.0f, z0 = g_spawn.z - 128.0f;
        std::vector<uint8_t> img(size_t(N) * N * 3);
        // Hillshade, sea blue.
        for (int py = 0; py < N; ++py)
            for (int px = 0; px < N; ++px) {
                const float x = x0 + (float(px) + 0.5f) * m_px, z = z0 + (float(py) + 0.5f) * m_px;
                const float h = wg.height(x, z);
                const float hx = wg.height(x + 1.0f, z) - h, hz = wg.height(x, z + 1.0f) - h;
                float l = 0.55f + 0.35f * (-hx * 0.7f - hz * 0.7f);
                l = l < 0.1f ? 0.1f : (l > 1.0f ? 1.0f : l);
                uint8_t* c = &img[(size_t(py) * N + px) * 3];
                if (h < sea) { c[0] = uint8_t(30 * l); c[1] = uint8_t(60 * l); c[2] = uint8_t(120 * l); }
                else { c[0] = c[1] = c[2] = uint8_t(120 * l); }
            }
        // The mesh's detail triangles, by area.
        const dtNavMesh* nm = g_nav.mesh();
        auto plot_tri = [&](const float* a, const float* b, const float* c, const uint8_t col[3]) {
            const float ax = (a[0] - x0) / m_px, az = (a[2] - z0) / m_px, bx = (b[0] - x0) / m_px, bz = (b[2] - z0) / m_px;
            const float cx = (c[0] - x0) / m_px, cz = (c[2] - z0) / m_px;
            const int minx = (std::max)(0, int(std::floor((std::min)({ax, bx, cx}))));
            const int maxx = (std::min)(N - 1, int(std::ceil((std::max)({ax, bx, cx}))));
            const int minz = (std::max)(0, int(std::floor((std::min)({az, bz, cz}))));
            const int maxz = (std::min)(N - 1, int(std::ceil((std::max)({az, bz, cz}))));
            const float den = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz);
            if (std::fabs(den) < 1e-9f) return;
            for (int py = minz; py <= maxz; ++py)
                for (int px = minx; px <= maxx; ++px) {
                    const float X = float(px) + 0.5f, Z = float(py) + 0.5f;
                    const float w0 = ((bz - cz) * (X - cx) + (cx - bx) * (Z - cz)) / den;
                    const float w1 = ((cz - az) * (X - cx) + (ax - cx) * (Z - cz)) / den;
                    if (w0 < 0.0f || w1 < 0.0f || w0 + w1 > 1.0f) continue;
                    uint8_t* d = &img[(size_t(py) * N + px) * 3];
                    for (int k = 0; k < 3; ++k) d[k] = uint8_t((int(d[k]) + 2 * int(col[k])) / 3);
                }
        };
        for (int i = 0; i < nm->getMaxTiles(); ++i) {
            const dtMeshTile* t = nm->getTile(i);
            if (!t || !t->header) continue;
            for (int ip = 0; ip < t->header->polyCount; ++ip) {
                const dtPoly* poly = &t->polys[ip];
                if (poly->getType() != DT_POLYTYPE_GROUND) continue;
                const dtPolyDetail* pd = &t->detailMeshes[ip];
                const unsigned char ar = poly->getArea();
                const uint8_t col[3] = {uint8_t(ar == engine::nav::kAreaSwim ? 60 : (ar == engine::nav::kAreaWade ? 60 : 90)),
                                        uint8_t(ar == engine::nav::kAreaSwim ? 140 : (ar == engine::nav::kAreaWade ? 220 : 210)),
                                        uint8_t(ar == engine::nav::kAreaSwim ? 255 : (ar == engine::nav::kAreaWade ? 220 : 80))};
                for (int j = 0; j < pd->triCount; ++j) {
                    const unsigned char* tr = &t->detailTris[(pd->triBase + unsigned(j)) * 4];
                    const float* v[3];
                    for (int k = 0; k < 3; ++k)
                        v[k] = tr[k] < poly->vertCount ? &t->verts[poly->verts[tr[k]] * 3]
                                                       : &t->detailVerts[(pd->vertBase + tr[k] - poly->vertCount) * 3];
                    plot_tri(v[0], v[1], v[2], col);
                }
            }
        }
        auto dot = [&](float x, float z, int r, uint8_t R, uint8_t G, uint8_t B) {
            const int cx = int((x - x0) / m_px), cz = int((z - z0) / m_px);
            for (int dz = -r; dz <= r; ++dz)
                for (int dx = -r; dx <= r; ++dx) {
                    const int px = cx + dx, py = cz + dz;
                    if (px < 0 || py < 0 || px >= N || py >= N || dx * dx + dz * dz > r * r) continue;
                    uint8_t* d = &img[(size_t(py) * N + px) * 3];
                    d[0] = R; d[1] = G; d[2] = B;
                }
        };
        auto line = [&](const std::vector<float>& pts, uint8_t R, uint8_t G, uint8_t B) {
            for (size_t i = 0; i + 1 < pts.size() / 3; ++i)
                for (int k = 0; k <= 200; ++k) {
                    const float u = float(k) / 200.0f;
                    dot(pts[i * 3] + (pts[i * 3 + 3] - pts[i * 3]) * u, pts[i * 3 + 2] + (pts[i * 3 + 5] - pts[i * 3 + 2]) * u, 1, R, G, B);
                }
        };
        for (const worldgen::TreeInstance& t : trees) dot(t.x, t.z, 1, 200, 40, 30);
        line(best_path, 255, 230, 40);
        line(swim_path, 255, 255, 255);
        line(log_path, 255, 140, 0);
        if (log.capsule) {
            std::vector<float> lg = {log.a[0], log.a[1], log.a[2], log.b[0], log.b[1], log.b[2]};
            line(lg, 230, 40, 230);
        }
        dot(g_spawn.x, g_spawn.z, 3, 255, 0, 0);
        write_bmp24("build/nav_report.bmp", N, N, img);
        std::fprintf(f, "\nbuild/nav_report.bmp: 256 m round the spawn (red), +x right, +z down, 0.5 m a pixel. Green walkable, "
                        "cyan wading, blue swimming, dark red trunks, yellow the first path, orange the same round the log "
                        "(magenta), white the swim.\n");
    }
    g_nav_extra.clear();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

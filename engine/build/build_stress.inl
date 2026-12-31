// --build-stress [n] (default 4000): A BIG BUILD, for what the surface
// cache costs on one. Every number this layer has is measured on a
// 24-piece hut or a 204-piece hall, and players build towers and
// sprawl -- so this stands up rooms by the hundred, drains the queue,
// and times a FULL RETRACE against an idle frame. What scales is one
// batch (the settle is bounded by the texel budget, not by the work)
// and, since the BVH, its rebuild.
int run_build_stress(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const int stress_n = args.stress_n;
    const engine::SeedGround& wg = g_world.ground();
    g_renderer.set_vsync(true);
    g_walk = false;
    auto frame = [&](float tt) -> bool {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) return false;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, tt, v);
        g_renderer.render(v);
        return true;
    };
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 24.0f;
    g_camera.pitch = -0.6f;
    for (int i = 0; i < 400 && !g_world.tree_field().settled(); ++i) { frame(0.0f); Sleep(2); }
    FILE* f = std::fopen("build/build_stress.txt", "w");
    if (!f) return 1;
    if (!g_build_ok) { std::fprintf(f, "VOID RUN: the piece table did not load\n"); std::fclose(f); return 1; }
    const int t_floor = g_pieces.find("wood_floor_2x2");
    const int t_wall = g_pieces.find("wood_wall_2x2");
    if (t_floor < 0 || t_wall < 0) { std::fprintf(f, "VOID RUN: no wall or floor type\n"); std::fclose(f); return 1; }
    auto yq = [](float deg, float out[4]) {
        const float r = deg * 3.14159265f / 180.0f;
        out[0] = 0.0f; out[1] = std::sin(r * 0.5f); out[2] = 0.0f; out[3] = std::cos(r * 0.5f);
    };
    // A GRID OF 4 m ROOMS, --leak-test's hut repeated, two storeys
    // each: four floor tiles, sixteen walls (two courses), four more
    // floors as the ceiling, and the same again above -- so the thing
    // is a BUILDING, with rays that really do meet other rooms,
    // rather than a scatter of pieces nothing occludes.
    const int rooms = (stress_n + 47) / 48;
    int side = 1;
    while (side * side < rooms) ++side;
    const float y0 = wg.height(g_spawn.x, g_spawn.z);
    LARGE_INTEGER qf, q0, q1;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&q0);
    size_t placed = 0;
    for (int rz = 0; rz < side && int(placed) < stress_n; ++rz)
        for (int rx = 0; rx < side && int(placed) < stress_n; ++rx) {
            const float cx = g_spawn.x + float(rx - side / 2) * 4.0f;
            const float cz = g_spawn.z + float(rz - side / 2) * 4.0f;
            float qa[4], qb[4];
            yq(0.0f, qa);
            yq(90.0f, qb);
            for (int lv = 0; lv < 2; ++lv) {
                const float fy = y0 + 4.0f * float(lv);
                for (int i = 0; i < 4; ++i) {
                    const float p[3] = {cx + ((i & 1) ? 1.0f : -1.0f), fy,
                                        cz + ((i & 2) ? 1.0f : -1.0f)};
                    g_structures.place(t_floor, p, qa, 0.0);
                    ++placed;
                }
                for (int course = 0; course < 2; ++course)
                    for (int sd = 0; sd < 4; ++sd)
                        for (int half = 0; half < 2; ++half) {
                            const float al = half ? 1.0f : -1.0f;
                            float p[3];
                            const float* rq = qa;
                            if (sd == 0) { p[0] = cx + al; p[2] = cz - 2.0f; }
                            else if (sd == 1) { p[0] = cx + al; p[2] = cz + 2.0f; }
                            else if (sd == 2) { p[0] = cx - 2.0f; p[2] = cz + al; rq = qb; }
                            else { p[0] = cx + 2.0f; p[2] = cz + al; rq = qb; }
                            p[1] = fy + 0.12f + 2.0f * float(course);
                            g_structures.place(t_wall, p, rq, 0.0);
                            ++placed;
                        }
            }
        }
    QueryPerformanceCounter(&q1);
    const double place_ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart);
    // ONE invalidation for the lot, which is what a LOAD does: the
    // change list merges past 64 boxes for exactly this reason.
    QueryPerformanceCounter(&q0);
    const size_t nboxes = build_world_changed();
    QueryPerformanceCounter(&q1);
    const double inval_ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart);
    const engine::build::BuildLightmap& LM = g_renderer.build_lightmap();
    std::fprintf(f, "build stress: %zu pieces in %d rooms (%d x %d, two storeys), placed in "
                    "%.1f ms; %zu change boxes drained in %.2f ms; %zu cells\n",
                 placed, rooms, side, side, place_ms, nboxes, inval_ms, g_structures.cells());
    // Drain the queue, timing the settle.
    QueryPerformanceCounter(&q0);
    int settle = 0;
    for (; settle < 20000 && LM.dirty() > 0; ++settle) frame(0.0f);
    QueryPerformanceCounter(&q1);
    const double settle_ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart);
    std::fprintf(f, "the cache settled in %d frames, %.0f ms: %zu tiles, %zu with no room, "
                    "%zu traced, %zu waiting\n",
                 settle, settle_ms, LM.allocated(), LM.overflow(), LM.traced(), LM.dirty());
    std::fprintf(f, "the box list: %zu in the last batch, %zu over the cap\n",
                 LM.last_boxes(), LM.box_capped());
    {
        const engine::build::BuildBvh& bvh = g_structures.gi_bvh();
        std::fprintf(f, "the BVH: %zu boxes, %zu nodes (%zu leaves, depth %d), built in "
                        "%.2f ms, %zu with no room; %.2f MB, %zu GPU uploads\n",
                     bvh.boxes().size(), bvh.nodes().size(), bvh.leaves(), bvh.depth(),
                     bvh.last_build_ms(), bvh.overflow(),
                     double(bvh.bytes()) / 1048576.0, LM.uploads());
        // WHAT A RAY COSTS, as the tests it does: the tree against the
        // brute force scan it replaced, over the same boxes and the
        // same rays, and the hits asserted equal so the number is not
        // bought by getting a different answer.
        const float y1 = wg.height(g_spawn.x, g_spawn.z) + 1.2f;
        const float org[3] = {g_spawn.x, y1, g_spawn.z};
        size_t tree_tests = 0, brute_tests = 0, same = 0, rays = 0;
        double tree_ms = 0.0, brute_ms = 0.0;
        LARGE_INTEGER r0, r1;
        QueryPerformanceCounter(&r0);
        for (int i = 0; i < 2000; ++i) {
            const float a = float(i) * 2.39996323f, c = -1.0f + 2.0f * (float(i) + 0.5f) / 2000.0f;
            const float sr = std::sqrt((std::max)(0.0f, 1.0f - c * c));
            const float d[3] = {sr * std::cos(a), c, sr * std::sin(a)};
            float t = kBgReach;
            int face = -1;
            bvh.reset_tests();
            const int h = bvh.nearest(org, d, t, face);
            tree_tests += bvh.last_tests();
            (void)h;
            ++rays;
        }
        QueryPerformanceCounter(&r1);
        tree_ms = 1000.0 * double(r1.QuadPart - r0.QuadPart) / double(qf.QuadPart);
        QueryPerformanceCounter(&r0);
        for (int i = 0; i < 2000; ++i) {
            const float a = float(i) * 2.39996323f, c = -1.0f + 2.0f * (float(i) + 0.5f) / 2000.0f;
            const float sr = std::sqrt((std::max)(0.0f, 1.0f - c * c));
            const float d[3] = {sr * std::cos(a), c, sr * std::sin(a)};
            float t1b = kBgReach, t2b = kBgReach;
            int f1 = -1, f2 = -1;
            bvh.reset_tests();
            const int h1 = bvh.nearest(org, d, t1b, f1);
            const int h2 = bvh.nearest_brute(org, d, t2b, f2);
            brute_tests += bvh.last_tests();
            if (h1 == h2 && f1 == f2 && t1b == t2b) ++same;
        }
        QueryPerformanceCounter(&r1);
        brute_ms = 1000.0 * double(r1.QuadPart - r0.QuadPart) / double(qf.QuadPart);
        std::fprintf(f, "a ray from inside it: %.1f box tests through the tree against %.1f "
                        "brute force (%.0fx), %zu of %zu hits identical; %.1f us a ray\n",
                     double(tree_tests) / double(rays),
                     double(brute_tests - tree_tests) / double(rays),
                     double(brute_tests - tree_tests) / (std::max)(1.0, double(tree_tests)),
                     same, rays, 1000.0 * tree_ms / double(rays));
        (void)brute_ms;
    }
    // WHAT ONE BATCH COSTS, in blocks, A B A B, with vsync off: the
    // same shape --build-test 26a uses, and for the same three
    // reasons written down there.
    {
        g_renderer.set_vsync(false);
        const int kN = 120;
        for (int i = 0; i < 60; ++i) frame(0.0f);
        double idle = 0.0, busy = 0.0;
        for (int block = 0; block < 4; ++block) {
            const bool trace_this = (block & 1) != 0;
            // THE IDLE BLOCK HAS TO START IDLE, and the first version
            // of this did not: a busy block leaves thousands of pieces
            // queued, so the "idle" block that follows it spends its
            // whole length draining them and the difference measures
            // nothing. Drain first, every time.
            for (int i = 0; i < 20000 && LM.dirty() > 0; ++i) frame(0.0f);
            for (int i = 0; i < 20; ++i) frame(0.0f);
            QueryPerformanceCounter(&q0);
            for (int i = 0; i < kN; ++i) {
                if (trace_this) {
                    g_renderer.set_build_trace(false);
                    g_renderer.set_build_trace(true);
                }
                frame(0.0f);
            }
            QueryPerformanceCounter(&q1);
            const double ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart) / double(kN);
            if (trace_this) busy += ms; else idle += ms;
        }
        std::fprintf(f, "a batch: %.2f ms a frame against %.2f idle (+%.2f), %zu boxes in it\n",
                     busy * 0.5, idle * 0.5, busy * 0.5 - idle * 0.5, LM.last_boxes());
        for (int i = 0; i < 20000 && LM.dirty() > 0; ++i) frame(0.0f);
        g_renderer.set_vsync(true);
    }
    // AND WHAT A REBUILD COSTS, on its own: one piece placed is one
    // full rebuild of the tree, which is the design (no refit).
    {
        double worst = 0.0, total = 0.0;
        const int kR = 20;
        float qa[4];
        yq(0.0f, qa);
        for (int i = 0; i < kR; ++i) {
            const float p2[3] = {g_spawn.x + 60.0f + float(i) * 0.5f, y0, g_spawn.z + 60.0f};
            const uint32_t id = g_structures.place(t_floor, p2, qa, 0.0);
            QueryPerformanceCounter(&q0);
            g_structures.rebuild_gi_bvh();
            QueryPerformanceCounter(&q1);
            const double ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart);
            worst = (std::max)(worst, ms);
            total += ms;
            g_structures.remove(id);
            g_structures.rebuild_gi_bvh();
        }
        std::fprintf(f, "a rebuild after one placement: %.2f ms mean, %.2f worst, over %zu "
                        "boxes\n",
                     total / double(kR), worst, g_structures.gi_bvh().boxes().size());
    }
    std::fclose(f);
    return 0;
}

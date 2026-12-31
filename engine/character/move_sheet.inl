// --move-sheet [id] [--move-frames <n>] [--move-pitch <rad>] [--move-numbers] [--move-view v]
// (docs/adr-030): every move of moves.json, or the one named, by the item that
// uses it and at that item's own timing: build/move_<id>_<view>_<nn>.bmp from
// the right, from ahead and from over the shoulder, for tools/profile/
// move_strip.py to lay out as strips and slow GIFs, and build/move_sheet[_<id>].txt
// -- where the fist and the point are, what the joints were asked for, and how
// near the hand a throw lets go. Exit code = what is out of reach or bounds.
int run_move_sheet(const engine::TestRun& args) {
    const std::string& cl = args.hl;
    char tok[96] = {};
    std::string only;
    if (std::sscanf(cl.c_str() + cl.find("--move-sheet") + 12, " %95s", tok) == 1 && tok[0] != '-') only = tok;
    int frames = 16;
    float pitch = 0.0f;
    size_t at = cl.find("--move-frames");
    if (at != std::string::npos) std::sscanf(cl.c_str() + at + 13, " %d", &frames);
    if ((at = cl.find("--move-pitch")) != std::string::npos) std::sscanf(cl.c_str() + at + 12, " %f", &pitch);
    const bool numbers = cl.find("--move-numbers") != std::string::npos;
    std::string view;      // --move-view side|front|play: one alone, so they can run at once
    if ((at = cl.find("--move-view")) != std::string::npos && std::sscanf(cl.c_str() + at + 11, " %95s", tok) == 1) view = tok;
    FILE* f = std::fopen(("build/move_sheet" + (only.empty() ? "" : "_" + only) + (view.empty() ? "" : "_" + view) + ".txt").c_str(), "w");
    if (!f) return 1;
    int fails = 0;
    g_walk = true;
    g_cam_dist = g_cam_dist_now = 4.5f;
    load_world_for_test();
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    for (int i = 0; i < 90; ++i) step_window_physics(1.0f / 60.0f, 0.0f, 0.0f, 0.0f, false, 0.0f);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    for (const engine::Move& m : g_moves.moves) {
        if (!only.empty() && m.id != only) continue;
        int item = -1;
        bool thrown = false;
        for (int i = 0; i < g_items.size() && item < 0; ++i) {
            if (g_items[i].tool.move == m.id) item = i;
            else if (g_items[i].thrown.move == m.id) { item = i; thrown = true; }
        }
        if (item < 0) { std::fprintf(f, "%s: no item uses it\n", m.id.c_str()); continue; }
        const engine::player::ThrowStats& T = g_items[item].thrown;
        const engine::player::ToolStats& W = g_items[item].tool;
        const float before = thrown ? T.draw_s + T.release_s : W.impact_s, after = thrown ? T.recover_s : W.recover_s;
        auto u_at = [&](float t) {
            if (!thrown) return engine::strike_u(t, before, after);
            if (t < T.draw_s) return -1.0f + (m.drawn + 1.0f) * t / T.draw_s;
            if (t < before) return m.drawn * (1.0f - (t - T.draw_s) / T.release_s);
            return (std::min)(1.0f, (t - before) / after);
        };
        const float reach = g_world.drops().held_reach(g_items[item].id) + g_thrown_mid[size_t(item) * 3 + 1];
        std::fprintf(f, "\n%s, by the %s: %.2f s to the moment, %.2f s after; its point %.2f m past the fist\n", m.id.c_str(),
                     g_items[item].id.c_str(), before, after, reach);
        engine::LocomotionInput in;
        in.held = true;
        in.hold_anim = nullptr;
        float fist[3], tip[3], last_tip[3] = {0, 0, 0};
        auto pose = [&](float t, float dt) {
            const float u = u_at(t);
            g_feet[0] = home[0];
            g_feet[2] = home[2] + m.travel(u);
            g_held_force_item = thrown && u > 0.0f ? -1 : item;
            in.dt = dt;
            in.held = g_held_force_item >= 0;
            in.move = &m;
            in.move_u = u;
            in.aim_pitch = pitch;
            in.held_mid = g_thrown_mid[size_t(item) * 3 + 1];
            g_anim.update(in);
            float s[12];
            if (g_anim.held_matrix(g_feet, 0.0f, s))
                for (int k = 0; k < 3; ++k) {
                    const float grip = m.value(engine::kMvBalance, u) * in.held_mid;
                    tip[k] = s[k * 4 + 1] * reach + s[k * 4 + 3];
                    fist[k] = s[k * 4 + 1] * grip + s[k * 4 + 3];
                }
        };
        auto settle = [&]() {
            in = engine::LocomotionInput();
            in.held = true;
            in.dt = 0.05f;
            g_anim.drop_move();
            for (int i = 0; i < 60; ++i) { in.time = float(i) * 0.05f; g_anim.update(in); }
        };
        // The numbers, finely; then the pictures.
        settle();
        const float step = 1.0f / 240.0f;
        float fastest = 0.0f, fastest_t = 0.0f, at_blow = 0.0f, far_tip = 0.0f;
        std::fprintf(f, "   t      u     fist (right, up, fwd)    point (right, up, fwd)   elbow  roll  lean  short  foot\n");
        int row = 0, said = 0;
        float arm_m = 0.0f;
        for (float t = 0.0f; t <= before + after + 1e-4f; t += step, ++row) {
            pose(t, step);
            const engine::MoveReport& r = g_anim.move_report();
            arm_m = (std::max)(arm_m, r.arm);
            float v = 0.0f;
            for (int k = 0; k < 3; ++k) v += (tip[k] - last_tip[k]) * (tip[k] - last_tip[k]);
            v = row ? std::sqrt(v) / step : 0.0f;
            std::memcpy(last_tip, tip, sizeof tip);
            const bool holding = !thrown || t <= before;
            if (holding && v > fastest) { fastest = v; fastest_t = t; }
            if (std::fabs(t - before) < 0.5f * step) at_blow = v;
            if (holding) far_tip = (std::max)(far_tip, tip[2] - g_feet[2]);
            if (r.weight > 0.95f && (r.reach_short > 0.06f || r.foot_short > 0.05f || r.elbow_deg < 25.0f)) {
                ++fails;
                if (++said <= 3) std::fprintf(f, "%5.3f OUT OF BOUNDS: elbow %.0f, hand short %.2f, foot short %.2f\n", t, r.elbow_deg,
                                          r.reach_short, r.foot_short);
            }
            if (row % 6 == 0)
                std::fprintf(f, "%5.3f %6.2f  %6.2f %5.2f %6.2f     %6.2f %5.2f %6.2f     %4.0f  %4.0f  %4.0f  %5.2f %5.2f\n", t, u_at(t),
                             home[0] - fist[0], fist[1] - g_feet[1], fist[2] - g_feet[2], home[0] - tip[0], tip[1] - g_feet[1],
                             tip[2] - g_feet[2], r.elbow_deg, r.roll_deg, r.tilt_deg, r.reach_short, r.foot_short);
        }
        std::fprintf(f, "arm %.4f m; the point: fastest %.1f m/s at %.3f s, %.1f at the moment (%.3f); at most %.2f m ahead of the feet, carried %.2f\n",
                     arm_m, fastest, fastest_t, at_blow, before, far_tip, m.travel(1.0f));
        if (thrown) {
            settle();
            for (float t = 0.0f; t <= before; t += step) pose(t, step);
            const int keep = g_held_force_item;
            g_camera.yaw = 0.0f;
            g_camera.pitch = pitch;
            float from[3], vel[3];
            throw_launch(T, 0.5f, from, vel);
            const float d[3] = {fist[0] - from[0], fist[1] - from[1], fist[2] - from[2]};
            std::fprintf(f, "let go %.2f m from where the throw starts (right %.2f, up %.2f, fwd %.2f)\n",
                         std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), -d[0], d[1], d[2]);
            g_held_force_item = keep;
        }
        if (numbers) continue;
        const struct { const char* name; float yaw, pitch, dist, up; } views[] = {
            {"side", 1.5707963f, -0.05f, 2.7f, 0.95f}, {"front", 2.4f, -0.08f, 2.7f, 0.95f}, {"play", -0.2f, -0.22f, 4.5f, 1.45f}};
        for (const auto& w : views) {
            if (!view.empty() && view != w.name) continue;
            settle();
            float t = 0.0f;
            for (int k = 0; k < frames; ++k) {
                const float want = (before + after) * float(k) / float((std::max)(1, frames - 1));
                while (t < want) { const float d = (std::min)(step, want - t); t += d; pose(t, d); if (d < 1e-6f) break; }
                if (k == 0) pose(0.0f, 0.0f);
                g_char_yaw = 0.0f;
                publish_character();
                engine::Camera c = g_camera;
                c.yaw = w.yaw;
                c.pitch = w.pitch;
                float fw[3], r[3], u[3];
                c.basis(fw, r, u);
                c.x = home[0] - fw[0] * w.dist;
                c.y = home[1] + w.up - fw[1] * w.dist;
                c.z = home[2] + 0.45f - fw[2] * w.dist;
                engine::ViewConstants v = {};
                fill_view(c, g_res_w, g_res_h, 0.0f, v);
                char path[200];
                std::snprintf(path, sizeof path, "build/move_%s_%s_%02d.bmp", m.id.c_str(), w.name, k);
                std::string err;
                g_renderer.capture(v, path, err);
                if (!err.empty()) { std::fprintf(f, "%s: %s\n", path, err.c_str()); ++fails; }
            }
        }
    }
    std::fprintf(f, "\n%d out of bounds\n", fails);
    std::fclose(f);
    g_held_force_item = -1;
    g_renderer.shutdown();
    g_physics.shutdown();
    return fails;
}

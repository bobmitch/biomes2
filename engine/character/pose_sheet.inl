int run_pose_sheet(const engine::TestRun& args) {
    const char* cmdline = args.cmdline;
    // --pose-sheet: the character in fixed poses from fixed cameras, to
    // judge the procedural animation without playing. Stands it at spawn,
    // lets the world and the capsule settle, then for each pose drives
    // the animator to it and writes build/pose_<name>.bmp, and a line
    // per pose to build/pose_sheet.txt.
    g_walk = true;
    g_cam_dist = g_cam_dist_now = 4.5f;
    float sx = g_spawn.x, sz = g_spawn.z;
    // --pose-at x z: somewhere other than the spawn (a hilltop, for a low sun or moon).
    {
        const std::string pat = cmdline ? cmdline : "";
        const size_t at = pat.find("--pose-at ");
        if (at != std::string::npos) std::sscanf(pat.c_str() + at + 10, "%f %f", &sx, &sz);
    }
    g_physics.place_character(sx, Spawn::above(sx, sz), sz);
    g_physics.character_position(g_feet);
    for (int i = 0; i < 240; ++i) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
        g_camera.x = g_feet[0] - 4.0f; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, float(i) / 60.0f, v);
        g_renderer.render(v);
    }
    // speed: m/s; air / swim: the medium; action: seconds into the axe's
    // swing, -1 none.
    struct Pose { const char* name; float speed; bool air, swim, torch; float action; float phase;
                  float cam_yaw; float cam_pitch; float dist; float pivot; bool crouch; };
    // Camera yaw: the character faces +z (yaw 0); -pi/2 looks along -x,
    // which is from the character's left side; pi looks back at its front.
    const float side = -1.5707963f, front = 3.1415927f, behind = 0.35f;
    const Pose poses[] = {
        {"idle_front", 0.0f, false, false, false, -1.0f, 0.0f, front, -0.05f, 3.2f, 1.0f},
        {"idle_side", 0.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 1.0f},
        {"walk_0", 1.4f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 1.0f},
        {"walk_50", 1.4f, false, false, false, -1.0f, 0.5f, side, -0.05f, 3.2f, 1.0f},
        {"jog_0", 5.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
        {"jog_25", 5.0f, false, false, false, -1.0f, 0.25f, side, -0.05f, 3.4f, 1.0f},
        {"sprint_0", 8.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
        {"sprint_25", 8.0f, false, false, false, -1.0f, 0.25f, side, -0.05f, 3.4f, 1.0f},
        {"jog_front", 5.0f, false, false, false, -1.0f, 0.1f, front, -0.05f, 3.4f, 1.0f},
        {"jump", 0.0f, true, false, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
        {"swim_idle", 0.0f, false, true, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
        {"swim_fwd", 2.0f, false, true, false, -1.0f, 0.3f, side, 0.1f, 3.4f, 1.0f},
        {"torch_idle", 0.0f, false, false, true, -1.0f, 0.0f, front, -0.05f, 3.2f, 1.0f},
        {"torch_jog", 5.0f, false, false, true, -1.0f, 0.3f, side, -0.05f, 3.4f, 1.0f},
        {"chop", 0.0f, false, false, false, 0.55f, 0.0f, front, -0.05f, 3.2f, 1.0f},
        {"third_person", 5.0f, false, false, false, -1.0f, 0.6f, behind, -0.2f, 4.5f, kCamPivot},
        {"crouch_idle", 0.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 0.8f, true},
        {"crouch_walk", 1.4f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 0.8f, true},
        {"crouch_front", 1.4f, false, false, false, -1.0f, 0.0f, front, -0.05f, 3.2f, 0.8f, true},
        // Close on the right hand (ADR-025: what it holds), from the
        // character's right: idle, crouched, and the swing.
        // From low down, looking UP at it: only then does its front mirror
        // the horizon rather than the ground (lighting.hlsli sky_radiance).
        {"low_front", 0.0f, false, false, false, -1.0f, 0.0f, front, 0.2f, 4.0f, 1.1f},
        {"low_side", 0.0f, false, false, false, -1.0f, 0.0f, side, 0.2f, 4.0f, 1.1f},
        // Close on the body, for what it wears (--wear).
        {"wear_front", 0.0f, false, false, false, -1.0f, 0.0f, front + 0.35f, -0.05f, 1.9f, 1.12f},
        {"wear_side", 0.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 1.9f, 1.12f},
        {"wear_back", 0.0f, false, false, false, -1.0f, 0.0f, 0.3f, -0.05f, 1.9f, 1.12f},
        {"wear_neck", 0.0f, false, false, false, -1.0f, 0.0f, front + 0.25f, -0.1f, 0.85f, 1.36f},
        {"wear_sprint", 8.0f, false, false, false, -1.0f, 0.0f, front + 0.8f, -0.05f, 2.2f, 1.0f},
        {"wear_crouch", 0.0f, false, false, false, -1.0f, 0.0f, 0.9f, -0.15f, 1.9f, 0.7f, true},
        {"wear_crouch_side", 0.0f, false, false, false, -1.0f, 0.0f, -side - 0.4f, -0.1f, 1.9f, 0.7f, true},
        {"wear_head", 0.0f, false, false, false, -1.0f, 0.0f, front + 0.5f, -0.05f, 0.75f, 1.58f},
        {"wear_nape", 0.0f, false, false, false, -1.0f, 0.0f, 0.75f, -0.1f, 0.9f, 1.52f},
        {"wear_all", 0.0f, false, false, false, -1.0f, 0.0f, front + 0.35f, -0.05f, 2.5f, 0.92f},
        {"wear_legs", 0.0f, false, false, false, -1.0f, 0.0f, front + 0.6f, -0.1f, 1.5f, 0.5f},
        {"wear_seat", 0.0f, false, false, false, -1.0f, 0.0f, front, 0.12f, 1.3f, 0.72f},
        {"wear_seat_back", 0.0f, false, false, false, -1.0f, 0.0f, front + 3.1416f, 0.12f, 1.3f, 0.72f},
        {"wear_feet", 0.0f, false, false, false, -1.0f, 0.0f, front + 0.7f, -0.25f, 0.85f, 0.14f},
        {"wear_feet_side", 0.0f, false, false, false, -1.0f, 0.0f, side, -0.08f, 0.8f, 0.14f},
        {"wear_feet_run", 8.0f, false, false, false, -1.0f, 0.0f, front + 1.1f, -0.1f, 1.4f, 0.3f},
        {"wear_chop", 0.0f, false, false, false, 0.30f, 0.0f, front + 0.4f, -0.05f, 2.2f, 1.2f},
        // Towards the sun and away from it, wherever the hour has it.
        {"to_sun", 0.0f, false, false, false, -1.0f, 0.0f, 100.0f, 0.0f, 4.5f, 2.6f},
        {"from_sun", 0.0f, false, false, false, -1.0f, 0.0f, 200.0f, -0.05f, 3.2f, 1.0f},
        {"hand_idle", 0.0f, false, false, false, -1.0f, 0.0f, -side, -0.15f, 0.9f, 0.95f},
        {"hand_crouch", 0.0f, false, false, false, -1.0f, 0.0f, -side, -0.25f, 1.0f, 0.65f, true},
        {"hand_chop", 0.0f, false, false, false, 0.55f, 0.0f, -side + 0.6f, -0.1f, 1.4f, 1.0f},
    };
    // --pose-held [item] (ADR-025): every pose with that item in the hand
    // (the axe unless named), the right fingers held to the fist the grip
    // socket came from; then every tool in the hand in turn, close up,
    // build/held_<id>.bmp. Checked: the socket exists, every tool has a
    // mesh, and in every pose the fingers ARE that fist (the crouch clips
    // open the hand) -- the exit code counts what fails.
    const std::string pcl = cmdline ? cmdline : "";
    const size_t ph = pcl.find("--pose-held");
    const bool pose_held = ph != std::string::npos;
    std::string held_id = "axe";
    if (pose_held) {
        char tok[96] = {};
        if (std::sscanf(pcl.c_str() + ph + 11, " %95s", tok) == 1 && tok[0] != '-') held_id = tok;
    }
    g_held_force_item = pose_held ? g_items.find(held_id) : -1;
    int held_fails = 0;
    FILE* rf = std::fopen("build/pose_sheet.txt", "w");
    if (rf) std::fprintf(rf, "%s\n%s\nfeet at (%.2f, %.2f, %.2f)\n", g_renderer.character().note().c_str(),
                         g_anim.clips() ? g_anim_lib.note.c_str() : "no clips: the procedural gait",
                         g_feet[0], g_feet[1], g_feet[2]);
    if (rf && pose_held) {
        const engine::GripReport& gr = g_anim.grip_report();
        std::fprintf(rf, "held: grip socket %s -- the fist's joints %.1f cm round the hole's axis, its middle "
                         "%.1f cm from hand_r, axis . edge %.2f before squaring; held model %d\n",
                     gr.ok ? "ok" : "MISSING", 100.0f * gr.hole_r, 100.0f * gr.palm, gr.axis_dot_edge,
                     g_held_force_item >= 0 && size_t(g_held_force_item) < g_held_models.size()
                         ? g_held_models[size_t(g_held_force_item)] : -1);
        if (!gr.ok || g_held_force_item < 0) ++held_fails;
        if (g_held_force_item < 0) std::fprintf(rf, "held: FAIL -- no item '%s'\n", held_id.c_str());
    }
    // --pose-only a,b,c: those poses alone. --pose-hours h,h,...: each at
    // each of those hours, build/pose_<name>_<hour>.bmp -- one process for
    // a whole evening.
    auto list_after = [&](const char* flag) {
        std::vector<std::string> out;
        const size_t at = pcl.find(flag);
        if (at == std::string::npos) return out;
        char tok[256] = {};
        if (std::sscanf(pcl.c_str() + at + std::strlen(flag), " %255s", tok) != 1) return out;
        std::string cur;
        for (const char* q = tok;; ++q) {
            if (*q == ',' || !*q) { if (!cur.empty()) out.push_back(cur); cur.clear(); if (!*q) break; }
            else cur += *q;
        }
        return out;
    };
    const std::vector<std::string> only = list_after("--pose-only");
    std::vector<std::string> at_hours = list_after("--pose-hours");
    if (at_hours.empty()) at_hours.push_back("");
    // --pose-run: from each hour to the next the clock RUNS there as in play
    // (75 s an hour, 30 frames a second), every frame drawn, so what a
    // still shows is what the light's histories really hold by then. The
    // first hour is run up to from ten game minutes before it. Without it
    // the clock jumps, and a still taken first after a jump keeps some of
    // the old hour's bounce.
    const bool pose_run = pcl.find("--pose-run") != std::string::npos;
    std::string at_run;
    for (const std::string& at_hour : at_hours)
    for (const Pose& p : poses) {
        if (pose_run && !at_hour.empty() && at_hour != at_run) {
            const float to = float(std::atof(at_hour.c_str()));
            float h = at_run.empty() || float(std::atof(at_run.c_str())) > to ? to - 1.0f / 6.0f : g_renderer.time_of_day();
            at_run = at_hour;
            g_renderer.set_post_dt_override(1.0f / 30.0f);
            for (int i = 0; h < to; ++i, h += 1.0f / 2250.0f) {
                g_renderer.set_time_of_day(h);
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                g_renderer.render(v);
            }
            g_renderer.set_post_dt_override(-1.0f);
        }
        if (!only.empty() && std::find(only.begin(), only.end(), p.name) == only.end()) continue;
        if (!at_hour.empty()) g_renderer.set_time_of_day(float(std::atof(at_hour.c_str())));
        engine::LocomotionInput in;
        in.dt = 0.05f;
        in.speed = p.speed;
        in.grounded = !p.air && !p.swim;
        in.swimming = p.swim;
        in.torch = p.torch;
        in.crouch = p.crouch;
        in.held = pose_held;
        in.hold_anim = pose_held ? held_hold_anim(in.hold_weight) : nullptr;
        for (int i = 0; i < 60; ++i) {
            in.time = float(i) * in.dt;
            g_anim.set_phase(p.phase);
            g_anim.update(in);
        }
        g_anim.set_phase(p.phase);
        g_anim.set_action_time(p.action);
        in.dt = 0.0f;
        g_anim.update(in);
        g_char_yaw = 0.0f;
        publish_character();
        engine::Camera c = g_camera;
        c.yaw = p.cam_yaw;
        if (p.cam_yaw >= 100.0f) {
            float sun[3], moon[3];
            engine::Sky::light_dirs(g_renderer.time_of_day(), sun, moon);
            c.yaw = std::atan2(sun[0], sun[2]) + (p.cam_yaw >= 200.0f ? 3.1415927f : 0.0f);
        }
        c.pitch = p.cam_pitch;
        float f[3], r[3], u[3];
        c.basis(f, r, u);
        c.x = g_feet[0] - f[0] * p.dist;
        c.y = g_feet[1] + p.pivot - f[1] * p.dist;
        c.z = g_feet[2] - f[2] * p.dist;
        engine::ViewConstants v = {};
        fill_view(c, g_res_w, g_res_h, 0.0f, v);
        std::string err;
        const std::string path = std::string("build/pose_") + p.name + (at_hour.empty() ? "" : "_" + at_hour) + ".bmp";
        g_renderer.capture(v, path.c_str(), err);
        if (rf) std::fprintf(rf, "%-13s speed %.1f %s phase %.2f: run %.2f air %.2f drop %.3f m%s%s\n", p.name,
                             p.speed, p.swim ? "swim  " : (p.air ? "air   " : "ground"), g_anim.phase(), g_anim.run_blend(),
                             g_anim.air_blend(), g_anim.foot_drop(), err.empty() ? "" : " -- ", err.c_str());
        if (rf && pose_held) {
            const float fe = g_anim.fist_error_deg();
            const bool drawn = g_renderer.character().held() >= 0;
            const bool ok = fe < 2.0f && drawn;
            if (!ok) ++held_fails;
            std::fprintf(rf, "              held: %s, fingers %.2f deg from the fist -- %s\n",
                         drawn ? "drawn" : "NOT DRAWN", fe, ok ? "ok" : "FAIL");
        }
    }
    // Every tool in the hand, close up from the character's right.
    if (pose_held) {
        for (int it = 0; it < int(g_items.size()); ++it) {
            if (g_items[it].kind != engine::player::ItemKind::Tool) continue;
            const int model = size_t(it) < g_held_models.size() ? g_held_models[size_t(it)] : -1;
            g_held_force_item = it;
            engine::LocomotionInput in;
            in.dt = 0.05f;
            in.grounded = true;
            in.held = true;
            in.torch = g_items[it].use == engine::player::ToolUse::Torch;
            in.hold_anim = held_hold_anim(in.hold_weight);
            for (int i = 0; i < 40; ++i) { in.time = float(i) * in.dt; g_anim.set_phase(0.0f); g_anim.update(in); }
            g_anim.set_action_time(-1.0f);
            in.dt = 0.0f;
            g_anim.update(in);
            g_char_yaw = 0.0f;
            publish_character();
            engine::Camera c = g_camera;
            c.yaw = 1.5707963f;
            c.pitch = -0.12f;
            float f[3], r[3], u[3];
            c.basis(f, r, u);
            const float dist = g_items[it].held.length_m > 1.0f ? 2.6f : 1.3f;
            // A carried torch is held up (its hold_anim): look at its head.
            const float pivot = g_items[it].held.hold_anim.empty() ? 1.0f : 1.35f;
            c.x = g_feet[0] - f[0] * dist;
            c.y = g_feet[1] + pivot - f[1] * dist;
            c.z = g_feet[2] - f[2] * dist;
            engine::ViewConstants v = {};
            fill_view(c, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            const std::string path = "build/held_" + g_items[it].id + ".bmp";
            // A torch is LIT (phase 3): its light at the drawn head, and
            // its flame and sparks thrown and flown by the still's own
            // frames, as --burn does for a campfire.
            const bool torch = g_items[it].use == engine::player::ToolUse::Torch;
            const bool was_torch = g_renderer.carried_torch();
            if (torch) {
                g_renderer.set_carried_torch(true);
                publish_character();
                g_renderer.set_post_dt_override(1.0f / 30.0f);
                g_renderer.set_particle_readback(true);
                g_renderer.set_capture_tick([] {
                    spark_frame(1.0f / 30.0f);
                    flame_frame(1.0f / 30.0f);
                }, 30);
            }
            g_renderer.capture(v, path.c_str(), err);
            // The flame moves: three more moments of it, a fraction of a
            // second apart (its noise runs on the view's clock).
            if (torch)
                for (int m = 1; m <= 3; ++m) {
                    engine::ViewConstants vm = {};
                    fill_view(c, g_res_w, g_res_h, 0.31f * float(m), vm);
                    std::string merr;
                    g_renderer.capture(vm, ("build/held_" + g_items[it].id + "_" + std::to_string(m) + ".bmp").c_str(),
                                       merr);
                }
            if (torch) {
                if (rf) std::fprintf(rf, "held torch: %d flame and %d spark particles live, %d flames within "
                                         "0.5 m of the head, %d within 3 m\n",
                                     g_renderer.particle_live_kind("flame"), g_renderer.particle_live_kind("spark"),
                                     g_renderer.particle_live_kind("flame", g_torch_head, 0.5f),
                                     g_renderer.particle_live_kind("flame", g_torch_head, 3.0f));

                if (rf) std::fprintf(rf, "held torch: flame at (%.2f, %.2f, %.2f), %.2f m from the hand%s\n",
                                     g_torch_head[0], g_torch_head[1], g_torch_head[2],
                                     [&] {
                                         float hp[3] = {0, 0, 0};
                                         const int hj = g_renderer.character().model().find("hand_r");
                                         if (!g_anim.joint_world(hj, g_feet, g_char_yaw, hp)) return 0.0f;
                                         const float dx = hp[0] - g_torch_head[0], dy = hp[1] - g_torch_head[1],
                                                     dz = hp[2] - g_torch_head[2];
                                         return std::sqrt(dx * dx + dy * dy + dz * dz);
                                     }(),
                                     g_torch_head_ok ? "" : " -- NO DRAWN HEAD");
                if (!g_torch_head_ok) ++held_fails;
                g_renderer.set_capture_tick(nullptr, 0);
                g_renderer.set_post_dt_override(-1.0f);
                g_renderer.set_carried_torch(was_torch);
            }
            const bool drawn = g_renderer.character().held() >= 0;
            const bool ok = model >= 0 && drawn && err.empty();
            if (!ok) ++held_fails;
            if (rf) std::fprintf(rf, "held %-14s model %3d %s -- %s%s%s\n", g_items[it].id.c_str(), model,
                                 drawn ? "drawn" : "NOT DRAWN", ok ? "ok" : "FAIL", err.empty() ? "" : ": ",
                                 err.c_str());
        }
        g_held_force_item = -1;
    }
    if (rf && pose_held) std::fprintf(rf, "held: %d failures\n", held_fails);
    if (rf) std::fclose(rf);
    g_renderer.shutdown();
    g_physics.shutdown();
    return pose_held ? held_fails : 0;
}

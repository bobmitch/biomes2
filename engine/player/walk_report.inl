int run_walk(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const char* cmdline = args.cmdline;
    const double walk_seconds = args.walk_seconds;
    // --uncapped measures frame cost at ground level, where the grass is:
    // a flight passes too high for blades to be emitted at all.
    int max_steps = 0;   // grit thrown by the boot, below
    // ...which only a readback can count: without it particle_live_kind
    // returns -1 and the check reads as "never fired" whatever happened.
    g_renderer.set_particle_readback(true);
    const bool walk_uncapped = std::string(cmdline ? cmdline : "").find("--uncapped") != std::string::npos;
    g_renderer.set_vsync(!walk_uncapped);
    std::vector<double> walk_ms;
    g_walk = true;
    // --walk-from x z: start somewhere other than the spawn, the way
    // --flight-from aims a flight. Every other mode can be pointed at a
    // place and this one could not, so nothing that happens away from the
    // start -- the ring's talus, a far biome -- could be walked over and
    // measured at all.
    float wx = g_spawn.x, wz = g_spawn.z;
    {
        const std::string wcl = cmdline ? cmdline : "";
        const size_t wf = wcl.find("--walk-from");
        float ax = 0.0f, az = 0.0f;
        if (wf != std::string::npos &&
            std::sscanf(wcl.c_str() + wf + 11, "%f %f", &ax, &az) == 2) { wx = ax; wz = az; }
    }
    g_physics.place_character(wx, Spawn::above(wx, wz), wz);
    g_physics.character_position(g_feet);
    g_camera.pitch = -0.2f;
    // --cam-dist <m>: the third-person camera's distance; 0 is the old
    // first-person eye, with no character drawn.
    {
        const std::string wcl = cmdline ? cmdline : "";
        const size_t cd = wcl.find("--cam-dist");
        if (cd != std::string::npos) g_cam_dist = float(std::atof(wcl.c_str() + cd + 10));
        g_cam_dist_now = g_cam_dist;
    }
    g_char_yaw = 0.0f;
    g_have_prev_feet = false;

    LARGE_INTEGER wfreq, wstart, wprev;
    QueryPerformanceFrequency(&wfreq);
    QueryPerformanceCounter(&wstart);
    wprev = wstart;

    unsigned long long frames = 0, airborne = 0, waiting = 0, settled_frames = 0;
    double resid_sum = 0.0, resid_max = 0.0;
    double sink_max = 0.0, hover_max = 0.0, excess_sum = 0.0, excess_max = 0.0;
    unsigned long long steep_frames = 0;
    unsigned long long wet_wading = 0, wet_swimming = 0;
    unsigned long long lod_frames[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double lod_resid[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double lod_max[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double worst_step = 0.0, travelled = 0.0;
    float  last_feet = 0.0f;
    bool   have_last = false;

    for (;;) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double total = double(now.QuadPart - wstart.QuadPart) / double(wfreq.QuadPart);
        const double dt = double(now.QuadPart - wprev.QuadPart) / double(wfreq.QuadPart);
        walk_ms.push_back(dt * 1000.0);
        wprev = now;
        if (total >= walk_seconds) break;

        g_camera.yaw = float(total) * 0.20f;
        const float sy = std::sin(g_camera.yaw), cy = std::cos(g_camera.yaw);
        const float sp = 6.0f;
        sync_physics_terrain();
        const float px = g_feet[0], pz = g_feet[2];
        sync_sea(float(total));
        g_physics.update(float(dt), sy * sp, cy * sp, false);
        g_physics.character_position(g_feet);
        travelled += std::sqrt((g_feet[0] - px) * (g_feet[0] - px) +
                               (g_feet[2] - pz) * (g_feet[2] - pz));
        // The player as the window has it: the character posed from what
        // physics did, the third-person camera behind it.
        update_character(float(dt), float(total), sy * sp, cy * sp);
        place_walk_camera(float(dt));
        publish_character();

        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) continue;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, float(total), v);
        g_renderer.render(v);
        {
            const int nst = g_renderer.particle_live_kind("grit");
            if (nst > max_steps) max_steps = nst;
        }

        ++frames;
        // Jolt distinguishes standing from merely touching something, and
        // the difference is what a slope too steep to stand on looks like.
        // Jolt separates three states, and they mean different things:
        // nothing under us at all, standing, and touching a slope too
        // steep to stand on. The terrain reaches about 52 degrees and the
        // character's limit is 50, so the third is expected, not a fault.
        if (!g_physics.character_supported()) ++airborne;
        else if (!g_physics.character_grounded()) ++steep_frames;
        // The walk never set out to reach the sea. If it does, its
        // ground numbers stop being about ground, so say so.
        if (g_physics.medium() == engine::Medium::Wading) ++wet_wading;
        else if (g_physics.medium() == engine::Medium::Swimming) ++wet_swimming;

        // Give the world a second to stream in and the capsule a moment to
        // land before judging it.
        if (total > 1.5 && g_physics.character_grounded()) {
            ++settled_frames;
            const float fy = g_feet[1];
            const float d = g_world.ground().density(g_feet[0], fy, g_feet[2]);
            // density > 0 is rock, so a positive reading means the feet
            // are INSIDE the ground. That is the direction that would be
            // a bug; the other is the capsule sitting on its own radius.
            if (d > 0.0f && double(d) > sink_max) sink_max = double(d);
            const double hover = d < 0.0f ? -double(d) : 0.0;
            if (hover > hover_max) hover_max = hover;

            // What the capsule's radius alone accounts for on this slope.
            const float e = 0.25f;
            const engine::SeedGround& wg = g_world.ground();
            const float gx = (wg.height(g_feet[0] + e, g_feet[2]) -
                              wg.height(g_feet[0] - e, g_feet[2])) / (2.0f * e);
            const float gz = (wg.height(g_feet[0], g_feet[2] + e) -
                              wg.height(g_feet[0], g_feet[2] - e)) / (2.0f * e);
            const double grad = std::sqrt(double(gx) * gx + double(gz) * gz);
            const double expected = g_physics.character_radius() * (std::sqrt(1.0 + grad * grad) - 1.0);
            const double excess = hover - expected;
            const double aex = excess < 0.0 ? -excess : excess;
            excess_sum += aex;
            if (aex > excess_max) excess_max = aex;

            const double a = d < 0.0f ? -double(d) : double(d);
            resid_sum += a;
            if (a > resid_max) resid_max = a;
            // Which chunk is actually holding it up. Once several LOD
            // levels have bodies overlapping, the position alone cannot
            // say, and the residual is meaningless without it.
            const int gl = g_physics.character_ground_lod();
            if (gl >= 0 && gl < 8) {
                ++lod_frames[gl];
                lod_resid[gl] += a;
                if (a > lod_max[gl]) lod_max[gl] = a;
            }
            if (have_last) {
                const double step = std::fabs(double(fy) - double(last_feet));
                if (step > worst_step) worst_step = step;
            }
            last_feet = fy;
            have_last = true;
        }
    }

    const engine::FrameStats st = g_renderer.stats();
    if (FILE* f = std::fopen("build/walk.txt", "w")) {
        std::fprintf(f, "capsule walk over the generated world, %.1f s\n", walk_seconds);
        if (walk_ms.size() > 60) {
            std::vector<double> sm(walk_ms.begin() + 60, walk_ms.end());
            std::sort(sm.begin(), sm.end());
            double sum = 0.0;
            for (size_t q = 0; q < sm.size(); ++q) sum += sm[q];
            std::fprintf(f, "frame time (%s, after the first 60): mean %.2f ms, 99th %.2f ms\n",
                         walk_uncapped ? "uncapped" : "vsync", sum / sm.size(),
                         sm[size_t(sm.size() * 0.99)]);
        }
        write_rock_report(f, g_feet[0], g_feet[2], true);
        {
            const engine::NearField& nf = g_renderer.near_field();
            std::fprintf(f, "near field: %s; %llu plans, %llu of them filled blocks (%llu blocks), %llu probes traced\n",
                         g_renderer.near_field_on() ? (nf.ready() ? "on, ready" : "on, NOT ready") : "off",
                         nf.plans(), nf.fill_frames(), nf.blocks_filled(), nf.probes_traced());
        }
        std::fprintf(f, "lightning: %u strikes (%u to the ground), %llu frames lit, seed %u, clock %.1f s at the end\n",
                     g_renderer.strikes_seen(), g_renderer.ground_strikes_seen(), g_renderer.flash_frames(),
                     g_renderer.lightning().seed(), double(g_world.weather_time()));
        std::fprintf(f, "frames %llu, travelled %.0f m\n", frames, travelled);
        // THE GRIT OFF THE BOOT (particles.json's `grit`, which a chip
        // landing throws too). Counted
        // here and nowhere else because this mode walks through
        // update_character and publish_character, which is the window's
        // own path: a mode that called the emitter itself would prove
        // the layer and not the caller, and that is exactly how the
        // game's emitters went silent with every check in the engine
        // green.
        std::fprintf(f, "footsteps: %d of `grit` alive at the most, %s\n",
                     max_steps, max_steps > 0 ? "thrown" : "NONE -- the emitter never fired");
        // ...and HEARD, through the same path (docs/adr-020-audio.md):
        // the posts, counted with no device open.
        std::fprintf(f, "footsteps heard: %u posted (%u on wood) over %.0f m, %s\n",
                     sound_posts("footstep"), sound_posts("footstep_wood"), travelled,
                     sound_posts("footstep") + sound_posts("footstep_wood") > 0 ? "PASS"
                                                                              : "FAIL -- no step was ever posted");
        // What the synthesised beds would be told here (ADR-020 phase 2),
        // through the same function the window feeds them with.
        {
            // The EAR, which is the head and not the camera behind it.
            float ear[3];
            ear_position(ear);
            const float head_y = g_feet[1] + kEyeAboveFeet - kCrouchCamDrop * g_crouch_cam;
            const float dh = std::sqrt((ear[0] - g_feet[0]) * (ear[0] - g_feet[0]) +
                                       (ear[1] - head_y) * (ear[1] - head_y) + (ear[2] - g_feet[2]) * (ear[2] - g_feet[2]));
            const float dc = std::sqrt((ear[0] - g_camera.x) * (ear[0] - g_camera.x) +
                                       (ear[1] - g_camera.y) * (ear[1] - g_camera.y) +
                                       (ear[2] - g_camera.z) * (ear[2] - g_camera.z));
            std::fprintf(f, "the ear: %.2f m from the head, %.2f m from the camera (%.1f m behind) -- %s\n", dh, dc,
                         g_cam_dist_now, dh < 0.05f && (g_cam_dist_now < 0.5f || dc > 0.5f) ? "PASS, at the head"
                                                                                              : "FAIL -- not at the head");
            // The space round the ear (phase 3), through the window's own
            // functions: the room the rays find, and occlusion against
            // the real ground -- a point 12 m under the feet is behind
            // the whole hill, one 6 m straight up is behind nothing.
            {
                const RoomProbe rp = room_probe();
                const float deep[3] = {g_feet[0] + 3.0f, g_feet[1] - 12.0f, g_feet[2]};
                const float sky[3] = {ear[0], ear[1] + 6.0f, ear[2]};
                const int od = sound_occlusion(ear, deep), os = sound_occlusion(ear, sky);
                const bool ok = od == 2 && os == 0 && !rp.under && rp.env.wet < 0.15f;
                std::fprintf(f, "the space round the ear: %.0f%% of rays came back, %.1f m on average; reverb %.2f "
                                "(room %.2f); under water %s; behind the ground below: %d, the sky above: %d -- %s\n",
                             100.0f * rp.enclosure, rp.mean_m, rp.env.wet, rp.env.room, rp.under ? "yes" : "no", od, os,
                             ok ? "PASS" : "FAIL");
            }
            const AmbienceProbe a = ambience_probe(true);
            const engine::audio::AmbienceInput& ai = a.in;
            const bool ok = ai.wind > 0.0f && ai.open > 0.3f;
            std::string scapes;
            for (size_t i = 0; i < a.scape.size() && i < g_audio_table.loops.size(); ++i)
                if (a.scape[i] > 0.0f) {
                    char sb[96];
                    std::snprintf(sb, sizeof sb, " %s %.2f", g_audio_table.loops[i].id.c_str(), a.scape[i]);
                    scapes += sb;
                }
            if (scapes.empty()) scapes = " none";
            std::fprintf(f, "ambience: wind %.1f m/s at the ear (gust %.2f), rain %.2f, open %.2f, roof %.0f, "
                            "%d trees within 18 m, shore %s (Hs %.1f m, surf %.2f, breakers every %.1f s), %d fires, the biome's own:%s; %s\n",
                         ai.wind, ai.gust, ai.rain, ai.open, ai.roof, a.trees,
                         a.shore_m < 0.0f ? "none near" : (std::to_string(int(a.shore_m)) + " m off").c_str(),
                         a.sea_hs, ai.surf, ai.swell_s, a.fires, scapes.c_str(), ok ? "PASS" : "FAIL -- the beds would hear no wind outdoors");
        }
        std::fprintf(f, "character: %s; camera %.1f m behind (wanted %.1f)%s; speed %.2f m/s, gait phase %.2f, "
                        "run %.2f, planted-foot drop %.3f m\n",
                     (g_renderer.character().note() + "; " +
                      (g_anim.clips() ? g_anim_lib.note : std::string("procedural gait"))).c_str(),
                     g_cam_dist_now, g_cam_dist,
                     first_person() ? ", first person" : "", g_char_speed, g_anim.phase(), g_anim.run_blend(),
                     g_anim.foot_drop());
        std::fprintf(f, "canopy map: %s, %llu builds, %u trees in the last\n",
                     g_renderer.canopy() ? "on" : "off", g_renderer.canopy_builds(), g_renderer.canopy_trees());
        // Jolt cannot tell "in the air" from "that chunk has not arrived":
        // in both cases nothing is underneath. One number, not two labels
        // for the same count.
        std::fprintf(f, "frames with nothing underneath: %llu\n", airborne);
        (void)waiting;
        std::fprintf(f, "settled frames judged: %llu\n", settled_frames);
        std::fprintf(f, "feet vs the field: max %.4f m, mean %.4f m\n",
                     resid_max, settled_frames ? resid_sum / double(settled_frames) : 0.0);
        std::fprintf(f, "  of which sinking INTO the ground: max %.4f m\n", sink_max);
        std::fprintf(f, "  hovering above it: max %.4f m\n", hover_max);
        std::fprintf(f, "  beyond what the capsule radius explains on that slope:"
                        " max %.4f m, mean %.4f m\n",
                     excess_max, settled_frames ? excess_sum / double(settled_frames) : 0.0);
        std::fprintf(f, "frames on a slope too steep to stand on: %llu\n", steep_frames);
        std::fprintf(f, "frames in the sea: wading %llu, swimming %llu\n",
                     wet_wading, wet_swimming);
        std::fprintf(f, "worst single-frame vertical step: %.4f m\n", worst_step);
        std::fprintf(f, "static bodies in the physics world: %zu\n",
                     g_physics.body_count());
        std::fprintf(f, "chunks classified: %llu, needing a mesh shape: %llu (%.1f%%)\n",
                     st.chunks_classified, st.chunks_needing_mesh,
                     st.chunks_classified
                         ? 100.0 * double(st.chunks_needing_mesh) /
                               double(st.chunks_classified)
                         : 0.0);
        for (int L = 0; L < 8; ++L) {
            if (!lod_frames[L]) continue;
            std::fprintf(f, "  standing on LOD %d: %llu frames, residual max %.4f mean %.4f\n",
                         L, lod_frames[L], lod_max[L],
                         lod_resid[L] / double(lod_frames[L]));
        }
        std::fprintf(f, "height readback latency: %u frames\n",
                     st.readback_latency_frames);
        std::fclose(f);
    }

    // Where the walk ended up, through the third-person camera as it was
    // on the last frame: the character mid-stride, and the ground.
    {
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        g_renderer.set_mode(engine::Mode::Mesh);
        std::string err;
        g_renderer.capture(v, "build/b4_walk.bmp", err);
    }
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

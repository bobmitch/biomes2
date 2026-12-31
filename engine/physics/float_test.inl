int run_float_test(const engine::TestRun& args) {
    const std::string& hl = args.hl;
    // --float-test (ADR-026 phase 0): WHAT FLOATS. Rigid bodies fell
    // through the sea as if it were air; physics now buoys every dynamic
    // body through Jolt's exact submerged volume against the swimmer's
    // own sea. Over deep water near the spawn this drops one of each kind
    // of thing a player sees go in -- a length of felled trunk, loot of
    // every drop shape, gore of every kind, a carcass, and the player --
    // and asserts each ends where its material says: wood, wool and a
    // carcass afloat, meat sinking slowly, stone on the bed. Then the
    // MUTANT: buoyancy off, and a log must go to the bottom, or the
    // floating checks were measuring something else.
    FILE* f = std::fopen("build/float_test.txt", "w");
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    auto fmt = [](const char* tx, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
        char buf[512];
        std::snprintf(buf, sizeof buf, tx, a, b, c, d);
        return std::string(buf);
    };
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.params().sea_level;
    // Deep, level water: 5-12 m under the middle and more than 4 m
    // under a ring 10 m round it, nearest the spawn.
    float wx = 0.0f, wz = 0.0f;
    bool found = false;
    for (float r = 20.0f; r < 3000.0f && !found; r += 8.0f) {
        const int n = (std::max)(8, int(6.2831853f * r / 8.0f));
        for (int a = 0; a < n && !found; ++a) {
            const float x = g_spawn.x + r * std::sin(6.2831853f * float(a) / float(n));
            const float z = g_spawn.z + r * std::cos(6.2831853f * float(a) / float(n));
            const float d = sea - wg.height(x, z);
            if (d < 5.0f || d > 12.0f) continue;
            bool ok = true;
            for (int q = 0; q < 8 && ok; ++q) {
                const float qa = 6.2831853f * float(q) / 8.0f;
                ok = sea - wg.height(x + 10.0f * std::sin(qa), z + 10.0f * std::cos(qa)) > 4.0f;
            }
            if (ok) { wx = x; wz = z; found = true; }
        }
    }
    check(found, "deep, level water near the spawn");
    if (found) {
        const float bed = wg.height(wx, wz);
        // The weather is whatever this hour's is (0.71 once, near a storm), and the checks
        // are of what floats, in an ordinary sea. --sea-state is a storm's.
        if (hl.find("--sea-state") == std::string::npos) g_world.set_sea_state(0.3f);
        std::fprintf(f, "the water: (%.1f, %.1f), %.1f m from the spawn, %.1f m deep\n", wx, wz,
                     std::sqrt((wx - g_spawn.x) * (wx - g_spawn.x) + (wz - g_spawn.z) * (wz - g_spawn.z)),
                     sea - bed);
        g_renderer.set_vsync(false);
        engine::Drops& D = g_world.drops();
        double t = 0.0, game_s = g_world.game_time();
        const float dt = 1.0f / 60.0f;
        g_camera.x = wx - 9.0f; g_camera.y = sea + 3.5f; g_camera.z = wz;
        g_camera.yaw = std::atan2(9.0f, 0.0f);
        g_camera.pitch = -0.32f;
        // The player waits on dry land at the spawn until everything is
        // dropped, then goes in too (well away from the rest).
        g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
        int frame = 0;
        uint32_t log_trace = 0;
        FILE* g_float_trace = std::getenv("BIOMES_FLOAT_TRACE") ? std::fopen("build/float_trace.txt", "w") : nullptr;
        auto step = [&](bool draw) {
            sync_physics_terrain();
            sync_sea(float(t));
            g_physics.update(dt, 0.0f, 0.0f, false, 0.0f);
            D.update(dt, game_s);
            water_frame(dt);
            if (g_float_trace && log_trace) {
                float lp[3], lr[4];
                bool la_ = true;
                g_physics.body_pose(log_trace, lp, lr, la_);
                float h = 0, dx, dz, ox, oz;
                g_renderer.wakes().sample(lp[0], lp[2], h, dx, dz);
                const float od = g_renderer.wakes().own_dent(lp[0], lp[2],
                    engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveProp, log_trace), false, ox, oz);
                float P = 0.0f;
                for (const auto& s : g_wake_sources)
                    if (s.owner == engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveProp, log_trace)) P = s.pressure_m;
                const float g = wg.height(lp[0], lp[2]);
                std::fprintf(g_float_trace, "%.3f %.4f %.4f %.4f %.4f %d %d\n", t,
                             lp[1] - (sea + ww_sea_at(lp[0], lp[2], float(t), g_world.sea(), g_world.swash(), sea - g, g - lp[1])),
                             h, od, P, int(g_wake_physics), int(g_wake_self));
            }
            if (draw || (frame % 8) == 0) {
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, float(t), v);
                g_renderer.render(v);
            }
            ++frame;
            t += dt;
            game_s += dt;
        };
        // The bed streams in under the camera before anything is dropped
        // (a sinking thing with no bed under it falls for ever).
        for (int i = 0; i < 300; ++i) step(true);
        float probe_n[3];
        const float down[3] = {0.0f, -1.0f, 0.0f};
        const float from[3] = {wx, sea + 2.0f, wz};
        const float hit = g_physics.static_ray(from, down, 40.0f, probe_n);
        check(hit > 0.0f && hit < 40.0f, fmt("the bed is in physics under the water (%.2f m under the ray's start)", hit));
        // Where each starts: 2.4 m apart along z, 1.2 m over the water.
        auto at = [&](int k, float out[3]) {
            out[0] = wx + 1.5f; out[1] = sea + 1.2f; out[2] = wz - 8.4f + 2.4f * float(k);
        };
        const float still[3] = {0, 0, 0}, spin0[3] = {0, 0, 0};
        float p[3];
        uint64_t enter0 = g_water_tally.enter;
        const uint64_t chars0 = g_water_tally.characters;
        at(0, p);
        const float ident[4] = {0, 0, 0, 1};
        const float la[3] = {-1.0f, 0.0f, 0.0f}, lb[3] = {1.0f, 0.0f, 0.0f};
        const float log_r = 0.18f;
        const uint32_t log = g_physics.add_piece(p, ident, log_r, la, lb, still, spin0, false);
        log_trace = log;
        struct Thrown { const char* what; uint32_t id; int expect; };   // expect: 1 floats, -1 sinks to the bed, 0 sinks slowly
        std::vector<Thrown> th;
        const char* items[4] = {"wood", "wool", "raw_mutton", "stone"};
        const int expect_item[4] = {1, 1, 0, -1};
        for (int k = 0; k < 4; ++k) {
            at(1 + k, p);
            const uint32_t id = D.throw_out(items[k], 1, p, still, spin0, game_s);
            th.push_back({items[k], id, expect_item[k]});
        }
        const char* gib_name[4] = {"gib: meat", "gib: bone", "gib: fleece", "gib: pebble"};
        const int expect_gib[4] = {0, -1, 1, -1};
        const float grey[3] = {0.6f, 0.4f, 0.4f};
        for (int k = 0; k < 4; ++k) {
            at(5 + k, p);
            const uint32_t id = D.throw_gib(k, k == 3 ? 0.09f : 0.16f, grey, p, still, spin0, 120.0f);
            th.push_back({gib_name[k], id, expect_gib[k]});
        }
        // A carcass: three parts, a body and two limbs, at water's 1000
        // in physics and floated at the data's carcass density.
        engine::PhysicsWorld::RagdollPart parts[3];
        at(9, p);
        for (int k = 0; k < 3; ++k) {
            parts[k].parent = k - 1;
            parts[k].pos[0] = p[0] + 0.5f * float(k); parts[k].pos[1] = p[1]; parts[k].pos[2] = p[2];
            parts[k].rot[0] = 0.0f; parts[k].rot[1] = 0.0f; parts[k].rot[2] = 0.7071068f; parts[k].rot[3] = 0.7071068f;
            parts[k].half = 0.12f;
            parts[k].radius = k == 0 ? 0.22f : 0.08f;
            parts[k].joint[0] = p[0] + 0.5f * float(k) - 0.25f; parts[k].joint[1] = p[1]; parts[k].joint[2] = p[2];
            parts[k].twist[0] = 1.0f; parts[k].twist[1] = 0.0f; parts[k].twist[2] = 0.0f;
        }
        const uint32_t rag = g_physics.add_ragdoll(parts, 3, 1000.0f, still);
        g_physics.place_character(wx + 4.0f, sea + 3.0f, wz - 7.0f);
        g_physics.set_ragdoll_float_density(rag, g_items.buoyancy.carcass_kg_m3);
        check(log && rag, "a length of trunk and a carcass are in physics");

        // The sea's trains alone, and the water as a body floats on it:
        // the trains plus the wakes (phase 4) with every body's own dent
        // taken out. Every splash nearby sends waves past the trunk.
        auto trains = [&](float x, float z, float y) {
            const float g = wg.height(x, z);
            return sea + ww_sea_at(x, z, float(t), g_world.sea(), g_world.swash(), sea - g, g - y);
        };
        auto surface = [&](float x, float z, float y) {
            float h = 0.0f, dx, dz;
            g_renderer.wakes().sample(x, z, h, dx, dz);
            return trains(x, z, y) + h - g_renderer.wakes().own_dent(x, z, ~0ull, false, dx, dz);
        };
        auto find = [&](uint32_t id) -> const engine::Drops::Drop* {
            for (const engine::Drops::Drop& d : D.drops()) if (d.id == id) return &d;
            return nullptr;
        };
        // Each thing's fastest sinking once wholly under (m/s): meat
        // falls through water at its terminal speed, not g's.
        std::vector<float> sink(th.size(), 0.0f), prev_y(th.size(), 0.0f);
        for (size_t k = 0; k < th.size(); ++k) if (const engine::Drops::Drop* d = find(th[k].id)) prev_y[k] = d->pos[1];
        float log_lo = 1e9f, log_hi = -1e9f;
        const auto t_drop = t;
        const SplashTally sp0 = g_splash_tally;
        bool splash_shot = false;
        while (t - t_drop < 25.0) {
            step(false);
            // The splash as they go in (ADR-026 phase 2): a still a moment
            // after the first of them meets the water.
            if (!splash_shot && t - t_drop > 0.62) {
                splash_shot = true;
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, float(t), v);
                std::string err;
                check(g_renderer.capture(v, "build/float_splash.bmp", err), "build/float_splash.bmp " + err);
            }
            for (size_t k = 0; k < th.size(); ++k) {
                const engine::Drops::Drop* d = find(th[k].id);
                if (!d) continue;
                const float s = surface(d->pos[0], d->pos[2], d->pos[1]);
                if (d->pos[1] < s - 0.5f && d->pos[1] > bed + 0.5f)
                    sink[k] = (std::max)(sink[k], (prev_y[k] - d->pos[1]) / dt);
                prev_y[k] = d->pos[1];
            }
            if (t - t_drop > 15.0) {   // after it has settled into the water
                float lp[3], lr[4];
                bool la_ = true;
                g_physics.body_pose(log, lp, lr, la_);
                const float off = lp[1] - surface(lp[0], lp[2], lp[1]);
                log_lo = (std::min)(log_lo, off);
                log_hi = (std::max)(log_hi, off);
            }
        }
        // The still: what is afloat in front of the camera.
        {
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, float(t), v);
            std::string err;
            check(g_renderer.capture(v, "build/float_test.bmp", err), "build/float_test.bmp " + err);
        }
        std::fprintf(f, "\nafter 25 s (the sea's state %.2f):\n", double(g_world.sea_state()));
        float lp[3], lr[4];
        bool lact = true;
        g_physics.body_pose(log, lp, lr, lact);
        std::fprintf(f, "  trunk (r %.2f m, 650 kg/m^3): its axis %.2f to %.2f m from the surface over the last 10 s, "
                        "in the water %s\n", double(log_r), double(log_lo), double(log_hi),
                     g_physics.in_water(log) ? "yes" : "no");
        check(log_lo > -log_r && log_hi < 0.5f * log_r,
              fmt("the trunk FLOATS: its axis between %.2f and %.2f m off the surface (inside -r .. r/2)", log_lo, log_hi));
        for (size_t k = 0; k < th.size(); ++k) {
            const engine::Drops::Drop* d = find(th[k].id);
            if (!d) { check(false, std::string(th[k].what) + ": still in the world"); continue; }
            const float s = surface(d->pos[0], d->pos[2], d->pos[1]);
            // The bed they lie on: layer 6 lifts the real one off the 2.5D height
            // (1.2 m of it at v52's site), and that is what physics has.
            const float ground = g_world.ground_below(d->pos[0], d->pos[2], sea);
            std::fprintf(f, "  %-12s %.2f m off the surface, %.2f m over the bed, %s, sank at %.2f m/s at most\n",
                         th[k].what, double(d->pos[1] - s), double(d->pos[1] - ground),
                         d->flying ? "a body (afloat or in the water)" : "settled", double(sink[k]));
            if (th[k].expect == 1)
                check(d->pos[1] > s - 0.35f && d->pos[1] < s + 0.35f && d->flying,
                      fmt((std::string(th[k].what) + " FLOATS (%.2f m off the surface) and keeps its body").c_str(),
                          d->pos[1] - s));
            else if (th[k].expect == -1)
                check(d->pos[1] < ground + 0.6f && (!d->flying || d->gib),
                      fmt((std::string(th[k].what) + " SINKS to the bed (%.2f m over it) and settles there").c_str(),
                          d->pos[1] - ground));
            else
                check(d->pos[1] < ground + 0.6f && (!d->flying || d->gib) && sink[k] > 0.05f && sink[k] < 1.5f,
                      fmt((std::string(th[k].what) + " sinks SLOWLY (%.2f m/s at most, 0.05..1.5) to the bed "
                           "(%.2f m over it) and settles there, not half way down").c_str(),
                          sink[k], d->pos[1] - ground));
        }
        {
            float cy = 0.0f, cx = 0.0f, cz = 0.0f;
            const int np = g_physics.ragdoll_parts(rag);
            for (int k = 0; k < np; ++k) {
                float pp[3], pr[4];
                g_physics.ragdoll_pose(rag, k, pp, pr);
                if (k == 0) { cx = pp[0]; cy = pp[1]; cz = pp[2]; }
            }
            const float off = cy - surface(cx, cz, cy);
            std::fprintf(f, "  carcass: its body %.2f m off the surface\n", double(off));
            check(off > -0.4f && off < 0.15f, fmt("the carcass FLOATS LOW (%.2f m off the surface)", off));
        }
        const uint64_t entered = g_water_tally.enter - enter0;
        std::fprintf(f, "  water events: %llu went in (%llu characters)\n", (unsigned long long)entered,
                     (unsigned long long)(g_water_tally.characters - chars0));
        check(entered >= 12, fmt("every one of the 12 bodies (and the carcass's parts) was reported going in: %.0f", double(entered)));
        check(g_water_tally.characters > chars0, "the player falling in was reported going in");
        // SPLASHES (ADR-026 phase 2): what went in threw water up and was
        // heard -- the heavy ones a splash, the small ones a plop.
        {
            const uint64_t bursts = g_splash_tally.bursts - sp0.bursts, plops = g_splash_tally.plops - sp0.plops;
            std::fprintf(f, "  splashes: %llu bursts, %llu plops\n", (unsigned long long)bursts, (unsigned long long)plops);
            check(bursts >= 2 && plops >= 2,
                  fmt("what went in splashed: %.0f bursts (the trunk, the carcass, the player), %.0f plops (the light things)",
                      double(bursts), double(plops)));
        }
        // THE SEA ENDS A FALLING PARTICLE (particles.hlsl): splash drops
        // thrown straight down from 2 m over the water must be gone 0.8 s
        // later. Without the sea they would still be sinking towards the
        // bed, 5.7 m down.
        {
            g_renderer.set_particle_readback(true);
            const float above[3] = {wx - 4.0f, sea + 2.0f, wz + 6.0f};
            const float downv[3] = {0.0f, -1.0f, 0.0f};
            const int thrown = g_renderer.emit_particles("splash", above, downv, 0.1f, 1.0f, 40);
            const auto t_e = t;
            while (t - t_e < 0.8) step(true);
            g_renderer.flush();
            unsigned pn = 0;
            const engine::Particles::Readback* pool = g_renderer.particle_pool(pn);
            const int sk = g_renderer.particle_kind_index("splash");
            int below = 0, alive = 0;
            if (pool && sk >= 0) {
                for (unsigned i = 0; i < pn; ++i) {
                    if (pool[i].life <= 0.0f || int(pool[i].kind & 0xFFFFu) != sk) continue;
                    ++alive;
                    if (pool[i].pos[1] < sea - 0.1f) ++below;
                }
            }
            g_renderer.set_particle_readback(false);
            std::fprintf(f, "  the sea and particles: %d drops thrown down at it, %d alive 0.8 s later, %d of them under it\n",
                         thrown, alive, below);
            check(pool != nullptr && thrown >= 30 && below == 0,
                  fmt("drops thrown down at the sea end at its surface (%.0f thrown, %.0f under it 0.8 s later)",
                      double(thrown), double(below)));
        }

        // PHASE 4: THE WAKES FLOAT IT. The trunk lies in calm water,
        // pressing its own dent into the wake field (wake_sources_frame);
        // it must sit where it sat with the wakes left out of physics --
        // nothing floats on its own dent -- and the MUTANT that does
        // (g_wake_self off) must sink into it. Then a raft-sized hull is
        // driven past 5 m off at 2.5 m/s, and the trunk must rise and fall
        // on its wake where, with the wakes left out, it lies still.
        {
            auto settle_mean = [&](double secs) {
                double sum = 0.0;
                int n = 0;
                const auto t0 = t;
                while (t - t0 < secs) {
                    step(false);
                    if (t - t0 > secs * 0.5) {
                        float lp4[3], lr4[4];
                        bool a4 = true;
                        g_physics.body_pose(log, lp4, lr4, a4);
                        sum += lp4[1] - trains(lp4[0], lp4[2], lp4[1]);
                        ++n;
                    }
                }
                return n ? sum / n : 0.0;
            };
            g_wake_physics = false;
            const double rest_off = settle_mean(6.0);
            g_wake_physics = true;
            const double rest_on = settle_mean(8.0);
            g_wake_self = false;
            const double rest_mut = settle_mean(8.0);
            g_wake_self = true;
            const double rest_back = settle_mean(8.0);
            std::fprintf(f, "\nphase 4, a trunk at rest: its axis %.3f m off the sea with the wakes out of physics, "
                            "%.3f with them in, %.3f floating on its own dent too (the mutant), %.3f back\n",
                         rest_off, rest_on, rest_mut, rest_back);
            check(std::fabs(rest_on - rest_off) < 0.03,
                  fmt("a floating trunk does not sink into its own dent (%.3f m against %.3f)", rest_on, rest_off));
            check(rest_mut < rest_off - 0.03,
                  fmt("... and the mutant that floats on it does (%.3f m against %.3f)", rest_mut, rest_off));
            // The pass.
            float lp0[3], lr0[4];
            bool a0 = true;
            g_physics.body_pose(log, lp0, lr0, a0);
            auto pass = [&](bool wakes_in) {
                g_wake_physics = wakes_in;
                float lo = 1e9f, hi = -1e9f;
                engine::Wakes::Source hull;
                hull.along = 1.5f;
                hull.across = 0.75f;
                hull.heading[0] = 0.0f; hull.heading[1] = 1.0f;
                hull.pressure_m = 0.25f;
                hull.owner = 0x7FFFFFFFull;
                const auto t0 = t;
                while (t - t0 < 30.0) {
                    hull.x = lp0[0] + 5.0f;
                    hull.z = lp0[2] - 35.0f + 2.5f * float(t - t0);
                    g_extra_wake_sources.assign(1, hull);
                    step(false);
                    float lp4[3], lr4[4];
                    bool a4 = true;
                    g_physics.body_pose(log, lp4, lr4, a4);
                    const float off = lp4[1] - trains(lp4[0], lp4[2], lp4[1]);
                    lo = (std::min)(lo, off);
                    hi = (std::max)(hi, off);
                }
                g_extra_wake_sources.clear();
                settle_mean(6.0);   // the wake dies down before the next
                g_wake_physics = true;
                return hi - lo;
            };
            const float ride = pass(true);
            const float still_ride = pass(false);
            std::fprintf(f, "phase 4, a hull's wake passing 5 m off: the trunk rises and falls %.3f m against the "
                            "sea's trains, %.3f m with the wakes out of physics\n", ride, still_ride);
            check(ride > 0.02f && ride > 2.0f * still_ride,
                  fmt("a floating trunk RIDES a passing wake (%.3f m of heave against %.3f without)", ride, still_ride));
        }

        // THE MUTANT: buoyancy off, and a fresh log must go to the bottom.
        engine::PhysicsWorld::Buoyancy b0 = g_physics.buoyancy();
        engine::PhysicsWorld::Buoyancy boff = b0;
        boff.on = false;
        g_physics.set_buoyancy(boff);
        at(11, p);
        const uint32_t sinker = g_physics.add_piece(p, ident, log_r, la, lb, still, spin0, false);
        const auto t_m = t;
        while (t - t_m < 6.0) step(false);
        float sp[3], sr[4];
        bool sa = true;
        g_physics.body_pose(sinker, sp, sr, sa);
        const float under = g_world.ground_below(sp[0], sp[2], sea);
        std::fprintf(f, "\nthe mutant (no buoyancy): a trunk %.2f m over the bed after 6 s\n", double(sp[1] - under));
        check(sp[1] < under + 0.6f, fmt("with buoyancy off the same trunk goes to the bottom (%.2f m over the bed)", sp[1] - under));
        g_physics.set_buoyancy(b0);
        g_physics.remove_body(sinker);

        // What it costs: the floating step itself, timed with every body
        // in the water against the same with buoyancy off.
        auto time_steps = [&](bool on) {
            engine::PhysicsWorld::Buoyancy bb = b0;
            bb.on = on;
            g_physics.set_buoyancy(bb);
            const auto c0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 120; ++i) {
                sync_sea(float(t));
                g_physics.update(dt, 0.0f, 0.0f, false, 0.0f);
                t += dt;
            }
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count() / 120.0;
        };
        const double on_ms = time_steps(true);
        const size_t wet_n = g_physics.bodies_in_water();
        const double off_ms = time_steps(false);
        g_physics.set_buoyancy(b0);
        std::fprintf(f, "\ncost: a physics step %.3f ms with %zu bodies in the water, %.3f ms with buoyancy off\n",
                     on_ms, wet_n, off_ms);
    }
    std::fprintf(f, fails ? "\nFAILED: %d failed\n" : "\nALL PASSED: %d failed\n", fails);
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return fails;
}

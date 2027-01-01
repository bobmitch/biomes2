// --smoke-test (docs/adr-014 phase 1): SMOKE RISES AND DRIFTS, and the
// fire's own lumens say how much of it there is.
//
// ASSERT ON POSITIONS, NOT ON PIXELS. This is Layer D's most expensive
// lesson carried in rather than rediscovered -- the ADR states it as the
// rule for phases 1 to 3 -- and the smoke emitter was first checked with a
// pixel count anyway, which is worth nothing: two captures of a
// ground-level wood differ on 14,755 pixels by over 32 levels with the
// layer DEAD, against 16,196 with a plume in frame.
//
// FOUR LIGHTS AT ONCE, which is what makes this cheap: one eight-second run
// answers every question, because each light is its own subject and the
// elements are attributed to the nearest one ACROSS THE WIND. Two campfires
// a hundred and twenty metres apart are the GUST pair; a torch and a STEADY light
// are the other two.

// Level ground near the start for section 6's ramp and tunnel, its floor clear of
// the sea: (x, z) is where the ramp meets the tunnel, and both run along z.
bool smoke_tunnel_site(float& x, float& z) {
    const engine::SeedGround& wg = g_world.ground();
    for (int ring = 0; ring <= 40; ++ring)
        for (int k = -ring; k <= ring; ++k)
            for (int side = 0; side < 4; ++side) {
                const float a = 8.0f * float(k), b = 8.0f * float(ring);
                const float sx = g_spawn.x + (side < 2 ? a : side == 2 ? b : -b);
                const float sz = g_spawn.z + (side == 0 ? b : side == 1 ? -b : a);
                const float h0 = wg.height(sx, sz);
                bool ok = h0 > 8.0f;
                for (int i = -14; ok && i <= 10; i += 2)
                    for (int j = -4; ok && j <= 4; j += 4)
                        ok = std::fabs(wg.height(sx + float(j), sz + float(i)) - h0) < 0.75f;
                if (!ok) continue;
                x = sx;
                z = sz;
                return true;
            }
    return false;
}

int run_smoke_test(const engine::TestRun&) {
    std::remove("build/smoke_test.txt");
    FILE* f = std::fopen("build/smoke_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        std::fprintf(f, "  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) ++fails;
    };
    std::fprintf(f, "--smoke-test: smoke off a fire (docs/adr-014 phase 1),\n"
                    "drawn by ADR-013's translucent layer. Measured on POSITIONS.\n\n");

    // --- the table ---------------------------------------------------------
    const int kind = g_renderer.particle_kind_index("smoke");
    check(kind >= 0, "particles.json has a `smoke` row");
    if (kind < 0) { std::fclose(f); return 1; }
    // The row itself, so every expectation below is the TABLE's and not a
    // number typed twice. `tau` is the drag time constant.
    const engine::particles::ParticleKind& row = g_renderer.particles().table().kinds[size_t(kind)];
    const float tau = row.drag > 1e-4f ? 1.0f / row.drag : 1.0f;
    check(row.buoyant && row.drag_on && row.wind && !row.gravity,
          "...with buoyancy, drag and wind on it, and no gravity");

    // THE WEATHER IS PINNED. The plume's drift is the measurement, so a
    // wind that wandered would be measuring the weather -- and the gust
    // check needs a gust to exist at all, which `set_storm` guarantees
    // (gust is 0.3 + 0.35 x storm) where a bare `set_wind` leaves the storm
    // dial automatic.
    g_world.weather().set_storm(0.55f);
    g_world.weather().set_heading(0.0f);
    g_renderer.set_clouds(false);
    g_renderer.set_particle_readback(true);

    // Stand at the spawn, a little up, and let the world settle round it.
    const engine::SeedGround& wg = g_world.ground();
    g_walk = false;
    g_camera.x = g_spawn.x;
    g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 3.0f;
    g_camera.yaw = 0.0f;
    g_camera.pitch = 0.0f;
    float tt = 0.0f;
    auto frame = [&](float dt) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        tt += dt;
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tt, v);
        g_renderer.render(v);
    };
    for (int i = 0; i < 120; ++i) frame(0.0f);

    // --- the four subjects -------------------------------------------------
    // IN A ROW ACROSS THE WIND, sixty metres between them and inside
    // smoke_frame's own 140 m reach: a plume goes seventy metres downwind in an
    // element's life and stays within a metre of its own line, so whose it is
    // is a question of the line alone. Round the camera, the fire upwind blew
    // over the others and its smoke was counted as theirs.
    struct Site { const char* name; float p[3]; float lumens; float flicker; int live = 0; unsigned id = 0; };
    const float R = 60.0f;
    Site site[4] = {
        {"campfire A", {g_camera.x, 0, g_camera.z - 0.5f * R}, 1500.0f, 1.0f},
        {"campfire B", {g_camera.x, 0, g_camera.z + 1.5f * R}, 1500.0f, 1.0f},
        {"torch",      {g_camera.x, 0, g_camera.z + 0.5f * R}, 200.0f,  1.0f},
        {"steady",     {g_camera.x, 0, g_camera.z - 1.5f * R}, 1500.0f, 0.0f},
    };
    g_renderer.clear_lights();
    for (Site& s : site) {
        s.p[1] = (std::max)(0.0f, wg.height(s.p[0], s.p[2])) + 0.6f;
        engine::LocalLight l = engine::make_campfire();
        l.pos[0] = s.p[0]; l.pos[1] = s.p[1]; l.pos[2] = s.p[2];
        l.lumens = s.lumens;
        l.flicker = s.flicker;
        l.shadow = false;          // the subject is the smoke, not the light
        s.id = g_renderer.add_light(l);
    }
    std::map<unsigned, int> tally;
    g_smoke_tally = &tally;

    // --- eight seconds of it ----------------------------------------------
    // And the GUST FIELD sampled where each fire stands, every frame, from
    // the SAME weather state the particles are given -- so what is compared
    // with the plumes is the function the grass bends in, not a model of it.
    const float kDt = 1.0f / 30.0f;
    const int kSteps = 900;        // 30 s: the rate check's sample size
    double gsum[4] = {0, 0, 0, 0};
    int gn = 0;
    for (int i = 0; i < kSteps; ++i) {
        smoke_frame(kDt);
        frame(kDt);
        const engine::WeatherState& w = g_world.weather_state();
        for (int s = 0; s < 4; ++s)
            gsum[s] += double(wind_gust_at(site[s].p[0], site[s].p[2], w.wind_dir[0], w.wind_dir[1],
                                           w.gust, w.drift[0], w.drift[1], float(g_world.weather_time())));
        ++gn;
    }
    const engine::WeatherState& w = g_world.weather_state();
    std::fprintf(f, "weather: wind %.1f m/s heading (%.2f, %.2f), gustiness %.2f\n",
                 w.wind_speed, w.wind_dir[0], w.wind_dir[1], w.gust);

    // --- what the pool holds ----------------------------------------------
    unsigned pool_n = 0;
    const engine::Particles::Readback* P = g_renderer.particle_pool(pool_n);
    check(P != nullptr, "the pool came back");
    if (!P) { std::fclose(f); return fails; }

    double rise[4] = {0, 0, 0, 0}, along[4] = {0, 0, 0, 0}, size_sum[4] = {0, 0, 0, 0};
    float top[4] = {0, 0, 0, 0};
    // THE ARITHMETIC THE ROW ACTUALLY ASKS FOR. ADR-014 phase 1 says the
    // positions are "asserted against the buoyancy-and-wind arithmetic",
    // and until now only the WIND half was: the gust check compares two
    // plumes' drift with `wind_gust_at`'s own prediction, while buoyancy
    // got a bare "it rises more than a metre", which is a direction and
    // not a number.
    //
    // Both terms have closed forms, because the integration is linear:
    //   vel += (air - vel) * drag * dt   and   vel.y += buoyancy * dt
    // with `air` horizontal, so the VERTICAL relaxes to buoyancy / drag
    // and the HORIZONTAL relaxes to the air's own speed where it stands.
    // 1/drag is the time constant; past three of them an element is
    // within 5% of both, so only elements older than that are counted.
    double vy_sum = 0.0, vh_err = 0.0, vh_want = 0.0, vh_err_mean = 0.0;
    int settled = 0, strays = 0, becalmed = 0;
    for (unsigned i = 0; i < pool_n; ++i) {
        if (P[i].life <= 0.0f || int(P[i].kind & 0xffffu) != kind) continue;
        // The fire whose line downwind it is on owns it.
        int best = -1; float bd = 1e30f;
        for (int s = 0; s < 4; ++s) {
            const float d = std::fabs((P[i].pos[2] - site[s].p[2]) * w.wind_dir[0] -
                                      (P[i].pos[0] - site[s].p[0]) * w.wind_dir[1]);
            if (d < bd) { bd = d; best = s; }
        }
        if (best < 0 || bd > 15.0f) { ++strays; continue; }
        Site& s = site[best];
        ++s.live;
        const float dy = P[i].pos[1] - s.p[1];
        rise[best] += double(dy);
        if (dy > top[best]) top[best] = dy;
        along[best] += double((P[i].pos[0] - s.p[0]) * w.wind_dir[0] +
                              (P[i].pos[2] - s.p[2]) * w.wind_dir[1]);
        size_sum[best] += double(P[i].size);
        // ...and, for the settled ones, what their VELOCITY should be.
        // The wind is evaluated at THIS element's own position, not at its
        // fire: it has drifted tens of metres by now and the gust field
        // varies over ninety, so comparing it with the fire's own gust
        // would be measuring the field's variation and calling it error.
        if (P[i].life0 - P[i].life > 3.0f * tau) {
            ++settled;
            vy_sum += double(P[i].vel[1]);
            const float g = wind_gust_at(P[i].pos[0], P[i].pos[2], w.wind_dir[0], w.wind_dir[1],
                                         w.gust, w.drift[0], w.drift[1],
                                         float(g_world.weather_time()));
            const double want = double(w.wind_speed) * double(g);
            const double got = std::sqrt(double(P[i].vel[0]) * double(P[i].vel[0]) +
                                         double(P[i].vel[2]) * double(P[i].vel[2]));
            vh_want += want;
            if (got < 0.5 * want) ++becalmed;
            vh_err += std::fabs(got - want);
            // ...AND AGAINST THE MEAN WIND, which is the mutant written
            // into the measurement rather than run as a separate binary:
            // if the particles followed the weather's mean instead of the
            // gust field at their own position, THIS error would be the
            // small one. Asserting the ratio is what makes the check about
            // the shared field and not about "it drifts roughly right".
            vh_err_mean += std::fabs(got - double(w.wind_speed));
        }
    }
    for (int s = 0; s < 4; ++s) {
        const int n = site[s].live;
        std::fprintf(f, "%-11s %4.0f lm flicker %.2f: %3d live, mean rise %5.2f m (top %5.2f), "
                        "downwind %6.2f m, mean size %4.2f m; gust here %.2f\n",
                     site[s].name, site[s].lumens, site[s].flicker, n,
                     n ? rise[s] / n : 0.0, double(top[s]), n ? along[s] / n : 0.0,
                     n ? size_sum[s] / n : 0.0, gn ? gsum[s] / gn : 0.0);
    }

    // --- 0. THE ROW'S OWN ARITHMETIC (ADR-014 phase 1) ---------------------
    // Terminal rise is buoyancy / drag exactly, and terminal drift is the
    // air's own speed exactly, because the integration is linear and the
    // air has no vertical component. Nothing here is a fitted constant:
    // both come out of particles.json, so retuning the row moves the
    // expectation with it and this check cannot go stale.
    {
        const double want_vy = double(row.buoyancy) / double(row.drag);
        const double got_vy = settled ? vy_sum / double(settled) : 0.0;
        const double mean_err = settled ? vh_err / double(settled) : 0.0;
        const double mean_want = settled ? vh_want / double(settled) : 0.0;
        const double mean_err_flat = settled ? vh_err_mean / double(settled) : 0.0;
        std::fprintf(f, "arithmetic: %d settled elements (older than %.1f s, which is 3 / drag)\n"
                        "   rise %.3f m/s against buoyancy / drag = %.3f / %.3f = %.3f\n"
                        "   drift %.3f m/s against the wind where each one stands, mean error "
                        "%.3f m/s (%.0f%%); against the weather's MEAN wind instead, %.3f m/s\n",
                     settled, 3.0f * tau,
                     got_vy, double(row.buoyancy), double(row.drag), want_vy,
                     mean_want, mean_err, mean_want > 1e-6 ? 100.0 * mean_err / mean_want : 0.0,
                     mean_err_flat);
        std::fprintf(f, "   %d of the settled ones go at under half the wind where they stand; %d elements on no fire's line\n",
                     becalmed, strays);
        check(strays == 0, "every element is on the line of one fire");
        check(settled >= 10, "there are settled elements to measure at all");
        // 3%, measured at 0.5%. Neither end of this needs a mutant run as
        // a separate binary: with no buoyancy the rise relaxes to 0 and
        // with no drag it grows without bound, and a band this tight
        // excludes both by arithmetic.
        check(settled && std::fabs(got_vy - want_vy) < 0.03 * want_vy,
              "IT RISES AT buoyancy / drag, which is the row's own arithmetic");
        // The drift's mutant IS run, and it is written into the
        // measurement rather than into a second binary: "it drifts roughly
        // right" is true of the weather's mean wind as well, so what is
        // asserted is that the LOCAL gust fits better than the mean does.
        check(settled && mean_want > 0.5 && mean_err < 0.15 * mean_want,
              "...and DRIFTS at the wind where it stands");
        check(settled && mean_err < 0.5 * mean_err_flat,
              "...and that is the LOCAL gust, not the mean: nearer by far");
    }

    // --- 1. IT IS LARGE AND FEW (decision 1) -------------------------------
    // The decision everything in ADR-013 rests on -- the one-workgroup
    // sort, the O(n^2) shadow, a volumetric bake per element -- and the
    // one thing that would drift silently if someone retuned the row. Both
    // ends: a hundred small elements would pass a bare "some smoke".
    const int a = site[0].live, b = site[1].live;
    check(a >= 8 && a <= 60, "a campfire's plume is FEW: tens of elements, not hundreds");
    check(a && size_sum[0] / a >= 1.0, "...and LARGE: a metre across and more");

    // --- 2. IT RISES -------------------------------------------------------
    check(a && rise[0] / a > 1.0, "the plume RISES: its mean element is well above the fire");
    check(top[0] > 4.0f, "...and its head is metres up");

    // --- 3. THE RATE IS THE FIRE'S OWN LUMENS ------------------------------
    // smoke_frame takes it from sqrt(lumens / 1500), so a 200 lm torch is
    // 0.37 of a campfire. Asserted as a BAND, not a floor: a check that
    // only asked for "fewer" would pass with the torch emitting nothing,
    // which is the failure mode the steady light below is about.
    //
    // ON WHAT WAS THROWN, not on what is alive: live counts are a sample
    // of a random rate and the two identical campfires above differ by
    // 1.7x on their own, which swamps the 2.74x this is trying to see.
    // Over thirty seconds the cumulative counts are the same law with a
    // fraction of the noise -- and BOTH campfires are summed against the
    // torch, which halves it again.
    const int ea = tally[site[0].id] + tally[site[1].id], et = tally[site[2].id];
    const double ratio = et ? 0.5 * double(ea) / double(et) : 1e9;
    std::fprintf(f, "rate: %d thrown by two campfires against %d by the torch = %.2fx a fire "
                    "(sqrt(1500/200) = 2.74x)\n", ea, et, ratio);
    check(et >= 10, "a torch smokes too, faintly");
    check(ratio > 1.9 && ratio < 3.9, "the RATE is the fire's own lumens, both ends");

    // --- 4. ONLY A FLAME SMOKES --------------------------------------------
    // flicker > 0 is the engine's word for a flame. It is `> 0` and not a
    // threshold because of the recorded trap: the sparks' gate was
    // `flicker < 0.5` and silently put out a candle authored at 0.45.
    std::fprintf(f, "steady: %d thrown and %d live at a 1500 lm light with flicker 0\n",
                 tally[site[3].id], site[3].live);
    check(site[3].live == 0 && tally[site[3].id] == 0,
          "a STEADY light does not smoke, however bright");

    // --- 5. THE WIND CARRIES IT, AND IT IS THE GUST FIELD ------------------
    // The one claim that the shared field buys anything (ADR-014 phase 1).
    // Two fires 120 m apart are in different gust cells (~90 x 45 m), so
    // the field predicts their plumes drift by DIFFERENT amounts; the mean
    // wind alone predicts the same amount. The test is which prediction
    // the measurement is nearer -- and it can only be asked where the
    // field itself says the two sites differ, so that is checked first.
    const double ga = gn ? gsum[0] / gn : 1.0, gb = gn ? gsum[1] / gn : 1.0;
    const double want = (ga > 1e-6 && gb > 1e-6) ? ga / gb : 1.0;
    const double got = (b && along[1] / b > 1e-6) ? (along[0] / (a ? a : 1)) / (along[1] / b) : 0.0;
    std::fprintf(f, "gust: A/B drift %.2f / %.2f m = %.3fx; the field predicts %.3fx "
                    "(the mean wind alone predicts 1.000x)\n",
                 a ? along[0] / a : 0.0, b ? along[1] / b : 0.0, got, want);
    check(a && along[0] / a > 1.0 && b && along[1] / b > 1.0,
          "both plumes are carried DOWNWIND");
    const bool has_teeth = want < 0.88 || want > 1.14;
    if (!has_teeth) {
        std::fprintf(f, "  (the two sites' gusts are within 14%% of each other this run:\n"
                        "   there is nothing here to tell the field from the mean, so the\n"
                        "   claim is REPORTED and not asserted -- see main.cpp)\n");
    } else {
        // REPORTED, NOT ASSERTED, and superseded rather than dropped.
        // This was phase 1's gust check: two plumes 120 m apart, their
        // MEAN drifts compared. Section 0 now makes the same claim PER
        // ELEMENT -- each one against the wind where it actually stands
        // -- and gets 3% against the local gust where the mean is 20x
        // worse, which is the same statement with a tenth of the noise.
        // A ratio of two means over thirty-odd elements is not: it read
        // 0.804 against the field's 0.837 on the GPU simulation and
        // 1.048 on the CPU one, with nothing wrong in either -- which is
        // a check that can fail by chance, and those are worse than none.
        std::fprintf(f, "   (reported, not asserted: section 0 makes this claim per element\n"
                        "    and far more tightly)\n");
    }

    g_smoke_tally = nullptr;

    // --- 6. A FIRE IN A DUG TUNNEL (ADR-014 phase 2) ----------------------
    // `pt_escape_dir`'s FIRST EXECUTION. It has been written, dual-compiled
    // and called by nothing since 2026-11-28, which is why the ADR names
    // this phase as its first run.
    //
    // A ramp in from the surface, a fire at the DEEP end, and the question
    // is whether the plume gets OUT -- not whether it looks right, which no
    // count of pixels could tell anyway (the rule this mode exists for).
    // "Out" is the flood's own word: air with open sky straight above it
    // reads 0, and nothing under the ground does.
    {
        g_smoke_field.clear();
        g_renderer.clear_lights();
        // On LEVEL ground, so the ramp comes out: under a hillside its top
        // end was still in the rock and there was no way out to find.
        float x0 = g_camera.x, z0 = g_camera.z;
        check(smoke_tunnel_site(x0, z0), "there is level ground near the start to dig a ramp in");
        const float h0 = wg.height(x0, z0);
        g_camera.x = x0;
        g_camera.y = h0 + 3.0f;
        g_camera.z = z0;
        for (int i = 0; i < 120; ++i) frame(0.0f);
        const float fx = 0.0f, fz = 1.0f;          // straight along +z
        const float floor_y = h0 - 6.0f, rad = 1.6f;
        // SIZED TO THE RULES, not to --dig-tunnel's own scene. An element
        // lives 6-11 s and its escape speed is kEscape / drag, about 2.9
        // m/s, so it can cover some twenty metres in a life: the first
        // version put the fire 42 m of tunnel and ramp from daylight and
        // measured a plume that correctly never got there.
        const float slope = (h0 - floor_y) / 12.0f;
        for (int k = -12; k <= 0; ++k)
            g_world.dig(x0 + fx * float(k), floor_y + rad * 0.65f - slope * float(k),
                           z0 + fz * float(k), rad, -4.0f, 1);
        for (int k = 0; k <= 8; ++k)
            g_world.dig(x0 + fx * float(k), floor_y + rad * 0.65f, z0 + fz * float(k),
                           rad, -4.0f, 1);
        // The fire at the far end, so the only way out is back along the
        // tunnel and up the ramp: a plume that merely rose would be stuck
        // under the roof above it for ever.
        const float fire[3] = {x0 + fx * 6.0f, floor_y + 0.6f, z0 + fz * 6.0f};
        engine::LocalLight lf = engine::make_campfire();
        for (int k = 0; k < 3; ++k) lf.pos[k] = fire[k];
        lf.shadow = false;
        g_renderer.add_light(lf);
        // The flood has to have LABELLED the air before the rules can read
        // it: the dig invalidates, the worker re-floods, and the frames
        // below give it time to answer.
        g_renderer.near_field().request_blocks_near(fire, 48.0f);
        for (int i = 0; i < 240; ++i) frame(0.0f);

        int out = 0, blocked_max = 0;
        // How far back towards the mouth the plume got. The fire is at +6
        // along the tunnel and the ramp runs from 0 to -12, so this is
        // distance TRAVELLED against the only thing pushing it: the
        // gradient. Buoyancy cannot do it -- there is rock overhead the
        // whole way -- and the wind is not applied down here either.
        float reached = 0.0f;
        for (int i = 0; i < 900; ++i) {   // 30 s
            smoke_frame(kDt);
            frame(kDt);
            if (g_smoke_field.blocked() > blocked_max) blocked_max = g_smoke_field.blocked();
            for (const engine::SmokeField::Element& e : g_smoke_field.elements()) {
                const float along = (e.pos[0] - x0) * fx + (e.pos[2] - z0) * fz;
                if (6.0f - along > reached) reached = 6.0f - along;
                if (e.pos[1] > wg.height(e.pos[0], e.pos[2]) + 0.5f) ++out;
            }
        }
        std::fprintf(f, "\ntunnel: a ramp from (%.1f, %.1f) down to %.1f, 8 m in, the fire at "
                        "the deep end\n   %d element-frames reached open air above the ground; "
                        "the furthest travelled %.1f m back toward the mouth\n   at most %d were steering "
                        "down the gradient at once%s\n",
                     x0, z0, floor_y, out, reached, blocked_max,
                     g_smoke_escape ? "" : "   [MUTANT: --no-smoke-escape]");
        check(blocked_max > 0,
              "`pt_escape_dir` RAN and found a way out -- its first execution");
        check(reached > 8.0f,
              "the plume travels BACK ALONG the tunnel, on nothing but the gradient");
        check(out > 0, "...and reaches open air above the ground");
    }


    // --- 7. A FIRE IN A SEALED HUT, THEN A DOORWAY (ADR-014 phase 3) ------
    // The other half of the enclosure (decision 3): the flood never sees a
    // building and must not -- a 1 m lattice cannot represent a doorway,
    // which ADR-011 phase 4 measured and ADR-012 was written because of --
    // so the pieces arrive as RAYS against their own oriented boxes, exact
    // at any wall thickness and any angle.
    //
    // ASSERTED AS A COUNT OF ELEMENTS OUTSIDE THE BOX, which the ADR asks
    // for by name. A hut stands in the OPEN, so the flood reads its inside
    // as open sky straight above: the terrain rule would send the plume up
    // through the roof and be right to, which is why the room rule is asked
    // first and why this section cannot be done with phase 2's machinery.
    {
        g_smoke_field.clear();
        g_renderer.clear_lights();
        g_structures.clear();
        const int wall = g_pieces.find("wood_wall_2x2");
        const int floorp = g_pieces.find("wood_floor_2x2");
        check(wall >= 0 && floorp >= 0, "the table has a 2x2 wall and floor to build with");
        if (wall >= 0 && floorp >= 0) {
            // A 4 x 4 m box of four walls, a deck and a lid, on open ground
            // well clear of section 6's tunnel.
            const float cx = g_spawn.x + 40.0f, cz = g_spawn.z + 40.0f;
            const float gy = wg.height(cx, cz);
            g_camera.x = cx;                  // by the hut: a fire far from the eye does not smoke
            g_camera.y = gy + 3.0f;
            g_camera.z = cz - 12.0f;
            const float rot0[4] = {0, 0, 0, 1};
            auto yaw = [](float a, float out[4]) {
                out[0] = 0; out[1] = std::sin(a * 0.5f); out[2] = 0; out[3] = std::cos(a * 0.5f);
            };
            float ry[4];
            uint32_t door_id = 0;
            for (int k = 0; k < 2; ++k)
                for (int j = 0; j < 2; ++j) {
                    const float p0[3] = {cx - 1.0f + 2.0f * float(j), gy,
                                         cz - 1.0f + 2.0f * float(k)};
                    g_structures.place(floorp, p0, rot0, 0.0);          // the deck
                    const float p1[3] = {p0[0], gy + 2.0f, p0[2]};
                    g_structures.place(floorp, p1, rot0, 0.0);          // the lid
                }
            // EIGHT walls, TWO to a side. Four 2 m walls round a 4 m
            // square leaves the corners open, which is how the first
            // version of this measured 12,993 element-frames leaving a
            // "sealed" hut -- a wrong SUBJECT, not a wrong rule.
            for (int s = 0; s < 4; ++s) {
                const float a = float(s) * 1.5707963f;
                yaw(a, ry);
                const float nx = std::sin(a), nz = std::cos(a);   // the side's normal
                const float tx = nz, tz = -nx;                     // along it
                for (int h = -1; h <= 1; h += 2) {
                    const float p2[3] = {cx + nx * 2.0f + tx * float(h),
                                         gy,
                                         cz + nz * 2.0f + tz * float(h)};
                    const uint32_t id = g_structures.place(wall, p2, ry, 0.0);
                    if (s == 0 && h == -1) door_id = id;   // the one taken out below
                }
            }
            build_world_changed();
            const float fire[3] = {cx, gy + 0.6f, cz};
            engine::LocalLight lf = engine::make_campfire();
            for (int k = 0; k < 3; ++k) lf.pos[k] = fire[k];
            lf.shadow = false;
            g_renderer.add_light(lf);
            for (int i = 0; i < 60; ++i) frame(0.0f);

            // OUTSIDE is beyond the walls or above the lid, with half a
            // metre of slack so an element grazing a wall from the inside
            // is not counted as having left.
            auto outside = [&](const engine::SmokeField::Element& e) {
                return std::fabs(e.pos[0] - cx) > 2.5f || std::fabs(e.pos[2] - cz) > 2.5f ||
                       e.pos[1] > gy + 2.5f;
            };
            int out_sealed = 0, roofed_max = 0;
            for (int i = 0; i < 600; ++i) {
                smoke_frame(kDt);
                frame(kDt);
                if (g_smoke_field.roofed() > roofed_max) roofed_max = g_smoke_field.roofed();
                for (const engine::SmokeField::Element& e : g_smoke_field.elements())
                    if (outside(e)) ++out_sealed;
            }
            std::fprintf(f, "\nhut: 4 m square at (%.1f, %.1f), walls, a deck and a lid, the fire "
                            "in the middle\n   SEALED: %d element-frames outside the box; at most "
                            "%d were under a built roof at once\n",
                         cx, cz, out_sealed, roofed_max);
            check(roofed_max > 0, "the room rule RAN: elements know they are under a roof");
            check(out_sealed == 0, "SEALED: not one element leaves a hut with no way out");

            // ...and now the doorway. One wall taken away is a 2 m gap, and
            // the plume must find it -- the same assertion as --nav-report
            // H's "crosses the ring of walls only at the doorway".
            g_structures.remove(door_id);
            build_world_changed();
            g_smoke_field.clear();
            for (int i = 0; i < 60; ++i) frame(0.0f);
            int out_door = 0, through_wall = 0;
            for (int i = 0; i < 600; ++i) {
                smoke_frame(kDt);
                frame(kDt);
                for (const engine::SmokeField::Element& e : g_smoke_field.elements()) {
                    if (!outside(e)) continue;
                    ++out_door;
                    // The doorway is the +z wall (s == 0: sin 0 = 0, cos 0 = 1).
                    // Anything outside that did NOT leave by it left through
                    // a wall or the lid, which is the failure this is for.
                    if (e.pos[2] < cz + 1.5f) ++through_wall;
                }
            }
            std::fprintf(f, "   DOORWAY: %d element-frames outside, of which %d did not come out "
                            "by the doorway\n",
                         out_door, through_wall);
            check(out_door > 0, "...and they LEAVE once there is a doorway");
            check(out_door == 0 || through_wall * 5 < out_door,
                  "...and leave BY IT: almost none comes through a wall or the lid");
            g_structures.clear();
            build_world_changed();
        }
    }

    std::fprintf(f, "\nNot covered here: what the player has BUILT. The terrain half of\n"
                    "the enclosure is the flood, above; the other half is the piece BVH\n"
                    "and that is phase 3. A fire in a hut still smokes through its roof.\n"
                    "\nfailures: %d\n", fails);
    std::fclose(f);
    std::printf("--smoke-test: %d failures, build/smoke_test.txt\n", fails);
    return fails;
}

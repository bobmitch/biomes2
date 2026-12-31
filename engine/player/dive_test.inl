int run_dive_test(const engine::TestRun& args) {
    const std::string& hl = args.hl;
    // --dive-test: is TIN gated by depth, as ADR-015 phase 7 says? The
    // tin bed nearest the spawn, on the floor of a drowned aqueduct;
    // the character floated over it and dived with Ctrl to the bottom,
    // held there and brought up with Space, through PhysicsWorld's own
    // dive and Survival's own breath. Without the Gift it must run out
    // of breath within seconds of arriving; with it, half a minute at
    // the bottom must cost nothing. And none of it may cost stamina:
    // the dive is vertical, and only swimming UNDER WAY drains it.
    FILE* f = std::fopen("build/dive_test.txt", "w");
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    auto fmt = [](const char* t, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
        char buf[512];
        std::snprintf(buf, sizeof buf, t, a, b, c, d);
        return std::string(buf);
    };
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.params().sea_level;
    const engine::RockRenderer& RR = g_renderer.rocks();
    int tin = -1;
    for (size_t k = 0; k < RR.looks().size(); ++k)
        if (RR.looks()[k].item == "tin_ore") tin = int(k);
    worldgen::RockInstance node = {};
    bool found = false;
    if (tin >= 0) {
        const float cell = wg.table().rocks.kinds[size_t(tin)].cell;
        float best = 1e30f;
        const worldgen::SeedWorld& W = wg.world();
        for (const worldgen::SeedWorld::Site& si : W.sites) {
            float lo[2] = {si.x, si.z}, hi[2] = {si.x, si.z};
            for (int q = 0; q < si.seg_count; ++q) {
                const worldgen::SeedWorld::SiteSeg& g = W.site_segs[size_t(si.seg_begin + q)];
                lo[0] = (std::min)(lo[0], (std::min)(g.ax, g.bx)); hi[0] = (std::max)(hi[0], (std::max)(g.ax, g.bx));
                lo[1] = (std::min)(lo[1], (std::min)(g.az, g.bz)); hi[1] = (std::max)(hi[1], (std::max)(g.az, g.bz));
            }
            const float cx = 0.5f * (lo[0] + hi[0]) - g_spawn.x, cz = 0.5f * (lo[1] + hi[1]) - g_spawn.z;
            if (std::sqrt(cx * cx + cz * cz) - 200.0f > std::sqrt(best)) continue;
            std::vector<worldgen::RockInstance> got;
            worldgen::rocks_in_cells(W, wg.params(), wg.table(), tin, int(std::floor((lo[0] - 30.0f) / cell)),
                                     int(std::floor((lo[1] - 30.0f) / cell)), int(std::ceil((hi[0] + 30.0f) / cell)),
                                     int(std::ceil((hi[1] + 30.0f) / cell)), got);
            for (const worldgen::RockInstance& r : got) {
                const float dx = r.x - g_spawn.x, dz = r.z - g_spawn.z;
                if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; node = r; found = true; }
            }
        }
        if (found)
            std::fprintf(f, "the nearest tin bed: %.0f m from the spawn, %.2f m across, at (%.1f, %.1f, %.1f), "
                            "the ground under it %.1f m below sea level\n",
                         std::sqrt(best), node.size, node.x, node.y, node.z, sea - node.ground);
    }
    check(found, "a tin bed in this world");
    if (found) {
        // Where the node SITS (its base, sunk into the floor), which is
        // what layer 9's below_sea_m promises -- not the ground at its
        // middle, which v38's world put 8.99 m down under a node seated
        // at 9.6.
        const float seat = sea - node.y;
        const float depth = sea - node.ground;   // the floor a diver lands on, which the rates below use
        check(seat >= 9.0f, fmt("it sits %.1f m down (9 m or more: the floor of a deep channel), "
                                "the ground at its middle %.2f m", seat, depth));
        // The nearest ground a body can stand on with its head out (1 m
        // of water at most), along 32 bearings.
        float bank = 1e30f;
        for (int a = 0; a < 32; ++a) {
            const float ang = 6.2831853f * float(a) / 32.0f;
            for (float r = 0.5f; r < 60.0f; r += 0.5f)
                if (wg.height(node.x + std::sin(ang) * r, node.z + std::cos(ang) * r) > sea - 1.0f) {
                    bank = (std::min)(bank, r);
                    break;
                }
        }
        check(bank <= 12.5f, fmt("standable ground is %.1f m off (12 m at most: no long swim out to it)", bank));

        const engine::RockModel& m = RR.model(engine::rock_model(RR.kind_family(node.kind), node.variant));
        const float off = m.radius * node.size + 0.9f;
        const float sx = node.x + off, sz = node.z;
        g_renderer.set_vsync(false);
        g_walk = true;
        g_physics.place_character(sx, sea - 0.5f, sz);
        g_physics.character_position(g_feet);
        engine::player::Survival S;
        S.init(&g_items);
        S.new_character();
        double t = 0.0;
        const float dt = 1.0f / 60.0f;
        // One simulated frame: physics with the given input, the body's
        // breath through Survival, and a rendered frame so the ground
        // streams in under it.
        auto step = [&](bool jump, float swim) {
            sync_physics_terrain();
            sync_sea(float(t));
            g_physics.update(dt, 0.0f, 0.0f, jump, swim);
            g_physics.character_position(g_feet);
            engine::player::Motion mo;
            mo.body = true;
            mo.swimming = g_physics.medium() == engine::Medium::Swimming;
            mo.in_water = g_physics.medium() != engine::Medium::Dry;
            mo.grounded = g_physics.character_supported();
            mo.feet_y = g_feet[1];
            mo.head_under = g_physics.sea_present() &&
                            g_physics.water_surface() > g_feet[1] + g_physics.character_height();
            S.update(dt, mo);
            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];
            const float ax = node.x - g_camera.x, ay = node.y + 0.6f * node.size - g_camera.y, az = node.z - g_camera.z;
            g_camera.yaw = std::atan2(ax, az);
            g_camera.pitch = std::atan2(ay, std::sqrt(ax * ax + az * az));
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, float(t), v);
            g_renderer.render(v);
            t += dt;
            return mo.head_under;
        };
        // An ordinary sea: a diver goes with the swell, and 1 m/s is asked of them.
        if (hl.find("--sea-state") == std::string::npos) g_world.set_sea_state(0.3f);
        for (int i = 0; i < 360; ++i) step(false, 0.0f);   // stream, float at the surface
        auto bottomed = [&]() { return g_physics.character_grounded() || g_feet[1] <= node.ground + 0.15f; };
        struct Dive { double sank = 0, down = 0, up = 0, bottom = 0, out_after = -1; float hp_lost = 0, st_lost = 0, drift = 0; bool reached = false, rested = false; };
        auto dive = [&](double hold, bool until_out) {
            Dive d;
            const float hp0 = S.health(), st0 = S.stamina();
            double t0 = t;
            const float from_y = g_feet[1];
            while (!bottomed() && t - t0 < 40.0) step(false, -1.0f);
            d.down = t - t0;
            d.sank = double(from_y - g_feet[1]);
            d.reached = bottomed();
            float y0 = g_feet[1];
            t0 = t;
            // Half a second for the last stroke's way to come off (it
            // carries a diver ~15 cm): what is asked is whether one with
            // no input HOLDS, not how it stops.
            while (t - t0 < 0.5) step(false, 0.0f);
            y0 = g_feet[1];
            while (t - t0 < hold || (until_out && S.breath() > 0.0f && t - t0 < 200.0)) {
                step(false, 0.0f);
                if (d.out_after < 0.0 && S.breath() <= 0.0f) d.out_after = t - t0;
            }
            if (until_out) for (int i = 0; i < 120; ++i) step(false, 0.0f);   // two seconds of drowning
            d.bottom = t - t0;
            d.drift = std::fabs(g_feet[1] - y0);
            d.rested = g_physics.character_grounded();
            t0 = t;
            while (step(true, 0.0f) && t - t0 < 40.0) {}
            d.up = t - t0;
            d.hp_lost = hp0 - S.health();
            d.st_lost = st0 - S.stamina();
            return d;
        };
        // 1. Without the Gift: down, and wait on the bottom until the
        // breath is gone.
        const Dive a = dive(0.0, true);
        std::fprintf(f, "\nwithout the Gift (%.0f s of breath): down in %.1f s, out of breath %.1f s after "
                        "reaching the bottom, up in %.1f s; %.1f health lost\n",
                     double(S.max_breath()), a.down, a.out_after, a.up, double(a.hp_lost));
        check(a.reached, "the dive reaches the bottom");
        // By how far the feet went: a swell puts them anywhere at the start, and a
        // sloping bed meets them above the middle's depth.
        const double rate = a.sank / (a.down > 0.0 ? a.down : 1.0);
        check(rate > 0.8 && rate < 1.2, fmt("it goes down at a free-diver's pace: %.2f m/s", rate));
        // What a breath buys on the bottom with the way back paid for.
        const double spare = double(S.tuning().breath_s) - a.down - a.up;
        check(spare < 6.0, fmt("without the Gift a breath leaves %.1f s on the bottom with the ascent paid for (under 6)", spare));
        check(a.hp_lost > 0.0f, fmt("... and staying on costs health (%.1f)", a.hp_lost));
        // "On the bottom" is the feet within 0.15 m of the floor, so a
        // diver that arrived by that rule and then came to REST on the
        // rock has settled up to 0.15 m, which is not drift (ADR-021
        // phase 1's world put the nearest bed 12.5 m down, where it did).
        check(a.drift < (a.rested ? 0.16f : 0.1f),
              fmt(a.rested ? "a diver with no input holds its depth, resting on the floor (%.2f m)"
                           : "a diver with no input holds its depth (%.2f m)", a.drift));
        check(std::fabs(a.st_lost) < 0.01f, fmt("diving straight down and up costs no stamina (%.2f)", a.st_lost));
        // 2. With it: refill at the surface, then half a minute on the bottom.
        // (Drowning on the way up from the first may well have killed it.)
        if (S.dead()) S.respawn();
        S.give(g_items.find("naiads_breath"), 1);
        check(S.has_capability("dive") && S.max_breath() >= 59.0f,
              fmt("Naiad's Breath held: `dive`, %.0f s of breath", S.max_breath()));
        for (int i = 0; i < 60 * 12; ++i) step(false, 0.0f);
        const float hp1 = S.health();
        Dive b;
        {
            const float hp0 = S.health();
            double t0 = t;
            while (!bottomed() && t - t0 < 40.0) step(false, -1.0f);
            b.down = t - t0;
            t0 = t;
            while (t - t0 < 30.0) step(false, 0.0f);
            b.bottom = t - t0;
            // The still, from the bottom: the tin bed in front.
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, float(t), v);
            std::string err;
            check(g_renderer.capture(v, "build/dive_bottom.bmp", err), "build/dive_bottom.bmp " + err);
            const float breath_left = S.breath();
            t0 = t;
            while (step(true, 0.0f) && t - t0 < 40.0) {}
            b.up = t - t0;
            b.hp_lost = hp0 - S.health();
            std::fprintf(f, "\nwith the Gift (%.0f s): down in %.1f s, %.0f s on the bottom, %.1f s of breath left "
                            "there, up in %.1f s; %.1f health lost\n",
                         double(S.max_breath()), b.down, b.bottom, double(breath_left), b.up, double(b.hp_lost));
            check(breath_left > 0.0f && b.hp_lost <= 0.0f && S.health() >= hp1 - 0.01f,
                  fmt("with it, 30 s on the bottom and back up cost nothing (%.1f s of breath to spare)", breath_left));
        }
        std::fprintf(f, "\nthe floor is %.1f s down and %.1f s up: a round trip of %.1f s against %.0f s of breath "
                        "without the Gift and %.0f with it\n",
                     a.down, a.up, a.down + a.up, double(S.tuning().breath_s), double(S.tuning().dive_breath_s));
    }
    std::fprintf(f, fails ? "\nFAILED: %d failed\n" : "\nALL PASSED: %d failed\n", fails);
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return fails;
}

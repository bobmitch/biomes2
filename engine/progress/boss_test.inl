int run_boss_test(const engine::TestRun&) {
    std::remove("build/boss_test.txt");
    FILE* f = std::fopen("build/boss_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto num = [](const char* fmt, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
        char buf[240];
        std::snprintf(buf, sizeof buf, fmt, a, b, c, d);
        return std::string(buf);
    };
    const engine::SeedGround& wg = g_world.ground();
    const uint32_t fid = wg.field_id();
    init_progression();
    check(g_surv_ok && g_creatures_ok && g_sites_ok && g_progress_ok,
          "items, creatures, sites.json and progression.lua are up " + g_site_err + g_progress_err);
    if (!(g_surv_ok && g_creatures_ok && g_sites_ok && g_progress_ok)) {
        std::fclose(f);
        return 1;
    }
    g_world_state.clear();
    auto live_of = [&](const char* kind) {
        std::vector<const engine::mobs::Mob*> out;
        const int k = g_creature_table.find(kind);
        for (const engine::mobs::Mob& m : g_creatures.live())
            if (m.kind == k) out.push_back(&m);
        return out;
    };

    // --- A. the data ------------------------------------------------------
    std::fprintf(f, "A. the data\n");
    const int lord = g_creature_table.find("satyr_lord");
    if (lord >= 0) {
        const engine::mobs::CreatureKind& k = g_creature_table.kinds[size_t(lord)];
        check(k.size == engine::mobs::Size::Large && k.scale > 1.3f && k.health >= 300.0f && k.attack.damage > 0.0f,
              num("the Satyr Lord: large, drawn at %.2fx, %.0f health, a %.0f-health blow", k.scale, k.health,
                  k.attack.damage));
    } else {
        check(false, "creatures.json has the satyr_lord");
    }
    check(g_items.find("naiads_breath") >= 0 && g_items.find("satyr_horns") >= 0 && g_items.find("satyr_offering") >= 0,
          "items.json has the Gift, the trophy and the offering");
    {
        new_game(14.0f);
        const int r = g_recipes.find("satyr_offering");
        g_surv.give(g_items.find("wood"), 1);
        g_surv.give(g_items.find("strawberry"), 1);
        check(r >= 0 && g_surv.known(r), "the offering's (temporary) recipe is known once wood and strawberries are held");
    }

    // --- B. the stone at the spawn: a landmark that tells nobody anything ----
    std::fprintf(f, "\nB. the stone at the spawn\n");
    int tablets = 0;
    const engine::progress::SiteInfo* tablet = nullptr;
    for (const engine::progress::SiteInfo& si : g_site_info)
        if (si.kind_name == "oracle_tablet") { ++tablets; tablet = &si; }
    const float td = tablet ? std::hypot(tablet->x - g_spawn.x, tablet->z - g_spawn.z) : -1.0f;
    check(tablets == 1 && td >= 12.0f && td <= 80.0f, num("one tablet in the world, %.0f m from the spawn (12-80)", td));
    if (tablet) {
        new_game(14.0f);
        const bool was = g_captured;
        g_captured = true;
        stand_at(tablet->x + 2.0f, tablet->z);
        update_prompt();
        const std::string prompt = g_prompt;
        pick_up();
        g_captured = was;
        bool marked = false;
        for (const engine::player::Survival::MapMark& m : g_surv.marks(fid))
            if (m.kind == "shrine") marked = true;
        check(prompt.empty() && !marked,
              "E does nothing there and no shrine is marked: the eagle tells of it, after a night's sleep (--guide-test G3b) '" +
                  prompt + "'");
    }

    // --- C. the summon --------------------------------------------------------
    std::fprintf(f, "\nC. the offering summons the Satyr Lord\n");
    const engine::progress::SiteInfo* shrine = nearest_site("satyr_shrine", g_spawn.x, g_spawn.z);
    const int off = g_items.find("satyr_offering");
    uint32_t boss = 0;
    if (shrine && off >= 0) {
        new_game(14.0f);
        g_surv.give(off, 2);
        const bool was = g_captured;
        g_captured = true;
        stand_at(shrine->x + 3.0f, shrine->z);
        pick_up();
        const std::vector<const engine::mobs::Mob*> lords = live_of("satyr_lord");
        const engine::progress::WorldState::Value* at = g_world_state.get("boss_at." + std::to_string(shrine->id));
        boss = at ? uint32_t(at->num) : 0u;
        float bd = 1e30f;
        for (const engine::mobs::Mob* m : lords)
            if (m->id == boss) bd = std::hypot(m->pos[0] - shrine->x, m->pos[2] - shrine->z);
        check(lords.size() == 1 && boss != 0 && bd < 12.0f,
              num("an offering at the shrine summons him there: %.0f live, %.1f m from it", double(lords.size()), bd));
        pick_up();
        g_captured = was;
        check(live_of("satyr_lord").size() == 1, "a second offering while he stands there summons nothing more");
    } else {
        check(false, "a satyr shrine and the offering item");
    }

    // --- D. the kill: the Gift in radius, and the breach --------------------
    std::fprintf(f, "\nD. his death: the Gift to who is near, the breach once\n");
    const int gift = g_items.find("naiads_breath"), trophy = g_items.find("satyr_horns");
    auto held = [&](int it) { return it >= 0 && g_surv.held(g_items[it].id); };
    auto kill_from = [&](uint32_t id, float stand_m, int& swings) -> bool {
        // The player's own blow (swing_at_creature), from stand_m off on the
        // first of 64 bearings with a clear line to him -- the shrine
        // stands wherever this seed put it, and along +x alone v52's stood
        // behind a rise -- with a tool long enough to reach, and as a thing
        // thrown, since the host would not believe in a 66 m axe: what is
        // tested is who is NEAR when he dies, not the axe's reach.
        int bearing = 0;
        engine::player::ToolStats t;
        t.damage = 40.0f;
        t.reach_m = stand_m + 6.0f;
        swings = 0;
        for (int k = 0; k < 200; ++k) {
            const engine::mobs::Mob* m = g_creatures.find_live(id);
            if (!m) return true;
            const float ang = float(bearing) * 0.09817477f;
            stand_at(m->pos[0] + stand_m * std::cos(ang), m->pos[2] + stand_m * std::sin(ang));
            const float eye[3] = {g_feet[0], g_feet[1] + 1.5f, g_feet[2]};
            const float tgt[3] = {m->pos[0], m->pos[1] + 1.2f, m->pos[2]};
            float d[3] = {tgt[0] - eye[0], tgt[1] - eye[1], tgt[2] - eye[2]};
            const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (float& c : d) c /= l;
            if (!swing_at_creature(eye, d, t, true)) {
                if (++bearing >= 64) {
                    std::fprintf(f, "      no clear line to him from %.0f m on any of 64 bearings\n", stand_m);
                    return false;
                }
                continue;
            }
            ++swings;
        }
        return g_creatures.find_live(id) == nullptr;
    };
    if (boss != 0 && shrine) {
        new_game(14.0f);
        int swings = 0;
        const int bores0 = g_bores_started;
        const bool dead = kill_from(boss, 2.0f, swings);
        check(dead && held(gift) && held(trophy),
              num("killed from 2 m (%.0f swings): Naiad's Breath and the horns are HELD", swings));
        const engine::progress::WorldState::Value* done = g_world_state.get("breach.done");
        // ADR-021 phase 1: the breach is OFF until there is a wall to breach
        // (phase 4's pass walls). With no ring, or a shrine whose row does
        // not ask for one, the kill must bore NOTHING -- and the rest of
        // this section, which measures the bore, has nothing to measure.
        const engine::progress::SiteMeaning* mrow = g_site_meanings.of(shrine->kind);
        const bool wants_breach = mrow && mrow->row.has("breach") && mrow->row.boolean("breach") &&
                                  wg.world().r_wall_m > 0.0f;
        if (!wants_breach) {
            check(!done && g_bores_started == bores0,
                  "and NO breach: the world has no ring to bore (ADR-021 phase 1)");
        } else {
        check(done && done->b && g_bores_started == bores0 + 1, "and Zeus' bolt starts the breach: breach.done, one bore");
        // Land it: each dig is planned on a worker and written here.
        const double t0 = engine::startup_now_ms();
        for (int k = 0; k < 20000 && (g_bore.active() || g_world.dig_in_flight()); ++k) {
            breach_frame();
            Sleep(1);
        }
        const double ms = engine::startup_now_ms() - t0;
        check(!g_bore.active() && !g_world.dig_in_flight(),
              num("the bore lands: %.0f digs in %.0f ms (in play, one a frame)", double(g_bore.queue.size()), ms));
        // OPEN: along the passage's floor line, a couple of metres up, the
        // ground the generator made solid is air now.
        int was_rock = 0, now_air = 0;
        for (int k = 1; k < 20; ++k) {
            const float t = float(k) / 20.0f;
            const float x = g_bore.outer[0] + (g_bore.inner[0] - g_bore.outer[0]) * t;
            const float z = g_bore.outer[2] + (g_bore.inner[2] - g_bore.outer[2]) * t;
            const float y = g_bore.outer[1] + (g_bore.inner[1] - g_bore.outer[1]) * t + 2.0f;
            const float r = std::sqrt(x * x + z * z) / wg.params().radius;
            if (worldgen::terrain_height(wg.world(), wg.params(), wg.table(), x, z, r) > y + 1.0f) {
                ++was_rock;
                if (g_world.edited_density(x, y, z) < 0.0f) ++now_air;
            }
        }
        check(was_rock >= 5 && now_air == was_rock,
              num("the passage is OPEN: %.0f of %.0f points along it the wall made solid are air", now_air, was_rock));
        // A STILL of it, from outside the ring looking up the passage.
        {
            const float ux = g_bore.inner[0] - g_bore.outer[0], uz = g_bore.inner[2] - g_bore.outer[2];
            const float ul = std::sqrt(ux * ux + uz * uz);
            engine::Camera c = g_camera;
            // Over the outer crater (its blast cleared the trees there),
            // high enough to see down into the crater and the passage's
            // mouth in the cliff beyond.
            c.x = g_bore.outer[0] - ux / ul * 20.0f;
            c.z = g_bore.outer[2] - uz / ul * 20.0f;
            c.y = g_bore.outer[1] + 30.0f;
            c.yaw = std::atan2(ux, uz);
            c.pitch = -0.30f;
            engine::ViewConstants v = {};
            fill_view(c, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            check(g_renderer.capture(v, "build/boss_breach.bmp", err), "build/boss_breach.bmp " + err);
        }
        const float bx = g_bore.outer[0], bz = g_bore.outer[2];
        const float sr = std::hypot(shrine->x, shrine->z), br = std::hypot(bx, bz);
        const float dot = (shrine->x * bx + shrine->z * bz) / (sr * br);
        check(dot > 0.9999f, num("it is on the ring at the point nearest the killing shrine (cos %.5f)", dot));
        }   // wants_breach

        // E. AGAIN, FROM OUTSIDE THE RADIUS: a second Lord at the same shrine,
        // killed from 60 m. No Gift (they held none: a fresh character),
        // and no second breach.
        new_game(14.0f);
        g_surv.give(off, 1);
        const bool was = g_captured;
        g_captured = true;
        stand_at(shrine->x + 3.0f, shrine->z);
        pick_up();
        g_captured = was;
        const engine::progress::WorldState::Value* at2 = g_world_state.get("boss_at." + std::to_string(shrine->id));
        const uint32_t boss2 = at2 ? uint32_t(at2->num) : 0u;
        const int bores1 = g_bores_started;
        const bool dead2 = boss2 != 0 && kill_from(boss2, 60.0f, swings);
        check(dead2 && !held(gift) && !held(trophy), "a second Lord killed from 60 m: nothing given (the radius is 40)");
        check(g_bores_started == bores1, "and no second breach: once a world");
        const engine::progress::WorldState::Value* killed = g_world_state.get("killed.satyr_lord");
        check(killed && killed->num == 2.0, "the world counts both deaths");
    }
    check(g_progress.errors() == 0, "no script errors " + g_progress.last_error());
    std::fprintf(f, "\n%s: %d failure%s\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

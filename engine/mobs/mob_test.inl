// --mob-test (ADR-007, phase 2): spawning, freezing, saving and thawing,
// against the shipping creatures.json at the spawn. build/mob_test.txt, and
// build/mob_test.bmp (the nearest creature from 5 m); the exit code is the
// number of failures.
int run_mob_test(const engine::TestRun&) {
    std::remove("build/mob_test.txt");
    FILE* f = std::fopen("build/mob_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[400];
    using engine::mobs::Mob;
    using engine::mobs::ZoneKey;
    check(g_creatures_ok, "game/data/creatures.json loads");
    if (!g_creatures_ok) { std::fclose(f); return fails; }
    const engine::mobs::CreatureTable& T = g_creature_table;
    const int satyr = T.find("satyr");
    check(satyr >= 0 && !T.spawns.empty(), "the satyr and its spawn rule");
    if (satyr < 0 || T.spawns.empty()) { std::fclose(f); return fails; }
    const engine::mobs::SpawnRule& R = T.spawns[0];

    // Stand at the spawn and let the world and physics settle round it.
    g_walk = true;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    for (int i = 0; i < 240; ++i) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        g_camera.yaw = 0.0f; g_camera.pitch = 0.0f;
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, float(i) / 60.0f, v);
        g_renderer.render(v);
    }
    const float aspect = g_res_w / g_res_h;
    const engine::mobs::SpawnEnv env = creature_env(g_camera, aspect);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    std::snprintf(buf, sizeof buf, "player at (%.1f, %.1f, %.1f), facing +z; %s weight here %.2f\n", home[0], home[1],
                  home[2], R.biome_name.c_str(), biome_weight_at(home[0], home[2], R.biome));
    std::fputs(buf, f);

    // A. A day of spawning, a game minute a step.
    std::fprintf(f, "\nA. 24 game hours at the spawn\n");
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    double now = 8.0 * 3600.0;
    int bad_dist = 0, bad_biome = 0, bad_seen = 0, bad_zone = 0, bad_cap = 0, born = 0;
    std::unordered_map<uint32_t, bool> known;
    for (int step = 0; step < 24 * 60; ++step) {
        now += 60.0;
        C.update(now, home, env);
        for (const Mob& m : C.live()) {
            // The satyr's rule is the one being checked: the wildlife's own
            // rules (a goat from the forest's, at 0.5) are not held to it.
            if (m.kind != satyr) continue;
            if (known.count(m.id)) continue;
            known[m.id] = true;
            ++born;
            const float dx = m.pos[0] - home[0], dz = m.pos[2] - home[2];
            if (dx * dx + dz * dz < R.min_player_m * R.min_player_m) ++bad_dist;
            if (biome_weight_at(m.pos[0], m.pos[2], R.biome) < R.min_weight) ++bad_biome;
            const float head[3] = {m.pos[0], m.pos[1] + 1.7f, m.pos[2]};
            if (player_could_see(g_camera, aspect, m.pos, head)) ++bad_seen;
            std::fprintf(f, "      #%u at (%.1f, %.1f, %.1f), %.1f m away, %s %.2f, %02d:%02d\n", m.id, m.pos[0],
                         m.pos[1], m.pos[2], std::sqrt(dx * dx + dz * dz), R.biome_name.c_str(),
                         biome_weight_at(m.pos[0], m.pos[2], R.biome), int(std::fmod(now / 3600.0, 24.0)),
                         int(std::fmod(now / 60.0, 60.0)));
        }
        if (C.live_of_kind(satyr) > R.max_active) ++bad_cap;
        for (const Mob& m : C.live())
            if (C.in_zone(C.zone_of(m.pos[0], m.pos[2]), satyr) > R.max_per_zone) ++bad_zone;
    }
    const engine::mobs::Creatures::Stats& st = C.stats();
    std::snprintf(buf, sizeof buf, "      %zu zones awake; %llu attempts, %llu rolls won, %llu spawned, %llu capped, "
                  "%llu with no point\n", C.active_zones(), (unsigned long long)st.attempts,
                  (unsigned long long)st.rolls_won, (unsigned long long)st.spawned, (unsigned long long)st.capped,
                  (unsigned long long)st.no_point);
    std::fputs(buf, f);
    check(born > 0, "satyrs spawned: " + std::to_string(born));
    check(bad_dist == 0, "none within " + std::to_string(int(R.min_player_m)) + " m of the player");
    check(bad_biome == 0, "every one where " + R.biome_name + " weighs at least the rule's minimum");
    check(bad_seen == 0, "none where the player could see it");
    check(bad_cap == 0 && C.live_of_kind(satyr) <= R.max_active,
          "never more than " + std::to_string(R.max_active) + " awake at once (now " +
              std::to_string(C.live_of_kind(satyr)) + ")");
    check(bad_zone == 0, "never more than " + std::to_string(R.max_per_zone) + " in a zone");

    // B. Walk away: every one freezes as it stands, and its zone's clock stops.
    std::fprintf(f, "\nB. the player leaves (2 km east)\n");
    const std::vector<Mob> before = C.live();
    const ZoneKey kz = C.zone_of(home[0], home[2]);
    const float away[3] = {home[0] + 2000.0f, home[1], home[2]};
    now += 60.0;
    C.update(now, away, env);
    bool none_left = true;
    for (const Mob& m : C.live())
        for (const Mob& b : before) none_left = none_left && m.id != b.id;
    check(none_left && C.frozen_count() >= before.size(),
          "all " + std::to_string(before.size()) + " freeze (" + std::to_string(C.frozen_count()) + " frozen)");
    const double wait0 = C.zone_wait(kz, 0);
    for (int step = 0; step < 10 * 60; ++step) { now += 60.0; C.update(now, away, env); }
    const double wait1 = C.zone_wait(kz, 0);
    std::snprintf(buf, sizeof buf, "the spawn's zone's clock stands while frozen: %.1f s to wait, then %.1f after 10 game hours",
                  wait0, wait1);
    check(wait0 >= 0.0 && wait0 == wait1, buf);

    // C. Save, load into a fresh copy: every creature where it was.
    std::fprintf(f, "\nC. save and load\n");
    std::string err;
    const bool saved = C.save("build/mob_test.bin", err);
    engine::mobs::Creatures D;
    D.set_table(&T);
    D.set_world(g_world.ground().field_id());
    const bool loaded = saved && D.load("build/mob_test.bin", err);
    check(saved && loaded, "build/mob_test.bin written and read back " + err);
    engine::mobs::Creatures other;
    other.set_table(&T);
    other.set_world(g_world.ground().field_id() ^ 1u);
    check(saved && !other.load("build/mob_test.bin", err), "a save of another world is refused");

    // D. Come back (with the loaded copy): the same creatures, as they were.
    std::fprintf(f, "\nD. the player returns\n");
    now += 60.0;
    D.update(now, home, env);
    int same = 0;
    for (const Mob& b : before)
        for (const Mob& m : D.live())
            if (m.id == b.id && m.kind == b.kind && m.pos[0] == b.pos[0] && m.pos[1] == b.pos[1] &&
                m.pos[2] == b.pos[2] && m.yaw == b.yaw && m.health == b.health && m.born == b.born)
                ++same;
    check(same == int(before.size()), std::to_string(same) + " of " + std::to_string(before.size()) +
                                           " back exactly where and as they were");
    std::snprintf(buf, sizeof buf, "the zone's clock resumes where it stood: %.1f s (frozen at %.1f)",
                  D.zone_wait(kz, 0), wait0);
    check(D.zone_wait(kz, 0) == wait0, buf);

    // E. A still of the nearest one from 5 m.
    if (!D.live().empty()) {
        C = D;
        const Mob* nearest_mob = nullptr;
        float best = 1e30f;
        for (const Mob& m : C.live()) {
            const float dx = m.pos[0] - home[0], dz = m.pos[2] - home[2];
            if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; nearest_mob = &m; }
        }
        const Mob m = *nearest_mob;
        // Face it: the camera 5 m off along its own facing, looking back.
        const float fx = std::sin(m.yaw), fz = std::cos(m.yaw);
        g_camera.x = m.pos[0] + fx * 5.0f;
        g_camera.z = m.pos[2] + fz * 5.0f;
        g_camera.y = (std::max)(g_world.ground().height(g_camera.x, g_camera.z), m.pos[1]) + 1.6f;
        g_camera.yaw = std::atan2(-fx, -fz);
        g_camera.pitch = -0.12f;
        g_walk = false;   // the player's own body out of the picture
        for (int i = 0; i < 30; ++i) publish_creatures(1.0f / 30.0f, home);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        err.clear();
        const bool shot = g_renderer.capture(v, "build/mob_test.bmp", err);
        std::snprintf(buf, sizeof buf, "build/mob_test.bmp: #%u from 5 m, --cam %.2f %.2f %.2f %.4f %.4f (%zu bodies) %s",
                      m.id, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch,
                      g_renderer.character().creatures(), err.c_str());
        check(shot && g_renderer.character().creatures() > 0, buf);
    }
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

// --commit-test (docs/adr-031): a swing is committed. Every melee weapon and
// tool swung at a run while the player does everything they can to get out of
// it -- turning the camera, running sideways, jumping, changing hands -- and
// the blow asked for where it was aimed. build/commit_test.txt, exit code =
// failures.
int run_commit_test(const engine::TestRun&) {
    FILE* f = std::fopen("build/commit_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[512];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    g_creatures.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();
    auto step = [&](float vx, float vz, bool jump) {        // the window's order: physics, the body, the swing
        step_window_physics(dt, tsim, vx, vz, jump, 0.0f);
        update_character(dt, tsim, vx, vz);
        place_walk_camera(dt);
        tsim += dt;
        if (g_swing.update(dt)) { land_swing(tsim); return true; }
        return false;
    };
    for (int i = 0; i < 90; ++i) step(0.0f, 0.0f, false);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    auto ready = [&](const char* id) {
        g_swing.clear();
        g_arm = ThrowArm();
        g_throw.cancel();
        g_physics.place_character(home[0], home[1] + 0.2f, home[2]);
        if (id) equip_item(id);
        else if (!bare_handed()) g_surv.use_slot(g_surv.equipped());
        for (int i = 0; i < 40; ++i) step(0.0f, 0.0f, false);
    };
    std::fprintf(f, "A. at a jog, everything done to get out of it\n");
    const char* all[] = {nullptr, "axe", "stone_axe", "club", "spear", "hunting_knife", "horn_pick"};
    const float yaw = 0.7f, fx = std::sin(yaw), fz = std::cos(yaw), sx = fz, sz = -fx;
    for (const char* id : all) {
        const std::string name = id ? id : "fist";
        if (id && g_items.find(id) < 0) { check(false, name + ": no such item"); continue; }
        ready(id);
        g_camera.yaw = yaw;
        g_camera.pitch = -0.05f;
        for (int i = 0; i < 15; ++i) step(fx * kJogSpeed, fz * kJogSpeed, false);
        const engine::player::ToolStats tool = hand_tool();
        const int slot = g_surv.equipped();
        const float a[3] = {g_feet[0], g_feet[1], g_feet[2]};
        start_swing(tool);
        float turned = 0.0f, aside = 0.0f, ahead = 0.0f, held = 0.0f, landed = -1.0f;
        int up = 0;
        bool same = true;
        while (swing_locked() && held < 3.0f) {
            g_camera.yaw += 0.08f;
            use_hotbar_slot(slot == 0 ? 1 : 0);
            same = same && g_surv.equipped() == slot;
            const bool hit = step(sx * kJogSpeed, sz * kJogSpeed, true);
            held += dt;
            if (hit) landed = held;
            turned = (std::max)(turned, std::fabs(g_char_yaw - yaw));
            const float dx = g_feet[0] - a[0], dz = g_feet[2] - a[2];
            aside = (std::max)(aside, std::fabs(dx * sx + dz * sz));
            ahead = dx * fx + dz * fz;
            if (!g_physics.character_supported()) ++up;
        }
        const float b[3] = {g_feet[0], g_feet[1], g_feet[2]};
        for (int i = 0; i < 12; ++i) step(sx * kJogSpeed, sz * kJogSpeed, false);
        const float after = (g_feet[0] - b[0]) * sx + (g_feet[2] - b[2]) * sz;
        const engine::Move* m = g_moves.find(tool.move);
        const float want = tool.impact_s + tool.free_s, way = m ? m->travel(1.0f) : 0.0f;
        std::snprintf(buf, sizeof buf, "%-13s held %.2f s (blow at %.2f): turned %.3f rad, %.2f m aside, %.2f m on, off the ground %d frames, hands kept %d; free, %.2f m aside in 0.2 s",
                      name.c_str(), held, landed, turned, aside, ahead, up, int(same), after);
        check(std::fabs(held - want) < 1.6f * dt && std::fabs(landed - tool.impact_s) < 1.6f * dt && turned < 1e-3f && aside < 0.15f &&
                  ahead < way + 0.6f && up <= 2 && same && after > 0.6f, buf);
    }

    std::fprintf(f, "\nB. the blow goes where it was aimed\n");
    int kind = -1;
    for (size_t k = 0; g_creatures_ok && k < g_creature_table.kinds.size(); ++k)
        if (g_creature_table.kinds[k].id == "amalthea") kind = int(k);
    check(kind >= 0, "there is a sheep to strike");
    for (int c = 0; kind >= 0 && c < 2; ++c) {
        ready("club");
        g_creatures.clear();
        g_camera.yaw = yaw;
        g_camera.pitch = -0.35f;
        place_walk_camera(0.0f);
        uint32_t id[2] = {0, 0};
        for (int s = 0; s < 2; ++s) {              // one ahead, one behind
            const float k = s ? -1.6f : 1.6f, x = g_feet[0] + fx * k, z = g_feet[2] + fz * k;
            const float p[3] = {x, g_world.ground_below(x, z, g_feet[1] + 2.0f), z};
            id[s] = g_creatures.spawn_at(kind, p, yaw, g_clock.seconds(), 0);
            if (engine::mobs::Mob* mob = g_creatures.find_live(id[s])) mob->health = 200.0f;
        }
        if (c == 0) start_swing(hand_tool());
        else g_swing.begin(hand_tool());           // the control: no aim kept, as it was before
        for (int i = 0; g_swing.busy() && i < 120; ++i) {
            if (i == 6) g_camera.yaw = yaw + 3.1415927f;
            step(0.0f, 0.0f, false);
        }
        float lost[2] = {0, 0};
        for (int s = 0; s < 2; ++s) if (const engine::mobs::Mob* mob = g_creatures.find_live(id[s])) lost[s] = 200.0f - mob->health;
        std::snprintf(buf, sizeof buf, "%s, the camera turned right round before it lands: the sheep ahead loses %.0f, the one behind %.0f",
                      c == 0 ? "B1 aimed" : "B2 the control, no aim kept", lost[0], lost[1]);
        check(c == 0 ? lost[0] > 1.0f && lost[1] == 0.0f : lost[0] == 0.0f && lost[1] > 1.0f, buf);
    }
    g_creatures.clear();

    std::fprintf(f, "\nC. in the air\n");
    {
        ready("club");
        g_camera.yaw = yaw;
        for (int i = 0; i < 15; ++i) step(fx * kJogSpeed, fz * kJogSpeed, false);
        for (int i = 0; i < 6; ++i) step(fx * kJogSpeed, fz * kJogSpeed, i == 0);
        const float a[2] = {g_feet[0], g_feet[2]};
        start_swing(hand_tool());
        float air = 0.0f;
        while (!g_physics.character_supported() && air < 1.0f) { step(0.0f, 0.0f, false); air += dt; }
        const float went = (g_feet[0] - a[0]) * fx + (g_feet[2] - a[1]) * fz;
        std::snprintf(buf, sizeof buf, "swung in a running jump, it flies on %.2f m in %.2f s with the keys let go", went, air);
        check(air > 0.1f && went > 0.8f * kJogSpeed * air, buf);
    }
    g_swing.clear();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

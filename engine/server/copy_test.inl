// --copy-test (docs/adr-036 phase 3): the window with a player's COPY of the world drawn
// in place of the host's (--draw-mirror), through its own functions. The same stretch of
// ground from both, as stills to be held against each other; then a fight, a death, a tree
// felled, digging, and waking elsewhere, at 0 and at 150 ms with 2% lost: what is seen
// against what the host did. build/copy_test.txt, exit code = failures; stills
// build/copy_host.bmp, copy_copy.bmp, copy_fight_<ms>.bmp, copy_fall_<ms>.bmp.
int run_copy_world() {
    FILE* f = std::fopen("build/copy_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[500];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    // How many squares of 8 x 8 pixels differ by over 16 levels in the mean. Pixel by pixel
    // two stills of ONE world differ on a hundredth of them, along every edge there is.
    auto bmp_diff = [](const char* a, const char* b) -> int {
        auto rd = [](const char* p) {
            std::vector<uint8_t> v;
            if (FILE* q = std::fopen(p, "rb")) {
                std::fseek(q, 0, SEEK_END);
                v.resize(size_t(std::ftell(q)));
                std::fseek(q, 0, SEEK_SET);
                if (std::fread(v.data(), 1, v.size(), q) != v.size()) v.clear();
                std::fclose(q);
            }
            return v;
        };
        const std::vector<uint8_t> A = rd(a), B = rd(b);
        if (A.size() != B.size() || A.size() < 54) return 1 << 20;
        int32_t w = 0, h = 0;
        uint32_t off = 0;
        uint16_t bpp = 0;
        std::memcpy(&off, A.data() + 10, 4);
        std::memcpy(&w, A.data() + 18, 4);
        std::memcpy(&h, A.data() + 22, 4);
        std::memcpy(&bpp, A.data() + 28, 2);
        h = std::abs(h);
        const size_t px = bpp / 8, row = (size_t(w) * px + 3) / 4 * 4;
        if (A.size() < off + row * size_t(h)) return 1 << 20;
        int n = 0;
        for (int y = 0; y + 8 <= h; y += 8)
            for (int x = 0; x + 8 <= w; x += 8) {
                int d[3] = {0, 0, 0};
                for (int k = 0; k < 64; ++k)
                    for (int c = 0; c < 3; ++c) {
                        const size_t o = off + size_t(y + k / 8) * row + size_t(x + k % 8) * px + size_t(c);
                        d[c] += int(A[o]) - int(B[o]);
                    }
                n += (std::max)((std::max)(std::abs(d[0]), std::abs(d[1])), std::abs(d[2])) > 16 * 64;
            }
        return n;
    };
    engine::Drops& D = g_world.drops();
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    std::string err;
    g_creatures.clear();
    g_creature_table.spawns.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_world.set_game_time(g_clock.seconds());
    g_world.set_sea_state(0.0f);
    g_world.set_rain(0.0f);
    g_renderer.set_vsync(false);
    g_renderer.set_ev100_fixed(14.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_link_live = true;
    size_t frames = 0;
    // The window's order.
    auto tick = [&]() {
        MSG msg = {};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        link_frame(tsim, dt);
        step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
        update_character(dt, tsim, 0.0f, 0.0f);
        g_clock.run(dt);
        g_world.set_game_time(g_clock.seconds());
        fires_frame(dt);
        place_walk_camera(dt);
        publish_character();
        felling_frame(g_feet[0], g_feet[2]);
        drops_frame(dt);
        thrown_frame(dt);
        build_frame(dt);
        build_lights_frame();
        creatures_frame(dt, false, float(g_res_w) / float(g_res_h));
        copy_host_frame(tsim);
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), drawn_time(tsim), v);
        g_renderer.render(v);
        if (g_nav_ok) g_nav.update(g_feet[0], g_feet[2], kNavRadius);
        tsim += dt;
        ++frames;
    };
    auto run = [&](float s) { for (float t = 0.0f; t < s; t += dt) tick(); };
    auto still = [&](const char* path, float t) {
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), t, v);
        if (!g_renderer.capture(v, path, err)) check(false, std::string(path) + ": " + err);
    };
    auto stand = [&](float x, float z) {
        g_physics.place_character(x, g_world.ground_below(x, z, g_world.ground().height(x, z) + 3.0f) + 0.3f, z);
        run(0.7f);
    };
    auto look_at = [&](const float p[3]) {
        for (int i = 0; i < 40; ++i) {                   // the camera swings round the player as it turns
            const float dx = p[0] - g_camera.x, dy = p[1] - g_camera.y, dz = p[2] - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            place_walk_camera(0.0f);
        }
    };
    auto hold = [&](const char* id) {
        const int item = g_items.find(id);
        if (g_surv.inventory().count_of(item) == 0) g_surv.give(item, 1);
        g_surv.use_slot(g_surv.equipped());              // hands empty, then this in them
        equip_from_bag(item, g_me);
    };
    auto swing = [&]() {
        g_swing.clear();
        g_swing.begin(hand_tool());
        for (int i = 0; i < 120; ++i) { if (g_swing.update(dt)) { land_swing(tsim); break; } tick(); }
        g_swing.clear();
    };
    auto on_ground = [&](float x, float z, float p[3]) { p[0] = x; p[2] = z; p[1] = g_world.ground_below(x, z, g_world.ground().height(x, z) + 3.0f); };
    auto spawn = [&](const char* kind, float dx, float dz) {
        float p[3];
        on_ground(g_feet[0] + dx, g_feet[2] + dz, p);
        return g_creatures.spawn_at(g_creature_table.find(kind), p, std::atan2(-dx, -dz), g_clock.seconds());
    };
    const float upright[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    // Down the way it leans, as the axe leaves one.
    auto fell = [&](const worldgen::TreeInstance& t) {
        float q[4];
        engine::tree_standing_rotation(t, q);
        const float lean[3] = {2.0f * (q[0] * q[1] - q[2] * q[3]), 0.0f, 2.0f * (q[1] * q[2] + q[0] * q[3])};
        check(g_felling.fell_toward(t.id, lean, false), "a tree is felled");
    };

    // --- the same place, from both ---
    want_copy(false);
    stand(g_spawn.x, g_spawn.z);
    {
        float p[3];
        on_ground(g_feet[0] - 1.6f, g_feet[2] + 4.0f, p);
        g_structures.place(g_pieces.find("workbench"), p, upright, g_clock.seconds(), true);
        on_ground(g_feet[0] + 2.2f, g_feet[2] + 5.0f, p);
        g_structures.place(g_pieces.find("campfire"), p, upright, g_clock.seconds(), true);
        for (int i = 0; i < 3; ++i) {
            on_ground(g_feet[0] - 3.0f + 2.0f * float(i), g_feet[2] + 8.0f, p);
            g_structures.place(g_pieces.find(i == 1 ? "wood_window_1x2" : "wood_wall_2x2"), p, upright, g_clock.seconds(), true);
        }
        on_ground(g_feet[0] - 0.2f, g_feet[2] + 3.0f, p);
        g_world.dig(p[0], p[1], p[2], 0.8f, -4.0f, 1);
        on_ground(g_feet[0] + 0.9f, g_feet[2] + 2.6f, p);
        p[1] += 0.6f;
        D.add("wood", 6, p, g_clock.seconds());
        on_ground(g_feet[0] + 1.7f, g_feet[2] + 2.9f, p);
        p[1] += 0.6f;
        D.add("copper_ore", 3, p, g_clock.seconds());
        const float lies[3] = {0.0f, 0.0f, 0.0f};
        on_ground(g_feet[0] + 0.3f, g_feet[2] + 2.2f, p);
        p[1] += 0.5f;
        D.throw_held("spear", p, upright, lies, lies, false, g_clock.seconds());
        // The nearest tree there is, down and lying.
        const worldgen::TreeInstance* t = nullptr;
        float best = 1.0e9f;
        for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
            const float d = std::hypot(k.x - g_feet[0], k.z - g_feet[2] - 14.0f);
            if (d < best) { best = d; t = &k; }
        }
        if (t) fell(*t);
    }
    const uint32_t ewe = spawn("amalthea", 3.6f, 3.4f), man = spawn("satyr", -3.4f, 5.4f);
    // They stand there: their minds are not asked.
    auto quiet = [&](float s) {
        for (float t = 0.0f; t < s; t += dt) {
            link_frame(tsim, dt);
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            felling_frame(g_feet[0], g_feet[2]);
            drops_frame(dt);
            thrown_frame(dt);
            build_frame(dt);
            build_lights_frame();
            publish_creatures(0.0f, g_feet);
            copy_host_frame(tsim);
            engine::ViewConstants v = {};
            fill_view(g_camera, float(g_res_w), float(g_res_h), drawn_time(tsim), v);
            g_renderer.render(v);
            tsim += dt;
        }
    };
    const float mid[3] = {g_feet[0], g_feet[1] + 0.8f, g_feet[2] + 5.0f};
    look_at(mid);
    run(0.1f);
    look_at(mid);
    quiet(14.0f);                                         // the tree is down, its crown gone
    look_at(mid);
    const engine::Camera view = g_camera;
    // Held still: what drifts by itself is held off, and no body is in it but theirs.
    g_renderer.set_ambient_field(false);
    g_renderer.set_clouds(false);
    g_renderer.character().set_pose(std::vector<float>(), false);
    g_camera = view;
    const float when = 100.0f;
    still("build/copy_host0.bmp", when);
    still("build/copy_host.bmp", when);
    const int floor = bmp_diff("build/copy_host0.bmp", "build/copy_host.bmp");
    want_copy(true);
    copy_settle();
    check(drawing_copy() && drawn_world().ground().field_id() == g_world.ground().field_id(), "the copy is what is drawn");
    g_camera = view;
    still("build/copy_copy.bmp", when);
    const int off = bmp_diff("build/copy_host.bmp", "build/copy_copy.bmp");
    std::snprintf(buf, sizeof buf, "the same place from the host's world and from the copy: %d squares of the picture differ, against %d between two of the host's", off, floor);
    check(off <= floor + 2 && floor < 20, buf);
    {
        std::vector<std::string> how;
        const float at[2] = {g_feet[0], g_feet[2]};
        const size_t n = sv::differences(world_stores(), g_mirror->stores, at, 100.0f, 5, how);
        for (const std::string& h : how) std::fprintf(f, "      %s\n", h.c_str());
        check(n == 0, "... and thing by thing they are the same (" + std::to_string(n) + ")");
        check(drawn_mobs().size() == 2 && drawn_mob(ewe) && drawn_mob(man) && drawn_builds().pieces().size() == g_structures.pieces().size() &&
                  drawn_drops().drops().size() >= 3 && !g_mirror->picture.wood().empty() && g_piece_light.size() == 1,
              "two creatures, what is built with its fire lit, three things lying there and a felled tree are in it");
    }
    // THE HOST'S WORLD CHANGES AND NOBODY IS TOLD: not a square of the picture may.
    // Then they are told, and it does. So it is the copy that is drawn, all of it.
    {
        auto draw = [&](const char* path) {
            build_frame(0.0f);
            build_lights_frame();
            felling_draw();
            thrown_lights();
            publish_creatures(0.0f, g_feet);
            g_camera = view;
            g_renderer.character().set_pose(std::vector<float>(), false);
            still(path, when);
        };
        draw("build/copy_before.bmp");
        const engine::build::Placed bench = g_structures.pieces().front();
        const float wall[3] = {bench.pos[0] + 2.4f, bench.pos[1], bench.pos[2] - 0.6f}, hole[3] = {g_feet[0] + 1.6f, g_world.ground_below(g_feet[0] + 1.6f, g_feet[2] + 2.2f, g_feet[1] + 3.0f), g_feet[2] + 2.2f};
        for (const engine::build::Placed& q : std::vector<engine::build::Placed>(g_structures.pieces())) g_structures.remove(q.id);
        const uint32_t up = g_structures.place(g_pieces.find("wood_wall_2x2"), wall, upright, g_clock.seconds(), true);
        g_world.dig(hole[0], hole[1], hole[2], 1.2f, -4.0f, 1);
        D.clear();
        g_creatures.remove(ewe);
        g_creatures.remove(man);
        draw("build/copy_untold.bmp");
        const int untold = bmp_diff("build/copy_before.bmp", "build/copy_untold.bmp");
        quiet(1.0f);
        draw("build/copy_told.bmp");
        const int told = bmp_diff("build/copy_before.bmp", "build/copy_told.bmp");
        std::snprintf(buf, sizeof buf, "all of it taken away and other things put there: %d squares differ before the copy is told, %d once it is", untold, told);
        check(untold <= floor + 2 && told > 200, buf);
        check(drawn_mobs().empty() && drawn_drops().drops().empty() && drawn_builds().pieces().size() == 1 && g_piece_light.empty(), "... and of what there was nothing is left, its fire's light neither");
        g_structures.remove(up);
    }
    g_renderer.set_ambient_field(true);
    g_renderer.set_clouds(true);
    g_creatures.clear();

    const struct { float ping, loss; const char* name; } lines[] = {{0.0f, 0.0f, "0"}, {0.15f, 0.02f, "150"}};
    for (const auto& L : lines) {
        std::fprintf(f, "\nAt %s ms, %.0f%% lost\n", L.name, double(L.loss) * 100.0);
        g_link.rough(L.ping, L.loss);
        g_surv.inventory().clear();
        D.clear();
        stand(g_spawn.x + (L.ping > 0.0f ? 24.0f : 12.0f), g_spawn.z);
        run(0.5f);

        // A fight: he strikes, and is seen to. What is seen is where he was a moment ago.
        {
            const uint32_t id = spawn("satyr", 0.4f, 2.2f);
            const uint64_t serial = g_creatures.find_live(id)->serial;
            const float head[3] = {g_feet[0] + 0.4f, g_feet[1] + 1.2f, g_feet[2] + 2.2f};
            look_at(head);
            int host_blows = 0, seen_blows = 0, gone = 0, cuts = 0;
            bool host_was = false, seen_was = false, shot = false;
            double worst = 0.0;
            std::deque<std::array<float, 3> > was;
            const int back = int(std::ceil((0.15f + L.ping * 0.5f + 0.35f) / dt));
            size_t known = 0;
            for (int i = 0; i < 60 * 8; ++i) {
                g_surv.rest();
                tick();
                const engine::mobs::Mob* m = g_creatures.find_live(id);
                if (!m) break;
                was.push_front({{m->pos[0], m->pos[1], m->pos[2]}});
                if (was.size() > size_t(back)) was.pop_back();
                float u = 0.0f;
                const bool host_now = g_combat.swing_u(id, kCreatureMoveAfter, u) && u < 0.0f;
                host_blows += host_now && !host_was;
                host_was = host_now;
                const engine::mobs::Mob* s = drawn_mob(id);
                if (!s || s->serial != serial) { gone += known > 0; continue; }
                ++known;
                // Somewhere on the way he has come: how far off the nearest place of it.
                double d = 1.0e9;
                for (size_t k = 0; k + 1 < was.size(); ++k) d = (std::min)(d, double(engine::Drops::path_distance(s->pos, s->pos, was[k].data(), was[k + 1].data())));
                worst = (std::max)(worst, d);
                const BodyNow b = body_now(*s);
                cuts = (std::max)(cuts, int(b.body >> 44));
                const bool now = b.blow && b.u < 0.0f;
                seen_blows += now && !seen_was;
                seen_was = now;
                if (now && b.u > -0.25f && !shot) {
                    shot = true;
                    still((std::string("build/copy_fight_") + L.name + ".bmp").c_str(), drawn_time(tsim));
                }
            }
            std::snprintf(buf, sizeof buf, "a satyr makes %d blows and is seen to make %d; what is drawn of him was never more than %.2f m off the way he went, and never gone (%d) or jumped (%d)",
                          host_blows, seen_blows, worst, gone, cuts);
            // One may be on its way still as it ends.
            check(host_blows >= 2 && seen_blows >= host_blows - 1 && seen_blows <= host_blows && worst < 0.15 && gone == 0 && cuts == 0, buf);
            g_creatures.remove(id);
            run(0.8f);
            check(!drawn_mob(id) && g_corpses.empty(), "taken away, he is gone, and leaves no body");
        }
        // A death by the axe: alive till it is seen to die, one body, and the loot out of it as it bursts.
        {
            hold("stone_axe");
            g_creature_table.kinds[size_t(g_creature_table.find("amalthea"))].fears = engine::mobs::CreatureKind::Relation();   // it stands there
            const uint32_t id = spawn("amalthea", 0.0f, 1.8f);
            run(0.8f);
            engine::mobs::Mob* m = g_creatures.find_live(id);
            m->health = 1.0f;
            const uint64_t serial = m->serial;
            const engine::mobs::Mob dead = *m;
            int owed = 0;
            for (const auto& r : g_sim.roll_loot(dead)) owed += r.second;
            const uint64_t loot = g_sim.tally.loot, bursts = g_bursts;
            const engine::mobs::Mob* seen = drawn_mob(id);
            check(seen != nullptr, "a sheep is seen");
            const float at[3] = {seen ? seen->pos[0] : 0.0f, (seen ? seen->pos[1] : 0.0f) + 0.5f, seen ? seen->pos[2] : 0.0f}, ahead[3] = {0.0f, 0.0f, 1.0f};
            look_at(at);
            std::fprintf(f, "      %.2f m off, %s\n", double(std::hypot(at[0] - g_feet[0], at[2] - g_feet[2])), strike_creature(id, at, ahead, hand_tool()) ? "struck" : "NOT STRUCK");
            int nothing = 0, both = 0, bodies = 0;
            float burst_t = -1.0f, loot_t = -1.0f, t = 0.0f;
            bool had = false;
            for (; t < 9.0f && (burst_t < 0.0f || loot_t < 0.0f); t += dt) {
                const bool alive = drawn_mob(id) != nullptr;
                size_t lies = 0;
                for (const Corpse& c : g_corpses) lies += c.serial == serial;
                bodies = (std::max)(bodies, int(lies));
                if (!alive && lies && !had) had = true;
                nothing += !alive && !lies && burst_t < 0.0f && g_bursts == bursts;
                both += alive && lies;
                if (burst_t < 0.0f && g_bursts > bursts) burst_t = t;
                if (loot_t < 0.0f) for (const engine::Drops::Drop& d : drawn_drops().drops()) if (!d.gib) loot_t = t;
                tick();
            }
            std::snprintf(buf, sizeof buf, "a sheep killed by the axe is alive or a body in every frame (%d of neither, %d of both), %d body of it, which bursts after %.2f s with its loot %.2f s from that",
                          nothing, both, bodies, double(burst_t), double(loot_t - burst_t));
            check(had && nothing == 0 && both == 0 && bodies == 1 && burst_t > 0.0f && loot_t > 0.0f && std::fabs(loot_t - burst_t) < 0.1f, buf);
            std::snprintf(buf, sizeof buf, "... %d things, as rolled (%d)", int(g_sim.tally.loot - loot), owed);
            check(int(g_sim.tally.loot - loot) == owed, buf);
            run(2.0f);
        }
        // A tree.
        {
            const worldgen::TreeInstance* t = nullptr;
            float best = 1.0e9f;
            for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
                const float d = std::hypot(k.x - g_feet[0], k.z - g_feet[2]);
                if (d > 5.0f && k.height > 8.0f && d < best) { best = d; t = &k; }
            }
            const worldgen::TreeInstance tree = *t;
            const float top[3] = {tree.x, tree.y + 0.4f * tree.height, tree.z};
            stand(tree.x - 9.0f, tree.z - 6.0f);
            look_at(top);
            run(0.5f);
            const size_t had = g_mirror->picture.wood().size();
            fell(tree);
            int missing = 0, twice = 0;
            bool shot = false;
            for (int i = 0; i < 60 * 12; ++i) {
                tick();
                bool stands = false;
                for (const worldgen::TreeInstance& k : g_mirror->world.tree_field().standing()) stands = stands || k.id == tree.id;
                const bool lies = g_mirror->picture.wood().size() > had;
                missing += !stands && !lies;
                twice += stands && lies;
                if (!shot && lies && !stands)
                    for (const engine::TreeGpuInstance& g : g_mirror->picture.wood())
                        if (std::fabs(1.0f - 2.0f * (g.rot[0] * g.rot[0] + g.rot[2] * g.rot[2])) < 0.75f && std::hypot(g.pos[0] - tree.x, g.pos[2] - tree.z) < 6.0f && !shot) {
                            shot = true;
                            still((std::string("build/copy_fall_") + L.name + ".bmp").c_str(), drawn_time(tsim));
                        }
            }
            std::snprintf(buf, sizeof buf, "a tree felled stands or falls in every frame drawn (%d of neither, %d of both)", missing, twice);
            check(missing == 0 && twice == 0 && shot, buf);
        }
        // Their own hole, that very frame.
        {
            stand(g_spawn.x + (L.ping > 0.0f ? 24.0f : 12.0f), g_spawn.z + 1.0f);
            hold("horn_pick");
            for (int k = 0; k < 8; ++k) {
                const float a = 0.7854f * float(k);
                float at[3];
                on_ground(g_feet[0] - 1.2f * std::sin(a), g_feet[2] - 1.2f * std::cos(a), at);
                look_at(at);
                float fwd[3], right[3], up[3], hand[3];
                g_camera.basis(fwd, right, up);
                chop_origin(hand);
                if (swing_query(hand, fwd, hand_tool()).empty()) break;
            }
            const uint64_t serial = g_world.dig_serial(), seen = g_mirror->world.dig_serial();
            const uint64_t guessed = g_mirror->mirror.tally.guessed;
            swing();
            const bool now = g_mirror->world.dig_serial() > seen, host = g_world.dig_serial() > serial;
            for (int i = 0; i < 3; ++i) swing();
            run(3.0f + 4.0f * L.ping);
            std::snprintf(buf, sizeof buf, "a hole is seen as the pick lands (%s), %s; of %d guesses %d were as the host had it, and none is left", now ? "yes" : "no",
                          host ? "as the host makes it" : "before the host has heard of it", int(g_mirror->mirror.tally.guessed - guessed), int(g_mirror->mirror.tally.guessed_right));
            check(now && host == (L.ping <= 0.0f) && g_mirror->mirror.tally.guessed > guessed && g_mirror->mirror.guesses() == 0, buf);
        }
        // Killed, they wake somewhere else, and whoever sees them is told it was no walk.
        {
            const uint64_t jumps = g_feed.tally.jumps;
            die_and_wake();
            check(g_feed.tally.jumps == jumps + 1, "waking elsewhere is said to be no walk");
            run(1.0f);
        }
        std::vector<std::string> how;
        const float at[2] = {g_feet[0], g_feet[2]};
        run(1.5f);
        size_t n = 1;
        for (int i = 0; i < 40 && n; ++i) { run(0.25f); how.clear(); n = sv::differences(world_stores(), g_mirror->stores, at, 100.0f, 5, how); }
        for (const std::string& h : how) std::fprintf(f, "      %s\n", h.c_str());
        check(n == 0, "after all of it the copy is the host's, thing by thing (" + std::to_string(n) + ")");
    }
    // A save loaded, and the tables made again, while the copy is what is drawn.
    std::fprintf(f, "\nLoaded and reloaded\n");
    auto caught_up = [&](const char* what) {
        float t = 0.0f;
        for (; t < 30.0f && !copy_caught_up(); t += dt) tick();
        std::vector<std::string> how;
        const float at[2] = {g_feet[0], g_feet[2]};
        size_t n = 1;
        for (int i = 0; i < 40 && n; ++i) { run(0.25f); how.clear(); n = sv::differences(world_stores(), g_mirror->stores, at, 100.0f, 5, how); }
        for (const std::string& h : how) std::fprintf(f, "      %s\n", h.c_str());
        std::snprintf(buf, sizeof buf, "%s, the copy is the host's again after %.1f s (%zu differences), with %zu pieces, %zu bricks and %zu things lying", what, double(t), n,
                      drawn_builds().pieces().size(), drawn_world().edits().brick_count(), drawn_drops().drops().size());
        check(drawing_copy() && copy_caught_up() && n == 0 && drawn_builds().pieces().size() == g_structures.pieces().size() &&
                  drawn_world().edits().brick_count() == g_world.edits().brick_count(), buf);
    };
    {
        float p[3];
        on_ground(g_feet[0] + 2.0f, g_feet[2] + 2.0f, p);
        g_structures.place(g_pieces.find("workbench"), p, upright, g_clock.seconds(), true);
        run(0.3f);
        check(save_world("build/copy_test_w", err), "saved " + err);
        const size_t pieces = g_structures.pieces().size(), bricks = g_world.edits().brick_count();
        g_structures.place(g_pieces.find("wood_wall_2x2"), p, upright, g_clock.seconds(), true);
        g_world.dig(p[0] + 9.0f, p[1], p[2], 3.0f, -4.0f, 1);
        run(0.5f);
        const WorldLoad wl = load_world("build/copy_test_w");
        check(wl.any && !copy_caught_up(), "loaded, it has to be told again " + wl.err);
        caught_up("a save loaded");
        check(g_structures.pieces().size() == pieces && g_world.edits().brick_count() == bricks, "... which is what was saved");
        copy_close();
        check(!drawing_copy() && !g_mirror && copy_wanted(), "closed for the tables to be read again");
        caught_up("made anew");
    }
    // Off again.
    g_link.rough(0.0f, 0.0f);
    want_copy(false);
    run(0.5f);
    check(!drawing_copy() && !g_mirror && !g_sim.watched && g_renderer.world() == &g_world, "switched off, the host's own world is drawn, and the copy is gone");
    g_link_live = false;
    std::fprintf(f, "\n%s: %d failed; %zu frames\n", fails ? "FAILURES" : "ALL PASSED", fails, frames);
    std::fclose(f);
    return fails;
}

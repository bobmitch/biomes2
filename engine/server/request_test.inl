// --request-test (docs/adr-036 phase 3, engine/server/link.h): what a player does to
// the world, through the window's own functions -- the swing, E, the hammer -- with
// the line as the window has it: a frame of it a frame, and nothing waited for.
// First through memory, then at 150 ms and 2% loss, then 25%. Whatever the line, each thing
// happens once, the wood in the world is the wood there was, and what is asked for
// is not there until it is answered. build/request_test.txt; exit code = failures.
int run_request_test(const engine::TestRun&) {
    std::remove("build/request_test.txt");
    FILE* f = std::fopen("build/request_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[400];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    engine::Drops& D = g_world.drops();
    const float dt = 1.0f / 60.0f;
    float tsim = 0.0f;
    g_creatures.clear();
    g_creature_table.spawns.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_world.set_game_time(g_clock.seconds());
    g_world.set_rain(0.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.5f, g_spawn.z);
    load_world_for_test();
    auto tick = [&]() {                                  // the window's order
        link_frame(tsim, dt);
        step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
        update_character(dt, tsim, 0.0f, 0.0f);
        g_clock.run(dt);
        g_world.set_game_time(g_clock.seconds());
        place_walk_camera(dt);
        publish_character();
        felling_frame(g_feet[0], g_feet[2]);
        drops_frame(dt);
        build_frame(dt);
        if (g_creatures_ok) publish_creatures(dt, g_feet);
        tsim += dt;
    };
    // Until everything is answered and in the bag; how long the answers took.
    auto wait = [&]() {
        float s = 0.0f, answered = 0.0f;
        for (; s < 12.0f && (g_link.waiting() || D.pulling()); s += dt) { tick(); if (g_link.waiting()) answered = s + dt; }
        return answered;
    };
    auto stand = [&](float x, float z) {
        g_physics.place_character(x, g_world.ground_below(x, z, g_world.ground().height(x, z) + 3.0f) + 0.3f, z);
        for (int i = 0; i < 40; ++i) tick();
    };
    auto look_at = [&](const float p[3]) {
        for (int i = 0; i < 40; ++i) {                   // the camera swings round the player as it turns
            const float dx = p[0] - g_camera.x, dy = p[1] - g_camera.y, dz = p[2] - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            place_walk_camera(0.0f);
        }
    };
    const int wood = g_items.find("wood"), stone = g_items.find("stone"), axe = g_items.find("stone_axe"), pick = g_items.find("horn_pick"),
              hammer = g_items.find("hammer");
    auto hold = [&](int item) {
        if (g_surv.inventory().count_of(item) == 0) g_surv.give(item, 1);
        g_surv.use_slot(g_surv.equipped());              // hands empty, then this in them
        equip_from_bag(item, g_me);
    };
    // Every piece of wood there is: carried, lying, in a grave, and in what is built.
    auto in_bag = [&](int item) { return g_surv.inventory().count_of(item) + g_surv.inventory().spoken_for(item); };
    auto all_wood = [&]() {
        int n = in_bag(wood);
        for (const engine::Drops::Drop& d : D.drops()) {
            if (d.item == "wood" && !d.gib && !d.going) n += d.count;
            for (const auto& c : d.contents) if (c.item == "wood") n += c.count;
        }
        for (const engine::build::Placed& q : g_structures.pieces()) {
            const int r = g_sim.recipe_of(int(q.type));
            if (r < 0) continue;
            for (const auto& c : g_recipes[size_t(r)].cost) if (c.item == "wood" && !g_pieces[int(q.type)].fuelled()) n += c.count;
        }
        return n;
    };
    auto swing = [&]() {
        g_swing.clear();
        g_swing.begin(hand_tool());
        for (int i = 0; i < 120; ++i) { if (g_swing.update(dt)) { land_swing(tsim); break; } tick(); }
        g_swing.clear();
    };
    auto build_as = [&](const char* id, const float at[3]) {
        build_refresh_menu();
        build_select(id);
        look_at(at);
        build_frame(0.0f);
        return g_ghost.ok;
    };
    auto sheep = [&](float health) {
        const float at[3] = {g_feet[0], g_feet[1] + 0.1f, g_feet[2] + 1.8f};
        const uint32_t id = g_creatures.spawn_at(g_creature_table.find("amalthea"), at, 0.0f, g_clock.seconds());
        g_creatures.find_live(id)->health = health;
        const float mid[3] = {at[0], at[1] + 0.5f, at[2]};
        look_at(mid);
        return id;
    };

    g_link_live = true;
    float off = 0.0f;
    const struct { float ping, loss; const char* how; } lines[] = {{0.0f, 0.0f, "Through memory"}, {0.15f, 0.02f, "At 150 ms and 2% loss"},
                 {0.15f, 0.25f, "At 150 ms and 25% loss"}};
    for (const auto& L : lines) {
        const bool slow = L.ping > 0.0f;
        std::fprintf(f, "\n%s\n", L.how);
        g_link.rough(L.ping, L.loss);
        const sv::Host::Tally was = g_server.tally;
        const float home[2] = {g_spawn.x + off, g_spawn.z};
        off += 9.0f;
        g_surv.inventory().clear();
        D.clear();
        stand(home[0], home[1]);

        // A creature: blood at once, its health when the host says.
        {
            hold(axe);
            uint32_t id = sheep(500.0f);
            const float ahead[3] = {0.0f, 0.0f, 1.0f};
            const uint64_t before = g_server.tally.done;
            strike_creature(id, g_creatures.find_live(id)->pos, ahead, hand_tool());
            const engine::mobs::Mob* m = g_creatures.find_live(id);
            const bool yet = m && m->health < 500.0f;
            const float took = wait();
            m = g_creatures.find_live(id);
            const float want = 500.0f - hand_tool().flesh() * creature_through(m ? m->kind : 0, hand_tool());
            std::snprintf(buf, sizeof buf, "a blow takes %.1f off a sheep, once, %s (%.2f s)", m ? 500.0 - double(m->health) : -1.0,
                          slow ? "when it is answered" : "there and then", double(took));
            check(m && std::fabs(m->health - want) < 0.01f && yet == !slow && g_server.tally.done == before + 1, buf);
            g_creatures.remove(id);
            // Killed by a swing: its loot, once.
            id = sheep(1.0f);
            const engine::mobs::Mob dead = *g_creatures.find_live(id);
            int owed = 0, lies = 0;
            for (const auto& r : g_sim.roll_loot(dead)) owed += r.second;
            const uint64_t loot = g_sim.tally.loot;
            swing();
            wait();
            corpses_pay_all();
            lies = int(g_sim.tally.loot - loot);
            std::snprintf(buf, sizeof buf, "one swing kills one, and it leaves its %d things once (%d)", owed, lies);
            check(!g_creatures.find_live(id) && lies == owed, buf);
            D.clear();
        }
        // A tree, by the swing, until it falls.
        {
            const worldgen::TreeInstance* t = nullptr;
            float best = 1.0e9f;
            for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
                const float d = std::hypot(k.x - home[0], k.z - home[1]);
                if (g_sim.props.species[size_t(k.species)].hardness <= 2 && std::fabs(g_world.ground().height(k.x, k.z - 1.6f) - k.y) < 0.4f && d < best) { best = d; t = &k; }
            }
            check(t != nullptr, "a tree to fell");
            if (t) {
                const worldgen::TreeInstance tree = *t;
                stand(tree.x, tree.z - 1.6f);
                hold(axe);
                const size_t down = g_felling.felled();
                float health = 0.0f, taken = 0.0f;
                g_felling.tree_damage(tree.id, taken, health);
                int n = 0;
                const uint32_t falls = sound_posts("tree_fall");
                for (; n < 40 && g_felling.felled() == down; ++n) {
                    const float mid[3] = {tree.x, g_feet[1] + 1.2f, tree.z};
                    look_at(mid);
                    swing();
                    wait();
                }
                const int need = int(std::ceil(health / (hand_tool().damage * action_effect(engine::player::Action::Chop, engine::player::Effect::DamageMult)) - 1e-3f));
                std::snprintf(buf, sizeof buf, "a tree of %.0f health falls to %d swings, as it should to %d or fewer, and is heard to once", double(health), n, need);
                check(g_felling.felled() == down + 1 && n <= need && n >= 1 && sound_posts("tree_fall") == falls + 1, buf);
            }
            stand(home[0], home[1]);
        }
        // The ground, by the swing of a pick.
        {
            hold(pick);
            // Ground with nothing standing on it, which would take the swing instead.
            for (int k = 0; k < 8; ++k) {
                const float a = 0.7854f * float(k), x = g_feet[0] - 1.2f * std::sin(a), z = g_feet[2] - 1.2f * std::cos(a);
                const float at[3] = {x, g_world.ground_below(x, z, g_feet[1] + 1.0f), z};
                look_at(at);
                float fwd[3], right[3], up[3], hand[3];
                g_camera.basis(fwd, right, up);
                chop_origin(hand);
                if (swing_query(hand, fwd, hand_tool()).empty()) break;
            }
            const size_t had = g_world.edits().edited_voxels();
            const uint64_t serial = g_world.dig_serial();
            swing();
            const bool yet = g_world.dig_serial() != serial;
            const float took = wait();
            std::snprintf(buf, sizeof buf, "a pick takes one hole out of the ground, %zu points of it, %s (%.2f s)", g_world.edits().edited_voxels() - had,
                          slow ? "when it is answered" : "there and then", double(took));
            check(g_world.dig_serial() == serial + 1 && g_world.edits().edited_voxels() > had && yet == !slow, buf);
        }
        // The hammer: clicked twice at once, one piece, paid for once.
        {
            g_surv.inventory().clear();
            g_surv.give(wood, 45);
            g_surv.give(stone, 10);
            hold(hammer);
            const int total = all_wood();
            const size_t had = g_structures.pieces().size();
            const float at[3] = {g_feet[0] + 2.2f, g_world.ground_below(g_feet[0] + 2.2f, g_feet[2] + 0.5f, g_feet[1] + 2.0f), g_feet[2] + 0.5f};
            const bool can = build_as("workbench", at);
            const int before = in_bag(wood);
            build_place();
            if (slow) build_place();
            const bool yet = g_structures.pieces().size() > had;
            const int free_now = g_surv.inventory().count_of(wood);
            const float took = wait();
            const int cost = before - in_bag(wood);
            std::snprintf(buf, sizeof buf, "%s puts up one workbench for %d wood%s (%.2f s; %s)", slow ? "clicked twice before it is answered, the hammer" : "the hammer", cost,
                          slow ? ", which is spoken for meanwhile and stays in the bag" : "", double(took), g_ghost.why.c_str());
            check(can && g_structures.pieces().size() == had + 1 && cost > 0 && yet == !slow && free_now == before - cost && all_wood() == total, buf);
            // Asked for from here, but they have gone by the time it is heard.
            if (slow) {
                const float by[3] = {g_feet[0] - 1.5f, g_world.ground_below(g_feet[0] - 1.5f, g_feet[2] + 1.5f, g_feet[1] + 2.0f), g_feet[2] + 1.5f};
                const bool ok = build_as("wood_floor_2x2", by);
                const int w0 = in_bag(wood);
                build_place();
                g_physics.place_character(home[0] + 45.0f, g_world.ground().height(home[0] + 45.0f, home[1]) + 1.0f, home[1]);
                g_physics.character_position(g_feet);
                g_hud_msgs.clear();
                wait();
                check(ok && g_structures.pieces().size() == had + 1 && g_surv.inventory().count_of(wood) == w0 && all_wood() == total,
                      "a floor asked for by somebody 45 m away when it is heard is refused, and its wood is in the bag");
                stand(home[0], home[1]);
            }
            // And taken down, twice at once.
            hold(hammer);
            const engine::build::Placed bench = g_structures.pieces().back();
            const float mid[3] = {bench.pos[0], bench.pos[1] + 0.5f, bench.pos[2]};
            look_at(mid);
            build_remove();
            build_remove();
            wait();
            std::snprintf(buf, sizeof buf, "taken down again it is all back: %d wood", in_bag(wood));
            check(g_structures.pieces().size() == had && in_bag(wood) == before && all_wood() == total, buf);
        }
        // E: twice at once on a pile, on a fire.
        {
            const float at[3] = {g_feet[0] + 1.0f, g_feet[1] + 1.0f, g_feet[2] + 1.0f};
            const int had = in_bag(stone);
            D.add("stone", 7, at, g_clock.seconds());
            look_at(D.drops().back().pos);
            pick_up();
            pick_up();
            wait();
            std::snprintf(buf, sizeof buf, "E pressed twice on seven stones is seven stones (%d)", in_bag(stone) - had);
            check(in_bag(stone) == had + 7 && D.pulling() == 0, buf);
            // With room for three of them.
            engine::player::Inventory& bag = g_surv.inventory();
            const int stack = g_items[stone].stack;
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i) if (bag.at(i).empty()) bag.add_at(i, stone, stack);
            int most = bag.room_for(stone);
            bag.remove(stone, 3);
            most += 3;
            D.clear();
            D.add("stone", most + 4, at, g_clock.seconds());
            look_at(D.drops().back().pos);
            const int full = in_bag(stone);
            pick_up();
            wait();
            int left = 0;
            for (const engine::Drops::Drop& d : D.drops()) if (d.item == "stone") left += d.count;
            std::snprintf(buf, sizeof buf, "of %d with room for %d, %d go in and %d lie there", most + 4, most, in_bag(stone) - full, left);
            check(in_bag(stone) - full == most && left == 4, buf);
            D.clear();
            bag.clear();
            g_surv.give(wood, 20);
            g_surv.give(stone, 10);
            hold(hammer);
            const float hearth[3] = {g_feet[0] + 1.6f, g_world.ground_below(g_feet[0] + 1.6f, g_feet[2] - 0.6f, g_feet[1] + 2.0f), g_feet[2] - 0.6f};
            const bool can = build_as("campfire", hearth);
            build_place();
            wait();
            const uint32_t fire = g_build_placed;
            const float fuel = g_structures.fuel_left(fire, g_world.game_time());
            const int w0 = in_bag(wood);
            const engine::build::Placed* q = g_structures.find(fire);
            check(can && q, "a campfire goes up");
            if (q) {
                const float mid[3] = {q->pos[0], q->pos[1] + 0.15f, q->pos[2]};
                g_surv.use_slot(g_surv.equipped());
                look_at(mid);
                pick_up();
                if (slow) pick_up();
                wait();
                const float more = g_structures.fuel_left(fire, g_world.game_time()) - fuel;
                std::snprintf(buf, sizeof buf, "E on it puts %d wood on, and it is %.2f richer", w0 - in_bag(wood), double(more));
                check(w0 - in_bag(wood) == 1 && std::fabs(more - 1.0f) < 0.05f, buf);
            }
            g_structures.remove(fire);
        }
        // Saved, and killed, with things still on their way.
        {
            g_surv.inventory().clear();
            D.clear();
            g_surv.give(wood, 40);
            hold(hammer);
            const int total = all_wood();
            const float at[3] = {g_feet[0] + 2.2f, g_world.ground_below(g_feet[0] + 2.2f, g_feet[2] + 0.5f, g_feet[1] + 2.0f), g_feet[2] + 0.5f};
            bool can = build_as("workbench", at);
            build_place();
            std::string err;
            const bool saved = save_world("build/request_test_w", err);
            check(can && saved && g_link.waiting() == 0 && all_wood() == total, "a save waits for what has been asked: nothing is in two places or in none " + err);
            const uint32_t bench = g_build_placed;
            const float by[3] = {g_feet[0] - 1.5f, g_world.ground_below(g_feet[0] - 1.5f, g_feet[2] + 1.5f, g_feet[1] + 2.0f), g_feet[2] + 1.5f};
            can = build_as("wood_floor_2x2", by);
            build_place();
            g_surv.damage(1000.0f);
            die_and_wake();
            wait();
            const int now = all_wood();
            std::snprintf(buf, sizeof buf, "killed with a floor asked for, there is as much wood as there was (%d of %d, %d of it still carried)", now, total, in_bag(wood));
            check(can && now == total, buf);
            g_structures.remove(bench);
            if (g_structures.find(g_build_placed)) g_structures.remove(g_build_placed);
            stand(home[0], home[1]);
        }
        const sv::Host::Tally& h = g_server.tally;
        std::fprintf(f, "      the host did %llu, refused %llu, was asked again %llu times and out of turn %llu\n",
                     static_cast<unsigned long long>(h.done - was.done), static_cast<unsigned long long>(h.refused - was.refused),
                     static_cast<unsigned long long>(h.again - was.again), static_cast<unsigned long long>(h.early - was.early));
    }
    const sv::Link::Tally& T = g_link.tally;
    std::snprintf(buf, sizeof buf, "messages went (%llu, %llu bytes), %llu were lost, and none could not be read", static_cast<unsigned long long>(T.sent),
                  static_cast<unsigned long long>(T.bytes), static_cast<unsigned long long>(T.lost));
    check(T.sent > 30 && T.lost > 0 && T.bad == 0, buf);
    g_link.rough(0.0f, 0.0f);
    g_link_live = false;
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

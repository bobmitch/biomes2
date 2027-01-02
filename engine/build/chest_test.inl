// --chest-test: what is thrown out of a bag and where it lies, chests, and making things
// out of what is in one, through the window's own functions, its E key and its UI.
// build/chest_test.txt, exit code = failures; stills build/chest_*.bmp.
int run_chest_test(const engine::TestRun& args) {
    FILE* f = std::fopen("build/chest_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[500];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    using engine::Drops;
    using engine::player::CraftResult;
    typedef engine::player::Carried Carried;
    const float dt = 1.0f / 60.0f;
    const double day = 86400.0;
    float tsim = 0.0f;
    Drops& D = g_world.drops();
    auto item = [&](const char* id) { return g_surv_ok ? g_items.find(id) : -1; };
    const int wood = item("wood"), axe = item("stone_axe"), berry = item("strawberry"), tunic = item("wool_tunic"), shield = item("wooden_shield"),
              leather = item("leather"), stone = item("stone"), club = item("club"), key = item("cage_key");
    const int chest_t = g_build_ok ? g_pieces.find("chest") : -1, bench_t = g_build_ok ? g_pieces.find("workbench") : -1;
    check(wood >= 0 && axe >= 0 && tunic >= 0 && club >= 0 && key >= 0 && chest_t >= 0 && bench_t >= 0 && g_pieces[chest_t].stores(), "the tables have a chest and what goes in it");
    if (fails) { std::fclose(f); return fails; }
    const int slots = g_pieces[chest_t].store_slots;

    // --- A. what goes where ---
    std::fprintf(f, "\nA. the slots\n");
    {
        sv::Store s;
        std::vector<sv::Stack> back;
        const int most = g_items[wood].stack;
        bool ok = sv::store_put(s, slots, g_items, -1, {wood, 30, 0.0f}, back) && sv::store_put(s, slots, g_items, -1, {wood, most, 0.0f}, back);
        check(ok && back.empty() && s[0].count == most && s[1].count == 30, "with its own kind first, and then the next empty slot");
        ok = sv::store_put(s, slots, g_items, 0, {stone, 5, 0.0f}, back);
        check(ok && s[0].item == "stone" && back.size() == 1 && back[0].item == wood && back[0].count == most, "onto something else, they change places");
        back.clear();
        ok = sv::store_put(s, slots, g_items, 4, {axe, 1, 0.25f}, back);
        check(ok && s[4].wear == 0.25f && !sv::store_take(s, g_items, 4, {axe, 1, 0.0f}) && sv::store_take(s, g_items, 4, {axe, 1, 0.25f}) && s[4].count == 0,
              "an axe is as worn in there as out, and comes out by what it is");
        check(!sv::store_take(s, g_items, 1, {wood, 31, 0.0f}) && s[1].count == 30, "no more comes out than is in");
        ok = sv::store_move(s, slots, g_items, 1, 7, 10) && sv::store_move(s, slots, g_items, 7, 0, 0);
        check(ok && s[1].count == 20 && s[0].item == "wood" && s[0].count == 10 && s[7].item == "stone", "part of one moved aside, and then it and another swapped");
        for (int k = 0; k < slots; ++k) if (s[size_t(k)].count <= 0) s[size_t(k)] = {"stone", g_items[stone].stack, 0.0f};
        check(!sv::store_put(s, slots, g_items, -1, {leather, 1, 0.0f}, back) && back.empty(), "full, it takes nothing");
        int all = 0;
        for (const Carried& c : s) all += c.item == "wood" ? c.count : 0;
        check(sv::store_put(s, slots, g_items, -1, {wood, 200, 0.0f}, back) && back.size() == 1 && all + 200 - back[0].count == 2 * most, "what there is no room for comes back");
    }

    // --- the ground ---
    g_creatures.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_world.set_rain(0.0f);
    const float home[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
    auto step = [&](int n = 1, float speed = 0.0f) {
        for (int i = 0; i < n; ++i) {
            step_window_physics(dt, tsim, 0.0f, speed, false, 0.0f);
            update_character(dt, tsim, 0.0f, speed);
            place_walk_camera(dt);
            tsim += dt;
            g_clock.run(dt);
            build_frame(dt);
            drops_frame(dt);
            thrown_frame(dt);
            station_frame();
            chest_frame(1.0f / 60.0f);
            lids_frame(1.0f / 60.0f);
        }
    };
    auto stand = [&](float dx, float dz, float yaw) {
        const float x = home[0] + dx, z = home[2] + dz;
        g_physics.place_character(x, g_world.ground_below(x, z, home[1] + 30.0f) + 0.1f, z);
        g_camera.yaw = g_char_yaw = yaw;
        g_camera.pitch = -0.4f;
        step(30);
    };
    auto empty_bag = [&] { for (int k = 0; k < engine::player::Inventory::kSlots; ++k) g_surv.inventory().at(k) = engine::player::Slot(); };
    auto find = [&](const char* id) -> const Drops::Drop* { for (const Drops::Drop& d : D.drops()) if (!d.gib && !d.pulled && d.item == id) return &d; return nullptr; };
    auto lying = [&](const char* id) { int n = 0; for (const Drops::Drop& d : D.drops()) n += !d.gib && !d.pulled && !d.going && d.item == id ? d.count : 0; return n; };
    // Looked at from a third-person eye, as a player does, and E.
    auto look_at = [&](const float p[3]) {
        float head[3];
        chop_origin(head);
        float d[3] = {p[0] - head[0], p[1] - head[1], p[2] - head[2]};
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        g_camera.yaw = std::atan2(d[0], d[2]);
        g_camera.pitch = std::asin(d[1] / l);
        for (int k = 0; k < 3; ++k) (k == 0 ? g_camera.x : k == 1 ? g_camera.y : g_camera.z) = head[k] - d[k] / l * 3.0f;
    };
    auto still = [&](const engine::Camera& c, const char* path) {
        engine::ViewConstants v = {};
        fill_view(c, g_res_w, g_res_h, 0.0f, v);
        publish_creatures(0.0f, g_feet);
        publish_character();
        std::string err;
        if (!g_renderer.capture(v, path, err)) std::fprintf(f, "no %s: %s\n", path, err.c_str());
    };
    stand(0.0f, 0.0f, 0.0f);

    // --- B. thrown down ---
    std::fprintf(f, "\nB. out of the bag\n");
    {
        D.clear();
        empty_bag();
        engine::player::Inventory& bag = g_surv.inventory();
        bag.add_at(0, axe, 1, 0.4f);
        bag.add_at(9, wood, 20);
        bag.add_at(10, berry, 6);
        bag.add_at(11, tunic, 1, 0.3f);
        bag.add_at(12, shield, 1);
        g_surv.use_slot(0);
        const bool held = g_surv.equipped() == 0;
        check(held && toss_from(0, 0) && bag.at(0).empty() && g_surv.equipped() < 0, "the axe in the hand is thrown down, and the hand is empty");
        check(toss_from(9, 10) && bag.at(9).count == 10, "ten of twenty wood go, and ten stay");
        toss_from(10, 0);
        toss_from(11, 0);
        toss_from(12, 0);
        check(!toss_from(20, 0), "an empty slot has nothing to throw");
        step(240);
        const Drops::Drop *a = find("stone_axe"), *w = find("wood"), *b = find("strawberry"), *t = find("wool_tunic"), *s = find("wooden_shield");
        check(a && w && b && t && s, "all five lie there four seconds on: nobody standing by has swept them up");
        if (a && w && b && t && s) {
            check(a->shape == Drops::Shape::Held && a->wear == 0.4f && s->shape == Drops::Shape::Held, "the axe lies as an axe, as worn as it was, and the shield as a shield");
            check(t->shape == Drops::Shape::Pouch && t->wear == 0.3f && b->shape == Drops::Shape::Pouch && w->shape == Drops::Shape::Bundle,
                  "the tunic and the strawberries each in a pouch, the wood a bundle");
            bool down = true;
            float far_off = 0.0f;
            for (const Drops::Drop* d : {a, w, b, t, s}) {
                const float g = g_world.ground_below(d->pos[0], d->pos[2], d->pos[1] + 2.0f);
                down = down && !d->flying && std::fabs(d->pos[1] - g) < 0.35f;
                far_off = (std::max)(far_off, std::hypot(d->pos[0] - g_feet[0], d->pos[2] - g_feet[2]));
            }
            std::snprintf(buf, sizeof buf, "at rest on the ground, in reach (%.2f m at most)", double(far_off));
            check(down && far_off < 2.6f, buf);
            engine::Camera v = g_camera;
            v.x = g_feet[0] - 0.6f; v.y = g_feet[1] + 1.5f; v.z = g_feet[2] - 0.2f; v.yaw = 0.25f; v.pitch = -0.75f;
            g_renderer.set_foliage(false);
            still(v, "build/chest_tossed.bmp");
            g_renderer.set_foliage(true);
        }
        // E, on each.
        for (const char* id : {"strawberry", "wooden_shield", "stone_axe", "wool_tunic"}) {
            const Drops::Drop* d = find(id);
            if (!d) continue;
            float c[3];
            D.middle(*d, c);
            look_at(c);
            pick_up();
            finish_pulls();
        }
        int worn = 0;
        for (int k = 0; k < 32; ++k) worn += (bag.at(k).item == axe && bag.at(k).wear == 0.4f) || (bag.at(k).item == tunic && bag.at(k).wear == 0.3f) ? 1 : 0;
        check(worn == 2 && !find("stone_axe") && !find("wool_tunic"), "E takes the axe and the tunic back, as worn as they were");
        check(g_surv.equipped() < 0, "... into the bag, not the hand");
        // Two worn things are not one.
        D.clear();
        empty_bag();
        bag.add_at(0, tunic, 1, 0.3f);
        bag.add_at(1, tunic, 1, 0.6f);
        toss_from(0, 0);
        toss_from(1, 0);
        step(180);
        int n = 0;
        for (const Drops::Drop& d : D.drops()) n += d.item == "wool_tunic" && d.count == 1 && d.wear > 0.0f ? 1 : 0;
        check(n == 2, "two tunics worn differently stay two");
        // Thrown at a wall.
        D.clear();
        empty_bag();
        const float at[3] = {g_feet[0], g_feet[1], g_feet[2] + 0.55f}, rot[4] = {0, 0, 0, 1};
        const uint32_t wall = g_structures.place(g_pieces.find("wood_wall_2x2"), at, rot, g_clock.seconds(), true);
        g_char_yaw = 0.0f;
        step(20);
        g_char_yaw = 0.0f;
        bag.add_at(0, wood, 5);
        toss_from(0, 0);
        step(120);
        const Drops::Drop* d = find("wood");
        check(d && d->pos[2] < at[2], "up against a wall, it does not land on the other side");
        g_structures.remove(wall);
        // Kept with the world.
        D.clear();
        bag.add_at(0, axe, 1, 0.4f);
        bag.add_at(1, berry, 3);
        toss_from(0, 0);
        toss_from(1, 0);
        step(180);
        std::string err;
        bool mismatch = false;
        const bool saved = D.save("build/chest_drops.bin", 7u, err) && D.load("build/chest_drops.bin", 7u, err, mismatch);
        const Drops::Drop *a2 = find("stone_axe"), *b2 = find("strawberry");
        check(saved && a2 && a2->tossed && a2->wear == 0.4f && a2->shape == Drops::Shape::Held && b2 && b2->tossed && b2->shape == Drops::Shape::Pouch, "saved and read back, they lie as they did, and still jump to nobody");
        D.clear();
    }

    // --- C. how long it lies ---
    std::fprintf(f, "\nC. by a workbench and away from one\n");
    const float rot[4] = {0, 0, 0, 1};
    auto ground_at = [&](float dx, float dz, float out[3]) {
        out[0] = home[0] + dx; out[2] = home[2] + dz;
        out[1] = g_world.ground_below(out[0], out[2], home[1] + 30.0f);
    };
    float bench_at[3];
    ground_at(4.0f, 0.0f, bench_at);
    const uint32_t bench = g_structures.place(bench_t, bench_at, rot, g_clock.seconds(), true);
    {
        float by[3], off[3];
        ground_at(2.0f, 3.0f, by);
        ground_at(-30.0f, 0.0f, off);
        by[1] += 0.5f;
        off[1] += 0.5f;
        const float v[3] = {0, 0, 0};
        const double now = g_clock.seconds();
        auto lie = [&] { g_world.set_game_time(g_clock.seconds()); for (int i = 0; i < 90; ++i) g_sim.step_own_bodies(dt, 0.0f); };
        D.toss("strawberry", 3, 0.0f, by, v, 1, now);
        D.toss("stone", 3, 0.0f, off, v, 1, now);
        off[0] += 1.5f;
        D.toss("stone_axe", 1, 0.5f, off, v, 1, now);
        off[0] += 1.5f;
        D.toss("cage_key", 1, 0.0f, off, v, 1, now);
        for (int i = 0; i < 600; ++i) g_sim.step_own_bodies(dt, 0.0f);
        g_clock.set(now + 2.9 * day);
        lie();
        const bool all = find("strawberry") && find("stone") && find("stone_axe") && find("cage_key");
        check(all, "after nearly three days all of it lies where it was thrown");
        g_clock.set(now + 3.1 * day);
        lie();
        check(find("strawberry") && !find("stone"), "after three, the pouch by the workbench is there and the stones in the wild are gone");
        check(find("stone_axe") && find("cage_key"), "the axe and the key are still there: neither could be got again so easily");
        g_clock.set(now + 9.0 * day);
        lie();
        check(find("strawberry") != nullptr, "and the pouch is after nine");
        g_structures.remove(bench);
        g_clock.set(now + 12.5 * day);
        lie();
        check(!find("strawberry"), "the workbench gone, it goes in its turn");
        D.clear();
        g_clock.set(now);
        g_world.set_game_time(now);
    }

    // --- D. a chest, built and used ---
    std::fprintf(f, "\nD. a chest\n");
    uint32_t chest = 0;
    float chest_at[3];
    ground_at(0.0f, 2.0f, chest_at);
    {
        g_structures.place(bench_t, bench_at, rot, g_clock.seconds(), true);
        empty_bag();
        g_surv.give(wood, 10);
        g_surv.give(item("hammer"), 1);
        equip_item("hammer");
        stand(0.0f, 0.0f, 0.0f);
        build_refresh_menu();
        build_select("chest");
        look_at(chest_at);
        build_frame(0.0f);
        const size_t had = g_structures.pieces().size();
        const bool may = g_ghost.ok;
        build_place();
        chest = g_build_placed;
        const engine::build::Placed* q = g_structures.find(chest);
        check(may && q && int(q->type) == chest_t && g_structures.pieces().size() == had + 1 && g_surv.inventory().count_of(wood) == 0,
              "ten wood and a workbench put up a chest" + (g_ghost.why.empty() ? std::string() : " (" + g_ghost.why + ")"));
        if (!q) { std::fclose(f); return fails; }
        for (int k = 0; k < 3; ++k) chest_at[k] = q->pos[k];
        g_surv.use_slot(g_surv.equipped());
        empty_bag();
    }
    auto store = [&]() -> const std::vector<Carried>& { return g_structures.find(chest)->store; };
    auto at = [&](int k) { return size_t(k) < store().size() ? store()[size_t(k)] : Carried(); };
    auto open_it = [&] {
        const float mid[3] = {chest_at[0], chest_at[1] + 0.4f, chest_at[2]};
        look_at(mid);
        update_prompt();
        pick_up();
        for (int k = 0; k < 2; ++k) g_ui.update(0.02f);
    };
    g_display.forced = true;
    setup_ui(args.hwnd);
    const bool ui = g_ui.ready();
    check(ui, "the UI is up");
    {
        open_it();
        check(g_prompt.find("[E] Open the chest") == 0 && g_prompt.find("empty") != std::string::npos, "the crosshair on it says so: " + g_prompt);
        check(g_chest == chest && chest_open() && (!ui || g_ui.run("assert(inventory.is_open() and engine.chest() == 'Chest')")), "E opens it, and its panel");
        engine::player::Inventory& bag = g_surv.inventory();
        bag.add_at(0, axe, 1, 0.4f);
        bag.add_at(5, wood, 30);
        bag.add_at(6, leather, 7);
        check(chest_put(5, 3, 0) && bag.at(5).empty() && at(3).item == "wood" && at(3).count == 30, "wood goes into the slot it is let go over");
        check(chest_put(0, -1, 0) && at(0).item == "stone_axe" && at(0).wear == 0.4f, "the axe into the first empty one, as worn as it was");
        check(chest_take(3, 8, 10) && bag.at(8).item == wood && bag.at(8).count == 10 && at(3).count == 20, "ten of it come out, into the slot asked for");
        check(chest_take(3, 6, 0) && bag.at(6).item == wood && bag.at(6).count == 20 && at(3).item == "leather" && at(3).count == 7, "taken onto the leather, the two change places");
        check(chest_move(3, 9, 3) && at(9).count == 3 && at(3).count == 4, "three of seven moved within it");
        check(!chest_take(7, 20, 0), "an empty slot gives nothing");
        if (ui) {
            g_ui.run("inventory.stack_all({parameters = {button = 0}})");
            check(bag.at(6).item == wood && bag.at(8).item == wood, "stacking alike leaves the wood, there being none in there");
            chest_put(8, -1, 0);
            g_ui.run("inventory.stack_all({parameters = {button = 0}})");
            int in = 0;
            for (const Carried& c : store()) in += c.item == "wood" ? c.count : 0;
            check(in == 30 && bag.count_of(wood) == 0, "and with ten in there, the other twenty go to them");
            engine::Camera v = g_camera;
            g_ui.run("inventory.refresh()");
            g_ui.update(0.02f);
            g_renderer.set_capture_overlay(true);
            still(v, "build/chest_panel.bmp");
            g_renderer.set_capture_overlay(false);
            g_ui.run("inventory.take_all({parameters = {button = 0}})");
            check(store().empty() && bag.count_of(wood) == 30 && bag.count_of(leather) == 7 && bag.count_of(axe) == 1, "take all empties it");
        }
        // THE LID, and who else may.
        {
            const size_t opened = sound_posts("chest_open"), shut = sound_posts("chest_close");
            step(60);
            const auto up = [&] { const auto it = g_lids_drawn.find(chest); return it == g_lids_drawn.end() ? 0.0f : it->second.now; };
            check(g_structures.find(chest)->used_by == g_me.id && up() > 1.7f, "it is the one's who has it open, and its lid stands up");
            if (ui) g_ui.run("inventory.close()"); else leave_chest();
            step(4);
            const float falling = up();
            step(60);
            check(g_structures.find(chest)->used_by == 0 && falling > 0.1f && falling < 1.8f && up() == 0.0f && sound_posts("chest_close") == shut + 1, "shut, the lid comes down, and is heard to");
            // Somebody else has it.
            g_structures.set_used(chest, 77);
            step(40);
            const float mid[3] = {chest_at[0], chest_at[1] + 0.4f, chest_at[2]};
            look_at(mid);
            update_prompt();
            check(up() > 1.5f && sound_posts("chest_open") == opened + 1 && g_prompt.find("[E]") == std::string::npos && g_prompt.find("using it") != std::string::npos, "opened by somebody else, its lid goes up here too, and the crosshair says so: " + g_prompt);
            pick_up();
            check(g_chest == 0 && !chest_open(), "and E does not open it");
            g_structures.set_store(chest, {{"wood", 40, 0.0f}});
            build_frame(0.0f);
            check(g_surv.in_chests(wood) == 0, "nor is what is in it there to make things of");
            g_structures.set_used(chest, 0);
            step(60);
            build_frame(0.0f);
            check(g_surv.in_chests(wood) == 40, "till they shut it");
            g_structures.set_store(chest, {});
            open_it();
        }
        // Too far to be at it.
        g_physics.place_character(home[0], home[1] + 0.3f, home[2] - 6.0f);
        step(10);
        check(g_chest == 0 && !chest_open() && (!ui || g_ui.run("assert(not inventory.is_open())")), "walked away from, it shuts");
        stand(0.0f, 0.0f, 0.0f);
        // Full of everything, and one thing more.
        open_it();
        std::vector<Carried> s;
        for (int k = 0; k < slots; ++k) s.push_back({"stone", g_items[stone].stack, 0.0f});
        g_structures.set_store(chest, s);
        const int was = bag.count_of(leather);
        int where = 0;
        for (int k = 0; k < 32; ++k) if (bag.at(k).item == leather) where = k;
        chest_put(where, -1, 0);
        check(bag.at(where).item == leather && bag.count_of(leather) == was, "full, it refuses, and the leather is back where it was");
    }

    // --- E. saved, and broken ---
    std::fprintf(f, "\nE. kept, and lost\n");
    {
        const std::vector<Carried> s = {{"wood", 12, 0.0f}, {}, {"stone_axe", 1, 0.4f}, {"wool_tunic", 1, 0.3f}, {"strawberry", 9, 0.0f}};
        g_structures.set_store(chest, s);
        std::string err;
        bool mismatch = false;
        const bool ok = g_structures.save("build/chest_builds.bin", 7u, err) && g_structures.load("build/chest_builds.bin", 7u, err, mismatch);
        for (const engine::build::Placed& q : g_structures.pieces()) if (int(q.type) == chest_t) chest = q.id;
        check(ok && at(0).count == 12 && at(1).count == 0 && at(2).item == "stone_axe" && at(2).wear == 0.4f && at(4).count == 9, "what is in it is saved with it, slot by slot");
        // Two worlds alike but for what is in a chest are told apart.
        D.clear();
        const float health = g_pieces[chest_t].health;
        g_sim.take_blow(chest, 0.5f * health);
        check(g_structures.find(chest) && lying("wood") == 0 && at(0).count == 12, "half broken, it holds what it held");
        g_sim.take_blow(chest, health);
        step(200);
        const Drops::Drop *a = find("stone_axe"), *t = find("wool_tunic");
        std::snprintf(buf, sizeof buf, "broken, its contents and its ten wood lie round it (%d wood, %d strawberries)", lying("wood") + g_surv.inventory().count_of(wood) - 30, lying("strawberry") + g_surv.inventory().count_of(berry));
        check(!g_structures.find(chest) && lying("wood") + g_surv.inventory().count_of(wood) - 30 == 22 && lying("strawberry") + g_surv.inventory().count_of(berry) == 9 && a && a->wear == 0.4f &&
                  (t ? t->wear == 0.3f : g_surv.inventory().count_of(tunic) == 1), buf);
        D.clear();
        chest = g_structures.place(chest_t, chest_at, rot, g_clock.seconds(), true);
    }

    // --- F. made of what is in one ---
    std::fprintf(f, "\nF. making things\n");
    {
        D.clear();
        empty_bag();
        engine::player::Inventory& bag = g_surv.inventory();
        for (const char* id : {"wood", "leather", "stone", "goat_horn", "wool"}) { g_surv.give(item(id), 1); }
        empty_bag();
        const int club_r = g_recipes.find("club"), wall_r = g_recipes.find("wood_wall_2x2");
        int cost = 0;
        for (const auto& g : g_recipes[club_r].cost) cost += g.count;
        stand(0.0f, 0.0f, 0.0f);
        check(g_surv.can_craft(club_r) == CraftResult::Missing, "with nothing in the bag or the chest, no club");
        g_structures.set_store(chest, {{"wood", 3, 0.0f}, {"wood", 40, 0.0f}});
        build_frame(0.0f);
        check(g_surv.in_chests(wood) == 43 && g_surv.can_craft(club_r) == CraftResult::Ok, "with wood in the chest two metres off, one can be made");
        bag.add_at(0, wood, 1);
        build_frame(0.0f);
        const std::string why = craft_here(club_r);
        int in = 0;
        for (const Carried& c : store()) in += c.count;
        std::snprintf(buf, sizeof buf, "made: the bag's one wood first, and %d out of the chest (43 -> %d)", cost - 1, in);
        check(why.empty() && bag.count_of(club) == 1 && bag.count_of(wood) == 0 && in == 43 - (cost - 1), buf);
        for (const engine::ui::RecipeView& v : recipe_views(false))
            if (v.id == "club") check(!v.cost.empty() && v.cost[0].stored == g_surv.in_chests(wood) && v.cost[0].have == v.cost[0].stored, "and the list says how much there is, and how much of it in chests");
        // Somebody was quicker.
        g_structures.set_store(chest, {});
        craft_here(club_r);
        check(bag.count_of(club) == 1 && bag.count_of(wood) == 0, "emptied by somebody else in the same moment, nothing is made and nothing lost");
        // No room for what comes of it.
        g_structures.set_store(chest, {{"wood", 40, 0.0f}});
        build_frame(0.0f);
        for (int k = 0; k < 32; ++k) if (bag.at(k).empty()) bag.add_at(k, club, 1);
        check(!craft_here(club_r).empty() && at(0).count == 40, "with a full bag, nothing leaves the chest");
        empty_bag();
        // Built with.
        g_surv.give(item("hammer"), 1);
        equip_item("hammer");
        build_refresh_menu();
        build_select("wood_wall_2x2");
        float there[3];
        ground_at(-2.5f, 1.0f, there);
        look_at(there);
        build_frame(0.0f);
        const size_t had = g_structures.pieces().size();
        int want = 0;
        for (const auto& g : g_recipes[wall_r].cost) want += g.count;
        build_place();
        std::snprintf(buf, sizeof buf, "a wall is built out of the chest (40 -> %d)%s%s", at(0).count, g_ghost.ok ? "" : ": ", g_ghost.ok ? "" : g_ghost.why.c_str());
        check(g_structures.pieces().size() == had + 1 && at(0).count == 40 - want && bag.count_of(wood) == 0, buf);
        // Mended with.
        empty_bag();
        bag.add_at(0, item("leather_tunic"), 1, 1.0f);
        g_structures.set_store(chest, {{"leather", 5, 0.0f}});
        g_surv.set_at_station("workbench");
        build_frame(0.0f);
        const std::string no = repair_here(0);
        check(no.empty() && bag.at(0).wear == 0.0f && at(0).count < 5 && at(0).count >= 3, "a broken tunic is mended with leather out of it");
        g_surv.set_at_station("");
        // Made over: the one they have on, with what goes into it out of the chest.
        empty_bag();
        {
            const int wool = item("wool_tunic"), padded = item("padded_tunic"), sponge = item("sponge"), r_pad = g_recipes.find("padded_tunic");
            g_surv.give(sponge, 1);
            g_surv.give(wool, 1, 0.5f);
            for (int k = 0; k < 32; ++k) if (bag.at(k).item == wool) { g_surv.use_slot(k); break; }
            g_surv.give(wool, 1);
            g_structures.set_store(chest, {{"sponge", 5, 0.0f}});
            build_frame(0.0f);
            g_surv.set_stations({{"workbench", 2}});
            g_surv.set_at_station("workbench", 2);
            bool counted = false;
            for (const engine::ui::RecipeView& v : recipe_views(false))
                if (v.id == "padded_tunic") counted = v.can_make && v.cost[0].have == 2 && v.cost[0].worn == 1 && v.cost[1].have == 6;
            check(counted, "the list counts the wool tunic they have on beside the spare");
            const std::string no_pad = craft_here(r_pad);
            check(no_pad.empty() && g_surv.worn(engine::player::kWearChest) == padded && g_surv.worn_wear(engine::player::kWearChest) == 0.5f && bag.count_of(wool) == 1 &&
                      bag.count_of(padded) == 0 && bag.count_of(sponge) == 0 && at(0).count == 4,
                  "half worn, it is padded where it is and still half worn, with one sponge of the bag's and one of the chest's; the spare is there " + no_pad);
            g_surv.set_at_station("");
            g_surv.take_off(engine::player::kWearChest);
            empty_bag();
        }
        // Out of reach.
        g_structures.set_store(chest, {{"wood", 40, 0.0f}});
        const float r = g_pieces.craft_from_m();
        stand(0.0f, -r - 1.0f, 0.0f);
        build_frame(0.0f);
        check(g_surv.in_chests(wood) == 0 && g_surv.can_craft(club_r) == CraftResult::Missing, "further off than that it is no use");
        stand(0.0f, 0.0f, 0.0f);
    }

    // --- how it looks ---
    if (ui) {
        g_renderer.flush();
        g_renderer.set_overlay(nullptr);
        g_ui.shutdown();
    }
    {
        engine::Camera v = g_camera;
        g_renderer.set_foliage(false);
        for (int k = 0; k < 2; ++k) {
            const float d = 1.9f, a = k ? 0.9f : 3.7f;
            v.x = chest_at[0] + std::sin(a) * d; v.z = chest_at[2] + std::cos(a) * d; v.y = chest_at[1] + 1.25f;
            v.yaw = a + 3.14159265f; v.pitch = -0.47f;
            still(v, k ? "build/chest_front.bmp" : "build/chest_back.bmp");
        }
        g_structures.set_used(chest, 77);
        for (int k = 0; k < 3; ++k) {
            std::vector<Carried> s;
            for (int n = 0; n < (k == 0 ? 2 : k == 1 ? 0 : slots); ++n) s.push_back({"stone", 5, 0.0f});
            g_structures.set_store(chest, s);
            for (int n = 0; n < 60; ++n) lids_frame(1.0f / 60.0f);
            const float d = k == 2 ? 1.5f : 1.9f, a = k == 2 ? 0.25f : 0.8f;
            v.x = chest_at[0] + std::sin(a) * d; v.z = chest_at[2] + std::cos(a) * d; v.y = chest_at[1] + (k == 2 ? 1.5f : 1.3f);
            v.yaw = a + 3.14159265f; v.pitch = k == 2 ? -0.68f : -0.47f;
            still(v, k == 0 ? "build/chest_open.bmp" : k == 1 ? "build/chest_empty.bmp" : "build/chest_full.bmp");
        }
        g_renderer.set_foliage(true);
    }
    std::fprintf(f, "\n%d failures\n", fails);
    std::fclose(f);
    return fails;
}

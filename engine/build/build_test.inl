int run_build_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    // --build-test (ADR-009 phase 2): the construction layer at the
    // spawn. A workbench and a hut, the merged collision per cell, a
    // character walked into a wall, and the whole thing through a save.
    //
    // The workbench and the first wall go through THE WINDOW'S OWN
    // PATH -- the camera aimed as a player aims it, build_frame
    // solving the ghost, build_place paying for it -- because a test
    // that stands in for the caller tests everything except the
    // caller, and this layer has now been bitten by that twice. The
    // rest of the hut is placed through Structures directly: those
    // assertions are about the map, the cells and the collision, and
    // aiming a camera at twelve exact poses proves nothing more.
    const engine::SeedGround& wg = g_world.ground();
    // THE GROUND IN THIS MODE IS THE EDIT STORE'S, not wg.height()'s.
    // wg.height is the 2.5D GENERATED surface and goes on answering
    // with the hillside that was there before a pad was cut, so a
    // check that aimed at it was aiming metres over the ground its own
    // subject stands on -- the terrain ray landing 3.09 m from where
    // it was pointed, and a run of walls on a dead level pad "failing"
    // to climb the 0.86 m the generated hill still claims. It is also
    // the truer answer where nothing is dug: ground_below marches the
    // real surface, layer 6's overhang displacement and all, which is
    // what a piece is placed on.
    auto gnd = [&](float x, float z) {
        return g_world.ground_below(x, z, wg.height(x, z) + 30.0f);
    };
    // THE WEATHER IS PINNED, for the reason the wall's mist and the
    // clouds already are: every section here compares two captures of
    // one scene, so anything moving on the weather's own clock is a
    // drift floor rather than a measurement. On automatic weather that
    // depends on the SEED -- seed 7 came up wet and read 917,756 of
    // 921,600 pixels moving between two IDENTICAL captures, the whole
    // frame, taking 31c and 26b down with it. Pinning the storm dial
    // also takes the weather off automatic and leaves the wind at the
    // 0.5 m/s a calm is.
    g_world.set_sea_state(0.0f);
    g_renderer.set_rain_on(false);
    g_walk = true;
    std::remove("build/build_test.txt");
    auto frame = [&](float tt) -> bool {
        sync_physics_terrain();
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) return false;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, tt, v);
        g_renderer.render(v);
        return true;
    };
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = gnd(g_camera.x, g_camera.z) + 2.0f;
    for (int i = 0; i < 600 && !g_world.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
    for (int i = 0; i < 8; ++i) frame(0.0f);

    FILE* f = std::fopen("build/build_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[320];
    if (!g_build_ok) {
        std::fprintf(f, "VOID RUN: the piece table did not load\n");
        std::fclose(f);
        return 1;
    }
    std::fprintf(f, "build test at the spawn (%.1f, %.1f), %d piece types\n\n",
                 g_spawn.x, g_spawn.z, g_pieces.size());

    // THE SUBJECTS GET GROUND OF THEIR OWN, DUG, rather than the
    // flattest the world happens to offer within nine metres.
    //
    // Hunting for it was the old rule and it is a weathervane: the
    // search took whatever was flattest however bad, and at v28's spawn
    // that was 0.73 m of relief over 5 m -- a 15% grade, which is why
    // the stair walks and the post-and-beam lattice failed. Three world
    // moves in one session each reshuffled WHICH of these sections
    // passed -- 5 failures, then 2, then 5 with a different set --
    // because every one is built on whatever the start happens to sit
    // on. --overhang phase B settled this argument already: it digs its
    // own ceiling so the verdict cannot depend on the world.
    //
    // IT IS A CUT, NEVER A FILL. The target is the LOWEST ground over
    // the pad, so the pad is carved out of what is there; a fill would
    // have to invent material under the subjects, and a sphere fill
    // leaves a dome where a cut leaves the plane it cuts to.
    //
    // Spheres of kR centred kR ABOVE the plane, on a grid of kS: each
    // one's bottom touches the plane, so their union takes everything
    // over it, and what is left between two neighbours is
    // kR - sqrt(kR^2 - (kS/2)^2) -- 8 cm here, a ripple at a 2 m period
    // that Jolt's 0.4 m step does not notice.
    //
    // AFTERWARDS THE GROUND IS THE EDIT STORE'S, NOT gnd()'s,
    // which still answers with the generated terrain. Every subject on
    // a pad takes the pad's own height from here instead -- and that
    // alone fixes 21c, whose posts each stood at their own wg.height
    // while the beams spanned from the middle one's.
    // BIOMES_BUILD_PAD=0 leaves the ground as the world made it, which
    // is the A/B: it says whether a failure is the subject's or the
    // hillside's, and it is the only way to ask that question of a
    // seed whose ground has already been cut.
    const bool pad_on = [] { const char* e = std::getenv("BIOMES_BUILD_PAD");
                             return !(e && e[0] == '0'); }();
    auto level_pad = [&](float cx, float cz, float hx, float hz) -> float {
        const float kR = 6.0f, kS = 2.0f;
        float lo = 1e30f;
        for (float z = cz - hz; z <= cz + hz + 0.01f; z += 2.0f)
            for (float x = cx - hx; x <= cx + hx + 0.01f; x += 2.0f)
                lo = (std::min)(lo, gnd(x, z));
        if (!pad_on) return gnd(cx, cz);
        for (float z = cz - hz; z <= cz + hz + 0.01f; z += kS)
            for (float x = cx - hx; x <= cx + hx + 0.01f; x += kS)
                g_world.dig(x, lo + kR, z, kR, -4.0f, 1);   // NEGATIVE strength is the cut
        // A CUT IS NOT GROUND UNTIL IT HAS BEEN MESHED AND HANDED TO
        // PHYSICS, and the pad is scores of chunks against a budget of
        // a handful a frame. Eight frames left every ghost refusing to
        // stand on ground that was no longer there and the aim ray
        // going through the hole to whatever was 124 m behind it, so
        // the settle is the helper's own business rather than each
        // caller's to remember.
        for (int i = 0; i < 240; ++i) frame(0.0f);
        return lo;
    };

    // Open ground a little way from the spawn, so the hut is not in a
    // tree. Flattest of a few tries.
    float site[3] = {g_spawn.x, 0.0f, g_spawn.z};
    {
        float best = 1e30f;
        for (int i = 0; i < 24; ++i) {
            const float ang = float(i) * 0.2618f;
            const float cx = g_spawn.x + std::cos(ang) * 9.0f, cz = g_spawn.z + std::sin(ang) * 9.0f;
            float lo = 1e30f, hi = -1e30f;
            for (int k = 0; k < 4; ++k) {
                const float ox = (k & 1) ? 2.5f : -2.5f, oz = (k & 2) ? 2.5f : -2.5f;
                const float y = gnd(cx + ox, cz + oz);
                lo = (std::min)(lo, y);
                hi = (std::max)(hi, y);
            }
            if (hi - lo < best) { best = hi - lo; site[0] = cx; site[2] = cz; }
        }
        const double t_lvl = engine::startup_now_ms();
        site[1] = level_pad(site[0], site[2], 16.0f, 16.0f);
        std::fprintf(f, "site (%.1f, %.2f, %.1f): %.2f m of relief over 5 m before a 32 m "
                        "pad was cut under it, in %.0f ms\n\n", site[0], site[1], site[2],
                     best, engine::startup_now_ms() - t_lvl);
    }

    // Stand the player beside it and give them timber.
    g_physics.place_character(site[0] + 4.0f, site[1] + 1.0f, site[2] + 4.0f);
    for (int i = 0; i < 40; ++i) {
        g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
        g_physics.character_position(g_feet);
        frame(0.0f);
    }
    const int wood = g_items.find("wood");
    if (g_surv_ok && wood >= 0) g_surv.give(wood, 200);
    build_refresh_menu();

    // --- 1. the workbench, through the window's own path --------------
    std::fprintf(f, "1. the workbench, through build_frame and build_place\n");
    {
        int bench = -1;
        for (size_t i = 0; i < g_build_menu.size(); ++i)
            if (g_recipes[g_build_menu[i]].piece == "workbench") bench = g_build_menu[i];
        check(bench >= 0, "the workbench is in the build menu");
        if (bench >= 0) {
            g_build_recipe = bench;
            // Equip the hammer: craft one if it is not in the bag.
            int slot = -1;
            const int hammer = g_items.find("hammer");
            if (g_surv_ok && hammer >= 0) {
                if (g_surv.inventory().count_of(hammer) == 0) {
                    const int rh = g_recipes.find("hammer");
                    g_surv.craft(rh);
                }
                for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                    if (!g_surv.inventory().at(i).empty() &&
                        g_surv.inventory().at(i).item == hammer) slot = i;
                if (slot >= 0) g_surv.use_slot(slot);
            }
            check(hammer_in_hand(), "the hammer is in hand");
            // Aim at the ground where the bench should go, from a
            // third-person eye behind the player.
            const bool was = g_captured;
            g_captured = true;
            float head[3];
            chop_origin(head);
            float dir[3] = {site[0] - head[0], site[1] + 0.2f - head[1], site[2] - head[2]};
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (int k = 0; k < 3; ++k) dir[k] /= dl;
            g_camera.yaw = std::atan2(dir[0], dir[2]);
            g_camera.pitch = std::asin(dir[1]);
            g_camera.x = head[0] - dir[0] * g_cam_dist;
            g_camera.y = head[1] - dir[1] * g_cam_dist;
            g_camera.z = head[2] - dir[2] * g_cam_dist;
            const int had = g_surv_ok ? g_surv.inventory().count_of(wood) : 0;
            build_frame(0.0f);
            std::snprintf(buf, sizeof buf, "the ghost says it may go there%s%s",
                          g_ghost.ok ? "" : ": ", g_ghost.ok ? "" : g_ghost.why.c_str());
            check(g_ghost.ok, buf);
            build_place();
            const int now = g_surv_ok ? g_surv.inventory().count_of(wood) : 0;
            std::snprintf(buf, sizeof buf, "it cost 10 wood (%d -> %d) and %zu piece stands",
                          had, now, g_structures.pieces().size());
            check(g_structures.pieces().size() == 1 && had - now == 10, buf);
            g_captured = was;
        }
    }
    const uint32_t bench_id = g_structures.pieces().empty() ? 0 : g_structures.pieces()[0].id;
    float bench_at[3] = {site[0], site[1], site[2]};
    if (bench_id) for (int k = 0; k < 3; ++k) bench_at[k] = g_structures.pieces()[0].pos[k];

    // --- 1b. USING the bench: E on it, through the window's own path ----
    // What is made at a station is made AT it: E on the bench opens its
    // crafting (pick_up -> use_station), the stone axe is refused until
    // then and made after, and walking off it leaves it (station_frame).
    std::fprintf(f, "\n1b. using the workbench (E)\n");
    if (bench_id && g_surv_ok) {
        const float feet0[3] = {g_feet[0], g_feet[1], g_feet[2]};
        const bool was_cap = g_captured, was_pause = g_paused, was_walk = g_walk;
        // Hands empty: with the hammer out, the crosshair is the build line.
        const int eq = g_surv.equipped();
        if (eq >= 0) g_surv.use_slot(eq);
        // Stand 1.6 m off the bench, on the side the player came from.
        float ax = feet0[0] - bench_at[0], az = feet0[2] - bench_at[2];
        const float al = (std::max)(0.01f, std::sqrt(ax * ax + az * az));
        ax /= al; az /= al;
        g_feet[0] = bench_at[0] + ax * 1.6f;
        g_feet[2] = bench_at[2] + az * 1.6f;
        g_feet[1] = g_world.ground_below(g_feet[0], g_feet[2], bench_at[1] + 2.0f);
        g_walk = true;
        g_captured = true;
        g_paused = false;
        float head[3];
        chop_origin(head);
        float dir[3] = {bench_at[0] - head[0], bench_at[1] + 0.6f - head[1], bench_at[2] - head[2]};
        const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (int k = 0; k < 3; ++k) dir[k] /= dl;
        g_camera.yaw = std::atan2(dir[0], dir[2]);
        g_camera.pitch = std::asin(dir[1]);
        g_camera.x = head[0] - dir[0] * g_cam_dist;
        g_camera.y = head[1] - dir[1] * g_cam_dist;
        g_camera.z = head[2] - dir[2] * g_cam_dist;
        build_frame(0.0f);   // the stations in reach
        const int stone = g_items.find("stone"), sax = g_items.find("stone_axe");
        const int r_sa = g_recipes.find("stone_axe");
        if (stone >= 0) g_surv.give(stone, 2);
        const engine::player::CraftResult before = r_sa >= 0 ? g_surv.can_craft(r_sa) : engine::player::CraftResult::NoRecipe;
        check(before == engine::player::CraftResult::AtStation,
              "beside the bench, not using it, the stone axe says: " + g_surv.craft_why(r_sa, before));
        // COVER first: nothing, then each way of falling short, then three
        // walls of four and a roof, which is enough.
        {
            struct Case { int sides; bool roof; bool ok; const char* what; };
            const Case cases[] = {{0, false, false, "in the open"},
                                  {4, false, false, "four walls and no roof"},
                                  {0, true, false, "a roof on nothing"},
                                  {2, true, false, "a roof and two facing walls"},
                                  {3, true, true, "a roof and three walls"},
                                  {4, true, true, "a closed room"}};
            for (const Case& c : cases) {
                std::vector<uint32_t> ids = test_shelter(bench_at, c.sides, c.roof);
                const engine::build::Cover cv = cover_of(*g_structures.find(bench_id));
                update_prompt();
                const std::string said = g_prompt;
                pick_up();
                const bool used = g_surv.at_station() == "workbench";
                std::snprintf(buf, sizeof buf, "%s: roof %.0f%%, walls %.0f%% -- \"%s\", E %s it", c.what,
                              cv.roof * 100.0f, cv.walls * 100.0f, said.c_str(), used ? "uses" : "does not use");
                check(cv.ok() == c.ok && used == c.ok, buf);
                // Its walls come down round someone using it.
                test_unshelter(ids);
                station_frame();
                check(g_surv.at_station().empty(), "... and with the shelter gone it is left");
            }
            // An open corner fails HOWEVER the building is turned to the
            // rays: two 4 m walls a metre off, swung round it in 15 degree steps.
            int passed = 0;
            float most = 0.0f;
            for (int a = 0; a < 24; ++a) {
                const float th = float(a) * 0.2617994f, cs = std::cos(th), sn = std::sin(th);
                std::vector<uint32_t> ids = test_shelter(bench_at, 0, true);
                const int wall = g_pieces.find("wood_wall_2x2");
                for (int k = 0; k < 4; ++k) {
                    const float lx = k < 2 ? 1.0f : (k == 2 ? 0.0f : -2.0f), lz = k < 2 ? (k ? 0.0f : -2.0f) : 1.0f;
                    const float yaw = th + (k < 2 ? 1.5707963f : 0.0f);
                    const float at[3] = {bench_at[0] + cs * lx + sn * lz, bench_at[1], bench_at[2] - sn * lx + cs * lz};
                    const float q[4] = {0, std::sin(yaw * 0.5f), 0, std::cos(yaw * 0.5f)};
                    ids.push_back(g_structures.place(wall, at, q, 0.0, true));
                }
                const engine::build::Cover cv = cover_of(*g_structures.find(bench_id));
                if (cv.ok()) ++passed;
                most = (std::max)(most, cv.walls);
                test_unshelter(ids);
            }
            std::snprintf(buf, sizeof buf, "an open corner, turned 24 ways: %d count as covered (walls %.0f%% at most)",
                          passed, most * 100.0f);
            check(passed == 0, buf);
        }
        std::vector<uint32_t> room = test_shelter(bench_at, 4, true);
        build_frame(0.0f);
        update_prompt();
        check(g_prompt == "[E] Use the workbench", "facing the bench, the prompt says so: " + g_prompt);
        pick_up();
        check(g_surv.at_station() == "workbench" && g_station_name == "Workbench",
              "E on it: using the workbench (" + g_surv.at_station() + ")");
        const int had = sax >= 0 ? g_surv.inventory().count_of(sax) : 0;
        const engine::player::CraftResult made = r_sa >= 0 ? g_surv.craft(r_sa) : engine::player::CraftResult::NoRecipe;
        check(made == engine::player::CraftResult::Ok && sax >= 0 && g_surv.inventory().count_of(sax) == had + 1,
              "... and the stone axe is made there " + g_surv.craft_why(r_sa, made));
        // A PRESS BESIDE IT makes it a better bench, from four metres and no further, once
        // however many there are, for as long as one stands.
        {
            const int t_press = g_pieces.find("olive_press"), r_oil = g_recipes.find("olive_oil"), olives = g_items.find("olives"), oil = g_items.find("olive_oil");
            check(t_press >= 0 && r_oil >= 0 && olives >= 0 && oil >= 0, "the olive press, the oil and its recipe are in the tables");
            if (t_press >= 0 && r_oil >= 0 && olives >= 0 && oil >= 0) {
                const float q[4] = {0, 0, 0, 1};
                auto press = [&](float off) {
                    const float at[3] = {bench_at[0] + off, bench_at[1], bench_at[2]};
                    return g_structures.place(t_press, at, q, 0.0, true);
                };
                auto level = [&] { station_frame(); return g_structures.station_level(bench_id); };
                g_surv.give(olives, 8);
                const int l0 = level();
                const engine::player::CraftResult plain = g_surv.can_craft(r_oil);
                const uint32_t far_off = press(4.3f);
                const int l1 = level();
                g_structures.remove(far_off);
                const uint32_t a = press(1.9f);
                build_frame(0.0f);
                const int l2 = level();
                const engine::player::CraftResult oiled = g_surv.craft(r_oil);
                const uint32_t b = press(-1.9f);
                const int l3 = level();
                g_structures.remove(a);
                const int l4 = level();
                g_structures.remove(b);
                build_frame(0.0f);
                const int l5 = level();
                std::snprintf(buf, sizeof buf, "the bench's level: %d alone, %d with a press 4.3 m off, %d at 1.9 m, %d with two, %d with one again, %d with none", l0, l1, l2, l3, l4, l5);
                check(l0 == 1 && l1 == 1 && l2 == 2 && l3 == 2 && l4 == 2 && l5 == 1, buf);
                check(plain == engine::player::CraftResult::LowStation && oiled == engine::player::CraftResult::Ok && g_surv.inventory().count_of(oil) == 1 &&
                          g_surv.can_craft(r_oil) == engine::player::CraftResult::LowStation,
                      "oil is made there with it, and not without: " + g_surv.craft_why(r_oil, plain));
                g_surv.inventory().remove(olives, g_surv.inventory().count_of(olives));
                g_surv.inventory().remove(oil, g_surv.inventory().count_of(oil));
            }
        }
        // Walk off it.
        g_feet[0] = bench_at[0] + ax * (kStationLeaveM + 2.0f);
        g_feet[2] = bench_at[2] + az * (kStationLeaveM + 2.0f);
        station_frame();
        check(g_surv.at_station().empty(), "walking off the bench leaves it");
        test_unshelter(room);
        leave_station();
        for (int k = 0; k < 3; ++k) g_feet[k] = feet0[k];
        if (eq >= 0) g_surv.use_slot(eq);   // the hammer back in hand for what follows
        g_captured = was_cap;
        g_paused = was_pause;
        g_walk = was_walk;
    }

    // --- 2. the hut ----------------------------------------------------
    std::fprintf(f, "\n2. a 4 x 4 hut: floors, walls with a doorway, and a roof\n");
    const int t_floor = g_pieces.find("wood_floor_2x2");
    const int t_wall = g_pieces.find("wood_wall_2x2");
    const int t_roof = g_pieces.find("wood_roof_2x2");
    check(t_floor >= 0 && t_wall >= 0 && t_roof >= 0, "the hut's three piece types exist");
    const float hx = site[0] + 6.0f, hz = site[2];
    // ONE height for the whole hut, and the HIGHEST ground under its
    // footprint. The deck was laid tile by tile at each tile's own ground
    // while the walls stood at the middle's, so on uneven ground the wall
    // feet hung over the steps. Taking the max rather than the middle
    // also keeps terrain from standing through the deck, which is what
    // --leak-test's BIOMES_LEAK_DECK exists to rule out.
    //
    // It is NOT what 26b was failing on, and the measurement says so: it
    // moved the room's ambient mean 137.6 -> 135.4 against a 244 that
    // needed halving. Kept because one deck is right, not because it
    // fixed anything.
    float hy = gnd(hx, hz);
    for (int i = 0; i < 4; ++i) {
        const float gx = hx + ((i & 1) ? 1.0f : -1.0f), gz = hz + ((i & 2) ? 1.0f : -1.0f);
        const float g = gnd(gx, gz);
        if (g > hy) hy = g;
    }
    int placed = 0;
    auto yaw_q = [](float deg, float q[4]) {
        const float r = deg * 3.14159265f / 180.0f;
        q[0] = 0.0f; q[1] = std::sin(r * 0.5f); q[2] = 0.0f; q[3] = std::cos(r * 0.5f);
    };
    if (t_floor >= 0 && t_wall >= 0 && t_roof >= 0) {
        float q0[4];
        yaw_q(0.0f, q0);
        for (int i = 0; i < 4; ++i) {
            const float px = hx + ((i & 1) ? 1.0f : -1.0f), pz = hz + ((i & 2) ? 1.0f : -1.0f);
            const float p[3] = {px, hy, pz};   // one deck, not four steps
            if (g_structures.place(t_floor, p, q0, 0.0)) ++placed;
        }
        // Eight walls round the edge, one left out for a doorway.
        const float top = hy + 0.12f;
        for (int side = 0; side < 4; ++side) {
            for (int half = 0; half < 2; ++half) {
                if (side == 0 && half == 0) continue;     // the doorway
                const float along = half ? 1.0f : -1.0f;
                float p[3], q[4];
                if (side == 0) { p[0] = hx + along; p[2] = hz - 2.0f; yaw_q(0.0f, q); }
                else if (side == 1) { p[0] = hx + along; p[2] = hz + 2.0f; yaw_q(0.0f, q); }
                else if (side == 2) { p[0] = hx - 2.0f; p[2] = hz + along; yaw_q(90.0f, q); }
                else { p[0] = hx + 2.0f; p[2] = hz + along; yaw_q(90.0f, q); }
                p[1] = top;
                if (g_structures.place(t_wall, p, q, 0.0)) ++placed;
            }
        }
        // Two roof slopes meeting over the middle.
        for (int r = 0; r < 2; ++r) {
            float p[3], q[4];
            yaw_q(r ? 180.0f : 0.0f, q);
            p[0] = hx;
            p[1] = top + 2.0f;
            p[2] = hz + (r ? 1.0f : -1.0f);
            if (g_structures.place(t_roof, p, q, 0.0)) ++placed;
        }
    }
    // 4 floors + 7 walls (eight round the edge, one left out for the
    // doorway) + 2 roof slopes.
    std::snprintf(buf, sizeof buf, "13 pieces of hut went up (%d) and the bench makes %zu",
                  placed, g_structures.pieces().size());
    check(placed == 13 && g_structures.pieces().size() == size_t(placed) + 1, buf);

    // --- 3. one body per cell ------------------------------------------
    std::fprintf(f, "\n3. collision: ONE merged static mesh per 8 m build cell\n");
    const float at[3] = {hx, hy, hz};
    g_physics.place_character(hx + 5.0f, hy + 1.0f, hz);
    for (int i = 0; i < 20; ++i) {
        g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
        g_physics.character_position(g_feet);
        g_structures.update(g_feet);
        frame(0.0f);
    }
    std::snprintf(buf, sizeof buf, "%zu cells hold pieces and there are %zu bodies -- one each",
                  g_structures.cells(), g_structures.bodies());
    check(g_structures.cells() > 0 && g_structures.bodies() == g_structures.cells(), buf);
    std::snprintf(buf, sizeof buf, "%zu pieces, %zu bodies: a wall is not a body per plank",
                  g_structures.pieces().size(), g_structures.bodies());
    check(g_structures.bodies() < g_structures.pieces().size(), buf);
    {
        // A ray at a wall must hit a prop, not the ground behind it.
        const float from[3] = {hx + 6.0f, hy + 1.0f, hz + 1.0f};
        const float dir[3] = {-1.0f, 0.0f, 0.0f};
        int prop = 0;
        const float d = g_physics.probe_ray(from, dir, 8.0f, prop);
        std::snprintf(buf, sizeof buf, "a ray at the east wall hits a prop %.2f m out (the wall is 4 m)", d);
        check(d > 0.0f && prop != 0 && d < 5.0f, buf);
    }
    {
        // WHAT THE EAR MAKES OF A ROOM (docs/adr-020-audio.md phase 3),
        // through the window's own functions: stood inside the hut, the
        // room probe's rays come back from walls and roof at a couple of
        // metres and the reverb opens up; stood outside it, beside it,
        // they do not; and a sound on the far side of a wall is behind it.
        const bool was_walk = g_walk;
        const float was_feet[3] = {g_feet[0], g_feet[1], g_feet[2]};
        g_walk = true;
        g_feet[0] = hx + 0.8f; g_feet[1] = hy + 0.12f; g_feet[2] = hz + 0.8f;
        const RoomProbe in_room = room_probe();
        float ear[3];
        ear_position(ear);
        const float outside[3] = {hx + 6.0f, ear[1], hz + 0.8f};
        const int occl = sound_occlusion(ear, outside);
        g_feet[0] = hx + 9.0f; g_feet[2] = hz + 9.0f; g_feet[1] = gnd(g_feet[0], g_feet[2]);
        const RoomProbe out_room = room_probe();
        g_walk = was_walk;
        for (int i = 0; i < 3; ++i) g_feet[i] = was_feet[i];
        std::snprintf(buf, sizeof buf, "the ear in the hut: %.0f%% of rays back at %.1f m, reverb %.2f (room %.2f); "
                                       "9 m outside it: %.0f%%, reverb %.2f; a sound beyond the east wall is behind it (%d)",
                      100.0f * in_room.enclosure, in_room.mean_m, in_room.env.wet, in_room.env.room,
                      100.0f * out_room.enclosure, out_room.env.wet, occl);
        // The mean's bound is the room's own size: from (0.8, 0.8) the
        // farthest corner of the 4 m hut is about 4.5 m. It was 4.0, and
        // on v51's ground the rays out of the doorway met a rise beyond
        // it and came back from 5-10 m, which took the mean to 4.2.
        check(in_room.enclosure > 0.6f && in_room.mean_m < 4.6f && in_room.env.wet > 0.15f &&
                  out_room.env.wet < 0.5f * in_room.env.wet && occl >= 1, buf);
    }

    // --- 4. walked into, not through ------------------------------------
    std::fprintf(f, "\n4. a character walked at the wall\n");
    {
        g_physics.place_character(hx + 5.0f, hy + 1.2f, hz + 1.0f);
        for (int i = 0; i < 30; ++i) {
            g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            frame(0.0f);
        }
        for (int i = 0; i < 180; ++i) {
            g_physics.update(1.0f / 60.0f, -5.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            g_structures.update(g_feet);
            frame(0.0f);
        }
        const bool inside = std::fabs(g_feet[0] - hx) < 1.9f && std::fabs(g_feet[2] - hz) < 1.9f;
        std::snprintf(buf, sizeof buf, "three seconds at a run left them at x %.2f (the wall is at %.2f): %s",
                      g_feet[0], hx + 2.0f, inside ? "INSIDE" : "outside");
        check(!inside, buf);
    }

    // --- 5. what the ghost refuses ---------------------------------------
    std::fprintf(f, "\n5. what placement refuses, and what it no longer does\n");
    {
        engine::build::Aim a;
        a.type = t_wall;
        a.station = "workbench";
        a.mode = engine::build::SnapMode::Free;
        a.has_ground = true;
        // A WALL THROUGH A WALL IS ALLOWED NOW, and that is the check
        // (ADR-009 decision 9c). A zero-thickness skeleton puts a
        // wall's foot at the UNDERSIDE of the floor it stands on and
        // a beam's underside on a post's top, so every ordinary join
        // interpenetrates by a piece thickness; the old refusal would
        // have forbidden all of them. Overlap is the trade the
        // lattice is bought with, so it is asserted rather than
        // merely allowed to happen.
        a.ground[0] = hx; a.ground[1] = hy + 0.12f; a.ground[2] = hz - 2.0f;
        for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
        a.eye[1] += 3.0f;
        a.dir[1] = -1.0f;
        engine::build::Ghost g1 = g_placement.solve(a);
        check(g1.ok, std::string("a wall THROUGH a wall is allowed: ") +
                         (g1.ok ? "yes" : std::string("REFUSED, ") + g1.why));
        // Floating in the air, touching nothing.
        a.ground[0] = hx + 20.0f; a.ground[1] = hy + 9.0f; a.ground[2] = hz + 20.0f;
        for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
        a.eye[1] += 3.0f;
        engine::build::Ghost g2 = g_placement.solve(a);
        check(!g2.ok, std::string("a wall in mid air: ") + (g2.ok ? "ALLOWED" : g2.why));
        // On the ground but far outside the workbench's 50 m.
        a.ground[0] = bench_at[0] + 120.0f; a.ground[2] = bench_at[2];
        a.ground[1] = gnd(a.ground[0], a.ground[2]);
        for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
        a.eye[1] += 3.0f;
        engine::build::Ghost g3 = g_placement.solve(a);
        check(!g3.ok, std::string("120 m from the bench: ") + (g3.ok ? "ALLOWED" : g3.why));
    }

    // --- 6. snapping: a translation, and nothing else ---------------------
    std::fprintf(f, "\n6. snapping\n");
    {
        // THE SKELETON FIRST, because everything else rests on it: a
        // 1 m lattice on the plane through the model origin, points
        // every metre with both ends included, and a single point on
        // any axis under a metre through.
        struct Want { const char* id; int n; };
        const Want want[] = {
            {"wood_wall_2x2", 9},      // 3 across x 3 up, on one plane
            {"wood_panel_1x1", 4},     // 2 x 2: a 1 m edge is ONE span
            {"wood_panel_1x2", 6},     // 2 across x 3 up
            {"wood_wall_2x1", 6},
            {"wood_floor_2x2", 9},
            {"wood_floor_1x1", 4},
            {"wood_beam_2", 3},        // a line: both ends and the middle
            {"wood_post_2", 3},
            {"wood_roof_2x2", 9},      // in PLAN, lifted onto the plate
        };
        bool lattice_ok = true;
        std::string lat;
        for (size_t i = 0; i < sizeof want / sizeof want[0]; ++i) {
            const int ti = g_pieces.find(want[i].id);
            const int got = ti >= 0 ? int(g_pieces[ti].snaps.size()) : -1;
            char one[72];
            std::snprintf(one, sizeof one, "%s %d/%d  ", want[i].id, got, want[i].n);
            lat += one;
            if (got != want[i].n) lattice_ok = false;
        }
        check(lattice_ok, "the lattice is what the numbers say: " + lat);
        // A 1 m PIECE HAS NO MIDPOINT, which is the arithmetic that
        // keeps a panel out of the straddling slot: n = ROUND(extent)
        // spans, so a 1 m edge is one span and its only points are
        // its ends. Section 11 measures what that buys in play.
        {
            const int tp = g_pieces.find("wood_panel_1x1");
            bool mid = false;
            if (tp >= 0)
                for (size_t i = 0; i < g_pieces[tp].snaps.size(); ++i)
                    if (std::fabs(g_pieces[tp].snaps[i].p[0]) < 1e-3f) mid = true;
            check(tp >= 0 && !mid,
                  "a 1 m panel has no point across its middle, so it cannot straddle");
        }
        // A ROOF'S POINTS ARE ON WHOLE METRES IN PLAN even though its
        // slope is 2.83 m long: that is what lands an eave corner on
        // the wall top under it.
        {
            const int tr = g_pieces.find("wood_roof_2x2");
            bool plan_ok = tr >= 0;
            if (tr >= 0)
                for (size_t i = 0; i < g_pieces[tr].snaps.size(); ++i) {
                    const float* q = g_pieces[tr].snaps[i].p;
                    if (std::fabs(q[0] - std::floor(q[0] + 0.5f)) > 1e-3f ||
                        std::fabs(q[2] - std::floor(q[2] + 0.5f)) > 1e-3f)
                        plan_ok = false;
                }
            check(plan_ok, "a roof's points are whole metres across and deep");
        }
    }
    {
        engine::build::Aim a;
        a.type = t_wall;
        a.station = "workbench";
        // Point at the top edge of the hut's east wall: a wall should
        // join it rather than land where the ray hit.
        a.ground[0] = hx + 2.0f; a.ground[1] = hy + 2.2f; a.ground[2] = hz + 1.0f;
        a.has_ground = true;
        for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
        a.eye[0] += 2.5f;
        a.eye[1] += 1.0f;
        a.dir[0] = -0.9f; a.dir[1] = -0.4f; a.dir[2] = 0.0f;
        const float dl = std::sqrt(a.dir[0] * a.dir[0] + a.dir[1] * a.dir[1] + a.dir[2] * a.dir[2]);
        for (int k = 0; k < 3; ++k) a.dir[k] /= dl;
        const engine::build::Ghost gs = g_placement.solve(a);
        std::snprintf(buf, sizeof buf, "a wall aimed at the hut's wall JOINED it (%s) at "
                                       "(%.2f, %.2f, %.2f), moving %.3f m to do it%s%s",
                      gs.snapped ? "yes" : "NO", gs.pos[0], gs.pos[1], gs.pos[2], gs.joint_d,
                      gs.ok ? "" : ", refused: ", gs.ok ? "" : gs.why.c_str());
        // THE BOUND IS THE HONEST ONE and it is not the snap radius.
        // A join is now measured from the CROSSHAIR as well as from the
        // ghost, so pointing at a join a piece-length from where the
        // piece lands is the whole point of it: the ghost may have to
        // travel the radius PLUS its own reach. (This aim is also a
        // case worth having -- the hut is roofed, so every join over
        // that wall is buried and the solver has to find a free one
        // further off.)
        check(gs.snapped &&
                  gs.joint_d <= engine::build::Placement::kSnapRadius + g_pieces[t_wall].radius,
              buf);
        // THE TWO SKELETONS REALLY MEET. A snap is "move the ghost so
        // one of its points lands on one of theirs", so one of its
        // points must now BE one of theirs, to the millimetre. It is
        // definitional and it is the one thing a broken transform
        // would break silently.
        {
            float worst = 1e30f;
            const engine::build::PieceDef& gd = g_pieces[gs.type];
            for (size_t i = 0; i < gd.snaps.size(); ++i) {
                float wp[3];
                engine::build::piece_point(gs.pos, gs.rot, gd.snaps[i].p, wp);
                float dd = 0.0f;
                for (int k = 0; k < 3; ++k) dd += (wp[k] - gs.joint_p[k]) * (wp[k] - gs.joint_p[k]);
                worst = (std::min)(worst, std::sqrt(dd));
            }
            std::snprintf(buf, sizeof buf,
                          "... and one of the ghost's own points sits ON the join, %.4f m off",
                          worst);
            check(worst < 1e-3f, buf);
        }
        // FREE JOINS NOTHING -- and, the point of the whole change,
        // THE SNAP DID NOT TURN THE PIECE: the pose is the same bit
        // for bit with snapping on and off. Everything the old solver
        // did to infer an orientation is gone, so if this ever fails
        // something has started guessing again.
        a.mode = engine::build::SnapMode::Free;
        const engine::build::Ghost gf = g_placement.solve(a);
        float dq = 0.0f;
        for (int k = 0; k < 4; ++k) dq += std::fabs(gs.rot[k] - gf.rot[k]);
        std::snprintf(buf, sizeof buf,
                      "free joins nothing (%s) and the snap left the pose alone (%.2e apart)",
                      gf.snapped ? "IT JOINED" : "ok", dq);
        check(!gf.snapped && dq < 1e-6f, buf);
        // THE WHEEL IS THE ONLY THING THAT TURNS IT, and it still
        // turns a piece that is joined to something.
        a.mode = engine::build::SnapMode::Snap;
        a.turn = 4;                      // 4 x 22.5 = 90 degrees
        const engine::build::Ghost gt = g_placement.solve(a);
        const float yaw0 = 2.0f * std::atan2(gs.rot[1], gs.rot[3]);
        const float yaw1 = 2.0f * std::atan2(gt.rot[1], gt.rot[3]);
        float dyaw = (yaw1 - yaw0) * 180.0f / 3.14159265f;
        while (dyaw < -180.0f) dyaw += 360.0f;
        while (dyaw > 180.0f) dyaw -= 360.0f;
        std::snprintf(buf, sizeof buf,
                      "four notches of the wheel turn a JOINED piece by %.1f degrees (%s)",
                      dyaw, gt.snapped ? "still joined" : "LOST THE JOIN");
        check(gt.snapped && std::fabs(std::fabs(dyaw) - 90.0f) < 0.5f, buf);
        a.turn = 0;
        // AND NOTHING IN RANGE DOES NOT JOIN. The snap radius is the
        // only tuning number snapping has; a test that never goes
        // past its edge is not testing it.
        a.ground[0] = hx + 40.0f; a.ground[2] = hz + 40.0f;
        a.ground[1] = gnd(a.ground[0], a.ground[2]);
        for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
        a.eye[1] += 3.0f;
        a.dir[0] = 0.0f; a.dir[1] = -1.0f; a.dir[2] = 0.0f;
        const engine::build::Ghost gn = g_placement.solve(a);
        check(!gn.snapped, "40 m from anything built, the ghost joins nothing");
    }

    // --- 6b. A DECK: 2 x 2 PIECES MADE CONTIGUOUS BY POINTING AT ONE ------
    // The failure that forced the join rule, and the one thing in
    // this file that has to keep working: "very difficult to
    // intuitively place/snap 2 x 2 pieces together".
    //
    // Point ANYWHERE on a 2 x 2 floor's own deck with a 2 x 2 floor
    // in hand. Under the first rule the ghost sat where the ray hit,
    // every pair it could take moved its centre onto a whole metre
    // of the target's, and the NEAREST such metre is 0 or +-1 -- a
    // whole or half burial, every time, from anywhere on the piece.
    // The tile beside it only won once the aim was half a metre PAST
    // the edge, which is off the piece and over nothing at all when
    // the deck is in the air. So the test aims at the DECK, which is
    // the gesture, and at three depths into it: near the rim, half
    // way, and a fifth of the way from the middle.
    std::fprintf(f, "\n6b. a 2x2 deck, extended by pointing at it\n");
    {
        const float dx = site[0] - 10.0f, dz = site[2] + 9.0f;
        const float dy = gnd(dx, dz);
        const float dpos[3] = {dx, dy, dz};
        const float drot[4] = {0, 0, 0, 1};
        const uint32_t d0 = g_structures.place(t_floor, dpos, drot, g_clock.seconds());
        const engine::build::PieceDef& dd = g_pieces[t_floor];
        // SQUARE TO THE WORLD, because the facing carries over from
        // the last piece put down and the sections before this one
        // have turned the wheel. A ghost at 45 degrees joins a
        // square floor at exactly one point, by arithmetic, and the
        // run comes out at root-two offsets -- which is correct and
        // is not what this is measuring.
        g_placement.forget_facing();
        engine::build::Aim da;
        da.type = t_floor;
        da.station = "workbench";
        da.has_ground = true;
        // Standing over the deck, looking down at it: the eye above
        // and the hand at chest height, as a player's are.
        auto look_at = [&](const float gp[3]) {
            for (int k = 0; k < 3; ++k) { da.ground[k] = gp[k]; da.hand[k] = gp[k]; }
            da.hand[1] += 1.5f;
            for (int k = 0; k < 3; ++k) da.eye[k] = da.hand[k];
            da.eye[1] += 1.0f;
            da.dir[0] = 0.0f; da.dir[1] = -1.0f; da.dir[2] = 0.0f;
        };
        bool deck_ok = d0 != 0;
        float worst = 0.0f;
        int shares = 99;
        for (int c = 0; c < 4 && deck_ok; ++c) {
            // 0.9, 0.5 and 0.2 of the way out towards the +x rim,
            // then 0.9 of the way towards -z.
            const float ox = c < 3 ? (c == 0 ? 0.9f : c == 1 ? 0.5f : 0.2f) : 0.0f;
            const float oz = c < 3 ? 0.0f : -0.9f;
            const float on[3] = {dx + ox, dy + dd.thickness, dz + oz};
            look_at(on);
            const engine::build::Ghost dg = g_placement.solve(da);
            const float want[3] = {dx + (c < 3 ? 2.0f : 0.0f), dy,
                                   dz + (c < 3 ? 0.0f : -2.0f)};
            float off = 0.0f;
            for (int k = 0; k < 3; ++k)
                off += (dg.pos[k] - want[k]) * (dg.pos[k] - want[k]);
            off = std::sqrt(off);
            if (off > worst) worst = off;
            if (dg.joint_share < shares) shares = dg.joint_share;
            std::fprintf(f, "   aiming %.1f m onto the deck: the next tile at "
                            "(%.2f, %.2f, %.2f), %.3f m from where it should be, "
                            "sharing %d points\n",
                         c < 3 ? ox : oz, dg.pos[0], dg.pos[1], dg.pos[2], off,
                         dg.joint_share);
            if (!dg.snapped || !dg.ok) deck_ok = false;
        }
        std::snprintf(buf, sizeof buf,
                      "four aims onto a 2x2 deck all give the tile beside it, worst %.3f m "
                      "out, sharing at least %d points (a whole edge is 3)", worst, shares);
        check(deck_ok && worst < 0.002f && shares == 3, buf);
        // AND THE OLD GESTURE STILL WORKS: point at the ground where
        // the tile goes and the nearest pair pulls it in, which is
        // what every other aim in this file does.
        if (d0) {
            const float beside[3] = {dx + 2.05f, dy + 0.03f, dz + 0.05f};
            look_at(beside);
            const engine::build::Ghost dg = g_placement.solve(da);
            const float want[3] = {dx + 2.0f, dy, dz};
            float off = 0.0f;
            for (int k = 0; k < 3; ++k)
                off += (dg.pos[k] - want[k]) * (dg.pos[k] - want[k]);
            std::snprintf(buf, sizeof buf,
                          "pointing where the tile GOES still works: %.3f m out",
                          std::sqrt(off));
            check(dg.snapped && std::sqrt(off) < 0.002f, buf);
        }
        // A RUN OF THREE, each one placed and then pointed at, which
        // is how a deck is actually laid.
        if (d0) {
            float at2[3] = {dx, dy, dz};
            bool run_ok = true;
            float worst_gap = 0.0f;
            std::vector<uint32_t> laid;
            for (int c = 0; c < 2 && run_ok; ++c) {
                const float on[3] = {at2[0] + 0.8f, at2[1] + dd.thickness, at2[2]};
                look_at(on);
                const engine::build::Ghost dg = g_placement.solve(da);
                if (!dg.ok || !dg.snapped) { run_ok = false; break; }
                if (std::fabs(dg.pos[0] - at2[0] - 2.0f) > worst_gap)
                    worst_gap = std::fabs(dg.pos[0] - at2[0] - 2.0f);
                if (std::fabs(dg.pos[2] - at2[2]) > worst_gap)
                    worst_gap = std::fabs(dg.pos[2] - at2[2]);
                laid.push_back(g_structures.place(dg.type, dg.pos, dg.rot,
                                                  g_clock.seconds(), dg.grounded));
                for (int k = 0; k < 3; ++k) at2[k] = dg.pos[k];
            }
            std::snprintf(buf, sizeof buf,
                          "a deck laid tile by tile: 3 tiles in a row, worst %.3f m off "
                          "the module", worst_gap);
            check(run_ok && worst_gap < 0.002f, buf);
            for (uint32_t id : laid) g_structures.remove(id);
        }
        if (d0) g_structures.remove(d0);
    }

    // --- 6c. THIRD PERSON AIMS AT THE SAME THING AS FIRST PERSON ----------
    // The second thing the player found, and it is the one fault here
    // that no amount of solver work would have fixed: "I had to go
    // into 1st person view, the model was interfering with raycasting
    // to objects for snapping".
    //
    // It was not the model and it was not the raycast. `reach` is a
    // distance from the HAND and `Structures::aim` has always read it
    // that way, but the solver compared the hit's distance ALONG THE
    // RAY against it -- and in third person the camera is 4.5 m
    // behind the hand, so every piece more than half a metre in front
    // of the player failed `rdist < reach` and was thrown away. The
    // ghost then fell back to arm's length from the CAMERA, which is
    // the player's own feet. First person has eye == hand and none of
    // it happens, which is exactly what they saw.
    //
    // So the check is the INVARIANT, not the symptom: the same aim
    // from a third-person eye and a first-person one puts the piece
    // in the same place. It goes through build_frame, which is the
    // window's own path -- a test that called `solve` itself would
    // pass with build_aim_from's terrain ray still too short.
    std::fprintf(f, "\n6c. third person aims at what first person does\n");
    {
        float head[3];
        chop_origin(head);
        // A wall 3 m in front of the player, and the aim level at its
        // upper half so the terrain ray finds nothing: the piece ray
        // is the whole of the question.
        const float wx = head[0], wz = head[2] + 3.0f;
        const float wy = gnd(wx, wz);
        const float wpos[3] = {wx, wy, wz};
        const float wrot[4] = {0, 0, 0, 1};
        const uint32_t wid = g_structures.place(t_wall, wpos, wrot, g_clock.seconds(), true);
        int wall_recipe = -1;
        for (size_t i = 0; i < g_build_menu.size(); ++i)
            if (g_recipes[g_build_menu[i]].piece == g_pieces[t_wall].id)
                wall_recipe = g_build_menu[i];
        check(wid != 0 && wall_recipe >= 0, "a wall 3 m ahead, and a wall in the hammer's hand");
        if (wid && wall_recipe >= 0) {
            const int was_recipe = g_build_recipe;
            const bool was_cap = g_captured;
            const engine::Camera was_cam = g_camera;
            g_build_recipe = wall_recipe;
            g_captured = true;
            g_placement.forget_facing();
            float dir[3] = {wpos[0] - head[0], wpos[1] + 1.5f - head[1], wpos[2] - head[2]};
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (int k = 0; k < 3; ++k) dir[k] /= dl;
            g_camera.yaw = std::atan2(dir[0], dir[2]);
            g_camera.pitch = std::asin(dir[1]);
            float where[2][3] = {};
            bool joined[2] = {false, false};
            float join_reach[2] = {0.0f, 0.0f};
            for (int c = 0; c < 2; ++c) {
                const float back = c == 0 ? 4.5f : 0.0f;   // third person, then first
                g_camera.x = head[0] - dir[0] * back;
                g_camera.y = head[1] - dir[1] * back;
                g_camera.z = head[2] - dir[2] * back;
                build_frame(0.0f);
                for (int k = 0; k < 3; ++k) where[c][k] = g_ghost.pos[k];
                joined[c] = g_ghost.snapped && g_ghost.target == wid;
                float jd = 0.0f;
                for (int k = 0; k < 3; ++k)
                    jd += (g_ghost.joint_p[k] - head[k]) * (g_ghost.joint_p[k] - head[k]);
                join_reach[c] = std::sqrt(jd);
                std::fprintf(f, "   the eye %.1f m behind the hand: the ghost at "
                                "(%.2f, %.2f, %.2f), %s, the join %.2f m from the hand\n",
                             back, where[c][0], where[c][1], where[c][2],
                             joined[c] ? "joined the wall" : "JOINED NOTHING", join_reach[c]);
            }
            float apart = 0.0f;
            for (int k = 0; k < 3; ++k)
                apart += (where[0][k] - where[1][k]) * (where[0][k] - where[1][k]);
            apart = std::sqrt(apart);
            std::snprintf(buf, sizeof buf,
                          "the same aim from both eyes puts it in the same place, %.4f m "
                          "apart, both joined (%s), the join within reach (%.2f m of %.1f)",
                          apart, joined[0] && joined[1] ? "yes" : "NO",
                          (std::max)(join_reach[0], join_reach[1]), kBuildReach);
            check(joined[0] && joined[1] && apart < 0.001f &&
                      (std::max)(join_reach[0], join_reach[1]) <= kBuildReach,
                  buf);
            g_build_recipe = was_recipe;
            g_captured = was_cap;
            g_camera = was_cam;
        }
        if (wid) g_structures.remove(wid);
        // AND THE TERRAIN RAY IS THE OTHER HALF OF THE SAME MISTAKE.
        // It was a flat reach + 4 m from the CAMERA, so in third
        // person the ground more than about four metres ahead of the
        // player was never found -- and the wheel takes the camera to
        // 18 m, where none of it was. Zoomed well out, pointing at
        // the ground at the player's feet put the ghost five metres
        // BEHIND them, which is `nothing_hit` doing what it is for
        // with nothing to work from.
        {
            float head2[3];
            chop_origin(head2);
            const float gx = head2[0], gz = head2[2] + 3.5f;
            const float gy = gnd(gx, gz);
            float dir2[3] = {gx - head2[0], gy - head2[1], gz - head2[2]};
            const float dl2 = std::sqrt(dir2[0] * dir2[0] + dir2[1] * dir2[1] + dir2[2] * dir2[2]);
            for (int k = 0; k < 3; ++k) dir2[k] /= dl2;
            const int was_recipe = g_build_recipe;
            const bool was_cap = g_captured;
            const engine::Camera was_cam = g_camera;
            int wall_recipe2 = -1;
            for (size_t i = 0; i < g_build_menu.size(); ++i)
                if (g_recipes[g_build_menu[i]].piece == g_pieces[t_wall].id)
                    wall_recipe2 = g_build_menu[i];
            if (wall_recipe2 >= 0) g_build_recipe = wall_recipe2;
            g_captured = true;
            g_camera.yaw = std::atan2(dir2[0], dir2[2]);
            g_camera.pitch = std::asin(dir2[1]);
            g_camera.x = head2[0] - dir2[0] * 10.0f;
            g_camera.y = head2[1] - dir2[1] * 10.0f;
            g_camera.z = head2[2] - dir2[2] * 10.0f;
            build_frame(0.0f);
            float off = 0.0f;
            const float want2[3] = {gx, gy, gz};
            for (int k = 0; k < 3; ++k)
                off += (g_ghost.pos[k] - want2[k]) * (g_ghost.pos[k] - want2[k]);
            off = std::sqrt(off);
            std::snprintf(buf, sizeof buf,
                          "with the camera 10 m back, the ground 3.5 m ahead is still found: "
                          "the ghost %.2f m from it%s%s", off,
                          g_ghost.ok ? "" : ", refused: ", g_ghost.ok ? "" : g_ghost.why.c_str());
            check(off < 0.5f, buf);
            g_build_recipe = was_recipe;
            g_captured = was_cap;
            g_camera = was_cam;
        }
    }

    // --- 6d. THE CROSSHAIR'S PIECE IS THE ONE IN FRONT OF THE PLAYER ------
    // Found in play: "when attempting to delete a build piece in 3rd
    // person, it will usually delete something near the camera instead
    // of what the player is looking at (e.g. a roof piece behind the
    // player)". `Structures::aim` tested each piece's WORLD BOX from
    // the camera, clamped at t = 0: a roof's box is the whole wedge of
    // air under it, so a camera standing in a roofed room was INSIDE a
    // roof and the slab test called that a hit at the eye itself --
    // nearer than anything, and within reach of the hand. Placement
    // asks the same function what the crosshair is on.
    //
    // Three aims at one floor 2 m ahead, each with something in the
    // way that is not what the player is pointing at, and each fails a
    // different half of the fix: a roof whose AIR holds the third-
    // person camera (either half fixes it; it is the reported case and
    // goes through build_remove and build_frame), a roof whose air
    // holds the player's own head in first person (only the HULL test
    // fixes that -- nothing is behind a first-person eye), and a wall
    // standing across the ray between the camera and the player (only
    // the cut BEHIND THE PLAYER fixes that -- it is a real surface).
    std::fprintf(f, "\n6d. the crosshair's piece is in front of the player, not near the camera\n");
    {
        float head[3];
        chop_origin(head);
        // Puts a piece so its local box's middle lands at `mid` (y: the
        // box's BOTTOM at `bot` when given).
        auto put_at = [&](int type, const float mid[3], bool by_bottom, float bot) -> uint32_t {
            const engine::build::PieceDef& pd = g_pieces[type];
            float p[3];
            for (int k = 0; k < 3; ++k) p[k] = mid[k] - 0.5f * (pd.lo[k] + pd.hi[k]);
            if (by_bottom) p[1] = bot - pd.lo[1];
            const float rot[4] = {0, 0, 0, 1};
            return g_structures.place(type, p, rot, g_clock.seconds(), false);
        };
        const engine::build::PieceDef& fd = g_pieces[t_floor];
        const float fz = head[2] + 2.0f;
        const float fmid[3] = {head[0], gnd(head[0], fz) + 0.5f * (fd.hi[1] - fd.lo[1]), fz};
        uint32_t floor_id = put_at(t_floor, fmid, false, 0.0f);
        const float aimp[3] = {fmid[0], fmid[1] + 0.5f * (fd.hi[1] - fd.lo[1]), fmid[2]};
        float dir[3] = {aimp[0] - head[0], aimp[1] - head[1], aimp[2] - head[2]};
        const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (int k = 0; k < 3; ++k) dir[k] /= dl;
        const float back = 4.5f;
        const float cam[3] = {head[0] - dir[0] * back, head[1] - dir[1] * back, head[2] - dir[2] * back};
        auto aimed = [&](const float eye[3]) -> uint32_t {
            uint32_t id = 0;
            float dist = 0.0f;
            return g_structures.aim(eye, dir, head, kBuildReach, id, dist) ? id : 0u;
        };
        check(floor_id != 0 && aimed(cam) == floor_id && aimed(head) == floor_id,
              "a floor 2 m ahead is what the crosshair is on, from either eye, with nothing "
              "in the way");

        // (a) The reported case: a roof whose air holds the camera.
        {
            const uint32_t roof = put_at(t_roof, cam, true, cam[1] - 0.3f);
            const uint32_t got = aimed(cam);
            // The window's own path: the ghost and the middle button.
            const int was_recipe = g_build_recipe;
            const bool was_cap = g_captured;
            const engine::Camera was_cam = g_camera;
            int wall_recipe = -1;
            for (size_t i = 0; i < g_build_menu.size(); ++i)
                if (g_recipes[g_build_menu[i]].piece == g_pieces[t_wall].id)
                    wall_recipe = g_build_menu[i];
            if (wall_recipe >= 0) g_build_recipe = wall_recipe;
            g_captured = true;
            g_camera.yaw = std::atan2(dir[0], dir[2]);
            g_camera.pitch = std::asin(dir[1]);
            g_camera.x = cam[0];
            g_camera.y = cam[1];
            g_camera.z = cam[2];
            build_frame(0.0f);
            const uint32_t ghost_on = g_ghost.snapped ? g_ghost.target : 0u;
            build_remove();
            const bool floor_gone = g_structures.find(floor_id) == nullptr;
            const bool roof_stands = g_structures.find(roof) != nullptr;
            std::snprintf(buf, sizeof buf,
                          "third person, the camera standing under a roof %.1f m behind the "
                          "player: the crosshair is on %s, the ghost joined %s, and the hammer "
                          "took %s",
                          back, got == floor_id ? "the floor" : (got == roof ? "THE ROOF" : "something else"),
                          ghost_on == floor_id ? "the floor" : (ghost_on == roof ? "THE ROOF" : "something else"),
                          floor_gone && roof_stands ? "the floor" : (roof_stands ? "nothing" : "THE ROOF"));
            check(roof != 0 && got == floor_id && ghost_on == floor_id && floor_gone && roof_stands, buf);
            g_build_recipe = was_recipe;
            g_captured = was_cap;
            g_camera = was_cam;
            if (roof_stands) g_structures.remove(roof);
            if (!floor_gone) g_structures.remove(floor_id);
            floor_id = put_at(t_floor, fmid, false, 0.0f);
        }
        // (b) First person, a roof whose air holds the head: nothing
        // is behind the eye here, so only the hull test can say no.
        {
            const uint32_t roof = put_at(t_roof, head, true, head[1] - 0.3f);
            const uint32_t got = aimed(head);
            std::snprintf(buf, sizeof buf,
                          "first person under a roof whose box holds the head: the crosshair is "
                          "on %s",
                          got == floor_id ? "the floor" : (got == roof ? "THE ROOF" : "something else"));
            check(roof != 0 && got == floor_id, buf);
            if (roof) g_structures.remove(roof);
        }
        // (c) A wall across the ray between the camera and the player:
        // a real surface, but behind them.
        {
            const float wmid[3] = {cam[0] + dir[0] * 2.5f, cam[1] + dir[1] * 2.5f,
                                   cam[2] + dir[2] * 2.5f};
            const uint32_t wall = put_at(t_wall, wmid, false, 0.0f);
            const uint32_t got = aimed(cam);
            std::snprintf(buf, sizeof buf,
                          "third person, a wall across the ray 2 m behind the player: the "
                          "crosshair is on %s",
                          got == floor_id ? "the floor" : (got == wall ? "THE WALL" : "something else"));
            check(wall != 0 && got == floor_id, buf);
            if (wall) g_structures.remove(wall);
        }
        if (floor_id) g_structures.remove(floor_id);
    }

    // --- 7. through a save -------------------------------------------------
    std::fprintf(f, "\n7. through a save\n");
    {
        std::string err;
        const bool saved = g_structures.save("build/build_test.bin", wg.field_id(), err);
        check(saved, "the structures save " + err);
        engine::build::Structures back;
        back.init(&g_pieces, nullptr);        // no physics: the poses are the point
        bool mis = false;
        const bool loaded = back.load("build/build_test.bin", wg.field_id(), err, mis);
        check(loaded && !mis, "... and load " + err);
        bool same = back.pieces().size() == g_structures.pieces().size();
        float worst = 0.0f;
        if (same) {
            for (size_t i = 0; i < back.pieces().size(); ++i) {
                const engine::build::Placed& a2 = g_structures.pieces()[i];
                const engine::build::Placed& b2 = back.pieces()[i];
                if (a2.type != b2.type) { same = false; break; }
                for (int k = 0; k < 3; ++k)
                    worst = (std::max)(worst, std::fabs(a2.pos[k] - b2.pos[k]));
            }
        }
        std::snprintf(buf, sizeof buf, "%zu pieces came back, worst %.4f m out", back.pieces().size(), worst);
        check(same && worst < 0.001f, buf);
        // Another world's save is refused.
        engine::build::Structures other;
        other.init(&g_pieces, nullptr);
        bool mis2 = false;
        const bool bad = other.load("build/build_test.bin", wg.field_id() ^ 0x5eedull, err, mis2);
        check(!bad && mis2, "another world's structures are refused");
    }

    // --- 8. the build menu, as the UI sees it --------------------------------
    // The hammer's menu and the inventory's crafting column are two
    // halves of one table, and the whole point is that they are
    // DISJOINT: a piece is placed and never made into the bag.
    std::fprintf(f, "\n8. the build menu (engine.recipes / engine.build_recipes)\n");
    {
        build_frame(0.0f);   // the window's own path: it is what sets the stations
        const std::vector<engine::ui::RecipeView> craftable = recipe_views(false);
        const std::vector<engine::ui::RecipeView> buildable = recipe_views(true);
        bool piece_in_craft = false;
        for (size_t i = 0; i < craftable.size(); ++i)
            if (craftable[i].builds) piece_in_craft = true;
        bool item_in_build = false;
        for (size_t i = 0; i < buildable.size(); ++i)
            if (!buildable[i].builds) item_in_build = true;
        check(!piece_in_craft, "no piece in the crafting column");
        check(!item_in_build, "no item in the build menu");
        std::snprintf(buf, sizeof buf, "%zu pieces in the menu, %zu things to craft",
                      buildable.size(), craftable.size());
        check(buildable.size() == g_build_menu.size() && !buildable.empty(), buf);

        int sel = 0;
        for (size_t i = 0; i < buildable.size(); ++i)
            if (buildable[i].selected) ++sel;
        check(sel == 1, "exactly one piece is in the hammer's hand");

        // THE LAMP IS BEHIND A MATERIAL, which is discovery doing its
        // job and is worth asserting because it looks like a missing
        // row until you know: `mushroom_lamp` costs three glowing
        // mushrooms, so it is not in the menu until one has been
        // held, and nothing in this test had been in a cave. One
        // mushroom in the bag and the row appears -- the chain from
        // ADR-010 phase 6's emissive piece back to the only thing in
        // the world that gives that material.
        {
            const int gm = g_items.find("glow_mushroom");
            bool had = false;
            for (size_t i = 0; i < buildable.size(); ++i)
                if (buildable[i].id == "mushroom_lamp") had = true;
            if (gm >= 0) g_surv.give(gm, 1);
            const std::vector<engine::ui::RecipeView> after = recipe_views(true);
            bool now = false;
            for (size_t i = 0; i < after.size(); ++i)
                if (after[i].id == "mushroom_lamp") now = true;
            std::snprintf(buf, sizeof buf,
                          "the mushroom lamp is unknown until a mushroom is held (%zu rows, "
                          "then %zu)",
                          buildable.size(), after.size());
            check(gm >= 0 && !had && now, buf);
        }

        // Standing at the bench, a wall may be built; the tile is
        // greyed by the same evaluator the click runs.
        const int r_wall = g_recipes.find("wood_wall_2x2");
        check(r_wall >= 0 && g_surv.can_build(r_wall) == engine::player::CraftResult::Ok,
              "beside the bench, a 2x2 wall can be built");

        // A click in the menu: engine.build_select by id, and the
        // Shift + wheel quick-swap stepping from whatever that left.
        build_select("wood_wall_2x2");
        check(build_recipe_in_hand() == r_wall, "the menu put the 2x2 wall in hand");
        build_step(1);
        const int after = build_recipe_in_hand();
        build_step(-1);
        check(after != r_wall && build_recipe_in_hand() == r_wall,
              "the wheel steps off it and back");

        // The selection is a RECIPE, not a place in the list: learning
        // something new must not silently change what is in hand.
        const size_t was = g_build_menu.size();
        build_refresh_menu();
        check(g_build_menu.size() == was && build_recipe_in_hand() == r_wall,
              "... and a rebuilt menu still holds it");

        // ... and the wall actually goes up THROUGH THE WINDOW'S OWN
        // PATH. Section 1 only ever placed the bench this way, which
        // needs no station, and sections 2 and 6 go straight to
        // Structures::place -- so nothing had ever paid for a
        // station-gated piece, which is the one thing a wall is.
        {
            const bool was_cap = g_captured;
            g_captured = true;
            // Section 4 ran the character at the hut's wall and left
            // them there; stand them back by the bench, on the far
            // side from the hut, so the ray cannot find a hut piece.
            g_physics.place_character(site[0] - 5.0f, gnd(site[0] - 5.0f, site[2] - 5.0f) + 1.0f,
                                      site[2] - 5.0f);
            for (int i = 0; i < 40; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                frame(0.0f);
            }
            const float target[3] = {site[0] - 2.5f, gnd(site[0] - 2.5f, site[2] - 2.5f),
                                     site[2] - 2.5f};
            float head[3];
            chop_origin(head);
            float dir[3] = {target[0] - head[0], target[1] + 0.2f - head[1], target[2] - head[2]};
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (int k = 0; k < 3; ++k) dir[k] /= dl;
            g_camera.yaw = std::atan2(dir[0], dir[2]);
            g_camera.pitch = std::asin(dir[1]);
            g_camera.x = head[0] - dir[0] * g_cam_dist;
            g_camera.y = head[1] - dir[1] * g_cam_dist;
            g_camera.z = head[2] - dir[2] * g_cam_dist;
            const size_t before = g_structures.pieces().size();
            const int had = g_surv.inventory().count_of(wood);
            build_frame(0.0f);
            // The WHEEL turns the ghost, 22.5 degrees a notch. Solved
            // directly rather than through build_frame, which reads
            // Alt off the keyboard for free placement and would
            // otherwise decide this test's mode for it.
            {
                const int was_turn = g_build_turn;
                engine::build::Aim ta;
                ta.type = g_pieces.find(g_recipes[r_wall].piece);
                ta.station = g_recipes[r_wall].station;
                build_aim_from(ta);
                ta.mode = engine::build::SnapMode::Free;
                check(ta.turn == was_turn, "the wheel's count reaches the ghost's aim");
                const engine::build::Ghost g0 = g_placement.solve(ta);
                g_build_turn = (was_turn + 1) % 16;
                build_aim_from(ta);
                ta.mode = engine::build::SnapMode::Free;
                const engine::build::Ghost g1 = g_placement.solve(ta);
                float dot = 0.0f;
                for (int k = 0; k < 4; ++k) dot += g0.rot[k] * g1.rot[k];
                // cos(half of 22.5 degrees) is 0.98079: nearer 1 than
                // that and it did not turn.
                std::snprintf(buf, sizeof buf,
                              "a wheel notch turns the ghost 22.5 degrees (q.q %.5f)", std::fabs(dot));
                check(std::fabs(dot) < 0.9815f && std::fabs(dot) > 0.9801f, buf);
                g_build_turn = was_turn;
            }
            std::snprintf(buf, sizeof buf, "the wall's ghost may go there%s%s",
                          g_ghost.ok ? "" : ": ", g_ghost.ok ? "" : g_ghost.why.c_str());
            check(g_ghost.ok, buf);
            build_place();
            const int now = g_surv.inventory().count_of(wood);
            std::snprintf(buf, sizeof buf,
                          "a station-gated wall went up through build_place: %zu -> %zu pieces, "
                          "4 wood (%d -> %d)",
                          before, g_structures.pieces().size(), had, now);
            check(g_structures.pieces().size() == before + 1 && had - now == 4, buf);
            // And back down again, refunded in full -- the middle
            // button's job.
            if (g_structures.pieces().size() == before + 1) {
                const uint32_t put = g_build_placed;
                build_remove();
                const bool gone = g_structures.find(put) == nullptr;
                std::snprintf(buf, sizeof buf,
                              "... taken back: piece %u %s, %zu pieces, wood %d -> %d",
                              put, gone ? "gone" : "STILL THERE", g_structures.pieces().size(),
                              now, g_surv.inventory().count_of(wood));
                check(gone && g_structures.pieces().size() == before &&
                          g_surv.inventory().count_of(wood) == had, buf);
            }
            g_captured = was_cap;
        }
    }

    // --- 9. a RUN of walls: the thing a builder does most -------------------
    // Aim a little further along a line each time and put a wall
    // down. What comes out says whether snapping gives straight lines
    // and flat planes, which is the whole job (ADR-009 decision 9).
    //
    // WHAT THIS ASSERTS CHANGED WITH DECISION 9c, and the change is
    // the point rather than a concession to it. The old solver placed
    // a piece in its TARGET'S frame and never consulted the ground,
    // so a run could not climb and this said "6 of 6 ON THE LEVEL" on
    // a slope that rises 1.36 m. A translation puts the ghost where
    // the player POINTS, and here the player points at rising ground
    // -- so the run steps UP, by a whole metre, once the ground gets
    // more than half a module ahead of it. That is the right answer
    // for someone walking a wall up a hill, and it is what "all
    // buildings share a common METRE level" buys: the run follows the
    // hill to the nearest module and can never land between two.
    //
    // So what is held here is collinear, square, and ON THE MODULE --
    // never at a height of its own -- with the climb tracking the
    // ground's to within half a module. A staircase of ARBITRARY
    // heights is still the failure this exists to catch; a staircase
    // of whole metres is a staircase.
    std::fprintf(f, "\n9. a run of six walls, and the facing that carries over\n");
    {
        const bool was_cap = g_captured;
        g_captured = true;
        build_select("wood_wall_2x2");
        g_build_turn = 0;
        // THE FIRST piece faces the player, and this asserts that, so
        // it has to start with no previous one -- section 8 put a
        // wall down and its facing now carries. Finding this is the
        // feature working: in play only the first piece of a session
        // has nothing to inherit from.
        g_placement.forget_facing();
        const float sx = site[0] - 10.0f, sz = site[2] - 2.0f;
        std::vector<float> ys, yaws, xs, zs;
        for (int i = 0; i < 6; ++i) {
            // ALONG THE WALL'S OWN WIDTH (world x at yaw 0), which
            // is what "a run of walls" means; stepping across it
            // instead lays six parallel panels that cannot join.
            const float tx = sx + float(i) * 2.0f, tz = sz;
            const float ty = gnd(tx, tz);
            g_physics.place_character(tx, ty + 1.0f, tz - 3.0f);
            for (int k = 0; k < 30; ++k) {
                g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                frame(0.0f);
            }
            float head[3];
            chop_origin(head);
            float dir[3] = {tx - head[0], ty + 0.2f - head[1], tz - head[2]};
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (int k = 0; k < 3; ++k) dir[k] /= dl;
            g_camera.yaw = std::atan2(dir[0], dir[2]);
            g_camera.pitch = std::asin(dir[1]);
            g_camera.x = head[0] - dir[0] * g_cam_dist;
            g_camera.y = head[1] - dir[1] * g_cam_dist;
            g_camera.z = head[2] - dir[2] * g_cam_dist;
            const size_t had = g_structures.pieces().size();
            build_frame(0.0f);
            const bool snapped = g_ghost.snapped;
            const std::string why = g_ghost.why;
            build_place();
            if (g_structures.pieces().size() == had) {
                std::fprintf(f, "   wall %d: REFUSED (%s)\n", i, why.c_str());
                continue;
            }
            const engine::build::Placed& q = g_structures.pieces().back();
            if (i == 0) {
                // THE FIRST PIECE FACES THE PLAYER. Its own +z, turned
                // by its pose, should point back down the view: before
                // this the free branch knew only the player's wheel and
                // every first wall came out facing world +x however you
                // had walked up to the spot.
                const float fwd_local[3] = {0.0f, 0.0f, 1.0f};
                float face[3];
                engine::build::piece_dir(q.rot, fwd_local, face);
                // COMPARE HEADINGS, NOT THE 3D AIM. A piece's pose is
                // a YAW, so `face` is horizontal -- while the player is
                // looking DOWN at the ground three metres ahead, about
                // 24 degrees, which caps the 3D dot at cos(24) = 0.912
                // however perfectly the wall faces them. The old bound
                // of 0.9 sat a hundredth under that ceiling, so what
                // this measured was how steeply the test's own camera
                // happened to be looking -- which is the GROUND, and it
                // read 0.883, 0.887 and 0.865 on three worlds in a row
                // while the facing was right in all three. Flattened,
                // the only error left is the facing's own snap to the
                // wheel's 22.5 degrees, so half a step is the bound:
                // cos(11.25) = 0.981.
                const float fh = std::sqrt(face[0] * face[0] + face[2] * face[2]);
                const float dh = std::sqrt(dir[0] * dir[0] + dir[2] * dir[2]);
                const float d2 = (fh > 1e-4f && dh > 1e-4f)
                                     ? -(face[0] * dir[0] + face[2] * dir[2]) / (fh * dh)
                                     : 0.0f;
                std::snprintf(buf, sizeof buf,
                              "the first wall faces the player who put it down, by HEADING "
                              "(%.3f; half a 22.5 deg step is 0.981)", d2);
                check(d2 > 0.975f, buf);
            }
            const float yaw = std::atan2(2.0f * (q.rot[3] * q.rot[1] + q.rot[0] * q.rot[2]),
                                         1.0f - 2.0f * (q.rot[1] * q.rot[1] + q.rot[0] * q.rot[0]));
            std::fprintf(f, "   wall %d: (%.3f, %.3f, %.3f) yaw %+7.2f deg  %s\n", i,
                         q.pos[0], q.pos[1], q.pos[2], yaw * 57.29578f,
                         snapped ? "snapped" : "free");
            xs.push_back(q.pos[0]); ys.push_back(q.pos[1]); zs.push_back(q.pos[2]);
            yaws.push_back(yaw * 57.29578f);
        }
        if (ys.size() >= 2) {
            float dx = 0.0f, dyaw = 0.0f, off_grid = 0.0f;
            int level = 0;
            for (size_t i = 1; i < ys.size(); ++i) {
                dx = (std::max)(dx, std::fabs(zs[i] - zs[0]));
                float a2 = std::fabs(yaws[i] - yaws[0]);
                if (a2 > 180.0f) a2 = 360.0f - a2;
                dyaw = (std::max)(dyaw, a2);
                // Every wall must sit on the MODULE the run started
                // on -- a whole number of METRES above or below it,
                // which is the lattice's own step, never at a height
                // of its own.
                const float steps = ys[i] - ys[0];
                off_grid = (std::max)(off_grid, std::fabs(steps - std::floor(steps + 0.5f)));
                if (std::fabs(ys[i] - ys[0]) < 0.01f) ++level;
            }
            const float climb = ys.back() - ys[0];
            const float slope = gnd(sx + 10.0f, sz) - gnd(sx, sz);
            std::snprintf(buf, sizeof buf,
                          "%zu of 6 stand, collinear to %.3f m, square to %.2f deg, on the "
                          "module to %.3f m; %d on the level, and the run climbs %.2f m "
                          "where the ground climbs %.2f",
                          ys.size(), dx, dyaw, off_grid, level + 1, climb, slope);
            check(ys.size() == 6 && dx < 0.02f && dyaw < 1.0f && off_grid < 0.02f &&
                      std::fabs(climb - slope) < 0.5f, buf);
        } else {
            check(false, "a run of walls could not be built at all");
        }

        // THE FACING CARRIES OVER BETWEEN FREE PLACEMENTS. Two walls
        // far enough apart that neither is in the other's reach, put
        // down from two different directions: the second must come
        // out at the first's angle, not at the one the player
        // happens to be looking along. Every free placement used to
        // take the aim's own heading, so a run of free-standing
        // pieces had to be dialled back to true by hand each time --
        // "it is most common to keep building in a straight line,
        // and it gets annoying having to rotate constantly".
        {
            g_placement.forget_facing();
            const float spot[2][2] = {{site[0] - 12.0f, site[2] + 8.0f},
                                      {site[0] - 6.0f, site[2] + 14.0f}};
            // Walk up to each from a DIFFERENT side, so the heading
            // the aim would give is nowhere near the same.
            const float from[2][2] = {{0.0f, -3.2f}, {-3.2f, 0.0f}};
            float yaws[2] = {0.0f, 0.0f};
            uint32_t made[2] = {0, 0};
            for (int c = 0; c < 2; ++c) {
                const float tx = spot[c][0], tz = spot[c][1];
                const float ty = gnd(tx, tz);
                g_build_turn = c == 0 ? 2 : 0;    // 45 degrees on the first only
                g_physics.place_character(tx + from[c][0], ty + 1.0f, tz + from[c][1]);
                for (int k = 0; k < 30; ++k) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    frame(0.0f);
                }
                float head[3];
                chop_origin(head);
                float dir[3] = {tx - head[0], ty + 0.2f - head[1], tz - head[2]};
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                g_camera.yaw = std::atan2(dir[0], dir[2]);
                g_camera.pitch = std::asin(dir[1]);
                g_camera.x = head[0] - dir[0] * g_cam_dist;
                g_camera.y = head[1] - dir[1] * g_cam_dist;
                g_camera.z = head[2] - dir[2] * g_cam_dist;
                const size_t had = g_structures.pieces().size();
                build_frame(0.0f);
                const bool snapped = g_ghost.snapped;
                build_place();
                if (g_structures.pieces().size() == had) continue;
                const engine::build::Placed& q = g_structures.pieces().back();
                made[c] = q.id;
                yaws[c] = std::atan2(2.0f * (q.rot[3] * q.rot[1] + q.rot[0] * q.rot[2]),
                                     1.0f - 2.0f * (q.rot[1] * q.rot[1] + q.rot[0] * q.rot[0])) *
                          57.29578f;
                std::fprintf(f, "   free wall %d at (%.1f, %.1f) approached from %s: yaw %+7.2f%s\n",
                             c, tx, tz, c == 0 ? "the south" : "the west", yaws[c],
                             snapped ? "  (SNAPPED, not free)" : "");
            }
            float d = std::fabs(yaws[1] - yaws[0]);
            if (d > 180.0f) d = 360.0f - d;
            std::snprintf(buf, sizeof buf,
                          "the second free wall kept the first's facing (%.2f deg apart)", d);
            check(made[0] && made[1] && d < 1.0f, buf);
            for (int c = 0; c < 2; ++c) if (made[c]) g_structures.remove(made[c]);
            g_build_turn = 0;
            g_placement.forget_facing();
        }
        g_captured = was_cap;
    }

    // --- 10. a wall on EACH of a floor's four edges -------------------------
    // The one a player found, and the reason it is still here. A wall
    // used to mate only with a floor's five DECK sockets, all of them
    // pointing straight up, so the "which normal does the aim agree
    // with" test scored them alike and the first always won: one edge
    // was reachable and no other, from anywhere, in any snap mode.
    // The sockets are gone and a floor is nine points on a 1 m
    // lattice, so the question is now simply whether the aim decides
    // WHERE -- which is the only thing it should ever have decided.
    std::fprintf(f, "\n10. a wall on each of a floor's four edges\n");
    {
        const float fx = site[0] - 4.0f, fz = site[2] + 7.0f;
        const float fy = gnd(fx, fz);
        const float fpos[3] = {fx, fy, fz};
        const float frot[4] = {0, 0, 0, 1};
        const uint32_t fid = g_structures.place(t_floor, fpos, frot, g_clock.seconds());
        check(fid != 0, "a floor to stand walls on");
        if (fid) {
            const engine::build::PieceDef& fd = g_pieces[t_floor];
            // Four points on its deck, each well towards one rim.
            const float spot[4][3] = {{-fd.w * 0.45f, fd.thickness, 0.0f},
                                      {fd.w * 0.45f, fd.thickness, 0.0f},
                                      {0.0f, fd.thickness, -fd.h * 0.45f},
                                      {0.0f, fd.thickness, fd.h * 0.45f}};
            // A WALL IS PUT ON A RIM BY TURNING IT ALONG THAT RIM,
            // which is the wheel's job and no longer the solver's
            // (decision 9c). Unturned it runs along x, so it has a
            // join to make with the +-z rims and none with the +-x
            // ones: aimed at those it lands across the middle,
            // correctly -- three of its points on the floor's where
            // a wall hanging half off the +x rim has two. Turned a
            // quarter it runs along z and the +-x rims are its.
            // Nothing is carried over from the pieces already put
            // down, so the heading is the wheel's alone.
            g_placement.forget_facing();
            engine::build::Aim fa;
            fa.type = t_wall;
            fa.station = "workbench";
            fa.mode = engine::build::SnapMode::Snap;
            fa.has_ground = true;
            for (int k = 0; k < 3; ++k) fa.hand[k] = fpos[k];
            fa.hand[1] += 1.5f;
            for (int k = 0; k < 3; ++k) fa.eye[k] = fa.hand[k];
            fa.eye[1] += 10.0f;
            fa.dir[0] = 0.0f; fa.dir[1] = 1.0f; fa.dir[2] = 0.0f;   // at the sky: no ray hit
            float where[4][3] = {};
            int joined = 0;
            for (int e = 0; e < 4; ++e) {
                fa.turn = e < 2 ? 4 : 0;   // 4 x 22.5 = a quarter turn
                engine::build::piece_point(fpos, frot, spot[e], fa.ground);
                const engine::build::Ghost fg = g_placement.solve(fa);
                for (int k = 0; k < 3; ++k) where[e][k] = fg.pos[k];
                if (fg.snapped && fg.target == fid) ++joined;
                std::fprintf(f, "   aiming at its %s rim: wall at (%.2f, %.2f, %.2f) %s\n",
                             e == 0 ? "-x" : e == 1 ? "+x" : e == 2 ? "-z" : "+z",
                             fg.pos[0], fg.pos[1], fg.pos[2],
                             fg.snapped ? "joined" : "FREE");
            }
            float nearest = 1e30f;
            for (int e = 0; e < 4; ++e)
                for (int o = 0; o < e; ++o) {
                    float dd = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        dd += (where[e][k] - where[o][k]) * (where[e][k] - where[o][k]);
                    nearest = (std::min)(nearest, std::sqrt(dd));
                }
            // AND THEY LAND ON THE MODULE: each one a whole number of
            // metres from the floor's own origin in x and z, because
            // both lattices are whole metres and a snap only slides
            // one onto the other.
            bool on_module = true;
            for (int e = 0; e < 4; ++e)
                for (int k = 0; k < 3; k += 2) {
                    const float o = where[e][k] - fpos[k];
                    if (std::fabs(o - std::floor(o + 0.5f)) > 0.002f) on_module = false;
                }
            std::snprintf(buf, sizeof buf,
                          "four aims, four different places (%d joined, nearest two walls "
                          "%.2f m apart, all on the module: %s)", joined, nearest,
                          on_module ? "yes" : "NO");
            check(joined == 4 && nearest > 0.5f && on_module, buf);
            // ... and the MIDDLE is a fifth place: the floor's own
            // centre point, which is what puts an interior wall
            // across the room.
            {
                fa.turn = 0;
                const float mid[3] = {0.0f, fd.thickness, 0.0f};
                engine::build::piece_point(fpos, frot, mid, fa.ground);
                const engine::build::Ghost mg = g_placement.solve(fa);
                float dd = 0.0f;
                for (int k = 0; k < 3; k += 2)
                    dd += (mg.pos[k] - fpos[k]) * (mg.pos[k] - fpos[k]);
                bool fresh = true;
                for (int e = 0; e < 4; ++e) {
                    float ee = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        ee += (mg.pos[k] - where[e][k]) * (mg.pos[k] - where[e][k]);
                    if (ee < 0.01f) fresh = false;
                }
                std::snprintf(buf, sizeof buf,
                              "aiming at its middle: a wall across the room %.2f m from its "
                              "centre, and not one of the four (%s)", std::sqrt(dd),
                              fresh ? "yes" : "NO");
                check(mg.snapped && fresh && std::sqrt(dd) < 0.3f, buf);
            }
            g_structures.remove(fid);
        }
    }

    // --- 11. a half-size piece lands on a QUADRANT, never astride ----------
    // The second thing a player found: a 1 m panel on a 2 m wall had
    // THREE slots -- flush, centred, flush -- and the middle one
    // straddles both halves of the wall, lines up with nothing, and
    // is the easiest of the three to point at. The lattice runs from
    // flush at the low end in whole modules of the GHOST now, so a
    // half-size piece has exactly the two slots that tile.
    std::fprintf(f, "\n11. a 1 m piece on a 2 m one: the slots it has\n");
    {
        const int t_panel = g_pieces.find("wood_panel_1x1");
        const int t_fl1 = g_pieces.find("wood_floor_1x1");
        // (target id, piece in hand, the socket's tangent in the
        // target's model frame, how far the sweep runs along it)
        struct Case { const char* what; int target; int hand; float dir[3]; float at[3]; };
        const engine::build::PieceDef& w2 = g_pieces[t_wall];
        const engine::build::PieceDef& f2 = g_pieces[t_floor];
        const float bx = site[0] + 6.0f, bz = site[2] + 7.0f;
        const float by = gnd(bx, bz);
        const float wpos[3] = {bx, by, bz};
        const float fpos2[3] = {bx + 5.0f, gnd(bx + 5.0f, bz), bz};
        const float ident[4] = {0, 0, 0, 1};
        const uint32_t wid = g_structures.place(t_wall, wpos, ident, g_clock.seconds());
        const uint32_t f2id = g_structures.place(t_floor, fpos2, ident, g_clock.seconds());
        check(wid != 0 && f2id != 0, "a 2x2 wall and a 2x2 floor to halve");
        const Case cases[2] = {
            // A panel along the 2 m wall's TOP edge: its foot on the
            // wall's head, sliding across the wall's own width.
            {"a 1x1 panel along a 2x2 wall's top", int(wid), t_panel,
             {1.0f, 0.0f, 0.0f}, {0.0f, w2.h, 0.0f}},
            // A 1x1 floor along a 2x2 floor's +x rim, sliding in z.
            {"a 1x1 floor along a 2x2 floor's rim", int(f2id), t_fl1,
             {0.0f, 0.0f, 1.0f}, {0.5f * f2.w, 0.0f, 0.0f}},
        };
        for (int c = 0; c < 2 && wid && f2id; ++c) {
            const Case& cs = cases[c];
            const engine::build::Placed* tq = g_structures.find(uint32_t(cs.target));
            engine::build::Aim qa;
            qa.type = cs.hand;
            qa.station = "workbench";
            qa.mode = engine::build::SnapMode::Snap;
            qa.has_ground = true;
            for (int k = 0; k < 3; ++k) qa.hand[k] = tq->pos[k];
            qa.hand[1] += 1.2f;
            for (int k = 0; k < 3; ++k) qa.eye[k] = qa.hand[k];
            qa.eye[1] += 10.0f;
            qa.dir[0] = 0.0f; qa.dir[1] = 1.0f; qa.dir[2] = 0.0f;   // at the sky: no ray hit
            // Sweep the aim from one end of that edge to the other.
            std::vector<float> slots;
            float astride = 0.0f;
            for (int k = 0; k <= 12; ++k) {
                const float u = -0.95f + 1.90f * float(k) / 12.0f;
                float local[3];
                for (int m2 = 0; m2 < 3; ++m2) local[m2] = cs.at[m2] + cs.dir[m2] * u;
                engine::build::piece_point(tq->pos, tq->rot, local, qa.ground);
                const engine::build::Ghost gg = g_placement.solve(qa);
                if (!gg.snapped) continue;
                float along = 0.0f;
                for (int m2 = 0; m2 < 3; ++m2)
                    along += (gg.pos[m2] - tq->pos[m2]) * cs.dir[m2];
                astride = (std::max)(astride, 1.0f - (std::min)(1.0f, std::fabs(along) / 0.25f));
                bool seen = false;
                for (float s2 : slots) if (std::fabs(s2 - along) < 0.01f) seen = true;
                if (!seen) slots.push_back(along);
            }
            std::sort(slots.begin(), slots.end());
            std::fprintf(f, "   %s: %zu slot(s) at", cs.what, slots.size());
            for (float s2 : slots) std::fprintf(f, " %+.3f", s2);
            std::fprintf(f, " m\n");
            // TWO slots, a whole module apart, and NEITHER astride the
            // middle. Before this the sweep gave three and the middle
            // one sat at 0.
            const bool pair = slots.size() == 2 &&
                              std::fabs(std::fabs(slots[0]) - 0.5f) < 0.01f &&
                              std::fabs(std::fabs(slots[1]) - 0.5f) < 0.01f &&
                              std::fabs((slots[1] - slots[0]) - 1.0f) < 0.01f;
            std::snprintf(buf, sizeof buf,
                          "%s: two quadrants, a module apart, none astride the middle",
                          cs.what);
            check(pair && astride < 0.01f, buf);
        }
        if (wid) g_structures.remove(wid);
        if (f2id) g_structures.remove(f2id);
    }

    // --- 12. a POST stands and a BEAM lies ---------------------------------
    // "What is the difference between post and beam -- they seem
    // almost the same, and they both seemed vertical." They WERE both
    // vertical, for two reasons at once. A beam's ends are the only
    // sockets it had, they face ALONG it, and `End` mated with a
    // deck and with a post's head -- and the pose rule puts a ghost's
    // socket normal onto the target's, so a beam's own LENGTH was
    // turned onto a face pointing straight up. It has a Foot and a
    // Deck of its own now, and `End` mates with `End` and a Side.
    std::fprintf(f, "\n12. a post stands, a beam lies\n");
    {
        const int t_post = g_pieces.find("wood_post_2");
        const int t_beam = g_pieces.find("wood_beam_2");
        check(t_post >= 0 && t_beam >= 0, "a post and a beam are in the table");
        if (t_post >= 0 && t_beam >= 0) {
            const engine::build::PieceDef& pd = g_pieces[t_post];
            // The shapes themselves, before anything is placed: one is
            // tall, the other long, and the data no longer lies about
            // which (both used to ignore one of their three numbers).
            const engine::build::PieceDef& bd = g_pieces[t_beam];
            std::snprintf(buf, sizeof buf,
                          "the post is %.2f x %.2f x %.2f m and the beam %.2f x %.2f x %.2f",
                          pd.hi[0] - pd.lo[0], pd.hi[1] - pd.lo[1], pd.hi[2] - pd.lo[2],
                          bd.hi[0] - bd.lo[0], bd.hi[1] - bd.lo[1], bd.hi[2] - bd.lo[2]);
            check(pd.hi[1] - pd.lo[1] > 1.5f && pd.hi[0] - pd.lo[0] < 0.5f &&
                      bd.hi[0] - bd.lo[0] > 1.5f && bd.hi[1] - bd.lo[1] < 0.5f, buf);

            const float px = site[0] + 6.0f, pz = site[2] + 12.0f;
            const float py = gnd(px, pz);
            const float ppos[3] = {px, py, pz};
            const float ident[4] = {0, 0, 0, 1};
            const uint32_t pid = g_structures.place(t_post, ppos, ident, g_clock.seconds());
            check(pid != 0, "a post standing on the ground");
            // A beam in hand, aimed at the post's HEAD and then at its
            // SIDE. Its own long axis is model x, so turning that by
            // the ghost's pose says which way the beam lies.
            const char* where[2] = {"on the post's head", "into the post's side"};
            const float aim_at[2][3] = {{0.0f, 2.0f, 0.0f}, {0.1f, 1.0f, 0.0f}};
            for (int c = 0; c < 2 && pid; ++c) {
                engine::build::Aim ba;
                ba.type = t_beam;
                ba.station = "workbench";
                ba.mode = engine::build::SnapMode::Snap;
                ba.has_ground = true;
                for (int k = 0; k < 3; ++k) ba.hand[k] = ppos[k];
                ba.hand[1] += 1.4f;
                for (int k = 0; k < 3; ++k) ba.eye[k] = ba.hand[k];
                ba.eye[1] += 10.0f;
                ba.dir[0] = 0.0f; ba.dir[1] = 1.0f; ba.dir[2] = 0.0f;
                engine::build::piece_point(ppos, ident, aim_at[c], ba.ground);
                const engine::build::Ghost bg = g_placement.solve(ba);
                const float along_x[3] = {1.0f, 0.0f, 0.0f};
                float axis[3];
                engine::build::piece_dir(bg.rot, along_x, axis);
                const float tiltdeg = std::asin((std::min)(1.0f, std::fabs(axis[1]))) * 57.29578f;
                std::snprintf(buf, sizeof buf,
                              "a beam %s lies flat: its length is %.1f deg off level%s",
                              where[c], tiltdeg, bg.snapped ? "" : " (NOT SNAPPED)");
                check(bg.snapped && tiltdeg < 5.0f, buf);
            }
            // And the post itself STANDS when it is put on a floor.
            {
                const float fx = px + 4.0f, fz = pz;
                const float fy = gnd(fx, fz);
                const float fp[3] = {fx, fy, fz};
                const uint32_t fid2 =
                    g_structures.place(t_floor, fp, ident, g_clock.seconds());
                engine::build::Aim pa;
                pa.type = t_post;
                pa.station = "workbench";
                pa.mode = engine::build::SnapMode::Snap;
                pa.has_ground = true;
                for (int k = 0; k < 3; ++k) pa.hand[k] = fp[k];
                pa.hand[1] += 1.4f;
                for (int k = 0; k < 3; ++k) pa.eye[k] = pa.hand[k];
                pa.eye[1] += 10.0f;
                pa.dir[0] = 0.0f; pa.dir[1] = 1.0f; pa.dir[2] = 0.0f;
                const float mid[3] = {0.0f, g_pieces[t_floor].thickness, 0.0f};
                engine::build::piece_point(fp, ident, mid, pa.ground);
                const engine::build::Ghost pg = g_placement.solve(pa);
                const float up_local[3] = {0.0f, 1.0f, 0.0f};
                float axis[3];
                engine::build::piece_dir(pg.rot, up_local, axis);
                const float offdeg =
                    std::acos((std::min)(1.0f, (std::max)(-1.0f, axis[1]))) * 57.29578f;
                std::snprintf(buf, sizeof buf,
                              "a post on a floor's deck stands up: %.1f deg off vertical%s",
                              offdeg, pg.snapped ? "" : " (NOT SNAPPED)");
                check(pg.snapped && offdeg < 5.0f, buf);
                if (fid2) g_structures.remove(fid2);
            }
            if (pid) g_structures.remove(pid);
        }
    }

    // --- 13. the ghost is SOLID, not a screen door -------------------------
    // What the player reported: "a stand-in that fades in over time
    // -- the delay is annoying for waiting to see if you got the
    // placement correct". Nothing faded; the ghost was a flat colour
    // behind a 4x4 ordered dither fixed in SCREEN space, so as the
    // aim moved each pixel flipped between the ghost and the ground
    // behind it and only TAA's accumulation made it look like a
    // surface -- which takes frames, and never arrives while you are
    // still moving.
    //
    // The property that fixes it is COVERAGE, and it is measurable
    // in one still: with TAA OFF, is the ghost's own area painted
    // whole? A 45% screen door leaves no 2x2 block of its silhouette
    // fully its own -- the kernel keeps exactly two of any four --
    // so the share of FULL 2x2 blocks separates the two completely,
    // 0 against nearly all, with no threshold to tune.
    std::fprintf(f, "\n13. the ghost is solid, not a screen door\n");
    {
        const engine::build::Placed* tw = nullptr;
        for (const engine::build::Placed& p : g_structures.pieces())
            if (int(p.type) == t_wall) { tw = &p; break; }
        RECT cr0;
        GetClientRect(hwnd, &cr0);
        const float cw = float(cr0.right - cr0.left), ch = float(cr0.bottom - cr0.top);
        if (tw) {
            const float wh2 = g_pieces[t_wall].h;
            // THE SUBJECT IS THE GHOST AND NOTHING ELSE. It stands on
            // open ground a few metres clear of the hut, so nothing
            // joins it, no snap dots are drawn and nothing else
            // differs between the two captures: every changed pixel
            // is the ghost's own area, which is what the share is a
            // share of. (It used to be solved against the hut's wall,
            // where the answer moved the day the join rule did -- a
            // test of the ghost's PAINT should not be a test of where
            // the solver puts it.)
            const float out_local[3] = {0.0f, 0.0f, -2.6f};
            float stand[3];
            engine::build::piece_point(tw->pos, tw->rot, out_local, stand);
            stand[1] = gnd(stand[0], stand[2]);
            const float back_local[3] = {0.0f, 0.0f, -6.0f};
            float from[3];
            engine::build::piece_point(tw->pos, tw->rot, back_local, from);
            from[1] = gnd(from[0], from[2]) + 1.6f;
            const float look2[3] = {stand[0] - from[0],
                                    stand[1] + wh2 * 0.5f - from[1],
                                    stand[2] - from[2]};
            const float ll2 = std::sqrt(look2[0] * look2[0] + look2[1] * look2[1] +
                                        look2[2] * look2[2]);
            engine::build::Aim ga;
            ga.type = t_wall;
            ga.station = "workbench";
            ga.mode = engine::build::SnapMode::Snap;
            ga.has_ground = true;
            for (int k = 0; k < 3; ++k) {
                ga.ground[k] = stand[k];
                ga.hand[k] = from[k];
                ga.eye[k] = from[k];
                ga.dir[k] = look2[k] / ll2;
            }
            const engine::build::Ghost gg = g_placement.solve(ga);
            // Trees, grass and TAA off: the two captures must differ
            // ONLY by the ghost, and TAA is the very thing this is
            // measuring the absence of.
            const bool had_taa = g_renderer.taa();
            const bool had_tr = g_renderer.trees_on();
            const bool had_fo = g_renderer.foliage_on();
            g_renderer.set_taa(false);
            g_renderer.set_trees(false);
            g_renderer.set_foliage(false);
            engine::Camera gc = g_camera;
            gc.x = ga.eye[0]; gc.y = ga.eye[1]; gc.z = ga.eye[2];
            gc.yaw = std::atan2(ga.dir[0], ga.dir[2]);
            gc.pitch = std::asin((std::min)(1.0f, (std::max)(-1.0f, ga.dir[1])));
            engine::ViewConstants gv = {};
            fill_view(gc, cw, ch, 0.0f, gv);
            std::string ge;
            g_renderer.set_ghost(&gg);
            bool shot = g_renderer.capture(gv, "build/build_ghost_on.bmp", ge);
            g_renderer.set_ghost(nullptr);
            shot = g_renderer.capture(gv, "build/build_ghost_off.bmp", ge) && shot;
            g_renderer.set_taa(had_taa);
            g_renderer.set_trees(had_tr);
            g_renderer.set_foliage(had_fo);

            auto slurp = [](const char* p, std::vector<unsigned char>& out) {
                FILE* b = std::fopen(p, "rb");
                if (!b) return false;
                std::fseek(b, 0, SEEK_END);
                const long n = std::ftell(b);
                std::fseek(b, 54, SEEK_SET);
                if (n <= 54) { std::fclose(b); return false; }
                out.resize(size_t(n - 54));
                const size_t got = std::fread(out.data(), 1, out.size(), b);
                std::fclose(b);
                return got == out.size();
            };
            std::vector<unsigned char> ON, OFF;
            const int W = int(cw), H = int(ch);
            const bool read = shot && slurp("build/build_ghost_on.bmp", ON) &&
                              slurp("build/build_ghost_off.bmp", OFF) &&
                              ON.size() == OFF.size() &&
                              size_t(W) * size_t(H) * 3 == ON.size();
            int changed = 0, full = 0, part = 0;
            if (read) {
                std::vector<unsigned char> mask(size_t(W) * size_t(H), 0);
                for (int i = 0; i < W * H; ++i) {
                    const size_t o = size_t(i) * 3;
                    int d = 0;
                    for (int k = 0; k < 3; ++k)
                        d = (std::max)(d, std::abs(int(ON[o + k]) - int(OFF[o + k])));
                    if (d > 16) { mask[size_t(i)] = 1; ++changed; }
                }
                for (int y = 0; y + 1 < H; y += 2)
                    for (int x = 0; x + 1 < W; x += 2) {
                        const int n = mask[size_t(y) * W + x] + mask[size_t(y) * W + x + 1] +
                                      mask[size_t(y + 1) * W + x] + mask[size_t(y + 1) * W + x + 1];
                        if (n == 4) ++full;
                        else if (n > 0) ++part;
                    }
            }
            const float share = (full + part) > 0 ? float(full) / float(full + part) : 0.0f;
            std::snprintf(buf, sizeof buf,
                          "with TAA off the ghost paints its whole area: %d pixels, %d of %d "
                          "2x2 blocks full (%.0f%%, a 45%% screen door gives 0)",
                          changed, full, full + part, share * 100.0f);
            // The bound on `changed` only says a ghost was drawn at
            // all, so that `share` is not a ratio of nothing. The
            // share itself is read against a screen door's ZERO and
            // not against 100: the silhouette's own rim is half a
            // block wide all the way round, and the ghost is
            // BLENDED, so where its wood happens to match the ground
            // behind it a pixel does not count as changed.
            check(read && changed > 15000 && share > 0.6f, buf);
        } else {
            check(false, "a wall to aim at");
        }
    }

    // --- 14. a doorway, and standing under a roof --------------------------
    // Both halves of what a player hit: "cannot enter a room with a
    // roof built -- maybe the roof has cube collision over the
    // extents of the entire object and not simply the shape of the
    // geometry -- but also when building a floor with two poles and
    // then two beams across, the player cannot enter the hole made."
    // Two causes, and the guess about the roof was right.
    std::fprintf(f, "\n14. a doorway, and standing under a roof\n");
    {
        std::snprintf(buf, sizeof buf,
                      "the player is %.2f m head to heel, which is the navmesh's own agent "
                      "(%.2f m)", g_physics.character_height(), engine::nav::Agent().height);
        check(std::fabs(g_physics.character_height() - engine::nav::Agent().height) < 0.01f, buf);

        const int t_post3 = g_pieces.find("wood_post_2");
        const int t_beam3 = g_pieces.find("wood_beam_2");
        const int t_roof3 = g_pieces.find("wood_roof_2x2");
        const float ident[4] = {0, 0, 0, 1};

        // A FLOOR, TWO POSTS AND A BEAM ACROSS THEM -- the frame the
        // report describes. The gap is 1.8 m wide and, standing on
        // the floor, 2.0 m under the beam; a 1.80 m player walks
        // through it and the 2.30 m one could not.
        if (t_post3 >= 0 && t_beam3 >= 0) {
            const float dx = site[0] + 14.0f, dz = site[2] + 4.0f;
            const float dy = gnd(dx, dz);
            const float fp[3] = {dx, dy, dz};
            const float ft = g_pieces[t_floor].thickness;
            const uint32_t fid = g_structures.place(t_floor, fp, ident, g_clock.seconds());
            const float pl[3] = {dx - 1.0f, dy + ft, dz};
            const float pr[3] = {dx + 1.0f, dy + ft, dz};
            const uint32_t p1 = g_structures.place(t_post3, pl, ident, g_clock.seconds());
            const uint32_t p2 = g_structures.place(t_post3, pr, ident, g_clock.seconds());
            const float bp[3] = {dx, dy + ft + g_pieces[t_post3].h, dz};
            const uint32_t bm = g_structures.place(t_beam3, bp, ident, g_clock.seconds());
            check(fid && p1 && p2 && bm, "a floor, two posts 2 m apart and a beam across them");
            // Walk at it from -z, straight through the gap. update()
            // takes a WORLD velocity, not forward and strafe.
            g_physics.place_character(dx, dy + 1.0f, dz - 3.2f);
            for (int i = 0; i < 30; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                g_structures.update(g_feet);
                frame(0.0f);
            }
            const float from = g_feet[2];
            for (int i = 0; i < 180; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, 4.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                g_structures.update(g_feet);
                frame(0.0f);
            }
            std::snprintf(buf, sizeof buf,
                          "three seconds at the doorway took them from z %.2f to %.2f "
                          "(the beam is at %.2f): %s", from, g_feet[2], dz,
                          g_feet[2] > dz + 0.6f ? "THROUGH" : "stopped");
            check(g_feet[2] > dz + 0.6f, buf);
            if (bm) g_structures.remove(bm);
            if (p1) g_structures.remove(p1);
            if (p2) g_structures.remove(p2);
            if (fid) g_structures.remove(fid);
        }

        // UNDER A ROOF. Its box is the whole 2 x 2 x 2 m of air it
        // leans over; its MESH is a plate 17 cm thick. Set so the
        // high end clears a standing player easily and the box does
        // not: with the box as the hull they are stopped a capsule's
        // radius short of the eave, with the mesh they walk in.
        if (t_roof3 >= 0) {
            const float rx = site[0] + 14.0f, rz = site[2] + 10.0f;
            const float ry = gnd(rx, rz) + 1.4f;
            const float rp[3] = {rx, ry, rz};
            const uint32_t rid = g_structures.place(t_roof3, rp, ident, g_clock.seconds());
            check(rid != 0, "a roof, its eave 1.4 m up and its ridge 3.4 m");
            g_physics.place_character(rx, gnd(rx, rz + 3.5f) + 1.0f, rz + 3.5f);
            for (int i = 0; i < 30; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                g_structures.update(g_feet);
                frame(0.0f);
            }
            for (int i = 0; i < 180; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, -4.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                g_structures.update(g_feet);
                frame(0.0f);
            }
            std::snprintf(buf, sizeof buf,
                          "three seconds under the roof left them at z %.2f (its high edge is "
                          "%.2f, its eave %.2f): %s", g_feet[2], rz + 1.0f, rz - 1.0f,
                          g_feet[2] < rz + 0.4f ? "UNDER IT" : "stopped outside");
            check(g_feet[2] < rz + 0.4f, buf);
            if (rid) g_structures.remove(rid);
        }

        // Walk the character from where it stands along +z at `vz` for
        // `frames`, or until `stop` says so.
        auto walk_z = [&](float vz, int frames, const std::function<bool()>& stop) {
            for (int i = 0; i < frames; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, vz, false, 0.0f);
                g_physics.character_position(g_feet);
                g_structures.update(g_feet);
                frame(0.0f);
                if (stop && stop()) break;
            }
        };

        // 14c UNDER AN EAVE, which is the case a player reported: a deck,
        // two walls stood on it as the lattice puts them (on the deck's
        // mid-plane), and a 45 degree roof on their heads with its EAVE
        // across the opening between them. A roof's lattice is on its
        // plate's top, so the plate's underside hangs 0.17 m below the
        // wall tops: 1.77 m over the deck, which a 1.80 m body plus
        // Jolt's padding could not pass.
        const int t_wall3 = g_pieces.find("wood_wall_2x2");
        if (t_wall3 >= 0 && t_roof3 >= 0) {
            const float ex = site[0] + 20.0f, ez = site[2] + 4.0f;
            const float ey = gnd(ex, ez) + 0.3f;
            const float ft = g_pieces[t_floor].thickness;
            const float yaw90[4] = {0.0f, std::sin(0.25f * 3.14159265f), 0.0f,
                                    std::cos(0.25f * 3.14159265f)};
            const float fp[3] = {ex, ey, ez};
            const float mid = ey + 0.5f * ft;
            const float wl[3] = {ex - 1.0f, mid, ez}, wr[3] = {ex + 1.0f, mid, ez};
            const float rp[3] = {ex, mid + g_pieces[t_wall3].h, ez};
            const uint32_t ids[4] = {
                g_structures.place(t_floor, fp, ident, g_clock.seconds()),
                g_structures.place(t_wall3, wl, yaw90, g_clock.seconds()),
                g_structures.place(t_wall3, wr, yaw90, g_clock.seconds()),
                g_structures.place(t_roof3, rp, ident, g_clock.seconds())};
            const float drop = g_pieces[t_roof3].thickness * std::sqrt(2.0f);
            const float head = (mid + g_pieces[t_wall3].h - drop) - (ey + ft);
            g_physics.place_character(ex, ey + ft + 0.05f, ez - 2.4f);
            walk_z(0.0f, 30, nullptr);
            walk_z(3.0f, 150, [&] { return g_feet[2] > ez + 0.6f; });
            std::snprintf(buf, sizeof buf,
                          "14c a doorway under a 45 degree eave on 2 m walls has %.2f m over "
                          "the deck against a %.2f m body: walking at it left them at z %.2f "
                          "(the eave is at %.2f): %s", double(head),
                          double(g_physics.character_height()), double(g_feet[2]),
                          double(ez - 1.0f), g_feet[2] > ez + 0.6f ? "UNDER IT" : "stopped");
            check(ids[0] && ids[1] && ids[2] && ids[3] && g_feet[2] > ez + 0.6f, buf);
            for (uint32_t id : ids) if (id) g_structures.remove(id);
        }

        // 14d CROUCHED, THE BODY IS SHORTER, and standing up is physics's
        // to grant. A beam 1.35 m over the deck: standing, it stops them;
        // crouched (1.20 m) they pass under, cannot stand up beneath it,
        // and can once they are clear.
        if (t_beam3 >= 0) {
            const float cx = site[0] + 26.0f, cz = site[2] + 4.0f;
            const float cy = gnd(cx, cz) + 0.3f;
            const float ft = g_pieces[t_floor].thickness;
            const float fp[3] = {cx, cy, cz}, fp2[3] = {cx, cy, cz + 2.0f}, fp0[3] = {cx, cy, cz - 2.0f};
            const float bp[3] = {cx, cy + ft + 1.35f, cz};
            const uint32_t ids[4] = {
                g_structures.place(t_floor, fp0, ident, g_clock.seconds()),
                g_structures.place(t_floor, fp, ident, g_clock.seconds()),
                g_structures.place(t_floor, fp2, ident, g_clock.seconds()),
                g_structures.place(t_beam3, bp, ident, g_clock.seconds())};
            g_physics.set_character_crouched(false);
            g_physics.place_character(cx, cy + ft + 0.05f, cz - 2.5f);
            walk_z(0.0f, 30, nullptr);
            walk_z(3.0f, 120, nullptr);
            const float stood = g_feet[2];
            // Back off, crouch, and go under.
            walk_z(-3.0f, 30, nullptr);
            const bool down = g_physics.set_character_crouched(true);
            walk_z(1.4f, 300, [&] { return g_feet[2] > cz; });
            const float under = g_feet[2];
            walk_z(0.0f, 10, nullptr);
            const bool stayed = g_physics.set_character_crouched(false);   // true: refused
            walk_z(1.4f, 300, [&] { return g_feet[2] > cz + 1.3f; });
            const bool up = !g_physics.set_character_crouched(false);
            std::snprintf(buf, sizeof buf,
                          "14d a beam 1.35 m over the deck stops a standing body at z %.2f "
                          "(the beam at %.2f); crouched (%s, %.2f m) they reach %.2f under it, "
                          "standing there is %s, and %s once clear at %.2f",
                          double(stood), double(cz), down ? "granted" : "REFUSED",
                          double(engine::PhysicsWorld::kCrouchHeight), double(under),
                          stayed ? "refused" : "GRANTED", up ? "they stand" : "they CANNOT stand",
                          double(g_feet[2]));
            check(ids[3] && stood < cz - 0.3f && down && under > cz - 0.01f && stayed && up, buf);
            g_physics.set_character_crouched(false);
            for (uint32_t id : ids) if (id) g_structures.remove(id);
        }
        g_placement.forget_facing();
    }

    // --- 15. four 1 m roofs ARE one 2 m roof -------------------------------
    // "Need 1 m 45 degree roofs to be snappable in their centre such
    // that they look identical to the 2 m version when snapped
    // together... we need all our pieces where possible to be
    // snappable such that all buildings share a common METRE level."
    // A 2 x 2 roof is two metres across AND two metres up the slope,
    // so it takes FOUR of the 1 m pieces, two side by side and two
    // stacked -- and stacking had no mate at all (`Eave` joined a
    // wall's head and a floor's rim, never a ridge), so the second
    // row went wherever the solver could satisfy something.
    std::fprintf(f, "\n15. four 1 m roofs are one 2 m roof\n");
    {
        const int t_r1 = g_pieces.find("wood_roof_1x1");
        const int t_r2 = g_pieces.find("wood_roof_2x2");
        const int t_r27 = g_pieces.find("wood_roof_2x2x1");
        check(t_r1 >= 0 && t_r2 >= 0 && t_r27 >= 0, "the three roofs are in the table");
        const float ident[4] = {0, 0, 0, 1};
        // The plate's four corners in the WORLD, for any roof: the
        // piece's own low and high edges, which is what "identical"
        // has to mean.
        auto plate_of = [&](int type, const float pos[3], const float rot[4], float out[4][3]) {
            const engine::build::PieceDef& pd = g_pieces[type];
            const float rise = pd.rise > 0.0f ? pd.rise : pd.h;
            const float c[4][3] = {{-0.5f * pd.w, 0.0f, -0.5f * pd.h},
                                   {0.5f * pd.w, 0.0f, -0.5f * pd.h},
                                   {0.5f * pd.w, rise, 0.5f * pd.h},
                                   {-0.5f * pd.w, rise, 0.5f * pd.h}};
            for (int i = 0; i < 4; ++i) engine::build::piece_point(pos, rot, c[i], out[i]);
        };

        if (t_r1 >= 0 && t_r2 >= 0) {
            const float bx = site[0] - 16.0f, bz = site[2] - 10.0f;
            const float by = gnd(bx, bz) + 3.0f;
            // ONE 2 x 2, as the thing to match -- WORKED OUT, NOT
            // PLACED. A roof standing in the same space is the
            // nearest box to every aim point the four are built
            // from, so the solver targets IT and the test measures
            // nothing: the first version put the second row two
            // metres up instead of one, because it was snapping to
            // the thing it was supposed to be compared against.
            const float big[3] = {bx, by, bz};
            float want[4][3];
            plate_of(t_r2, big, ident, want);
            // FOUR 1 x 1s, every one of them PLACED BY THE SOLVER
            // from the one before it -- the first free at the 2 x 2's
            // low left corner, then along its eave, then up the slope
            // from each of those. Placing them by arithmetic would
            // prove the arithmetic and not the snapping.
            const float first[3] = {want[0][0] + 0.5f, want[0][1], want[0][2] + 0.5f};
            uint32_t made[4] = {0, 0, 0, 0};
            made[0] = g_structures.place(t_r1, first, ident, g_clock.seconds());
            engine::build::Aim ra;
            ra.type = t_r1;
            ra.station = "workbench";
            ra.mode = engine::build::SnapMode::Snap;
            ra.has_ground = true;
            ra.dir[0] = 0.0f; ra.dir[1] = 1.0f; ra.dir[2] = 0.0f;   // at the sky: no ray hit
            // AIM WHERE THE PIECE GOES, not at a socket on the
            // target. That is the whole difference the new snap
            // makes to how a thing is built: there is no edge to
            // nominate and no join to pick, so the player puts the
            // ghost roughly where they want the next plate and it
            // is pulled onto the lattice. Each aim below is one
            // module off the target in the target's own frame, and
            // then deliberately a sloppy 10-15 cm out, so the snap
            // has real work to do rather than being handed the
            // answer.
            //
            // (from, one module along in the target's frame)
            const int from_of[3] = {0, 0, 1};
            const float step_of[3][3] = {{1.0f, 0.0f, 0.0f},    // across, along the eave
                                         {0.0f, 1.0f, 1.0f},    // up the slope
                                         {0.0f, 1.0f, 1.0f}};
            const float slop[3][3] = {{0.15f, 0.10f, -0.20f},
                                      {0.10f, 0.10f, -0.15f},
                                      {-0.12f, 0.10f, -0.15f}};
            const char* what[3] = {"beside the first, along its eave",
                                   "up the slope from the first",
                                   "up the slope from the second"};
            for (int c = 0; c < 3 && made[c < 2 ? 0 : 1]; ++c) {
                const engine::build::Placed* tq = g_structures.find(made[from_of[c]]);
                if (!tq) break;
                const engine::build::PieceDef& td = g_pieces[t_r1];
                const float rise = td.rise > 0.0f ? td.rise : td.h;
                const float spot[3] = {step_of[c][0] * td.w + slop[c][0],
                                       step_of[c][1] * rise + slop[c][1],
                                       step_of[c][2] * td.h + slop[c][2]};
                engine::build::piece_point(tq->pos, tq->rot, spot, ra.ground);
                for (int k = 0; k < 3; ++k) ra.hand[k] = ra.ground[k];
                ra.hand[1] += 0.5f;
                for (int k = 0; k < 3; ++k) ra.eye[k] = ra.hand[k];
                ra.eye[1] += 10.0f;
                const engine::build::Ghost rg = g_placement.solve(ra);
                std::fprintf(f, "   roof %d %-34s %s at (%.3f, %.3f, %.3f)\n", c + 1, what[c],
                             rg.snapped ? "snapped" : "FREE", rg.pos[0], rg.pos[1], rg.pos[2]);
                if (!rg.snapped) continue;
                made[c + 1] = g_structures.place(t_r1, rg.pos, rg.rot, g_clock.seconds());
            }
            int up = 0;
            for (int c = 0; c < 4; ++c) if (made[c]) ++up;
            // The four plates' own corners, against the 2 x 2's.
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (int c = 0; c < 4; ++c) {
                if (!made[c]) continue;
                const engine::build::Placed* q = g_structures.find(made[c]);
                float pl[4][3];
                plate_of(t_r1, q->pos, q->rot, pl);
                for (int i = 0; i < 4; ++i)
                    for (int k = 0; k < 3; ++k) {
                        lo[k] = (std::min)(lo[k], pl[i][k]);
                        hi[k] = (std::max)(hi[k], pl[i][k]);
                    }
            }
            float wlo[3] = {1e30f, 1e30f, 1e30f}, whi[3] = {-1e30f, -1e30f, -1e30f};
            for (int i = 0; i < 4; ++i)
                for (int k = 0; k < 3; ++k) {
                    wlo[k] = (std::min)(wlo[k], want[i][k]);
                    whi[k] = (std::max)(whi[k], want[i][k]);
                }
            float off = 0.0f;
            for (int k = 0; k < 3; ++k) {
                off = (std::max)(off, std::fabs(lo[k] - wlo[k]));
                off = (std::max)(off, std::fabs(hi[k] - whi[k]));
            }
            std::fprintf(f, "   the four cover (%.3f %.3f %.3f)..(%.3f %.3f %.3f);"
                            " the 2x2 covers (%.3f %.3f %.3f)..(%.3f %.3f %.3f)\n",
                         lo[0], lo[1], lo[2], hi[0], hi[1], hi[2],
                         wlo[0], wlo[1], wlo[2], whi[0], whi[1], whi[2]);
            std::snprintf(buf, sizeof buf,
                          "%d of 4 went up, and their plates cover the 2x2's to %.0f mm",
                          up, off * 1000.0f);
            check(up == 4 && off < 0.002f, buf);
            for (int c = 0; c < 4; ++c) if (made[c]) g_structures.remove(made[c]);
        }

        // A GABLE IS THE WHEEL, not a key of its own. Two slopes
        // meeting at one ridge is the join a pose solver will never
        // choose -- it is the one plate turned half round, and the
        // rule that keeps a run facing one way prefers the pose that
        // is NOT turned -- which is the whole reason R existed. With
        // snapping reduced to a translation there is no pose to
        // prefer: turn the piece half round with the wheel and put
        // it where the second slope goes. Both halves below land on
        // the same ridge to the millimetre, and the only difference
        // between them is eight notches and where the player points.
        if (t_r1 >= 0) {
            const float cx2 = site[0] - 34.0f, cz2 = site[2] - 10.0f;
            const float cy2 = gnd(cx2, cz2) + 3.0f;
            const float cp[3] = {cx2, cy2, cz2};
            const uint32_t c1 = g_structures.place(t_r1, cp, ident, g_clock.seconds());
            const engine::build::PieceDef& cd2 = g_pieces[t_r1];
            const float crise = cd2.rise > 0.0f ? cd2.rise : cd2.h;
            float base4[4][3];
            plate_of(t_r1, cp, ident, base4);
            g_placement.forget_facing();
            engine::build::Aim ca;
            ca.type = t_r1;
            ca.station = "workbench";
            ca.mode = engine::build::SnapMode::Snap;
            ca.has_ground = true;
            ca.dir[0] = 0.0f; ca.dir[1] = 1.0f; ca.dir[2] = 0.0f;
            // Carrying on: unturned, aimed at the ridge itself. The
            // gable: half round, aimed at the far side and lower,
            // which is where the second slope is going to lie.
            const float spot[2][3] = {{0.0f, crise, 0.5f * cd2.h},
                                      {0.0f, 0.3f, 0.5f * cd2.h + 0.6f * cd2.h}};
            const int turns[2] = {0, 8};
            float carry = 99.0f, gable = 99.0f;
            float moved[2] = {0.0f, 0.0f};
            for (int step2 = 0; step2 < 2 && c1; ++step2) {
                ca.turn = turns[step2];
                engine::build::piece_point(cp, ident, spot[step2], ca.ground);
                for (int k = 0; k < 3; ++k) { ca.hand[k] = ca.ground[k]; ca.eye[k] = ca.ground[k]; }
                ca.hand[1] += 0.5f;
                ca.eye[1] += 10.0f;
                const engine::build::Ghost cg = g_placement.solve(ca);
                float pl[4][3];
                plate_of(t_r1, cg.pos, cg.rot, pl);
                // CARRYING ON is the ghost's LOW edge on the
                // target's high one; a GABLE is its HIGH edge there,
                // with the plate leaning the other way.
                float lo = 0.0f, hi = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    lo = (std::max)(lo, std::fabs(pl[0][k] - base4[3][k]));
                    lo = (std::max)(lo, std::fabs(pl[1][k] - base4[2][k]));
                    hi = (std::max)(hi, std::fabs(pl[2][k] - base4[3][k]));
                    hi = (std::max)(hi, std::fabs(pl[3][k] - base4[2][k]));
                }
                moved[step2] = cg.joint_d;
                if (step2) gable = hi; else carry = lo;
                std::fprintf(f, "   at the ridge, %d notches: %s, %s, moving %.3f m\n",
                             turns[step2], step2 ? "the GABLE" : "the slope CARRIES ON",
                             cg.snapped ? "joined" : "FREE", cg.joint_d);
            }
            ca.turn = 0;
            std::snprintf(buf, sizeof buf,
                          "unturned the slope carries on (%.0f mm, from %.2f m away); half "
                          "round is a gable (%.0f mm, from %.2f m)", carry * 1000.0f, moved[0],
                          gable * 1000.0f, moved[1]);
            check(carry < 0.002f && gable < 0.002f, buf);
            if (c1) g_structures.remove(c1);
        }

        // A 1 m ROOF ALONG A 2 m ONE'S SIDE, which is where sliding
        // a smaller piece along a bigger one meets a SLOPING edge.
        // Two numbers were wrong and both only show when the sizes
        // differ (equal pieces have one slot and land on it either
        // way): the side's tangent ran horizontally, so a step along
        // it moved the ghost sideways at a constant height and took
        // it half a metre off the plate; and its span came from the
        // piece's BOX, whose extent along the slope is the plate's
        // length plus a share of the thickness -- 6 cm a step, and
        // it compounds.
        if (t_r1 >= 0 && t_r2 >= 0) {
            const float px = site[0] - 30.0f, pz = site[2] - 16.0f;
            const float py = gnd(px, pz) + 3.0f;
            const float pp[3] = {px, py, pz};
            const uint32_t pid = g_structures.place(t_r2, pp, ident, g_clock.seconds());
            float big4[4][3];
            plate_of(t_r2, pp, ident, big4);
            // Its +x edge, as a line: corner 1 (low) to corner 2 (high).
            float ed[3];
            for (int k = 0; k < 3; ++k) ed[k] = big4[2][k] - big4[1][k];
            const float el = std::sqrt(ed[0] * ed[0] + ed[1] * ed[1] + ed[2] * ed[2]);
            for (int k = 0; k < 3; ++k) ed[k] /= el;
            auto off_line = [&](const float q[3]) {
                float v[3];
                for (int k = 0; k < 3; ++k) v[k] = q[k] - big4[1][k];
                const float t3 = v[0] * ed[0] + v[1] * ed[1] + v[2] * ed[2];
                float d = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    const float e2 = v[k] - ed[k] * t3;
                    d += e2 * e2;
                }
                return std::sqrt(d);
            };
            engine::build::Aim pa2;
            pa2.type = t_r1;
            pa2.station = "workbench";
            pa2.mode = engine::build::SnapMode::Snap;
            pa2.has_ground = true;
            pa2.dir[0] = 0.0f; pa2.dir[1] = 1.0f; pa2.dir[2] = 0.0f;
            const engine::build::PieceDef& bd2 = g_pieces[t_r2];
            const float brise = bd2.rise > 0.0f ? bd2.rise : bd2.h;
            float worst = 0.0f, apart = 0.0f;
            float seen[2][3] = {};
            for (int c = 0; c < 2; ++c) {
                // Where a 1 m plate goes against the 2 m one's +x
                // side: half its own width outboard, and one module
                // up the slope for the second -- aimed a sloppy
                // 10 cm off each time.
                const engine::build::PieceDef& sd1 = g_pieces[t_r1];
                const float srise = sd1.rise > 0.0f ? sd1.rise : sd1.h;
                const float spot[3] = {0.5f * bd2.w + 0.5f * sd1.w + 0.10f,
                                       (c ? srise : 0.0f) + 0.08f,
                                       -0.5f * sd1.h + (c ? sd1.h : 0.0f) - 0.12f};
                engine::build::piece_point(pp, ident, spot, pa2.ground);
                for (int k = 0; k < 3; ++k) { pa2.hand[k] = pa2.ground[k]; pa2.eye[k] = pa2.ground[k]; }
                pa2.hand[1] += 0.5f;
                pa2.eye[1] += 10.0f;
                const engine::build::Ghost pg = g_placement.solve(pa2);
                float pl[4][3];
                plate_of(t_r1, pg.pos, pg.rot, pl);
                // Its -x edge is corners 0 (low) and 3 (high): both
                // must lie ON the 2 x 2's +x edge.
                worst = (std::max)(worst, (std::max)(off_line(pl[0]), off_line(pl[3])));
                for (int k = 0; k < 3; ++k) seen[c][k] = pg.pos[k];
                std::fprintf(f, "   a 1 m roof on the 2 m one's %s side: %s at (%.3f, %.3f, %.3f), "
                                "%.0f mm off its edge\n", c ? "upper" : "lower",
                             pg.snapped ? "snapped" : "FREE", pg.pos[0], pg.pos[1], pg.pos[2],
                             (std::max)(off_line(pl[0]), off_line(pl[3])) * 1000.0f);
            }
            for (int k = 0; k < 3; ++k) {
                const float dd = seen[1][k] - seen[0][k];
                apart += dd * dd;
            }
            apart = std::sqrt(apart);
            // One module of the GHOST along the slope: sqrt(2) for a
            // 1 x 1 at 45 degrees, not 1 m and not 1.06.
            std::snprintf(buf, sizeof buf,
                          "the two slots are on the plate to %.0f mm and %.3f m apart "
                          "(one 1 m roof up the slope is %.3f m)",
                          worst * 1000.0f, apart, std::sqrt(2.0f));
            check(worst < 0.002f && std::fabs(apart - std::sqrt(2.0f)) < 0.002f, buf);
            if (pid) g_structures.remove(pid);
        }

        // A ROOF ON A WALL, AND THE GABLE THAT MAKES. A roof rests
        // on things by its FOOT, under the eave -- `Eave` used to do
        // that job too and could not, because its normal faces along
        // the slope and bringing that nose to nose with a head, which
        // faces UP, tipped the whole roof onto its back. Nobody had
        // ever snapped a roof to a wall, so it had never been seen.
        //
        // And two slopes, each on ITS OWN WALL of a two-metre room,
        // meet at the ridge by construction -- which is how a gable
        // is built here, since the pair language cannot say "nose to
        // nose at the ridge" (gaps.md, and piece_table.h's note).
        const int t_p12 = g_pieces.find("wood_panel_1x2");
        // A ONE-METRE wall, so the roof is the same width as what it
        // stands on and centres: a 1 m roof on a 2 m wall picks one
        // of its two quadrants, correctly, and the first version of
        // this check read that metre as a failure.
        if (t_r1 >= 0 && t_p12 >= 0) {
            const float gx = site[0] - 26.0f, gz = site[2] - 10.0f;
            const float gy = gnd(gx, gz);
            const float half[4] = {0, 1, 0, 0};     // a half turn about y
            const float wa[3] = {gx, gy, gz - 1.0f};
            const float wb[3] = {gx, gy, gz + 1.0f};
            const uint32_t w1 = g_structures.place(t_p12, wa, ident, g_clock.seconds());
            const uint32_t w2 = g_structures.place(t_p12, wb, half, g_clock.seconds());
            const engine::build::PieceDef& wd2 = g_pieces[t_p12];
            engine::build::Aim ga;
            ga.type = t_r1;
            ga.station = "workbench";
            ga.mode = engine::build::SnapMode::Snap;
            ga.has_ground = true;
            ga.dir[0] = 0.0f; ga.dir[1] = 1.0f; ga.dir[2] = 0.0f;
            uint32_t rr[2] = {0, 0};
            float tipped = 0.0f;
            for (int c = 0; c < 2 && w1 && w2; ++c) {
                // THE SECOND SLOPE IS TURNED HALF ROUND, by the
                // wheel: the two walls face each other, so the two
                // roofs must too, and nothing but the player's own
                // turn can say so now.
                ga.turn = c ? 8 : 0;
                const engine::build::Placed* tq = g_structures.find(c ? w2 : w1);
                const float spot[3] = {0.0f, wd2.h, 0.0f};    // the middle of its head
                engine::build::piece_point(tq->pos, tq->rot, spot, ga.ground);
                for (int k = 0; k < 3; ++k) { ga.hand[k] = ga.ground[k]; ga.eye[k] = ga.ground[k]; }
                ga.hand[1] += 0.5f;
                ga.eye[1] += 10.0f;
                const engine::build::Ghost gg2 = g_placement.solve(ga);
                const float up_l[3] = {0.0f, 1.0f, 0.0f};
                float up_w[3];
                engine::build::piece_dir(gg2.rot, up_l, up_w);
                tipped = (std::max)(tipped, 1.0f - up_w[1]);
                std::fprintf(f, "   a roof on wall %d: %s, its own up is (%.2f, %.2f, %.2f)\n",
                             c, gg2.snapped ? "snapped" : "FREE", up_w[0], up_w[1], up_w[2]);
                if (gg2.snapped) rr[c] = g_structures.place(t_r1, gg2.pos, gg2.rot,
                                                            g_clock.seconds());
            }
            float ridge_gap = 99.0f;
            if (rr[0] && rr[1]) {
                float p0[4][3], p1[4][3];
                const engine::build::Placed* q0 = g_structures.find(rr[0]);
                const engine::build::Placed* q1 = g_structures.find(rr[1]);
                plate_of(t_r1, q0->pos, q0->rot, p0);
                plate_of(t_r1, q1->pos, q1->rot, p1);
                float a2 = 0.0f, b2 = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    a2 = (std::max)(a2, std::fabs(p0[2][k] - p1[3][k]));
                    b2 = (std::max)(b2, std::fabs(p0[3][k] - p1[2][k]));
                }
                ridge_gap = (std::max)(a2, b2);
            }
            std::snprintf(buf, sizeof buf,
                          "a roof stands upright on a wall's head (%.1f deg off) and two of them, "
                          "one per wall, meet at the ridge to %.0f mm",
                          std::acos((std::min)(1.0f, 1.0f - tipped)) * 57.29578f,
                          ridge_gap * 1000.0f);
            check(tipped < 0.01f && ridge_gap < 0.002f, buf);
            for (int c = 0; c < 2; ++c) if (rr[c]) g_structures.remove(rr[c]);
            if (w1) g_structures.remove(w1);
            if (w2) g_structures.remove(w2);
        }


        // THE PITCH IS A PARAMETER. Two shallow roofs side by side
        // meet exactly, and their plate is 26.6 degrees, not 45.
        if (t_r27 >= 0) {
            const float sx = site[0] - 16.0f, sz = site[2] - 16.0f;
            const float sy = gnd(sx, sz) + 3.0f;
            const float sp[3] = {sx, sy, sz};
            const uint32_t s1 = g_structures.place(t_r27, sp, ident, g_clock.seconds());
            const engine::build::PieceDef& sd = g_pieces[t_r27];
            const float pitch = std::atan2(sd.rise, sd.h) * 57.29578f;
            engine::build::Aim sa;
            sa.type = t_r27;
            sa.station = "workbench";
            sa.mode = engine::build::SnapMode::Snap;
            sa.has_ground = true;
            sa.dir[0] = 0.0f; sa.dir[1] = 1.0f; sa.dir[2] = 0.0f;
            // One whole module across, aimed a sloppy 10 cm off.
            const float spot[3] = {sd.w + 0.10f, 0.08f, -0.12f};
            engine::build::piece_point(sp, ident, spot, sa.ground);
            for (int k = 0; k < 3; ++k) { sa.hand[k] = sa.ground[k]; sa.eye[k] = sa.ground[k]; }
            sa.hand[1] += 0.5f;
            sa.eye[1] += 10.0f;
            const engine::build::Ghost sg = g_placement.solve(sa);
            uint32_t s2 = 0;
            float seam = 99.0f;
            if (sg.snapped) {
                s2 = g_structures.place(t_r27, sg.pos, sg.rot, g_clock.seconds());
                float a4[4][3], b4[4][3];
                plate_of(t_r27, sp, ident, a4);
                plate_of(t_r27, sg.pos, sg.rot, b4);
                // The first's +x edge is corners 1 and 2; the second's
                // -x edge is corners 0 and 3. They must be the same line.
                float d1 = 0.0f, d2 = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    d1 = (std::max)(d1, std::fabs(a4[1][k] - b4[0][k]));
                    d2 = (std::max)(d2, std::fabs(a4[2][k] - b4[3][k]));
                }
                seam = (std::max)(d1, d2);
            }
            std::snprintf(buf, sizeof buf,
                          "a %.1f degree roof: two side by side share their edge to %.0f mm",
                          pitch, seam * 1000.0f);
            check(sg.snapped && seam < 0.002f && pitch > 26.0f && pitch < 27.0f, buf);
            if (s2) g_structures.remove(s2);
            if (s1) g_structures.remove(s1);
        }
        g_placement.forget_facing();
    }

    // --- 16. a floor can rest on things ------------------------------------
    // "I can't attach a floor to the top of a roof piece -- is this
    // by design or an oversight?" An oversight, and a wider one
    // than it looks: a floor had NO socket on its underside at all,
    // so it could rest on nothing -- not a wall's head, not a beam,
    // not a post -- and the only join it had was rim to rim, which
    // lays floors side by side on one level. There was no second
    // storey either; nobody had tried.
    std::fprintf(f, "\n16. a floor can rest on things\n");
    {
        const int t_f1 = g_pieces.find("wood_floor_1x1");
        const int t_p12b = g_pieces.find("wood_panel_1x2");
        const int t_beam4 = g_pieces.find("wood_beam_2");
        const int t_r1b = g_pieces.find("wood_roof_1x1");
        const float ident[4] = {0, 0, 0, 1};
        // (what to stand it on, where its own top is, what to call it)
        struct Case { int type; const char* what; float top_local[3]; bool level_top; };
        // The beam is aimed at half a module off its line, because
        // a 1 m floor's points are its four CORNERS and it has no
        // middle to offer: it lands with a corner on the beam, not
        // astride it, and aiming at the beam's own centre asks it to
        // reach half its diagonal.
        const Case cases[3] = {
            {t_p12b, "a wall's head", {0.0f, 2.0f, 0.0f}, true},
            {t_beam4, "a beam's line", {0.5f, 0.2f, 0.5f}, true},
            {t_r1b, "a roof's ridge", {0.0f, 1.0f, 0.5f}, false},
        };
        for (int c = 0; c < 3; ++c) {
            if (t_f1 < 0 || cases[c].type < 0) { check(false, "the pieces are in the table"); continue; }
            const float ox = site[0] - 20.0f + float(c) * 6.0f, oz = site[2] - 22.0f;
            const float oy = gnd(ox, oz);
            const float op[3] = {ox, oy, oz};
            const uint32_t sid = g_structures.place(cases[c].type, op, ident,
                                                    g_clock.seconds());
            engine::build::Aim fa2;
            fa2.type = t_f1;
            fa2.station = "workbench";
            fa2.mode = engine::build::SnapMode::Snap;
            fa2.has_ground = true;
            fa2.dir[0] = 0.0f; fa2.dir[1] = 1.0f; fa2.dir[2] = 0.0f;
            engine::build::piece_point(op, ident, cases[c].top_local, fa2.ground);
            for (int k = 0; k < 3; ++k) { fa2.hand[k] = fa2.ground[k]; fa2.eye[k] = fa2.ground[k]; }
            fa2.hand[1] += 0.5f;
            fa2.eye[1] += 10.0f;
            const engine::build::Ghost fg2 = g_placement.solve(fa2);
            // LEVEL, and its underside where the thing's top is.
            const float up_l[3] = {0.0f, 1.0f, 0.0f};
            float up_w[3];
            engine::build::piece_dir(fg2.rot, up_l, up_w);
            const float tilt = std::acos((std::min)(1.0f, (std::max)(-1.0f, up_w[1]))) * 57.29578f;
            // THE FLOOR'S OWN PLANE LANDS ON THE JOIN, which is what
            // resting on something means now: the slab has no build
            // thickness, so its mid-thickness plane is the thing
            // being joined and its visible underside is half a slab
            // below that. The gap is reported because it is what the
            // eye sees, and it is NOT what is asserted -- asserting
            // it would be asserting that pieces do not interpenetrate,
            // which is the rule this layer gave up on purpose.
            const float plane = fg2.pos[1] + 0.5f * g_pieces[t_f1].thickness;
            const float dp = plane - fg2.joint_p[1];
            const float gap = fg2.pos[1] - (op[1] + cases[c].top_local[1]);
            std::snprintf(buf, sizeof buf,
                          "a floor on %s: %s, %.1f deg off level, its own plane %.0f mm from "
                          "the join (its underside sits %.0f mm into the top)",
                          cases[c].what, fg2.snapped ? "snapped" : "FREE", tilt,
                          dp * 1000.0f, -gap * 1000.0f);
            check(fg2.snapped && tilt < 0.5f && std::fabs(dp) < 0.002f, buf);
            if (sid) g_structures.remove(sid);
        }
        g_placement.forget_facing();

        // THE GRAPH A STRUCTURAL RULE WILL READ, which is recorded
        // from the first commit so that adding the rule is not a
        // save migration (ADR-009 decision 11) -- and a third of
        // which was a constant. `grounded` was hard-coded false
        // with a comment saying the caller would set it, and no
        // caller could; the only setter was the save's own loader,
        // so every structure ever written recorded every piece as
        // ungrounded. That is worse than missing: the saves would
        // have been WRONG when the rule finally read them.
        //
        // This asserts the graph and nothing about integrity: one
        // piece on the ground, one on top of it, their contacts,
        // and both through a save.
        if (t_p12b >= 0) {
            const float gx2 = site[0] - 20.0f, gz2 = site[2] - 28.0f;
            const float gy2 = gnd(gx2, gz2);
            const float lo_p[3] = {gx2, gy2, gz2};
            const float ident2[4] = {0, 0, 0, 1};
            const uint32_t low = g_structures.place(t_p12b, lo_p, ident2,
                                                    g_clock.seconds(), true);
            const float hi_p[3] = {gx2, gy2 + g_pieces[t_p12b].h, gz2};
            const uint32_t high = g_structures.place(t_p12b, hi_p, ident2,
                                                     g_clock.seconds(), false);
            const engine::build::Placed* a3 = g_structures.find(low);
            const engine::build::Placed* b3 = g_structures.find(high);
            bool joined = false;
            if (b3) for (uint32_t c : b3->contacts) if (c == low) joined = true;
            std::snprintf(buf, sizeof buf,
                          "the graph: the lower piece is grounded (%d) and the upper is not "
                          "(%d), and the upper records the lower as a contact (%d)",
                          a3 && a3->grounded, b3 && !b3->grounded, int(joined));
            check(a3 && a3->grounded && b3 && !b3->grounded && joined, buf);
            std::string ge2;
            const bool wrote = g_structures.save("build/build_graph.bin", wg.field_id(), ge2);
            engine::build::Structures back2;
            back2.init(&g_pieces, nullptr);
            bool mis2 = false;
            const bool read2 = wrote && back2.load("build/build_graph.bin", wg.field_id(),
                                                   ge2, mis2);
            // Against the LIVE set, not a number: the save holds
            // every piece the earlier sections left standing, so a
            // count of its own proves nothing.
            int kept = 0, want = 0;
            for (const engine::build::Placed& q : g_structures.pieces()) if (q.grounded) ++want;
            if (read2) for (const engine::build::Placed& q : back2.pieces()) if (q.grounded) ++kept;
            std::snprintf(buf, sizeof buf,
                          "... and it survives a save: %d of %zu come back grounded, against "
                          "%d of %zu live", kept, read2 ? back2.pieces().size() : size_t(0),
                          want, g_structures.pieces().size());
            check(read2 && want > 0 && kept == want &&
                      back2.pieces().size() == g_structures.pieces().size(), buf);
            if (high) g_structures.remove(high);
            if (low) g_structures.remove(low);
        }
    }

    // --- 17. no cap truncates the lattice ----------------------------------
    // The join list and its cap are gone with the solver that built
    // them, but the lesson they taught is not: this layer has two
    // fixed-size arrays left and BOTH TRUNCATE IN SILENCE. The
    // solver transforms at most `kMaxPts` of a ghost's points, so a
    // piece over that would be snappable by only part of itself; the
    // ghost shows at most `kMaxMarks` dots, so past that the player
    // stops being shown joins that still work.
    //
    // Counted out of the TABLE rather than asserted at one site,
    // because what goes over a cap next is the next row anyone adds
    // to pieces.json -- the floor's underside is what went over the
    // old one, the day it was added, at a site no test aimed at.
    std::fprintf(f, "\n17. no cap truncates the lattice\n");
    {
        int worst = 0;
        std::string ww;
        for (int t = 0; t < g_pieces.size(); ++t) {
            const int n = int(g_pieces[t].snaps.size());
            if (n > worst) { worst = n; ww = g_pieces[t].id; }
        }
        std::snprintf(buf, sizeof buf,
                      "the fullest skeleton is %d points (%s), against the solver's %d",
                      worst, ww.c_str(), 256);
        check(worst <= 256, buf);
        // How many points a ghost can be shown at once: every piece
        // within the mark radius of it contributes its whole
        // skeleton, and the pieces that crowd together most are the
        // 1 m ones, which is four points each.
        std::snprintf(buf, sizeof buf,
                      "the ghost draws at most %d of them, which is %d of the fullest pieces",
                      engine::build::Ghost::kMaxMarks,
                      worst > 0 ? engine::build::Ghost::kMaxMarks / worst : 0);
        check(engine::build::Ghost::kMaxMarks >= 4 * worst, buf);
    }

    // --- 18. voxelisation: what the rest of the engine is told -------------
    // ADR-009 decision 8. `solid_cell` was DECLARED, IMPLEMENTED AND
    // CALLED BY NOTHING for the whole of phase 2, which in this layer
    // has meant wrong three times out of three (the roof's sockets,
    // the floor's underside, the join cap). It is the one thing every
    // phase 3 consumer rests on, so it is measured before any of them
    // is wired to it.
    //
    // The lattice is the CONSUMERS': the near field's fill and the
    // sky-access flood both evaluate the field AT integer metres, so
    // a point stands for the cell CENTRED on it.
    //
    // EVERY SUBJECT HERE IS ITS OWN, a few hundred metres from the
    // hut and ON THE LATTICE. The first version measured the hut that
    // sections 2-17 had been building against, and its nine interior
    // points all came out solid -- correctly: by section 18 a dozen
    // test walls from the snapping sections are standing in it.
    std::fprintf(f, "\n18. voxelisation for the near field, the flood and the navmesh\n");
    {
        const int t_panel = g_pieces.find("wood_panel_1x1");
        const int t_beam = g_pieces.find("wood_beam_2");
        check(t_panel >= 0 && t_beam >= 0, "the 1 m panel and the 2 m beam exist");
        const float ox = std::floor(hx) + 200.0f, oz = std::floor(hz) + 200.0f;
        const float oy = std::floor(hy);
        if (t_panel >= 0 && t_beam >= 0) {
            // (a) THE NAMED TRAP: a 12 cm panel, square on and turned.
            // A centre-inside-the-hull test marks nothing at all here
            // -- the panel is thinner than the lattice and the points
            // fall either side of it.
            for (int turn = 0; turn < 2; ++turn) {
                float q[4];
                yaw_q(turn ? 45.0f : 0.0f, q);
                const float p[3] = {ox + 0.5f, oy, oz + 0.5f};
                const uint32_t id = g_structures.place(t_panel, p, q, 0.0);
                int n = 0;
                for (int z = -3; z <= 3; ++z)
                    for (int x = -3; x <= 3; ++x)
                        if (g_structures.solid_cell(int(ox) + x, int(oy), int(oz) + z)) ++n;
                std::snprintf(buf, sizeof buf,
                              "a 12 cm panel turned %2d deg voxelises as %d solid cells, not 0",
                              turn ? 45 : 0, n);
                check(n > 0, buf);
                g_structures.remove(id);
            }

            // (b) THE ORIENTED BOX, not the world bound of it. The
            // shipped rule bounded the turned box on the WORLD axes
            // and inflated those, which is the same thing for an
            // axis-aligned piece and nothing like it for a turned
            // one. A 2 m beam at 45 degrees bounds a SQUARE in plan,
            // so the marked region comes out as wide as it is long;
            // the oriented box marks a BAR. That is the difference,
            // said as a number: how far the solid cells reach along
            // the beam against how far across it.
            {
                float q[4];
                yaw_q(45.0f, q);
                const float p[3] = {ox, oy, oz};
                const uint32_t id = g_structures.place(t_beam, p, q, 0.0);
                float a[3], b[3];
                const float la[3] = {-1.0f, 0.0f, 0.0f}, lb[3] = {1.0f, 0.0f, 0.0f};
                engine::build::piece_point(p, q, la, a);
                engine::build::piece_point(p, q, lb, b);
                float ux = b[0] - a[0], uz = b[2] - a[2];
                const float ul = std::sqrt(ux * ux + uz * uz);
                ux /= ul; uz /= ul;
                float along = 0.0f, across = 0.0f;
                int n = 0;
                for (int z = -3; z <= 3; ++z)
                    for (int x = -3; x <= 3; ++x) {
                        if (!g_structures.solid_cell(int(ox) + x, int(oy), int(oz) + z)) continue;
                        ++n;
                        const float dx = float(int(ox) + x) - p[0], dz = float(int(oz) + z) - p[2];
                        along = (std::max)(along, std::fabs(dx * ux + dz * uz));
                        across = (std::max)(across, std::fabs(dx * uz - dz * ux));
                    }
                std::snprintf(buf, sizeof buf,
                              "a 2 m beam at 45 deg: %d solid cells, reaching %.2f m along it and "
                              "%.2f m across -- a bar, not a square",
                              n, along, across);
                // The beam is +-1 m along and, inflated, +-0.5 m
                // across; a lattice point's own cell adds half a metre
                // either way. So along reaches ~1.5 and across ~1.0,
                // and the world bound would make both ~1.06.
                check(n > 0 && along >= 1.4f && across <= 1.05f, buf);
                g_structures.remove(id);
            }

            // (c) A HUT ON THE LATTICE: its walls solid and its inside
            // AIR. That is the shape every consumer needs -- a wall
            // the navmesh can stamp and a room the near field can
            // leave dark -- and it is what the inflation has to not
            // destroy: a wall inflated to exactly a cell shares its
            // faces with the cells either side, so the overlap test
            // is strict or a 4 m hut loses two of its three columns
            // of interior air.
            std::vector<uint32_t> hut;
            if (t_floor >= 0 && t_wall >= 0 && t_roof >= 0) {
                float q0[4];
                yaw_q(0.0f, q0);
                for (int i = 0; i < 4; ++i) {
                    const float p[3] = {ox + ((i & 1) ? 1.0f : -1.0f), oy,
                                        oz + ((i & 2) ? 1.0f : -1.0f)};
                    hut.push_back(g_structures.place(t_floor, p, q0, 0.0));
                }
                for (int side = 0; side < 4; ++side)
                    for (int half = 0; half < 2; ++half) {
                        if (side == 0 && half == 0) continue;     // the doorway
                        const float al = half ? 1.0f : -1.0f;
                        float p[3], q[4];
                        if (side == 0) { p[0] = ox + al; p[2] = oz - 2.0f; yaw_q(0.0f, q); }
                        else if (side == 1) { p[0] = ox + al; p[2] = oz + 2.0f; yaw_q(0.0f, q); }
                        else if (side == 2) { p[0] = ox - 2.0f; p[2] = oz + al; yaw_q(90.0f, q); }
                        else { p[0] = ox + 2.0f; p[2] = oz + al; yaw_q(90.0f, q); }
                        p[1] = oy + 0.12f;
                        hut.push_back(g_structures.place(t_wall, p, q, 0.0));
                    }
                for (int r = 0; r < 2; ++r) {
                    float p[3], q[4];
                    yaw_q(r ? 180.0f : 0.0f, q);
                    p[0] = ox;
                    p[1] = oy + 2.12f;
                    p[2] = oz + (r ? 1.0f : -1.0f);
                    hut.push_back(g_structures.place(t_roof, p, q, 0.0));
                }
            }
            const int fy = int(oy) + 1;      // a metre over the floor
            {
                int wall = 0, inside = 0;
                const int wo[4][2] = {{0, -2}, {0, 2}, {-2, 0}, {2, 0}};
                for (int d = 0; d < 4; ++d)
                    if (g_structures.solid_cell(int(ox) + wo[d][0], fy, int(oz) + wo[d][1])) ++wall;
                for (int z = -1; z <= 1; ++z)
                    for (int x = -1; x <= 1; ++x)
                        if (!g_structures.solid_cell(int(ox) + x, fy, int(oz) + z)) ++inside;
                std::snprintf(buf, sizeof buf,
                              "a 4 m hut, a metre over its floor: %d of its 4 wall lines solid, %d "
                              "of its 9 inside points air",
                              wall, inside);
                check(wall == 4 && inside == 9, buf);
            }

            // (d) THE SAME ANSWER IN A BLOCK as one cell at a time.
            // The near field's fill asks 512 points of every 8 m block
            // it scrolls in, and a batch that disagreed with the
            // single would be a bug invisible from either side.
            {
                const int v0[3] = {int(ox) - 4, int(oy) - 1, int(oz) - 4};
                const int n[3] = {8, 8, 8};
                std::vector<uint8_t> mask(512, 0);
                g_structures.solid_block(v0, n, mask.data());
                int solid = 0, differ = 0;
                for (int z = 0; z < 8; ++z)
                    for (int y = 0; y < 8; ++y)
                        for (int x = 0; x < 8; ++x) {
                            const uint8_t m = mask[size_t((z * 8 + y) * 8 + x)];
                            if (m) ++solid;
                            if ((m != 0) !=
                                g_structures.solid_cell(v0[0] + x, v0[1] + y, v0[2] + z))
                                ++differ;
                        }
                std::snprintf(buf, sizeof buf,
                              "an 8 m block of it: %d of 512 points solid, %d disagree with the "
                              "single-cell answer",
                              solid, differ);
                check(differ == 0 && solid > 0, buf);
            }

            // (e) THE COLUMN TOPS the flood's `open_above` needs: air
            // over the terrain is open sky BY CONSTRUCTION, and a roof
            // is what makes that false.
            {
                std::vector<float> tops(64, 0.0f);
                const int x0 = int(std::floor(ox / 8.0f)) * 8, z0 = int(std::floor(oz / 8.0f)) * 8;
                g_structures.column_tops(x0, z0, 8, tops.data());
                float best = -1e30f;
                int covered = 0;
                for (float v : tops)
                    if (v > -1e29f) { ++covered; best = (std::max)(best, v); }
                // The hut's own middle column: under the ridge, so its
                // top is the roof and not the floor. (The block need
                // not hold the whole hut -- a 4 m hut straddles the 8 m
                // grid as often as not -- so the count is a reading and
                // the middle column is the check.)
                const float mid = tops[size_t(int(oz) - z0) * 8 + size_t(int(ox) - x0)];
                std::snprintf(buf, sizeof buf,
                              "%d of that block's 64 columns have something built over them; its "
                              "middle column's top is %.2f m, the ridge is at %.2f",
                              covered, mid, oy + 4.12f);
                check(covered > 0 && mid > oy + 3.5f && best > oy + 3.5f, buf);
            }

            // (f) THE HULLS the navmesh rasterises: the drawn mesh, in
            // the world. A box stamped as a solid prism would fill the
            // air under a roof, so the worker gets triangles.
            {
                const float lo[3] = {ox - 4.0f, oy - 1.0f, oz - 4.0f};
                const float hi[3] = {ox + 4.0f, oy + 7.0f, oz + 4.0f};
                std::vector<float> hv;
                std::vector<int> ht;
                g_structures.hull_triangles(lo, hi, hv, ht);
                bool near_it = !hv.empty();
                for (size_t i = 0; i + 2 < hv.size(); i += 3)
                    if (hv[i] < lo[0] - 8.0f || hv[i] > hi[0] + 8.0f) near_it = false;
                std::snprintf(buf, sizeof buf,
                              "it hands the navmesh %zu vertices and %zu triangles, all of them "
                              "near it",
                              hv.size() / 3, ht.size() / 3);
                check(!ht.empty() && ht.size() % 3 == 0 && near_it, buf);
            }

            // (g) THE CELL GRID IS WHAT MAKES IT AFFORDABLE. The fill
            // asks for blocks nowhere near a building far more often
            // than near one, so the empty answer must not walk the
            // piece list.
            {
                const float nlo[3] = {ox + 400.0f, oy, oz + 400.0f};
                const float nhi[3] = {ox + 408.0f, oy + 8.0f, oz + 408.0f};
                const float flo[3] = {ox - 4.0f, oy - 1.0f, oz - 4.0f};
                const float fhi[3] = {ox + 4.0f, oy + 7.0f, oz + 4.0f};
                check(g_structures.any_in_box(flo, fhi), "any_in_box finds the hut");
                check(!g_structures.any_in_box(nlo, nhi), "any_in_box says no 400 m away");
                // Asked of a COLUMN, 200 km tall, as the grass and the
                // undergrowth ask it -- once a plant: the same answers, and
                // cheap. It walked every 8 m of the height, and a tile of
                // plants landing near a hut held a frame for half a second.
                {
                    const float clo[3] = {flo[0], -1.0e5f, flo[2]}, chi[3] = {fhi[0], 1.0e5f, fhi[2]};
                    const float dlo[3] = {nlo[0], -1.0e5f, nlo[2]}, dhi[3] = {nhi[0], 1.0e5f, nhi[2]};
                    check(g_structures.any_in_box(clo, chi) && !g_structures.any_in_box(dlo, dhi),
                          "any_in_box of a whole column says the same");
                    const auto c0 = std::chrono::steady_clock::now();
                    int hits = 0;
                    for (int q = 0; q < 2000; ++q) hits += g_structures.any_in_box(dlo, dhi) ? 1 : 0;
                    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - c0).count() / 2000.0;
                    char cb[160];
                    std::snprintf(cb, sizeof cb, "a column costs %.2f us to ask about (under 20)", us);
                    check(hits == 0 && us < 20.0, cb);
                }
                const int v0[3] = {int(ox) + 400, int(oy), int(oz) + 400};
                const int n[3] = {8, 8, 8};
                std::vector<uint8_t> mask(512, 1);
                LARGE_INTEGER fq, q0, q1;
                QueryPerformanceFrequency(&fq);
                QueryPerformanceCounter(&q0);
                for (int i = 0; i < 1000; ++i) g_structures.solid_block(v0, n, mask.data());
                QueryPerformanceCounter(&q1);
                const double us = double(q1.QuadPart - q0.QuadPart) * 1e6 / double(fq.QuadPart) / 1000.0;
                int any = 0;
                for (uint8_t m : mask) any += m;
                std::snprintf(buf, sizeof buf,
                              "an empty 8 m block (512 points) costs %.2f us over %zu pieces and "
                              "answers 0 solid",
                              us, g_structures.pieces().size());
                check(any == 0 && us < 20.0, buf);
            }
            for (uint32_t id : hut)
                if (id) g_structures.remove(id);
        }
    }

    // --- 19. no grass through a floor --------------------------------------
    // The last of phase 3's consumers (ADR-009 decision 8), and the
    // cheapest: the foliage bake already has a `bare` mask that the
    // player's edits and the forage plants write into, and a
    // building is the third thing standing on the ground.
    //
    // MEASURED THROUGH THE REAL PATH, not through the helper that
    // fills the mask: `foliage_counts` reads back what `cs_emit`
    // actually put in the near blade list this frame, so the bake,
    // the mask, the emit and the invalidation are all in it. A
    // camera low over a patch of meadow, with the floor there and
    // with it taken away.
    std::fprintf(f, "\n19. no grass grows up through a floor\n");
    {
        // Open meadow well clear of the hut and of every test piece.
        const float gx = site[0] - 40.0f, gz = site[2] - 40.0f;
        const float gy = gnd(gx, gz);
        const bool had_grass = g_renderer.foliage_on();
        const bool had_trees2 = g_renderer.trees_on();
        g_renderer.set_foliage(true);
        g_renderer.set_trees(false);
        engine::Camera gc = g_camera;
        gc.x = gx; gc.y = gy + 2.2f; gc.z = gz - 3.0f;
        gc.yaw = 0.0f; gc.pitch = -0.55f;
        auto blades = [&]() {
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            engine::ViewConstants v = {};
            fill_view(gc, w, h, 0.0f, v);
            for (int i = 0; i < 40; ++i) g_renderer.render(v);
            uint32_t fc[4] = {0, 0, 0, 0};
            std::string ferr;
            return g_renderer.foliage_counts(fc, ferr) ? fc[0] : 0u;
        };
        const uint32_t bare_ground = blades();
        // A 4 x 4 deck of floors on the ground there.
        std::vector<uint32_t> deck;
        if (t_floor >= 0) {
            float q0[4];
            yaw_q(0.0f, q0);
            for (int i = 0; i < 4; ++i) {
                const float px = gx + ((i & 1) ? 1.0f : -1.0f), pz = gz + ((i & 2) ? 1.0f : -1.0f);
                const float p[3] = {px, gnd(px, pz), pz};
                deck.push_back(g_structures.place(t_floor, p, q0, 0.0));
            }
        }
        build_world_changed();
        const uint32_t with_floor = blades();
        // And a roof FOUR METRES UP over the same ground, which is
        // not a reason for a meadow to stop: a deck on posts is
        // ground a player still walks on.
        for (uint32_t id : deck)
            if (id) g_structures.remove(id);
        deck.clear();
        if (t_floor >= 0) {
            float q0[4];
            yaw_q(0.0f, q0);
            for (int i = 0; i < 4; ++i) {
                const float p[3] = {gx + ((i & 1) ? 1.0f : -1.0f), gy + 4.0f,
                                    gz + ((i & 2) ? 1.0f : -1.0f)};
                deck.push_back(g_structures.place(t_floor, p, q0, 0.0));
            }
        }
        build_world_changed();
        const uint32_t overhead = blades();
        for (uint32_t id : deck)
            if (id) g_structures.remove(id);
        build_world_changed();
        blades();
        std::snprintf(buf, sizeof buf,
                      "a 4 m deck of floors on open meadow at (%.0f, %.0f): %u near blades in view "
                      "become %u",
                      gx, gz, bare_ground, with_floor);
        check(bare_ground > 200 && with_floor < bare_ground, buf);
        std::snprintf(buf, sizeof buf,
                      "and the same deck FOUR METRES UP leaves %u -- a roof is not a reason for a "
                      "meadow to stop",
                      overhead);
        check(overhead > with_floor && overhead >= bare_ground * 9 / 10, buf);
        g_renderer.set_foliage(had_grass);
        g_renderer.set_trees(had_trees2);
    }

    // --- 20. stills ----------------------------------------------------------
    {
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        // The spawn is a BIRCH WOOD and the hut is four metres across:
        // from anywhere far enough back to see it whole, it is behind
        // three trunks. The trees come off for the stills -- they are
        // a diagnostic of the structure, not of the view.
        const bool had_trees = g_renderer.trees_on();
        g_renderer.set_trees(false);
        for (int i = 0; i < 4; ++i) frame(0.0f);
        engine::Camera c = g_camera;
        c.x = hx + 8.0f; c.y = hy + 5.5f; c.z = hz + 8.0f;
        c.yaw = std::atan2(hx - c.x, hz - c.z);
        c.pitch = -0.38f;
        engine::ViewConstants v = {};
        fill_view(c, w, h, 0.0f, v);
        std::string err;
        g_renderer.capture(v, "build/build_hut.bmp", err);
        // From inside, looking out of the doorway.
        c.x = hx + 1.0f; c.y = hy + 1.5f; c.z = hz + 1.2f;
        c.yaw = std::atan2(0.0f - 1.0f, -2.0f - 1.2f);
        c.pitch = -0.08f;
        fill_view(c, w, h, 0.0f, v);
        g_renderer.capture(v, "build/build_inside.bmp", err);

        // THE TWO FACES OF A WALL, and a post with a beam across two
        // of them. A wall in a ring has whichever face the ring gave
        // it, so the hut's own stills cannot answer "which side am I
        // looking at"; this is one wall at a KNOWN pose, shot from
        // each side, with the frame beside it so a post and a beam
        // can be told apart in the same picture.
        {
            const float cx = hx - 14.0f, cz = hz + 10.0f;
            const float cy = gnd(cx, cz);
            const float ident[4] = {0, 0, 0, 1};
            const float wp[3] = {cx, cy, cz};
            uint32_t sw = g_structures.place(t_wall, wp, ident, g_clock.seconds());
            const int t_post2 = g_pieces.find("wood_post_2");
            const int t_beam2 = g_pieces.find("wood_beam_2");
            uint32_t sp[2] = {0, 0}, sb = 0;
            if (t_post2 >= 0 && t_beam2 >= 0) {
                float top = 0.0f;
                for (int k = 0; k < 2; ++k) {
                    const float ox = cx + 3.0f + float(k) * 2.0f;
                    top = (std::max)(top, gnd(ox, cz));
                }
                for (int k = 0; k < 2; ++k) {
                    const float pp[3] = {cx + 3.0f + float(k) * 2.0f, top, cz};
                    sp[k] = g_structures.place(t_post2, pp, ident, g_clock.seconds());
                }
                const float bp[3] = {cx + 4.0f, top + g_pieces[t_post2].h, cz};
                sb = g_structures.place(t_beam2, bp, ident, g_clock.seconds());
            }
            const bool had_fol2 = g_renderer.foliage_on();
            g_renderer.set_foliage(false);
            for (int fr = 0; fr < 4; ++fr) frame(0.0f);
            // +z is the wall's OUTSIDE: clapboard, lapped. -z is the
            // inside: sheathing with the studs standing on it.
            //
            // THE WALL TURNS, THE CAMERA DOES NOT. Walking round to
            // the other side puts that face in its own shade -- a
            // plate has one face in the sun at any hour, and the
            // first pair of these came out as a black rectangle,
            // which says nothing about either pattern. Turned, both
            // stills have the same light, the same camera and the
            // same wall, and differ only in the face they show.
            uint32_t shown = sw;
            for (int side = 0; side < 2; ++side) {
                if (side && shown) {
                    g_structures.remove(shown);
                    const float back[4] = {0, 1, 0, 0};     // half a turn about y
                    shown = g_structures.place(t_wall, wp, back, g_clock.seconds());
                    for (int fr = 0; fr < 2; ++fr) frame(0.0f);
                }
                engine::Camera fc = g_camera;
                fc.x = cx + 2.0f; fc.y = cy + 1.6f; fc.z = cz + 5.0f;
                fc.yaw = std::atan2(cx + 2.0f - fc.x, cz - fc.z);
                fc.pitch = -0.10f;
                engine::ViewConstants fv = {};
                fill_view(fc, w, h, 0.0f, fv);
                g_renderer.capture(fv, side ? "build/build_face_in.bmp"
                                            : "build/build_face_out.bmp", err);
            }
            sw = shown;
            g_renderer.set_foliage(had_fol2);
            if (sw) g_structures.remove(sw);
            for (int k = 0; k < 2; ++k) if (sp[k]) g_structures.remove(sp[k]);
            if (sb) g_structures.remove(sb);
        }

        // THE GHOST AND THE LATTICE. The whole reason for drawing
        // the snap points is that nobody can otherwise see what
        // there is to join to, so the test that proves the snap
        // also has to leave a picture of it: a wall in hand aimed
        // at the hut's, the point taken lit and the others faint.
        {
            const engine::build::Placed* tw = nullptr;
            for (const engine::build::Placed& p : g_structures.pieces())
                if (int(p.type) == t_wall) { tw = &p; break; }
            if (tw) {
                const float wh = g_pieces[t_wall].h;
                // Stand outside that wall, level with its upper half.
                const float out_local[3] = {0.0f, wh * 0.6f, -1.0f};
                float stand[3];
                engine::build::piece_point(tw->pos, tw->rot, out_local, stand);
                const float look[3] = {tw->pos[0] - stand[0], tw->pos[1] + wh * 0.75f - stand[1],
                                       tw->pos[2] - stand[2]};
                const float ll = std::sqrt(look[0] * look[0] + look[1] * look[1] +
                                           look[2] * look[2]);
                engine::build::Aim ja;
                ja.type = t_wall;
                ja.station = "workbench";
                ja.mode = engine::build::SnapMode::Snap;
                for (int k = 0; k < 3; ++k) {
                    ja.hand[k] = stand[k];
                    ja.eye[k] = stand[k] - look[k] / ll * 2.2f;
                    ja.dir[k] = look[k] / ll;
                }
                const engine::build::Ghost jg = g_placement.solve(ja);
                g_renderer.set_ghost(&jg);
                // Framed on the JOINT, not on the aim: the aim stands
                // where a player stands and this still is about a
                // 4 cm bar. The grass comes off with the trees, or
                // the meadow is most of the picture.
                const bool had_fol = g_renderer.foliage_on();
                g_renderer.set_foliage(false);
                for (int fr = 0; fr < 3; ++fr) frame(0.0f);
                engine::Camera jc = g_camera;
                const float eye2[3] = {jg.joint_p[0] - ja.dir[0] * 3.2f + 0.8f,
                                       jg.joint_p[1] + 1.1f,
                                       jg.joint_p[2] - ja.dir[2] * 3.2f + 0.8f};
                float la[3] = {jg.joint_p[0] - eye2[0], jg.joint_p[1] - eye2[1],
                               jg.joint_p[2] - eye2[2]};
                const float lal = std::sqrt(la[0] * la[0] + la[1] * la[1] + la[2] * la[2]);
                for (int k = 0; k < 3; ++k) la[k] /= lal;
                jc.x = eye2[0]; jc.y = eye2[1]; jc.z = eye2[2];
                jc.yaw = std::atan2(la[0], la[2]);
                jc.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, la[1])));
                fill_view(jc, w, h, 0.0f, v);
                g_renderer.capture(v, "build/build_joint.bmp", err);
                g_renderer.set_ghost(nullptr);
                g_renderer.set_foliage(had_fol);
                std::snprintf(buf, sizeof buf,
                              "the lattice is drawn: %d points in reach, the one taken at "
                              "(%.2f, %.2f, %.2f)", jg.marks, jg.joint_p[0], jg.joint_p[1],
                              jg.joint_p[2]);
                check(jg.snapped && jg.marks >= 2, buf);
            }
        }
        g_renderer.set_trees(had_trees);
        std::fprintf(f, "\n20. stills\n"
                        "build/build_hut.bmp from outside and build/build_inside.bmp from\n"
                        "within, both with the trees off: the spawn is a wood and a 4 m hut\n"
                        "is behind three trunks from anywhere far enough back to see it.\n"
                        "build/build_joint.bmp is the ghost and the LATTICE -- every\n"
                        "snap point in reach as a faint cube, the one taken lit amber.\n");
    }

    // --- 21. tight builds: where no probe can stand ------------------------
    // A 4 m room with a doorway is the KINDEST thing this system can be
    // asked, and sections 2-20 build nothing else. The near field's
    // lattice is 1 m and its probes are 2 m apart, while a piece is
    // placed on a 1 m module -- so the shapes that can starve a probe
    // are the ones at the build system's own minimum feature, and none
    // of them is a room. Four subjects, each on its own patch of open
    // meadow, each shot with the ground beside it for comparison:
    //
    //   corridor  two walls ONE MODULE apart, open to the sky
    //   crawl     a deck one metre over the ground, three sides closed
    //   lattice   posts and beams -- thin pieces, air everywhere, no room
    //   closet    a SEALED 1 m cube, shot from inside and from outside
    //
    // Shoot them with --post-debug 7 --ev100 10 to read the ambient
    // target alone: a dead-black patch there is the reader being told
    // its ambient is zero, and a bright closet INTERIOR is the opposite
    // failure -- open-air light inside a sealed box.
    std::fprintf(f, "\n21. tight builds -- the near field where no probe fits\n");
    {
        const bool had_trees3 = g_renderer.trees_on();
        const bool had_fol3 = g_renderer.foliage_on();
        g_renderer.set_trees(false);
        g_renderer.set_foliage(false);
        RECT cr3;
        GetClientRect(hwnd, &cr3);
        const float vw = float(cr3.right - cr3.left), vh = float(cr3.bottom - cr3.top);
        std::string err3;
        const int t_panel3 = g_pieces.find("wood_panel_1x1");
        const int t_post3 = g_pieces.find("wood_post_2");
        const int t_beam3 = g_pieces.find("wood_beam_2");
        std::vector<uint32_t> built;
        auto settle3 = [&]() {
            build_world_changed();
            for (int i = 0; i < 24; ++i) frame(0.0f);
        };
        auto clear3 = [&]() {
            for (uint32_t id : built) if (id) g_structures.remove(id);
            built.clear();
            settle3();
        };
        // Returns what the capture's own readback counted: pixels with
        // something drawn in them whose AMBIENT target is exactly zero.
        // In NITS, off the HDR target, so neither the exposure nor the
        // tonemap can hide it -- and a share of the frame rather than a
        // picture to squint at.
        auto shoot3 = [&](float px, float py, float pz, float yaw, float pitch, const char* path) {
            engine::Camera c3 = g_camera;
            c3.x = px; c3.y = py; c3.z = pz; c3.yaw = yaw; c3.pitch = pitch;
            engine::ViewConstants v3 = {};
            fill_view(c3, vw, vh, 0.0f, v3);
            g_renderer.capture(v3, path, err3);
            return g_renderer.last_cracks().dark_ambient;
        };
        auto put = [&](int type, float x, float y, float z, float deg) {
            if (type < 0) return;
            float q3[4];
            yaw_q(deg, q3);
            const float p3[3] = {x, y, z};
            built.push_back(g_structures.place(type, p3, q3, g_clock.seconds()));
        };
        // Integer coordinates, so the pieces land on the 1 m module and
        // the probe lattice meets them in the phase that starves it.
        const float bx = std::floor(site[0]) - 60.0f, bz = std::floor(site[2]) - 60.0f;
        // A pad each: these three stand 60 m off the site and 20 m
        // apart, so one pad covering them would be a 56 m strip of
        // cut for three subjects a few metres across.
        const float y21a = level_pad(bx,          bz, 8.0f, 8.0f);
        const float y21b = level_pad(bx + 20.0f,  bz, 8.0f, 8.0f);
        const float y21c = level_pad(bx + 40.0f,  bz, 9.0f, 9.0f);
        settle3();

        // 21a. a corridor ONE MODULE wide, open to the sky.
        {
            const float cx = bx, cz = bz;
            const float gy = y21a;
            const size_t a0 = shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f,
                                     "build/nf_corridor_before.bmp");
            for (int k = -1; k <= 1; ++k) {
                put(t_wall, cx - 0.5f, gy, cz + 2.0f * float(k), 90.0f);
                put(t_wall, cx + 0.5f, gy, cz + 2.0f * float(k), 90.0f);
            }
            settle3();
            const size_t a1 = shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f, "build/nf_corridor.bmp");
            std::snprintf(buf, sizeof buf,
                          "21a a corridor ONE MODULE wide at (%.0f, %.0f): pixels with no ambient "
                          "at all %zu -> %zu (build/nf_corridor.bmp)",
                          cx, cz, a0, a1);
            check(a1 == 0, buf);
            clear3();
        }

        // 21b. a crawlspace: a deck one metre up, three sides closed.
        {
            const float cx = bx + 20.0f, cz = bz;
            const float gy = y21b;
            const size_t b0 = shoot3(cx, gy + 0.45f, cz + 1.5f, 3.14159265f, 0.0f,
                                     "build/nf_crawl_before.bmp");
            for (int i = 0; i < 4; ++i)
                put(t_floor, cx + ((i & 1) ? 1.0f : -1.0f), gy + 1.0f, cz + ((i & 2) ? 1.0f : -1.0f), 0.0f);
            for (int k = -1; k <= 1; ++k) {
                put(t_panel3, cx - 2.0f, gy, cz + float(k), 90.0f);
                put(t_panel3, cx + 2.0f, gy, cz + float(k), 90.0f);
                put(t_panel3, cx + float(k), gy, cz - 2.0f, 0.0f);
            }
            settle3();
            const size_t b1 = shoot3(cx, gy + 0.45f, cz + 1.5f, 3.14159265f, 0.0f,
                                     "build/nf_crawl.bmp");
            std::snprintf(buf, sizeof buf,
                          "21b a deck ONE MODULE over the ground at (%.0f, %.0f), three sides "
                          "closed: pixels with no ambient at all %zu -> %zu (build/nf_crawl.bmp)",
                          cx, cz, b0, b1);
            check(b1 == 0, buf);
            clear3();
        }

        // 21c. posts and beams: thin pieces, air everywhere, no room.
        {
            const float cx = bx + 40.0f, cz = bz;
            const float gy = y21c;
            const size_t c0 = shoot3(cx, gy + 1.6f, cz - 5.0f, 0.0f, -0.05f,
                                     "build/nf_lattice_before.bmp");
            const float ph = (t_post3 >= 0) ? g_pieces[t_post3].h : 2.0f;
            for (int i = -1; i <= 1; ++i)
                for (int k = -1; k <= 1; ++k)
                    put(t_post3, cx + 2.0f * float(i), gy, cz + 2.0f * float(k), 0.0f);
            for (int k = -1; k <= 1; ++k) {
                put(t_beam3, cx, gy + ph, cz + 2.0f * float(k), 0.0f);
                put(t_beam3, cx + 2.0f * float(k), gy + ph, cz, 90.0f);
            }
            settle3();
            const size_t c1 = shoot3(cx, gy + 1.6f, cz - 5.0f, 0.0f, -0.05f, "build/nf_lattice.bmp");
            std::snprintf(buf, sizeof buf,
                          "21c posts and beams at (%.0f, %.0f), thin pieces and air everywhere: "
                          "pixels with no ambient at all %zu -> %zu (build/nf_lattice.bmp)",
                          cx, cz, c0, c1);
            check(c1 == 0, buf);
            clear3();
        }

        // 21d. a SEALED 1 m cube, in the air so the ground is out of it.
        // Shot from inside and from outside: the same panels under the
        // same sky, so the two faces are directly comparable and a lit
        // interior is a leak rather than a lighting choice.
        {
            const float cx = bx + 60.0f, cz = bz;
            const float cy = gnd(cx, cz) + 3.5f;
            const float ft = (t_floor >= 0) ? g_pieces[t_floor].thickness : 0.12f;
            // The cavity is cy .. cy + 1: the panels stand in it, the
            // lower floor's TOP is its base and the upper floor's foot
            // is its ceiling. The floors are 2 x 2 and overhang it.
            put(t_floor, cx, cy - ft, cz, 0.0f);
            put(t_floor, cx, cy + 1.0f, cz, 0.0f);
            put(t_panel3, cx - 0.5f, cy, cz, 90.0f);
            put(t_panel3, cx + 0.5f, cy, cz, 90.0f);
            put(t_panel3, cx, cy, cz - 0.5f, 0.0f);
            put(t_panel3, cx, cy, cz + 0.5f, 0.0f);
            settle3();
            const size_t d0 = shoot3(cx, cy + 0.5f, cz, 0.0f, 0.0f, "build/nf_closet_in.bmp");
            shoot3(cx, cy + 0.5f, cz + 4.0f, 3.14159265f, 0.0f, "build/nf_closet_out.bmp");
            // THE ONE THAT IS NOT FIXED, and it is recorded rather than
            // asserted because it cannot be fixed at this resolution: a
            // SEALED one-metre cavity and an OPEN one are the same object
            // on a 1 m lattice, so the reader falls through to the open
            // air's rule and the inside of a sealed box is lit as though
            // the box were not there. Measured identical to --no-build-gi
            // to two decimals. A player cannot get inside a 1 m cube, so
            // nothing shows it yet; a 2 m sealed room is where it would.
            std::snprintf(buf, sizeof buf,
                          "21d a SEALED 1 m cube at (%.0f, %.1f, %.0f): %zu pixels with no ambient "
                          "inside it -- it is lit as open air, which needs a finer probe lattice, "
                          "not a better fallback (build/nf_closet_in.bmp)",
                          cx, cy, cz, d0);
            std::fprintf(f, "NOTE  %s\n", buf);
            clear3();
        }

        // 21e. TWO WALLS CROSSED ON PURPOSE. ADR-009 allows it -- "a
        // wall driven THROUGH a wall is asserted to be ALLOWED", since
        // a zero-thickness skeleton makes every ordinary join
        // interpenetrate -- and players decorate with it, so a sample
        // point inside TWO pieces is a thing that happens rather than a
        // corner case. The escape that steps a point out of a piece
        // holding it left after the FIRST one, so the escaped point
        // could land inside the second: every ray then hits, the point
        // reads SEALED, and a cell that reads sealed drags the surface
        // above it dark through the trilinear fetch -- the exact
        // failure the escape exists to prevent, at every deliberate
        // intersection.
        //
        // ASSERTED ON THE SCALAR, NOT ON dark_ambient, and the reason
        // is worth keeping: the enclosure has a FLOOR (a sealed room
        // keeps 5% of the open sky, deliberately -- a timber shell is
        // boards with gaps between them), so a point that reads sealed
        // is dark and is never EXACTLY zero. The pixel counter that
        // caught 21a-c cannot fire here however broken the escape is.
        // It is shot and counted anyway, because a worse variant would
        // reach zero, but the measurement is the CPU's own exact
        // answer at the crossing: the same arithmetic, no lattice and
        // no camera, so nothing about the grid's phase can hide it.
        {
            const float cx = bx + 80.0f, cz = bz;
            // A pad of its own, as 21a-c have: on bare ground v51's
            // slope there left 7 pixels of no ambient at all where the
            // walls went into it.
            const float gy = level_pad(cx, cz, 6.0f, 6.0f);
            // Three heights up the crossing column, which is the
            // 0.12 x 0.12 m of plan where both walls hold the point.
            auto worst_at = [&]() {
                float w = 2.0f;
                for (int k = 0; k < 3; ++k) {
                    const float pp[3] = {cx, gy + 0.6f + 0.4f * float(k), cz};
                    w = (std::min)(w, g_renderer.build_enclosure_at(pp));
                }
                return w;
            };
            // ONE WALL ALONE FIRST, for scale: the same points and the
            // same rays with one fewer thing in the way, so the crossed
            // reading is read against a wall rather than against 1.
            put(t_wall, cx, gy, cz, 0.0f);
            settle3();
            shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f, "build/nf_cross_one.bmp");
            const float one_wall = worst_at();
            const size_t boxes_one = g_renderer.build_boxes();
            // ... and the second straight through it.
            put(t_wall, cx, gy, cz, 90.0f);
            settle3();
            const size_t e1 = shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f, "build/nf_cross.bmp");
            const float crossed = worst_at();
            const size_t boxes_two = g_renderer.build_boxes();
            std::snprintf(buf, sizeof buf,
                          "21e two walls CROSSED at (%.0f, %.0f): a point inside BOTH reads %.3f "
                          "of the outside open, against %.3f with one wall there and %.3f for a "
                          "sealed room -- %zu near the camera with one and %zu with two, of "
                          "%zu in the tree (build/nf_cross.bmp)",
                          cx, cz, crossed, one_wall, g_renderer.build_floor(), boxes_one,
                          boxes_two, g_structures.gi_bvh().boxes().size());
            check(boxes_one >= 1 && boxes_two >= 2 && crossed > 0.15f, buf);
            std::snprintf(buf, sizeof buf,
                          "21e ... and pixels with no ambient at all %zu (the enclosure's floor "
                          "means this cannot fire on the escape alone; see the comment)",
                          e1);
            check(e1 == 0, buf);
            clear3();
        }
        g_renderer.set_trees(had_trees3);
        g_renderer.set_foliage(had_fol3);
        std::fprintf(f, "     Shoot any of them with --post-debug 7 --ev100 10 to see the\n"
                        "     ambient target alone, which is where a hole reads as a hole.\n");
    }

    // 22. IS A PIECE STILL A BOX? (ADR-010 decision 1.) The lighting
    // traces the pieces' own oriented shapes and not their meshes, and
    // that is exact only while every row in the table IS the shape it
    // reports. It is today -- a wall, a floor, a post, a beam and a
    // bench are boxes, and a roof is a plate, which phase 0 gave it --
    // so tracing triangles instead would cost rays for an identical
    // picture. The day a row has a HOLE in it (a window, an arch, a
    // door frame) or stops being convex (a chair), that stops being
    // true and the rest of decision 1 has to be built. This is the
    // line, asserted rather than assumed, so nobody has to remember.
    //
    // VOLUME is what catches a hole, and containment cannot: a wall
    // with a window has every vertex where it always was. The mesh's
    // own volume comes from the divergence theorem over its triangles
    // (every piece's mesh is closed), and the GI box's is 8 h0 h1 h2.
    // They agree EXACTLY for a roof, which is worth knowing: a shear
    // preserves volume, so the sheared plate the mesh draws and the
    // pitched box the light traces enclose the same wood.
    //
    // Containment is the other half -- a shape that sticks OUT of its
    // box -- and its tolerance is one plate thickness, because a
    // roof's mesh is sheared where its box is rotated and the two
    // differ by a sliver about t sin(pitch) deep at each end.
    {
        std::fprintf(f, "\n22. is a piece still a box? (the line decision 1 waits on)\n");
        double worst_vol = 0.0, worst_out = 0.0;
        std::string vn = "-", on = "-";
        // A PIECE OF PARTS (a gable, a ridge cap, a hip, a valley) is
        // asked the same two things of its parts: the wood they hold
        // against the solid it collides as, and every vertex of that
        // solid inside one of them. Its `verts` are lightmap
        // parallelograms, not a solid, so they are not the subject.
        double worst_pvol = 0.0, worst_pout = 0.0;
        std::string pvn = "-", pon = "-";
        int parted = 0;
        for (int i = 0; i < g_pieces.size(); ++i) {
            const engine::build::PieceDef& d = g_pieces[i];
            if (d.gi_parts.empty()) continue;
            ++parted;
            double mv = 0.0;
            const std::vector<engine::build::PieceDef::Vertex>& cv = d.collide_verts;
            const std::vector<uint32_t>& ci = d.collide_idx;
            for (size_t t = 0; t + 2 < ci.size(); t += 3) {
                const float* a0 = cv[ci[t]].pos;
                const float* b0 = cv[ci[t + 1]].pos;
                const float* c0 = cv[ci[t + 2]].pos;
                mv += (double(a0[0]) * (double(b0[1]) * c0[2] - double(b0[2]) * c0[1]) -
                       double(a0[1]) * (double(b0[0]) * c0[2] - double(b0[2]) * c0[0]) +
                       double(a0[2]) * (double(b0[0]) * c0[1] - double(b0[1]) * c0[0])) / 6.0;
            }
            mv = std::fabs(mv);
            double pv = 0.0;
            for (const engine::build::GiPart& g : d.gi_parts)
                pv += 8.0 * double(g.h[0]) * double(g.h[1]) * double(g.h[2]);
            const double rel = mv > 1e-9 ? (pv - mv) / mv : 0.0;
            if (std::fabs(rel) > std::fabs(worst_pvol)) { worst_pvol = rel; pvn = d.id; }
            double out = 0.0;
            for (const engine::build::PieceDef::Vertex& v : cv) {
                double best = 1e9;
                for (const engine::build::GiPart& g : d.gi_parts) {
                    const float dx = v.pos[0] - g.c[0], dy = v.pos[1] - g.c[1],
                                dz = v.pos[2] - g.c[2];
                    const float lx = dx * g.cy + dz * g.sy, lz = -dx * g.sy + dz * g.cy;
                    float oy = dy, oz = lz;
                    bg_pitch_in(dy, lz, g.cp, g.sp, oy, oz);
                    const double ex = (std::max)(0.0, std::fabs(double(lx)) - g.h[0]);
                    const double ey = (std::max)(0.0, std::fabs(double(oy)) - g.h[1]);
                    const double ez = (std::max)(0.0, std::fabs(double(oz)) - g.h[2]);
                    best = (std::min)(best, (std::max)(ex, (std::max)(ey, ez)));
                }
                if (best > out) out = best;
            }
            if (out > worst_pout) { worst_pout = out; pon = d.id; }
            std::fprintf(f, "    %-26s %zu parts hold %.4f m3 against the solid's %.4f (%+.1f%%), "
                            "worst vertex %.3f m outside them\n",
                         d.id.c_str(), d.gi_parts.size(), pv, mv, 100.0 * rel, out);
        }
        std::snprintf(buf, sizeof buf,
                      "%d rows of PARTS hold the wood their solid does: worst %+.1f%% (%s) -- a "
                      "staircase cut at its middle is exact and a corner's stands proud, never "
                      "short -- and the worst vertex is %.3f m outside them (%s)",
                      parted, 100.0 * worst_pvol, pvn.c_str(), worst_pout, pon.c_str());
        check(parted == 0 || (worst_pvol > -0.01 && worst_pvol < 0.30 && worst_pout < 0.13), buf);
        for (int i = 0; i < g_pieces.size(); ++i) {
            const engine::build::PieceDef& d = g_pieces[i];
            if (d.verts.empty() || d.idx.size() < 3 || !d.gi_parts.empty()) continue;
            double mv = 0.0;
            for (size_t t = 0; t + 2 < d.idx.size(); t += 3) {
                const float* a0 = d.verts[d.idx[t]].pos;
                const float* b0 = d.verts[d.idx[t + 1]].pos;
                const float* c0 = d.verts[d.idx[t + 2]].pos;
                mv += (double(a0[0]) * (double(b0[1]) * c0[2] - double(b0[2]) * c0[1]) -
                       double(a0[1]) * (double(b0[0]) * c0[2] - double(b0[2]) * c0[0]) +
                       double(a0[2]) * (double(b0[0]) * c0[1] - double(b0[1]) * c0[0])) / 6.0;
            }
            mv = std::fabs(mv);
            const double bv = 8.0 * double(d.gi_h[0]) * double(d.gi_h[1]) * double(d.gi_h[2]);
            const double rel = mv > 1e-9 ? std::fabs(bv - mv) / mv : 0.0;
            if (rel > worst_vol) { worst_vol = rel; vn = d.id; }
            double out = 0.0;
            for (const engine::build::PieceDef::Vertex& v : d.verts) {
                const float dx = v.pos[0] - d.gi_c[0], dy = v.pos[1] - d.gi_c[1],
                            dz = v.pos[2] - d.gi_c[2];
                float oy = dy, oz = dz;
                bg_pitch_in(dy, dz, d.gi_cp, d.gi_sp, oy, oz);
                const double ex = (std::max)(0.0, std::fabs(double(dx)) - d.gi_h[0]);
                const double ey = (std::max)(0.0, std::fabs(double(oy)) - d.gi_h[1]);
                const double ez = (std::max)(0.0, std::fabs(double(oz)) - d.gi_h[2]);
                const double e = (std::max)(ex, (std::max)(ey, ez));
                if (e > out) out = e;
            }
            if (out > worst_out) { worst_out = out; on = d.id; }
        }
        std::snprintf(buf, sizeof buf,
                      "every row's GI shape still encloses the same wood its mesh does: worst "
                      "volume %.3f%% off (%s), worst vertex %.3f m outside its box (%s)",
                      100.0 * worst_vol, vn.c_str(), worst_out, on.c_str());
        check(worst_vol < 0.01 && worst_out < 0.13, buf);
    }

    // 22b. AND WHAT THE GRASS IS TOLD, which is the other consumer
    // still reading a box (ADR-010 decision 1). `column_span` marked
    // every column inside the piece's WORLD-AXIS box, inflated to
    // kVoxelInflate for a lattice it is not feeding -- so a 2 m wall
    // at 45 degrees bared a square as wide as the wall is long, with
    // half a metre of meadow cleared either side of a 12 cm panel.
    //
    // The assertion is geometric and needs no before: a wall is thin,
    // so every column it bares must HUG ITS LINE. The bound is the
    // piece's own half thickness plus half a column's diagonal, which
    // is the furthest a square that really overlaps it can have its
    // centre. BIOMES_GRASS_BOX=1 restores the box and turns it red.
    {
        const int tw = g_pieces.find("wood_wall_2x2");
        const float wx = 753.0f, wz = -340.0f;
        const float wy = g_world.ground().height(wx, wz);
        const float a = 0.25f * 3.14159265f;   // 45 degrees
        const float q[4] = {0.0f, std::sin(0.5f * a), 0.0f, std::cos(0.5f * a)};
        const float pw[3] = {wx, wy, wz};
        const uint32_t wid = tw >= 0 ? g_structures.place(tw, pw, q, 0.0) : 0u;
        const int N = 24;
        std::vector<float> clo(size_t(N) * N), chi(size_t(N) * N);
        const float gx = wx - 6.0f, gz = wz - 6.0f;
        g_structures.column_span(gx, gz, 0.5f, N, clo.data(), chi.data());
        int bared = 0;
        float worst = 0.0f;
        // THE WALL'S OWN LENGTH AXIS, ASKED FOR rather than re-derived
        // from the yaw: a quaternion about +y maps the piece's x to
        // (cos, 0, -sin) in this right-handed frame, and writing
        // (cos, sin) here read a column at the far END of the wall as
        // a metre off its SIDE -- the test failing for its own reason,
        // which is the one way a guard lies in both directions at once.
        engine::build::Structures::Box wb[1];
        const size_t wn = g_structures.boxes_near(pw, 2.0f, 1, wb);
        const float ux = wn ? wb[0].cs : 1.0f, uz = wn ? wb[0].sn : 0.0f;
        for (int i = 0; i < N * N; ++i) {
            if (clo[size_t(i)] > 1.0e29f) continue;
            ++bared;
            const float px = gx + (float(i % N) + 0.5f) * 0.5f - wx;
            const float pz = gz + (float(i / N) + 0.5f) * 0.5f - wz;
            const float perp = std::fabs(-px * uz + pz * ux);
            if (perp > worst) worst = perp;
        }
        const float bound = 0.5f * g_pieces[tw >= 0 ? tw : 0].thickness + 0.5f * 0.5f * 1.4143f;
        std::snprintf(buf, sizeof buf,
                      "22b a 2 m wall at 45 degrees bares %d columns, the furthest %.2f m off its "
                      "line (a column that really overlaps it cannot exceed %.2f)",
                      bared, double(worst), double(bound));
        check(tw >= 0 && bared > 0 && worst <= bound + 0.001f, buf);
        if (wid) g_structures.remove(wid);
    }

    // 23. WOULD TRACING THE REAL GEOMETRY ANSWER DIFFERENTLY? This is
    // what ADR-010's phase 5 exists to find out, and it is measurable
    // without building any of it: the same thirty-two rays, from the
    // same points, cast against the pieces' own oriented SHAPES and
    // against their drawn TRIANGLES, two independent answers to one
    // question (the --particle-test section D pattern).
    //
    // Section 22 says every row still encloses the same wood its mesh
    // does; this says the LIGHT cannot tell them apart either, which is
    // the thing that actually matters. A roof is the only piece where
    // the two shapes differ at all -- its mesh is SHEARED where its box
    // is rotated -- so one of each kind is put down, each at its own
    // yaw, and a grid of points all round them is traced both ways.
    //
    // A point INSIDE a piece is skipped: the box tracer steps it out to
    // the nearest face and the triangle tracer does not, so comparing
    // those two is comparing different questions.
    {
        std::fprintf(f, "\n23. would tracing the real geometry answer differently?\n");
        const float sx = 773.0f, sz = -340.0f;
        const float sy = g_world.ground().height(sx, sz);
        const char* kinds[5] = {"wood_wall_2x2", "wood_floor_2x2", "wood_roof_2x2",
                                "wood_post_2", "wood_beam_2"};
        std::vector<uint32_t> put;
        for (int k = 0; k < 5; ++k) {
            const int t = g_pieces.find(kinds[k]);
            if (t < 0) continue;
            const float ang = 0.3f * float(k);   // a different yaw each
            const float q[4] = {0.0f, std::sin(0.5f * ang), 0.0f, std::cos(0.5f * ang)};
            const float pp[3] = {sx + 5.0f * float(k), sy + 1.0f, sz};
            put.push_back(g_structures.place(t, pp, q, 0.0));
        }
        const float mid[3] = {sx + 10.0f, sy + 1.0f, sz};
        engine::build::Structures::Box bx[BG_BOXES];
        const size_t nb = g_structures.boxes_near(mid, 40.0f, size_t(BG_BOXES), bx);
        std::vector<float> hv;
        std::vector<int> ht;
        const float glo[3] = {sx - 6.0f, sy - 6.0f, sz - 6.0f};
        const float ghi[3] = {sx + 26.0f, sy + 8.0f, sz + 6.0f};
        g_structures.hull_triangles(glo, ghi, hv, ht);
        // Moller-Trumbore, the nearest hit only being wanted as a yes.
        auto hits = [&](const float o[3], const float d[3]) {
            for (size_t t = 0; t + 2 < ht.size(); t += 3) {
                const float* a = &hv[size_t(ht[t]) * 3];
                const float* b = &hv[size_t(ht[t + 1]) * 3];
                const float* c = &hv[size_t(ht[t + 2]) * 3];
                const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2],
                                     d[0] * e2[1] - d[1] * e2[0]};
                const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
                if (std::fabs(det) < 1e-9f) continue;
                const float inv = 1.0f / det;
                const float tv[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
                const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
                if (u < 0.0f || u > 1.0f) continue;
                const float qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2],
                                     tv[0] * e1[1] - tv[1] * e1[0]};
                const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
                if (v < 0.0f || u + v > 1.0f) continue;
                const float hit = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
                if (hit > kBgSelf && hit < kBgReach) return true;
            }
            return false;
        };
        double sum = 0.0, worstd = 0.0;
        int n = 0, inside = 0;
        for (float gx = sx - 3.0f; gx <= sx + 23.1f; gx += 1.0f)
            for (float gy = sy - 1.0f; gy <= sy + 4.1f; gy += 1.0f)
                for (float gz = sz - 3.0f; gz <= sz + 3.1f; gz += 1.0f) {
                    const float pt[3] = {gx, gy, gz};
                    bool in = false;
                    for (size_t e = 0; e < nb && !in; ++e) {
                        const float dw[3] = {pt[0] - bx[e].c[0], pt[1] - bx[e].c[1],
                                             pt[2] - bx[e].c[2]};
                        const float yx = dw[0] * bx[e].cs + dw[2] * bx[e].sn;
                        const float yz = -dw[0] * bx[e].sn + dw[2] * bx[e].cs;
                        float oy = dw[1], oz = yz;
                        bg_pitch_in(dw[1], yz, bx[e].cp, bx[e].sn_p, oy, oz);
                        float ex2 = 0.0f, ey2 = 0.0f, ez2 = 0.0f;
                        bg_box_escape(yx, oy, oz, bx[e].h[0], bx[e].h[1], bx[e].h[2], ex2, ey2, ez2);
                        if (ex2 != 0.0f || ey2 != 0.0f || ez2 != 0.0f) in = true;
                    }
                    if (in) { ++inside; continue; }
                    unsigned mask = 0u;
                    for (size_t e = 0; e < nb && mask != kBgAll; ++e)
                        mask = bg_box_rays(mask, pt[0] - bx[e].c[0], pt[1] - bx[e].c[1],
                                           pt[2] - bx[e].c[2], bx[e].cs, bx[e].sn, bx[e].cp,
                                           bx[e].sn_p, bx[e].h[0], bx[e].h[1], bx[e].h[2],
                                           1.0f, 0.0f);
                    unsigned tmask = 0u;
                    for (int r = 0; r < BG_RAYS; ++r) {
                        const float dir[3] = {kBgRay[3 * r], kBgRay[3 * r + 1], kBgRay[3 * r + 2]};
                        if (hits(pt, dir)) tmask |= 1u << r;
                    }
                    const double d0 = std::fabs(double(bg_open(mask)) - double(bg_open(tmask)));
                    sum += d0;
                    if (d0 > worstd) worstd = d0;
                    ++n;
                }
        for (uint32_t id : put) g_structures.remove(id);
        std::snprintf(buf, sizeof buf,
                      "the pieces' shapes and their %zu drawn triangles agree over %d points "
                      "(%d inside a piece, skipped): mean %.4f of the share open, worst %.4f "
                      "-- one ray in thirty-two is %.4f",
                      ht.size() / 3, n, inside, n ? sum / double(n) : 0.0, worstd,
                      1.0 / double(BG_RAYS));
        check(n > 0 && (n ? sum / double(n) : 1.0) < 0.01 && worstd <= 2.01 / double(BG_RAYS), buf);
    }

    // 24. THE OCCLUDER TAG (ADR-011 phase 0, decisions 1 and 2). It is
    // DERIVED -- the largest of the GI box's three faces against the
    // fine cascade's pitch -- and READ BY NOTHING, so nothing here can
    // move a pixel. The point of deriving it a phase early is to find
    // the disagreements while that is still true, and there is one.
    //
    // The calibration cases are not in pieces.json and should not be
    // (a chair is authored art, ADR-011 decision 4), so they are a
    // table the test writes itself, which is also what keeps retuning
    // the shipping rows from moving anything here.
    {
        std::fprintf(f, "\n24. the occluder tag, derived and read by nothing\n");
        const char* tp = "build/build_test_pieces.json";
        if (FILE* tf = std::fopen(tp, "w")) {
            std::fprintf(tf,
                "{\"pieces\": [\n"
                // A table top: 1 m^2 of blocking cross-section, and the
                // one case decision 1 is calibrated below -- 0.75 m up,
                // past the contact shadow's 0.5 m march and marginal for
                // a half-resolution GTAO radius, so below a table only
                // the probes can do it.
                "  {\"id\": \"t_table\", \"shape\": {\"kind\": \"floor\", \"w\": 1.0, \"h\": 1.0, \"thickness\": 0.05}},\n"
                // A chair: 0.25 m^2, its seat 0.45 m up and inside
                // contact-shadow range.
                "  {\"id\": \"t_chair\", \"shape\": {\"kind\": \"floor\", \"w\": 0.5, \"h\": 0.5, \"thickness\": 0.05}},\n"
                "  {\"id\": \"t_vase\",  \"shape\": {\"kind\": \"post\", \"w\": 0.15, \"h\": 0.3, \"thickness\": 0.15}},\n"
                // A glazed window: big enough to occlude, and declared
                // not to.
                "  {\"id\": \"t_window\", \"shape\": {\"kind\": \"wall\", \"w\": 1.0, \"h\": 1.0, \"thickness\": 0.12},\n"
                "   \"occludes_light\": false},\n"
                // The override, both ways: a chair in a doorway, and a
                // wall-sized thing told to stay out of the field.
                "  {\"id\": \"t_forced\", \"shape\": {\"kind\": \"floor\", \"w\": 0.5, \"h\": 0.5, \"thickness\": 0.05},\n"
                "   \"occludes\": true},\n"
                "  {\"id\": \"t_denied\", \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12},\n"
                "   \"occludes\": false}\n"
                "]}\n");
            std::fclose(tf);
        }
        engine::build::PieceTable tt;
        std::string terr;
        const bool tok = tt.load(tp, terr);
        check(tok, tok ? "24 the calibration table loads" : "24 " + terr);
        if (tok) {
            auto row = [&](const char* id) -> const engine::build::PieceDef& {
                return tt[tt.find(id) >= 0 ? tt.find(id) : 0];
            };
            const engine::build::PieceDef& tb = row("t_table");
            const engine::build::PieceDef& ch = row("t_chair");
            const engine::build::PieceDef& va = row("t_vase");
            const engine::build::PieceDef& wi = row("t_window");
            const engine::build::PieceDef& fo = row("t_forced");
            const engine::build::PieceDef& de = row("t_denied");
            std::snprintf(buf, sizeof buf,
                          "24a a table occludes (%.2f m2) and a chair does not (%.2f), nor a "
                          "vase (%.3f); the line is %.2f m2, %d cells of the %.2f m pitch",
                          double(tb.gi_section), double(ch.gi_section), double(va.gi_section),
                          double(engine::build::kGiOccludeArea), engine::build::kGiOccludeCells,
                          double(engine::build::kGiPitch));
            check(tb.occludes && !ch.occludes && !va.occludes, buf);
            std::snprintf(buf, sizeof buf,
                          "24b a glazed window is big enough to occlude (%.2f m2, occludes %d) "
                          "and is declared not to: occludes_light %d, so the GI skips it",
                          double(wi.gi_section), wi.occludes ? 1 : 0, wi.occludes_light ? 1 : 0);
            check(wi.occludes && !wi.occludes_light && !wi.gi_occluder(), buf);
            std::snprintf(buf, sizeof buf,
                          "24c the override both ways: a chair-sized piece forced in (%.2f m2, "
                          "occludes %d) and a wall-sized one kept out (%.2f, %d), both marked set",
                          double(fo.gi_section), fo.occludes ? 1 : 0,
                          double(de.gi_section), de.occludes ? 1 : 0);
            check(fo.occludes && fo.occludes_set && !de.occludes && de.occludes_set &&
                  tb.occludes_light && !tb.occludes_set, buf);
        }

    // 28. A THING THAT MERELY STANDS ON SOMETHING. A candle has no
    // business on a lattice meant for walls: it goes where you
    // point, on TOP of what is there, and snaps to nothing. The
    // piece says which it is, so the furniture after it needs no
    // code -- which is the same argument decision 1b makes for the
    // mesh and decision 11b for the material.
    {
        std::fprintf(f, "\n28. a piece that stands on a surface\n");
        const int t_can = g_pieces.find("candle");
        const int t_flo = g_pieces.find("wood_floor_2x2");
        if (t_can < 0 || t_flo < 0) {
            check(false, "28 the candle and the floor are in the table");
        } else {
            const engine::build::PieceDef& cdd = g_pieces[t_can];
            std::snprintf(buf, sizeof buf,
                          "28a the candle is placed on a SURFACE and the floor on the LATTICE");
            check(cdd.place == engine::build::PieceDef::PlaceMode::Surface &&
                  g_pieces[t_flo].place == engine::build::PieceDef::PlaceMode::Lattice, buf);

            // A deck to stand it on, well away from anything else --
            // and NOT by clearing the world: sections 25 and 26 run
            // after this one and their hut has to still be standing.
            const float fx = 700.0f, fz = -420.0f;
            const float fy = g_world.ground().height(fx, fz);
            const float q0f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const float fp[3] = {fx, fy + 1.0f, fz};
            const uint32_t deck = g_structures.place(t_flo, fp, q0f, 0.0);
            g_renderer.set_structures(&g_structures);
            build_world_changed();
            const float top = fp[1] + g_pieces[t_flo].hi[1];

            // AIMED A LITTLE OFF THE DECK'S CENTRE, from above: a
            // lattice piece would be dragged onto a whole metre, and
            // this one must not be.
            engine::build::Aim am;
            am.type = t_can;
            am.eye[0] = fx + 0.37f; am.eye[1] = top + 2.0f; am.eye[2] = fz + 0.21f;
            am.dir[0] = 0.0f; am.dir[1] = -1.0f; am.dir[2] = 0.0f;
            for (int k = 0; k < 3; ++k) am.hand[k] = am.eye[k];
            am.reach = 6.0f;
            am.has_ground = false;
            const engine::build::Ghost gh = g_placement.solve(am);
            std::snprintf(buf, sizeof buf,
                          "28b it lands ON TOP of the deck (%.4f m against the deck's %.4f) "
                          "and where it was aimed (%.3f, %.3f against %.3f, %.3f), snapped %d",
                          double(gh.pos[1]), double(top), double(gh.pos[0]), double(gh.pos[2]),
                          double(am.eye[0]), double(am.eye[2]), gh.snapped ? 1 : 0);
            check(!gh.snapped && std::fabs(gh.pos[1] - top) < 0.001f &&
                  std::fabs(gh.pos[0] - am.eye[0]) < 0.001f &&
                  std::fabs(gh.pos[2] - am.eye[2]) < 0.001f, buf);

            // AND ON THE LANDSCAPE, with the deck taken away again.
            if (deck) g_structures.remove(deck);
            g_renderer.set_structures(&g_structures);
            build_world_changed();
            engine::build::Aim am2 = am;
            am2.eye[1] = fy + 3.0f;
            am2.has_ground = true;
            am2.ground[0] = am.eye[0];
            am2.ground[1] = g_world.ground().height(am.eye[0], am.eye[2]);
            am2.ground[2] = am.eye[2];
            const engine::build::Ghost g2 = g_placement.solve(am2);
            std::snprintf(buf, sizeof buf,
                          "28c and on the landscape with nothing built: %.3f against the "
                          "ground's %.3f, snapped %d",
                          double(g2.pos[1]), double(am2.ground[1]), g2.snapped ? 1 : 0);
            check(!g2.snapped && std::fabs(g2.pos[1] - am2.ground[1]) < 0.05f, buf);

            // 28d. AND IT IS FILED AS A LIGHT. The build menu's tabs
            // are the last part of a recipe's own category, so where
            // a thing lives is data and not a script -- and a candle
            // belongs beside the lamp rather than among the walls.
            std::string c_cat, l_cat;
            for (size_t i = 0; i < g_recipes.size(); ++i) {
                if (g_recipes[i].piece == "candle") c_cat = g_recipes[i].category;
                if (g_recipes[i].piece == "mushroom_lamp") l_cat = g_recipes[i].category;
            }
            const size_t sl = c_cat.rfind('/');
            const std::string tab = sl == std::string::npos ? c_cat : c_cat.substr(sl + 1);
            std::snprintf(buf, sizeof buf,
                          "28d the candle is filed under '%s' and the lamp under '%s', so the "
                          "menu's tab is '%s'",
                          c_cat.c_str(), l_cat.c_str(), tab.c_str());
            check(!c_cat.empty() && c_cat == l_cat && tab == "lights", buf);

            // 28e. A LIGHT MAY NOT SIT INSIDE ITS OWN PIECE. Every
            // placed piece is drawn into every local light's shadow
            // faces -- including its own -- so a flame inside the
            // wax that holds it is occluded in every direction: the
            // piece glows and lights nothing. The candle shipped
            // that way for a day, and NO NITS READING SAW IT, since
            // the room keeps its bounce and its fill either way.
            // The loader refuses it instead.
            const char* lp = "build/build_test_light.json";
            if (FILE* lf = std::fopen(lp, "w")) {
                std::fprintf(lf, "%s",
                    "{\"pieces\": [{\"id\": \"l_x\",\n"
                    "   \"shape\": {\"kind\": \"post\", \"w\": 0.06, \"h\": 0.18, "
                    "\"thickness\": 0.06},\n"
                    "   \"light\": {\"lumens\": 13, \"range\": 4.5, \"height\": 0.14}}]}\n");
                std::fclose(lf);
            }
            engine::build::PieceTable lt;
            std::string lerr;
            const bool lloaded = lt.load(lp, lerr);
            std::snprintf(buf, sizeof buf,
                          "28e a flame inside its own wax is REFUSED: %s",
                          lloaded ? "it loaded" : lerr.c_str());
            check(!lloaded && lerr.find("INSIDE") != std::string::npos, buf);
            std::snprintf(buf, sizeof buf,
                          "28f and the shipping candle's flame is above its own body "
                          "(%.3f against a top of %.3f), flicker %.2f which is a flame at all",
                          double(cdd.light_height), double(cdd.hi[1]),
                          double(cdd.light_flicker));
            check(cdd.light_height > cdd.hi[1] && cdd.light_flicker > 0.0f, buf);
            // 28h THE WORKBENCH AND THE BED (furniture.h): drawn over a box that is
            // still the size every save and every room was built round, their
            // drawing kept near it, of materials the shader knows, every scan
            // slot filled.
            for (const char* id : {"workbench", "bed", "olive_press"}) {
                const int t = g_pieces.find(id);
                if (t < 0) { check(false, std::string("28h no ") + id); continue; }
                const engine::build::PieceDef& f = g_pieces[t];
                const bool bed = f.kind == engine::build::PieceKind::Bed, press = f.kind == engine::build::PieceKind::Press;
                const float want[3] = {bed ? 1.0f : (press ? 1.9f : 1.6f), bed ? 0.42f : (press ? 1.1f : 0.9f), bed ? 2.0f : (press ? 1.0f : 0.9f)};
                bool box = f.faces.size() == 6 && f.hull_idx.size() == 36;
                float side = 0.0f, over = 0.0f;
                int bad = 0;
                for (int k = 0; k < 3; ++k) box = box && std::fabs(f.hi[k] - f.lo[k] - want[k]) < 1e-4f;
                for (const engine::build::PieceDef::Vertex& x : f.draw_verts) {
                    for (int k = 0; k < 3; k += 2) side = (std::max)(side, std::fabs(x.pos[k]) - f.hi[k]);
                    over = (std::max)(over, x.pos[1] - f.hi[1]);
                    const float l = x.nrm[0] * x.nrm[0] + x.nrm[1] * x.nrm[1] + x.nrm[2] * x.nrm[2];
                    if (!(l > 0.9f && l < 1.1f) || x.mat < 29.5f || x.mat > 41.5f) ++bad;
                }
                bool scans = true;
                for (const std::string* n : {&f.scan_primary, &f.scan_secondary, &f.scan_detail, &f.scan_detail_b, &f.scan_extra, &f.scan_extra_b}) scans = scans && !n->empty();
                std::snprintf(buf, sizeof buf, "28h the %s: %d triangles over its %.2f x %.2f x %.2f box, %.3f m past its sides and %.2f m over its top at most; %d bad vertices, scans %s",
                              id, int(f.draw_idx.size() / 3), double(want[0]), double(want[1]), double(want[2]), double(side), double(over), bad, scans ? "all named" : "MISSING");
                check(box && !f.draw_idx.empty() && side < 0.06f && over < 0.32f && bad == 0 && scans, buf);
            }
            // 28i NO TRIANGLE OF A ROUND THING TAKES ITS LIGHT FROM TWO FACES: its
            // coordinate would cross the atlas between them, and did, as stripes.
            for (const char* id : {"workbench", "bed", "olive_press", "campfire", "cooking_station", "tanning_rack"}) {
                const int t = g_pieces.find(id);
                if (t < 0) { check(false, std::string("28i no ") + id); continue; }
                const engine::build::PieceDef& f = g_pieces[t];
                int across = 0;
                for (size_t k = 0; k + 2 < f.draw_idx.size(); k += 3) {
                    bool one = false;
                    for (const auto& a : f.faces) {
                        bool in = true;
                        for (size_t c = 0; c < 3; ++c) {
                            const float* lm = f.draw_verts[f.draw_idx[k + c]].lm;
                            for (int q = 0; q < 2; ++q) in = in && lm[q] >= a.o[q] && lm[q] <= a.o[q] + float(a.n[q]);
                        }
                        one = one || in;
                    }
                    if (!one) ++across;
                }
                std::snprintf(buf, sizeof buf, "28i the %s: %d of %d triangles take their light from more than one face", id, across, int(f.draw_idx.size() / 3));
                check(across == 0 && !f.draw_idx.empty(), buf);
            }
            // 28g THE CAMPFIRE: a surface piece whose drawn fire sits
            // inside the box everything else is derived from, whose
            // flame is above its own logs and is a FLAME (sparks and
            // flames are thrown off any light that flickers, and the
            // flames only above a torch's lumens), and whose recipe
            // needs no bench -- a first night's fire comes before a
            // workbench -- and costs stone and wood, the wood being
            // its first fuel (pieces.json `fuel`).
            const int tcf = g_pieces.find("campfire");
            const int rcf = g_recipes.find("campfire");
            if (tcf < 0 || rcf < 0) {
                check(false, "28g the campfire is in the piece table and the recipes");
            } else {
                const engine::build::PieceDef& fd = g_pieces[tcf];
                int outside = 0;
                // Below the foot is allowed: the stones and the logs'
                // feet are sunk into the ground on purpose.
                for (const engine::build::PieceDef::Vertex& x : fd.draw_verts)
                    for (int k = 0; k < 3; ++k)
                        if ((k != 1 && x.pos[k] < fd.lo[k] - 1e-3f) ||
                            x.pos[k] > fd.hi[k] + 1e-3f) {
                            ++outside;
                            break;
                        }
                const engine::player::RecipeDef& fr = g_recipes[rcf];
                std::snprintf(buf, sizeof buf,
                              "28g the campfire: %d drawn triangles (%d vertices, %d outside "
                              "its %.2f x %.2f x %.2f box), placed on a %s, its flame %.2f m "
                              "up over a top of %.2f at %.0f lm, flicker %.2f; its recipe "
                              "costs %d things at %s, and it burns %s",
                              int(fd.draw_idx.size() / 3), int(fd.draw_verts.size()), outside,
                              double(fd.hi[0] - fd.lo[0]), double(fd.hi[1] - fd.lo[1]),
                              double(fd.hi[2] - fd.lo[2]),
                              fd.place == engine::build::PieceDef::PlaceMode::Surface
                                  ? "SURFACE" : "lattice",
                              double(fd.light_height), double(fd.hi[1]),
                              double(fd.light_lumens), double(fd.light_flicker),
                              int(fr.cost.size()),
                              fr.station.empty() ? "no station" : fr.station.c_str(),
                              fd.fuelled() ? fd.fuel_item.c_str() : "for ever");
                bool stone_and_wood = fr.cost.size() == 2;
                for (size_t c = 0; c < fr.cost.size(); ++c)
                    stone_and_wood = stone_and_wood && (fr.cost[c].item == "stone" || fr.cost[c].item == "wood");
                check(fd.kind == engine::build::PieceKind::Campfire && !fd.draw_idx.empty() &&
                          outside == 0 &&
                          fd.place == engine::build::PieceDef::PlaceMode::Surface &&
                          fd.light_height > fd.hi[1] && fd.light_flicker > 0.0f &&
                          fd.light_lumens >= 100.0f && stone_and_wood &&
                          fr.station.empty() && fd.fuelled(),
                      buf);
            }
            build_world_changed();
        }
    }

    // 27. WHAT A PIECE IS MADE OF (ADR-009 decision 11b). Three
    // unrelated things wanted this axis and none of them could be
    // asked without it: what a wall passes on, whether it is a
    // window, and one day whether stone may stand on a wood frame. On
    // a table the test writes itself, so retuning the shipping rows
    // moves nothing here -- and then on the shipping table, which is
    // the only thing that catches a typo in the data everybody plays.
    {
        std::fprintf(f, "\n27. what a piece is made of\n");
        const char* mp = "build/build_test_materials.json";
        if (FILE* mf = std::fopen(mp, "w")) {
            std::fprintf(mf, "%s",
                "{\"materials\": [\n"
                "  {\"id\": \"m_wood\", \"albedo\": \"#73502f\"},\n"
                "  {\"id\": \"m_glass\", \"albedo\": \"#1a1a1a\", \"occludes_light\": false}\n"
                "],\n \"pieces\": [\n"
                "  {\"id\": \"m_a\", \"material\": \"m_wood\", \"colour\": \"#ffffff\",\n"
                "   \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12}},\n"
                "  {\"id\": \"m_pane\", \"material\": \"m_glass\",\n"
                "   \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12}},\n"
                "  {\"id\": \"m_shut\", \"material\": \"m_glass\", \"occludes_light\": true,\n"
                "   \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12}},\n"
                "  {\"id\": \"m_none\",\n"
                "   \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12}}\n"
                "]}\n");
            std::fclose(mf);
        }
        engine::build::PieceTable mt;
        std::string merr;
        const bool mok = mt.load(mp, merr);
        check(mok, mok ? "27 the material table loads" : "27 " + merr);
        if (mok) {
            auto mrow = [&](const char* id) -> const engine::build::PieceDef& {
                return mt[mt.find(id) >= 0 ? mt.find(id) : 0];
            };
            const engine::build::PieceDef& ma = mrow("m_a");
            const engine::build::PieceDef& mpane = mrow("m_pane");
            const engine::build::PieceDef& mshut = mrow("m_shut");
            const engine::build::PieceDef& mnone = mrow("m_none");
            const engine::build::MaterialDef& mw = mt.material(ma.material);
            // THE BOUNCE IS THE TIMBER'S, NOT THE PAINT'S. m_a is
            // painted white and made of wood: its albedo has to be
            // the wood's, or a coat of limewash would light the room.
            std::snprintf(buf, sizeof buf,
                          "27a the bounce is the material's, not the paint's: m_a is painted "
                          "#ffffff and made of %s, albedo %.3f %.3f %.3f (linear)",
                          mw.id.c_str(), double(mw.albedo[0]), double(mw.albedo[1]),
                          double(mw.albedo[2]));
            check(mw.id == "m_wood" && mw.albedo[0] > 0.1f && mw.albedo[0] < 0.25f &&
                  mw.albedo[1] < mw.albedo[0] && mw.albedo[2] < mw.albedo[1], buf);
            std::snprintf(buf, sizeof buf,
                          "27b a pane is a window by being GLASS: occludes_light %d where its "
                          "shape is a 2 x 2 wall; a shutter of the same glass overrides it to %d",
                          mpane.occludes_light ? 1 : 0, mshut.occludes_light ? 1 : 0);
            check(!mpane.occludes_light && !mpane.gi_occluder() && mshut.occludes_light, buf);
            std::snprintf(buf, sizeof buf,
                          "27c a row that names no material takes the first (%s), so a "
                          "pieces.json written before this means what it always meant",
                          mt.material(mnone.material).id.c_str());
            check(mnone.material == 0 && mt.material(mnone.material).id == "m_wood", buf);
            // A TYPO IS REFUSED, NOT DEFAULTED. Falling back to wood
            // would put a stone wall's bounce, its window bit and its
            // structural rule on the wrong axis, and all three are
            // invisible in a still.
            const char* bp = "build/build_test_badmat.json";
            if (FILE* bf = std::fopen(bp, "w")) {
                std::fprintf(bf, "%s",
                    "{\"materials\": [{\"id\": \"m_wood\"}],\n"
                    " \"pieces\": [{\"id\": \"m_x\", \"material\": \"m_stone\",\n"
                    "   \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12}}]}\n");
                std::fclose(bf);
            }
            engine::build::PieceTable bt;
            std::string berr;
            const bool bad = bt.load(bp, berr);
            std::snprintf(buf, sizeof buf,
                          "27d a material the table has not got is REFUSED, not defaulted: %s",
                          bad ? "it loaded" : berr.c_str());
            check(!bad && berr.find("m_stone") != std::string::npos, buf);
        }
        // AND THE SHIPPING TABLE, which is the only thing that catches
        // a typo in the data everybody plays.
        int no_mat = 0;
        for (int i = 0; i < g_pieces.size(); ++i)
            if (g_pieces[i].material < 0 || g_pieces[i].material >= g_pieces.materials())
                ++no_mat;
        std::snprintf(buf, sizeof buf,
                      "27e every shipping row names a material the table has: %d of %d out of "
                      "range, over %d materials",
                      no_mat, g_pieces.size(), g_pieces.materials());
        check(no_mat == 0 && g_pieces.materials() >= 1, buf);
        // AND THE OPENING (ADR-012 phase 4). A window is a wall with a
        // hole declared as numbers -- the mesh stays one box, because
        // the surface cache allots a tile per piece and BG_FACES is 6,
        // so a frame built of four boxes would have twenty-four faces
        // and no lightmap. The draw and the shadow pass cut it.
        {
            const char* op = "build/build_test_opening.json";
            if (FILE* of = std::fopen(op, "w")) {
                std::fprintf(of, "%s",
                    "{\"pieces\": [{\"id\": \"o_x\",\n"
                    "   \"shape\": {\"kind\": \"wall\", \"w\": 1.0, \"h\": 2.0, "
                    "\"thickness\": 0.12,\n"
                    "              \"opening\": {\"w\": 1.0, \"h\": 1.0}}}]}\n");
                std::fclose(of);
            }
            engine::build::PieceTable ot;
            std::string oerr;
            const bool oloaded = ot.load(op, oerr);
            std::snprintf(buf, sizeof buf,
                          "27f an opening as wide as its wall leaves no frame and is REFUSED: "
                          "%s", oloaded ? "it loaded" : oerr.c_str());
            check(!oloaded && oerr.find("frame") != std::string::npos, buf);

            const int wi = g_pieces.find("wood_window_1x2");
            if (wi < 0) {
                check(false, "27g the shipping table has no window");
            } else {
                const engine::build::PieceDef& wd = g_pieces[wi];
                // IT OCCLUDES, and that is the point: the frame is
                // timber. `occludes_light` false would take the WHOLE
                // module out of the GI, frame and all, which is what
                // a glazed pane wants and a hole in a wall does not --
                // 27i is where the frame's four boxes are measured.
                std::snprintf(buf, sizeof buf,
                              "27g the shipping window: a %.1f x %.1f m wall with a %.2f x "
                              "%.2f m hole (%.0f%% of the face), and it OCCLUDES "
                              "(occludes_light %d) because its frame is timber",
                              double(wd.w), double(wd.h), double(wd.opening[0]),
                              double(wd.opening[1]),
                              100.0 * double(wd.opening[0] * wd.opening[1] / (wd.w * wd.h)),
                              wd.occludes_light ? 1 : 0);
                check(wd.has_opening() && wd.occludes_light &&
                      wd.opening[0] < wd.w && wd.opening[1] < wd.h, buf);
            }
            // AND NOTHING ELSE HAS ONE. An opening is a discard in two
            // pixel shaders, so a row that grew one by accident would
            // put a hole through a wall and nothing would say so.
            int holed = 0;
            for (int i = 0; i < g_pieces.size(); ++i)
                if (g_pieces[i].has_opening() && g_pieces[i].id != "wood_window_1x2") ++holed;
            std::snprintf(buf, sizeof buf,
                          "27h no other shipping row has an opening: %d of %d", holed,
                          g_pieces.size());
            check(holed == 0, buf);
        }
        // AND THE FRAME OCCLUDES WHILE THE HOLE DOES NOT. A window
        // contributes FOUR boxes to the GI -- two jambs, a sill and a
        // lintel -- where every other piece contributes one, so the
        // timber blocks light and only the opening is open. Asserted
        // geometrically rather than on a nits reading: a point on the
        // piece's own plane at the middle of the hole must be inside
        // NO box, and one in the middle of a jamb must be inside one.
        {
            const int tw2 = g_pieces.find("wood_window_1x2");
            if (tw2 >= 0) {
                const engine::build::PieceDef& wd = g_pieces[tw2];
                const float wy = g_world.ground().height(820.0f, -300.0f);
                const float wq2[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                const float wp2[3] = {820.0f, wy + 1.5f, -300.0f};
                const uint32_t wid2 = g_structures.place(tw2, wp2, wq2, 0.0);
                engine::build::Structures::Box wb[32];
                const size_t wn = g_structures.boxes_near(wp2, 1.5f, 32, wb);
                size_t mine = 0;
                for (size_t i = 0; i < wn; ++i)
                    if (wb[i].id == wid2) ++mine;
                // FROM THE GI BOX'S OWN CENTRE, not the piece's
                // position: a wall's model origin is at its FOOT, so
                // `gi_c` is a metre up and a probe measured from the
                // placement lands in the sill.
                auto inside = [&](float dx, float dy) {
                    for (size_t i = 0; i < wn; ++i) {
                        if (wb[i].id != wid2) continue;
                        const float px = wp2[0] + wd.gi_c[0] + dx;
                        const float py = wp2[1] + wd.gi_c[1] + dy;
                        const float pz = wp2[2] + wd.gi_c[2];
                        if (std::fabs(px - wb[i].c[0]) <= wb[i].h[0] &&
                            std::fabs(py - wb[i].c[1]) <= wb[i].h[1] &&
                            std::fabs(pz - wb[i].c[2]) <= wb[i].h[2])
                            return true;
                    }
                    return false;
                };
                const bool hole = !inside(0.0f, 0.0f);
                const float jx2 = 0.5f * (0.5f * wd.w + 0.5f * wd.opening[0]);
                const bool jamb = inside(jx2, 0.0f);
                const float sy2 = 0.5f * (0.5f * wd.h + 0.5f * wd.opening[1]);
                const bool sill = inside(0.0f, -sy2);
                std::snprintf(buf, sizeof buf,
                              "27i a window is its FRAME: %zu boxes where every other piece "
                              "is 1; the middle of the hole is in none of them (%d), a jamb "
                              "is (%d) and so is the sill (%d)",
                              mine, hole ? 1 : 0, jamb ? 1 : 0, sill ? 1 : 0);
                check(mine == 4 && hole && jamb && sill, buf);
                if (wid2) g_structures.remove(wid2);
                build_world_changed();
            }
        }

    }

        // EVERY SHIPPING ROW, PRINTED. The assertion is on the kinds
        // that make a room: if the rule ever stopped tagging a wall, a
        // floor or a roof, a sealed hut would quietly open.
        std::fprintf(f, "  the shipping table:\n");
        int enclosing = 0, enclosing_out = 0, out = 0;
        std::string outs;
        for (int i = 0; i < g_pieces.size(); ++i) {
            const engine::build::PieceDef& d = g_pieces[i];
            const bool room = d.kind == engine::build::PieceKind::Wall ||
                              d.kind == engine::build::PieceKind::Floor ||
                              d.kind == engine::build::PieceKind::Roof45 ||
                              d.kind == engine::build::PieceKind::Stair;
            if (room) ++enclosing;
            if (!d.occludes) {
                ++out;
                if (room) ++enclosing_out;
                if (!outs.empty()) outs += ", ";
                outs += d.id;
            }
            std::fprintf(f, "    %-20s %7.3f m2  %s%s%s\n", d.id.c_str(), double(d.gi_section),
                         d.occludes ? "occludes" : "NOT an occluder",
                         d.occludes_set ? " (the row says so)" : "",
                         d.occludes_light ? "" : ", and passes light");
        }
        std::snprintf(buf, sizeof buf,
                      "24d every wall, floor and roof occludes (%d of %d rows; %d row%s left out "
                      "of the field: %s)",
                      enclosing - enclosing_out, enclosing, out, out == 1 ? "" : "s",
                      out ? outs.c_str() : "none");
        check(enclosing_out == 0, buf);
    }



    // --- 25. the surface cache, allocated and in the picture ---------------
    // docs/adr-012 PHASE 0. The light on a building is going to live on
    // the building's own surfaces -- a texel grid per face, in the
    // piece's own UV space -- because three attempts at a volume round
    // the pieces all failed the same way: a wall is 0.12 m and every
    // lattice tried was four to sixteen times coarser than it.
    //
    // PHASE 0 TRACES NOTHING. The atlas is filled with a constant, and
    // at 1.0 the sample multiplies the GI's sky-and-bounce term by one,
    // so the picture cannot move. What is being tested is therefore the
    // PLUMBING and the ALLOCATION, and the last part of this section is
    // the only thing that can tell a working cache from a deleted one:
    // move the fill off 1.0 and the picture has to follow.
    std::fprintf(f, "\n25. the surface cache (adr-012 phase 0)\n");
    {
        const engine::build::BuildLightmap& LM = g_renderer.build_lightmap();
        const UINT AW = engine::build::BuildLightmap::kW;
        const UINT AH = engine::build::BuildLightmap::kH;
        std::snprintf(buf, sizeof buf, "the atlas is ready: %u x %u, %.1f MB", AW, AH,
                      double(LM.bytes()) / 1048576.0);
        check(LM.ready(), buf);

        // --- 25a THE DERIVATION, OUT OF THE TABLE -----------------------
        // A face IS a quad of the mesh and its UV space comes out of the
        // same numbers, so a new row in pieces.json gets a lightmap with
        // nothing typed twice (ADR-009 decision 1b). Counted out of the
        // table rather than at one site, for the reason section 17 is:
        // what goes over a cap next is the next row anyone adds.
        int bad_faces = 0, over_cap = 0, too_wide = 0;
        int worst_face = 0, worst_tile = 0;
        std::string worst_face_id, worst_tile_id;
        long long used_all = 0, tile_all = 0;
        std::fprintf(f, "  the shipping table, at a %.2f m texel:\n",
                     double(engine::build::kLightmapTexel));
        for (int t = 0; t < g_pieces.size(); ++t) {
            const engine::build::PieceDef& d = g_pieces[t];
            const int quads = int(d.verts.size() / 4);
            // A piece of PARTS is lit through four or five faces -- a
            // gable's two sides, foot, tall end and top; a cap's or a
            // corner's two tops and two undersides -- and its rims take
            // the nearest of those (piece_table.cpp says why).
            const bool ok_quads = quads == 6 || (!d.gi_parts.empty() && quads >= 4 && quads <= 6);
            if (int(d.faces.size()) != quads || !ok_quads) ++bad_faces;
            for (const engine::build::Face& fa : d.faces) {
                for (int a = 0; a < 2; ++a) {
                    if (fa.n[a] < 1 || fa.n[a] > engine::build::kMaxFaceTexels) ++over_cap;
                    if (fa.n[a] > worst_face) { worst_face = fa.n[a]; worst_face_id = d.id; }
                }
            }
            if (UINT(d.lm_w) > AW || UINT(d.lm_h) > AH) ++too_wide;
            const int area = d.lm_w * d.lm_h;
            if (area > worst_tile) { worst_tile = area; worst_tile_id = d.id; }
            used_all += d.lm_texels;
            tile_all += area;
            std::fprintf(f, "    %-20s %d faces, tile %3d x %3d = %5d texels, %4d used (%.0f%%)\n",
                         d.id.c_str(), int(d.faces.size()), d.lm_w, d.lm_h, area, d.lm_texels,
                         area > 0 ? 100.0 * double(d.lm_texels) / double(area) : 0.0);
        }
        std::snprintf(buf, sizeof buf,
                      "25a every row's mesh is six quads and six faces -- four to six for a piece "
                      "of parts -- (%d row%s that is not)",
                      bad_faces, bad_faces == 1 ? "" : "s");
        check(bad_faces == 0, buf);
        std::snprintf(buf, sizeof buf,
                      "25a no face truncates: the widest is %d texels (%s) against the "
                      "kMaxFaceTexels %d the loader REFUSES past, and none is under one (%d bad)",
                      worst_face, worst_face_id.c_str(), engine::build::kMaxFaceTexels, over_cap);
        check(over_cap == 0 && worst_face <= engine::build::kMaxFaceTexels, buf);
        std::snprintf(buf, sizeof buf,
                      "25a the biggest tile is %d texels (%s) and every one fits the atlas "
                      "(%d too big); the packer wastes %.0f%% over the table",
                      worst_tile, worst_tile_id.c_str(), too_wide,
                      tile_all > 0 ? 100.0 * (1.0 - double(used_all) / double(tile_all)) : 0.0);
        check(too_wide == 0, buf);

        // --- 25b EVERY VERTEX'S UV IS INSIDE ITS OWN FACE ---------------
        // The one property the whole scheme rests on: a texel belongs to
        // ONE face, so a wall's two sides can never bleed into each
        // other. Clamped-centre, so u 0 lands on the first texel's
        // centre and u 1 on the last's -- a bilinear fetch then mixes
        // only this face's texels, with no dilation pass and no
        // dependence on what is in the gutter.
        int out_of_rect = 0, not_centred = 0, overlapping = 0;
        float worst_centre = 0.0f;
        for (int t = 0; t < g_pieces.size(); ++t) {
            const engine::build::PieceDef& d = g_pieces[t];
            for (size_t fi = 0; fi < d.faces.size(); ++fi) {
                const engine::build::Face& fa = d.faces[fi];
                for (int c = 0; c < 4; ++c) {
                    const engine::build::PieceDef::Vertex& v = d.verts[fi * 4 + size_t(c)];
                    for (int a = 0; a < 2; ++a) {
                        // Inside the rect's own texel CENTRES, which is
                        // stricter than inside the rect.
                        if (v.lm[a] < fa.o[a] + 0.5f - 1e-4f ||
                            v.lm[a] > fa.o[a] + float(fa.n[a]) - 0.5f + 1e-4f) ++out_of_rect;
                    }
                }
                // The ring's corners ARE the rect's corners: v0 the
                // first texel's centre, v2 the last's.
                const engine::build::PieceDef::Vertex& v0 = d.verts[fi * 4];
                const engine::build::PieceDef::Vertex& v2 = d.verts[fi * 4 + 2];
                for (int a = 0; a < 2; ++a) {
                    const float want0 = fa.o[a] + 0.5f;
                    const float want2 = fa.o[a] + float(fa.n[a]) - 0.5f;
                    worst_centre = (std::max)(worst_centre,
                                              (std::max)(std::fabs(v0.lm[a] - want0),
                                                         std::fabs(v2.lm[a] - want2)));
                    if (std::fabs(v0.lm[a] - want0) > 1e-4f ||
                        std::fabs(v2.lm[a] - want2) > 1e-4f) ++not_centred;
                }
                // And no two faces of one piece share a texel.
                for (size_t gj = 0; gj < fi; ++gj) {
                    const engine::build::Face& fb = d.faces[gj];
                    bool hit = true;
                    for (int a = 0; a < 2; ++a)
                        if (fa.o[a] + float(fa.n[a]) <= fb.o[a] ||
                            fb.o[a] + float(fb.n[a]) <= fa.o[a]) hit = false;
                    if (hit) ++overlapping;
                }
            }
        }
        std::snprintf(buf, sizeof buf,
                      "25b every vertex's uv is inside its own face's texels (%d out), the "
                      "corners on the first and last centres to %.5f texels (%d off), and no "
                      "two faces of a piece share a texel (%d overlap)",
                      out_of_rect, double(worst_centre), not_centred, overlapping);
        check(out_of_rect == 0 && not_centred == 0 && overlapping == 0, buf);

        // --- 25c WHAT IS BUILT HAS ITS OWN TILE, AND GETS IT BACK -------
        auto rects_disjoint = [&](std::string& why) {
            std::vector<std::pair<std::pair<int, int>, std::pair<int, int> > > rs;
            for (const engine::build::Placed& q : g_structures.pieces()) {
                const float o = LM.origin_of(q.id);
                if (o < 0.0f) continue;
                const int ox = int(o) % int(AW), oy = int(o) / int(AW);
                const engine::build::PieceDef& d = g_pieces[int(q.type)];
                rs.push_back(std::make_pair(std::make_pair(ox, oy),
                                            std::make_pair(d.lm_w, d.lm_h)));
            }
            for (size_t i = 0; i < rs.size(); ++i)
                for (size_t j = 0; j < i; ++j) {
                    const bool sep = rs[i].first.first + rs[i].second.first <= rs[j].first.first ||
                                     rs[j].first.first + rs[j].second.first <= rs[i].first.first ||
                                     rs[i].first.second + rs[i].second.second <= rs[j].first.second ||
                                     rs[j].first.second + rs[j].second.second <= rs[i].first.second;
                    if (!sep) {
                        char w[160];
                        std::snprintf(w, sizeof w, "tiles at (%d, %d) and (%d, %d) overlap",
                                      rs[i].first.first, rs[i].first.second,
                                      rs[j].first.first, rs[j].first.second);
                        why = w;
                        return false;
                    }
                }
            return true;
        };
        g_renderer.build_lightmap_sync(g_structures);
        {
            std::string why = "none overlap";
            const bool ok = rects_disjoint(why);
            size_t have = 0;
            for (const engine::build::Placed& q : g_structures.pieces())
                if (LM.origin_of(q.id) >= 0.0f) ++have;
            std::snprintf(buf, sizeof buf,
                          "25c all %zu placed pieces have a tile of their own in %zu bands, "
                          "%u of %u rows, and no two tiles overlap (%s)",
                          have, LM.bands(), LM.rows_used(), AH, why.c_str());
            check(ok && have == g_structures.pieces().size() && LM.overflow() == 0, buf);
        }
        {
            // A REMOVED PIECE GIVES ITS TILE BACK. Without the sweep the
            // atlas would fill up with the walls of a house knocked down
            // an hour ago and a real build would overflow for nothing.
            const engine::build::Placed last = g_structures.pieces().back();
            const float was = LM.origin_of(last.id);
            const size_t before = LM.allocated(), rows_before = LM.rows_used();
            g_structures.remove(last.id);
            g_renderer.build_lightmap_sync(g_structures);
            const size_t mid = LM.allocated();
            float p2[3];
            for (int k = 0; k < 3; ++k) p2[k] = last.pos[k];
            const uint32_t again = g_structures.place(int(last.type), p2, last.rot, 0.0);
            g_renderer.build_lightmap_sync(g_structures);
            const float now = LM.origin_of(again);
            std::snprintf(buf, sizeof buf,
                          "25c a removed piece hands its tile back and the next of its type "
                          "takes it: %zu -> %zu -> %zu tiles, origin %.0f -> %.0f, and no band "
                          "was cut for it (%u rows both)",
                          before, mid, LM.allocated(), double(was), double(now), LM.rows_used());
            check(mid == before - 1 && LM.allocated() == before && now == was &&
                  LM.rows_used() == rows_before, buf);
        }

        // --- 25d THE CAPACITY AT 10,000 PIECES --------------------------
        // "A few hundred to 10,000 instanced pieces" is the constraint
        // the whole design is shaped by, and the texel density is the
        // open question ADR-012 left phase 0 to settle (25 cm was a
        // guess made to size the memory, not a decision). The answer is
        // arithmetic off an empty atlas: a band is the full width and
        // one tile tall, so a type holds (kH / tile_h) x (kW / tile_w).
        {
            size_t worst = size_t(-1);
            std::string worst_id;
            std::fprintf(f, "  what the atlas holds, per type, from empty:\n");
            for (int t = 0; t < g_pieces.size(); ++t) {
                const engine::build::PieceDef& d = g_pieces[t];
                const size_t per = size_t(AH / UINT((std::max)(1, d.lm_h))) *
                                   size_t(AW / UINT((std::max)(1, d.lm_w)));
                std::fprintf(f, "    %-20s %6zu pieces (%.1f MB if it held that many)\n",
                             d.id.c_str(), per,
                             double(per) * double(d.lm_w * d.lm_h) * 8.0 / 1048576.0);
                if (per < worst) { worst = per; worst_id = d.id; }
            }
            std::snprintf(buf, sizeof buf,
                          "25d the atlas holds at least 10,000 of EVERY type: the worst is "
                          "%zu (%s), in %.1f MB",
                          worst, worst_id.c_str(), double(LM.bytes()) / 1048576.0);
            check(worst >= 10000, buf);
        }

        // --- 25e PAST THE END IT REPORTS, IT DOES NOT TRUNCATE ----------
        // A silent cap in this layer has been wrong three times out of
        // three (ADR-010 decision 12), and a tile handed out twice is a
        // lighting fault that reads as a shading one. So the allocator
        // is driven PAST the atlas, over a piece map of its own so that
        // nothing else in the engine is told about fourteen thousand
        // walls, and what comes back has to be a count.
        {
            int tbig = 0;
            for (int t = 1; t < g_pieces.size(); ++t)
                if (g_pieces[t].lm_w * g_pieces[t].lm_h >
                    g_pieces[tbig].lm_w * g_pieces[tbig].lm_h) tbig = t;
            const engine::build::PieceDef& db = g_pieces[tbig];
            const size_t cap = size_t(AH / UINT((std::max)(1, db.lm_h))) *
                               size_t(AW / UINT((std::max)(1, db.lm_w)));
            engine::build::Structures bulk;
            bulk.init(&g_pieces, nullptr);
            const size_t want = cap + 256;
            const float q1[4] = {0, 0, 0, 1};
            const int side = int(std::sqrt(double(want))) + 1;
            for (size_t i = 0; i < want; ++i) {
                // Eight metres apart, so each lands in a build cell of
                // its own and `touching` finds nothing to walk.
                const float bp[3] = {float(int(i) % side) * 8.0f, 0.0f,
                                     float(int(i) / side) * 8.0f};
                bulk.place(tbig, bp, q1, 0.0);
            }
            g_renderer.build_lightmap_sync(bulk);
            const size_t got = LM.allocated(), over = LM.overflow();
            // No two of the tiles it DID hand out may overlap, which is
            // the thing a quietly-wrapping allocator would get wrong.
            std::vector<uint32_t> os;
            os.reserve(got);
            for (const engine::build::Placed& q : bulk.pieces()) {
                const float o = LM.origin_of(q.id);
                if (o >= 0.0f) os.push_back(uint32_t(o));
            }
            std::sort(os.begin(), os.end());
            const bool unique = std::adjacent_find(os.begin(), os.end()) == os.end();
            std::snprintf(buf, sizeof buf,
                          "25e %zu x %s is past the atlas: %zu got a tile, %zu are COUNTED as "
                          "having no room (never truncated, never shared -- %zu distinct "
                          "origins), and the two add up",
                          want, db.id.c_str(), got, over, os.size());
            check(over > 0 && got + over == want && unique && os.size() == got, buf);
            // And the real map back, so nothing after this reads an
            // allocation describing fourteen thousand test walls.
            g_renderer.build_lightmap_sync(g_structures);
            size_t back = 0;
            for (const engine::build::Placed& q : g_structures.pieces())
                if (LM.origin_of(q.id) >= 0.0f) ++back;
            std::snprintf(buf, sizeof buf,
                          "25e and the real build comes back whole: %zu of %zu pieces have a "
                          "tile again, %zu with no room",
                          back, g_structures.pieces().size(), LM.overflow());
            check(back == g_structures.pieces().size() && LM.overflow() == 0, buf);
        }

        // --- 25f IT IS IN THE PICTURE, AND AT 1.0 IT CHANGES NOTHING ----
        // The whole of phase 0's claim, in two comparisons from one
        // camera. At the flat 1.0 the still must be the SAME IMAGE as
        // the one taken with the cache not read at all -- that is what
        // "proves the plumbing without moving the picture" means, and it
        // is an exact equality rather than a tolerance because 1.0 is
        // exact in R11G11B10 and the multiply is by one. Then the fill
        // is moved and the picture has to follow: without that second
        // half this section would pass with the sample deleted, which
        // is the failure --particle-burst was taught by (a guard that
        // proved the layer and nothing that uses it).
        {
            const bool had_taa = g_renderer.taa();
            const bool had_tr = g_renderer.trees_on();
            const bool had_fo = g_renderer.foliage_on();
            const float had_ev = g_renderer.ev100_fixed();
            g_renderer.set_taa(false);
            g_renderer.set_trees(false);
            g_renderer.set_foliage(false);
            // THE TRACE OFF: this is phase 0's property, which is about
            // the PLUMBING -- a texel the trace has not reached holds
            // the flat fill, and at 1.0 that must be the identity. With
            // the trace on every texel holds its own answer and the
            // question is a different one (section 26).
            g_renderer.set_build_trace(false);
            RECT cr5;
            GetClientRect(hwnd, &cr5);
            const float vw5 = float(cr5.right - cr5.left), vh5 = float(cr5.bottom - cr5.top);
            engine::Camera lc = g_camera;
            lc.x = hx - 7.0f;
            lc.y = hy + 2.6f;
            lc.z = hz;
            lc.yaw = std::atan2(1.0f, 0.0f);
            lc.pitch = -0.12f;
            engine::ViewConstants lv = {};
            fill_view(lc, vw5, vh5, 0.0f, lv);
            std::string le;
            // READ THE AMBIENT TARGET ALONE (--post-debug 7), at a
            // FIXED exposure. Both halves are the point.
            //
            // Fixed, or a quarter of the ambient moves the meter and
            // this measures the meter. And the ambient target, because
            // the cache scales the SKY AND BOUNCE and nothing else:
            // against the finished frame a shaded wall of this hut is
            // almost all haze (its own light is a couple of per cent of
            // the pixel) and a sunlit one is almost all sun, so a
            // quarter of the ambient moved 1,307 pixels over 8 levels
            // against a drift floor of 1,881 -- a measurement that
            // would have passed with the sample deleted. The ambient
            // target is where the cache's whole contribution is, and on
            // it the same mutation is a factor of four. CLAUDE.md's own
            // rule, learned the same way: look at the ambient target
            // before concluding anything about a dark region.
            g_renderer.set_post_debug(7.0f);
            g_renderer.set_ev100_fixed(13.5f);
            // AND NO CLOUDS, as 31c holds them off. A capture renders until
            // the cache's queue drains, so toggling the cache -- which
            // requeues every piece -- changes how many frames the next
            // still runs, and the clouds' jittered quarter-resolution
            // history lands a few levels differently in the SKY: 28 pixels
            // at 5 levels against this check's 2, the day 14c and 14d
            // started placing pieces just before it. Nothing about a piece.
            const bool had_cl5 = g_renderer.clouds();
            g_renderer.set_clouds(false);
            // AND NO SEA (2026-12-18). The waves run on the clock between
            // captures, and since the spawn moved (v48) and v49's ground
            // round the pad, the far coast is in this view: six pixels
            // along the shoreline -- an edge moving a pixel, swapped in
            // pairs, up to 13 levels -- failed this check with the hut
            // exact. Held off, the pair agree to a level. The drift floor
            // below (the throwaway first still against the next) still
            // reads ~60 pixels on a far hill's silhouette at the frame's
            // right edge: a first-still effect, not the sea, and not
            // asserted.
            const bool had_sea5 = g_renderer.water();
            g_renderer.set_water(false);
            // AND NO NEAR FIELD, for the same reason and a bigger one.
            // This section stands on the pad level_pad DIGS, and the cut
            // leaves a steep bank behind the hut whose probes sit under
            // the top surface, so they are TRACED -- with fresh random
            // jitter every update, by design -- and each still settles to
            // its own noise. Two identical captures differed on 7,098
            // pixels over 8 levels (worst 29), all on that bank, and the
            // on/off pair by 14 levels there, which failed this check
            // from the day the pad was dug; the hut itself moved by none.
            // --no-near-field and BIOMES_BUILD_PAD=0 each took the floor
            // to 0. The surface cache is what is being measured here, and
            // the near field is not part of it.
            const bool had_nf5 = g_renderer.near_field_on();
            g_renderer.set_near_field(false);
            // A THROWAWAY FIRST: a capture renders sixteen warm-up
            // frames and the near field, the heightfield GI and the
            // canopy map carry state across them, so the first still
            // from a fresh camera is not one the next three can be
            // compared against. A against it is the drift floor.
            bool shot5 = g_renderer.capture(lv, "build/build_lm_warm.bmp", le);
            shot5 = g_renderer.capture(lv, "build/build_lm_on.bmp", le) && shot5;
            g_renderer.set_build_lightmap(false);
            shot5 = g_renderer.capture(lv, "build/build_lm_off.bmp", le) && shot5;
            g_renderer.set_build_lightmap(true);
            g_renderer.set_build_lightmap_fill(0.25f);
            shot5 = g_renderer.capture(lv, "build/build_lm_quarter.bmp", le) && shot5;
            g_renderer.set_build_lightmap_fill(1.0f);
            g_renderer.set_build_trace(true);
            g_renderer.set_post_debug(0.0f);
            g_renderer.set_clouds(had_cl5);
            g_renderer.set_water(had_sea5);
            g_renderer.set_near_field(had_nf5);
            g_renderer.set_taa(had_taa);
            g_renderer.set_trees(had_tr);
            g_renderer.set_foliage(had_fo);
            g_renderer.set_ev100_fixed(had_ev);

            auto slurp5 = [](const char* pth, std::vector<unsigned char>& out) {
                FILE* b = std::fopen(pth, "rb");
                if (!b) return false;
                std::fseek(b, 0, SEEK_END);
                const long n = std::ftell(b);
                std::fseek(b, 54, SEEK_SET);
                if (n <= 54) { std::fclose(b); return false; }
                out.resize(size_t(n - 54));
                const size_t got = std::fread(out.data(), 1, out.size(), b);
                std::fclose(b);
                return got == out.size();
            };
            std::vector<unsigned char> W, A, B, C;
            const bool read5 = shot5 && slurp5("build/build_lm_warm.bmp", W) &&
                               slurp5("build/build_lm_on.bmp", A) &&
                               slurp5("build/build_lm_off.bmp", B) &&
                               slurp5("build/build_lm_quarter.bmp", C) &&
                               A.size() == B.size() && A.size() == C.size() &&
                               A.size() == W.size();
            int same_off = 0, over_off = 0, moved = 0, worst_off = 0, drift = 0, worst_drift = 0;
            if (read5) {
                for (size_t i = 0; i < A.size(); i += 3) {
                    int d0 = 0, d1 = 0, d2 = 0;
                    for (int k = 0; k < 3; ++k) {
                        d0 = (std::max)(d0, std::abs(int(A[i + k]) - int(W[i + k])));
                        d1 = (std::max)(d1, std::abs(int(A[i + k]) - int(B[i + k])));
                        d2 = (std::max)(d2, std::abs(int(A[i + k]) - int(C[i + k])));
                    }
                    if (d0 > 8) { ++drift; worst_drift = (std::max)(worst_drift, d0); }
                    if (d1 == 0) ++same_off; else worst_off = (std::max)(worst_off, d1);
                    if (d1 > 2) ++over_off;
                    if (d2 > 8) ++moved;
                }
            }
            std::fprintf(f, "  drift floor: %d pixels move over 8 levels between two "
                            "IDENTICAL captures (worst %d)\n", drift, worst_drift);
            const int px5 = read5 ? int(A.size() / 3) : 0;
            // AT THE FLAT 1.0 NOTHING MOVES, which is the whole of
            // what phase 0 claims. Not bit for bit: a multiply by one
            // is exact in float, but FXC does not generate the same
            // instructions either side of it and the last bit shows
            // through AgX as a level or two. So the claim is "within
            // the multiply's own rounding", with the drift floor above
            // (0 here, with the clouds and the near field held off)
            // saying the comparison itself is exact.
            std::snprintf(buf, sizeof buf,
                          "25f at the flat 1.0 the cache changes nothing: %d of %d pixels are "
                          "bit-identical to the same scene with it not read, %d differ by more "
                          "than 2 levels and none by more than %d -- a multiply by one, rounded",
                          same_off, px5, over_off, worst_off);
            // A stray pixel is a rounding on a dark edge (one of 921,600 went by 3 at
            // v54); a cache that is not 1 moves the whole hut (2% off: tens of thousands).
            check(read5 && px5 > 0 && over_off <= 10 && worst_off <= 8, buf);
            std::snprintf(buf, sizeof buf,
                          "25f and every piece really is drawn through it: at a fill of 0.25, "
                          "%d pixels move more than 8 levels (%.1f%% of the frame -- the hut "
                          "and the walls round it, against a drift floor of %d)",
                          moved, px5 > 0 ? 100.0 * double(moved) / double(px5) : 0.0, drift);
            check(moved > 20000 && moved > 20 * drift, buf);
        }
    }


    // --- 26. the trace: a room lights itself (adr-012 phase 1) -------------
    // Phase 0 proved the plumbing; this is the thing the plumbing was
    // for. A texel holds THE COSINE-WEIGHTED SHARE OF THE OUTSIDE ITS
    // OWN FACE CAN SEE, traced against the pieces' own oriented boxes --
    // so the inside of a room goes dark and the outside of the same
    // wall does not, which is the one sentence three attempts at a
    // volume could never say (a 0.5 m cell holds both faces of a 0.12 m
    // wall and has to pick one).
    //
    // It is measured on the AMBIENT TARGET, for 25f's reason: the cache
    // scales the sky and the bounce and nothing else, and against the
    // finished frame a shaded wall is mostly haze and a sunlit one
    // mostly sun.
    std::fprintf(f, "\n26. the trace -- a room lights itself (adr-012 phase 1)\n");
    {
        const engine::build::BuildLightmap& LM = g_renderer.build_lightmap();
        // --- 26a THE QUEUE DRAINS ---------------------------------------
        // The scalar is purely geometric, so a texel is traced once and
        // only a placement can make it stale: there is no per-frame
        // refresh to hide a queue that never empties.
        for (int i = 0; i < 400 && LM.dirty() > 0; ++i) frame(0.0f);
        // AND WHAT A DRAIN COSTS, from a standing start: every piece
        // requeued and the frames counted. The settle is bounded by
        // kJobsPerFrame rather than by the work -- 10,000 pieces is 157
        // frames whatever they are -- so what this says is what one
        // batch costs, which is the number that scales.
        {
            // WHAT A TRACE COSTS, as a frame that does one against a
            // frame that does not. The settle is bounded by
            // kJobsPerFrame rather than by the work -- 10,000 pieces is
            // 157 frames whatever they hold -- so the number that
            // scales is what ONE BATCH costs, and the steady cost is
            // zero by construction: an empty queue dispatches nothing.
            //
            // VSYNC OFF FOR IT: --build-test runs with it on, and at
            // 60 Hz a frame is 16.7 ms whatever it does, so the first
            // version of this measurement read 16.69 ms busy against
            // 16.99 idle and could not have seen anything.
            //
            // IN BLOCKS, A B A B, and long ones. Two earlier versions
            // of this measurement were wrong in two different ways and
            // both are worth keeping: forty idle frames followed by
            // forty busy ones had the BUSY half come out faster,
            // because the scene was still settling from the captures
            // above; and alternating frame by frame had it come out
            // faster again, because with vsync off and two frames in
            // flight the wall time of a frame alternates with the
            // swapchain's own back-pressure and the parity of the
            // interleave lands exactly on it.
            LARGE_INTEGER qf, q0, q1;
            QueryPerformanceFrequency(&qf);
            const int kN6 = 150;
            for (int i = 0; i < 60; ++i) frame(0.0f);
            double idle = 0.0, busy = 0.0;
            for (int block = 0; block < 4; ++block) {
                const bool trace_this = (block & 1) != 0;
                QueryPerformanceCounter(&q0);
                for (int i = 0; i < kN6; ++i) {
                    if (trace_this) {
                        g_renderer.set_build_trace(false);
                        g_renderer.set_build_trace(true);
                    }
                    frame(0.0f);
                }
                QueryPerformanceCounter(&q1);
                const double ms = 1000.0 * double(q1.QuadPart - q0.QuadPart) /
                                  double(qf.QuadPart) / double(kN6);
                if (trace_this) busy += ms; else idle += ms;
            }
            idle *= 0.5;
            busy *= 0.5;
            for (int i = 0; i < 400 && LM.dirty() > 0; ++i) frame(0.0f);
            std::fprintf(f, "  what a batch costs: %.2f ms a frame against %.2f idle, "
                            "refilling the whole atlas AND retracing all %zu pieces -- an "
                            "upper bound, since a real retrace refills nothing (%zu boxes in "
                            "the last batch, %u pieces a frame, and no dispatch at all when "
                            "the queue is empty)\n",
                         busy, idle, g_structures.pieces().size(), LM.last_boxes(),
                         engine::build::BuildLightmap::kJobsPerFrame);
        }
        std::snprintf(buf, sizeof buf,
                      "26a every piece is traced and the queue drains: %zu traced against "
                      "%zu placed, %zu still waiting, %zu boxes in the tree with %zu over "
                      "its %zu cap",
                      LM.traced(), g_structures.pieces().size(), LM.dirty(), LM.last_boxes(),
                      LM.box_capped(), engine::build::BuildBvh::kMaxBoxes);
        check(LM.dirty() == 0 && LM.traced() >= g_structures.pieces().size() &&
              LM.box_capped() == 0, buf);

        // --- 26b INSIDE GOES DARK, OUTSIDE DOES NOT ---------------------
        const bool had_taa6 = g_renderer.taa();
        const bool had_tr6 = g_renderer.trees_on();
        const bool had_fo6 = g_renderer.foliage_on();
        const bool had_fg6 = g_world.forage_on();
        const bool had_rk6 = g_world.rocks_on();
        const float had_ev6 = g_renderer.ev100_fixed();
        g_renderer.set_taa(false);
        g_renderer.set_trees(false);
        g_renderer.set_foliage(false);
        // And the rocks and forage: on v51's seed 0 a boulder stands
        // inside the hut, lit as open ground (placed rocks do not read
        // the surface cache, as terrain in a room does not: gaps.md),
        // and took the room's ratio from 2.1x to 1.86x. What is measured
        // here is the PIECES' light.
        g_world.set_forage(false);
        g_world.set_rocks(false);
        g_renderer.set_post_debug(7.0f);
        // The exposure does NOT reach this measurement and setting it is
        // very nearly a no-op here: post_debug 7 writes sqrt(ambient)/16
        // straight out, with no exposure in it at all. That was worth
        // finding out the hard way -- the un-cached image reads a mean of
        // 244 of 255 and looked like clipping, so the obvious fix was to
        // pin the exposure to the site; it moved the number by nothing,
        // because there is no exposure to move.
        //
        // What the sqrt DOES mean is that the ratio below is in
        // sqrt-space: the check's "half" is a QUARTER of the light, and
        // 1.8x in this view is 3.25x in nits. See the report.
        g_renderer.set_ev100_fixed(13.5f);
        // The sky one colour from everywhere: this measures the CACHE's
        // share, and a wall lit by the side of the sky it faces moves the
        // ratio with the cache unchanged.
        const float had_sf6 = g_renderer.sky_facing();
        g_renderer.set_sky_facing(0.0f);
        RECT cr6;
        GetClientRect(hwnd, &cr6);
        const float vw6 = float(cr6.right - cr6.left), vh6 = float(cr6.bottom - cr6.top);
        auto shoot6 = [&](const engine::Camera& c, const char* path) {
            engine::ViewConstants v6 = {};
            fill_view(c, vw6, vh6, 0.0f, v6);
            std::string e6;
            return g_renderer.capture(v6, path, e6);
        };
        auto slurp6 = [](const char* pth, std::vector<unsigned char>& out) {
            FILE* b = std::fopen(pth, "rb");
            if (!b) return false;
            std::fseek(b, 0, SEEK_END);
            const long n = std::ftell(b);
            std::fseek(b, 54, SEEK_SET);
            if (n <= 54) { std::fclose(b); return false; }
            out.resize(size_t(n - 54));
            const size_t got = std::fread(out.data(), 1, out.size(), b);
            std::fclose(b);
            return got == out.size();
        };
        auto mean6 = [](const std::vector<unsigned char>& v) {
            double a = 0.0;
            for (size_t i = 0; i < v.size(); ++i) a += double(v[i]);
            return v.empty() ? 0.0 : a / double(v.size());
        };
        // The ambient view is the SQUARE ROOT of the light: the light itself.
        auto light6 = [](const std::vector<unsigned char>& v) {
            double a = 0.0;
            for (size_t i = 0; i < v.size(); ++i) a += double(v[i]) * double(v[i]);
            return v.empty() ? 0.0 : a / double(v.size()) / (255.0 * 255.0);
        };
        // INSIDE the hut, looking at the wall opposite its doorway, and
        // then the OUTSIDE of that same wall from the meadow. One trace
        // has to move the first and leave the second where it was.
        engine::Camera in6 = g_camera;
        in6.x = hx; in6.y = hy + 1.0f; in6.z = hz;
        in6.yaw = std::atan2(1.0f, 0.0f);
        in6.pitch = 0.0f;
        engine::Camera out6 = g_camera;
        out6.x = hx + 9.0f; out6.y = hy + 1.6f; out6.z = hz;
        out6.yaw = std::atan2(-1.0f, 0.0f);
        out6.pitch = -0.05f;
        bool shot6 = shoot6(in6, "build/build_lm_room_warm.bmp");
        shot6 = shoot6(in6, "build/build_lm_room.bmp") && shot6;
        shot6 = shoot6(in6, "build/build_lm_room2.bmp") && shot6;
        shot6 = shoot6(out6, "build/build_lm_out.bmp") && shot6;
        g_renderer.set_build_trace(false);
        for (int i = 0; i < 60 && LM.dirty() > 0; ++i) frame(0.0f);
        shot6 = shoot6(in6, "build/build_lm_room_flat.bmp") && shot6;
        shot6 = shoot6(out6, "build/build_lm_out_flat.bmp") && shot6;
        g_renderer.set_build_trace(true);
        for (int i = 0; i < 400 && LM.dirty() > 0; ++i) frame(0.0f);
        g_renderer.set_post_debug(0.0f);
        g_renderer.set_taa(had_taa6);
        g_renderer.set_trees(had_tr6);
        g_renderer.set_foliage(had_fo6);
        g_world.set_forage(had_fg6);
        g_world.set_rocks(had_rk6);
        g_renderer.set_ev100_fixed(had_ev6);
        g_renderer.set_sky_facing(had_sf6);

        std::vector<unsigned char> RW, R1, R2, RF, O1, OF;
        const bool read6 = shot6 && slurp6("build/build_lm_room_warm.bmp", RW) &&
                           slurp6("build/build_lm_room.bmp", R1) &&
                           slurp6("build/build_lm_room2.bmp", R2) &&
                           slurp6("build/build_lm_room_flat.bmp", RF) &&
                           slurp6("build/build_lm_out.bmp", O1) &&
                           slurp6("build/build_lm_out_flat.bmp", OF) &&
                           R1.size() == RF.size() && O1.size() == OF.size() &&
                           R1.size() == R2.size();
        const double in_on = read6 ? mean6(R1) : 0.0, in_off = read6 ? mean6(RF) : 0.0;
        const double out_on = read6 ? mean6(O1) : 0.0, out_off = read6 ? mean6(OF) : 0.0;
        std::snprintf(buf, sizeof buf,
                      "26b the inside of the room darkens: it keeps %.0f%% of the light it gets "
                      "without the trace (the ambient view means %.1f against %.1f)",
                      read6 ? 100.0 * light6(R1) / (std::max)(light6(RF), 1e-6) : 0.0, in_on, in_off);
        // Under half. The room has a doorway, so how much under is the site's; the sealed
        // one's ratio is --leak-test's.
        check(read6 && in_off > 8.0 && light6(R1) < 0.5 * light6(RF), buf);
        // THE SAME WALL FROM OUTSIDE. This is the assertion a volume
        // could not pass at any pitch: the far face of a 12 cm wall is
        // in the same cell as the near one, so darkening a room darkened
        // its outside with it.
        std::snprintf(buf, sizeof buf,
                      "26b and the OUTSIDE of the same wall does not: %.1f against %.1f "
                      "(%.1f%% apart), which no 0.5 m lattice can say",
                      out_on, out_off,
                      out_off > 0.0 ? 100.0 * std::fabs(out_on - out_off) / out_off : 0.0);
        check(read6 && out_off > 8.0 && std::fabs(out_on - out_off) < 0.1 * out_off, buf);

        // --- 26c NOTHING IS TEMPORAL ------------------------------------
        // The scalar is geometric, so once the queue is empty the atlas
        // is a constant and two captures of one camera are the same
        // image. There is no accumulator, no history and no ray-set turn
        // -- which is what the volume this replaces had to have, and
        // what --shake was going to be pointed at.
        int moved6 = 0, worst6 = 0;
        if (read6)
            for (size_t i = 0; i < R1.size(); ++i) {
                const int d = std::abs(int(R1[i]) - int(R2[i]));
                if (d > 0) { ++moved6; worst6 = (std::max)(worst6, d); }
            }
        std::snprintf(buf, sizeof buf,
                      "26c the settled cache does not shimmer: two captures of one camera "
                      "differ on %d of %zu channels (worst %d levels)",
                      moved6, R1.size(), worst6);
        check(read6 && moved6 == 0, buf);
        (void)RW;
    }
    // 29. WHAT FALLS OFF THE END OF THE DRAW LIST IS AN OCCLUDER
    // (ADR-012). kMaxDrawn truncated with a bare `continue` and
    // said nothing -- and since a piece out of the camera's
    // frustum became a CASTER rather than nothing, an instance
    // that does not fit is a wall missing from every cascade and
    // every light face: sun through it, with no guard that reads
    // a SURFACE able to see it, which is exactly how the culling
    // bug of 2026-12-04 hid for the whole of phase 2.
    //
    // Placing 16,384 pieces to prove a counter fires is not a
    // test anybody runs, so the effective cap is a runtime value
    // and this drives the REAL renderer past a small one.
    {
        std::fprintf(f, "\n29. the draw list's own cap is not silent\n");
        const int t29 = g_pieces.find("wood_wall_2x2");
        engine::build::BuildRenderer& br = g_renderer.builds();
        const UINT cap_was = br.max_drawn();
        g_structures.clear();
        const float qx = g_feet[0] + 30.0f, qz = g_feet[2];
        const float qy = g_world.ground().height(qx, qz);
        const float q29[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        for (int i = 0; i < 8 && t29 >= 0; ++i) {
            const float pp[3] = {qx + float(i) * 2.0f, qy, qz};
            g_structures.place(uint32_t(t29), pp, q29, 0.0);
        }
        g_renderer.set_structures(&g_structures);
        build_world_changed();
        engine::Camera c29 = g_camera;
        c29.x = qx - 10.0f; c29.y = qy + 2.0f; c29.z = qz;
        c29.yaw = std::atan2(qx - c29.x, qz - c29.z);
        c29.pitch = 0.0f;
        engine::ViewConstants v29 = {};
        fill_view(c29, g_res_w, g_res_h, 0.0f, v29);
        g_renderer.step_offscreen(v29);
        const size_t inst_all = br.instances(), drop_all = br.dropped();
        std::snprintf(buf, sizeof buf,
                      "29a with room for every piece nothing is dropped: %zu instances "
                      "of %u, %zu dropped",
                      inst_all, cap_was, drop_all);
        check(inst_all >= 8 && drop_all == 0, buf);

        const UINT tight = UINT(inst_all / 2);
        br.set_max_drawn(tight);
        g_renderer.step_offscreen(v29);
        const size_t inst_cut = br.instances(), drop_cut = br.dropped();
        br.set_max_drawn(cap_was);
        g_renderer.step_offscreen(v29);
        std::snprintf(buf, sizeof buf,
                      "29b and past it the overflow is COUNTED, not swallowed: cap %u, "
                      "%zu instances and %zu in range with no room, %zu + %zu against %zu",
                      tight, inst_cut, drop_cut, inst_cut, drop_cut, inst_all);
        check(inst_cut <= tight && drop_cut > 0 && inst_cut + drop_cut == inst_all, buf);
        std::snprintf(buf, sizeof buf,
                      "29c and the cap put back restores the list: %zu instances, %zu dropped",
                      br.instances(), br.dropped());
        check(br.instances() == inst_all && br.dropped() == 0, buf);
        g_structures.clear();
        build_world_changed();
    }

    // 30. THE BVH (engine/build/build_bvh.h). Every ray the surface
    // cache casts, and every one the CPU casts for the air and for a
    // body, goes through one tree over every GI box in the world. A
    // tree is only worth anything if it finds what a brute force scan
    // finds, so that is what this asserts -- over a REAL build, with
    // rays from inside it and from outside, and with the hit, the slab
    // it came in through and the distance all compared.
    {
        std::fprintf(f, "\n30. the BVH over every GI box\n");
        const int t30 = g_pieces.find("wood_wall_2x2");
        const int f30 = g_pieces.find("wood_floor_2x2");
        const int w30 = g_pieces.find("wood_window_1x2");
        const float bx30 = site[0] + 140.0f, bz30 = site[2];
        std::vector<uint32_t> made30;
        if (t30 < 0 || f30 < 0) {
            check(false, "30 the piece types exist");
        } else {
            // A LITTLE TOWN: four rooms, a window in one of them (four
            // boxes from one piece) and pieces at 22.5 degrees, so the
            // tree holds turned boxes, overlapping boxes and a piece
            // whose parts are not its module.
            auto yq30 = [](float deg, float out[4]) {
                const float r = deg * 3.14159265f / 180.0f;
                out[0] = 0.0f; out[1] = std::sin(r * 0.5f); out[2] = 0.0f; out[3] = std::cos(r * 0.5f);
            };
            for (int rm = 0; rm < 4; ++rm) {
                const float cx = bx30 + float(rm % 2) * 6.0f, cz = bz30 + float(rm / 2) * 6.0f;
                const float gy = gnd(cx, cz);
                float qa[4], qb[4];
                yq30(rm == 3 ? 22.5f : 0.0f, qa);
                yq30(rm == 3 ? 112.5f : 90.0f, qb);
                for (int i = 0; i < 4; ++i) {
                    const float pp[3] = {cx + ((i & 1) ? 1.0f : -1.0f), gy,
                                         cz + ((i & 2) ? 1.0f : -1.0f)};
                    made30.push_back(g_structures.place(f30, pp, qa, 0.0));
                }
                for (int course = 0; course < 2; ++course)
                    for (int sd = 0; sd < 4; ++sd)
                        for (int half = 0; half < 2; ++half) {
                            const float al = half ? 1.0f : -1.0f;
                            float pp[3];
                            const float* rq = qa;
                            if (sd == 0) { pp[0] = cx + al; pp[2] = cz - 2.0f; }
                            else if (sd == 1) { pp[0] = cx + al; pp[2] = cz + 2.0f; }
                            else if (sd == 2) { pp[0] = cx - 2.0f; pp[2] = cz + al; rq = qb; }
                            else { pp[0] = cx + 2.0f; pp[2] = cz + al; rq = qb; }
                            pp[1] = gy + 0.12f + 2.0f * float(course);
                            const int ty = (rm == 1 && course == 0 && sd == 0 && half == 0 &&
                                            w30 >= 0) ? w30 : t30;
                            made30.push_back(g_structures.place(ty, pp, rq, 0.0));
                        }
            }
            build_world_changed();
            const engine::build::BuildBvh& bvh = g_structures.gi_bvh();
            // 30a THE SET: the tree holds exactly the boxes the gather
            // does. One function makes them (Structures::piece_boxes),
            // which is the point -- the tree and anything still
            // gathering cannot disagree about what a box IS.
            std::vector<engine::build::Structures::Box> ref30(4096);
            size_t tot30 = 0;
            const float mid30[3] = {bx30 + 3.0f, gnd(bx30, bz30) + 2.0f, bz30 + 3.0f};
            const size_t ng = g_structures.boxes_near(mid30, 400.0f, ref30.size(),
                                                      ref30.data(), &tot30);
            std::snprintf(buf, sizeof buf,
                          "30a the tree holds every GI box the gather does: %zu in the tree "
                          "against %zu gathered over 400 m (%zu pieces placed, %zu nodes, "
                          "%zu leaves, depth %d, %.2f ms to build)",
                          bvh.boxes().size(), ng, made30.size(), bvh.nodes().size(),
                          bvh.leaves(), bvh.depth(), bvh.last_build_ms());
            check(bvh.boxes().size() == ng && ng > made30.size(), buf);
            // 30b THE ESCAPE INDICES TERMINATE and every leaf is
            // reached exactly once. A threaded tree with one bad escape
            // either loops for ever or skips a subtree in silence, and
            // a skipped subtree is a wall a ray goes through.
            {
                size_t seen = 0, visited = 0;
                std::vector<char> hit30(bvh.boxes().size(), 0);
                uint32_t at = 0;
                bool loop_ok = true;
                while (at != engine::build::kBvhEnd && visited <= bvh.nodes().size() + 2) {
                    ++visited;
                    if (at >= bvh.nodes().size()) { loop_ok = false; break; }
                    const engine::build::BvhNode& nd = bvh.nodes()[at];
                    const uint32_t cnt = nd.meta & 0xFFu;
                    if (cnt != 0u) {
                        for (uint32_t q = 0; q < cnt; ++q)
                            if (nd.first + q < hit30.size()) { hit30[nd.first + q] = 1; ++seen; }
                        at = nd.meta >> 8;
                    } else {
                        at = at + 1u;   // the near child, always the next node
                    }
                }
                size_t missed = 0;
                for (size_t i = 0; i < hit30.size(); ++i) if (!hit30[i]) ++missed;
                std::snprintf(buf, sizeof buf,
                              "30b the escape indices terminate and cover the tree: %zu of %zu "
                              "nodes walked, %zu boxes reached, %zu missed, each once",
                              visited, bvh.nodes().size(), seen, missed);
                check(loop_ok && missed == 0 && seen == bvh.boxes().size() &&
                      visited <= bvh.nodes().size(), buf);
            }
            // 30c THE HITS. Four thousand rays from inside the build and
            // from above it, each traced through the tree and by brute
            // force over the same boxes: the box, the slab and the
            // distance all have to agree, bit for bit.
            {
                size_t rays = 0, same = 0, hits = 0, tree_tests = 0, brute_tests = 0;
                for (int i = 0; i < 4000; ++i) {
                    // Origins spread through the rooms and over them, so
                    // the set is not all one kind of ray.
                    const float u = float(i) * 0.6180339887f;
                    const float fu = u - std::floor(u);
                    const float v = float(i) * 0.7548776662f;
                    const float fv = v - std::floor(v);
                    const float ox = bx30 - 3.0f + fu * 14.0f;
                    const float oz = bz30 - 3.0f + fv * 14.0f;
                    const float oy = gnd(ox, oz) + 0.4f + 4.2f * float(i % 3);
                    const float org[3] = {ox, oy, oz};
                    const float a = float(i) * 2.39996323f;
                    const float c = -1.0f + 2.0f * (float(i) + 0.5f) / 4000.0f;
                    const float sr = std::sqrt((std::max)(0.0f, 1.0f - c * c));
                    const float d[3] = {sr * std::cos(a), c, sr * std::sin(a)};
                    float t1 = kBgReach, t2 = kBgReach;
                    int fa1 = -1, fa2 = -1;
                    bvh.reset_tests();
                    const int h1 = bvh.nearest(org, d, t1, fa1);
                    tree_tests += bvh.last_tests();
                    bvh.reset_tests();
                    const int h2 = bvh.nearest_brute(org, d, t2, fa2);
                    brute_tests += bvh.last_tests();
                    ++rays;
                    if (h1 >= 0) ++hits;
                    if (h1 == h2 && fa1 == fa2 && t1 == t2) ++same;
                }
                std::snprintf(buf, sizeof buf,
                              "30c %zu of %zu rays find the same box, the same slab and the "
                              "same distance as a brute force scan (%zu of them hit "
                              "something); %.1f box tests a ray through the tree against "
                              "%.1f, %.0fx",
                              same, rays, hits, double(tree_tests) / double(rays),
                              double(brute_tests) / double(rays),
                              double(brute_tests) / (std::max)(1.0, double(tree_tests)));
                check(same == rays && hits > rays / 4, buf);
            }
            // 30d AND THE OCCLUSION QUERY, which is a different walk:
            // "is anything entered before t" against the brute force
            // answer, at distances that cut through the build.
            {
                size_t rays = 0, same = 0, blocked = 0;
                for (int i = 0; i < 2000; ++i) {
                    const float u = float(i) * 0.6180339887f;
                    const float fu = u - std::floor(u);
                    const float ox = bx30 - 2.0f + fu * 12.0f;
                    const float oz = bz30 + 3.0f;
                    const float oy = gnd(ox, oz) + 1.0f;
                    const float org[3] = {ox, oy, oz};
                    const float a = float(i) * 2.39996323f;
                    const float c = -1.0f + 2.0f * (float(i) + 0.5f) / 2000.0f;
                    const float sr = std::sqrt((std::max)(0.0f, 1.0f - c * c));
                    const float d[3] = {sr * std::cos(a), c, sr * std::sin(a)};
                    const float lim = 1.0f + 12.0f * fu;
                    float tb = lim;
                    int fb = -1;
                    const bool bru = bvh.nearest_brute(org, d, tb, fb) >= 0;
                    const bool tre = bvh.occluded(org, d, lim);
                    ++rays;
                    if (bru) ++blocked;
                    if (bru == tre) ++same;
                }
                std::snprintf(buf, sizeof buf,
                              "30d %zu of %zu visibility rays agree with the scan (%zu of them "
                              "blocked)",
                              same, rays, blocked);
                check(same == rays, buf);
            }
            // 30e A REBUILD AFTER A REMOVE AND A REPLACE ANSWERS THE
            // SAME. There is no refit here -- the whole tree is built
            // again from the piece list -- and this is what says the
            // rebuild is complete rather than nearly so.
            //
            // ON THE ANSWERS AND NOT ON THE BYTES, which was the first
            // version and was wrong: `remove` swaps the piece out of
            // the list and `place` hands the replacement a NEW id at
            // the end, so the boxes come out in a different order and
            // 25 of 83 compared unequal while the tree was perfectly
            // correct. What a tree is for is what a ray finds.
            {
                const size_t boxes_before = bvh.boxes().size();
                const size_t nodes_before = bvh.nodes().size();
                // THE VICTIM FIRST, AND THE RAYS AIMED AT IT. "The
                // answers did not change" proves nothing unless the
                // rays could have seen the difference: the first
                // version swept a fixed line and took the middle of the
                // piece list, and 0 of 1500 rays moved while the piece
                // was gone -- a mutation check that cannot fire.
                const uint32_t victim = made30[made30.size() / 2];
                const engine::build::Placed* vp = g_structures.find(victim);
                const int vt = vp ? int(vp->type) : -1;
                float vpos[3] = {0, 0, 0}, vrot[4] = {0, 0, 0, 1};
                if (vp) {
                    for (int k = 0; k < 3; ++k) vpos[k] = vp->pos[k];
                    for (int k = 0; k < 4; ++k) vrot[k] = vp->rot[k];
                }
                std::vector<float> t_before(1500), t_gone(1500), t_after(1500);
                std::vector<int> f_before(1500), f_gone(1500), f_after(1500);
                auto sweep30 = [&](std::vector<float>& ts, std::vector<int>& fs) {
                    const engine::build::BuildBvh& b2 = g_structures.gi_bvh();
                    for (int i = 0; i < 1500; ++i) {
                        // A shell of origins round the victim, each ray
                        // pointed back through it: most of these really
                        // do meet the piece that is about to go.
                        const float a = float(i) * 2.39996323f;
                        const float c = -1.0f + 2.0f * (float(i) + 0.5f) / 1500.0f;
                        const float sr = std::sqrt((std::max)(0.0f, 1.0f - c * c));
                        const float u[3] = {sr * std::cos(a), c, sr * std::sin(a)};
                        const float r = 2.5f + 3.0f * float(i % 4);
                        const float org[3] = {vpos[0] + u[0] * r, vpos[1] + 1.0f + u[1] * r,
                                              vpos[2] + u[2] * r};
                        const float d[3] = {-u[0], -u[1], -u[2]};
                        float t = kBgReach;
                        int fc = -1;
                        b2.nearest(org, d, t, fc);
                        ts[size_t(i)] = t;
                        fs[size_t(i)] = fc;
                    }
                };
                sweep30(t_before, f_before);
                g_structures.remove(victim);
                build_world_changed();
                const size_t gone = g_structures.gi_bvh().boxes().size();
                sweep30(t_gone, f_gone);
                size_t moved = 0;
                for (int i = 0; i < 1500; ++i)
                    if (t_gone[size_t(i)] != t_before[size_t(i)]) ++moved;
                const uint32_t again = vt >= 0 ? g_structures.place(vt, vpos, vrot, 0.0) : 0;
                build_world_changed();
                sweep30(t_after, f_after);
                size_t diff = 0;
                for (int i = 0; i < 1500; ++i)
                    if (t_after[size_t(i)] != t_before[size_t(i)] ||
                        f_after[size_t(i)] != f_before[size_t(i)]) ++diff;
                std::snprintf(buf, sizeof buf,
                              "30e a remove and a replace rebuild a tree that answers the "
                              "same: %zu boxes against %zu (%zu while the piece was gone), "
                              "%zu nodes against %zu, %zu of 1500 rays different -- and %zu "
                              "of them really did move while it was gone",
                              g_structures.gi_bvh().boxes().size(), boxes_before, gone,
                              g_structures.gi_bvh().nodes().size(), nodes_before, diff, moved);
                check(again != 0 && gone < boxes_before && diff == 0 && moved > 0 &&
                      g_structures.gi_bvh().boxes().size() == boxes_before, buf);
            }
            // 30f AND THE CAP IS COUNTED, NOT SILENT. A tree that
            // quietly dropped a box would be a wall a ray goes
            // through, and this layer has let a cap clamp in silence
            // three times out of three (ADR-010 decision 12).
            std::snprintf(buf, sizeof buf,
                          "30f nothing is dropped: %zu boxes against the %zu cap, %zu with no "
                          "room, %.2f MB of tree",
                          g_structures.gi_bvh().boxes().size(),
                          engine::build::BuildBvh::kMaxBoxes,
                          g_structures.gi_bvh().overflow(),
                          double(g_structures.gi_bvh().bytes()) / 1048576.0);
            check(g_structures.gi_bvh().overflow() == 0, buf);
        }
        g_structures.clear();
        build_world_changed();
    }

    // --- 31. a wall's braces, and where a window's hole IS ----------------
    // A wall's two broad faces are planked the same way up now -- they
    // ran across on the outside and up on the inside, which read as one
    // wall boarded two ways -- so what tells them apart is the two RAILS
    // laid across the inside, near the foot and near the head.
    //
    // They are DRAWN and nothing else in the layer is told: the hull,
    // the lightmap's six faces, the snap lattice and the GI box all stay
    // the box, exactly as a campfire's logs and a thatched roof's straw
    // do. That is the half of this worth asserting -- a 4 cm fillet that
    // reached the hull would change what a player can walk past.
    std::fprintf(f, "\n31. a wall's braces, and where a window's hole is\n");
    {
        // 31a THE RAILS ARE DRAWN, AND ONLY DRAWN.
        int braced = 0, wrong = 0, lamp_braced = 0;
        for (int i = 0; i < g_pieces.size(); ++i) {
            const engine::build::PieceDef& d = g_pieces[i];
            if (!d.brace) continue;
            ++braced;
            if (d.id == "mushroom_lamp") ++lamp_braced;      // 0 is the pass
            // The box mesh, its hull, its faces and its lattice are a
            // plain wall's; the DRAWN mesh is that plus two boxes.
            if (d.verts.size() != 24 || d.faces.size() != 6) ++wrong;
            if (d.hull.size() != d.verts.size() * 3) ++wrong;
            if (d.draw_verts.size() != d.verts.size() + 48) ++wrong;
            int rails = 0;
            for (const engine::build::PieceDef::Vertex& x : d.draw_verts) {
                if (x.mat > -0.5f) continue;
                ++rails;
                // On the INSIDE, proud of it, inside the wall's own
                // width and height: a rail that reached past either
                // would show at a join or hang off an end.
                if (x.pos[2] > -0.5f * d.thickness + engine::build::kBraceBite + 1e-4f ||
                    x.pos[2] < -0.5f * d.thickness - engine::build::kBraceProud - 1e-4f) ++wrong;
                if (std::fabs(x.pos[0]) > 0.5f * d.w + 1e-4f) ++wrong;
                if (x.pos[1] < -1e-4f || x.pos[1] > d.h + 1e-4f) ++wrong;
                // AND IT IS LIT BY THE FACE IT IS LAID ON. add_box emits
                // -x, +x, -y, +y, -z, +z, so face 4 is the inside; by
                // their own normals a rail's top and bottom would take
                // the wall's 12 cm rims, which are the squeezed gaps
                // under the floor above and against the deck below.
                const engine::build::Face& fa = d.faces[4];
                if (x.lm[0] < fa.o[0] || x.lm[0] > fa.o[0] + float(fa.n[0]) ||
                    x.lm[1] < fa.o[1] || x.lm[1] > fa.o[1] + float(fa.n[1])) ++wrong;
            }
            if (rails != 48) ++wrong;
        }
        std::snprintf(buf, sizeof buf,
                      "31a %d rows carry rails, drawn only: the box, its hull, its six faces "
                      "and its lattice are a plain wall's and the DRAWN mesh is that plus two "
                      "boxes, laid on the inside and lit through it -- %d wrong; the lamp, "
                      "which is a wall in its shape alone, carries none (%d)",
                      braced, wrong, lamp_braced);
        check(braced >= 4 && wrong == 0 && lamp_braced == 0, buf);

        // 31b AND THEY LINE UP ACROSS SIZES. The height is an INSET
        // from each end, not a share of the wall, so a 1 m panel's
        // lower rail and a 2 m wall's lower rail are at the same height
        // above the floor and a run of mixed pieces reads as one rail.
        // A share of the height would put every size at its own level,
        // which is the thing this is here to stop anyone "tidying" into.
        {
            const int p1 = g_pieces.find("wood_panel_1x1");
            const int p2 = g_pieces.find("wood_wall_2x2");
            float lo1 = 1e30f, lo2 = 1e30f, hi1 = -1e30f, hi2 = -1e30f;
            if (p1 >= 0)
                for (const engine::build::PieceDef::Vertex& x : g_pieces[p1].draw_verts)
                    if (x.mat < -0.5f) {
                        lo1 = (std::min)(lo1, x.pos[1]);
                        hi1 = (std::max)(hi1, x.pos[1]);
                    }
            if (p2 >= 0)
                for (const engine::build::PieceDef::Vertex& x : g_pieces[p2].draw_verts)
                    if (x.mat < -0.5f) {
                        lo2 = (std::min)(lo2, x.pos[1]);
                        hi2 = (std::max)(hi2, x.pos[1]);
                    }
            const float d1 = p1 >= 0 ? g_pieces[p1].h - hi1 : -1.0f;
            const float d2 = p2 >= 0 ? g_pieces[p2].h - hi2 : -2.0f;
            std::snprintf(buf, sizeof buf,
                          "31b the rails are an INSET, not a share: a 1 m panel's lower rail "
                          "starts %.3f m up and a 2 m wall's %.3f m, and each one's upper rail "
                          "is %.3f m and %.3f m down from its own head",
                          double(lo1), double(lo2), double(d1), double(d2));
            check(p1 >= 0 && p2 >= 0 && std::fabs(lo1 - lo2) < 1e-4f &&
                  std::fabs(d1 - d2) < 1e-4f, buf);
        }

        // --- 31c WHERE A WINDOW'S HOLE IS DRAWN -------------------------
        // The hole is a DISCARD on the two big faces and the GI's hole
        // is four boxes round it (27i), and for the whole of phase 4 the
        // two were in different places: a wall's model origin is at its
        // FOOT, so `local.y` runs 0 to h, and the shader tested
        // `abs(local.y)` -- which centres the hole on the FLOOR. The
        // window was drawn as a letterbox slot at the bottom of the
        // wall, half of it below the ground, while every number this
        // layer reports came from the GI's correctly placed parts.
        //
        // SO THIS IS MEASURED IN THE PICTURE, which is the only place
        // the two can be compared. One camera, level with the wall's
        // middle: the same wall with the hole and without it (an
        // identical solid panel), and the pixels that differ ARE the
        // hole. Their mean row has to be the image's own middle.
        {
            const int wi = g_pieces.find("wood_window_1x2");
            const int pi = g_pieces.find("wood_panel_1x2");
            if (wi < 0 || pi < 0) {
                check(false, "31c the table has no window and solid panel to compare");
            } else {
                const engine::build::PieceDef& wd = g_pieces[wi];
                const float wx = 820.0f, wz = -300.0f;
                // In the air: on the ground, a rise in front hid the lower half of the
                // hole, and the sun through it moved on the grass behind.
                const float gy = g_world.ground().height(wx, wz) + 40.0f;
                const float wq[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                const float wp[3] = {wx, gy, wz};
                const bool had_taa = g_renderer.taa();
                const bool had_tr = g_renderer.trees_on();
                const bool had_fo = g_renderer.foliage_on();
                const bool had_cl = g_renderer.clouds();
                const float had_ev = g_renderer.ev100_fixed();
                g_renderer.set_taa(false);
                g_renderer.set_trees(false);
                g_renderer.set_foliage(false);
                // AND THE THINGS THAT MOVE ON THE WEATHER'S OWN CLOCK:
                // the clouds and the ambient field's motes drift between
                // one capture and the next whatever the scene does, and
                // two captures of this view differed on 96,733 pixels
                // with them left on -- more than the hole is worth.
                // --particle-burst holds layer C off for exactly this.
                g_renderer.set_clouds(false);
                g_renderer.set_ambient_field(false);
                // The RING'S OWN MIST is held off for the whole mode,
                // where the fog map is baked -- it is the same kind of
                // confound arriving from a new place, and it took this
                // check's drift floor from 96,733 pixels to 104,232,
                // within a whisker of what the hole itself is worth.
                // THE TRACE OFF, so the two captures differ by the HOLE
                // and by nothing else: a window's four GI parts and a
                // solid panel's one box trace to different texels, and
                // that difference is spread over the wall's own face --
                // right where this is looking for the hole.
                g_renderer.set_build_trace(false);
                g_renderer.set_ev100_fixed(13.5f);
                RECT cr6;
                GetClientRect(hwnd, &cr6);
                const int iw = int(cr6.right - cr6.left), ih = int(cr6.bottom - cr6.top);
                engine::Camera wc = g_camera;
                wc.x = wx;
                wc.y = gy + 0.5f * wd.h;      // level with the middle of the wall
                wc.z = wz + 2.2f;
                wc.yaw = 3.14159265f;         // ...looking at it, dead level
                wc.pitch = 0.0f;
                engine::ViewConstants wv = {};
                fill_view(wc, float(iw), float(ih), 0.0f, wv);
                std::string we;
                uint32_t wid = g_structures.place(wi, wp, wq, 0.0);
                build_world_changed();
                // Four times: the light of a new place takes some stills to settle, and
                // 177,000 pixels of far land "drifted" against the second.
                bool shot6 = true;
                for (int n = 0; n < 4; ++n) shot6 = g_renderer.capture(wv, "build/build_window_warm.bmp", we) && shot6;
                shot6 = g_renderer.capture(wv, "build/build_window.bmp", we) && shot6;
                if (wid) g_structures.remove(wid);
                const uint32_t pid = g_structures.place(pi, wp, wq, 0.0);
                build_world_changed();
                shot6 = g_renderer.capture(wv, "build/build_window_solid.bmp", we) && shot6;
                if (pid) g_structures.remove(pid);
                build_world_changed();
                g_renderer.set_build_trace(true);
                g_renderer.set_taa(had_taa);
                g_renderer.set_trees(had_tr);
                g_renderer.set_foliage(had_fo);
                g_renderer.set_clouds(had_cl);
                g_renderer.set_ambient_field(true);
                g_renderer.set_ev100_fixed(had_ev);

                auto slurp6 = [](const char* pth, std::vector<unsigned char>& out) {
                    FILE* b = std::fopen(pth, "rb");
                    if (!b) return false;
                    std::fseek(b, 0, SEEK_END);
                    const long n = std::ftell(b);
                    std::fseek(b, 54, SEEK_SET);
                    if (n <= 54) { std::fclose(b); return false; }
                    out.resize(size_t(n - 54));
                    const size_t got = std::fread(out.data(), 1, out.size(), b);
                    std::fclose(b);
                    return got == out.size();
                };
                std::vector<unsigned char> W6, A6, B6;
                const size_t stride = size_t((iw * 3 + 3) / 4) * 4;
                const bool read6 = shot6 && slurp6("build/build_window_warm.bmp", W6) &&
                                   slurp6("build/build_window.bmp", A6) &&
                                   slurp6("build/build_window_solid.bmp", B6) &&
                                   A6.size() == B6.size() && A6.size() == W6.size() &&
                                   A6.size() >= stride * size_t(ih);
                double rows = 0.0;
                int hole = 0, drift = 0;
                if (read6) {
                    for (int y = 0; y < ih; ++y) {
                        for (int x = 0; x < iw; ++x) {
                            const size_t i = stride * size_t(y) + size_t(x) * 3;
                            int d1 = 0, d0 = 0;
                            for (int k = 0; k < 3; ++k) {
                                d1 = (std::max)(d1, std::abs(int(A6[i + k]) - int(B6[i + k])));
                                d0 = (std::max)(d0, std::abs(int(A6[i + k]) - int(W6[i + k])));
                            }
                            if (d0 > 8) { ++drift; continue; }
                            if (d1 > 8) { ++hole; rows += double(y); }
                        }
                    }
                }
                // A BMP's rows run from the BOTTOM, so the camera's own
                // horizon -- and the middle of the wall it is level
                // with -- is row ih / 2 whichever way they are counted.
                const double mid = 0.5 * double(ih);
                const double mean = hole > 0 ? rows / double(hole) : -1.0;
                const double off = hole > 0 ? (mean - mid) / double(ih) : 1.0;
                std::snprintf(buf, sizeof buf,
                              "31c the drawn hole is where the GI's is: %d pixels differ from "
                              "the same wall solid (%d more moved between two IDENTICAL "
                              "captures and are left out), their mean row %.1f of "
                              "%d against the camera's own level %.1f -- %+.1f%% of the frame "
                              "(at the FOOT, where it used to be drawn, it is 30%% of a frame low)",
                              hole, drift, mean, ih, mid, 100.0 * off);
                check(read6 && hole > 2000 && std::fabs(off) < 0.06, buf);
            }
        }
    }

    // --- 32. a stair: three shapes from one set of numbers ---------------
    // The light gets a PLATE (a roof's own pitched slab, six quads, so
    // it is the lightmap's faces and the GI's box); physics and the
    // navmesh get the STEPS; the eye gets the joinery. That split is
    // the whole design, and most of what can go wrong with it is the
    // three drifting apart -- so this measures them against each other
    // rather than against a picture.
    std::fprintf(f, "\n32. a stair\n");
    {
        const char* ids[2] = {"wood_stair_2x2x1", "wood_stair_2x2x2"};
        for (int q = 0; q < 2; ++q) {
            const int si = g_pieces.find(ids[q]);
            if (si < 0) { check(false, "32a the table has no stair"); continue; }
            const engine::build::PieceDef& sd = g_pieces[si];
            const float climb = sd.rise > 0.0f ? sd.rise : sd.h;
            const float r = climb / float(sd.steps), t = sd.h / float(sd.steps);
            // 32a THE PLATE IS STILL A ROOF'S. Six quads and six faces
            // is what the surface cache allots a tile for, and a kind
            // that grew a seventh would lose one in silence.
            std::snprintf(buf, sizeof buf,
                          "32a %s: %.0f m of climb over %.0f m of run is %d steps of %.2f x "
                          "%.2f m (%.1f degrees); the plate is %zu quads and %zu lightmap "
                          "faces, and its GI box is pitched (cos %.3f, sin %.3f) and occludes "
                          "(%d)", sd.id.c_str(), double(climb), double(sd.h), sd.steps,
                          double(r), double(t),
                          57.29578 * std::atan2(double(climb), double(sd.h)),
                          sd.verts.size() / 4, sd.faces.size(), double(sd.gi_cp),
                          double(sd.gi_sp), sd.gi_occluder() ? 1 : 0);
            check(sd.verts.size() == 24 && sd.faces.size() == 6 && sd.gi_sp > 0.01f &&
                  sd.gi_occluder() && sd.steps >= 4, buf);

            // 32b AND THE HULL IS THE STEPS, NOT THE PLATE. One box a
            // step on top of the plate, each one's top ON its tread:
            // that is the whole reason the hull is not simply what is
            // drawn, and the number to watch is how far a foot can be
            // from the tread under it. A ramp through the nosings
            // floats a whole riser at the back of each tread; a ramp
            // through their middles sinks half a riser into the front
            // of one; these are the treads.
            float worst = 0.0f;
            int boxes = 0;
            for (size_t i = 0; i + 3 < sd.collide_verts.size(); i += 24) {
                // add_box emits -x, +x, -y, +y, -z, +z: quad 3 is the top.
                const float top = sd.collide_verts[i + 3 * 4].pos[1];
                const float zf = sd.collide_verts[i + 4 * 4].pos[2];
                if (i < 24) continue;                    // the plate itself
                ++boxes;
                const float tread = std::floor((zf + 0.5f * sd.h) / t + 0.5f) + 1.0f;
                worst = (std::max)(worst, std::fabs(top - tread * r));
            }
            std::snprintf(buf, sizeof buf,
                          "32b its hull is the PLATE and a box a STEP: %d step boxes for %d "
                          "steps, each top within %.4f m of its own tread, %zu triangles in "
                          "all (the drawn mesh has %zu)",
                          boxes, sd.steps, double(worst), sd.hull_idx.size() / 3,
                          sd.draw_idx.size() / 3);
            check(boxes == sd.steps && worst < 1e-3f &&
                  sd.hull_idx.size() == 36 * size_t(1 + sd.steps) &&
                  !sd.draw_verts.empty(), buf);

            // 32d AND ITS LATTICE IS A ROOF'S: laid out in PLAN and
            // lifted onto the plate, so the foot sits on the floor it
            // stands on and the head on the floor it arrives at, with
            // nothing in the data saying either. A lattice up the
            // SLOPE could not: 2 m of climb over 2 m of run is 2.83 m
            // of going and never a whole number of metres.
            int low = 0, high = 0, off = 0;
            for (const engine::build::SnapPoint& sn : sd.snaps) {
                const float px = sn.p[0], py = sn.p[1], pz = sn.p[2];
                if (std::fabs(px - std::floor(px + 0.5f)) > 1e-4f ||
                    std::fabs(pz - std::floor(pz + 0.5f)) > 1e-4f) ++off;
                if (std::fabs(py) < 1e-4f) ++low;
                if (std::fabs(py - climb) < 1e-4f) ++high;
            }
            std::snprintf(buf, sizeof buf,
                          "32d its snap lattice is laid out in PLAN and lifted: %zu points, "
                          "all on whole metres across and along (%d are not), %d at the foot's "
                          "own level and %d at the head's %.2f m",
                          sd.snaps.size(), off, low, high, double(climb));
            check(sd.snaps.size() == 9 && off == 0 && low == 3 && high == 3, buf);
        }

        // --- 32c AND A PLAYER WALKS UP IT ------------------------------
        // The one that matters, and the reason the hull is the steps:
        // Jolt's CharacterVirtual has mWalkStairsStepUp at 0.4 m and
        // sticks to the floor on the way down, so a 0.25 m riser is
        // what it is built for -- where a 45 degree ramp is one degree
        // inside its slope limit and nowhere near the navmesh's.
        {
            const float ident[4] = {0, 0, 0, 1};
            // Both stairs and the run-up at them, on one pad. A stair
            // walk is the section most sensitive to the ground there
            // is: the subject's foot, its head and the approach all
            // have to be on one plane, or the 0.25 m the check allows
            // is spent on the hillside before the first tread.
            const float y32 = level_pad(site[0] + 18.0f, site[2] + 16.0f, 10.0f, 8.0f);
            for (int q = 0; q < 2; ++q) {
                const int si = g_pieces.find(ids[q]);
                if (si < 0) continue;
                const engine::build::PieceDef& sd = g_pieces[si];
                const float climb = sd.rise > 0.0f ? sd.rise : sd.h;
                const float sx = site[0] + 14.0f + 8.0f * float(q), sz = site[2] + 16.0f;
                const float gy = y32;
                const float sp[3] = {sx, gy, sz};
                const uint32_t sid = g_structures.place(si, sp, ident, g_clock.seconds());
                build_world_changed();
                g_physics.place_character(sx, gy + 1.0f, sz - 0.5f * sd.h - 1.6f);
                for (int i = 0; i < 40; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_structures.update(g_feet);
                    frame(0.0f);
                }
                const float from = g_feet[1];
                float peak = g_feet[1];
                for (int i = 0; i < 300; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 2.2f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_structures.update(g_feet);
                    peak = (std::max)(peak, g_feet[1]);
                    frame(0.0f);
                }
                const float got = peak - from;
                std::snprintf(buf, sizeof buf,
                              "32c %s: five seconds walking at it took their feet up %.2f m of "
                              "a %.2f m climb (from %.2f to %.2f, ending at z %.2f past a head "
                              "at %.2f)", sd.id.c_str(), double(got), double(climb),
                              double(from), double(peak), double(g_feet[2]),
                              double(sz + 0.5f * sd.h));
                check(got > climb - 0.25f, buf);
                if (sid) g_structures.remove(sid);
                build_world_changed();
            }
        }
        g_placement.forget_facing();
    }

    // --- 33. a gable, a ridge cap, a hip and a valley ---------------------
    // The four pieces that are not boxes to the light (piece_table.h's
    // GiPart). What is asserted is what each is FOR -- a corner's edges
    // land on a straight run's points, a cap's eaves on two ridges, a
    // gable's top on a roof's edge -- and the one thing the light must
    // never get: a hole. Every point of the true plate (or, for a gable,
    // of the wall below the sliver its middle-cut strips leave) has to be
    // inside some part, or a roof leaks sky into the room under it.
    std::fprintf(f, "\n33. a gable, a ridge cap, a hip and a valley\n");
    {
        using engine::build::PieceDef;
        using engine::build::PieceKind;
        // A piece's snap points, posed: yaw in degrees as --put takes it
        // (model x -> (cos, 0, -sin)), then moved.
        auto posed = [&](int ti, float px, float py, float pz, float yaw_deg) {
            std::vector<std::array<float, 3> > out;
            const float a = yaw_deg * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
            for (const engine::build::SnapPoint& sp : g_pieces[ti].snaps)
                out.push_back({px + sp.p[0] * c + sp.p[2] * s, py + sp.p[1],
                               pz - sp.p[0] * s + sp.p[2] * c});
            return out;
        };
        auto shared = [](const std::vector<std::array<float, 3> >& a,
                         const std::vector<std::array<float, 3> >& b) {
            int n = 0;
            for (const auto& p : a)
                for (const auto& q : b)
                    if (std::fabs(p[0] - q[0]) < 1e-3f && std::fabs(p[1] - q[1]) < 1e-3f &&
                        std::fabs(p[2] - q[2]) < 1e-3f) { ++n; break; }
            return n;
        };
        struct Set { const char* roof; const char* hip; const char* val; const char* cap;
                     const char* gable; const char* little; };
        const Set sets[2] = {
            {"wood_roof_2x2", "wood_roof_ocorner_2x2", "wood_roof_icorner_2x2",
             "wood_roof_cap_2x2", "wood_gable_2x2", "wood_gable_1x1"},
            {"wood_roof_2x2x1", "wood_roof_ocorner_2x2x1", "wood_roof_icorner_2x2x1",
             "wood_roof_cap_2x2x1", "wood_gable_2x1", "wood_gable_1x05"}};
        for (const Set& st : sets) {
            const int tr = g_pieces.find(st.roof), th = g_pieces.find(st.hip);
            const int tv = g_pieces.find(st.val), tc = g_pieces.find(st.cap);
            const int tg = g_pieces.find(st.gable), ts = g_pieces.find(st.little);
            if (tr < 0 || th < 0 || tv < 0 || tc < 0 || tg < 0 || ts < 0) {
                std::snprintf(buf, sizeof buf, "33 the table is missing a piece of the %s set", st.roof);
                check(false, buf);
                continue;
            }
            const float R = g_pieces[tr].hi[1];
            // 33a A HIP's two high edges meet a straight run each -- one as
            // it comes, one turned a quarter round -- and a VALLEY's two
            // low edges the same, three points a join.
            const auto hip = posed(th, 0, 0, 0, 0), val = posed(tv, 0, 0, 0, 0);
            const int h1 = shared(hip, posed(tr, 2, 0, 0, 0)), h2 = shared(hip, posed(tr, 0, 0, 2, 90));
            const int v1 = shared(val, posed(tr, -2, 0, 0, 0)), v2 = shared(val, posed(tr, 0, 0, -2, 90));
            std::snprintf(buf, sizeof buf,
                          "33a %s meets a straight %s on both its high edges (%d and %d of 3 "
                          "points) and %s on both its low ones (%d and %d of 3)",
                          st.hip, st.roof, h1, h2, st.val, v1, v2);
            check(h1 == 3 && h2 == 3 && v1 == 3 && v2 == 3, buf);
            // 33b A CAP's eaves land on the ridges of two runs that stop a
            // module short of each other, and its peak carries the pitch:
            // r over half its depth is the run's rise over its own.
            const auto cap = posed(tc, 0, R, 0, 0);
            const int c1 = shared(cap, posed(tr, 0, 0, -2, 0)), c2 = shared(cap, posed(tr, 0, 0, 2, 180));
            const float pitch_run = R / g_pieces[tr].h;
            const float pitch_cap = g_pieces[tc].hi[1] / (0.5f * g_pieces[tc].h);
            std::snprintf(buf, sizeof buf,
                          "33b %s lands its eaves on both ridges (%d and %d of 3 points) at the "
                          "run's own pitch (%.3f against %.3f)",
                          st.cap, c1, c2, double(pitch_cap), double(pitch_run));
            check(c1 == 3 && c2 == 3 && std::fabs(pitch_cap - pitch_run) < 1e-3f, buf);
            // 33c A GABLE's top edge is a roof plate's edge, turned a
            // quarter round; the small one's is half a cap's end.
            const int g1 = shared(posed(tg, -1, 0, 0, -90), posed(tr, 0, 0, 0, 0));
            const int g2 = shared(posed(ts, -1, R, -0.5f, -90), cap);
            std::snprintf(buf, sizeof buf,
                          "33c %s's top meets %s's edge (%d of 3 points) and %s's half the "
                          "cap's end (%d of 2)", st.gable, st.roof, g1, st.little, g2);
            check(g1 == 3 && g2 == 2, buf);
        }
        // 33d NO HOLE FOR THE LIGHT, and 33e a closed solid of the right
        // volume, for every row of parts in the table.
        auto inside_part = [](const PieceDef& d, float x, float y, float z) {
            for (const engine::build::GiPart& g : d.gi_parts) {
                const float dx = x - g.c[0], dy = y - g.c[1], dz = z - g.c[2];
                const float lx = dx * g.cy + dz * g.sy, lz = -dx * g.sy + dz * g.cy;
                float oy = dy, oz = lz;
                bg_pitch_in(dy, lz, g.cp, g.sp, oy, oz);
                if (std::fabs(lx) <= g.h[0] + 1e-4f && std::fabs(oy) <= g.h[1] + 1e-4f &&
                    std::fabs(oz) <= g.h[2] + 1e-4f) return true;
            }
            return false;
        };
        int rows = 0, holed = 0, bad_vol = 0, unmapped = 0;
        float worst_sliver = 0.0f;
        std::string holes;
        for (int i = 0; i < g_pieces.size(); ++i) {
            const PieceDef& d = g_pieces[i];
            if (d.gi_parts.empty()) continue;
            ++rows;
            int miss = 0, tried = 0;
            const float L = d.w, H = d.h, t = d.thickness;
            double want = 0.0;
            if (d.kind == PieceKind::Gable) {
                // Below the sliver a middle-cut strip leaves: h / 2N, which
                // the roof plate on that edge covers (33d asserts it is
                // under the thinnest plate's vertical thickness).
                const float sliver = H / (2.0f * float(engine::build::kGableStrips));
                worst_sliver = (std::max)(worst_sliver, sliver);
                for (int a = 0; a <= 40; ++a)
                    for (int b = 0; b <= 40; ++b) {
                        const float x = -0.5f * L + L * float(a) / 40.0f;
                        const float top = H * (x + 0.5f * L) / L - sliver - 1e-3f;
                        const float y = top * float(b) / 40.0f;
                        if (top <= 0.0f) continue;
                        for (int c = -1; c <= 1; ++c) {
                            ++tried;
                            if (!inside_part(d, x, y, 0.49f * t * float(c))) ++miss;
                        }
                    }
                want = 0.5 * double(L) * double(H) * double(t);
            } else {
                // On the TRUE mid-surface of the plate, over its whole plan.
                const bool cap = d.kind == PieceKind::RoofCap;
                const float r = d.hi[1];
                const float run = cap ? 0.5f * H : L;
                const float drop = t * std::sqrt(r * r + run * run) / run;
                for (int a = 0; a <= 40; ++a)
                    for (int b = 0; b <= 40; ++b) {
                        const float x = -0.5f * L + L * float(a) / 40.0f;
                        const float z = -0.5f * H + H * float(b) / 40.0f;
                        float top;
                        if (cap) top = r * (1.0f - std::fabs(z) / (0.5f * H));
                        else {
                            const float u = (x + 0.5f * L) / L, v = (z + 0.5f * H) / H;
                            top = r * (d.kind == PieceKind::RoofHip ? (std::min)(u, v) : (std::max)(u, v));
                        }
                        ++tried;
                        if (!inside_part(d, x, top - 0.5f * drop, z)) ++miss;
                    }
                want = double(L) * double(H) * double(drop);
            }
            if (miss) {
                ++holed;
                if (!holes.empty()) holes += ", ";
                holes += d.id + " " + std::to_string(miss) + "/" + std::to_string(tried);
            }
            // The solid it collides as, by the divergence theorem.
            double mv = 0.0;
            for (size_t k = 0; k + 2 < d.collide_idx.size(); k += 3) {
                const float* a0 = d.collide_verts[d.collide_idx[k]].pos;
                const float* b0 = d.collide_verts[d.collide_idx[k + 1]].pos;
                const float* c0 = d.collide_verts[d.collide_idx[k + 2]].pos;
                mv += (double(a0[0]) * (double(b0[1]) * c0[2] - double(b0[2]) * c0[1]) -
                       double(a0[1]) * (double(b0[0]) * c0[2] - double(b0[2]) * c0[0]) +
                       double(a0[2]) * (double(b0[0]) * c0[1] - double(b0[1]) * c0[0])) / 6.0;
            }
            if (std::fabs(std::fabs(mv) - want) > 1e-3 * want) ++bad_vol;
            // Each part's plate face -- its local +y -- is a face of the
            // lightmap, so a bounce off it reads that face's own mean.
            for (const engine::build::GiPart& g : d.gi_parts) {
                const float n[3] = {g.sp * g.sy, g.cp, -g.sp * g.cy};
                bool hit = false;
                for (size_t fi = 0; fi < d.faces.size(); ++fi) {
                    const float* m = d.verts[fi * 4].nrm;
                    if (n[0] * m[0] + n[1] * m[1] + n[2] * m[2] > 0.9f) hit = true;
                }
                if (!hit && d.kind != PieceKind::Gable) ++unmapped;
            }
            std::fprintf(f, "    %-26s %zu parts, %d of %d points of the plate inside one, "
                            "solid %.4f m3 against %.4f\n",
                         d.id.c_str(), d.gi_parts.size(), tried - miss, tried, std::fabs(mv), want);
        }
        std::snprintf(buf, sizeof buf,
                      "33d %d rows of parts, and the light finds NO HOLE in any (%s) -- a "
                      "gable's strips leave a sliver of %.3f m under its top, inside the "
                      "%.3f m a roof plate on that edge is thick",
                      rows, holed ? holes.c_str() : "none", double(worst_sliver),
                      double(0.12f * std::sqrt(5.0f) / 2.0f));
        check(rows >= 8 && holed == 0 && worst_sliver < 0.12f * std::sqrt(5.0f) / 2.0f, buf);
        std::snprintf(buf, sizeof buf,
                      "33e each collides as a closed solid of its own volume (%d off), and "
                      "every roof part's plate face is a face of the lightmap (%d not)",
                      bad_vol, unmapped);
        check(bad_vol == 0 && unmapped == 0, buf);
    }

    // --- 34. A BUILD OF PIECES THAT DO NOT OCCLUDE ------------------------
    // A GPU HANG, REACHABLE FROM THE SHIPPING TABLE BY ONE PLACEMENT.
    // `cs_lm_trace`'s traversal starts at node 0 unconditionally, and an
    // EMPTY tree reads node 0 as zeros whose `next` is 0 -- so the ray
    // never leaves node 0 and the dispatch never ends: DXGI_ERROR_DEVICE_
    // HUNG, a TDR, the whole device gone. `campfire` is the piece that
    // gets there: it is `occludes_light: false`, so `piece_boxes` skips
    // it, and a build consisting of one campfire has PIECES BUT NO BOXES.
    //
    // The CPU's own four entry points (`BuildBvh::nearest`, `occluded`,
    // `at_point`, `in_sphere`) all guard on `node_.empty()`. The GPU's
    // three did not. One side of a dual implementation knowing about a
    // case the other does not is the shape to look for.
    //
    // THIS TEST FAILS BY HANGING, which is worth saying plainly: before
    // the fix it takes the device down rather than printing FAIL. That is
    // a poor failure mode and it is still the right test -- the
    // alternative is no coverage of the one input that does it.
    {
        const int cf = g_pieces.find("campfire");
        check(cf >= 0, "34a the shipping table still has a `campfire`");
        if (cf >= 0) {
            check(!g_pieces[cf].occludes_light,
                  "34b ...and it does NOT occlude light, which is what empties the tree");
            // Its own ground, well clear of everything sections 2-33 built.
            const float cx = site[0] + 60.0f, cz = site[2] + 60.0f;
            const float pos[3] = {cx, gnd(cx, cz), cz};
            const float rot[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            engine::build::Structures lone;
            lone.init(&g_pieces, nullptr);   // without it nothing is placed and 34c checks an empty map
            lone.place(cf, pos, rot, 0.0);
            engine::build::BuildBvh tree;
            tree.rebuild(lone, true);
            std::snprintf(buf, sizeof buf,
                          "34c one campfire is 1 piece, %zu GI box(es) and %zu BVH node(s) "
                          "-- an EMPTY tree with something standing in the world",
                          tree.boxes().size(), tree.nodes().size());
            check(lone.pieces().size() == 1 && tree.boxes().empty() && tree.nodes().empty(), buf);

            // ...AND THE TRACE SURVIVES IT. Placed into the real map and
            // rendered: before the guard this is where the device went.
            const size_t before = g_structures.pieces().size();
            const uint32_t id = g_structures.place(cf, pos, rot, 0.0);
            build_world_changed();
            int settled = 0;
            for (int i = 0; i < 400; ++i) {
                frame(0.0f);
                if (g_renderer.build_lightmap().dirty() == 0) { settled = i + 1; break; }
            }
            const bool alive = SUCCEEDED(engine::dred_device_state(g_renderer.device()));
            std::snprintf(buf, sizeof buf,
                          "34d ...and the surface cache TRACED it without taking the device "
                          "down: queue drained in %d frame(s), device %s",
                          settled, alive ? "alive" : "GONE");
            check(settled > 0 && alive, buf);
            g_structures.remove(id);
            build_world_changed();
            check(g_structures.pieces().size() == before,
                  "34e ...and it is taken back out again");
        }
    }

    // --- 35. THATCH ENDS WHERE THE ROOF DOES ------------------------------
    // A covered piece shows an eave, a verge and a ridge only at an edge
    // no other roof carries on from (thatch.h). One piece's groups on a
    // straight roof: 1 the eave, 2 the ridge, 3 and 4 the sides.
    {
        const int r2 = g_pieces.find("wood_roof_2x2"), r1 = g_pieces.find("wood_roof_1x1"),
                  cap = g_pieces.find("wood_roof_cap_2x2"), hip = g_pieces.find("wood_roof_ocorner_2x2"),
                  val = g_pieces.find("wood_roof_icorner_2x2");
        check(r2 >= 0 && r1 >= 0 && cap >= 0 && hip >= 0 && val >= 0, "35a the roofs are in the table");
        struct Put { int type; float x, y, z, yaw; };
        // Turned and set down off the lattice, so the match is of world
        // points and not of tidy numbers.
        auto masks = [&](std::initializer_list<Put> ps) {
            engine::build::Structures st;
            st.init(&g_pieces, nullptr);
            const float turn = 0.7f, c = std::cos(turn), sn = std::sin(turn);
            for (const Put& q : ps) {
                const float pos[3] = {4031.37f + c * q.x + sn * q.z, 61.23f + q.y, -2877.61f - sn * q.x + c * q.z};
                const float a = 0.5f * (turn + q.yaw * 0.01745329252f);
                const float rot[4] = {0.0f, std::sin(a), 0.0f, std::cos(a)};
                st.place(q.type, pos, rot, 0.0);
            }
            std::vector<uint16_t> out;
            engine::build::find_straw_masks(g_pieces, st.pieces(), out);
            return out;
        };
        auto has = [](uint16_t m, int g) { return ((m >> g) & 1) != 0; };
        if (r2 >= 0 && r1 >= 0 && cap >= 0 && hip >= 0 && val >= 0) {
            const auto one = masks({{r2, 0, 0, 0, 0}});
            check(one.size() == 1 && has(one[0], 0) && has(one[0], 1) && has(one[0], 2) && has(one[0], 3) &&
                      has(one[0], 4),
                  "35b a roof alone has its eave, both verges and a ridge");
            const auto row = masks({{r2, 0, 0, 0, 0}, {r2, 2, 0, 0, 0}});
            check(has(row[0], 3) && !has(row[0], 4) && !has(row[1], 3) && has(row[1], 4) && has(row[0], 1) &&
                      has(row[1], 1),
                  "35c two side by side keep their outer verges and lose the pair between them");
            const auto up = masks({{r2, 0, 0, 0, 0}, {r2, 0, 2, 2, 0}});
            check(has(up[0], 1) && !has(up[0], 2) && !has(up[1], 1) && has(up[1], 2),
                  "35d one up the slope from another: one eave at the bottom, one ridge at the top");
            const auto gab = masks({{r2, 0, 0, -1, 0}, {r2, 0, 0, 1, 180}});
            check(has(gab[0], 2) && has(gab[1], 2), "35e two that meet at a peak each lay their half of the ridge");
            const auto odd = masks({{r2, 0, 0, 0, 0}, {r1, 1.5f, 0, -0.5f, 0}});
            check(has(odd[0], 4) && !has(odd[1], 3),
                  "35f a 1 m roof beside half of a 2 m one: it carries on, the 2 m one still ends");
            const auto capped = masks({{r2, 0, 0, -2, 0}, {cap, 0, 2, 0, 0}, {r2, 0, 0, 2, 180}});
            check(!has(capped[0], 2) && !has(capped[2], 2) && !has(capped[1], 1) && !has(capped[1], 2),
                  "35g a cap carries both slopes on: no ridge under its eaves and no eave over their ridges");
            // THE SEAM: every type that can stand beside another has the
            // SAME section at that edge, or a run shows its joins.
            auto section = [&](int type, int axis, float at) {
                std::vector<std::array<float, 2>> v;
                for (const engine::build::PieceDef::Vertex& x : g_pieces[type].draw_verts)
                    if (x.mat > 3.5f && x.mat < 4.5f && x.tan[2] < 0.5f && std::fabs(x.pos[axis] - at) < 1e-4f)
                        v.push_back({x.pos[2 - axis], x.pos[1]});
                std::sort(v.begin(), v.end());
                return v;
            };
            auto gap = [](const std::vector<std::array<float, 2>>& a, const std::vector<std::array<float, 2>>& b) {
                // Each point of the shorter against the nearest of the other.
                float worst = a.empty() || b.empty() ? 1.0f : 0.0f;
                for (const auto& p : a) {
                    float near_ = 1.0f;
                    for (const auto& q : b) near_ = (std::min)(near_, std::hypot(p[0] - q[0], p[1] - q[1]));
                    worst = (std::max)(worst, near_);
                }
                return worst;
            };
            const auto lo = section(r2, 0, -1.0f), hi = section(r2, 0, 1.0f);
            const float g0 = gap(lo, hi), g1 = gap(lo, section(hip, 0, 1.0f)), g2 = gap(lo, section(val, 0, -1.0f));
            std::snprintf(buf, sizeof buf,
                          "35h the straw's section is one curve at every shared side: %.4f m between a roof's two "
                          "sides, %.4f to a hip's, %.4f to a valley's (%zu points)",
                          double(g0), double(g1), double(g2), lo.size());
            check(lo.size() > 20 && g0 < 1e-3f && g1 < 1e-3f && g2 < 1e-3f, buf);
        }
    }

    // 36. WORN STONE (build_block, build.hlsl's worn_stone). What the
    // shader relies on and no still would name: the two faces of an upright
    // corner hold the same points, or it opens there; a vertex near a rim
    // carries a texel of the face OVER that rim, or a joint between two
    // blocks goes back to a black line; and the mesh from afar is cheaper.
    {
        int blocks = 0, open = 0, corner = 0, stray = 0, arris = 0, heavy = 0;
        size_t fine = 0, far_tris = 0;
        for (int t = 0; t < g_pieces.size(); ++t) {
            const engine::build::PieceDef& d = g_pieces[t];
            if (d.kind != engine::build::PieceKind::Block) continue;
            ++blocks;
            fine = (std::max)(fine, d.draw_idx.size() / 3);
            far_tris = (std::max)(far_tris, d.lod_idx.size() / 3);
            if (d.lod_idx.empty() || d.lod_idx.size() * 3 > d.draw_idx.size()) ++heavy;
            for (const auto* mesh : {&d.draw_verts, &d.lod_verts}) {
                for (const engine::build::PieceDef::Vertex& x : *mesh) {
                    if (std::fabs(x.nrm[1]) > 0.5f || x.tan[2] < 0.5f) continue;
                    const int own = std::fabs(x.nrm[0]) > 0.5f ? 0 : 2, side = 2 - own;
                    const float in = (std::min)(x.pos[side] - d.lo[side], d.hi[side] - x.pos[side]);
                    if (in > 0.02f) continue;
                    const bool high = d.hi[side] - x.pos[side] < x.pos[side] - d.lo[side];
                    // The texel over the nearest rim: in the side face's rect,
                    // or the cap's where the top or the foot is nearer.
                    const float up = (std::min)(x.pos[1] - d.lo[1], d.hi[1] - x.pos[1]);
                    if (up > in + 1e-4f) {
                        ++arris;
                        const int word = int(x.tan[1] + 0.5f), tx = word % 64, ty = (word / 64) % 64;
                        bool ok = false;
                        for (size_t k = 0; k < d.faces.size(); ++k) {
                            if (d.verts[k * 4].nrm[side] * (high ? 1.0f : -1.0f) < 0.9f) continue;
                            const engine::build::Face& r = d.faces[k];
                            ok = tx >= int(r.o[0]) && tx < int(r.o[0]) + r.n[0] && ty >= int(r.o[1]) &&
                                 ty < int(r.o[1]) + r.n[1];
                        }
                        if (!ok) ++stray;
                    }
                }
                // EVERY edge of the box, the top's and the foot's too: a
                // point one face has there and the other has not, or has on
                // another row, moves alone and opens a hole (seen as sky
                // through a notch where a joint ran out at the top).
                auto code = [](const engine::build::PieceDef::Vertex& x, int axis) {
                    const int c = int(x.tan[2] + 0.5f);
                    const bool first = std::fabs(x.nrm[0]) > 0.5f ? axis == 2 : axis == 0;
                    return first ? c % 20 : c / 20;
                };
                for (const engine::build::PieceDef::Vertex& x : *mesh) {
                    if (x.tan[2] < 0.5f) continue;
                    int own = 0;
                    for (int k = 1; k < 3; ++k) if (std::fabs(x.nrm[k]) > 0.5f) own = k;
                    for (int k = 0; k < 3; ++k) {
                        if (k == own || (x.pos[k] != d.lo[k] && x.pos[k] != d.hi[k])) continue;
                        const int along = 3 - own - k;
                        ++corner;
                        bool met = false;
                        for (const engine::build::PieceDef::Vertex& y : *mesh)
                            if (y.tan[2] > 0.5f && std::fabs(y.nrm[k]) > 0.5f && y.pos[0] == x.pos[0] &&
                                y.pos[1] == x.pos[1] && y.pos[2] == x.pos[2] &&
                                code(y, along) % 5 == code(x, along) % 5) { met = true; break; }
                        if (!met) ++open;
                    }
                }
            }
        }
        char b36[320];
        std::snprintf(b36, sizeof b36,
                      "36 worn stone: %d blocks; %d of %d edge points missing from the face over the edge; "
                      "%d of %d arris points lit by the wrong face; %zu triangles near at most, %zu far",
                      blocks, open, corner, stray, arris, fine, far_tris);
        check(blocks > 0 && corner > 0 && open == 0 && arris > 0 && stray == 0 && heavy == 0, b36);
    }

    std::fprintf(f, "\n%d failure%s\n", fails, fails == 1 ? "" : "s");
    std::fprintf(f, "%s\n", fails ? "FAIL" : "PASS");
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return fails;
}

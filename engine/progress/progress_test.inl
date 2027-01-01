// --progress-test (ADR-015 phase 5): the progression API, sites.json and the
// save split, headless. build/progress_test.txt says PASS or FAIL per check;
// the exit code is the number of failures. Five parts:
//   A. sites.json's loader and its refusals, on tables it writes itself;
//   B. the world state: types, refusals, a round trip, another world refused;
//   C. the Lua host through THE WINDOW'S OWN PATH -- a fixture script and
//      fixture table, the player stood at a real shrine and a real ruin,
//      update_prompt and pick_up as E calls them, a creature killed by
//      swing_at_creature, every verb answered, a prepared crater committed
//      by the script, a stale one dug afresh, a hook that errors;
//   D. the SHIPPING sites.json and progression.lua end to end;
//   E. the save split, which is the phase's own acceptance test: a character
//      saved in world A loads into world B with its inventory and held set,
//      and B's clock, edits and world state are B's own -- in this process
//      (two worlds of one seed, two folders) and then ACROSS SEEDS, in a
//      second process this one starts (--progress-carry --seed 1), whose
//      character comes back with both worlds' marks.
int run_progress_test(const engine::TestRun& args) {
    const char* cmdline = args.cmdline;
    FILE* f = std::fopen("build/progress_test.txt", "w");
    if (!f) return 1;
    ProgressCheck check{f};
    char buf[512];
    const uint32_t fid = g_world.ground().field_id();
    const std::string root = "build/progress_test";
    // NOTHING OF THE PLAYER'S IS TOUCHED. This test drives the real F6 / F9
    // and F8, and with the default root they wrote `progress_test_w` into
    // build/saves AND build/saves/last.txt -- so the main menu's Continue
    // then opened the test's world as though it were the player's, a player
    // built in it without knowing, and the next run of this test saved a
    // fresh world over the building (2026-12-14). Its saves and its snapshot
    // live under build/progress_test/ now, as --session-test's do under
    // build/session_test/.
    {
        std::error_code ec;
        std::filesystem::remove_all(root + "/saves", ec);
        std::filesystem::remove_all(root + "/snapshots", ec);
    }
    engine::saves::set_root(root + "/saves");
    g_snapshot_root = root + "/snapshots";
    engine::saves::make_dirs(root + "/worlds");
    engine::saves::make_dirs(root + "/characters");
    std::fprintf(f, "--progress-test: ADR-015 phase 5 -- the progression API, sites.json, the save split\n");
    std::fprintf(f, "world %08x (seed %llu), %zu sites placed\n", fid,
                 static_cast<unsigned long long>(engine::SeedGround::world_seed), g_site_info.size());
    if (!g_surv_ok) {
        std::fprintf(f, "VOID: items.json did not load, so there is no character\n");
        std::fclose(f);
        return 1;
    }
    // The world as it starts, to come back to between parts.
    std::string err;
    const std::string pristine = root + "/worlds/pristine";
    g_world_state.clear();
    const bool saved0 = save_world(pristine, err);
    check(saved0, "the starting world saves " + err);

    // --- A. sites.json -------------------------------------------------------
    std::fprintf(f, "\nA. sites.json: the shipping table, and what the loader refuses\n");
    {
        check(g_sites_ok, "the shipping game/data/sites.json loads " + g_site_err);
        const worldgen::SiteTable& st = g_world.ground().table().sites;
        int shrine = -1;
        for (size_t k = 0; k < st.kinds.size(); ++k)
            if (st.kinds[k].name == "satyr_shrine") shrine = int(k);
        const engine::progress::SiteMeaning* sm = g_site_meanings.of(shrine);
        check(sm && sm->verb == engine::progress::SiteVerb::Offer && !sm->accepts.empty() &&
                  sm->accepts[0] == "satyr_offering",
              "the shrine OFFERs and accepts satyr_offering");
        std::vector<std::string> names;
        for (const worldgen::SiteKind& k : st.kinds) names.push_back(k.name);
        auto attempt = [&](const char* json, std::string& why) {
            const std::string p = root + "/sites_fixture.json";
            write_text(p, json);
            engine::progress::SiteMeanings m;
            why.clear();
            return m.load(p.c_str(), names, &g_items, why);
        };
        std::string why;
        bool ok = !attempt("{\"kinds\": {\"satyr_shrin\": {}}}", why) && why.find("satyr_shrin") != std::string::npos;
        check(ok, "a kind archetypes.json has not got is REFUSED by name: " + why);
        ok = !attempt("{\"kinds\": {\"ruin\": {\"interact\": {\"verb\": \"dance\"}}}}", why) &&
             why.find("dance") != std::string::npos;
        check(ok, "a verb outside the vocabulary is refused: " + why);
        ok = !attempt("{\"kinds\": {\"ruin\": {\"interact\": {\"verb\": \"offer\", \"accepts\": [\"no_such\"]}}}}",
                      why) && why.find("no_such") != std::string::npos;
        check(ok, "an offering items.json does not list is refused: " + why);
        ok = !attempt("{\"kinds\": {\"ruin\": {\"interact\": {\"verb\": \"offer\", \"accepts\": []}}}}", why);
        check(ok, "an offer that accepts nothing is refused: " + why);
        ok = attempt("{\"_note\": \"x\", \"kinds\": {\"_c\": 1, \"ruin\": {\"name\": \"R\"}}}", why);
        check(ok, "a key starting with '_' is a comment " + why);
    }

    // --- B. the world state --------------------------------------------------
    std::fprintf(f, "\nB. the world state\n");
    {
        using V = engine::progress::WorldState::Value;
        engine::progress::WorldState ws;
        V n; n.type = V::Number; n.num = 3.5;
        V s; s.type = V::String; s.str = "a string with spaces";
        V b; b.type = V::Bool; b.b = true;
        check(ws.set("boss.satyr_lord", n) && ws.set("breach.site", s) && ws.set("tablet.1", b),
              "a number, a string and a boolean go in");
        check(!ws.set("two words", n) && !ws.set("", n), "a key that is not one word is refused");
        V nl; nl.type = V::String; nl.str = "line\nbreak";
        check(!ws.set("x", nl), "a string with a newline is refused, not mangled");
        const std::string p = root + "/ws.txt";
        std::string e;
        bool mis = false;
        engine::progress::WorldState back;
        check(ws.save(p.c_str(), fid, e) && back.load(p.c_str(), fid, e, mis) && back.size() == 3 &&
                  back.get("boss.satyr_lord")->num == 3.5 && back.get("breach.site")->str == s.str &&
                  back.get("tablet.1")->b,
              "it comes back through a save, typed");
        engine::progress::WorldState other;
        other.set("keep", n);
        check(!other.load(p.c_str(), fid ^ 1u, e, mis) && mis && other.get("keep"),
              "another world's is refused, and what was there stays");
        check(other.load((root + "/no_such_file.txt").c_str(), fid, e, mis) && other.size() == 0,
              "no file is a world where nothing has happened: empty, and true");
    }

    // --- C. the Lua host, through the window's own path ---------------------
    std::fprintf(f, "\nC. events and verbs, through E and the swing (a fixture script and table)\n");
    // COPIED out of the list: D's init_progression builds it again, and a pointer
    // into the old one read freed memory (the player then stood at no shrine).
    const engine::progress::SiteInfo* near_shrine = nearest_site("satyr_shrine", g_spawn.x, g_spawn.z);
    const engine::progress::SiteInfo* near_ruin = nearest_site("ruin", g_spawn.x, g_spawn.z);
    const engine::progress::SiteInfo shrine_is = near_shrine ? *near_shrine : engine::progress::SiteInfo();
    const engine::progress::SiteInfo ruin_is = near_ruin ? *near_ruin : engine::progress::SiteInfo();
    const engine::progress::SiteInfo* shrine = near_shrine ? &shrine_is : nullptr;
    const engine::progress::SiteInfo* ruin = near_ruin ? &ruin_is : nullptr;
    if (!shrine || !ruin) {
        check(false, "this world has a shrine and a ruin to stand at");
    } else {
        std::snprintf(buf, sizeof buf, "nearest shrine %u at (%.0f, %.0f), %.0f m from spawn; ruin %u at (%.0f, %.0f)",
                      shrine->id, shrine->x, shrine->z, std::hypot(shrine->x - g_spawn.x, shrine->z - g_spawn.z),
                      ruin->id, ruin->x, ruin->z);
        std::fprintf(f, "  %s\n", buf);
        const std::string tp = root + "/sites_fixture.json";
        write_text(tp, "{\"kinds\": {\n"
                       " \"satyr_shrine\": {\"name\": \"Test shrine\", \"tier\": 7, \"reach_m\": 30,\n"
                       "   \"interact\": {\"verb\": \"offer\", \"prompt\": \"Offer it\", \"accepts\": [\"strawberry\"]}},\n"
                       " \"ruin\": {\"name\": \"Test ruin\", \"reach_m\": 20,\n"
                       "   \"interact\": {\"verb\": \"read\", \"prompt\": \"Read the stone\"}}}}\n");
        const std::string sp = root + "/progress_fixture.lua";
        write_text(sp,
                   "local P = {}\n"
                   "local function note(k, v) world_state.set('t.' .. k, v) end\n"
                   "function P.on_offering_placed(site, item, player)\n"
                   "  note('offer', site.kind .. '/' .. item .. '/' .. player)\n"
                   "  note('site_name', site.name)\n"
                   "  note('give', give(player, 'wood', 3) or -1)\n"
                   "  local bad, why = give(player, 'no_such_item', 1)\n"
                   "  note('give_bad', bad == nil and why or 'accepted')\n"
                   "  note('within', #players_within(site, 1000))\n"
                   "  note('within_far', #players_within({x = site.x + 5000, y = site.y, z = site.z}, 10))\n"
                   "  local me = player_pos(player)\n"
                   "  note('pos_ok', me ~= nil and math.abs(me.x - site.x) < 40)\n"
                   "  map.mark(site, 'fixture mark')\n"
                   "  local m = sites.meaning(site.kind)\n"
                   "  note('meaning_tier', m and m.tier or -1)\n"
                   "  local n = sites.nearest(site.kind, site)\n"
                   "  note('nearest_is_it', n ~= nil and n.id == site.id)\n"
                   "  note('list_n', #sites.list(site.kind))\n"
                   "  note('get_ok', sites.get(site.id) ~= nil)\n"
                   "  note('clock_ok', clock() > 0)\n"
                   "  journal(player, 'fixture journal line')\n"
                   "end\n"
                   "function P.on_tablet_read(site, player)\n"
                   "  note('tablet', site.kind .. '/' .. player)\n"
                   "  note('prepared', edit.prepare_crater({x = site.x + 45, y = site.y, z = site.z}, 5, 2))\n"
                   "end\n"
                   "function P.on_creature_killed(kind, pos, ev)\n"
                   "  note('kill', kind .. '/' .. ev.killer)\n"
                   "  note('committed', edit.commit_crater({}))\n"
                   "  note('respawn', spawn_creature(kind, pos) ~= nil)\n"
                   "  error('a hook that fails')\n"
                   "end\n"
                   "return P\n");
        engine::progress::SiteMeanings fixture;
        std::vector<std::string> names;
        for (const worldgen::SiteKind& k : g_world.ground().table().sites.kinds) names.push_back(k.name);
        std::string e;
        const bool floaded = fixture.load(tp.c_str(), names, &g_items, e);
        check(floaded, "the fixture table loads " + e);
        g_site_meanings = fixture;
        g_sites_ok = true;
        g_progress_ok = g_progress.init(sp, &g_site_meanings, &g_site_info, &g_world_state, progression_verbs(), e);
        check(g_progress_ok, "the fixture script loads " + e);
        g_world_state.clear();
        new_game(14.0f);
        g_clock.set(2.0 * 86400.0 + 10.0 * 3600.0);
        const int berry = g_items.find("strawberry");
        g_surv.give(berry, 2);
        const bool was_captured = g_captured, was_paused = g_paused;
        g_captured = true;
        g_paused = false;

        // C1. An offering, as E makes it.
        stand_at(shrine->x + 4.0f, shrine->z);
        update_prompt();
        check(g_prompt.find("[E] Offer it (strawberries) -- Test shrine") == 0, "the prompt at the shrine: " + g_prompt);
        const size_t ev0 = g_progress.events();
        pick_up();
        check(item_count("strawberry") == 1, "E took ONE strawberry out of the bag");
        check(g_progress.events() == ev0 + 1, "and raised on_offering_placed once");
        check(ws_text("t.offer") == "satyr_shrine/strawberry/1",
              "the hook saw the site, the item, the player: " + ws_text("t.offer"));
        check(ws_text("t.site_name") == "Test shrine", "a site's name is the table's");
        check(ws_text("t.give") == "3" && item_count("wood") == 3 && g_surv.held("wood"),
              "give() put 3 wood in the bag THROUGH DISCOVERY (wood is held)");
        check(ws_text("t.give_bad").find("items.json") != std::string::npos,
              "give() of an unknown item is nil and why: " + ws_text("t.give_bad"));
        check(ws_text("t.within") == "1" && ws_text("t.within_far") == "0",
              "players_within: the player near the shrine, nobody 5 km off");
        check(ws_text("t.pos_ok") == "true", "player_pos stands where the player stands");
        check(g_surv.marks(fid).size() == 1 && g_surv.marks(fid)[0].label == "fixture mark",
              "map.mark went on the CHARACTER, keyed by this world");
        check(ws_text("t.meaning_tier") == "7", "sites.meaning hands the script the whole row (tier 7)");
        int nshrines = 0;
        for (const engine::progress::SiteInfo& s : g_site_info) nshrines += s.kind_name == "satyr_shrine" ? 1 : 0;
        check(ws_text("t.nearest_is_it") == "true" && ws_text("t.get_ok") == "true" &&
                  ws_text("t.list_n") == std::to_string(nshrines),
              "sites.nearest, sites.get and sites.list (" + ws_text("t.list_n") + " shrines)");
        check(ws_text("t.clock_ok") == "true", "clock() is the game's");
        check(!g_surv.journal().entries().empty() &&
                  g_surv.journal().entries().back().text == "fixture journal line",
              "journal() wrote the player's journal");

        // C2. No offering in the bag: the prompt says what it wants, E does nothing.
        g_surv.inventory().remove(berry, 1);
        update_prompt();
        check(g_prompt.find("Test shrine -- it wants a strawberries") == 0, "with none: " + g_prompt);
        const size_t ev1 = g_progress.events();
        pick_up();
        check(g_progress.events() == ev1, "and E there raises nothing");

        // C3. Far from every site: nothing in reach.
        stand_at(g_spawn.x + 3000.0f, g_spawn.z + 3000.0f);
        const engine::progress::SiteMeaning* none = nullptr;
        check(!site_in_reach(&none), "3 km off, no site is in reach");

        // C4. A tablet, and a crater the script PREPARES there.
        stand_at(ruin->x + 2.0f, ruin->z);
        update_prompt();
        check(g_prompt.find("[E] Read the stone -- Test ruin") == 0, "the prompt at the ruin: " + g_prompt);
        const uint64_t serial0 = g_world.dig_serial();
        pick_up();
        check(ws_text("t.tablet") == "ruin/1", "E raised on_tablet_read: " + ws_text("t.tablet"));
        check(ws_text("t.prepared") == "true" && g_world.dig_prepared(),
              "edit.prepare_crater planned a crater on its worker and HELD it");
        for (int i = 0; i < 200 && !g_world.finish_async_dig(false); ++i) Sleep(5);
        check(g_world.dig_serial() == serial0 && g_world.dig_prepared(),
              "however long it waits, a held plan does not land");

        // C5. A kill, by the player's own swing.
        const int kind = g_creature_table.find("satyr");
        if (kind < 0 || !g_creatures_ok) {
            check(false, "creatures.json has a satyr to kill");
        } else {
            const float at[3] = {g_feet[0], g_feet[1], g_feet[2] + 1.6f};
            const uint32_t id = g_creatures.spawn_at(kind, at, 3.14159f, g_clock.seconds());
            const size_t live0 = g_creatures.live().size();
            engine::mobs::Mob* m = g_creatures.find_live(id);
            float eye[3] = {g_feet[0], g_feet[1] + 1.6f, g_feet[2]};
            float dir[3] = {m->pos[0] - eye[0], m->pos[1] + 0.9f - eye[1], m->pos[2] - eye[2]};
            const float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (int c = 0; c < 3; ++c) dir[c] /= len;
            engine::player::ToolStats tool;
            tool.damage = 1000.0f;  // kills outright, and still a blow a message may carry
            tool.reach_m = 3.0f;
            const size_t err0 = g_progress.errors();
            const bool hit = swing_at_creature(eye, dir, tool);
            check(hit && !g_creatures.find_live(id), "swing_at_creature killed it");
            check(ws_text("t.kill") == "satyr/1", "on_creature_killed: the kind and the killer: " + ws_text("t.kill"));
            check(ws_text("t.committed") == "true" && !g_world.dig_prepared(),
                  "the script's edit.commit_crater released the held plan");
            g_world.finish_async_dig(true);
            check(g_world.dig_serial() == serial0 + 1, "and it LANDED (one dig written)");
            check(ws_text("t.respawn") == "true" && g_creatures.live().size() == live0,
                  "spawn_creature put one back (live count as before the kill)");
            check(g_progress.errors() == err0 + 1 &&
                      g_progress.last_error().find("a hook that fails") != std::string::npos,
                  "a hook that errors is counted and logged, and the game goes on");
            g_creatures.clear();
        }

        // C6. A STALE plan is thrown away by a write, and commit digs afresh.
        {
            const float cx = shrine->x + 60.0f, cz = shrine->z;
            check(g_deeds.prepare(cx, cz, 10.0f, 3.0f), "a crater prepared from C++");
            const uint64_t s0 = g_world.dig_serial(), d0 = g_world.prepared_discarded();
            const float gx = shrine->x - 60.0f, gz = shrine->z;
            g_world.dig(gx, g_world.ground().height(gx, gz), gz, 1.5f, -4.0f, 1);
            check(g_world.prepared_discarded() == d0 + 1 && !g_world.dig_prepared() &&
                      g_world.dig_serial() == s0 + 1,
                  "a dig meanwhile DISCARDS the held plan rather than landing it");
            check(g_deeds.commit(false, false), "commit still succeeds ...");
            g_world.finish_async_dig(true);
            check(g_world.dig_serial() == s0 + 2 && dug_at(cx, cz, 1.0f),
                  "... by digging afresh: the crater is there");
        }
        g_captured = was_captured;
        g_paused = was_paused;
    }

    // --- D. the shipping table and script --------------------------------------
    std::fprintf(f, "\nD. the shipping sites.json and progression.lua\n");
    {
        init_progression();
        check(g_sites_ok && g_progress_ok, "they load " + g_site_err + g_progress_err);
        g_world_state.clear();
        new_game(14.0f);
        const int off = g_items.find("satyr_offering");
        if (shrine && off >= 0) {
            g_surv.give(off, 1);
            const bool was_captured = g_captured;
            g_captured = true;
            stand_at(shrine->x + 3.0f, shrine->z);
            update_prompt();
            check(g_prompt.find("[E] Make an offering (wine-and-horn offering) -- Satyr shrine") == 0,
                  "the prompt: " + g_prompt);
            pick_up();
            g_captured = was_captured;
            check(item_count("satyr_offering") == 0, "the offering left the bag");
            check(ws_text("offerings.satyr_shrine") == "1",
                  "the world records it: offerings.satyr_shrine = " + ws_text("offerings.satyr_shrine"));
            // Phase 6: the shrine's boss answers (--boss-test has the rest).
            check(!g_surv.journal().entries().empty() &&
                      g_surv.journal().entries().back().text.find("answers") != std::string::npos,
                  "and the journal says what answered: " +
                      (g_surv.journal().entries().empty() ? std::string() : g_surv.journal().entries().back().text));
        } else {
            check(false, "a shrine and items.json's satyr_offering");
        }
        const float at[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
        g_progress.creature_killed("satyr", at, 77, 1);
        g_progress.creature_killed("satyr", at, 78, 0);
        check(ws_text("killed.satyr") == "2", "every kill is counted by kind: killed.satyr = " + ws_text("killed.satyr"));
        check(g_progress.errors() == 0, "no script errors " + g_progress.last_error());
    }

    // --- E. the save split ----------------------------------------------------------
    std::fprintf(f, "\nE. a character and a world are saved apart (decision 10)\n");
    const std::string wa = root + "/worlds/A", wb = root + "/worlds/B";
    const std::string hero = root + "/characters/hero.txt";
    const float pax = g_spawn.x + 30.0f, paz = g_spawn.z, pbx = g_spawn.x - 30.0f, pbz = g_spawn.z;
    const double clock_a = 1.0 * 86400.0 + 9.0 * 3600.0, clock_b = 5.0 * 86400.0 + 21.0 * 3600.0;
    using V = engine::progress::WorldState::Value;
    auto name_state = [](const char* n) {
        V v;
        v.type = V::String;
        v.str = n;
        g_world_state.set("w.name", v);
    };
    {
        // World A, and the character made in it.
        WorldLoad r = load_world(pristine);
        check(r.meta && !r.mismatch && g_world_state.size() == 0 && !dug_at(pax, paz, 1.0f),
              "back to the starting world: no state, nothing dug " + r.err);
        g_world.dig(pax, g_world.ground().height(pax, paz) - 1.0f, paz, 2.5f, -4.0f, 1);
        name_state("A");
        new_game(14.0f);
        g_clock.set(clock_a);
        g_surv.give(g_items.find("strawberry"), 7);
        g_surv.give(g_items.find("satyr_offering"), 2);
        const float mk[3] = {pax, 0.0f, paz};
        g_surv.add_mark(fid, mk, "A's mark");
        const bool saved_a = save_world(wa, err) && save_character(hero, err);
        check(saved_a, "world A and the character save " + err);
        const std::string ct = read_text(hero);
        check(ct.find("\nclock ") == std::string::npos && ct.find("held satyr_offering") != std::string::npos,
              "the CHARACTER file holds the held set and no clock");
        check(read_text(wa + "/world.txt").find("clock ") != std::string::npos,
              "the WORLD's world.txt holds the clock");

        // World B: the same seed, its own folder, its own history.
        load_world(pristine);
        g_world.dig(pbx, g_world.ground().height(pbx, pbz) - 1.0f, pbz, 2.5f, -4.0f, 1);
        g_clock.set(clock_b);
        name_state("B");
        const bool saved_b = save_world(wb, err);
        check(saved_b, "world B saves " + err);

        // A different person is playing somewhere else, then the character
        // comes back into B. The live state is made something that is
        // neither A's nor B's first, or "B's state" would pass by standing
        // still (it did, against a mutant that never read world_state.txt).
        name_state("elsewhere");
        new_game(14.0f);
        check(item_count("strawberry") == 0, "(a fresh character holds no strawberries)");
        r = load_world(wb);
        std::string cerr;
        const bool c = load_character(hero, cerr);
        check(r.meta && !r.mismatch && c, "world B, then the character from A, load " + r.err + cerr);
        check(item_count("strawberry") == 7 && item_count("satyr_offering") == 2,
              "the character's INVENTORY came with it (7 strawberries, 2 offerings)");
        check(g_surv.held("satyr_offering") && g_surv.held("strawberry"), "and its HELD SET");
        std::snprintf(buf, sizeof buf, "the CLOCK is B's (day %.0f, %.1f h), not A's and not the character's",
                      std::floor(g_clock.seconds() / 86400.0),
                      std::fmod(g_clock.seconds(), 86400.0) / 3600.0);
        check(std::fabs(g_clock.seconds() - clock_b) < 1.0, buf);
        check(ws_text("w.name") == "B", "the WORLD STATE is B's: w.name = " + ws_text("w.name"));
        check(dug_at(pbx, pbz, 1.0f) && !dug_at(pax, paz, 1.0f), "the EDITS are B's: its hole, not A's");

        // Back to A: the world moves, the character does not.
        r = load_world(wa);
        check(std::fabs(g_clock.seconds() - clock_a) < 1.0 && ws_text("w.name") == "A" &&
                  dug_at(pax, paz, 1.0f) && !dug_at(pbx, pbz, 1.0f),
              "world A comes back as A: its clock, its state, its hole");
        check(item_count("strawberry") == 7, "and loading a world leaves the character alone");

        // Another world's folder is refused whole.
        const std::string alien = root + "/worlds/alien";
        engine::saves::make_dirs(alien);
        engine::saves::WorldMeta am;
        am.name = "alien";
        am.field_id = fid ^ 0x55u;
        am.has_clock = true;
        am.clock = 123.0;
        engine::saves::write_world_meta(alien, am, err);
        r = load_world(alien);
        check(r.mismatch && r.meta && ws_text("w.name") == "A" && std::fabs(g_clock.seconds() - clock_a) < 1.0,
              "a world.txt naming another field id is REFUSED, nothing changed: " + r.err);

        // A pre-split save's clock is reported, never applied.
        const std::string legacy = root + "/legacy_player.txt";
        write_text(legacy, "player 1\nclock 1234.5\nhealth 20\n");
        double lc = -1.0;
        engine::player::Survival probe;
        probe.init(&g_items);
        probe.new_character();
        const double clock_now = g_clock.seconds();
        probe.set_clock(&g_clock);
        check(probe.load(legacy.c_str(), cerr, &lc) && std::fabs(lc - 1234.5) < 1e-3 && g_clock.seconds() == clock_now,
              "an old player.txt's clock is reported (for the world), not applied");
    }
    {
        // F6 and F9 themselves.
        const std::string was_w = g_world_name, was_c = g_char_name;
        g_world_name = "progress_test_w";
        g_char_name = "progress_test_c";
        name_state("F6");
        save_game();
        const std::string wd = engine::saves::world_dir(world_name());
        bool all = true;
        std::string missing;
        const char* files[] = {"world.txt", "edits.bin", "trees.bin", "forage.bin", "drops.bin", "world_state.txt"};
        for (const char* fl : files)
            if (!engine::saves::file_exists(wd + "/" + fl)) { all = false; missing += std::string(" missing ") + fl; }
        if (g_build_ok && !engine::saves::file_exists(wd + "/structures.bin")) { all = false; missing += " structures.bin"; }
        if (g_creatures_ok && !engine::saves::file_exists(wd + "/mobs.bin")) { all = false; missing += " mobs.bin"; }
        check(all && engine::saves::file_exists(engine::saves::character_path(g_char_name)),
              "F6 wrote " + wd + "/ and " + engine::saves::character_path(g_char_name) + missing);
        name_state("changed");
        new_game(14.0f);
        load_game();
        check(ws_text("w.name") == "F6" && item_count("strawberry") == 7, "F9 read both back");
        g_world_name = was_w;
        g_char_name = was_c;
    }
    {
        // The snapshot: a copy of a world, and a character.
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), 0.0f, v);
        name_state("snap");
        const std::string dir = write_snapshot(v);
        check(!dir.empty() && engine::saves::file_exists(dir + "/world.txt") &&
                  engine::saves::file_exists(dir + "/world_state.txt") &&
                  engine::saves::file_exists(dir + "/character.txt") &&
                  engine::saves::file_exists(dir + "/edits.bin"),
              "F8's snapshot is a world (world.txt, world_state.txt, edits.bin) and a character: " + dir);
        name_state("other");
        const WorldLoad r = load_world(dir);
        check(r.meta && ws_text("w.name") == "snap", "and --snapshot's load_world reads it back");
    }

    // --- E2. across seeds, in a second process --------------------------------------
    std::fprintf(f, "\nE2. the same character into ANOTHER SEED (a second process: --progress-carry)\n");
    {
        char exe[MAX_PATH] = {0};
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        const std::string cl = std::string("\"") + exe + "\" --progress-carry --seed " +
                               std::to_string(static_cast<unsigned long long>(engine::SeedGround::world_seed + 1));
        std::remove("build/progress_carry.txt");
        STARTUPINFOA si = {};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi = {};
        std::vector<char> line(cl.begin(), cl.end());
        line.push_back('\0');
        DWORD code = 999;
        if (CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 600000);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        const std::string rep = read_text("build/progress_carry.txt");
        std::fprintf(f, "%s", rep.c_str());
        check(code == 0 && !rep.empty(), "the second process passed (exit " + std::to_string(code) + ")");
        // ... and the character comes back from that world with both worlds' marks.
        new_game(14.0f);
        std::string cerr;
        const bool c = load_character(root + "/characters/hero_back.txt", cerr);
        const std::vector<engine::player::Survival::MapMark> here = g_surv.marks(fid);
        check(c && item_count("strawberry") == 7 && g_surv.mark_count() == 2 && here.size() == 1 &&
                  here[0].label == "A's mark",
              "back from the other seed: the bag as it was, and of its two marks only THIS world's shows here");
    }

    std::fprintf(f, "\n%s: %d failure%s\n", check.fails ? "FAIL" : "PASS", check.fails, check.fails == 1 ? "" : "s");
    std::fclose(f);
    (void)cmdline;
    return check.fails;
}

// --progress-carry: the second half of E2, in a world of ANOTHER seed. Makes
// this world's own history, saves it, then loads the character the first
// process saved and checks it brought its bag and held set and nothing of
// its world. build/progress_carry.txt; the exit code is the failures.
int run_progress_carry(const engine::TestRun& args) {
    const char* cmdline = args.cmdline;
    FILE* f = std::fopen("build/progress_carry.txt", "w");
    if (!f) return 1;
    ProgressCheck check{f};
    const std::string root = "build/progress_test";
    engine::saves::set_root(root + "/saves");   // as the first process: never the player's
    g_snapshot_root = root + "/snapshots";
    const uint32_t fid = g_world.ground().field_id();
    engine::saves::WorldMeta am;
    std::string err;
    const bool have_a = engine::saves::read_world_meta(root + "/worlds/A", am, err);
    char buf[256];
    std::snprintf(buf, sizeof buf, "this is world %08x (seed %llu); world A is %08x (seed %llu)", fid,
                  static_cast<unsigned long long>(engine::SeedGround::world_seed), am.field_id,
                  static_cast<unsigned long long>(am.seed));
    check(have_a && am.field_id != fid, buf);
    if (!g_surv_ok) {
        check(false, "items.json loads");
        std::fclose(f);
        return check.fails;
    }
    // This world's own history -- after new_game, which is a fresh GAME and
    // so sets the clock too.
    new_game(14.0f);
    const float px = g_spawn.x + 20.0f, pz = g_spawn.z;
    g_world.dig(px, g_world.ground().height(px, pz) - 1.0f, pz, 2.5f, -4.0f, 1);
    const double clock_c = 3.0 * 86400.0 + 6.0 * 3600.0;
    g_clock.set(clock_c);
    engine::progress::WorldState::Value v;
    v.type = engine::progress::WorldState::Value::String;
    v.str = "C";
    g_world_state.set("w.name", v);
    const bool saved_c = save_world(root + "/worlds/C", err);
    check(saved_c, "world C (this seed) saves " + err);
    // The character from the first seed, into a session whose bag is empty.
    g_surv.inventory().clear();
    check(item_count("strawberry") == 0, "(the bag is empty before it loads)");
    std::string cerr;
    const bool loaded = load_character(root + "/characters/hero.txt", cerr);
    check(loaded, "the character from the first seed loads " + cerr);
    check(item_count("strawberry") == 7 && item_count("satyr_offering") == 2 && g_surv.held("satyr_offering"),
          "with its inventory and its held set");
    check(std::fabs(g_clock.seconds() - clock_c) < 1.0, "and THIS world's clock, untouched");
    check(ws_text("w.name") == "C" && dug_at(px, pz, 1.0f), "and this world's state and edits, untouched");
    check(g_surv.marks(fid).empty() && g_surv.mark_count() == 1,
          "world A's mark is kept on the character and not shown in this world");
    const WorldLoad r = load_world(root + "/worlds/A");
    check(r.mismatch && r.meta && ws_text("w.name") == "C", "world A's folder is refused here: " + r.err);
    const float mk[3] = {px, 0.0f, pz};
    g_surv.add_mark(fid, mk, "C's mark");
    const bool saved_back = save_character(root + "/characters/hero_back.txt", err);
    check(saved_back, "the character saves again here " + err);
    std::fprintf(f, "  carry: %s, %d failure%s\n", check.fails ? "FAIL" : "PASS", check.fails,
                 check.fails == 1 ? "" : "s");
    std::fclose(f);
    (void)cmdline;
    return check.fails;
}

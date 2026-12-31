// --boss-test (ADR-015 phase 6): the tier-1 loop end to end, through the
// window's own paths -- E at the stone and the shrine, the player's own
// swing -- on the shipping data and script. build/boss_test.txt, exit code =
// failures. The phase's own bar: "a scripted kill grants the Gift to players
// in radius and not outside it, and writes the breach once".
// --guide-test (docs/adr-022-guide-and-hermit.md, phase 1): talking, headless.
// build/guide_test.txt says PASS or FAIL per check; the exit code is the
// number of failures.
//   A. dialogue.json's loader, the shipping table and what it refuses;
//   B. player state: per character, per world, through a save;
//   C. rocks.nearest against a brute-force scan, and a mined-out node skipped;
//   D. the hermit through THE WINDOW'S OWN PATH (update_prompt, pick_up,
//      talk_frame) with the shipping progression.lua: the rebuke with no
//      pick, a conversation walked away from revealing nothing, the copper
//      heard to its end and marked, `again` after, the axe and the relations
//      leaving him alone, and what he told kept through a save.
int run_guide_test(const engine::TestRun&) {
    std::remove("build/guide_test.txt");
    FILE* f = std::fopen("build/guide_test.txt", "w");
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
    const std::string root = "build/guide_test";
    engine::saves::make_dirs(root);
    const uint32_t fid = g_world.ground().field_id();
    init_progression();
    std::fprintf(f, "--guide-test: ADR-022 phase 1 -- dialogue, player state, the hermit and the copper\n");
    std::fprintf(f, "world %08x (seed %llu), spawn (%.0f, %.0f)\n", fid,
                 static_cast<unsigned long long>(engine::SeedGround::world_seed), g_spawn.x, g_spawn.z);
    check(g_surv_ok && g_creatures_ok && g_progress_ok && g_dialogue_ok,
          "items, creatures, progression.lua and dialogue.json are up " + g_progress_err + g_dialogue_err);
    if (!(g_surv_ok && g_creatures_ok && g_progress_ok && g_dialogue_ok)) {
        std::fclose(f);
        return 1;
    }
    g_world_state.clear();

    // --- A. dialogue.json --------------------------------------------------
    std::fprintf(f, "\nA. dialogue.json\n");
    {
        const jsonlite::Value* row = g_dialogue.npc("hermit");
        check(row && row->has("rebuke") && row->has("first") && row->has("again") && row->has("reveal"),
              "the shipping table has the hermit's row: rebuke, first, again, reveal");
        const int hk = g_creature_table.find("hermit");
        check(hk >= 0 && g_creature_table.kinds[size_t(hk)].npc, "creatures.json's hermit is an npc");
        std::vector<std::string> kinds;
        for (const engine::mobs::CreatureKind& k : g_creature_table.kinds) kinds.push_back(k.id);
        auto attempt = [&](const std::string& json, std::string& why) {
            const std::string p = root + "/dialogue_fixture.json";
            write_text(p, json);
            engine::progress::DialogueTable t;
            why.clear();
            return t.load(p.c_str(), &g_items, &kinds, why);
        };
        const std::string ok_convo = "\"c\": {\"speaker\": \"S\", \"lines\": [\"one\"]}";
        std::string why;
        // EVERY attempt before the check that reads `why`: an argument list
        // is unsequenced, and MSVC built the message from the LAST attempt's
        // why (CLAUDE.md's out-parameter gotcha).
        bool r = attempt("{\"conversations\": {" + ok_convo + ", \"_x\": 1}}", why);
        check(r, "a minimal table loads " + why);
        r = attempt("{\"conversations\": {\"c\": {\"speaker\": \"S\", \"lines\": []}}}", why);
        check(!r && why.find("no lines") != std::string::npos, "a conversation with no lines is refused: " + why);
        r = attempt("{\"conversations\": {\"c\": {\"speaker\": \"\", \"lines\": [\"a\"]}}}", why);
        check(!r && why.find("no speaker") != std::string::npos, "a conversation with no speaker is refused: " + why);
        r = attempt("{\"conversations\": {\"c\": {\"speaker\": \"S\", \"lines\": [\"a\\nb\"]}}}", why);
        check(!r && why.find("newline") != std::string::npos, "a line with a newline is refused: " + why);
        r = attempt("{\"conversations\": {" + ok_convo + "}, \"npcs\": {\"hermitt\": {}}}", why);
        check(!r && why.find("hermitt") != std::string::npos, "an npc that is no creature kind is refused by name: " + why);
        r = attempt("{\"conversations\": {" + ok_convo + "}, \"npcs\": {\"hermit\": {\"earned_by\": [\"no_pick\"]}}}", why);
        check(!r && why.find("no_pick") != std::string::npos, "an earned_by item items.json has not got is refused: " + why);
        r = attempt("{\"conversations\": {" + ok_convo + "}, \"npcs\": {\"hermit\": {\"first\": \"nope\"}}}", why);
        check(!r && why.find("nope") != std::string::npos, "a `first` naming no conversation is refused: " + why);
        std::string e;
        const float at0[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
        r = talk_start(1, "no_such_conversation", 0, at0, e);
        check(!r && !talk_open() && e.find("no_such_conversation") != std::string::npos,
              "dialogue.start of a conversation the table has not got opens nothing: " + e);
    }

    // --- B. player state ---------------------------------------------------
    std::fprintf(f, "\nB. player state: per character, per world, through a save\n");
    {
        using V = engine::progress::WorldState::Value;
        new_game(14.0f);
        V b; b.type = V::Bool; b.b = true;
        V n; n.type = V::Number; n.num = 2.5;
        V s; s.type = V::String; s.str = "a few words";
        g_surv.player_state(fid).set("told.hermit", b);
        g_surv.player_state(fid).set("guide.n", n);
        g_surv.player_state(fid ^ 7u).set("other.world", s);
        const std::string cp = root + "/character.txt";
        std::string e;
        const bool saved = g_surv.save(cp.c_str(), e);
        g_surv.new_character();
        check(g_surv.player_state_of(fid) == nullptr, "a new character knows nothing of any world");
        const bool loaded = g_surv.load(cp.c_str(), e);
        const engine::progress::WorldState* ps = g_surv.player_state_of(fid);
        const engine::progress::WorldState* po = g_surv.player_state_of(fid ^ 7u);
        check(saved && loaded && ps && ps->get("told.hermit") && ps->get("told.hermit")->b && ps->get("guide.n") &&
                  ps->get("guide.n")->num == 2.5 && po && po->get("other.world") &&
                  po->get("other.world")->str == "a few words",
              "it comes back through the character's save, typed, each world's apart " + e);
        check(!ps || !ps->get("other.world"), "another world's keys are not this one's");
        new_game(14.0f);
    }

    // --- C. rocks.nearest ----------------------------------------------------
    std::fprintf(f, "\nC. rocks.nearest\n");
    const engine::SeedGround& W = g_world.ground();
    int cu = -1;
    for (size_t k = 0; k < W.table().rocks.kinds.size(); ++k)
        if (W.table().rocks.kinds[k].name == "copper_outcrop") cu = int(k);
    check(cu >= 0, "archetypes.json has copper_outcrop");
    {
        std::vector<engine::progress::Verbs::RockSpot> got;
        std::string why;
        const float from[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
        const bool ok = rocks_nearest("copper_outcrop", from, 3, 3000.0f, got, why);
        // The truth: every copper rock in a square of cells covering 3 km.
        std::vector<float> brute;
        if (cu >= 0) {
            const float cell = W.table().rocks.kinds[size_t(cu)].cell;
            const int ci = int(std::floor(g_spawn.x / cell)), cj = int(std::floor(g_spawn.z / cell));
            const int h = int(3000.0f / cell) + 1;
            std::vector<worldgen::RockInstance> all;
            worldgen::rocks_in_cells(W.world(), W.params(), W.table(), cu, ci - h, cj - h, ci + h + 1, cj + h + 1, all);
            for (const worldgen::RockInstance& r : all) {
                const float d = std::hypot(r.x - g_spawn.x, r.z - g_spawn.z);
                if (d <= 3000.0f) brute.push_back(d);
            }
            std::sort(brute.begin(), brute.end());
        }
        bool same = ok && got.size() == (std::min)(brute.size(), size_t(3));
        std::string ds;
        for (size_t i = 0; i < got.size(); ++i) {
            const float d = std::hypot(got[i].x - g_spawn.x, got[i].z - g_spawn.z);
            same = same && i < brute.size() && std::fabs(d - brute[i]) < 0.01f;
            ds += num(" %.0f", d);
        }
        check(same, "the 3 copper nodes nearest the spawn, nearest first, match a brute-force scan (m:" + ds + ")");
        // Mine the nearest out: it is skipped, and the next three answer.
        if (ok && !got.empty()) {
            const uint64_t first = got[0].id;
            g_mining.strike(first, 10.0f, 1, 1.0e6f);
            std::vector<engine::progress::Verbs::RockSpot> again;
            rocks_nearest("copper_outcrop", from, 3, 3000.0f, again, why);
            bool skipped = !again.empty();
            for (const engine::progress::Verbs::RockSpot& r : again) skipped = skipped && r.id != first;
            check(skipped && again[0].id == (got.size() > 1 ? got[1].id : 0),
                  "a node mined out is skipped and the next nearest takes its place");
            g_mining.clear();
        }
        const bool rn = rocks_nearest("copper_outcropp", from, 3, 3000.0f, got, why);
        check(!rn && why.find("copper_outcropp") != std::string::npos,
              "a kind archetypes.json has not got is an error, by name: " + why);
    }

    // --- D. the hermit, through the window's own path ------------------------
    std::fprintf(f, "\nD. the hermit, through E\n");
    const int hk = g_creature_table.find("hermit");
    const bool was_cap = g_captured, was_pause = g_paused, was_walk = g_walk;
    g_captured = true;
    g_paused = false;
    new_game(14.0f);
    stand_at(g_spawn.x, g_spawn.z);
    g_camera.pitch = 0.0f;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float fl = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
    float hat[3] = {g_feet[0] + 2.2f * fwd[0] / fl, 0.0f, g_feet[2] + 2.2f * fwd[2] / fl};
    hat[1] = g_world.ground_below(hat[0], hat[2], g_feet[1] + 5.0f);
    const uint32_t hermit = hk >= 0 ? g_creatures.spawn_at(hk, hat, 0.0f, g_clock.seconds()) : 0u;
    check(hermit != 0, num("the hermit stands 2.2 m in front of the player, at (%.1f, %.1f, %.1f)", hat[0], hat[1], hat[2]));
    const engine::progress::Conversation* rebuke = g_dialogue.find("hermit_rebuke");
    const engine::progress::Conversation* copper = g_dialogue.find("hermit_copper");
    const engine::progress::Conversation* again_c = g_dialogue.find("hermit_again");
    auto spoken = [&]() {
        size_t n = 0;
        for (const engine::player::JournalEntry& e : g_surv.journal().entries())
            n += e.cat == engine::player::JournalCat::Dialogue ? 1 : 0;
        return n;
    };
    auto ore_marks = [&]() {
        std::vector<engine::player::Survival::MapMark> out;
        for (const engine::player::Survival::MapMark& m : g_surv.marks(fid))
            if (m.kind == "ore") out.push_back(m);
        return out;
    };
    // Hear a conversation through: E until it closes. The count of presses.
    auto hear_out = [&]() {
        int presses = 0;
        while (talk_open() && presses < 50) { pick_up(); ++presses; }
        return presses;
    };
    if (hermit && rebuke && copper && again_c) {
        // D1. No pick ever held: the rebuke, and nothing else.
        update_prompt();
        check(g_prompt == "[E] Talk to the stranger", "facing him, the prompt says so: " + g_prompt);
        const size_t s0 = spoken();
        pick_up();
        check(talk_open() && g_talk.id == "hermit_rebuke" && g_talk.creature == hermit,
              "E with no pick ever held: he starts the rebuke (" + g_talk.id + ")");
        update_prompt();
        check(g_prompt.empty(), "while he talks the prompt line is quiet");
        const int presses = hear_out();
        check(!talk_open() && presses == int(rebuke->lines.size()),
              num("E went through his %.0f lines and closed it (%.0f presses)", double(rebuke->lines.size()), presses));
        check(spoken() - s0 == rebuke->lines.size(), "every line he said is in the journal");
        check(ore_marks().empty() && !g_surv.player_state(fid).get("told.hermit"),
              "the rebuke marks nothing and tells nothing");

        // D2. A pick once held (and no longer in the bag): he talks -- but
        // walking away mid-way reveals nothing.
        const int horn = g_items.find("horn_pick");
        g_surv.give(horn, 1);
        g_surv.inventory().remove(horn, 1);
        check(g_surv.held("horn_pick") && g_surv.inventory().count_of(horn) == 0,
              "the horn pick has been held, and is not in the bag now");
        pick_up();
        check(talk_open() && g_talk.id == "hermit_copper", "with a pick once held he tells of the copper (" + g_talk.id + ")");
        pick_up();
        const float home[2] = {g_feet[0], g_feet[2]};
        g_feet[0] = home[0] - 9.0f * fwd[0] / fl;
        g_feet[2] = home[1] - 9.0f * fwd[2] / fl;
        talk_frame();
        check(!talk_open() && ore_marks().empty() && !g_surv.player_state(fid).get("told.hermit"),
              "walking 9 m off mid-way abandons it: no mark, nothing told");
        g_feet[0] = home[0];
        g_feet[2] = home[1];

        // D3. Heard to the end: the three copper nodes nearest HIM marked.
        const uint64_t heard0 = g_talks_heard;
        pick_up();
        const int p2 = hear_out();
        const std::vector<engine::player::Survival::MapMark> ores = ore_marks();
        std::vector<engine::progress::Verbs::RockSpot> want;
        std::string why;
        const engine::mobs::Mob* hm = g_creatures.find_live(hermit);
        const float hp[3] = {hm ? hm->pos[0] : hat[0], hm ? hm->pos[1] : hat[1], hm ? hm->pos[2] : hat[2]};
        rocks_nearest("copper_outcrop", hp, 3, 3000.0f, want, why);
        bool match = ores.size() == want.size() && !want.empty();
        std::string ds;
        for (size_t i = 0; match && i < ores.size(); ++i) {
            match = std::fabs(ores[i].pos[0] - want[i].x) < 0.01f && std::fabs(ores[i].pos[2] - want[i].z) < 0.01f &&
                    ores[i].by == engine::player::Survival::MarkBy::Script && ores[i].label == "Copper";
            ds += num(" %.0f", std::hypot(want[i].x - hp[0], want[i].z - hp[2]));
        }
        check(g_talks_heard == heard0 + 1 && p2 == int(copper->lines.size()),
              num("heard to its last line (%.0f presses)", p2));
        check(match, num("%.0f copper nodes marked, the ones nearest him, as the script's (m:", double(ores.size())) + ds + ")");
        check(g_surv.player_state(fid).get("told.hermit") != nullptr, "and he has told this character");
        check(!g_surv.remove_player_mark(fid, ores.empty() ? 0u : ores[0].id), "the player cannot remove a mark he gave");

        // D4. After that: `again`, and nothing new.
        pick_up();
        check(talk_open() && g_talk.id == "hermit_again", "spoken to again: the short answer (" + g_talk.id + ")");
        hear_out();
        check(ore_marks().size() == ores.size(), "and no more marks");

        // D5. Nobody touches him.
        const float h0 = hm ? hm->health : -1.0f;
        const int axe = g_items.find("axe");
        float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
        const float dir[3] = {fwd[0], -0.25f, fwd[2]};
        const bool struck = axe >= 0 && swing_at_creature(eye, dir, g_items[axe].tool);
        hm = g_creatures.find_live(hermit);
        const float h1 = hm ? hm->health : -1.0f;
        check(!struck && hm && h1 == h0, num("an axe swung at him takes nothing (health %.0f -> %.0f)", h0, h1));
        // ... and that is the FLAG, not a swing that missed: the same swing
        // with him made an ordinary creature for a moment does land.
        if (hk >= 0) {
            g_creature_table.kinds[size_t(hk)].npc = false;
            const bool struck2 = axe >= 0 && swing_at_creature(eye, dir, g_items[axe].tool);
            g_creature_table.kinds[size_t(hk)].npc = true;
            hm = g_creatures.find_live(hermit);
            const float h2 = hm ? hm->health : -1.0f;
            check(struck2 && h2 < h1, num("the control: not an npc, the same swing lands (%.0f -> %.0f)", h1, h2));
            if (engine::mobs::Mob* hw = g_creatures.find_live(hermit)) hw->health = h0;
        }
        const int sheep = g_creature_table.find("amalthea"), goat = g_creature_table.find("goat"),
                  satyr = g_creature_table.find("satyr"), cyclops = g_creature_table.find("cyclops");
        // `foreign` is a kind of another biome's: the forest's cyclops, not the satyr,
        // which has shared the goat's meadows since it took the mimic's place.
        check(sheep >= 0 && goat >= 0 && satyr >= 0 && cyclops >= 0 && !g_creature_table.fears(sheep, hk) &&
                  g_creature_table.fears(sheep, satyr) && !g_creature_table.hunts(goat, hk) &&
                  g_creature_table.hunts(goat, cyclops) && !g_creature_table.hunts(goat, satyr),
              "the sheep fear `any` and the goat hunts what is foreign -- and neither means him");

        // D6. What he told is the character's, through a save; and per world.
        const std::string cp = root + "/told.txt";
        std::string e;
        g_surv.save(cp.c_str(), e);
        g_surv.new_character();
        g_surv.load(cp.c_str(), e);
        pick_up();
        check(talk_open() && g_talk.id == "hermit_again", "after a save and a load he still knows he told them");
        hear_out();
        g_surv.new_character();
        g_surv.give(horn, 1);
        pick_up();
        check(talk_open() && g_talk.id == "hermit_copper", "a new character (with a pick) is told afresh");
        hear_out();
        g_creatures.kill(hermit);
    }
    // --- E. the hut (phase 2): a layer 11 site, put up on the way there ------
    std::fprintf(f, "\nE. the hermit's hut: the site, the prefab, the world's pieces\n");
    {
        const worldgen::SiteTable& st = g_world.ground().table().sites;
        const worldgen::SeedWorld& sw = g_world.ground().world();
        int nhut = 0;
        const engine::progress::SiteInfo* hut = nullptr;
        for (const engine::progress::SiteInfo& si : g_site_info)
            if (si.kind_name == "hermit_hut") { ++nhut; hut = &si; }
        const float hd = hut ? std::hypot(hut->x - g_spawn.x, hut->z - g_spawn.z) : -1.0f;
        std::string biome = "?";
        if (hut)
            for (const worldgen::SeedWorld::Site& ws : sw.sites)
                if (ws.id == hut->id && ws.biome >= 0) biome = g_world.ground().table()[size_t(ws.biome)].name;
        float amin = 0.0f, amax = 0.0f;
        for (const worldgen::SiteKind& sk : st.kinds)
            if (sk.name == "hermit_hut") { amin = sk.anchor_min_m; amax = sk.anchor_max_m; }
        check(nhut == 1 && hd >= amin && hd <= amax && biome == "meadows",
              num("one hut in the world, %.0f m from the spawn (%.0f-%.0f), in ", hd, amin, amax) + biome);
        if (hut) {
            std::fprintf(f, "  the hut's site %u at (%.1f, %.1f, %.1f)\n", hut->id, hut->x, hut->y, hut->z);
            g_world_state.clear();
            new_game(14.0f);
            const size_t before = g_structures.pieces().size();
            const uint64_t prefab0 = g_prefab_pieces;
            const std::string bkey = "built." + std::to_string(hut->id);
            // Out of reach of discovery (map.json's discover_m): nothing.
            g_explore_have_last = false;
            stand_at(hut->x + g_map_tuning.discover_m + 40.0f, hut->z);
            explore_frame();
            check(g_structures.pieces().size() == before && !g_world_state.get(bkey),
                  num("%.0f m off, nothing is put up", g_map_tuning.discover_m + 40.0f));
            // Within it, by the window's own path (explore_frame, on foot).
            stand_at(hut->x + 40.0f, hut->z);
            explore_frame();
            const size_t placed = g_structures.pieces().size() - before;
            const engine::build::Prefab* pf = g_prefabs_ok ? g_prefabs.find("hermit_hut") : nullptr;
            check(g_world_state.get(bkey) && pf && placed == pf->pieces.size() &&
                      g_prefab_pieces - prefab0 == placed,
                  num("40 m off it is put up: %.0f pieces, the prefab's %.0f", double(placed),
                      pf ? double(pf->pieces.size()) : -1.0));
            // Every one the world's; the deck one height, on or over the pad.
            int world = 0, floors = 0;
            float fy0 = 0.0f, fspread = 0.0f;
            uint32_t a_wall = 0, a_fire = 0;
            for (size_t i = before; i < g_structures.pieces().size(); ++i) {
                const engine::build::Placed& q = g_structures.pieces()[i];
                world += q.world ? 1 : 0;
                const std::string& pid = g_pieces[q.type].id;
                if (pid == "wood_floor_2x2") {
                    if (!floors) fy0 = q.pos[1];
                    fspread = (std::max)(fspread, std::fabs(q.pos[1] - fy0));
                    ++floors;
                }
                if (pid == "wood_wall_2x2" && !a_wall) a_wall = q.id;
                if (pid == "campfire") a_fire = q.id;
            }
            check(world == int(placed), num("every piece is the world's (%.0f of %.0f)", world, double(placed)));
            check(floors == 4 && fspread < 0.001f && fy0 >= hut->y - 0.05f,
                  num("the deck is one height (%.3f m apart), %.2f m over the pad", fspread, fy0 - hut->y));
            // The hermit, by his fire.
            const engine::progress::WorldState::Value* nv = g_world_state.get("npc." + std::to_string(hut->id));
            const uint32_t hid = nv ? uint32_t(nv->num) : 0u;
            const engine::mobs::Mob* hm = hid ? g_creatures.find_live(hid) : nullptr;
            const engine::build::Placed* fire = a_fire ? g_structures.find(a_fire) : nullptr;
            const float fd = hm && fire ? std::hypot(hm->pos[0] - fire->pos[0], hm->pos[2] - fire->pos[2]) : -1.0f;
            // Beside it, not in it (a player found him standing on the flames).
            check(hm && hk >= 0 && hm->kind == hk && fd >= 2.5f && fd < 4.5f,
                  num("the hermit is put down beside his fire, not in it (%.1f m from it)", fd));
            // The fire never burns down: full now, and a hundred days on.
            const double now = g_clock.seconds();
            g_structures.tick_fuel(now + 100.0 * 86400.0);
            const engine::build::PieceDef* fdef = fire ? &g_pieces[fire->type] : nullptr;
            check(fire && fdef && !fire->out && g_structures.fuel_left(a_fire, now + 100.0 * 86400.0) >= float(fdef->fuel_max),
                  "his fire is lit, and a hundred days later still full");
            g_structures.tick_fuel(now);
            // No blow takes his hut down, and the hammer will not.
            const engine::build::Placed* wall = a_wall ? g_structures.find(a_wall) : nullptr;
            const float wh = wall ? wall->health : -1.0f;
            const bool down = a_wall && build_take_blow(a_wall, 1.0e6f);
            wall = a_wall ? g_structures.find(a_wall) : nullptr;
            check(!down && wall && wall->health == wh, "a blow of a million takes nothing off a wall of his");
            if (wall) {
                // Stand in the middle of the hut and look at that wall.
                const float target[3] = {wall->pos[0], wall->pos[1] + 1.0f, wall->pos[2]};
                g_walk = true;
                g_feet[0] = hut->x;
                g_feet[2] = hut->z;
                g_feet[1] = fy0 + 0.12f;
                g_camera.x = hut->x;
                g_camera.y = g_feet[1] + 1.55f;
                g_camera.z = hut->z;
                g_camera.pitch = 0.0f;
                float best = -2.0f, best_yaw = 0.0f;
                for (int d = 0; d < 360; ++d) {
                    g_camera.yaw = float(d) * 0.017453293f;
                    float fw[3], rt[3], upv[3];
                    g_camera.basis(fw, rt, upv);
                    const float dx = target[0] - g_camera.x, dz = target[2] - g_camera.z, dl = std::hypot(dx, dz);
                    const float dot = (fw[0] * dx + fw[2] * dz) / (dl > 1e-4f ? dl : 1.0f);
                    if (dot > best) { best = dot; best_yaw = g_camera.yaw; }
                }
                g_camera.yaw = best_yaw;
                const size_t n0 = g_structures.pieces().size();
                g_hud_msgs.clear();
                build_remove();
                const std::string said = g_hud_msgs.empty() ? std::string() : g_hud_msgs.back();
                check(g_structures.pieces().size() == n0 && g_structures.find(a_wall) &&
                          said.find("not yours") != std::string::npos,
                      "the hammer will not take one back: " + said);
            }
            // Once a world: a second coming-near puts up nothing more.
            const size_t n1 = g_structures.pieces().size();
            g_progress.site_discovered(*hut, 1);
            check(g_structures.pieces().size() == n1, "a second discovery puts up nothing more");
            // The world's through a save.
            const std::string sp = root + "/structures.bin";
            std::string e;
            bool mis = false;
            const bool sv = g_structures.save(sp.c_str(), fid, e);
            const size_t total = g_structures.pieces().size();
            const bool ld = g_structures.load(sp.c_str(), fid, e, mis);
            int world2 = 0;
            for (const engine::build::Placed& q : g_structures.pieces()) world2 += q.world ? 1 : 0;
            check(sv && ld && g_structures.pieces().size() == total && world2 == world,
                  num("through a save (BUILD005) the %.0f world-owned pieces come back the world's", world2) + e);
            build_world_changed();
            // And E beside him talks, at his own hut.
            if (hm) {
                stand_at(hm->pos[0] + 1.6f, hm->pos[2]);
                g_camera.pitch = 0.0f;
                float best = -2.0f, best_yaw = 0.0f;
                for (int d = 0; d < 360; ++d) {
                    g_camera.yaw = float(d) * 0.017453293f;
                    float fw[3], rt[3], upv[3];
                    g_camera.basis(fw, rt, upv);
                    const float dot = -fw[0];   // towards -x, where he stands
                    if (dot > best) { best = dot; best_yaw = g_camera.yaw; }
                }
                g_camera.yaw = best_yaw;
                update_prompt();
                check(g_prompt == "[E] Talk to the stranger", "beside him at his hut the prompt says so: " + g_prompt);
            }
            // Stills: the hut from in front of its door, by day and at dusk,
            // with the player's own body out of the picture.
            {
                const float r = float(hut->id % 4u) * 1.5707963f;   // progression.lua's yaw
                const float fx = -std::sin(r), fz = -std::cos(r);     // the door's side
                const float side[2] = {fz, -fx};
                g_camera.x = hut->x + fx * 12.0f + side[0] * 3.0f;
                g_camera.z = hut->z + fz * 12.0f + side[1] * 3.0f;
                g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, hut->y + 30.0f) + 1.7f;
                g_camera.yaw = std::atan2(hut->x - g_camera.x, hut->z - g_camera.z);
                g_camera.pitch = 0.02f;
                g_walk = false;
                const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
                const float hour0 = g_renderer.time_of_day();
                const char* names[2] = {"build/guide_hut.bmp", "build/guide_hut_dusk.bmp"};
                const float hours[2] = {11.0f, 20.6f};
                for (int i = 0; i < 2; ++i) {
                    g_renderer.set_time_of_day(hours[i]);
                    build_lights_frame();   // the fire and the candle as lights
                    for (int k = 0; k < 30; ++k) publish_creatures(1.0f / 30.0f, from);
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    std::string e2;
                    const bool shot = g_renderer.capture(v, names[i], e2);
                    std::fprintf(f, "  %s: %s --cam %.2f %.2f %.2f %.4f %.4f %s\n", names[i], shot ? "written" : "NOT written",
                                 g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch, e2.c_str());
                }
                g_renderer.set_time_of_day(hour0);
            }
        }
    }

    // --- F. the eagle's body (phase 3): measured on its skinned vertices ------
    std::fprintf(f, "\nF. Aetos Dios's body and poses (CPU-skinned, in metres as drawn)\n");
    if (!g_guide_model) {
        check(false, "the eagle's model was built " + g_guide_err);
    } else {
        const engine::CharacterModel& M = *g_guide_model;
        check(M.joints.size() == 19 && M.vertices.size() > 1000, num("built from guide.json: %.0f joints, %.0f vertices",
                                                                       double(M.joints.size()), double(M.vertices.size())));
        // Every vertex through this frame's bones, as the vertex shader does.
        struct Box { float lo[3], hi[3]; };
        auto skinned = [&](const engine::BirdAnimator& an) {
            std::vector<float> bones;
            const float at[3] = {0, 0, 0};
            an.skin(at, 0.0f, 0.0f, 0.0f, bones);
            Box bx = {{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
            for (const engine::CharacterVertex& v : M.vertices) {
                float p[3] = {0, 0, 0};
                for (int k = 0; k < 4; ++k) {
                    if (!v.weights[k]) continue;
                    const float w = float(v.weights[k]) / 255.0f, *m = &bones[size_t(v.joints[k]) * 12];
                    for (int r = 0; r < 3; ++r)
                        p[r] += w * (m[r * 4] * v.pos[0] + m[r * 4 + 1] * v.pos[1] + m[r * 4 + 2] * v.pos[2] + m[r * 4 + 3]);
                }
                for (int r = 0; r < 3; ++r) { bx.lo[r] = (std::min)(bx.lo[r], p[r]); bx.hi[r] = (std::max)(bx.hi[r], p[r]); }
            }
            return bx;
        };
        engine::BirdAnimator an;
        an.bind(&M, g_guide_rig);
        an.set_scale(g_guide_scale);
        // Spread: soaring, tip to tip is the body's span at the drawn scale.
        an.snap(engine::BirdAnimator::kSoar);
        an.update(1.0f / 30.0f, engine::BirdAnimator::kSoar, false);
        const Box soar = skinned(an);
        const float span = soar.hi[0] - soar.lo[0], want = g_guide_body.span * g_guide_scale;
        check(span > 0.9f * want && span < 1.06f * want, num("soaring he spans %.2f m (guide.json %.2f)", span, want));
        // Perched: on his feet, the wings folded to his sides.
        an.snap(engine::BirdAnimator::kPerch);
        an.update(1.0f / 30.0f, engine::BirdAnimator::kPerch, false);
        const Box perch = skinned(an);
        const float width = (std::max)(-perch.lo[0], perch.hi[0]);
        check(perch.lo[1] > -0.025f && perch.lo[1] < 0.025f,
              num("perched his talons are on the ground (lowest %.3f m)", perch.lo[1]));
        check(perch.hi[1] > 0.9f && perch.hi[1] < 1.4f, num("... and he stands %.2f m tall", perch.hi[1]));
        check(width < 0.40f, num("... with his wings folded within %.2f m of his middle", width));
        // Flapping: the wrist rises and falls through a beat.
        an.snap(engine::BirdAnimator::kFlap);
        float wlo = 1e9f, whi = -1e9f;
        for (int k = 0; k < 30; ++k) {
            an.update(1.0f / 60.0f, engine::BirdAnimator::kFlap, false);
            float w[3];
            an.joint_pos(g_guide_rig.wing[0][2], w);
            wlo = (std::min)(wlo, w[1] * g_guide_scale);
            whi = (std::max)(whi, w[1] * g_guide_scale);
        }
        check(whi - wlo > 0.5f, num("a wingbeat swings his wrist through %.2f m", whi - wlo));
        // Talking works the beak; silent, it closes.
        an.snap(engine::BirdAnimator::kPerch);
        float jaw = 0.0f;
        for (int k = 0; k < 60; ++k) {
            an.update(1.0f / 60.0f, engine::BirdAnimator::kPerch, true);
            jaw = (std::max)(jaw, an.jaw_open());
        }
        for (int k = 0; k < 30; ++k) an.update(1.0f / 60.0f, engine::BirdAnimator::kPerch, false);
        check(jaw > 0.15f && an.jaw_open() < 0.02f, num("talking opens his beak (%.2f rad), silent it closes (%.3f)", jaw,
                                                        an.jaw_open()));
        // The cross-fade: a moment in, two poses; two seconds in, one.
        an.snap(engine::BirdAnimator::kPerch);
        for (int k = 0; k < 5; ++k) an.update(1.0f / 30.0f, engine::BirdAnimator::kFlare, false);
        const float mid = an.weight(engine::BirdAnimator::kFlare);
        for (int k = 0; k < 60; ++k) an.update(1.0f / 30.0f, engine::BirdAnimator::kFlare, false);
        check(mid > 0.1f && mid < 0.9f && an.weight(engine::BirdAnimator::kFlare) > 0.99f,
              num("poses cross-fade: a sixth of a second in %.2f of the flare, two seconds in %.2f", mid,
                  an.weight(engine::BirdAnimator::kFlare)));
        // Stills, at the spawn: perched and talking, and soaring.
        if (g_guide_model_index >= 0) {
            g_walk = false;
            g_camera.x = g_spawn.x;
            g_camera.z = g_spawn.z;
            g_camera.y = g_world.ground_below(g_camera.x, g_camera.z, g_spawn.ground + 40.0f) + 1.9f;
            g_camera.yaw = 0.5f;
            g_camera.pitch = -0.10f;
            float fw[3], rt[3], upv[3];
            g_camera.basis(fw, rt, upv);
            const float fl = std::hypot(fw[0], fw[2]);
            const float fx = fw[0] / fl, fz = fw[2] / fl;
            const char* names[2] = {"build/guide_eagle_perch.bmp", "build/guide_eagle_soar.bmp"};
            const int poses[2] = {engine::BirdAnimator::kPerch, engine::BirdAnimator::kSoar};
            const float hour0 = g_renderer.time_of_day();
            g_renderer.set_time_of_day(11.0f);
            for (int i = 0; i < 2; ++i) {
                GuideBody gb;
                gb.anim.bind(&M, g_guide_rig);
                gb.anim.set_scale(g_guide_scale);
                gb.anim.snap(poses[i]);
                const float ahead = i == 0 ? 3.2f : 5.5f;
                gb.pos[0] = g_camera.x + fx * ahead;
                gb.pos[2] = g_camera.z + fz * ahead;
                gb.pos[1] = g_world.ground_below(gb.pos[0], gb.pos[2], g_camera.y + 30.0f) + (i == 0 ? 0.0f : 0.6f);
                gb.yaw = std::atan2(-fx, -fz) + (i == 0 ? 0.35f : 3.6f);
                for (int k = 0; k < 30; ++k) gb.anim.update(1.0f / 30.0f, poses[i], i == 0);
                g_guide_bodies.clear();
                g_guide_bodies.push_back(gb);
                const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
                publish_creatures(0.0f, from);
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                std::string e2;
                const bool shot = g_renderer.capture(v, names[i], e2);
                std::fprintf(f, "  %s: %s %s\n", names[i], shot ? "written" : "NOT written", e2.c_str());
            }
            g_guide_bodies.clear();
            g_renderer.set_time_of_day(hour0);
        }
    }

    // --- G. the visits (phase 4): through guide_frame, E and the script -------
    std::fprintf(f, "\nG. Aetos Dios's visits, on simulated time (1/30 s a step)\n");
    {
        check(g_guide_ok && g_guide_table.size() == 5, "guide.json loads: 5 visits " + g_guide_table_err);
        {
            const std::string gp = root + "/guide_fixture.json";
            std::string why;
            engine::guide::GuideTable gt;
            write_text(gp, "{\"visits\": {\"v\": {\"conversation\": \"no_such\"}}}");
            const bool r1 = gt.load(gp.c_str(), &g_dialogue, why);
            check(!r1 && why.find("no_such") != std::string::npos, "a visit naming no conversation is refused: " + why);
            write_text(gp, "{\"flight\": {\"land_min\": 8, \"land_max\": 4}, \"visits\": {}}");
            const bool r2 = gt.load(gp.c_str(), &g_dialogue, why);
            check(!r2 && why.find("land_max") != std::string::npos, "land_max under land_min is refused: " + why);
        }
        const float hour0 = g_renderer.time_of_day();
        g_renderer.set_time_of_day(11.0f);
        g_world_state.clear();
        new_game(11.0f);
        g_guide.clear();
        g_guide_bodies.clear();
        g_guide_drawn = false;
        stand_at(g_spawn.x, g_spawn.z);
        g_camera.pitch = 0.0f;
        g_camera.yaw = 0.5f;
        const float dt = 1.0f / 30.0f;
        // Run the guide until `done` (or `secs` of game time): the seconds it took, or -1.
        auto run = [&](float secs, const std::function<bool()>& done) {
            for (int k = 0; k < int(secs / dt); ++k) {
                guide_frame(dt);
                talk_frame();
                if (done()) return float(k + 1) * dt;
            }
            return -1.0f;
        };
        auto fwd_flat = [&](float out[3]) {
            float rt[3], up[3];
            g_camera.basis(out, rt, up);
            const float l = std::hypot(out[0], out[2]);
            out[0] /= l; out[1] = 0.0f; out[2] /= l;
        };
        auto perched = [&] { return g_guide.state() == engine::guide::Guide::State::Perched; };
        auto landed_ok = [&](std::string& said) {
            float fw[3];
            fwd_flat(fw);
            const float* p = g_guide.pos();
            const float dx = p[0] - g_feet[0], dz = p[2] - g_feet[2], d = std::hypot(dx, dz);
            const float ang = std::acos((std::max)(-1.0f, (std::min)(1.0f, (dx * fw[0] + dz * fw[2]) / (d > 1e-3f ? d : 1.0f))));
            const float gy = g_world.ground_below(p[0], p[2], p[1] + 5.0f);
            char b[200];
            std::snprintf(b, sizeof b, "%.1f m off, %.0f degrees from where the player looks, %.3f m over the ground", d,
                          ang * 57.29578f, p[1] - gy);
            said = b;
            const engine::guide::Flight& fl = g_guide_table.flight();
            return d >= fl.land_min - 0.05f && d <= fl.land_max + 0.05f && ang < 0.7f && std::fabs(p[1] - gy) < 0.05f;
        };
        const uint32_t fid_g = fid;
        auto pstate = [&](const std::string& k) {
            const engine::progress::WorldState* ws = g_surv.player_state_of(fid_g);
            return ws ? ws->get(k) : nullptr;
        };

        // G1. A session begins: the first morning is owed, and promised.
        g_progress.session_start(1);
        check(g_guide.queued("first_morning") && pstate("guide.pending.first_morning"),
              "a session's start asks for the first morning's visit, and it is promised on the character");
        // G2. He waits out the delay, appears behind the camera, and lands in view.
        float first[3] = {0, 0, 0}, first_d = -1.0f, first_dot = 2.0f;
        const float t_land = run(150.0f, [&] {
            if (g_guide.visible() && first_d < 0.0f) {
                for (int k = 0; k < 3; ++k) first[k] = g_guide.pos()[k];
                float fw[3];
                fwd_flat(fw);
                const float dx = first[0] - g_feet[0], dz = first[2] - g_feet[2];
                first_d = std::hypot(dx, dz);
                first_dot = (dx * fw[0] + dz * fw[2]) / (first_d > 1e-3f ? first_d : 1.0f);
            }
            return perched();
        });
        check(first_d > 150.0f && first_dot < -0.7f,
              num("he appears %.0f m off and BEHIND the camera (facing %.2f; -1 is straight behind)", first_d, first_dot));
        std::string said;
        const bool ok_land = t_land > 0.0f && landed_ok(said);
        check(ok_land, num("he is down %.0f s after the session began: ", t_land) + said);
        check(!g_guide_bodies.empty() && g_guide_drawn, "and he is drawn");
        // G3. Perched: E listens; he talks, beak and all; heard, he leaves.
        update_prompt();
        check(g_prompt == "[E] Listen to Aetos Dios", "the prompt beside him: " + g_prompt);
        pick_up();
        const bool talking = talk_open() && g_talk.guide && g_talk.id == "eagle_first_morning";
        float jaw = 0.0f;
        for (int k = 0; k < 30; ++k) { guide_frame(dt); jaw = (std::max)(jaw, g_guide_live.jaw_open()); }
        check(talking && jaw > 0.1f, num("E: he speaks the first morning, his beak working (%.2f rad)", jaw));
        int presses = 0;
        while (talk_open() && presses < 20) { pick_up(); ++presses; }
        guide_frame(dt);
        check(pstate("guide.done.first_morning") && !pstate("guide.pending.first_morning") &&
                  g_guide.state() == engine::guide::Guide::State::Leaving,
              num("heard to its end (%.0f presses): the promise is kept, and he takes off", presses));
        const float t_gone = run(40.0f, [&] { return !g_guide.visible(); });
        check(t_gone > 0.0f && g_guide_bodies.empty(), num("... and is gone %.0f s later", t_gone));

        // G3b. THE SHRINE WAITS ON A NIGHT'S SLEEP. The first visit marks
        // nothing and promises nothing; the first sleep in a bed of their own
        // -- driven as E on it drives it -- brings him back in the morning,
        // and hearing him marks the nearest satyr shrine.
        {
            const engine::progress::SiteInfo* near_shrine = nearest_site("satyr_shrine", g_feet[0], g_feet[2]);
            auto shrine_marks = [&] {
                int n = 0;
                for (const engine::player::Survival::MapMark& m : g_surv.marks(fid))
                    if (near_shrine && m.site == near_shrine->id && m.kind == "shrine") ++n;
                return n;
            };
            g_progress.session_start(1);
            check(near_shrine && shrine_marks() == 0 && !g_guide.queued("rested") && !pstate("guide.pending.rested"),
                  "awake, no shrine is marked and no second visit is promised, a new session or not");
            const int bt = g_pieces.find("bed");
            const float bp[3] = {g_feet[0] + 3.0f, g_feet[1], g_feet[2]};
            const float q[4] = {0, 0, 0, 1};
            const uint32_t bed_id = bt >= 0 ? g_structures.place(bt, bp, q, g_clock.seconds()) : 0;
            if (const engine::build::Placed* pl = g_structures.find(bed_id)) g_surv.set_bed(fid, pl->pos);
            const float wp[3] = {bp[0] + 2.5f, bp[1], bp[2]};
            const uint32_t warm = g_structures.place(g_pieces.find("campfire"), wp, q, 3.0 * 86400.0);
            const double secs0 = g_clock.seconds(), skip0 = g_clock_skip;
            const bool paused0 = g_paused;
            auto night = [&](double day) {
                g_paused = false;
                g_clock.set(day * 86400.0 + 22.0 * 3600.0);
                g_renderer.set_time_of_day(g_clock.hour());
                // The room stands for the night alone: the eagle wants open sky.
                std::vector<uint32_t> room = test_shelter(bp, 4, true);
                const bool slept = try_sleep(bed_id);
                test_unshelter(room);
                for (int k = 0; k < 1000 && sleeping(); ++k) sleep_frame(1.0f / 30.0f);
                return slept && !sleeping();
            };
            const bool slept = night(3.0);
            check(slept && g_guide.queued("rested") && pstate("guide.pending.rested") && shrine_marks() == 0,
                  num("the first night slept (it is %.1f h): he is promised, and nothing is marked yet", g_clock.hour()));
            const float t_r = run(150.0f, perched);
            std::string said_r;
            check(t_r > 0.0f && t_r < 120.0f && landed_ok(said_r),
                  num("he is down %.0f s after they wake: ", t_r) + said_r);
            pick_up();
            const bool right = talk_open() && g_talk.id == "eagle_rested";
            for (int k = 0; talk_open() && k < 20; ++k) pick_up();
            guide_frame(dt);
            check(right && pstate("guide.done.rested") && shrine_marks() == 1,
                  "heard, the nearest satyr shrine is on the map, once");
            run(40.0f, [&] { return !g_guide.visible(); });
            check(night(4.0) && !g_guide.queued("rested"), "a second night brings nobody");
            g_structures.remove(warm);
            g_structures.remove(bed_id);
            build_world_changed();
            g_clock.set(secs0);
            g_renderer.set_time_of_day(12.0f);
            g_clock_skip = skip0;
            g_paused = paused0;
        }

        // G4. The pick: the hermit's visit. Ignored within follow_m he waits;
        // further, he follows and lands beside the player again.
        // MADE as the player makes it -- at a workbench, through
        // Survival::craft -- not handed over with give(): the first version
        // of this check gave it, and a pick made at a bench never asked for
        // the visit (found in play).
        const int horn = g_items.find("horn_pick");
        const int r_horn = g_recipes.find("horn_pick");
        g_surv.give(g_items.find("wood"), 5);
        g_surv.give(g_items.find("satyr_horns"), 1);
        g_surv.set_stations({{"workbench", 1}});
        g_surv.set_at_station("workbench");
        const engine::player::CraftResult made = r_horn >= 0 ? g_surv.craft(r_horn) : engine::player::CraftResult::NoRecipe;
        g_surv.set_at_station("");
        g_surv.set_stations({});
        check(made == engine::player::CraftResult::Ok && g_guide.queued("hermit") && pstate("guide.pending.hermit"),
              "MAKING the horn pick at a workbench asks for the hermit's visit (" +
                  std::string(engine::player::Survival::craft_message(made)) + ")");
        // A still of him flaring in to land, and one perched: from the
        // player's own eye, as the window would draw it.
        auto shoot = [&](const char* path) {
            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + 1.7f;
            g_camera.z = g_feet[2];
            const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
            publish_creatures(0.0f, from);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            std::string e2;
            const bool ok = g_renderer.capture(v, path, e2);
            std::fprintf(f, "  %s: %s %s\n", path, ok ? "written" : "NOT written", e2.c_str());
        };
        bool flare_shot = false;
        const float t_h = run(150.0f, [&] {
            if (!flare_shot && g_guide.state() == engine::guide::Guide::State::Landing && g_guide.pose() ==
                    engine::BirdAnimator::kFlare && g_guide.state_time() > 0.5f) {
                const float* p = g_guide.pos();
                const float* sp = g_guide.landing();
                if (std::hypot(p[0] - sp[0], p[2] - sp[2]) < 3.0f) {
                    flare_shot = true;
                    g_walk = true;
                    shoot("build/guide_visit_flare.bmp");
                }
            }
            return perched();
        });
        check(t_h > 0.0f, num("he is down for the hermit's visit after %.0f s", t_h));
        for (int k = 0; k < 20; ++k) guide_frame(dt);
        shoot("build/guide_visit_perched.bmp");
        float fw[3];
        fwd_flat(fw);
        const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
        stand_at(home[0] + fw[0] * 60.0f, home[2] + fw[2] * 60.0f);
        g_camera.pitch = 0.0f;
        run(10.0f, [] { return false; });
        check(perched() && g_guide.follows() == 0, "60 m off and ignored, he waits where he landed");
        const int f0 = g_guide.follows();
        const float d1s[2] = {150.0f, 400.0f};
        // Dry, gentle ground that far off with a landing spot in view:
        // straight ahead first, then round from it. Since v51's islands
        // straight ahead is as often the sea, where he is right not to land,
        // and the check measured the map.
        auto dry_at = [&](float d, float& ox, float& oz) {
            const float sea = g_world.ground().table().sea_level;
            for (int k = 0; k < 32; ++k) {
                const float a = 3.14159265f * float((k + 1) / 2) / 16.0f * ((k & 1) ? 1.0f : -1.0f);
                const float c = std::cos(a), sn = std::sin(a);
                const float dx = fw[0] * c - fw[2] * sn, dz = fw[0] * sn + fw[2] * c;
                const float x = home[0] + dx * d, z = home[2] + dz * d;
                const float h = g_world.ground().height(x, z);
                if (h < sea + 1.5f) continue;
                const float h1 = g_world.ground().height(x + 3.0f, z), h2 = g_world.ground().height(x, z + 3.0f);
                if (std::fabs(h1 - h) > 1.5f || std::fabs(h2 - h) > 1.5f) continue;
                // And somewhere he can come down in front of them: in a close
                // wood he circles (gaps.md), which is not what this measures.
                const float feet[3] = {x, g_world.ground_below(x, z, h + 30.0f), z};
                float spot[3];
                if (!guide_landing_spot(feet, fw, g_guide_table.flight(), spot)) continue;
                ox = x; oz = z;
                return true;
            }
            ox = home[0] + fw[0] * d; oz = home[2] + fw[2] * d;
            return false;
        };
        for (int leg = 0; leg < 2; ++leg) {
            float lx = 0.0f, lz = 0.0f;
            const bool dry = dry_at(d1s[leg], lx, lz);
            stand_at(lx, lz);
            g_camera.pitch = 0.0f;
            std::fprintf(f, "  leg %d: %s ground %.0f m off at (%.0f, %.0f)\n", leg, dry ? "dry" : "NO dry",
                         d1s[leg], lx, lz);
            bool left = false;
            const float t_f = run(150.0f, [&] {
                if (!perched()) left = true;
                return left && perched();
            });
            const bool ok_f = t_f > 0.0f && landed_ok(said);
            if (!ok_f)
                std::fprintf(f, "  leg %d ended: state %d, left %d, held by '%s', eagle at (%.0f, %.0f, %.0f)\n", leg,
                             int(g_guide.state()), int(left), guide_held_by().c_str(), g_guide.pos()[0],
                             g_guide.pos()[1], g_guide.pos()[2]);
            check(ok_f && g_guide.follows() == f0 + leg + 1,
                  num("moved %.0f m off, he follows and is down beside them %.0f s later: ", d1s[leg], t_f) + said);
        }
        // G5. Heard: the hermit's hut is on the map.
        pick_up();
        presses = 0;
        while (talk_open() && presses < 20) { pick_up(); ++presses; }
        guide_frame(dt);
        const engine::progress::SiteInfo* hut = nullptr;
        for (const engine::progress::SiteInfo& si : g_site_info)
            if (si.kind_name == "hermit_hut") hut = &si;
        bool marked = false;
        for (const engine::player::Survival::MapMark& m : g_surv.marks(fid))
            if (hut && m.site == hut->id && m.kind == "hut") marked = true;
        check(marked && pstate("guide.done.hermit"), "the hermit's visit heard: his hut is marked on the map");
        run(40.0f, [&] { return !g_guide.visible(); });

        // G6. Held off under cover, promised through a save, down once out.
        const int t_floor = g_pieces.find("wood_floor_2x2");
        float roof[3] = {g_feet[0], g_feet[1] + 2.6f, g_feet[2]};
        const float q0[4] = {0, 0, 0, 1};
        const uint32_t roof_id = t_floor >= 0 ? g_structures.place(t_floor, roof, q0, 0.0) : 0u;
        build_world_changed();
        const std::string held = guide_held_by();
        check(roof_id && held == "under cover", "a floor 2.6 m overhead: he is held off (" + held + ")");
        // The Satyr Lord's death, as progression.lua hears it.
        const engine::progress::SiteInfo* shrine = nullptr;
        for (const engine::progress::SiteInfo& si : g_site_info)
            if (si.kind_name == "satyr_shrine") shrine = &si;
        if (shrine) {
            g_world_state.set("summoned.4242", [&] {
                engine::progress::WorldState::Value v;
                v.type = engine::progress::WorldState::Value::Number;
                v.num = double(shrine->id);
                return v;
            }());
            g_progress.creature_killed("satyr_lord", g_feet, 4242u, 1);
        }
        check(g_guide.queued("after_satyr") && pstate("guide.pending.after_satyr"),
              "the Satyr Lord's death asks for his visit");
        run(30.0f, [] { return false; });
        check(!g_guide.visible(), "30 s under the roof: he has not come");
        // A save and a load: the promise is the character's.
        const std::string cp = root + "/guide_char.txt";
        std::string e;
        g_surv.save(cp.c_str(), e);
        g_surv.new_character();
        g_surv.load(cp.c_str(), e);
        g_guide.clear();
        g_progress.session_start(1);
        check(g_guide.queued("after_satyr") && !g_guide.queued("first_morning"),
              "through a save, the next session asks for it again (and not the first morning, heard)");
        // A save from before that fix: a pick held, the hermit's visit never
        // asked for. The next session asks for it.
        {
            g_surv.player_state(fid).erase("guide.done.hermit");
            g_surv.player_state(fid).erase("guide.pending.hermit");
            g_guide.clear();
            g_progress.session_start(1);
            check(g_guide.queued("hermit") && g_guide.queued("after_satyr") && g_surv.held("horn_pick"),
                  "a pick held and the hermit's visit never asked for (a save from before the fix): the next "
                  "session asks for it, after the satyr's still open");
        }
        if (roof_id) g_structures.remove(roof_id);
        build_world_changed();
        const float t_out = run(150.0f, perched);
        check(t_out > 0.0f && landed_ok(said), num("the roof gone, he is down %.0f s later: ", t_out) + said);
        g_guide.clear();
        g_guide_bodies.clear();
        g_guide_drawn = false;
        g_renderer.set_time_of_day(hour0);
    }

    g_captured = was_cap;
    g_paused = was_pause;
    g_walk = was_walk;
    std::fprintf(f, "\n%s: %d failure%s\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

// --smith-test (docs/adr-028-smith-quest.md): the smith's quest end to end on
// the shipping data and script -- the metal locked, the stranger's memory, the
// camp chosen and put up, the warden, the cage, and Hephaestus at the furnace.
// build/smith_test.txt, exit code = failures; stills build/smith_*.bmp.
int run_smith_test(const engine::TestRun&) {
    std::remove("build/smith_test.txt");
    FILE* f = std::fopen("build/smith_test.txt", "w");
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
    const uint32_t fid = g_world.ground().field_id();
    init_progression();
    const bool up = g_surv_ok && g_creatures_ok && g_sites_ok && g_progress_ok && g_dialogue_ok && g_prefabs_ok && g_guide_ok;
    check(up, "the tables and the script are up " + g_site_err + g_progress_err + g_dialogue_err + g_prefabs_err + g_guide_table_err);
    const int horn = g_items.find("horn_pick"), ore = g_items.find("copper_ore"), stone = g_items.find("stone"),
              tongs = g_items.find("hephaestus_tongs"), key = g_items.find("cage_key"), wood = g_items.find("wood");
    const int r_furnace = g_recipes.find("furnace"), r_smelt = g_recipes.find("smelt_copper"), r_block = g_recipes.find("stone_block_2x2x2");
    if (!up || horn < 0 || ore < 0 || stone < 0 || tongs < 0 || key < 0 || r_furnace < 0 || r_smelt < 0 || r_block < 0) {
        check(false, "the quest's items and recipes exist");
        std::fclose(f);
        return fails;
    }
    auto ws = [&](const std::string& k) { return g_world_state.get(k); };
    auto ws_id = [&](const std::string& k) { const auto* v = g_world_state.get(k); return v ? uint32_t(v->num) : 0u; };
    auto ps = [&](const std::string& k) { return g_surv.player_state(fid).get(k) != nullptr; };
    auto count_of = [&](const char* piece, bool world) {
        int n = 0;
        for (const engine::build::Placed& q : g_structures.pieces()) n += q.world == world && g_pieces[q.type].id == piece ? 1 : 0;
        return n;
    };
    auto hear_out = [&]() { for (int k = 0; talk_open() && k < 60; ++k) pick_up(); };
    // Turn on the spot to face (x, z), level.
    auto face = [&](float x, float z) {
        float best = -2.0f, yaw = 0.0f;
        const float dx = x - g_feet[0], dz = z - g_feet[2], l = (std::max)(1e-3f, std::hypot(dx, dz));
        for (int d = 0; d < 360; ++d) {
            g_camera.yaw = float(d) * 0.017453293f;
            float fw[3], rt[3], upv[3];
            g_camera.basis(fw, rt, upv);
            const float dot = (fw[0] * dx + fw[2] * dz) / l;
            if (dot > best) { best = dot; yaw = g_camera.yaw; }
        }
        g_camera.yaw = yaw;
        g_camera.pitch = 0.0f;
    };
    // Beside a creature on the side of (ox, oz), looking at him.
    auto beside = [&](uint32_t id, float ox, float oz, float off) {
        const engine::mobs::Mob* m = g_creatures.find_live(id);
        if (!m) return false;
        const float dx = ox - m->pos[0], dz = oz - m->pos[2], l = (std::max)(1e-3f, std::hypot(dx, dz));
        const float x = m->pos[0], z = m->pos[2], y = m->pos[1];
        stand_at(x + dx / l * off, z + dz / l * off);
        g_feet[1] = y;
        face(x, z);
        return true;
    };
    g_captured = true;
    g_paused = false;
    g_world_state.clear();
    g_creatures.clear();

    std::fprintf(f, "A. copper is only rock\n");
    new_game(14.0f);
    g_surv.give(stone, 1);
    g_surv.give(wood, 1);
    g_surv.give(horn, 1);
    check(!ps("guide.pending.copper"), "no eagle about copper before any is held");
    g_surv.give(ore, 2);
    check(!g_surv.known(r_furnace) && !g_surv.known(r_smelt), "ore, stone and wood held, and still no furnace and no smelting");
    check(ps("guide.pending.copper") && g_guide.queued("copper"), "the first ore brings the eagle: take it to the stranger");
    check(!g_surv.known(r_block), "the stone blocks are locked");
    g_surv.set_free_materials(true);
    check(g_surv.known(r_block), "and there with free materials");
    g_surv.set_free_materials(false);

    std::fprintf(f, "\nB. the stranger remembers\n");
    stand_at(g_spawn.x, g_spawn.z);
    float at[3] = {g_feet[0] + 2.0f, 0.0f, g_feet[2]};
    at[1] = g_world.ground_below(at[0], at[2], g_feet[1] + 5.0f);
    const uint32_t him = g_creatures.spawn_at(g_creature_table.find("hermit"), at, 0.0f, g_clock.seconds());
    face(at[0], at[2]);
    pick_up();
    check(talk_open() && g_talk.id == "hermit_copper", "he tells where the copper is first, though they carry some (" + g_talk.id + ")");
    hear_out();
    g_surv.inventory().remove(ore, 2);
    pick_up();
    check(talk_open() && g_talk.id == "hermit_show", "ore once held and none in the bag: he asks to hold it (" + g_talk.id + ")");
    hear_out();
    g_surv.give(ore, 1);
    // The camp nearest the start counts as walked already: another is chosen.
    std::vector<const engine::progress::SiteInfo*> camps;
    for (const engine::progress::SiteInfo& si : g_site_info) if (si.kind_name == "smith_camp") camps.push_back(&si);
    check(camps.size() == 3, num("three camp sites in the world (%.0f)", double(camps.size())));
    int homes = 0;
    for (const auto* c : camps) {
        homes += c->home ? 1 : 0;
        std::fprintf(f, "      camp %u at (%.0f, %.1f, %.0f), %.0f m from the spawn%s\n", c->id, c->x, c->y, c->z,
                     std::hypot(c->x - g_spawn.x, c->z - g_spawn.z), c->home ? ", on its island" : "");
    }
    ensure_explored();
    g_explored.clear();
    if (!camps.empty()) g_explored.reveal(camps[0]->x, camps[0]->z, 100.0f, 20.0f);
    pick_up();
    check(talk_open() && g_talk.id == "hermit_memory", "with a piece in hand he remembers (" + g_talk.id + ")");
    const size_t pieces0 = g_structures.pieces().size();
    pick_up();
    check(!ws("smith.camp"), "half way through, nothing has been chosen");
    hear_out();
    const engine::progress::SiteInfo* camp = nullptr;
    for (const auto* c : camps) if (c->id == ws_id("smith.camp")) camp = c;
    check(camp != nullptr, "heard to the end, one camp is his");
    if (!camp) { std::fclose(f); return fails; }
    check(homes < 2 || (camp != camps[0] && camp->home), "it is one they have not explored, on the start's own island");
    bool marked = false;
    for (const engine::player::Survival::MapMark& m : g_surv.marks(fid)) marked = marked || (m.site == camp->id && m.kind == "forge");
    check(marked, "and it is on their map");
    check(g_surv.inventory().count_of(ore) == 1, "he gives the ore back");
    update_prompt();
    check(g_prompt == "[E] Talk to Dionysus", "he has a name now: " + g_prompt);
    pick_up();
    check(talk_open() && g_talk.id == "hermit_after", "asked again he sends them on (" + g_talk.id + ")");
    hear_out();

    std::fprintf(f, "\nC. the fort\n");
    const engine::build::Prefab* pf = g_prefabs.find("smith_camp");
    const size_t put = g_structures.pieces().size() - pieces0;
    check(pf && put == pf->pieces.size(), num("it is up already, %.0f of %.0f pieces", double(put), pf ? double(pf->pieces.size()) : 0.0));
    load_world_for_test_at(camp->x, camp->z, camp->y);
    const float yr = float(camp->id % 4u) * 1.5707963f;
    auto in_camp = [&](float x, float z, float& wx, float& wz) {
        wx = camp->x + x * std::cos(yr) + z * std::sin(yr);
        wz = camp->z - x * std::sin(yr) + z * std::cos(yr);
    };
    float yard[2], gate[2], out[2];
    in_camp(0.0f, -1.0f, yard[0], yard[1]);
    in_camp(0.0f, -16.0f, gate[0], gate[1]);
    in_camp(18.0f, 0.0f, out[0], out[1]);
    // Every block of the wall reaches the ground outside it.
    float gap = -1e9f, bury = -1e9f;
    for (const engine::build::Placed& q : g_structures.pieces()) {
        if (!q.world || g_pieces[q.type].id != "stone_block_2x2x2" || q.pos[1] > camp->y + 1.0f) continue;
        const float g = g_world.ground_below(q.pos[0], q.pos[2], camp->y + 30.0f);
        gap = (std::max)(gap, q.pos[1] - g);
        bury = (std::max)(bury, g - q.pos[1]);
    }
    check(gap <= 0.0f && bury < 0.8f, num("no daylight under the walls (%.2f m), none buried past %.2f m", gap, bury));
    const float here[3] = {camp->x, camp->y, camp->z};
    g_structures.update(here);   // the pieces' colliders, as a window frame makes them
    const float wy = camp->y + 1.6f;
    const float a0[3] = {gate[0], wy, gate[1]}, b0[3] = {yard[0], wy, yard[1]}, c0[3] = {out[0], wy, out[1]};
    check(minds_clear(a0, b0), "the gate is open from outside to the yard");
    check(!minds_clear(c0, b0), "and the wall is solid beside it");
    const uint32_t smith = ws_id("smith.id"), warden = ws_id("smith.warden");
    const float eye0[3] = {gate[0], camp->y, gate[1]};
    g_walk = true;
    stand_at(gate[0], gate[1]);
    g_creatures.update(g_clock.seconds(), eye0, creature_env(g_camera, 1.7f));
    int guards = 0;
    for (const engine::mobs::Mob& m : g_creatures.live())
        if (g_creature_table.kinds[size_t(m.kind)].id == "satyr" && std::hypot(m.pos[0] - camp->x, m.pos[2] - camp->z) < 14.0f) ++guards;
    check(g_creatures.find_live(smith) && g_creatures.find_live(warden) && guards == 3,
          num("inside: the smith, the warden and %.0f satyrs", guards));
    // Who can reach him, by the navmesh: nobody through the bars.
    auto reach = [&](float& miss) {
        std::vector<float> corners;
        bool complete = false;
        const engine::mobs::Mob* m = g_creatures.find_live(smith);
        const float from[3] = {gate[0], g_world.ground_below(gate[0], gate[1], camp->y + 20.0f), gate[1]};
        const float to[3] = {m ? m->pos[0] : 0.0f, m ? m->pos[1] : 0.0f, m ? m->pos[2] : 0.0f};
        if (!m || !g_nav.path(from, to, engine::nav::kFlagWalk, corners, nullptr, &complete) || corners.size() < 3) { miss = 1e9f; return false; }
        miss = std::hypot(corners[corners.size() - 3] - to[0], corners[corners.size() - 1] - to[2]);
        return miss < 0.9f;
    };
    float miss = 0.0f;
    const bool r0 = g_nav_ok && reach(miss);
    check(g_nav_ok && !r0 && miss < 6.0f, num("on foot from the gate one gets to the cage (%.1f m off him) and not into it", miss));

    // Stills, with the guards held where they stand.
    auto shot = [&](const char* path, float ex, float ey, float ez, float lx, float ly, float lz, float hour) {
        in_camp(ex, ez, g_camera.x, g_camera.z);
        float tx, tz;
        in_camp(lx, lz, tx, tz);
        g_camera.y = camp->y + ey;
        const float dx = tx - g_camera.x, dz = tz - g_camera.z, dy = camp->y + ly - g_camera.y;
        g_camera.yaw = std::atan2(dx, dz);
        g_camera.pitch = std::atan2(dy, std::hypot(dx, dz));
        g_walk = false;
        g_renderer.set_time_of_day(hour);
        build_lights_frame();
        const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
        for (int k = 0; k < 20; ++k) publish_creatures(1.0f / 30.0f, from);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        std::string e;
        const bool ok = g_renderer.capture(v, path, e);
        std::fprintf(f, "  %s: %s --cam %.2f %.2f %.2f %.4f %.4f %s\n", path, ok ? "written" : "NOT written", g_camera.x,
                     g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch, e.c_str());
        g_walk = true;
    };
    shot("build/smith_gate.bmp", 5.0f, 1.8f, -25.0f, 0.0f, 3.0f, -8.0f, 10.5f);
    shot("build/smith_above.bmp", 17.0f, 17.0f, -22.0f, 0.0f, 0.0f, 0.0f, 10.5f);
    shot("build/smith_wall.bmp", -9.0f, 1.7f, -17.5f, -10.0f, 2.6f, -11.0f, 10.5f);
    shot("build/smith_yard.bmp", 2.5f, 1.8f, -9.0f, -2.5f, 1.6f, 6.0f, 10.5f);
    shot("build/smith_cage.bmp", -4.6f, 1.6f, 1.6f, -6.0f, 1.1f, 6.0f, 10.5f);
    shot("build/smith_dusk.bmp", 2.5f, 1.8f, -9.0f, -2.5f, 1.6f, 6.0f, 20.6f);

    std::fprintf(f, "\nD. the cage and the warden\n");
    float door[2];
    in_camp(-6.0f, 2.0f, door[0], door[1]);
    beside(smith, door[0], door[1], 2.2f);
    update_prompt();
    check(g_prompt == "[E] Talk to the captive smith", "through the bars: " + g_prompt);
    // The player's own body, walked straight at him through the door for three
    // seconds; how near it got.
    auto walk_at_him = [&]() {
        const engine::mobs::Mob* m = g_creatures.find_live(smith);
        if (!m) return 1e9f;
        const float hx = m->pos[0], hy = m->pos[1], hz = m->pos[2];
        const float dx = door[0] - hx, dz = door[1] - hz, l = (std::max)(1e-3f, std::hypot(dx, dz));
        g_physics.place_character(hx + dx / l * 2.2f, hy + 0.05f, hz + dz / l * 2.2f);
        float best = 1e9f;
        for (int k = 0; k < 180; ++k) {
            g_physics.update(1.0f / 60.0f, -dx / l * 1.4f, -dz / l * 1.4f, false, 0.0f);
            float p[3];
            g_physics.character_position(p);
            g_structures.update(p);
            best = (std::min)(best, std::hypot(p[0] - hx, p[2] - hz));
        }
        return best;
    };
    const float shut = walk_at_him();
    check(shut > 1.1f && shut < 2.0f, num("the shut door stops a body %.2f m off him", shut));
    beside(smith, door[0], door[1], 2.2f);
    pick_up();
    check(talk_open() && g_talk.id == "smith_caged", "without the key he can only say who has it (" + g_talk.id + ")");
    hear_out();
    check(count_of("cage_door_bar", true) == 3 && !ws("smith.free"), "and the cage stays shut");
    int swings = 0;
    engine::player::ToolStats t;
    t.damage = 60.0f;
    t.reach_m = 9.0f;
    for (int k = 0; k < 400 && g_creatures.find_live(warden); ++k) {
        const engine::mobs::Mob* m = g_creatures.find_live(warden);
        const float ang = float(k) * 0.3926991f;
        stand_at(m->pos[0] + 3.0f * std::cos(ang), m->pos[2] + 3.0f * std::sin(ang));
        const float eye[3] = {m->pos[0] + 3.0f * std::cos(ang), m->pos[1] + 1.6f, m->pos[2] + 3.0f * std::sin(ang)};
        const float d[3] = {-std::cos(ang), 0.0f, -std::sin(ang)};
        swings += swing_at_creature(eye, d, t) ? 1 : 0;
    }
    check(!g_creatures.find_live(warden) && ws("smith.warden_dead") && g_surv.held("cage_key"),
          num("the warden falls to %.0f blows of 60, and the key is theirs", swings));
    beside(smith, door[0], door[1], 2.2f);
    pick_up();
    check(talk_open() && g_talk.id == "smith_freed", "with the key he is let out (" + g_talk.id + ")");
    hear_out();
    build_world_changed();
    check(count_of("cage_door_bar", true) == 0 && count_of("cage_bar", true) == 9 && ws("smith.free"), "the door is gone and the rest of the cage stands");
    check(g_surv.held("hephaestus_tongs") && g_surv.has_capability("forge") && g_surv.inventory().count_of(key) == 0,
          "his tongs are held, they know the forge, and the key is spent");
    check(g_surv.known(r_furnace) && g_surv.known(r_smelt), "the furnace and smelting are known at last");
    check(!g_surv.known(r_block), "the masonry is still locked");
    load_world_for_test_at(camp->x, camp->z, camp->y);
    const float in = walk_at_him();
    check(in < 1.0f, num("and the way in to him is open (a body walks to %.2f m off him)", in));
    // Said, not judged: he stands where he is put and `arrive` moves him, so
    // nobody paths in or out, and whether a 0.5 m mesh keeps a floor inside a
    // 2 m cage depends on where the camp falls on its grid.
    reach(miss);
    std::fprintf(f, "      the navmesh ends %.2f m off him\n", double(miss));
    beside(smith, door[0], door[1], 2.2f);
    update_prompt();
    check(g_prompt == "[E] Talk to Hephaestus", "he has a name: " + g_prompt);
    pick_up();
    check(talk_open() && g_talk.id == "smith_waiting", "until there is a furnace he waits (" + g_talk.id + ")");
    hear_out();
    shot("build/smith_open.bmp", -4.6f, 1.6f, 1.6f, -6.0f, 1.1f, 6.0f, 10.5f);

    std::fprintf(f, "\nE. the furnace\n");
    load_world_for_test();
    stand_at(g_spawn.x, g_spawn.z);
    const float q0[4] = {0, 0, 0, 1};
    const float fp[3] = {g_feet[0] + 5.0f, g_world.ground_below(g_feet[0] + 5.0f, g_feet[2], g_feet[1] + 10.0f), g_feet[2]};
    const uint32_t furnace = g_structures.place(g_pieces.find("furnace"), fp, q0, g_clock.seconds());
    build_world_changed();
    g_progress.piece_placed("furnace", fp, 1);
    check(furnace && g_arrivals.size() == 1, "built, he is on his way");
    // Looking straight at it from 5 m: he may only appear out of view.
    face(fp[0], fp[2]);
    g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
    g_deeds.run_arrivals();
    if (g_arrivals.empty()) {
        const engine::mobs::Mob* m = g_creatures.find_live(ws_id("smith.id"));
        const float hd[3] = {m ? m->pos[0] : 0, m ? m->pos[1] + 1.7f : 0, m ? m->pos[2] : 0};
        check(m && !player_could_see(g_camera, 16.0f / 9.0f, m->pos, hd), "he came while they looked at the furnace, where they could not see him");
    } else {
        check(true, "while they look at it he does not appear");
        face(2.0f * g_feet[0] - fp[0], fp[2]);
        g_deeds.run_arrivals();
    }
    const uint32_t now_id = ws_id("smith.id");
    const engine::mobs::Mob* hm = g_creatures.find_live(now_id);
    check(g_arrivals.empty() && ws("smith.home") && hm && std::hypot(hm->pos[0] - fp[0], hm->pos[2] - fp[2]) < 3.0f,
          "they turn away, and he is beside it");
    check(now_id != smith && !g_creatures.remove(smith), "there is one of him: the one at the camp is gone");
    if (hm) {
        beside(now_id, g_spawn.x, g_spawn.z, 2.0f);
        pick_up();
        check(talk_open() && g_talk.id == "smith_home", "and he says so (" + g_talk.id + ")");
        hear_out();
    }

    std::fprintf(f, "\nF. through a save, and a second character\n");
    {
        std::string e;
        bool mis = false;
        const std::string p = "build/smith_test_state.txt", m = "build/smith_test_mobs.bin";
        const bool sv = g_world_state.save(p.c_str(), fid, e) && g_creatures.save(m.c_str(), e);
        g_world_state.clear();
        g_creatures.clear();
        const bool ld = g_world_state.load(p.c_str(), fid, e, mis) && g_creatures.load(m.c_str(), e);
        const float me[3] = {g_feet[0], g_feet[1], g_feet[2]};
        g_creatures.update(g_clock.seconds(), me, creature_env(g_camera, 1.7f));
        check(sv && ld && ws("smith.free") && g_creatures.find_live(ws_id("smith.id")), "saved and loaded, he is still at the furnace " + e);
        g_surv.new_character();
        check(!g_surv.has_capability("forge"), "a new character knows nothing of the forge");
        beside(ws_id("smith.id"), g_spawn.x, g_spawn.z, 2.0f);
        pick_up();
        check(talk_open() && g_talk.id == "smith_teach", "he teaches them too (" + g_talk.id + ")");
        hear_out();
        check(g_surv.has_capability("forge"), "and now they know it");
        g_progress.session_start(1);
        check(g_arrivals.empty(), "a new session sends nobody else");
    }
    check(g_progress.errors() == 0, "no error in the script " + g_progress.last_error());
    g_creatures.remove(him);
    std::fprintf(f, "\n%d failures\n", fails);
    std::fclose(f);
    return fails;
}

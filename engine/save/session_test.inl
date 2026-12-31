// --- --session-test: the main menu's session, saves and the death --------------
// Everything through the functions the menu and the window loop call --
// request_play, regenerate_world, save_session, die_and_wake, take_grave --
// on saves under build/session_test/ so a player's own are never touched.
// Two more processes are started, as the menu starts them: one back into the
// same world (what was saved is what comes back, where they stood), and one
// carrying the character into a world of another seed. build/session_test.txt;
// the exit code is the failures.
namespace {
const char* kSessionRoot = "build/session_test/saves";

size_t grave_items(uint32_t* id_out = nullptr) {
    size_t n = 0;
    for (const engine::Drops::Drop& d : g_world.drops().drops())
        if (d.shape == engine::Drops::Shape::Grave) {
            for (const auto& c : d.contents) n += size_t(c.count);
            if (id_out) *id_out = d.id;
        }
    return n;
}

bool session_dir_has(const std::string& p) { return engine::saves::path_exists(p); }

int run_child(const std::string& args, const char* report, std::string& text) {
    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const std::string cl = std::string("\"") + exe + "\" " + args;
    std::remove(report);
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
    text = read_text(report);
    return int(code);
}
}  // namespace

int run_session_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    FILE* f = std::fopen("build/session_test.txt", "w");
    if (!f) return 1;
    ProgressCheck check{f};
    std::error_code ec;
    std::filesystem::remove_all("build/session_test", ec);
    engine::saves::set_root(kSessionRoot);
    std::fprintf(f, "--session-test: the main menu's session (saves under %s)\n", kSessionRoot);
    if (!g_surv_ok || !g_build_ok || !g_world.drops().ready()) {
        check(false, "items.json, pieces.json and the drop layer load");
        std::fclose(f);
        return check.fails;
    }
    const uint32_t fid = g_world.ground().field_id();
    const uint64_t seed = engine::SeedGround::world_seed;
    g_session = Session();
    g_session.front_end = true;
    g_session.autosave_s = 0.0;

    // --- A. the version gate ------------------------------------------------------
    std::fprintf(f, "\nA. a world made by another generator version is listed, refused and regenerated\n");
    {
        engine::saves::WorldMeta m;
        m.name = "old";
        m.seed = seed;
        m.generator = worldgen::kGeneratorVersion - 1;
        m.field_id = 0x12345678u;
        m.clock = 9.0 * 86400.0;
        m.has_clock = true;
        std::string err;
        engine::saves::make_dirs(engine::saves::world_dir("old"));
        engine::saves::write_world_meta(engine::saves::world_dir("old"), m, err);
        std::vector<engine::saves::WorldEntry> ws = engine::saves::list_worlds(worldgen::kGeneratorVersion);
        check(ws.size() == 1 && !ws[0].current && ws[0].why.find("v" + std::to_string(m.generator)) != std::string::npos,
              "listed as not playable: " + (ws.empty() ? std::string("-") : ws[0].why));
        engine::ui::PlayRequest r;
        r.world = "old";
        r.character = "hero";
        const std::string said = request_play(r);
        check(said.find("cannot be loaded") != std::string::npos && !g_session.active, "playing it is refused: " + said);
        engine::ui::PlayRequest bad = r;
        bad.world = "bad name";
        check(request_play(bad).find("letters") != std::string::npos, "a name with a space is refused");
        engine::ui::PlayRequest dup = r;
        dup.create = true;
        check(request_play(dup).find("already a world") != std::string::npos, "making a world over one is refused");
        const std::string rg = regenerate_world("old");
        check(rg.empty(), "regenerate " + rg);
        ws = engine::saves::list_worlds(worldgen::kGeneratorVersion);
        bool fresh = false, kept = false;
        for (const engine::saves::WorldEntry& e : ws) {
            if (e.name == "old" && e.current && e.meta.seed == seed && e.meta.field_id == fid) fresh = true;
            if (e.name == "old_v" + std::to_string(m.generator) && !e.current && e.meta.clock == m.clock) kept = true;
        }
        check(fresh, "under its name: a current world of the same seed, whose field id is this world's");
        check(kept, "and the old one kept as old_v" + std::to_string(m.generator) + ", still refused, its clock intact");
        check(engine::SeedGround::field_id_for(seed) == fid, "field_id_for(seed) is the built world's field id");
    }

    // --- B. entering in place ------------------------------------------------------
    std::fprintf(f, "\nB. entering the seed built behind the menu happens in place\n");
    {
        engine::ui::PlayRequest r;
        r.world = "old";
        r.character = "hero";
        const std::string said = request_play(r);
        check(said.empty() && g_session.active && !g_session.front_end && !g_session.pristine,
              "the regenerated world is entered: '" + said + "'");
        check(std::fabs(g_clock.seconds() - double(g_items.start_hour) * 3600.0) < 1.0,
              "at the fresh world's hour (the start hour)");
        {
            engine::Weather& wx = g_world.weather();
            const double now = g_world.weather_time();
            const float drawn = wx.storm_at(now);
            check(wx.sky_of(drawn) == g_start_sky,
                  std::string("its weather was drawn for where they stand: ") + engine::Weather::sky_name(g_start_sky));
            // Drawn again and again it differs: a launch is not a replay.
            float lo = drawn, hi = drawn;
            for (int k = 0; k < 12; ++k) {
                draw_start_weather(g_snap_feet[0], g_snap_feet[2]);
                lo = (std::min)(lo, wx.storm_at(now));
                hi = (std::max)(hi, wx.storm_at(now));
            }
            check(hi - lo > 0.05f, "twelve more draws open on different weather");
        }
        check(g_snap_walk_frames == 90 && std::fabs(g_snap_feet[0] - g_spawn.x) < 0.01f &&
                  std::fabs(g_snap_feet[2] - g_spawn.z) < 0.01f,
              "a new character in it starts at the spawn");
        check(engine::saves::file_exists(engine::saves::world_dir("old") + "/world.txt") &&
                  engine::saves::file_exists(engine::saves::character_path("hero")),
              "saved at once: the world and the new character are on disk");
        const engine::saves::LastSession ls = engine::saves::read_last_session();
        check(ls.world == "old" && ls.character == "hero", "and last.txt names them, for Continue");
        check(request_play(r) == "a game is already running", "a second request is refused");
    }

    // Standing somewhere, as the window loop would have them.
    g_walk = true;
    g_snap_walk_frames = -1;
    const float stand[3] = {g_spawn.x + 6.0f, g_spawn.ground + 0.1f, g_spawn.z + 3.0f};
    for (int k = 0; k < 3; ++k) g_feet[k] = stand[k];
    g_char_yaw = 1.25f;

    // --- C. the bed, the grave and the death ------------------------------------------
    std::fprintf(f, "\nC. a death leaves a grave with everything carried, and wakes at the bed\n");
    uint32_t bed_id = 0;
    {
        const int bt = g_pieces.find("bed");
        check(bt >= 0 && g_pieces[bt].bed, "pieces.json has a bed");
        const float bp[3] = {g_spawn.x + 3.0f, g_spawn.ground, g_spawn.z - 4.0f};
        const float q[4] = {0, 0, 0, 1};
        bed_id = bt >= 0 ? g_structures.place(bt, bp, q, g_clock.seconds()) : 0;
        const engine::build::Placed* pl = g_structures.find(bed_id);
        if (pl) g_surv.set_bed(fid, pl->pos);   // what E on it does
        check(bed_id != 0 && bed_is_mine(bed_id), "a bed placed and claimed");
        // SLEEP: E on the claimed bed, from sundown to 03:00, to 06:00 with
        // full health and the foods kept -- driven through try_sleep and the
        // frame's own sleep_frame on the wall clock.
        {
            const double day0 = 4.0 * 86400.0;
            auto at = [&](double h) {
                g_clock.set(day0 + h * 3600.0);
                g_world.set_game_time(g_clock.seconds());
            };
            const bool was_pause = g_paused;
            g_paused = false;
            at(22.5);
            check(!try_sleep(bed_id) && !sleeping() && sleep_refusal(bed_id).find("The bed needs") == 0,
                  "no sleep in the open: " + sleep_refusal(bed_id));
            std::vector<uint32_t> room = test_shelter(bp, 4, true);
            check(!try_sleep(bed_id) && !sleeping() && sleep_refusal(bed_id).find("cold") != std::string::npos,
                  "no sleep in the cold: " + sleep_refusal(bed_id));
            const float fp[3] = {bp[0] + 2.5f, bp[1], bp[2]};
            const uint32_t warm = g_structures.place(g_pieces.find("campfire"), fp, q, day0);
            at(14.0);
            check(!try_sleep(bed_id) && !sleeping(), "no sleep at 14:00: " + sleep_refusal(bed_id));
            at(18.5);
            check(!try_sleep(bed_id) && !sleeping(), "nor at 18:30, before sundown: " + sleep_refusal(bed_id));
            at(4.0);
            check(!try_sleep(bed_id) && !sleeping(), "nor at 04:00, no naps: " + sleep_refusal(bed_id));
            at(3.02);
            check(!sleep_refusal(bed_id).empty(), "nor a minute past 03:00");
            at(2.9);
            check(sleep_refusal(bed_id).empty(), "but at 02:54 they may");
            // A food eaten, and hurt: the night heals and the food is kept.
            const int berry = g_items.find("strawberry");
            int food_n = 0;
            float food_left = 0.0f;
            if (berry >= 0) g_surv.eat(berry);   // eat() leaves the bag alone, so the grave's count below holds
            food_n = int(g_surv.foods().size());
            if (food_n > 0) food_left = g_surv.foods()[0].time_left;
            g_surv.damage(g_surv.health() * 0.6f);
            at(22.5);
            const float hurt = g_surv.health();
            g_clock_skip = 0.0;
            const bool began = try_sleep(bed_id);
            check(began && sleeping() && g_paused, "at 22:30 E on their own bed lies them down, paused");
            const double clock_down = g_clock.seconds();
            int frames = 0;
            bool dark_before_jump = true;
            while (sleeping() && frames < 1000) {
                const double c0 = g_clock.seconds();
                sleep_frame(1.0f / 30.0f);
                if (g_clock.seconds() != c0 && g_sleep.dark < 0.999f) dark_before_jump = false;
                ++frames;
            }
            const double want = day0 + 86400.0 + double(g_items.sleep_wake_hour) * 3600.0;
            char sb[200];
            std::snprintf(sb, sizeof sb, "they wake on day %d at %.2f h (wanted day %d 06:00), %d frames, unpaused",
                          g_clock.day(), double(g_clock.hour()), int(want / 86400.0) + 1, frames);
            check(!sleeping() && !g_paused && std::fabs(g_clock.seconds() - want) < 1.0 &&
                      g_clock.seconds() > clock_down,
                  sb);
            check(dark_before_jump, "the clock moves only once the screen is dark");
            // The WEATHER's clock (the loop's `t`, real seconds of play) moves
            // by the night's worth of play: 7.5 game hours over the day's rate.
            {
                const double night = (want - clock_down) / double(g_clock.rate());
                const double skip = g_clock_skip;
                engine::Weather& wx = g_world.weather();
                // A morning an hour of play later, against the evening: the
                // storm dial is a slow noise, so it must have moved somewhere
                // over the night's ten minutes.
                const double t0 = 100.0;
                float moved = 0.0f;
                for (int k = 0; k < 8; ++k) {
                    const double base = t0 + 1500.0 * k;
                    moved = (std::max)(moved, std::fabs(wx.storm_at(base + skip) - wx.storm_at(base)));
                }
                std::snprintf(sb, sizeof sb,
                              "the weather's clock jumps %.1f s of play with the night (%.1f s wanted, %.0fx the "
                              "game clock); the storm dial moves up to %.2f over such a jump",
                              skip, night, double(g_clock.rate()), double(moved));
                check(std::fabs(skip - night) < 0.01 && skip > 300.0 && moved > 0.05f, sb);
                g_clock_skip = 0.0;
            }
            std::snprintf(sb, sizeof sb, "health %.1f -> %.1f of %.1f", double(hurt), double(g_surv.health()),
                          double(g_surv.max_health()));
            check(hurt < g_surv.max_health() && std::fabs(g_surv.health() - g_surv.max_health()) < 1e-3, sb);
            std::snprintf(sb, sizeof sb, "the foods kept: %d -> %d, time left %.1f -> %.1f s", food_n,
                          int(g_surv.foods().size()), double(food_left),
                          g_surv.foods().empty() ? 0.0 : double(g_surv.foods()[0].time_left));
            check(berry >= 0 && food_n == 1 && int(g_surv.foods().size()) == food_n &&
                      std::fabs(g_surv.foods()[0].time_left - food_left) < 1e-3,
                  sb);
            // After midnight, before 03:00, wakes the SAME day.
            at(1.5);
            check(try_sleep(bed_id), "at 01:30 too");
            for (int k = 0; k < 1000 && sleeping(); ++k) sleep_frame(1.0f / 30.0f);
            check(std::fabs(g_clock.seconds() - (day0 + double(g_items.sleep_wake_hour) * 3600.0)) < 1.0,
                  "and from 01:30 they wake at 06:00 the same morning");
            // Another bed is not theirs to sleep in: E claims it instead.
            const float bp2[3] = {bp[0] - 1.3f, bp[1], bp[2]};
            const uint32_t other = g_structures.place(bt, bp2, q, g_clock.seconds());
            at(23.0);
            check(other != 0 && !try_sleep(other) && !sleeping(), "an unclaimed bed is not slept in");
            // IN COMPANY (docs/adr-036 decision 9): two friends up, who are the host's idea of them.
            g_structures.remove(other);
            {
                const bool walk0 = g_walk;
                const float feet0[3] = {g_feet[0], g_feet[1], g_feet[2]}, yaw00 = g_char_yaw;
                host_rules();
                for (int id : {2, 3}) {
                    g_joined.emplace_back(new engine::player::Player);
                    engine::player::Player& p = *g_joined.back();
                    p.id = id;
                    p.name = id == 2 ? "Theseus" : "Ariadne";
                    p.on_foot = true;
                    p.feet[0] = bp[0] + 5.0f + float(id);
                    p.feet[1] = bp[1];
                    p.feet[2] = bp[2];
                    join_world(p);
                }
                at(22.5);
                g_walk = true;
                g_physics.place_character(bp[0] + 1.2f, bp[1] + 0.05f, bp[2]);
                for (int k = 0; k < 3; ++k) g_feet[k] = bp[k] + (k == 0 ? 1.2f : 0.0f);
                const float stood[3] = {g_feet[0], g_feet[1], g_feet[2]};
                engine::player::Player& two = *g_joined[0];
                auto go = [&](float s) {
                    for (float x = 0.0f; x < s; x += 1.0f / 30.0f) {
                        g_company.frame(1.0f / 30.0f);
                        sleep_frame(1.0f / 30.0f);
                        update_character(1.0f / 30.0f, x, 0.0f, 0.0f);
                    }
                };
                two.said.clear();
                try_sleep(bed_id);
                go(3.0f);
                float hip[3] = {0, 0, 0}, head[3] = {0, 0, 0};
                const engine::CharacterModel& man = g_renderer.character().model();
                const bool posed = g_anim.joint_world(man.find("pelvis"), g_feet, g_char_yaw, hip) && g_anim.joint_world(man.find("Head"), g_feet, g_char_yaw, head);
                std::snprintf(sb, sizeof sb, "with two friends up they lie down and wait, the game going on: \"%s\", and Theseus reads \"%s\"", abed_prompt().c_str(),
                              two.said.empty() ? "" : two.said.back().c_str());
                check(abed() && !sleeping() && !world_stopped() && !g_paused && feet_held() && body_locked() && abed_prompt() == "[E] Get up   1 of 2 in bed" &&
                          !two.said.empty() && two.said.back().find("is in bed") != std::string::npos && g_clock.seconds() < day0 + 23.0 * 3600.0, sb);
                std::snprintf(sb, sizeof sb, "... on the bed, hips %.2f and %.2f m from its middle and %.2f over its floor, head %.2f and %.2f, %.2f", double(hip[0] - bp[0]), double(hip[2] - bp[2]),
                              double(hip[1] - bp[1]), double(head[0] - bp[0]), double(head[2] - bp[2]), double(head[1] - bp[1]));
                const float half[2] = {0.5f * (g_pieces[bt].hi[0] - g_pieces[bt].lo[0]), 0.5f * (g_pieces[bt].hi[2] - g_pieces[bt].lo[2])};
                check(posed && std::fabs(hip[0] - bp[0]) < 0.3f && std::fabs(head[0] - bp[0]) < half[0] && std::fabs(hip[2] - bp[2]) < 0.35f && std::fabs(head[2] - bp[2]) < half[1] &&
                          hip[1] - bp[1] > g_pieces[bt].hi[1] && hip[1] - bp[1] < g_pieces[bt].hi[1] + 0.4f, sb);
                g_want_pick = true;
                abed_keys(false);
                go(0.2f);
                check(!abed() && !g_want_pick && !g_server.night.lies(1) && std::hypot(g_feet[0] - stood[0], g_feet[2] - stood[2]) < 0.01f, "E gets them up, where they stood");
                try_sleep(bed_id);
                go(0.2f);
                const bool lay = abed();
                g_surv.damage(2.0f);
                go(0.2f);
                check(lay && !abed() && !g_server.night.lies(1), "and so does being hurt");
                try_sleep(bed_id);
                go(0.2f);
                // Theseus lies down too, by his own request: half, and the night goes.
                sv::Request q2 = asking(sv::Ask::Sleep, bed_id, two);
                for (int k = 0; k < 3; ++k) q2.point[k] = bp[k];
                sv::Why taken = sv::Why::None;
                g_link.ask(2, q2, [&](const sv::Answer& a) { taken = a.why; });
                const uint32_t second = g_structures.place(bt, bp2, q, g_clock.seconds());
                two.feet[0] = bp2[0] - 1.5f;
                q2 = asking(sv::Ask::Sleep, second, two);
                for (int k = 0; k < 3; ++k) q2.point[k] = bp2[k];
                g_link.ask(2, q2, nullptr);
                const float worse = g_surv.health();
                g_clock_skip = 0.0;
                g_joined[1]->said.clear();
                go(0.5f);
                const bool darkens = sleeping() && g_sleep.dark > 0.2f && g_sleep.dark < 0.8f && !g_paused;
                const double before = g_clock.seconds();
                std::vector<engine::mobs::Combat::Target> marks = blow_targets();
                go(1.2f);
                const double after = g_clock.seconds(), skipped = g_clock_skip;
                go(5.0f);
                std::snprintf(sb, sizeof sb, "with a second of the three it passes: %.1f h to %.1f, the weather's clock %.0f s on; health %.1f to %.1f; they are up where they stood",
                              std::fmod(before / 3600.0, 24.0), std::fmod(after / 3600.0, 24.0), skipped, double(worse), double(g_surv.health()));
                check(taken == sv::Why::Taken && darkens && before < day0 + 23.0 * 3600.0 && std::fabs(after - (day0 + 86400.0 + double(g_items.sleep_wake_hour) * 3600.0)) < 1.0 && skipped > 300.0 &&
                          !sleeping() && !abed() && g_surv.health() == g_surv.max_health() && worse < g_surv.max_health() && !g_paused && g_server.night.abed() == 0 &&
                          std::hypot(g_feet[0] - stood[0], g_feet[2] - stood[2]) < 0.01f, sb);
                g_structures.remove(second);
                for (const auto& p : g_joined) leave_world(*p);
                g_joined.clear();
                g_company.frame(0.0f);
                check(!in_company(), "and they go home");
                at(23.0);
                check(try_sleep(bed_id) && g_paused, "alone again, the game stops for a sleep as it did");
                for (int k = 0; k < 1000 && sleeping(); ++k) sleep_frame(1.0f / 30.0f);
                g_walk = walk0;
                g_char_yaw = yaw00;
                for (int k = 0; k < 3; ++k) g_feet[k] = feet0[k];
                g_physics.place_character(feet0[0], feet0[1], feet0[2]);
            }
            test_unshelter(room);
            g_structures.remove(warm);
            g_paused = was_pause;
            g_clock_skip = 0.0;
        }
        g_surv.give(g_items.find("wood"), 10);
        g_surv.give(g_items.find("stone"), 3);
        g_surv.damage(1000.0f);
        check(g_surv.dead(), "(dead)");
        const int deaths0 = g_deaths;
        die_and_wake();
        uint32_t gid = 0;
        const size_t in_grave = grave_items(&gid);
        check(g_deaths == deaths0 + 1 && g_last_death_grave && in_grave == 13 && item_count("wood") == 0 &&
                  item_count("stone") == 0,
              "a grave holds all 13 things carried, and the bag is empty: " + std::to_string(in_grave));
        check(g_last_death_bed && !g_surv.dead() && g_surv.health() > 0.0f, "they wake at the bed, alive");
        std::vector<engine::player::Survival::MapMark> mk = g_surv.marks(fid);
        bool grave_mark = false;
        for (const auto& m : mk) grave_mark = grave_mark || (m.kind == "death" && m.label == "Your grave");
        check(grave_mark, "the map marks the grave");
        take_grave(gid);
        check(item_count("wood") == 10 && item_count("stone") == 3 && g_world.drops().graves() == 0,
              "E on the grave takes everything back, and the grave goes");
        // A grave keeps what does not fit.
        g_surv.give(g_items.find("wood"), 5);
        g_surv.damage(1000.0f);
        die_and_wake();
        grave_items(&gid);
        const int stack = g_items[g_items.find("stone")].stack;
        g_surv.give(g_items.find("stone"), stack * engine::player::Inventory::kSlots);   // a full bag
        take_grave(gid);
        check(g_world.drops().graves() == 1 && grave_items() > 0, "a full bag leaves the rest in the grave");
        g_surv.inventory().clear();
        take_grave(gid);
        check(g_world.drops().graves() == 0 && item_count("wood") == 15 && item_count("stone") == 3,
              "and it is all there once there is room");
        // The bed gone: the next death wakes at the spawn, and the claim is dropped.
        g_structures.remove(bed_id);
        g_surv.damage(1000.0f);
        die_and_wake();
        float b[3];
        check(!g_last_death_bed && !g_surv.bed(fid, b), "with the bed taken down they wake at the spawn and the claim goes");
        check(g_world.drops().graves() == 1 && grave_items() == 18, "(a grave of 18 stays where they fell)");
        // A new person in a world keeps the world's hour.
        const double clock = g_clock.seconds();
        engine::player::Survival probe;
        probe.init(&g_items);
        probe.set_recipes(&g_recipes);
        probe.set_clock(&g_clock);
        probe.new_character();
        check(g_clock.seconds() == clock, "a new character does not move the world's clock (new_game does)");
    }

    // --- D. the save, atomically ------------------------------------------------------
    std::fprintf(f, "\nD. a save is written beside the last and swapped in, keeping one backup\n");
    const double clock_d = 2.0 * 86400.0 + 10.0 * 3600.0;
    {
        g_clock.set(clock_d);
        g_world.set_game_time(clock_d);
        g_surv.give(g_items.find("wood"), 2);
        std::string err;
        const bool s1 = save_session(err);
        const bool s2 = save_session(err);
        const std::string wd = engine::saves::world_dir("old"), cp = engine::saves::character_path("hero");
        check(s1 && s2, "two saves " + err);
        check(session_dir_has(wd + ".old/world.txt") && session_dir_has(cp + ".old"),
              "the one before is kept as .old, for the world and the character");
        check(!session_dir_has(engine::saves::saving_dir(wd)) && !session_dir_has(cp + ".saving"),
              "and nothing half written is left behind");
        const std::string text = read_text(cp);
        char want[64];
        std::snprintf(want, sizeof want, "place %08x %.3f", fid, double(stand[0]));
        check(text.find(want) != std::string::npos, "the character remembers where it stood in this world");
        g_world.drops().clear();
        const WorldLoad wl = load_world(wd);
        check(!wl.mismatch && g_world.drops().graves() == 1 && grave_items() == 18,
              "the grave comes back through the save with its 18 things");
        // A still of it: from in front of the headstone, a little to one side.
        for (const engine::Drops::Drop& d : g_world.drops().drops()) {
            if (d.shape != engine::Drops::Shape::Grave) continue;
            const float yaw = 2.0f * std::atan2(d.rot[1], d.rot[3]);
            const float fx = std::sin(yaw), fz = std::cos(yaw);       // the model's +z: the mound's side
            const float rx = std::cos(yaw), rz = -std::sin(yaw);
            engine::Camera c = g_camera;
            c.x = d.pos[0] + fx * 2.3f + rx * 0.9f;
            c.z = d.pos[2] + fz * 2.3f + rz * 0.9f;
            c.y = d.pos[1] + 1.25f;
            c.yaw = std::atan2(d.pos[0] - c.x, d.pos[2] - c.z);
            c.pitch = -0.35f;
            RECT cr;
            GetClientRect(hwnd, &cr);
            engine::ViewConstants v = {};
            fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), 0.0f, v);
            std::string cerr;
            g_renderer.set_time_of_day(15.0f);
            for (int k = 0; k < 3; ++k) g_feet[k] = d.pos[k];
            stamp_trample();         // what every frame of play does round it
            g_renderer.capture(v, "build/session_grave.bmp", cerr);
            std::fprintf(f, "   build/session_grave.bmp is the grave %s\n", cerr.c_str());
            break;
        }
        // A save interrupted half way leaves a .saving folder; the next save clears it away.
        engine::saves::make_dirs(engine::saves::saving_dir(wd));
        check(save_session(err) && !session_dir_has(engine::saves::saving_dir(wd)),
              "an abandoned .saving folder does not stop the next save " + err);
    }

    // --- E. what needs a new process -----------------------------------------------------
    std::fprintf(f, "\nE. another seed, or a second world, starts the engine again\n");
    {
        g_session.active = false;   // as at the menu of THIS process, which has entered once
        std::string err;
        const Enter e = enter_session("old", "hero", false, seed, err);
        check(e == Enter::Relaunch, "the same world again in this process is a relaunch");
        const std::string fl = session_flags("w1", "hero", 1, true);
        check(fl.find("--seed 1 --enter --world-name w1 --char-name hero --new-world") == 0, "its flags: " + fl);
        check(session_flags("", "", 7, false).find("--seed 7 --menu") == 0, "and back to the menu over a seed");
        g_session.active = true;
    }

    // --- E2. joining somebody, from the menu ---------------------------------------------
    // A host of this machine's own is called through the menu itself, its buttons pressed.
    std::fprintf(f, "\nE2. joining a friend from the menu\n");
    {
        g_session = Session();
        g_session.front_end = true;
        g_session.autosave_s = 0.0;
        setup_ui(hwnd);
        check(g_ui.ready(), "the menus come up");
        g_ui.run("mainmenu.open()");
        std::vector<std::string> turned;
        const std::string where = "127.0.0.1:7661";
        sv::Party party;
        sv::Link line;
        sv::Terms terms = our_terms();
        sv::Welcome w;
        w.seed = seed;
        w.field = fid;
        w.world = "crete";
        w.host = "Minos";
        party.turned_away = [&](const std::string&, const std::string& why) { turned.push_back(why); };
        std::string err;
        // The window's frames, until `till` or for so long.
        auto frames = [&](float s, const std::function<bool()>& till) {
            const double t0 = engine::startup_now_ms();
            while (engine::startup_now_ms() - t0 < double(s) * 1000.0) {
                party.update(0.016f);
                join_frame(0.016f);
                g_ui.update(0.016f);
                if (till && till()) return true;
                Sleep(5);
            }
            return !till;
        };
        auto still = [&](const char* path) {
            engine::ViewConstants v = {};
            fill_view(g_camera, float(g_renderer.width()), float(g_renderer.height()), 0.0f, v);
            std::string e;
            g_renderer.set_capture_overlay(true);
            g_renderer.capture(v, path, e);
            g_renderer.set_capture_overlay(false);
        };
        auto press = [&](const char* id) { const bool ok = script_click(id); frames(0.1f, nullptr); return ok; };
        auto shows = [&](const char* id, const std::string& words) { return script_says(id, words); };
        frames(0.3f, nullptr);
        g_camera.x = g_spawn.x;
        g_camera.y = g_spawn.ground + 12.0f;
        g_camera.z = g_spawn.z;
        still("build/session_menu.bmp");
        check(press("btn-join-screen"), "Join a friend, pressed");
        check(script_types("address", "") && press("btn-join") && shows("message-join", "Type the host"), "with no address it is asked for");
        check(script_types("address", "my friends house") && press("btn-join") && shows("message-join", "is not an address"), "what is no address is not called");
        check(script_types("address", "1.2.3.4 --menu") && press("btn-join") && shows("message-join", "is not an address"), "nor one with something after it");
        check(script_types("address", where) && press("btn-join") && join_state() == "calling" && shows("calling", where), "somebody is called, and the menu says so");
        auto there = [&](const char* id, bool is) { return script_ui(id, std::string("assert((e.style.display ~= 'none') == ") + (is ? "true" : "false") + ")"); };
        check(there("btn-join-stop", true) && there("btn-join", false), "with Stop in the place of Join");
        still("build/session_join_calling.bmp");
        check(press("btn-join-stop") && join_state().empty(), "and is not, when it is stopped");
        check(there("btn-join-stop", false) && there("btn-join", true), "and Join is back");
        // Nobody is there; then one who has other tables, one whose world is full, and one who will have them.
        press("btn-join");
        frames(25.0f, [&] { return shows("message-join", "You could not join"); });
        check(shows("message-join", "You could not join: nobody answered"), "nobody there: nobody answered");
        terms.tables[1].second ^= 1;
        check(party.open(where, line, terms, w, err), "a host is up " + err);
        press("btn-join");
        frames(10.0f, [&] { return shows("message-join", "You could not join: your"); });
        check(shows("message-join", "You could not join: your game files differ from the host's: " + terms.tables[1].first), "other tables: which, by name");
        still("build/session_join_refused.bmp");
        terms = our_terms();
        ++terms.protocol;
        check(party.open(where, line, terms, w, err), "another host " + err);
        press("btn-join");
        frames(10.0f, [&] { return shows("message-join", "another version"); });
        check(shows("message-join", "You could not join: the host has another version of the game"), "another version of the game is said to be");
        check(party.open(where, line, our_terms(), w, err), "a third " + err);
        {
            std::vector<std::unique_ptr<sv::Guest> > full;
            for (int i = 0; i < sv::kGuests; ++i) {
                full.emplace_back(new sv::Guest);
                std::string e;
                full.back()->call(where, our_terms(), "Theseus", e);
                frames(5.0f, [&] { full.back()->update(0.016f); return full.back()->is() == sv::Guest::Is::Welcome; });
            }
            press("btn-join");
            frames(10.0f, [&] { return shows("message-join", "full"); });
            check(shows("message-join", "You could not join: the world is full"), "a full world is said to be");
            for (auto& g : full) g->leave();
        }
        frames(5.0f, [&] { return party.coming() == 0; });
        press("btn-join");
        frames(10.0f, [&] { return !g_session.relaunch.empty(); });
        check(g_session.relaunch.find("--join " + where + " --char-name hero") == 0, "welcome, the game starts again to join: " + g_session.relaunch);
        MSG m;
        while (PeekMessageA(&m, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {}       // it asked to be ended for that
        const engine::saves::LastJoin lj = engine::saves::read_last_join();
        check(lj.address == where && lj.character == "hero" && saves_view().join_address == where, "and the address is there the next time");
        party.close();
        g_session.relaunch.clear();
        // Words of a stranger's go through a command line and come out as they were.
        const std::string words = "It's \"over\" -- the host's was 100% full_ & <b>gone</b>";
        const std::string flag = as_flag(words);
        check(from_flag(flag) == words && flag.find_first_of(" \"-<>&") == std::string::npos, "why they are at the menu goes there whole, and is one flag: " + flag);
        want_hosting(true);
        check(session_flags("w1", "hero", 1, true).find(" --host") != std::string::npos, "friends let in at the menu are let in by the next program");
        want_hosting(false);
        check(session_flags("w1", "hero", 1, true).find("--host") == std::string::npos, "and not unless they are");
        g_ui.shutdown();
        g_renderer.set_overlay(nullptr);
        g_paused = false;
    }
    // --- E3. what a guest had when the line went -------------------------------------------
    std::fprintf(f, "\nE3. what a guest has when the line goes is kept beside his character\n");
    {
        const std::string cp = engine::saves::character_path("lost_one");
        std::string err;
        engine::player::Survival was = g_surv, now = g_surv;
        was.set_on_given(nullptr);
        now.set_on_given(nullptr);
        const int stone = g_items.find("stone"), had = was.inventory().count_of(stone);
        check(keep_character(was, cp, err), "a character as the world was saved " + err);
        now.give(stone, 4);
        check(set_aside(now, cp, 0xABCDEF0123456789ull, err), "and four stones more when the line went " + err);
        engine::player::Survival s = was;
        check(!take_aside(s, cp, 0x1111ull) && s.inventory().count_of(stone) == had, "the world has been loaded since: they are gone, as they are from it");
        check(take_aside(s, cp, 0xABCDEF0123456789ull) && s.inventory().count_of(stone) == had + 4, "it has gone on without a break: they are his");
        check(keep_character(s, cp, err) && !take_aside(s, cp, 0xABCDEF0123456789ull), "and once he is saved they are not kept twice");
        const uint64_t run = g_company.run();
        company_rewound();
        check(run != 0 && run == run && g_company.run() != run, "a world that is loaded again is another to them");
        std::string terr;
        delete_save("character", "lost_one");
        g_session.active = true;
    }

    // --- F. back into the world, in a new process -----------------------------------------
    std::fprintf(f, "\nF. a second process enters the same world (--session-carry 2)\n");
    {
        std::string rep;
        const int code = run_child("--session-carry 2 --seed " + std::to_string(static_cast<unsigned long long>(seed)),
                                   "build/session_carry.txt", rep);
        std::fprintf(f, "%s", rep.c_str());
        check(code == 0 && !rep.empty(), "it passed (exit " + std::to_string(code) + ")");
    }
    std::fprintf(f, "\nG. a third carries the character into a new world of another seed (--session-carry 3)\n");
    {
        std::string rep;
        const int code = run_child("--session-carry 3 --seed " + std::to_string(static_cast<unsigned long long>(seed + 1)),
                                   "build/session_carry.txt", rep);
        std::fprintf(f, "%s", rep.c_str());
        check(code == 0 && !rep.empty(), "it passed (exit " + std::to_string(code) + ")");
        const std::vector<engine::saves::WorldEntry> ws = engine::saves::list_worlds(worldgen::kGeneratorVersion);
        int playable = 0;
        for (const auto& e : ws) playable += e.current ? 1 : 0;
        check(ws.size() == 3 && playable == 2, "the menu now lists 3 worlds, 2 playable");
    }

    std::fprintf(f, "\n%s: %d failure%s\n", check.fails ? "FAIL" : "PASS", check.fails, check.fails == 1 ? "" : "s");
    std::fclose(f);
    g_session.active = false;   // nothing of this saves on the way out
    return check.fails;
}

// --session-carry <2|3>: the menu's second and third processes for
// --session-test. 2: back into the world "old", where everything saved must
// come back -- the clock, the bag, the grave, the place they stood. 3: the
// same character into a NEW world of this (other) seed: its bag and what it
// has held come with it, and nothing of the first world does.
int run_session_carry(const engine::TestRun& args) {
    const char* cmdline = args.cmdline;
    FILE* f = std::fopen("build/session_carry.txt", "w");
    if (!f) return 1;
    ProgressCheck check{f};
    engine::saves::set_root(kSessionRoot);
    const std::string cl = cmdline ? cmdline : "";
    const int phase = std::atoi(cl.c_str() + cl.find("--session-carry") + 16);
    g_session = Session();
    g_session.front_end = true;
    g_session.autosave_s = 0.0;
    const uint32_t fid = g_world.ground().field_id();
    if (phase == 2) {
        engine::ui::PlayRequest r;
        r.world = "old";
        r.character = "hero";
        const std::string said = request_play(r);
        check(said.empty() && g_session.active, "  entered in place: '" + said + "'");
        check(std::fabs(g_clock.seconds() - (2.0 * 86400.0 + 10.0 * 3600.0)) < 1.0, "  at the saved hour, day 3 10:00");
        check(item_count("wood") == 2 && item_count("stone") == 0, "  with the saved bag (2 wood)");
        check(g_world.drops().graves() == 1 && grave_items() == 18, "  and the grave of 18 where they fell");
        check(std::fabs(g_snap_feet[0] - (g_spawn.x + 6.0f)) < 0.01f && std::fabs(g_snap_feet[2] - (g_spawn.z + 3.0f)) < 0.01f &&
                  std::fabs(g_camera.yaw - 1.25f) < 1e-3f,
              "  standing where they last stood, facing as they faced");
    } else {
        engine::ui::PlayRequest r;
        r.world = "w1";
        r.character = "hero";
        r.create = true;
        r.seed = std::to_string(static_cast<unsigned long long>(engine::SeedGround::world_seed));
        const std::string said = request_play(r);
        check(said.empty() && g_session.active, "  a new world of this seed made and entered: '" + said + "'");
        check(item_count("wood") == 2 && g_surv.held("stone"), "  the character brought its bag and what it has held");
        check(g_surv.marks(fid).empty(), "  and none of the first world's marks show here");
        check(std::fabs(g_clock.seconds() - double(g_items.start_hour) * 3600.0) < 1.0, "  at the new world's start hour");
        check(g_world.drops().graves() == 0, "  and no grave: that is in the other world");
    }
    std::fprintf(f, "  carry %d: %s, %d failure%s\n", phase, check.fails ? "FAIL" : "PASS", check.fails,
                 check.fails == 1 ? "" : "s");
    std::fclose(f);
    g_session.active = false;
    return check.fails;
}

// THE SERVER WITH NOBODY AT IT, AND COPIES OF THE GAME JOINED TO IT (docs/adr-036-multiplayer.md
// phase 6). Included by main.cpp after join_test.inl, whose scripts it goes on with.
//
//   engine.exe --server-test [ping]   build/server_test.txt; the exit code its failures
//   engine.exe --server-test at <address[:port]>
//                                     ... against one that runs somewhere else already, with
//                                     $BIOMES_JOIN_PASSWORD: what needs its orders is left out
//
// server.exe beside this program is started with a home of its own under build/dedicated_test, and
// two copies join it: they walk, dig and build in one another's sight, fight what comes, are
// saved when it saves, are sent away, lose it and find it again.

bool script_serving() { return g_script.compare(0, 4, "srv_") == 0; }

void script_serves(std::vector<ScriptStep>& s) {
    auto nothing = std::function<void()>();
    const bool one = g_script == "srv_one", two = g_script == "srv_two";
    const std::string me = g_script.substr(4);
    static float left_at[3];
    static size_t built = 0;
    s.push_back({1.0f, [] {
        script_say_who();
        script_check(g_me.id >= 2 && g_mirror->mirror.ready(), "as a guest, with the world already there");
        const engine::ui::CompanyView v = company_view();
        bool host = false;
        for (const auto& p : v.people) host = host || p.host;
        script_check(v.guest && !host && v.host == "Testing" && !v.people.empty() && v.people[0].ping_ms >= 0, "its menu names the server, " + v.host + ", has nobody down as host, and knows how far off it is");
        g_camera.yaw = 0.0f;
    }, nullptr, nullptr});
    s.push_back({0.1f, [me] { script_mark((me + "_in").c_str()); }, nullptr, nullptr});
    if (one || two) {
        const std::string other = one ? "two" : "one";
        s.push_back({120.0f, nothing, nullptr, [other] { return script_there((other + "_in").c_str()); }});
        script_plays(s, one ? 0.0f : 3.1415926f);
        s.push_back({0.1f, [me] { script_mark((me + "_played").c_str()); }, nullptr, nullptr});
        s.push_back({60.0f, nothing, nullptr, [other] { return script_there((other + "_played").c_str()); }});
        s.push_back({0.5f, [one] { script_seen(one ? "the second" : "the first"); }, nullptr, nullptr});
        // Something with a club comes for them, and is dealt with.
        if (one) {
            static float hurt = 0.0f;
            static bool met = false;
            s.push_back({0.5f, [] {
                script_hold("stone_axe");
                if (FILE* f = std::fopen((g_script_dir + "/foe_at").c_str(), "w")) { std::fprintf(f, "%.2f %.2f", double(g_feet[0]) + 7.0, double(g_feet[2])); std::fclose(f); }
                script_mark("want_foe");
            }, nullptr, nullptr});
            s.push_back({40.0f, [] { hurt = g_surv.health(); met = false; }, [] {
                for (const engine::mobs::Mob& m : drawn_mobs())
                    if (g_creature_table.kinds[size_t(m.kind)].id == "satyr" && std::hypot(m.pos[0] - g_feet[0], m.pos[2] - g_feet[2]) < 20.0f) {
                        met = true;
                        script_look_at(m.pos[0], m.pos[1] + 1.0f, m.pos[2]);
                        g_script_ahead = std::hypot(m.pos[0] - g_feet[0], m.pos[2] - g_feet[2]) > 2.0f ? 1.0f : 0.0f;      // it hears them come
                    }
            }, [] { return met && g_surv.health() < hurt - 0.5f; }});
            s.push_back({0.1f, [] { script_check(g_surv.health() < hurt, "a satyr comes for it, and its blow lands: " + std::to_string(int(hurt)) + " to " + std::to_string(int(g_surv.health()))); }, nullptr, nullptr});
            s.push_back({40.0f, nothing, [] {
                static float wait = 0.0f;
                met = false;
                for (const engine::mobs::Mob& m : drawn_mobs())
                    if (g_creature_table.kinds[size_t(m.kind)].id == "satyr") { met = true; script_look_at(m.pos[0], m.pos[1] + 1.0f, m.pos[2]); g_script_ahead = std::hypot(m.pos[0] - g_feet[0], m.pos[2] - g_feet[2]) > 1.8f ? 1.0f : 0.0f; }
                if ((wait -= 1.0f / 60.0f) <= 0.0f) { wait = 0.9f; g_surv.rest(); g_want_chop = true; }
            }, [] { return !met; }});
            s.push_back({0.1f, [] { g_script_ahead = 0.0f; script_check(!met, "and falls to its axe"); }, nullptr, nullptr});
            s.push_back({0.1f, [] { script_mark("foe_done"); }, nullptr, nullptr});
        } else {
            s.push_back({120.0f, nothing, nullptr, [] { return script_there("foe_done"); }});
            s.push_back({0.1f, [] {
                const int n = g_onlook.shows.tally["hit_creature"] - g_flesh_heard;
                if (std::getenv("BIOMES_SERVER_TEST")) script_check(n > 0 && g_onlook.shows.tally["blood"] > 0, "it hears the first's axe bite the satyr, " + std::to_string(n) + " times, and sees the blood");
            }, nullptr, nullptr});
        }
        // One moment of it, as each has it.
        s.push_back({120.0f, nothing, nullptr, [] { return script_there("held"); }});
        s.push_back({3.0f, nothing, nullptr, nullptr});
        s.push_back({0.5f, [me] {
            script_facts("guest_" + me + ".facts");
            const sv::Mirror::Tally& t = g_mirror->mirror.tally;
            script_check(t.refused == 0 && g_link.tally.bad == 0, "refused nothing it was told, and had nothing that could not be sent (" + std::to_string(t.amiss) + " things asked for again)");
            for (const sv::Person& p : drawn_people()) if (p.id != g_me.id) script_look_at(p.at[0], p.at[1] + 0.8f, p.at[2]);
            script_still("server_" + me + ".bmp");
            script_mark((me + "_told").c_str());
        }, nullptr, nullptr});
        script_saves(s, "saved");
        s.push_back({0.1f, [me] {
            for (int k = 0; k < 3; ++k) left_at[k] = g_feet[k];
            if (FILE* f = std::fopen((g_script_dir + "/" + me + "_left_at").c_str(), "w")) { std::fprintf(f, "%.2f %.2f %zu", double(g_feet[0]), double(g_feet[2]), g_structures.pieces().size()); std::fclose(f); }
            script_mark((me + "_saved").c_str());
        }, nullptr, nullptr});
        if (two) { s.push_back({60.0f, nothing, nullptr, nullptr}); return; }      // until it is sent away
        s.push_back({60.0f, nothing, nullptr, [] { return company_view().people.size() == 1; }});
        s.push_back({0.1f, [] { script_check(drawn_people().size() <= 1, "the second is gone from its world, and it is still in it"); }, nullptr, nullptr});
        s.push_back({0.1f, [] { if (g_run.out) std::fprintf(g_run.out, "done\n"); PostQuitMessage(0); }, nullptr, nullptr});
        return;
    }
    // Come again, to a server that was stopped and started: until it stops once more.
    s.push_back({0.5f, [] {
        double x = 0.0, z = 0.0;
        std::sscanf(script_text(g_script_dir + "/one_left_at").c_str(), "%lf %lf %zu", &x, &z, &built);
        const double d = std::hypot(double(g_feet[0]) - x, double(g_feet[2]) - z);
        char b[200];
        std::snprintf(b, sizeof b, "it stands where it left, %.1f m off, and %zu pieces of the %zu there were are there", d, g_structures.pieces().size(), built);
        script_check(d < 3.0 && built >= 4 && g_structures.pieces().size() == built, b);
        script_check(script_has("horn_pick") == 1 && g_world.edits().brick_count() > 0, "with what it had, and the holes in the ground");
    }, nullptr, nullptr});
    s.push_back({0.1f, [me] { script_mark((me + "_seen").c_str()); }, nullptr, nullptr});
    s.push_back({60.0f, nothing, nullptr, nullptr});
}

int run_server_test(const engine::TestRun&) {
    auto whole = [](const std::string& path) {
        std::string s;
        if (FILE* q = std::fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, q)) > 0;) s.append(b, n); std::fclose(q); }
        return s;
    };
    std::remove("build/server_test.txt");
    FILE* f = std::fopen("build/server_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto lines = [&](const std::string& path) {
        std::vector<std::string> v;
        std::string t, l;
        t = whole(path);
        for (char c : t) { if (c == '\n') { if (!l.empty()) v.push_back(l); l.clear(); } else if (c != '\r') l += c; }
        if (!l.empty()) v.push_back(l);
        return v;
    };
    const std::string cl = GetCommandLineA(), after = cl.substr((std::min)(cl.size(), cl.find("--server-test") + 13));
    int ping = 0;
    char far_at[80] = "";
    if (std::sscanf(after.c_str(), " at %79s", far_at) != 1) std::sscanf(after.c_str(), " %d", &ping);
    const bool ours = !far_at[0];
    const std::string dir = std::string("build/dedicated_test/") + (ours ? std::to_string(ping) : "away"), home = dir + "/home";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (engine::saves::path_exists(dir)) { check(false, "VOID: " + dir + " is in use"); std::fclose(f); return 1; }
    engine::saves::make_dirs(home);
    const std::string at = ours ? "127.0.0.1:" + std::to_string(7660 + (ping ? 1 : 0)) : far_at;
    char exe[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const std::string server = (std::filesystem::path(exe).parent_path() / "server.exe").string();
    const char* kWord = "salt-and-olives";
    if (ours) {
        if (FILE* c = std::fopen((home + "/server.cfg").c_str(), "w")) {
            std::fprintf(c, "name = Testing\nworld = shared\nseed = 0\npassword = %s\naddress = 127.0.0.1\nport = %s\n", kWord, at.substr(at.find(':') + 1).c_str());
            std::fclose(c);
        }
        SetEnvironmentVariableA("BIOMES_SERVER_TEST", "1");
        SetEnvironmentVariableA(kPasswordVar, kWord);
    }
    auto there = [&](const std::string& n) { return engine::saves::file_exists(dir + "/" + n); };
    auto wait_for = [&](const std::string& n, Copy& by, float s) {
        const double t0 = engine::startup_now_ms();
        while (!there(n) && !by.over(100) && engine::startup_now_ms() - t0 < double(s) * 1000.0) {}
        return there(n);
    };
    auto mark = [&](const char* n, const std::string& s = "1") { if (FILE* q = std::fopen((dir + "/" + n).c_str(), "w")) { std::fputs(s.c_str(), q); std::fclose(q); } };
    auto told = [&](const char* who) {
        bool done = false;
        for (const std::string& s : lines(dir + "/srv_" + who + ".txt")) {
            if (s == "done") done = true;
            else check(s.compare(0, 2, "ok") == 0, std::string(who) + ": " + (s.size() > 6 ? s.substr(6) : s));
        }
        return done;
    };
    auto order = [&](const std::string& words) {
        std::string a;
        if (!sv::tell_server(home, words, a)) check(false, "it answers '" + words + "': " + a);
        while (!a.empty() && a.back() == '\n') a.pop_back();
        return a;
    };
    const std::string log = home + "/logs/server.log";
    auto logged = [&](const std::string& what) { return whole(log).find(what) != std::string::npos; };
    auto up = [&](Copy& S, int times) {
        S.start("--home " + home + " --set autosave=30", server);
        const double t0 = engine::startup_now_ms();
        for (;;) {
            int n = 0;
            for (const std::string& l : lines(log)) n += l.find("listening") != std::string::npos ? 1 : 0;
            if (n >= times || S.over(100) || engine::startup_now_ms() - t0 > 60000.0) return n >= times;
        }
    };
    const std::string rest = " --no-menu --no-audio --res 1280 720 --sea-state 0.2 --script-dir " + dir + (ping ? " --net-rough 150 2" : "");
    auto join = [&](const char* name, const std::string& script) { return "--join " + at + rest + " --saves-root " + dir + "/saves_" + name + " --char-name " + name + " --script srv_" + script; };
    std::fprintf(f, "%s, %s\n", at.c_str(), ping ? "150 ms and 2% of messages lost" : "as the line is");

    Copy S;
    if (ours && !up(S, 1)) {
        check(false, "the server is up; it ended with " + std::to_string(S.over(0) ? S.code() : -1));
        for (const std::string& l : lines(log)) std::fprintf(f, "      %s\n", l.c_str());
        std::fclose(f);
        return fails;
    }
    if (ours) {
        check(true, "the server is up: " + order("who"));
        // Whoever has the word wrong, or none, builds no world.
        for (const char* w : {"", "salt-and-olive"}) {
            SetEnvironmentVariableA(kPasswordVar, *w ? w : nullptr);
            Copy no;
            no.start(join("Stranger", "one"));
            const bool over = no.over(30000);
            std::string why;
            for (const std::string& s : lines("build/join.txt")) why += s;
            check(over && no.code() == 3 && why.find("password") != std::string::npos, std::string(*w ? "a wrong password" : "no password") + ": " + why);
        }
        SetEnvironmentVariableA(kPasswordVar, kWord);
        order("quiet");
    }
    {
        Copy A, B;
        A.start(join("Ariadne", "one"));
        check(wait_for("one_in", A, 120.0f), "the first is in");
        B.start(join("Bion", "two"));
        check(wait_for("two_in", B, 120.0f), "and the second");
        if (ours && wait_for("want_foe", A, 180.0f)) {
            check(order("spawn satyr " + script_text(dir + "/foe_at")) == "there it is", "a satyr by the first");
            for (int i = 0; i < 5 && !there("foe_done"); ++i) { Sleep(1500); std::fprintf(f, "      %s\n", order("creatures").c_str()); }
        }
        else if (!ours) mark("held");
        if (ours && wait_for("foe_done", A, 120.0f)) {
            const std::string who = order("who");
            check(who.find("Ariadne") != std::string::npos && who.find("Bion") != std::string::npos && who.find("2 of 8") != std::string::npos, "who: " + who);
            order("say hello out there");
            order("hold");
            mark("held");
        }
        if (wait_for("one_told", A, 60.0f) && wait_for("two_told", B, 60.0f)) {
            if (ours) order("facts " + dir + "/server.facts");
            for (const char* w : ours ? std::initializer_list<const char*>{"server", "guest_two"} : std::initializer_list<const char*>{"guest_two"}) {
                std::vector<std::string> a = lines(dir + "/" + w + ".facts"), b = lines(dir + "/guest_one.facts"), how;
                const size_t d = sv::differences(a, b, 12, how);
                check(a.size() > 5 && d == 0, std::string(w) + " and the first have " + std::to_string(d) + " differences in " + std::to_string(a.size()) + " things");
                for (const std::string& s : how) std::fprintf(f, "      %s\n", s.c_str());
            }
        } else check(false, "both say how they have it");
        if (ours) {
            order("go");
            check(order("save") == "saved", "it saves");
            mark("saved");
        }
        if (ours && wait_for("one_saved", A, 90.0f) && wait_for("two_saved", B, 60.0f)) {
            mark("want", "You were sent away");
            check(order("ban Bion").find("Bion is out") == 0 && order("bans").find("127.0.0.1") != std::string::npos, "the second is banned");
            const bool out = B.over(30000);
            check(told("two") && out, "and is out of the game");
            const std::vector<std::string> next = lines(dir + "/next_srv_two");
            check(next.size() == 1 && next[0].find("--menu") == 0, "at the main menu: " + (next.empty() ? std::string("not") : next[0]));
            Copy no;
            no.start(join("Bion", "two"));
            const bool over = no.over(30000);
            std::string why;
            for (const std::string& s : lines("build/join.txt")) why += s;
            check(over && no.code() == 3 && why.find("not let in") != std::string::npos, "and does not come in again: " + why);
            check(order("unban 127.0.0.1").find("may come in") != std::string::npos && order("bans") == "nobody is banned", "till that is taken back");
        }
        const bool out = A.over(60000);
        check(told("one") && out && A.code() == 0, "the first leaves of its own accord");
    }
    if (ours) {
        const double t0 = engine::startup_now_ms();
        while (!logged("stands still") && engine::startup_now_ms() - t0 < 15000.0) Sleep(200);
        Sleep(2500);
        const std::string was = order("who");
        Sleep(3000);
        check(was.find("standing still") != std::string::npos && order("who").substr(0, 40) == was.substr(0, 40), "with nobody in it the world stands still: " + was);
        order("stop");
        check(S.over(20000) && S.code() == 0, "it stops when it is told to");
        Copy T;
        if (up(T, 2)) {
            Copy A;
            A.start(join("Ariadne", "again"));
            check(wait_for("again_seen", A, 120.0f), "started again, it is come back to");
            order("stop");
            const bool out = A.over(30000);
            check(told("again") && out, "and as it stops they are out");
            check(T.over(20000) && T.code() == 0, "and so is it");
            const std::vector<std::string> next = lines(dir + "/next_srv_again");
            check(next.size() == 1 && next[0].find("--menu") == 0, "on to the main menu");
            const std::string kept = dir + "/saves_Ariadne/characters/Ariadne.txt";
            auto bag = [&](const std::string& path) { std::vector<std::string> v; for (const std::string& s : lines(path)) if (s.compare(0, 5, "slot ") == 0) v.push_back(s); return v; };
            check(bag(kept).size() >= 3 && bag(kept) == bag(kept + ".aside"), "with its character saved as the world was, and nothing lost");
        } else check(false, "it starts again");
        check(!logged("NOT SAVED") && !logged("THE STORY IS OFF"), "and has had nothing to complain of");
        for (const std::string& l : lines(log)) std::fprintf(f, "      %s\n", l.c_str());
    }
    std::fprintf(f, "\n%d failures\n", fails);
    std::fclose(f);
    return fails;
}

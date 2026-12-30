// THE SERVER WITH NOBODY AT IT (engine/server/dedicated.h), called over this machine's own
// address by callers with no world of their own: strangers and wrong passwords, a full one and an
// empty one, whoever would do it harm, the night, saving, stopping and coming back. Included by
// server.cpp. The game itself joined to it is `engine --server-test`.

void dedicated_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    namespace fs = std::filesystem;
    using Is = engine::server::Guest::Is;
    char line[600];
    std::string err;
    std::error_code ec;
    // $BIOMES_TEST_SLOT: another place and port, so that several can be run at once.
    const int slot = std::getenv("BIOMES_TEST_SLOT") ? std::atoi(std::getenv("BIOMES_TEST_SLOT")) : 0;
    const std::string home = "build/server_test/home" + std::to_string(slot);
    fs::remove_all(home, ec);
    auto write = [](const std::string& path, const std::string& s) { if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(s.data(), 1, s.size(), f); std::fclose(f); } };
    auto text = [](const std::string& path) { std::string s; if (FILE* f = std::fopen(path.c_str(), "rb")) { for (int c; (c = std::fgetc(f)) != EOF;) s += char(c); std::fclose(f); } return s; };

    // --- how it is to be ---
    {
        Config a, b;
        a.home = b.home = home;
        bool made = false, again = true;
        const bool first = load_config(a, err, made), second = load_config(b, err, again);
        check(first && made && second && !again && a.password.size() == 14 && b.password == a.password && b.seed == a.seed && b.port == 7636 && b.players == 8,
              "with no server.cfg one is written, with a password of its own, and is what is read the next time");
        const std::string cfg = text(home + "/server.cfg");
        size_t refused = 0, n = 0;
        std::string how;
        for (const char* bad : {"sead = 4", "port = 70000", "port = 12x", "players = 9", "players = 0", "autosave = 0", "world = ../../etc", "world =", "just words", "seed = -1", "seed = nan"}) {
            ++n;
            write(home + "/server.cfg", cfg + bad + "\r\n");
            Config c;
            c.home = home;
            const bool ok = load_config(c, err, made);
            refused += !ok && err.find("line 16") != std::string::npos ? 1 : 0;
            if (ok) how += std::string(" '") + bad + "'";
        }
        write(home + "/server.cfg", "\xEF\xBB\xBF" "name = Windows wrote this\r\npassword = two words = fine \r\n");
        Config c;
        c.home = home;
        const bool dos = load_config(c, err, made);
        check(refused == n && dos && c.name == "Windows wrote this" && c.password == "two words = fine", ("a line it cannot follow is refused by its number, and Windows' own endings are none" + how).c_str());
        write(home + "/server.cfg", cfg);
        Lock one, two;
        std::string why;
        check(one.take(home, err) && !two.take(home, why) && !why.empty(), "a second server with the same home is refused");
    }

    // --- a new world ---
    Config c;
    c.home = home;
    c.world = "crete";
    c.name = "Minos";
    c.password = "labyrinth";
    c.address = "127.0.0.1";
    c.port = kPort + 21 + slot;
    c.players = 2;
    const std::string where = "127.0.0.1:" + std::to_string(c.port), dir = home + "/worlds/crete";
    std::vector<std::string> log;
    std::unique_ptr<Dedicated> D(new Dedicated);
    auto begin = [&](Dedicated& d) {
        d.say = [&](const std::string& s) { log.push_back(s); };
        d.tests = true;
        const bool ok = d.open(c, err);
        if (ok) d.sim.table.spawns.clear();
        return ok;
    };
    auto logged = [&](const std::string& s) { int n = 0; for (const std::string& l : log) n += l.find(s) != std::string::npos ? 1 : 0; return n; };
    if (!begin(*D)) { check(false, ("it opens: " + err).c_str()); return; }
    const Terms ours = terms_here(uint32_t(worldgen::kGeneratorVersion), "");
    auto pump = [&](const std::vector<Caller*>& all, float seconds, const std::function<bool()>& until) {
        const Clock::time_point t0 = Clock::now();
        while (ms_since(t0) < 1000.0 * double(seconds)) {
            if (D) D->frame(kStep);
            for (Caller* j : all) j->update(float(kStep));
            if (until && until()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        return !until;
    };
    // "" and they are welcome, or why not.
    auto calls = [&](Caller& j, const char* name, const std::string& word) {
        std::string e;
        j.name = name;
        if (!j.guest.call(where, ours, name, e, word)) return "cannot call: " + e;
        pump({&j}, 12.0f, [&] { return j.guest.is() == Is::Welcome || j.guest.is() == Is::Over; });
        return j.guest.is() == Is::Welcome ? std::string() : j.guest.why() + ".";
    };
    const worldgen::SpawnPoint sp = D->world.ground().world().spawn;
    const float start[3] = {sp.x, D->world.ground_below(sp.x, sp.z, sp.ground + 3.0f), sp.z};
    {
        const double was = D->clock.seconds(), weather = D->world.weather_time();
        pump({}, 1.0f, nullptr);
        for (int i = 0; i < 600; ++i) D->frame(kStep);
        check(engine::saves::file_exists(dir + "/world.txt") && D->clock.seconds() == was && D->world.weather_time() == weather && D->script_ok, "a world is made and saved, and with nobody in it no time goes by");
    }

    // --- the door ---
    {
        Caller a, b, n;
        const std::string none = calls(a, "Theseus", ""), wrong = calls(b, "Theseus", "labyrinths");
        check(none.find("wants a password") != std::string::npos && wrong.find("not the password") != std::string::npos && D->company.party.here() == 0, ("with no password, \"" + none + "\"; with a wrong one, \"" + wrong + "\"").c_str());
        D->company.party.door.wrong = 3;
        D->company.party.door.shut_s = 1.5f;
        Caller x, y;
        calls(x, "Theseus", "labyrinth1");
        calls(y, "Theseus", "labyrinth2");
        const std::string shut = calls(n, "Theseus", "labyrinth");
        pump({}, 4.0f, nullptr);
        Caller again;
        const std::string after = calls(again, "Theseus", "labyrinth");
        again.guest.leave();
        check(shut.find("too many") != std::string::npos && after.empty(), ("three wrong and the right one is not listened to either, for a while: \"" + shut + "\"; \"" + after + "\"").c_str());
        pump({}, 0.5f, nullptr);
        // Who say nothing at all: some, and no more from one address than it has room for.
        std::vector<std::unique_ptr<Transport> > mute;
        int open = 0, closed = 0;
        for (int i = 0; i < 10; ++i) {
            mute.emplace_back(new Transport);
            mute.back()->opened = [&](uint32_t) { ++open; };
            mute.back()->closed = [&](uint32_t, const std::string&, bool) { ++closed; };
            std::string e;
            mute.back()->call(where, e);
        }
        size_t most = 0;
        pump({}, 3.0f, [&] { for (auto& m : mute) m->poll(); most = (std::max)(most, D->company.party.coming()); return false; });
        const bool some = most > 0 && most <= 4;
        pump({}, 25.0f, [&] { for (auto& m : mute) m->poll(); return D->company.party.coming() == 0; });
        std::snprintf(line, sizeof line, "ten who call and say nothing: %zu wait at most, and none are left after a while", most);
        check(some && D->company.party.coming() == 0, line);
    }

    // --- two in, and no third ---
    std::unique_ptr<Caller> a(new Caller), b(new Caller);
    const std::string no_a = calls(*a, "Theseus", "labyrinth");
    a->enter(start);
    const std::string no_b = calls(*b, "Theseus", "labyrinth");
    b->enter(start);
    pump({a.get(), b.get()}, 20.0f, [&] { return a->got(Tell::Ready) > 0 && b->got(Tell::Ready) > 0; });
    {
        Caller third;
        const std::string full = calls(third, "Ariadne", "labyrinth");
        const std::string one = D->company.party.name(a->id), two = D->company.party.name(b->id);
        std::snprintf(line, sizeof line, "two are in, as %d and %d, \"%s\" and \"%s\", told all there is; a third: \"%s\" %s%s", a->id, b->id, one.c_str(), two.c_str(), full.c_str(), no_a.c_str(), no_b.c_str());
        check(no_a.empty() && no_b.empty() && a->id >= 2 && b->id >= 2 && a->id != b->id && one != two && full.find("full") != std::string::npos && a->got(Tell::Ready) > 0 && b->got(Tell::Ready) > 0 && D->here() == 2, line);
    }
    const std::vector<Caller*> both = {a.get(), b.get()};
    {
        const double was = D->clock.seconds();
        a->speed = 8.0f;
        pump(both, 1.5f, nullptr);
        a->speed = 0.0f;
        const engine::player::Player* p = D->company.of(a->id);
        D->order("hour 13");
        const float loud = p->stealth.level_db();
        pump(both, 1.0f, nullptr);
        const float noon = p->stealth.lux();
        D->order("hour 1");
        pump(both, 1.0f, nullptr);
        const float dark = p->stealth.lux();
        a->lit = true;
        pump(both, 2.5f, nullptr);
        const float torch = p->stealth.lux();
        a->lit = false;
        D->order("hour 13");
        std::snprintf(line, sizeof line, "time goes by with somebody in; one who runs is heard (%.0f dB), and seen: %.0f lx at one, %.2f at night, %.0f with a torch", double(loud), double(noon), double(dark), double(torch));
        check(D->clock.seconds() > was && loud > 60.0f && noon > 500.0f && dark < 5.0f && torch > dark + 20.0f, line);
    }
    // What somebody asks, and has answered.
    auto ask = [&](Caller& j, const Request& q) {
        Answer r;
        r.why = Why::kCount;
        bool done = false;
        j.link.ask(j.id, q, [&](const Answer& x) { r = x; done = true; });
        pump(both, 6.0f, [&] { return done; });
        if (!done) r.ok = false;
        return r;
    };
    auto dig_at = [&](Caller& j, float dx, float dz, const char* tool, float r) {
        Request q = j.asking(Ask::Dig);
        q.point[0] += dx;
        q.point[2] += dz;
        const float y = D->world.ground_below(q.point[0], q.point[2], j.at[1] + 3.0f);
        for (int k = 0; k < 3; k += 2) q.point[k] = std::floor(q.point[k] * 2.0f + 0.5f) * 0.5f;
        q.point[1] = std::floor(y * 2.0f) * 0.5f;
        for (int k = 0; k < 3; ++k) q.hit[k] = q.point[k];
        q.dir[0] = q.dir[2] = 0.0f;
        q.dir[1] = -1.0f;
        q.radius = r;
        q.item = D->items.find(tool);
        return q;
    };
    auto place_at = [&](Caller& j, const char* piece, float dx, float dz) {
        Request q = j.asking(Ask::Place);
        q.point[0] += dx;
        q.point[2] += dz;
        q.point[1] = D->world.ground_below(q.point[0], q.point[2], j.at[1] + 3.0f);
        q.type = D->pieces.find(piece);
        return q;
    };
    int bench = 0;
    {
        const Answer dug = ask(*a, dig_at(*a, 1.5f, 1.0f, "copper_pick", 0.5f)), jack = ask(*a, dig_at(*a, -1.5f, 1.0f, "jackhammer", 3.0f));
        const Answer put = ask(*a, place_at(*a, "workbench", 2.0f, -2.0f)), twice = ask(*b, place_at(*b, "workbench", 2.0f, -2.0f));
        bench = int(put.target);
        std::snprintf(line, sizeof line, "a pick digs and a bench is built (%s, %s); a testing tool does not dig here, and one bench cannot stand in another", why_text(dug.why), why_text(put.why));
        check(dug.ok && !jack.ok && put.ok && !twice.ok && D->world.edits().edited_voxels() > 0 && D->builds.pieces().size() >= 1, line);
    }

    // --- whoever would do it harm ---
    {
        const float was[3] = {a->at[0], a->at[1], a->at[2]};
        a->at[0] += 400.0f;
        pump(both, 1.0f, nullptr);
        const engine::player::Player* p = D->company.of(a->id);
        const float went = std::hypot(p->feet[0] - was[0], p->feet[2] - was[2]);
        for (int k = 0; k < 3; ++k) a->at[k] = was[k];
        pump(both, 3.0f, nullptr);
        std::snprintf(line, sizeof line, "one who says they are 400 m off all at once is not believed: %.1f m", double(went));
        check(went < 40.0f && std::hypot(p->feet[0] - was[0], p->feet[2] - was[2]) < 3.0f, line);
        // As fast as a line will take it, for some seconds: wood nobody had, set down.
        const Clock::time_point t0 = Clock::now();
        const uint64_t done0 = D->host.tally.done;
        uint64_t asked = 0;
        float worst = 0.0f, slowest = 0.0f;
        while (ms_since(t0) < 5000.0) {
            for (int i = 0; i < 60; ++i) {
                Request q = a->asking(Ask::SetDown);
                q.stacks = {{D->items.find("wood"), 1, 0.0f}};
                q.point[0] += 1.5f * std::sin(float(asked));
                q.point[2] += 1.5f * std::cos(float(asked));
                asked += a->link.ask(a->id, q, nullptr) ? 1 : 0;
            }
            // By the clock on the wall, or it could afford more than anybody has.
            const Clock::time_point f0 = Clock::now();
            D->frame(kStep);
            worst = (std::max)(worst, float(ms_since(f0)));
            a->update(float(kStep));
            b->update(float(kStep));
            while (ms_since(f0) < 1000.0 * kStep) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        bool heard = false;
        const Clock::time_point t1 = Clock::now();
        b->link.ask(b->id, b->asking(Ask::Ping), [&](const Answer&) { heard = true; });
        pump(both, 5.0f, [&] { return heard; });
        slowest = float(ms_since(t1));
        size_t lying = 0;
        for (const engine::Drops::Drop& d : D->world.drops().drops()) lying += d.gib ? 0 : 1;
        const double paid = double(D->host.tally.done - done0);
        std::snprintf(line, sizeof line, "%llu things set down in five seconds: %.0f are done, %zu lie there, a step is %.1f ms at worst, and the other is answered in %.0f ms", static_cast<unsigned long long>(asked), paid, lying, double(worst), double(slowest));
        check(asked > 100 && paid > 40.0 && paid < 700.0 && D->host.tally.unpaid > 0 && worst < 250.0f && heard && slowest < 1500.0f && D->here() == 2, line);
        D->world.drops().clear();
        pump(both, 3.0f, [&] { return a->link.waiting() == 0; });
        // Rubbish of every kind down a line that is let in.
        std::unique_ptr<Caller> r(new Caller);
        D->company.party.door.guests = 3;
        const std::string no = calls(*r, "Procrustes", "labyrinth");
        r->enter(start);
        std::vector<Caller*> three = both;
        three.push_back(r.get());
        pump(three, 1.0f, nullptr);
        r->quiet = true;
        uint64_t x = 88172645463325252ull;
        auto next = [&] { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x; };
        std::vector<uint8_t> good;
        {
            Message m;
            m.kind = Kind::Request;
            m.request = r->asking(Ask::SetDown);
            m.request.stacks = {{D->items.find("wood"), 1, 0.0f}};
            m.request.id = 1000;
            m.request.player = r->id;
            if (!encode(m, good)) { check(false, "a message to spoil"); return; }
        }
        bool out = false;
        for (int i = 0; i < 900 && !out; ++i) {
            for (int k = 0; k < 8; ++k) {
                std::vector<uint8_t> bytes = good;
                for (int n = int(next() % 6) + 1; n > 0; --n) bytes[size_t(next() % bytes.size())] = uint8_t(next());
                if (k & 1) bytes.resize(size_t(next() % 1400));
                r->guest.utter(bytes);
            }
            pump(three, 0.0001f, nullptr);
            out = r->guest.is() == Is::Over;
        }
        pump(three, 5.0f, [&] { return r->guest.is() == Is::Over; });
        std::snprintf(line, sizeof line, "one who sends rubbish is shown out, \"%s\", and the two go on %s", r->guest.why().c_str(), no.c_str());
        check(no.empty() && r->guest.is() == Is::Over && D->here() == 2 && a->guest.is() == Is::In, line);
        D->company.party.door.guests = 2;
    }

    // --- the story, the night, and orders ---
    {
        const int base = a->visits;
        Known k;
        k.who = 77;
        for (Request q : introduction(k)) { for (int i = 0; i < 3; ++i) q.from[i] = a->at[i]; a->link.ask(a->id, q, nullptr); }
        pump(both, 4.0f, [&] { return a->visits > base; });
        check(D->story.in(a->id) && a->visits > base, "one who says what they know is in the story, and an eagle is promised them");

        const Answer hut = ask(*a, place_at(*a, "bed", -3.0f, 2.0f));
        D->order("hour 23");
        Request q = a->asking(Ask::Sleep, hut.target);
        q.point[0] -= 2.0f;
        q.point[2] += 1.4f;
        const Answer open = ask(*a, q);
        D->company.can_sleep = [](uint32_t) { return true; };
        const double weather = D->world.weather_time();
        const Answer abed = ask(*a, q);
        const int day = D->clock.day();
        pump(both, 12.0f, [&] { return D->clock.day() > day; });
        pump(both, 1.0f, nullptr);
        std::snprintf(line, sizeof line, "a bed in the open is refused; in a good one, one of the two is enough: it is day %d, %.1f h, the weather %.0f s on, and both are told", D->clock.day(), double(D->clock.hour()), D->world.weather_time() - weather);
        check(hut.ok && !open.ok && abed.ok && D->clock.day() == day + 1 && std::fabs(D->clock.hour() - D->items.sleep_wake_hour) < 0.3f && D->world.weather_time() - weather > 300.0 && a->got(Tell::Night) > 1 && b->got(Tell::Night) > 1, line);
        D->company.can_sleep = nullptr;

        std::string answer;
        bool answered = false;
        std::thread t([&] { answered = tell_server(home, "say the bull is loose", answer); });
        pump(both, 3.0f, [&] { return !b->said.empty() && b->said.back() == "the bull is loose"; });
        t.join();
        const std::string who = D->order("who");
        check(answered && answer.find("said to 2") != std::string::npos && !b->said.empty() && b->said.back() == "the bull is loose" && who.find("Theseus") != std::string::npos && who.find("2 of 2") != std::string::npos,
              ("an order given from outside is done and answered: " + answer.substr(0, answer.find('\n'))).c_str());
    }

    // --- saving, and what is there again ---
    std::string facts0, facts1;
    size_t pieces = 0, voxels = 0;
    double clock = 0.0;
    {
        // As a game that hosted this world has left it.
        write(dir + "/bushes.bin", "what was broken");
        const int saves = a->got(Tell::Save);
        D->order("save");
        pump(both, 3.0f, [&] { return a->got(Tell::Save) > saves && b->got(Tell::Save) > 0; });
        check(a->got(Tell::Save) > saves && b->got(Tell::Save) > 0 && text(dir + "/bushes.bin") == "what was broken" && !engine::saves::path_exists(engine::saves::saving_dir(dir)), "a save is whole, both are told of it to keep their characters, and what the server does not know of is kept as it was");
        // Leaving is saved too, once for whoever goes together.
        const int logs = logged("saved in");
        b->guest.leave();
        pump(both, 10.0f, [&] { return logged("saved in") > logs; });
        check(D->here() == 1 && logged("saved in") == logs + 1, "somebody leaves, and it is saved");
        const Answer grave = ask(*a, [&] { Request q = a->asking(Ask::Grave); q.stacks = {{D->items.find("stone"), 5, 0.0f}}; return q; }());
        D->order("hold");
        D->order("facts " + home + "/facts0");
        facts0 = text(home + "/facts0");
        pieces = D->builds.pieces().size();
        voxels = D->world.edits().edited_voxels();
        clock = D->clock.seconds();
        const int before = a->got(Tell::Save);
        std::thread hears([&] { const Clock::time_point t0 = Clock::now(); while (ms_since(t0) < 4000.0 && a->guest.is() != Is::Over) { a->update(float(kStep)); std::this_thread::sleep_for(std::chrono::milliseconds(8)); } });
        const Clock::time_point t0 = Clock::now();
        D->close();
        const double took = ms_since(t0);
        hears.join();
        D.reset();
        std::snprintf(line, sizeof line, "stopping, it saves, says so, and hangs up, in %.1f s: \"%s\"", took * 0.001, a->guest.why().c_str());
        check(grave.ok && a->got(Tell::Save) > before && a->guest.is() == Is::Over && took < 4000.0 && !a->said.empty() && a->said.back().find("stopping") != std::string::npos, line);
    }
    a.reset(new Caller);
    b.reset(new Caller);
    {
        D.reset(new Dedicated);
        const bool ok = begin(*D);
        if (!ok) { check(false, ("it opens again: " + err).c_str()); return; }
        const std::string in = calls(*a, "Theseus", "labyrinth");
        a->enter(start);
        D->order("hold");
        pump({a.get()}, 15.0f, [&] { return a->got(Tell::Ready) > 0; });
        D->order("facts " + home + "/facts1");
        facts1 = text(home + "/facts1");
        std::vector<std::string> x, y, how;
        auto split = [](const std::string& s, std::vector<std::string>& v) { for (size_t i = 0; i < s.size();) { const size_t e = (std::min)(s.find('\n', i), s.size()); if (e > i) v.push_back(s.substr(i, e - i)); i = e + 1; } };
        split(facts0, x);
        split(facts1, y);
        // Not whoever is in it, nor by what number.
        auto strip = [](std::vector<std::string>& v) { v.erase(std::remove_if(v.begin(), v.end(), [](const std::string& s) { return s.compare(0, 6, "person") == 0; }), v.end()); };
        strip(x);
        strip(y);
        const size_t d = differences(x, y, 6, how);
        std::snprintf(line, sizeof line, "opened again it is as it was: %zu pieces, %zu voxels dug, a grave, %.1f h; %zu differences in %zu things %s", D->builds.pieces().size(), D->world.edits().edited_voxels(), double(D->clock.hour()), d, x.size(), in.c_str());
        check(in.empty() && D->builds.pieces().size() == pieces && pieces >= 2 && D->world.edits().edited_voxels() == voxels && std::fabs(D->clock.seconds() - clock) < 60.0 && d == 0 && x.size() > 4, line);
        for (const std::string& s : how) std::printf("        %s\n", s.c_str());
        // Sent away and shut out.
        const std::string ban = D->order("ban theseus");
        pump({a.get()}, 6.0f, [&] { return a->guest.is() == Is::Over; });
        Caller back;
        const std::string shut = calls(back, "Theseus", "labyrinth");
        const std::string kept = text(home + "/bans.txt");
        const std::string un = D->order("unban 127.0.0.1");
        const std::string open = calls(*b, "Theseus", "labyrinth");
        check(ban.find("is out") != std::string::npos && a->guest.why().find("not let in") != std::string::npos && shut.find("not let in") != std::string::npos && kept.find("127.0.0.1") == 0 && un.find("may come in") != std::string::npos && open.empty(),
              ("banned, he is out and stays out, \"" + shut + "\", till it is taken back").c_str());
        b->guest.leave();
        D->order("hold");

        // --- eight ---
        D->order("go");
        D->company.party.door.guests = 8;
        D->company.party.door.wrong = 100;
        std::vector<std::unique_ptr<Caller> > eight;
        std::vector<Caller*> all;
        std::set<int> ids;
        std::string bad;
        pump({}, 1.0f, nullptr);
        for (int i = 0; i < 8; ++i) {
            eight.emplace_back(new Caller);
            const std::string no = calls(*eight.back(), ("Youth " + std::to_string(i + 1)).c_str(), "labyrinth");
            if (!no.empty()) bad += no + " ";
            eight.back()->enter(start);
            all.push_back(eight.back().get());
            ids.insert(eight.back()->id);
            pump(all, 0.1f, nullptr);
        }
        Caller ninth;
        const std::string full = calls(ninth, "Youth 9", "labyrinth");
        pump(all, 20.0f, [&] { for (Caller* j : all) if (j->got(Tell::Ready) == 0) return false; return true; });
        int ready = 0;
        for (Caller* j : all) ready += j->got(Tell::Ready) > 0 && j->guest.is() == Is::In ? 1 : 0;
        check(bad.empty() && ids.size() == 8 && !ids.count(1) && ready == 8 && D->here() == 8 && full.find("full") != std::string::npos, ("eight are in at once, and a ninth is not: \"" + full + "\" " + bad).c_str());
        for (Caller* j : all) j->guest.leave();
        pump(all, 8.0f, [&] { return D->here() == 0; });
        pump({}, 3.0f, nullptr);
        D->close();
        // Any file cut short says so, or it would be saved over with what little there was.
        std::string says_nothing;
        size_t cuts = 0;
        for (const char* n : {"edits.bin", "trees.bin", "forage.bin", "drops.bin", "structures.bin", "mobs.bin", "mined.bin", "world_state.txt", "owed.txt", "rafts.txt"}) {
            const std::string all = text(dir + "/" + n);
            for (const size_t keep : {all.size() / 2, all.size() - 3}) {
                const std::string cut = home + "/cut";
                write(cut, all.substr(0, keep));
                std::string e;
                bool mis = false, ok = true;
                const std::string f = n;
                const uint32_t fid = D->world.ground().field_id();
                if (f == "edits.bin") ok = D->world.load_edits(cut.c_str(), e, mis);
                else if (f == "trees.bin") ok = D->sim.felling.load(cut.c_str(), fid, e, mis);
                else if (f == "forage.bin") ok = D->world.forage().load(cut.c_str(), fid, e);
                else if (f == "drops.bin") ok = D->world.drops().load(cut.c_str(), fid, e, mis);
                else if (f == "structures.bin") ok = D->builds.load(cut.c_str(), fid, e, mis);
                else if (f == "mobs.bin") ok = D->sim.creatures.load(cut.c_str(), e);
                else if (f == "mined.bin") ok = D->mining.load(cut.c_str(), fid, e, mis);
                else if (f == "world_state.txt") ok = D->state.load(cut.c_str(), fid, e, mis);
                else if (f == "owed.txt") ok = D->story.load(cut.c_str(), fid, 1, e, mis);
                else ok = D->vessels.load(cut, fid, e);
                ++cuts;
                if (ok) says_nothing += std::string(" ") + n + "@" + std::to_string(keep) + "/" + std::to_string(all.size());
            }
        }
        std::snprintf(line, sizeof line, "a file of a world cut short is known for it, %zu ways:%s", cuts, says_nothing.empty() ? " all" : says_nothing.c_str());
        check(says_nothing.empty(), line);
        D.reset();
    }

    // --- what is not its to open ---
    {
        const std::string was = text(dir + "/structures.bin");
        write(dir + "/structures.bin", was.substr(0, was.size() / 2));
        Dedicated d;
        const bool opened = begin(d);
        const std::string why = err;
        const bool left = text(dir + "/structures.bin").size() == was.size() / 2;
        write(dir + "/structures.bin", was);
        std::string meta = text(dir + "/world.txt");
        const size_t g = meta.find("generator");
        const std::string good = meta;
        const size_t at = meta.find("field");
        if (at != std::string::npos) { const size_t digit = at + 6; if (digit != std::string::npos) meta[digit] = meta[digit] == '1' ? '2' : '1'; }
        write(dir + "/world.txt", meta);
        Dedicated e;
        const bool old = begin(e);
        const std::string why2 = err;
        write(dir + "/world.txt", good);
        check(!opened && why.find("structures.bin") != std::string::npos && left && !old && why2.find("generator") != std::string::npos && g != std::string::npos,
              ("a world with half a file in it is not opened nor touched, \"" + why.substr(0, 60) + "...\", nor one another generator made").c_str());
    }
}

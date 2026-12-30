// THE STORY, FOR THOSE AT OTHER MACHINES (engine/server/story.h). Included by server.cpp.
// The game's own progression.lua, sites and dialogue run on a server with no window; two
// friends are at the end of a line each, and what is done to them is done to a character
// that can be saved, lost and come back with, as theirs would be.
void story_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    namespace prog = engine::progress;
    std::string err;
    char line[400];
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->sim.table.spawns.clear();
    s->settle();
    const engine::SeedGround& G = s->world.ground();
    const uint32_t fid = G.field_id();

    // The script and all it reads.
    std::vector<prog::SiteInfo> sites;
    std::vector<std::string> names, kinds;
    for (const worldgen::SiteKind& k : G.table().sites.kinds) names.push_back(k.name);
    for (const engine::mobs::CreatureKind& k : s->sim.table.kinds) kinds.push_back(k.id);
    for (const worldgen::SeedWorld::Site& w : G.world().sites) {
        prog::SiteInfo i;
        i.id = w.id; i.kind = w.kind; i.kind_name = names[size_t(w.kind)];
        i.x = w.x; i.y = w.floor_y; i.z = w.z;
        i.radius = G.table().sites.kinds[size_t(w.kind)].radius_m;
        sites.push_back(i);
    }
    prog::SiteMeanings meanings;
    prog::DialogueTable words;
    prog::WorldState state;
    prog::Progression script;
    if (!meanings.load("game/data/sites.json", names, &s->items, err) || !words.load("game/data/dialogue.json", &s->items, &kinds, err)) { check(false, err.c_str()); return; }
    Story story;
    Story::World sw;
    sw.script = &script; sw.meanings = &meanings; sw.sites = &sites; sw.words = &words; sw.items = &s->items; sw.creatures = &s->sim.creatures; sw.kinds = &s->sim.table;
    story.init(sw);
    bool mis = false;
    story.load("", fid, 0xB00C, err, mis);
    story.tell = [&](int id, const Event& e) { s->link.post(id, e); };
    s->host.set_story(story);
    int furnaces = 0;
    prog::Verbs V;
    V.players_within = [&](const float p[3], float r) {
        std::vector<int> out;
        for (const Person& k : s->people) if (story.in(k.id) && std::hypot(k.feet[0] - p[0], k.feet[2] - p[2]) <= r) out.push_back(k.id);
        return out;
    };
    V.player_pos = [&](int id, float out[3]) { const Person* p = s->person(id); if (p) for (int k = 0; k < 3; ++k) out[k] = p->feet[k]; return p != nullptr; };
    V.give = [&](int id, const std::string& i, int n, std::string&) { return story.give(id, s->items.find(i), n); };
    V.spawn_creature = [&](const std::string& k, const float p[3]) { return s->sim.creatures.spawn_at(s->sim.table.find(k), p, 0.0f, s->clock.seconds()); };
    V.remove_creature = [&](uint32_t id) { return s->sim.creatures.remove(id); };
    V.mark = [&](int id, const float p[3], const std::string& l, const std::string& k, uint32_t site, bool own) { story.mark(id, p, l, k, site, own); };
    V.marked_site = [&](int id, uint32_t site) { return story.marked(id, site); };
    V.field_id = [&] { return fid; };
    V.item_clue = [&](const std::string& i, std::string& k, std::string& p) {
        const int n = s->items.find(i);
        if (n < 0 || s->items[n].clue_kind.empty()) return false;
        k = s->items[n].clue_kind; p = s->items[n].clue_pick;
        return true;
    };
    V.journal = [&](int id, const std::string& t) { story.journal(id, t); };
    V.clock = [&] { return s->clock.seconds(); };
    V.player_state = [&](int id) { return story.notes(id); };
    V.player_wrote = [&](int id, const std::string& k) { story.noted(id, k); };
    V.held = [&](int id, const std::string& i) { return story.held(id, s->items.find(i)); };
    V.carries = [&](int id, const std::string& i) { return story.carries(id, s->items.find(i)); };
    V.take = [&](int id, const std::string& i, int n) { return story.take(id, s->items.find(i), n); };
    V.explored = [&](int id, const float p[3]) { return story.explored(id, p); };
    V.rocks_nearest = [&](const std::string&, const float p[3], int n, float, std::vector<prog::Verbs::RockSpot>& out, std::string&) {
        for (int i = 0; i < n; ++i) { prog::Verbs::RockSpot r; r.x = p[0] + 30.0f * float(i + 1); r.y = p[1]; r.z = p[2]; r.id = uint64_t(i + 1); out.push_back(r); }
        return true;
    };
    V.dialogue_start = [&](int id, const std::string& c, uint32_t m, const float p[3], std::string&) { return words.find(c) && story.talk(id, c, m, p); };
    V.guide_visit = [&](int id, const std::string& v, std::string& why) { why = "already"; return story.visit(id, v); };
    V.prefab = [&](const std::string&, const float p[3], float, prog::Verbs::PrefabBuilt& out, std::string&) {
        for (const char* m : {"hephaestus", "cyclops_warden", "hermit"}) out.marks.push_back(std::make_pair(std::string(m), std::vector<float>{p[0], p[1], p[2]}));
        out.placed = 1;
        return true;
    };
    V.arrive = [&](const std::string&, const float*) { ++furnaces; return true; };
    V.after = [&] { story.flush(); };
    if (!script.init("game/scripts/progression.lua", &meanings, &sites, &state, V, err)) { check(false, err.c_str()); return; }
    script.set_dialogue(&words);

    // A CHARACTER, as it is on somebody's own machine, and as it was last saved there.
    struct Sheet {
        uint64_t self = 0;
        uint32_t upto = 0;
        std::map<int, int> bag;
        std::set<int> held;
        std::map<std::string, Tale> notes;
        std::map<uint32_t, uint8_t> sites;
        std::vector<std::string> marks, journal;
    };
    struct Machine {
        int id = 0;
        Sheet now, saved;
        Tales tales;
        bool deaf = false;                 // what comes is heard, and lost with the machine
        std::string talks;
        uint32_t to = 0;
        int spoken = 0;
        std::vector<std::string> visits;
        size_t lots = 0;
    };
    Machine A, B;
    auto on = [&](int id) -> Machine* { return A.id == id ? &A : B.id == id ? &B : nullptr; };
    s->link.on_event = [&](int id, const Event& e) { Machine* m = on(id); if (m && !m->deaf && e.tell == Tell::Story) m->tales.hear(e); };
    auto ask = [&](Machine& m, Request q) {
        q.player = m.id;
        const Person* p = s->person(m.id);
        for (int k = 0; k < 3; ++k) q.from[k] = p->feet[k];
        for (const auto& i : m.now.bag) if (i.second > 0) q.stacks.push_back({i.first, i.second, 0.0f});
        std::shared_ptr<Answer> got(new Answer);
        s->link.ask(m.id, q, [got](const Answer& a) { *got = a; });
        return got;
    };
    // Every request answered and every event heard.
    auto run = [&](float most = 20.0f) {
        for (float t = 0.0f; t < most; t += float(kStep)) {
            for (int id : {2, 3}) s->link.flush(id);
            s->link.update(float(kStep));
            if (!s->link.waiting() && !s->link.backlog(2) && !s->link.backlog(3)) break;
        }
        for (Machine* m : {&A, &B}) m->tales.update();
    };
    auto item = [&](const char* id) { return s->items.find(id); };
    auto got = [&](Machine& m, const char* id, int n = 1) {
        m.now.bag[item(id)] += n;
        m.now.held.insert(item(id));
        Request q;
        q.ask = Ask::Got;
        q.item = item(id);
        q.count = n;
        ask(m, q);
    };
    std::function<void(Machine&, const std::vector<Tale>&)> done = [&](Machine& m, const std::vector<Tale>& all) {
        ++m.lots;
        for (const Tale& t : all) switch (t.deed) {
        case Deed::Give: got(m, s->items[t.item].id.c_str(), t.count); break;
        case Deed::Take: m.now.bag[t.item] = (std::max)(0, m.now.bag[t.item] - t.count); break;
        case Deed::Note: if (t.is == Tale::Nothing) m.now.notes.erase(t.name); else m.now.notes[t.name] = t; break;
        case Deed::Mark: m.now.marks.push_back(t.text); if (t.site) m.now.sites[t.site] |= Known::kMarked; break;
        case Deed::Journal: m.now.journal.push_back(t.text); break;
        case Deed::Found: m.now.sites[t.site] |= Known::kFound; break;
        case Deed::Talk: m.talks = t.name; m.to = t.creature; ++m.spoken; break;
        case Deed::Visit: m.visits.push_back(t.name); break;
        default: break;
        }
    };
    float at[2][3];
    auto comes = [&](Machine& m, int id, const Sheet& with) {
        m = Machine();
        m.id = id;
        m.now = m.saved = with;
        Machine* self = &m;
        m.tales.act = [&done, self](uint32_t n, const std::vector<Tale>& all) { if (n) self->now.upto = n; done(*self, all); };
        m.tales.start(with.upto);
        Person p;
        p.id = id;
        for (int k = 0; k < 3; ++k) p.feet[k] = at[id - 2][k];
        s->people.push_back(p);
        story.come(id);
        Known k;
        k.who = with.self;
        k.upto = with.upto;
        k.held.assign(with.held.begin(), with.held.end());
        k.sites.assign(with.sites.begin(), with.sites.end());
        for (const auto& n : with.notes) k.notes.push_back(n.second);
        for (Request& q : introduction(k)) { q.from[0] = 0; ask(m, q); }
    };
    auto goes = [&](Machine& m) {
        const int id = m.id;
        story.gone(id);
        s->link.forget(id);
        s->people.erase(std::remove_if(s->people.begin(), s->people.end(), [&](const Person& p) { return p.id == id; }), s->people.end());
        m.id = 0;
    };
    auto saves = [&](Machine& m) {
        m.saved = m.now;
        Request q;
        q.ask = Ask::Know;
        q.known.upto = m.now.upto;
        ask(m, q);
    };
    auto count = [](const std::vector<std::string>& v, const std::string& w) { return int(std::count(v.begin(), v.end(), w)); };
    auto yes = [](const Machine& m, const char* k) { const auto n = m.now.notes.find(k); return n != m.now.notes.end() && n->second.num != 0.0; };
    auto stand = [&](int id, float x, float z) { Person* p = s->person(id); p->feet[0] = x; p->feet[2] = z; p->feet[1] = s->world.ground_below(x, z, 400.0f); };
    auto say = [&](Machine& m, Ask a, uint64_t target = 0, int it = -1) {
        Request q;
        q.ask = a;
        q.target = target;
        q.item = it;
        if (a == Ask::Talk) if (const engine::mobs::Mob* c = s->sim.creatures.find_live(uint32_t(target))) q.serial = c->serial;
        if (a == Ask::Heard) { q.name = m.talks; q.count = 1; }
        return ask(m, q);
    };

    {
        // A lot is done whole; not while a save is still to be made without it; and once.
        Tales t;
        int lots = 0, tales = 0;
        bool saving = false;
        t.act = [&](uint32_t, const std::vector<Tale>& all) { ++lots; tales += int(all.size()); };
        t.hold = [&] { return saving; };
        t.start(4);
        Event e;
        e.tell = Tell::Story;
        e.upto = 5;
        e.tale.deed = Deed::Journal;
        t.hear(e);
        const int half = lots;
        saving = true;
        e.whole = true;
        t.hear(e);
        const int held = lots;
        const uint32_t meanwhile = t.upto();
        saving = false;
        t.update();
        const int done_now = lots;
        t.hear(e);
        e.upto = 4;
        t.hear(e);
        check(half == 0 && held == 0 && meanwhile == 4 && done_now == 1 && tales == 2 && lots == 1 && t.upto() == 5,
              "a lot is done once it is all there, after a save it is no part of, and never again");
    }
    const float home[3] = {s->people[0].feet[0], s->people[0].feet[1], s->people[0].feet[2]};
    for (int k = 0; k < 3; ++k) at[0][k] = at[1][k] = home[k];
    at[1][0] += 2.0f;

    for (const float ping : {0.0f, 0.15f}) {
        const float loss = ping > 0.0f ? 0.25f : 0.0f;
        s->link.rough(ping, loss);
        std::snprintf(line, sizeof line, "--- %.0f ms, %.0f%% lost", double(ping) * 1000.0, double(loss) * 100.0);
        check(true, line);
        state.clear();
        story.load("", fid, 0xB00C, err, mis);
        Sheet a, b;
        a.self = 0xA; b.self = 0xB;
        comes(A, 2, a);
        comes(B, 3, b);
        run();
        check(story.in(2) && story.in(3) && count(A.visits, "first_morning") == 1 && count(B.visits, "first_morning") == 1 && yes(A, "guide.pending.first_morning"), "two come in, and the eagle is asked to each of them");
        // His visit heard, a night slept, and the next.
        Request v;
        v.ask = Ask::Visited;
        v.name = "first_morning";
        ask(A, v);
        run();
        script.slept(2);
        script.slept(3);
        run();
        check(yes(A, "slept") && yes(B, "slept") && count(A.visits, "rested") == 1 && count(B.visits, "rested") == 0, "after a night he is owed to the one who has heard the first of him, and not yet to the other");
        v.name = "rested";
        const auto not_his = ask(B, v), his = ask(A, v);
        run();
        const auto again = ask(A, v);
        run();
        check(his->ok && !not_his->ok && !again->ok && count(A.now.marks, "Satyr shrine") == 1 && B.now.marks.empty(), "heard, the shrine is on that one's map alone; a visit nobody was promised, or one heard twice, is refused");

        // TWO TALKING TO ONE MAN.
        const float hut[3] = {home[0] + 1.0f, home[1], home[2] + 1.5f};
        const uint32_t hermit = s->sim.creatures.spawn_at(s->sim.table.find("hermit"), hut, 0.0f, s->clock.seconds());
        got(A, "horn_pick");
        run();
        check(count(A.visits, "hermit") == 1, "a first pick, and the eagle is asked to tell of the hermit");
        say(A, Ask::Talk, hermit);
        say(B, Ask::Talk, hermit);
        run();
        const bool both = A.talks == "hermit_copper" && B.talks == "hermit_rebuke";
        say(B, Ask::Heard, hermit);
        run();
        say(A, Ask::Heard, hermit);
        const auto twice = say(A, Ask::Heard, hermit);
        run();
        check(both && count(A.now.marks, "Copper") == 3 && yes(A, "told.hermit") && B.now.marks.empty() && !yes(B, "told.hermit"), "two talk to him at once, each hears their own, and the one who has earned it is marked three seams of copper");
        check(!twice->ok && count(A.now.marks, "Copper") == 3, "said to have been heard twice, it is once");
        got(B, "horn_pick");
        run();
        say(B, Ask::Talk, hermit);
        run();
        Request off;
        off.ask = Ask::Heard;
        off.target = hermit;
        off.name = B.talks;
        off.count = 0;
        const auto left = ask(B, off);
        off.count = 1;
        const auto late = ask(B, off);
        run();
        check(left->ok && !late->ok && B.now.marks.empty() && !yes(B, "told.hermit"), "walked away from, it tells nothing");

        // OFFERINGS, and one boss.
        const prog::SiteInfo* shrine = nullptr;
        for (const prog::SiteInfo& i : sites) if (!shrine && i.kind_name == "satyr_shrine") shrine = &i;
        got(A, "satyr_offering", 2);
        run();
        const auto far_off = say(A, Ask::Site, shrine->id, item("satyr_offering"));
        run();
        stand(2, shrine->x + 2.0f, shrine->z);
        stand(3, shrine->x - 2.0f, shrine->z);
        const auto none = say(B, Ask::Site, shrine->id, item("satyr_offering")), wood = say(A, Ask::Site, shrine->id, item("wood"));
        run();
        check(!far_off->ok && !none->ok && !wood->ok && A.now.bag[item("satyr_offering")] == 2 && !state.get("boss_at." + std::to_string(shrine->id)), "from far off, with nothing to lay down, or with wood, the shrine is asked in vain");
        const auto laid = say(A, Ask::Site, shrine->id, item("satyr_offering"));
        run();
        const prog::WorldState::Value* up = state.get("boss_at." + std::to_string(shrine->id));
        const uint32_t boss = up ? uint32_t(up->num) : 0;
        check(laid->ok && A.now.bag[item("satyr_offering")] == 1 && boss && s->sim.creatures.find_live(boss), "laid down, one is gone from the bag and somebody answers");

        // THE GIFTS, to both; and the line goes before the second has heard.
        saves(A);
        saves(B);
        run();
        std::snprintf(line, sizeof line, "saved, the book keeps nothing for either (%zu and %zu)", story.owed(0xA), story.owed(0xB));
        check(story.owed(0xA) == 0 && story.owed(0xB) == 0, line);
        const float grave[3] = {shrine->x + 6.0f, shrine->y, shrine->z};
        s->sim.creatures.remove(boss);
        B.deaf = true;
        script.creature_killed("satyr_lord", grave, boss, 2);
        run();
        const int gift = item("naiads_breath"), horns = item("satyr_horns");
        check(A.now.bag[gift] == 1 && A.now.bag[horns] == 1 && count(A.visits, "after_satyr") == 1, "his death gives its Gift and trophy to one who is near");
        check(B.now.bag[gift] == 0 && story.owed(0xB) > 0, "the other's machine goes before it has any of it, and it is kept for them");
        // The world is saved, and opened again; and they are back, as they were last saved.
        const std::string file = "build/owed_test.txt";
        const bool kept = story.save(file.c_str(), fid, err);
        const Sheet as_saved = B.saved;
        goes(B);
        const size_t had = story.owed(0xB);
        const bool back = story.load(file.c_str(), fid, 1, err, mis);
        std::string other;
        bool another = false;
        const bool refused = !story.load(file.c_str(), fid + 1, 1, other, another) && another;
        check(kept && back && refused && story.owed(0xB) == had && story.book() == 0xB00C, "the book is saved with the world, and is no other world's");
        comes(B, 3, as_saved);
        run();
        stand(3, shrine->x - 2.0f, shrine->z);
        check(B.now.bag[gift] == 1 && B.now.bag[horns] == 1 && B.now.held.count(gift) == 1, "come back, they have both, once");
        // Crashed with it unsaved: they have it again, for the first was lost with them.
        goes(B);
        comes(B, 3, as_saved);
        run();
        check(B.now.bag[gift] == 1 && B.now.bag[horns] == 1, "crashed before it was saved, they are given it anew");
        // Saved, and the word of it lost.
        const Sheet with_it = B.now;
        goes(B);
        comes(B, 3, with_it);
        run();
        check(B.now.bag[gift] == 1 && B.now.bag[horns] == 1, "saved with it, they are not given it twice");
        // The same character twice over: only one of them is written down.
        goes(A);
        comes(A, 2, with_it);
        run();
        const size_t kept_for_b = story.owed(0xB);
        got(A, "shrine_map_scrap");
        run();
        check(count(A.now.marks, "Satyr shrine") == count(with_it.marks, "Satyr shrine") + 1, "a copy of the same character can be told things too");
        check(story.owed(0xB) == kept_for_b, "... which are not kept for the other");
        goes(A);
        comes(A, 2, a);
        run();

        // A clue, and what is on their map already.
        const int before = count(B.now.marks, "Satyr shrine");
        got(B, "shrine_map_scrap", 2);
        run();
        check(count(B.now.marks, "Satyr shrine") == before + 2, "two scraps of a map show two places");

        // THE SMITH, met by one who came late.
        state.set("smith.free", [] { prog::WorldState::Value t; t.type = prog::WorldState::Value::Bool; t.b = true; return t; }());
        const uint32_t smith = s->sim.creatures.spawn_at(s->sim.table.find("hephaestus"), s->person(3)->feet, 0.0f, s->clock.seconds());
        say(B, Ask::Talk, smith);
        run();
        const std::string teaches = B.talks;
        say(B, Ask::Heard, smith);
        run();
        check(teaches == "smith_teach" && B.now.bag[item("hephaestus_tongs")] == 1 && B.now.notes.count("name.hephaestus") == 1, "one who was not there when the smith was let out is taught by him all the same");
        const uint32_t sheep = s->sim.creatures.spawn_at(s->sim.table.find("amalthea"), s->person(3)->feet, 0.0f, s->clock.seconds());
        const auto to_sheep = say(B, Ask::Talk, sheep);
        const Person* b_is = s->person(3);
        stand(3, b_is->feet[0] + 40.0f, b_is->feet[2]);
        const auto from_afar = say(B, Ask::Talk, smith);
        run();
        std::snprintf(line, sizeof line, "a sheep does not talk (%s), and nobody does from 40 m off (%s)", why_text(to_sheep->why), why_text(from_afar->why));
        check(sheep && !to_sheep->ok && !from_afar->ok, line);
        // What nobody's machine would say.
        size_t took = 0;
        Request bad;
        bad.ask = Ask::Got; bad.item = 60000; bad.count = 1; took += ask(B, bad)->ok ? 1 : 0;
        bad = Request(); bad.ask = Ask::Site; bad.target = 123456789; took += ask(B, bad)->ok ? 1 : 0;
        bad = Request(); bad.ask = Ask::Heard; bad.name = "smith_freed"; bad.target = smith; bad.count = 1; took += ask(B, bad)->ok ? 1 : 0;
        bad = Request(); bad.ask = Ask::Know; bad.known.sites = {{123456789u, uint8_t(7)}}; took += ask(B, bad)->ok ? 1 : 0;
        const auto r1 = ask(B, bad);
        run();
        check(took == 0 && !r1->ok && script.errors() == 0, ("things, sites and conversations there are not are refused, and the script has no error " + script.last_error()).c_str());
        goes(A);
        goes(B);
        for (uint32_t c : {hermit, smith, sheep}) s->sim.creatures.remove(c);
    }
    s->link.rough(0.0f, 0.0f);
}

// SOMEBODY ELSE AT ANOTHER MACHINE (docs/adr-036-multiplayer.md phase 4): the window's half of
// hosting and of joining. Who is let in and what is said is party.h's; what a guest does
// with the world he is told of is mirror.h's. Included by main.cpp.
//
//   --host [address:][port]    friends may join this world, whichever is entered
//   --join address[:port]      be a guest in somebody's, with --char-name's character
//
// The main menu does both without a flag: "Let friends join" beside Play, and Join, which
// calls the host from where it stands (`join_call`), so that a refusal is read there, and
// starts the engine again with --join only once it is welcome.
//
// EVERYBODY SAVES AS THE HOST DOES, AND ONLY THEN (decision 8), so that after a crash the
// world and everybody in it are of one moment: a guest's character is written when the
// host says he has saved (`guest_saves`), and as the guest leaves, after which the host
// saves too. One whose line goes keeps what he has beside it (`set_aside`), which is his
// again if he comes back to the same world still running, and forgotten otherwise.
//
// A GUEST'S OWN WORLD IS THE COPY. g_world, g_structures, g_felling, g_mining and
// g_creatures are what the mirror writes, so what is walked on, aimed at and drawn is all
// one, and nothing here steps any of it (g_guest is asked wherever something would). What
// he does to it is asked of the host as it always was (`ask`), and his body is his own.

std::string g_host_at;                       // --host
bool g_host_want = false;                    // ... or "Let friends join" among the tunables
std::string g_join_at, g_join_as;            // --join; --join-as: a test's, to be somebody he is not
bool g_guest_named = false;                  // a character of his own, which is saved
sv::Party g_party;
sv::Guest g_host_line;                       // a guest's
std::vector<std::unique_ptr<engine::player::Player> > g_joined;
sv::GroundWorld g_far_ground;                // under friends too far off for the mesher's to be there
bool g_far_ground_up = false;
uint64_t g_host_run = 0;                     // Welcome::run, 0 not made up yet
std::string g_host_why;                      // friends cannot join, and why
int g_guest_saves = 0;                       // this session's, by the host's word

bool hosting_wanted() { return g_host_want; }
void want_hosting(bool on) { g_host_want = on && !g_guest; g_host_why.clear(); }
bool in_company() { return g_guest || g_party.here() > 0 || !g_joined.empty(); }
bool world_stopped() { return g_paused && !in_company(); }

sv::Terms our_terms() {
    const char* l0 = std::getenv("BIOMES_L0");
    sv::Terms t = sv::terms_here(uint32_t(worldgen::kGeneratorVersion), l0 ? l0 : "");
    if (g_join_as == "protocol") ++t.protocol;
    else if (g_join_as == "generator") ++t.generator;
    else for (auto& f : t.tables) if (!g_join_as.empty() && f.first.find(g_join_as) != std::string::npos) ++f.second;
    return t;
}
void company_note(const std::string& s) {
    if (FILE* f = std::fopen(g_guest ? "build/join.txt" : "build/host.txt", "a")) { std::fprintf(f, "%s\n", s.c_str()); std::fclose(f); }
}

// --- hosting -----------------------------------------------------------------------------

uint64_t host_run() {
    if (!g_host_run) g_host_run = any_number();
    return g_host_run;
}
// The world has gone back to a save: what somebody set aside is not of it any more.
void company_rewound() {
    g_host_run = 0;
    g_party.set_run(host_run(), g_story.book());
}
// The world has just been saved, as it is now.
void company_saved() {
    if (g_guest) return;
    for (const auto& p : g_joined) {
        sv::Event e;
        e.tell = sv::Tell::Save;
        e.upto = g_server.done(p->id);
        g_link.tell(p->id, e);
    }
}
// What they have been told has to reach them before the line goes: a second and a half at most.
void company_drain() {
    for (int i = 0; i < 150; ++i) {
        size_t left = 0;
        for (const auto& p : g_joined) left += g_link.backlog(p->id);
        if (!left) return;
        g_party.update(0.01f);
        g_link.update(0.01f);
        Sleep(10);
    }
}

// What the host lets them ask that only this half of it can answer.
void host_rules() {
    for (int k = 0; k < 3; ++k) g_server.start[k] = k == 0 ? g_spawn.x : k == 1 ? g_spawn.ground : g_spawn.z;
    g_server.woke = [](int id, const float at[3]) { if (id != g_me.id) g_feed.let_jump(id, at); };
    g_server.can_sleep = [](uint32_t bed) { return sleep_refusal(bed).empty(); };
    g_server.pinged = [](int id, const float at[3]) {
        // One of each at a time, however fast they come.
        static std::map<int, double> last;
        if (last.count(id) && wall_s() - last[id] < 0.2) return;
        last[id] = wall_s();
        for (const auto& p : g_joined) {
            if (p->id == id) continue;
            sv::Event e;
            e.tell = sv::Tell::Ping;
            e.player = id;
            for (int k = 0; k < 3; ++k) e.at[k] = at[k];
            g_link.post(p->id, e);
        }
        if (id != g_me.id) ping_seen(id, at);
    };
}
void host_open() {
    std::remove("build/host.txt");
    host_rules();
    g_party.came = [](int id, const std::string& name, const float at[3]) {
        g_joined.emplace_back(new engine::player::Player);
        engine::player::Player& p = *g_joined.back();
        p.id = id;
        p.name = name;
        p.elsewhere = true;
        for (int k = 0; k < 3; ++k) p.feet[k] = at[k];
        join_world(p);
        g_story.come(id);
        g_feed.join(id);
        g_feed.let_jump(id, at);
        hud_say(name + " is coming into your world");
        company_note("came: " + name + " as " + std::to_string(id));
    };
    g_party.went = [](int id, const std::string& name, bool lost) {
        for (size_t i = 0; i < g_joined.size(); ++i) {
            if (g_joined[i]->id != id) continue;
            leave_world(*g_joined[i]);
            g_story.gone(id);
            g_joined.erase(g_joined.begin() + std::ptrdiff_t(i));
            break;
        }
        hud_say(lost ? "The line to " + name + " was lost" : name + " has left your world");
        // They have kept what they left with: so has the world, then.
        if (!lost && g_session.active && g_session.autosave_s > 0.0) g_session.since_save = g_session.autosave_s;
        company_note(std::string(lost ? "lost: " : "left: ") + name);
    };
    g_party.turned_away = [](const std::string& whose, const std::string& why) {
        company_note("turned away: " + whose + ": " + why);
        hud_say("Somebody could not join: " + why);
    };
    sv::Welcome w;
    w.seed = engine::SeedGround::world_seed;
    w.field = g_world.ground().field_id();
    w.world = sv::sendable(world_name());
    w.host = sv::sendable(g_char_name);
    w.run = host_run();
    w.book = g_story.book();
    std::string err;
    if (!g_party.open(g_host_at, g_link, our_terms(), w, err)) {
        g_host_want = false;
        g_host_why = err;
        hud_say("Friends cannot join: " + err);
        company_note("NOT listening: " + err);
        return;
    }
    hud_say("Friends can join your world, at port " + std::to_string(g_party.port()));
    company_note("listening on port " + std::to_string(g_party.port()));
}
// What there is to tell those at another machine (`tell`): a line to read.
void said_frame() {
    for (const auto& p : g_joined) {
        if (!asks_for_himself(*p)) continue;
        for (const std::string& s : p->said) {
            sv::Event e;
            e.tell = sv::Tell::Said;
            e.text = sv::sendable(s, sv::kMaxSaid);
            g_link.post(p->id, e);
        }
        p->said.clear();
    }
}
// Those come from another machine: what they ask is theirs to ask, not the host's for them.
bool asks_for_himself(const engine::player::Player& p) { return &p != &g_me && g_link.wired(p.id); }

// THE NIGHT (server/night.h): who is in bed, told to everybody, and gone with half of them.
void night_frame(float dt) {
    sv::Night& N = g_server.night;
    static int was[3] = {0, 0, 0};
    static std::set<int> lay;
    int people = g_walk && !g_surv.dead() ? 1 : 0;
    for (const auto& p : g_joined) people += p->on_foot ? 1 : 0;
    std::vector<int> slept;
    for (const auto& p : g_joined) if (N.lies(p->id) && g_story.in(p->id)) slept.push_back(p->id);
    const bool goes = N.update(dt, people, morning_already());
    if (goes) night_goes();
    // What a first night earns is the script's (docs/adr-022); the host's own is told of in `rested`.
    if (goes && g_progress_ok) for (int id : slept) g_progress.slept(id);
    // Whoever has just lain down, by name, to those who are up.
    for (engine::player::Player* p : g_players) {
        if (!N.lies(p->id)) { lay.erase(p->id); continue; }
        if (!lay.insert(p->id).second) continue;
        const std::string who = p == &g_me ? g_char_name : p->name;
        for (engine::player::Player* o : g_players) if (o != p && !N.lies(o->id)) tell(*o, who + " is in bed");
    }
    const int now[3] = {N.abed(), sv::Night::wanted(people), N.passing() ? 1 : 0};
    if (now[0] == was[0] && now[1] == was[1] && now[2] == was[2]) return;
    for (int k = 0; k < 3; ++k) was[k] = now[k];
    for (const auto& p : g_joined) {
        sv::Event e;
        e.tell = sv::Tell::Night;
        e.abed = now[0];
        e.wanted = now[1];
        e.passing = now[2] != 0;
        g_link.post(p->id, e);
    }
    night_told(now[0], now[1], now[2] != 0);
}

void far_ground_frame() {
    sv::GroundWorld::Points at;
    for (const auto& p : g_joined)
        if (p->on_foot && std::hypot(p->feet[0] - g_feet[0], p->feet[2] - g_feet[2]) > 64.0f) at.push_back({{p->feet[0], p->feet[1], p->feet[2]}});
    if (at.empty() && !g_far_ground_up) return;
    if (!g_far_ground_up) {
        g_far_ground_up = true;
        g_far_ground.set_layer(1 << 20);
        g_far_ground.init(&g_world, &g_physics, &g_sim.props, g_renderer.rocks().meshes(), 2);
    }
    float lo[3], hi[3];
    if (g_world.take_dug_box(lo, hi)) g_far_ground.invalidate(lo, hi);
    g_far_ground.update(at);
}
bool far_ground_at(float x, float z) { return g_far_ground_up && g_far_ground.has(x, z); }

// Lightning the story calls down: one bolt, seen by all.
void bolt_falls(float x, float z) {
    g_renderer.summon_strike(x, z, 3.0f);
    for (const auto& p : g_joined) {
        sv::Event e;
        e.tell = sv::Tell::Strike;
        e.at[0] = x;
        e.at[2] = z;
        g_link.post(p->id, e);
    }
}

// --- a guest -----------------------------------------------------------------------------

// HIS PART IN THE STORY (story.h). The script is the host's. It is told what his character
// knows once he stands in the world, and what comes into his bag from then on; what it does
// to him comes back as lots, done here to his character by the verbs that do it to anybody.
struct GuestStory {
    sv::Tales tales;
    std::deque<sv::Request> out;             // to be asked, in this order and before anything else of the story
    std::map<int, int> got;
    std::map<uint32_t, uint8_t> sites;       // as the host has been told
    engine::progress::Verbs verbs;
    engine::player::Survival::Holding laid;  // on its way to a shrine: still in the bag, and spoken for
    bool laying = false, said = false;
    float looks = 0.0f;
} g_my;

std::map<uint32_t, uint8_t> sites_known() {
    const uint32_t fid = g_world.ground().field_id();
    std::map<uint32_t, uint8_t> out;
    std::set<uint32_t> marked;
    for (const engine::player::Survival::MapMark& m : g_surv.marks(fid)) if (m.site) marked.insert(m.site);
    for (const engine::progress::SiteInfo& s : g_site_info) {
        uint8_t f = 0;
        if (g_surv.discovered(fid, s.id)) f = uint8_t(f | sv::Known::kFound);
        if (marked.count(s.id)) f = uint8_t(f | sv::Known::kMarked);
        if (g_explored.size() > 0 && g_explored.at(s.x, s.z) > 0.05f) f = uint8_t(f | sv::Known::kSeen);
        if (f) out[s.id] = f;
    }
    return out;
}
std::vector<sv::Stack> bag_stacks() {
    std::map<int, int> all;
    for (int i = 0; i < engine::player::Inventory::kSlots; ++i) {
        const auto& s = g_surv.inventory().at(i);
        if (!s.empty()) all[s.item] += s.count;
    }
    std::vector<sv::Stack> out;
    for (const auto& a : all) out.push_back({a.first, a.second, 0.0f});
    return out;
}
void story_introduce() {
    const uint32_t fid = g_world.ground().field_id();
    sv::Known k;
    k.who = g_guest_named ? g_surv.self() : 0;
    k.upto = g_my.tales.upto();
    for (const std::string& id : g_surv.held_items()) if (g_items.find(id) >= 0) k.held.push_back(g_items.find(id));
    g_my.sites = sites_known();
    k.sites.assign(g_my.sites.begin(), g_my.sites.end());
    if (const engine::progress::WorldState* w = g_surv.player_state_of(fid))
        for (const auto& kv : w->all()) {
            sv::Tale t;
            t.deed = sv::Deed::Note;
            t.name = kv.first;
            const bool num = kv.second.type == engine::progress::WorldState::Value::Number, yes = kv.second.type == engine::progress::WorldState::Value::Bool;
            t.is = num ? sv::Tale::Number : yes ? sv::Tale::Yes : sv::Tale::Text;
            t.num = yes ? (kv.second.b ? 1.0 : 0.0) : kv.second.num;
            t.text = sv::sendable(kv.second.str, sv::kMaxSaid);
            k.notes.push_back(t);
        }
    for (sv::Request& r : sv::introduction(k)) g_my.out.push_back(std::move(r));
}
// What waits goes up, a few at a time.
void story_up() {
    for (const auto& g : g_my.got) {
        sv::Request q;
        q.ask = sv::Ask::Got;
        q.item = g.first;
        q.count = (std::min)(g.second, 65535);
        g_my.out.push_back(q);
    }
    g_my.got.clear();
    while (!g_my.out.empty() && g_link.waiting() < sv::kAhead / 2) {
        sv::Request q = std::move(g_my.out.front());
        g_my.out.pop_front();
        chop_origin(q.from);
        ask(q, nullptr);
    }
}
void story_got(int item, int count) { if (g_items.valid(item) && count > 0) g_my.got[item] += count; }
void story_visited(const std::string& visit) {
    sv::Request q;
    q.ask = sv::Ask::Visited;
    q.name = visit;
    g_my.out.push_back(q);
}
void story_heard(const Talk& t, bool out) {
    sv::Request q;
    q.ask = sv::Ask::Heard;
    q.name = t.id;
    q.target = t.creature;
    q.count = out ? 1 : 0;
    q.stacks = bag_stacks();
    g_my.out.push_back(q);
}
void story_talk(uint32_t creature, uint64_t serial) {
    if (g_link.waiting(g_me.id, sv::Ask::Talk, creature)) return;
    story_up();
    sv::Request q = asking(sv::Ask::Talk, creature);
    q.serial = serial;
    q.stacks = bag_stacks();
    ask(q, [](const sv::Answer& a) { if (a.why == sv::Why::NotReady) hud_say("They have nothing to say"); });
}
void story_unlay() {
    if (g_my.laying) g_surv.settle(g_my.laid, false);
    g_my.laid.clear();
    g_my.laying = false;
}
void story_site(uint32_t site, int item, const std::string& laid) {
    if (g_my.laying || g_link.waiting(g_me.id, sv::Ask::Site, site)) return;
    story_up();
    sv::Request q = asking(sv::Ask::Site, site);
    q.item = item;
    q.stacks = bag_stacks();
    if (item >= 0) {
        if (!g_surv.hold(item, 1, g_my.laid)) return;
        g_my.laying = true;
    }
    // Taken, it is the story that takes it out of the bag (Deed::Take).
    ask(q, [item, laid](const sv::Answer& a) {
        if (a.ok) { if (item >= 0) hud_say(laid); return; }
        if (item >= 0) story_unlay();
        hud_say("Nothing here answers");
    });
}
void story_done(uint32_t number, const std::vector<sv::Tale>& all) {
    const engine::progress::Verbs& V = g_my.verbs;
    const uint32_t fid = g_world.ground().field_id();
    std::string why;
    for (const sv::Tale& t : all) {
        const bool item = g_items.valid(t.item);
        switch (t.deed) {
        case sv::Deed::Give: if (item) V.give(g_me.id, g_items[t.item].id, t.count, why); break;
        case sv::Deed::Take: story_unlay(); if (item) V.take(g_me.id, g_items[t.item].id, t.count); break;
        case sv::Deed::Note: {
            engine::progress::WorldState& w = g_surv.player_state(fid);
            engine::progress::WorldState::Value v;
            if (t.is == sv::Tale::Nothing) { w.erase(t.name); break; }
            v.type = t.is == sv::Tale::Number ? engine::progress::WorldState::Value::Number : t.is == sv::Tale::Yes ? engine::progress::WorldState::Value::Bool : engine::progress::WorldState::Value::String;
            v.num = t.num;
            v.b = t.num != 0.0;
            v.str = t.text;
            w.set(t.name, v);
            break;
        }
        case sv::Deed::Mark:
            V.mark(g_me.id, t.at, t.text, t.name, t.site, t.own);
            if (t.site) g_my.sites[t.site] = uint8_t(g_my.sites[t.site] | sv::Known::kMarked);
            break;
        case sv::Deed::Journal: V.journal(g_me.id, t.text); break;
        case sv::Deed::Found:
            g_surv.discover(fid, t.site);
            g_my.sites[t.site] = uint8_t(g_my.sites[t.site] | sv::Known::kFound);
            break;
        case sv::Deed::Talk: V.dialogue_start(g_me.id, t.name, t.creature, t.at, why); break;
        case sv::Deed::Visit: V.guide_visit(g_me.id, t.name, why); break;
        case sv::Deed::kCount: break;
        }
    }
    if (number) g_surv.set_told(g_host_line.welcome().book, number);
}
void story_told(const sv::Event& e) { g_my.tales.hear(e); }
void story_begin() {
    g_guide.clear();
    g_my.verbs = progression_verbs();
    g_my.tales.act = story_done;
    // The save is to be of the moment the host's was.
    g_my.tales.hold = [] { return g_link.saving(g_me.id); };
    g_my.tales.start(g_surv.told(g_host_line.welcome().book));
}
void story_frame(float dt) {
    if (!g_my.said) {
        if (!g_walk || loading_world() || !g_surv_ok) return;
        g_my.said = true;
        story_introduce();
    }
    g_my.tales.update();
    // What he has done to his own map, now and then.
    if ((g_my.looks -= dt) <= 0.0f) {
        g_my.looks = 2.0f;
        const std::map<uint32_t, uint8_t> now = sites_known();
        sv::Known k;
        for (const engine::progress::SiteInfo& s : g_site_info) {
            const auto a = now.find(s.id);
            const auto b = g_my.sites.find(s.id);
            const uint8_t is = a == now.end() ? 0 : a->second, was = b == g_my.sites.end() ? 0 : b->second;
            if (is != was && k.sites.size() < sv::kKnownSites) { k.sites.push_back({s.id, is}); g_my.sites[s.id] = is; }
        }
        if (!k.sites.empty()) { sv::Request q; q.ask = sv::Ask::Know; q.known = k; g_my.out.push_back(q); }
    }
    story_up();
}
// His character is on the disk, with every lot so far: the host need not keep those.
void story_kept() {
    if (!g_my.said || !g_my.tales.upto()) return;
    sv::Request q;
    q.ask = sv::Ask::Know;
    q.known.upto = g_my.tales.upto();
    g_my.out.push_back(q);
}

// Calls, and waits to be let in: before the world is built, since whose it is says its seed.
// False: he was not, and `why`.
bool guest_call(std::string& why) {
    g_guest = true;
    std::remove("build/join.txt");
    if (g_host_line.call(g_join_at, our_terms(), g_guest_named ? g_char_name : std::string("A friend"), why)) {
        const double t0 = engine::startup_now_ms();
        while (g_host_line.is() == sv::Guest::Is::Calling && engine::startup_now_ms() - t0 < 20000.0) {
            g_host_line.update(0.01f);
            Sleep(10);
        }
        if (g_host_line.is() == sv::Guest::Is::Welcome) {
            const sv::Welcome& w = g_host_line.welcome();
            engine::SeedGround::world_seed = w.seed;
            if (engine::SeedGround::field_id_for(w.seed) == w.field) {
                g_me.id = w.player;
                g_world_name = engine::saves::clean_name(w.world);
                company_note("let in as " + std::to_string(w.player) + " to " + w.world + ", " + w.host + "'s");
                return true;
            }
            why = "the same seed makes another world here";
        } else why = g_host_line.is() == sv::Guest::Is::Over ? g_host_line.why() : "nobody answered";
        g_host_line.leave();
    }
    company_note("NOT let in: " + why);
    return false;
}

// His character as it goes with the world the host has saved: what he has asked for since and
// not been answered is not in that world, so what it took out of the bag is in it again.
engine::player::Survival as_answered() {
    engine::player::Survival s = g_surv;
    s.set_on_given(nullptr);
    g_link.waiting(g_me.id, [&](const sv::Request& q) {
        if (q.ask == sv::Ask::SetDown || q.ask == sv::Ask::Grave) for (const sv::Stack& k : q.stacks) s.give(k.item, k.count, k.wear);
        else if (q.ask == sv::Ask::Throw) s.give(q.item, 1, q.wear);
    });
    return s;
}
// The host has saved (link.h has seen to it that this is the moment).
void guest_saves() {
    if (!g_guest_named || !g_surv_ok || g_surv.dead()) return;
    std::string err;
    note_place();
    if (keep_character(as_answered(), engine::saves::character_path(g_char_name), err)) { ++g_guest_saves; story_kept(); hud_say("Saved"); }
    else hud_say("Could not save " + g_char_name + ": " + err);
}

// WHAT HE HAS WHEN THE LINE GOES, beside the character and not over it: the host may have
// crashed, and then the world goes back to its last save. `run` says which world it was.
std::string aside_path(const std::string& character) { return character + ".aside"; }
bool set_aside(const engine::player::Survival& s, const std::string& character, uint64_t run, std::string& err) {
    if (!s.save(aside_path(character).c_str(), err)) return false;
    FILE* f = std::fopen(aside_path(character).c_str(), "a");
    if (!f) return false;
    std::fprintf(f, "aside %016llx\n", static_cast<unsigned long long>(run));
    return std::fclose(f) == 0;
}
// It is his again if that world has gone on without a break.
bool take_aside(engine::player::Survival& s, const std::string& character, uint64_t run) {
    unsigned long long of = 0;
    if (FILE* f = std::fopen(aside_path(character).c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) (void)std::sscanf(line, "aside %llx", &of);
        std::fclose(f);
    }
    if (!run || of != run) return false;
    engine::player::Survival t = s;
    std::string err;
    if (!t.load(aside_path(character).c_str(), err)) return false;
    s = t;
    return true;
}

// The world is built: from here it is the host's to say what is in it.
void guest_begin() {
    std::string err;
    const std::string cp = engine::saves::character_path(g_char_name);
    // It has to have a number of its own, on the disk, before it can be owed anything (story.h).
    auto numbered = [&] {
        if (g_surv.self()) return false;
        g_surv.set_self(any_number());
        return true;
    };
    if (!g_guest_named || !engine::saves::file_exists(cp) || !load_character(cp, err)) {
        if (!err.empty()) { hud_say("Cannot load " + g_char_name + ": " + err); g_guest_named = false; }
        g_surv.new_character();
        numbered();
        explored_reset();
        // On the menu's list from now on, whatever comes.
        if (g_guest_named && !keep_character(g_surv, cp, err)) hud_say("Could not save " + g_char_name + ": " + err);
    } else {
        if (numbered())                          // the rest of the file as it is, and what was set aside too
            if (FILE* f = std::fopen(cp.c_str(), "a")) { std::fprintf(f, "self %016llx\n", static_cast<unsigned long long>(g_surv.self())); std::fclose(f); }
        const uint64_t self = g_surv.self();
        if (take_aside(g_surv, cp, g_host_line.welcome().run)) company_note("back in the same world, with what was in hand when the line went");
        g_surv.set_self(self);
    }
    story_begin();
    engine::player::Survival::Place pl;
    if (g_surv.place(g_world.ground().field_id(), pl)) {
        for (int k = 0; k < 3; ++k) g_snap_feet[k] = pl.pos[k];
        g_camera.yaw = pl.yaw;
    } else {
        g_snap_feet[0] = g_spawn.x;
        g_snap_feet[1] = g_spawn.ground + 0.5f;
        g_snap_feet[2] = g_spawn.z;
    }
    g_camera.x = g_snap_feet[0];
    g_camera.y = g_snap_feet[1] + 1.7f;
    g_camera.z = g_snap_feet[2];
    g_camera.pitch = -0.15f;
    g_snap_cam_dist = -1.0f;
    g_snap_walk_frames = 90;
    g_progress_ok = false;                   // the story is the host's
    g_world.drops().set_told(true);
    g_felling.set_told(true);
    g_link.idle = [] { g_host_line.update(0.01f); };
    want_copy(true);
    mirror_open();
    copy_show(true);
    g_own_logs.init(g_felling, g_physics, g_me.id);
    g_own_logs.told = [](uint64_t k, sv::Tracks::Seen& at) { return g_mirror->mirror.tracks.drawn(sv::Place::Of::Log, k, at); };
    g_own_logs.moment = host_moment;
    g_own_logs.ask = [](sv::Request q, const std::function<void(const sv::Answer&)>& then) {
        const sv::Request me = asking(q.ask, q.target);
        for (int k = 0; k < 3; ++k) q.from[k] = me.from[k];
        ask(q, then);
    };
    g_mirror->picture.ours = [](uint64_t k, float pos[3], float rot[4]) { return g_own_logs.ours(k) && g_own_logs.drawn(k, pos, rot); };
    g_mirror->mirror.tracks.ours = [](const sv::Tracks::Key& k) { return k.first == int(sv::Place::Of::Log) && g_own_logs.ours(k.second); };
    g_host_line.begin(g_link, g_snap_feet);
}

// He goes: his character is kept, if it has a name, and the host hears of it.
void guest_leave() {
    static bool gone = false;
    if (!g_guest || gone) return;
    gone = true;
    std::string err;
    raft_let_go();                           // with a word of where she is, if there is still anybody to hear it
    if (g_guest_named && g_surv_ok && g_host_line.is() == sv::Guest::Is::In) {
        note_place();
        if (!save_character_atomic(engine::saves::character_path(g_char_name), err)) company_note("the character was NOT saved: " + err);
    }
    g_host_line.leave();
    Sleep(150);                              // the word that he has gone is on its way
}

// Lost, or sent away: back to the menu, which says why.
void guest_over() {
    static bool told = false;
    if (told) return;
    told = true;
    company_note("over: " + g_host_line.why());
    if (g_link.saving(g_me.id)) guest_saves();       // he saved, and no more is to be heard of it
    if (g_guest_named && g_surv_ok && !g_surv.dead()) {
        std::string err;
        note_place();
        if (!set_aside(as_answered(), engine::saves::character_path(g_char_name), g_host_line.welcome().run, err)) company_note("nothing could be set aside: " + err);
    }
    std::string why = g_host_line.lost() ? std::string("The connection to the host was lost") : g_host_line.why();
    if (!why.empty()) why[0] = char(std::toupper(uint8_t(why[0])));
    g_session.relaunch = session_flags("", "", engine::SeedGround::world_seed, false) + " --menu-says " + as_flag(why);
    PostQuitMessage(0);
}

// WHAT CAME DOWN ON HIM (decision 4), as he saw it: the creature drawn on his screen, or
// the tree, against where he stands and what he is at just now. What it does to him is done
// here, by what a player on his own is hurt by; the host, whose creature it is, hears what
// the blow met. One it does not hear of within a second has missed.
uint64_t g_judged[int(Met::kCount)] = {0, 0, 0, 0};     // this session, for the tests
uint64_t g_judged_dodged = 0;                            // ... that went through a dodge
uint64_t g_judged_late = 0;                              // ... which the host had given up on
void guest_struck() {
    const sv::Picture& pic = g_mirror->picture;
    for (size_t i = 0; i < pic.mobs().size(); ++i) {
        const sv::Picture::Body& b = pic.bodies()[i];
        if (!b.landed) continue;
        const engine::mobs::Mob& m = pic.mobs()[i];
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m.kind)];
        if (K.attack.leap_m > 0.0f) slam_shows(m.pos, m.yaw);
        if (b.at != g_me.id || !g_surv_run) continue;
        Met met = Met::Missed;
        float d = 0.0f, parry = 0.0f;
        const bool there = g_walk && !g_surv.dead() &&
                           engine::mobs::Combat::finds(K, m.pos, m.yaw, b.from, b.yaw0, g_feet, engine::mobs::Combat::Target().chest, d);
        // From the water nothing reaches over the side: it is the hull's, which the host does to it.
        const engine::build::Raft* hull = raft_aboard();
        const float hand[3] = {m.pos[0], m.pos[1] + engine::mobs::strike_height(K.size), m.pos[2]};
        const bool below = hull && hand[1] < hull->pos[1] + 0.6f && g_rafts.hull_distance(*hull, hand) <= K.attack.reach_m;
        if (below) {}
        else if (there && dodge_safe(g_me)) ++g_judged_dodged;
        else if (there && !sleeping()) {
            // Something built and nearer takes it, which the host does to it.
            const float from[3] = {m.pos[0], m.pos[1] + engine::mobs::strike_height(K.size), m.pos[2]}, dir[3] = {std::sin(m.yaw), 0.0f, std::cos(m.yaw)};
            uint32_t piece = 0;
            float off = 0.0f;
            float side = 0.0f;
            const bool her = g_rafts.ready() && g_rafts.ray(from, dir, K.attack.reach_m, side) != 0 && side < d;
            if (!her && (!g_build_ok || !g_structures.aim(from, dir, from, K.attack.reach_m, piece, off) || off >= d)) {
                engine::mobs::Combat::Blow blow = engine::mobs::Combat::blow_of(g_creature_table, m);
                blow.player = g_me.id;
                met = take_blow(g_me, blow, parry);
            }
        }
        ++g_judged[int(met)];
        sv::Request q = asking(sv::Ask::Judge, m.id);
        q.serial = m.serial;
        q.by = uint8_t(met);
        q.item = shield_on_arm(g_me) >= 0 ? shield_on_arm(g_me) : held_tool(g_me);
        ask(q, [](const sv::Answer& a) { g_judged_late += a.ok ? 0 : 1; });
    }
    g_felling.fall_on(pic.falling());        // felling_hits_frame has what it did
}

// A frame of it, on the wall's clock: his menu stops nobody.
void guest_frame(float dt) {
    g_host_line.update(dt);
    if (g_host_line.is() == sv::Guest::Is::Over) { guest_over(); return; }
    g_link.update(dt);
    MirrorWorld& m = *g_mirror;
    if (g_walk && !loading_world()) {
        m.mirror.voice.me(body_place(g_me));
        m.mirror.voice.look(person_state(g_me));
        sv::Place hers;
        if (sv::Helm::place(g_rafts, hers)) m.mirror.voice.vessel(hers);
        else m.mirror.voice.no_vessel();
        static std::vector<sv::Place> logs;
        g_own_logs.places(logs);
        m.mirror.voice.logs(logs);
    }
    m.mirror.update(dt);
    m.whole_s = m.mirror.whole() ? m.whole_s + dt : 0.0f;
    m.picture.update(dt, float(m.mirror.play_time()));
    ++m.pictures;
    if (g_walk && !loading_world()) guest_struck();
    if (m.mirror.game_time() > 0.0) g_clock.set(m.mirror.game_time());
    story_frame(dt);
}

// --- joining, from the main menu -----------------------------------------------------------

// The host is called from the menu, and hung up on again as soon as he has said who may come
// in: the world is his, and is built in a program of its own (Session), which calls again.
struct Knock {
    std::unique_ptr<sv::Guest> line;
    std::string at, character, said;         // `said`: what came of it, for the menu to read once
    float waited = 0.0f;
    bool welcome = false;
} g_knock;
std::string join_flags(const std::string& at, const std::string& character) {
    std::string a = "--join " + at + " --char-name " + engine::saves::clean_name(character);
    if (!g_session.body.empty()) a += " --character " + g_session.body;
    if (!g_session.keep_flags.empty()) a += " " + g_session.keep_flags;
    return a;
}
void join_stop() { if (g_knock.line) g_knock.line->leave(); g_knock = Knock(); }
std::string join_call(const std::string& address, const std::string& character) {
    if (g_session.active || g_guest) return "a game is already running";
    if (character.empty() || engine::saves::clean_name(character) != character) return "a character's name is letters, digits, '_' and '-'";
    std::string at = address;
    while (!at.empty() && std::isspace(uint8_t(at.back()))) at.pop_back();
    while (!at.empty() && std::isspace(uint8_t(at.front()))) at.erase(at.begin());
    if (at.empty()) return "Type the host's address";
    if (at.size() > 64) return "That is not an address";
    join_stop();
    g_knock.line.reset(new sv::Guest);
    std::string why;
    // What it takes for an address has nothing in it but figures, dots and colons, so it
    // can be handed on as a flag.
    if (!g_knock.line->call(at, our_terms(), character, why)) { g_knock.line.reset(); return why; }
    g_knock.at = at;
    g_knock.character = character;
    return "";
}
void join_frame(float wall) {
    Knock& K = g_knock;
    if (!K.line) return;
    K.line->update(wall);
    K.waited += wall;
    std::string why;
    if (K.line->is() == sv::Guest::Is::Welcome) {
        const sv::Welcome w = K.line->welcome();
        if (engine::SeedGround::field_id_for(w.seed) == w.field) K.welcome = true;
        else why = "the same seed makes another world here";
    } else if (K.line->is() == sv::Guest::Is::Over) why = K.line->why();
    else if (K.waited > 20.0f) why = "nobody answered";
    else return;
    K.line->leave();
    K.line.reset();
    if (!K.welcome) K.said = "You could not join: " + why;
}
std::string join_state() {
    if (g_knock.line) return "calling";
    if (g_knock.welcome) return "welcome";
    std::string s;
    s.swap(g_knock.said);
    return s;
}
void join_enter() {
    if (!g_knock.welcome) return;
    engine::saves::LastJoin j;
    j.address = g_knock.at;
    j.character = g_knock.character;
    engine::saves::write_last_join(j);
    g_session.relaunch = join_flags(j.address, j.character);
    PostQuitMessage(0);
}

// --- who is here, for the pause menu -------------------------------------------------------

engine::ui::CompanyView company_view() {
    engine::ui::CompanyView v;
    if (g_session.front_end) return v;
    auto ping = [](const sv::Transport::Quality& q) { return int(q.ping_s * 1000.0f + 0.5f); };
    v.guest = g_guest;
    engine::ui::CompanyView::One me;
    me.name = g_guest && !g_guest_named ? std::string("A friend") : g_char_name;
    me.you = true;
    me.host = !g_guest;
    v.people.push_back(me);
    if (g_guest) {
        v.host = g_host_line.welcome().host;
        for (const auto& l : g_looks.all) {
            if (l.first == g_me.id) continue;
            engine::ui::CompanyView::One o;
            o.name = l.second.is.name;
            o.host = l.first == 1;
            if (o.host) o.ping_ms = ping(g_host_line.quality());
            v.people.push_back(o);
        }
        return v;
    }
    v.wanted = g_host_want;
    v.open = g_party.is_open();
    v.why = g_host_why;
    for (const auto& p : g_joined) {
        engine::ui::CompanyView::One o;
        o.name = p->name;
        o.ping_ms = ping(g_party.quality(p->id));
        v.people.push_back(o);
    }
    if (!v.open) return v;
    // The network may change while they play, but not every frame.
    static std::vector<std::string> own;
    static double asked = -1.0e9;
    if (engine::startup_now_ms() - asked > 10000.0) { asked = engine::startup_now_ms(); own = engine::ui::own_addresses(); }
    const std::string port = ":" + std::to_string(g_party.port());
    // Told to listen at one address, there is no other to come by.
    const std::string only = g_host_at.find_first_of(".:") == std::string::npos ? "" : g_host_at;
    if (!only.empty()) v.addresses.push_back(only.find(':') == std::string::npos ? only + port : only);
    else for (const std::string& a : own) v.addresses.push_back(a + port);
    return v;
}

// --- either --------------------------------------------------------------------------------

// Once a frame, before the frame's link: `wall` seconds of the wall's clock.
void company_frame(float wall) {
    company_script(wall);
    if (g_guest) return;
    join_frame(wall);
    if (g_host_want && !g_party.is_open() && g_walk && !loading_blocks() && !g_session.front_end) host_open();
    if (!g_host_want && g_party.is_open()) {
        std::string err;
        if (g_party.here() > 0 && g_session.active && !save_session(err)) hud_say("Save FAILED: " + err);
        company_drain();
        g_party.close();
        hud_say("Friends can no longer join");
    }
    night_frame(wall);
    if (!g_party.is_open()) return;
    g_party.update(wall);
    said_frame();
    far_ground_frame();
}
void company_end() {
    if (g_guest) { guest_leave(); return; }
    join_stop();
    if (!g_party.is_open()) return;
    company_drain();
    g_party.close();
    Sleep(150);
}
// What only the host may do, or only with nobody else there. True: it is not to be done.
bool not_in_company(const char* what) {
    if (g_guest) hud_say(std::string(what) + " is the host's to do");
    else if (g_party.here() > 0) hud_say(std::string(what) + " cannot be done while friends are here");
    else return false;
    return true;
}

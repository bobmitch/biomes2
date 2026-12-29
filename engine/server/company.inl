// SOMEBODY ELSE AT ANOTHER MACHINE (docs/adr-036-multiplayer.md phase 4): the window's half of
// hosting and of joining. Who is let in and what is said is party.h's; what a guest does
// with the world he is told of is mirror.h's. Included by main.cpp.
//
//   --host [address:][port]    friends may join this world, whichever is entered
//   --join address[:port]      be a guest in somebody's, with --char-name's character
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
float g_guest_saved = 0.0f;

bool hosting_wanted() { return g_host_want; }
void want_hosting(bool on) { g_host_want = on && !g_guest; }
bool in_company() { return g_guest || g_party.here() > 0; }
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

void host_open() {
    std::remove("build/host.txt");
    for (int k = 0; k < 3; ++k) g_server.start[k] = k == 0 ? g_spawn.x : k == 1 ? g_spawn.ground : g_spawn.z;
    g_server.woke = [](int id, const float at[3]) { g_feed.let_jump(id, at); };
    g_party.came = [](int id, const std::string& name, const float at[3]) {
        g_joined.emplace_back(new engine::player::Player);
        engine::player::Player& p = *g_joined.back();
        p.id = id;
        p.name = name;
        p.elsewhere = true;
        for (int k = 0; k < 3; ++k) p.feet[k] = at[k];
        join_world(p);
        g_feed.join(id);
        g_feed.let_jump(id, at);
        hud_say(name + " is coming into your world");
        company_note("came: " + name + " as " + std::to_string(id));
    };
    g_party.went = [](int id, const std::string& name, bool lost) {
        for (size_t i = 0; i < g_joined.size(); ++i) {
            if (g_joined[i]->id != id) continue;
            leave_world(*g_joined[i]);
            g_joined.erase(g_joined.begin() + std::ptrdiff_t(i));
            break;
        }
        hud_say(lost ? "The line to " + name + " was lost" : name + " has left your world");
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
    std::string err;
    if (!g_party.open(g_host_at, g_link, our_terms(), w, err)) {
        g_host_want = false;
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

// --- a guest -----------------------------------------------------------------------------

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

// The world is built: from here it is the host's to say what is in it.
void guest_begin() {
    std::string err;
    const std::string cp = engine::saves::character_path(g_char_name);
    if (!g_guest_named || !engine::saves::file_exists(cp) || !load_character(cp, err)) {
        if (!err.empty()) { hud_say("Cannot load " + g_char_name + ": " + err); g_guest_named = false; }
        g_surv.new_character();
        explored_reset();
    }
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
    g_host_line.begin(g_link, g_snap_feet);
}

// He goes: his character is kept, if it has a name, and the host hears of it.
void guest_leave() {
    static bool gone = false;
    if (!g_guest || gone) return;
    gone = true;
    std::string err;
    if (g_guest_named && g_surv_ok) {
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
    std::string why = g_host_line.why();
    for (char& c : why) if (c == ' ') c = '_';
    std::string kept;
    for (char c : why) if (std::isalnum(uint8_t(c)) || c == '_' || c == '.' || c == ',' || c == ':') kept += c;
    if (!company_scripted()) g_session.relaunch = session_flags("", "", engine::SeedGround::world_seed, false) + " --menu-says " + kept;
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
        if (there && dodge_safe(g_me)) ++g_judged_dodged;
        else if (there) {
            // Something built and nearer takes it, which the host does to it.
            const float from[3] = {m.pos[0], m.pos[1] + engine::mobs::strike_height(K.size), m.pos[2]}, dir[3] = {std::sin(m.yaw), 0.0f, std::cos(m.yaw)};
            uint32_t piece = 0;
            float off = 0.0f;
            if (!g_build_ok || !g_structures.aim(from, dir, from, K.attack.reach_m, piece, off) || off >= d) {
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
    }
    m.mirror.update(dt);
    m.whole_s = m.mirror.whole() ? m.whole_s + dt : 0.0f;
    m.picture.update(dt, float(m.mirror.play_time()));
    ++m.pictures;
    if (g_walk && !loading_world()) guest_struck();
    if (m.mirror.game_time() > 0.0) g_clock.set(m.mirror.game_time());
    if (g_guest_named && (g_guest_saved += dt) > 60.0f && g_walk && !loading_blocks() && !g_surv.dead()) {
        g_guest_saved = 0.0f;
        std::string err;
        note_place();
        if (!save_character_atomic(engine::saves::character_path(g_char_name), err)) hud_say("Could not save " + g_char_name + ": " + err);
    }
}

// --- either --------------------------------------------------------------------------------

// Once a frame, before the frame's link: `wall` seconds of the wall's clock.
void company_frame(float wall) {
    company_script(wall);
    if (g_guest) return;
    if (g_host_want && !g_party.is_open() && g_walk && !loading_blocks() && !g_session.front_end) host_open();
    if (!g_host_want && g_party.is_open()) { g_party.close(); hud_say("Friends can no longer join"); }
    if (!g_party.is_open()) return;
    g_party.update(wall);
    said_frame();
    far_ground_frame();
}
void company_end() {
    if (g_guest) { guest_leave(); return; }
    if (!g_party.is_open()) return;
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

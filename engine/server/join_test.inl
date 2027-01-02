// TWO COPIES OF THE GAME, and somebody at the keys of each (docs/adr-036-multiplayer.md
// phase 4). Included by main.cpp.
//
//   engine.exe --join-test [ping] [--only <section>[,<section>]]
//                                      starts them itself: build/join_test.txt, the exit
//                                      code the failures. Both are the ordinary window loop,
//                                      so what is tested is what is played. `ping` runs the
//                                      line of that many ms alone (0 or 150).
//   --script menu|host|guest|again|last|back --script-dir <dir> [--script-only <sections>]
//
// The sections (test_list.h), in the order the whole of it takes them. Each stands by itself
// under --only, with what the ones before would have left it put there first (script_part):
//   door     those who are refused, the way in by the main menu, and the menu once inside
//   plays    walks, digs, builds, drops, throws and chops, against what the other saw of it
//   fights   a satyr, a tree on the head, a death and a grave
//   company  no harm between friends, the map, the pings, a night in bed
//   sails    a ship launched, steered by each, and ridden
//   logs     one pushed ashore and one afloat
//   story    the hermit, the eagle, the shrine, the smith
//   forages  what grows, near the host and, on a second visit, far from him
//   returns  gone and back again, a line lost at the tiller, and the host gone
// Whatever is asked for ends with both worlds compared.
//
// They have no word for one another but the game's own line: what the test itself wants
// said is a file in the folder they share. At the end the host's world is held still, each
// writes down all it has (things.h `facts`), and the two lists are compared.

std::string g_script, g_script_dir, g_script_only;
// Whether this section is run: every one is, unless some are asked for.
bool script_part(const char* section) { return g_script_only.empty() || engine::test_has(engine::test_words(g_script_only, ','), section); }
float g_script_ahead = 0.0f;
bool  g_script_sprint = false;
bool  g_script_held = false;
bool  g_script_eagle = false;
bool company_scripted() { return !g_script.empty(); }
bool world_held() { return g_script_held; }

struct ScriptStep {
    float s;                                 // how long it lasts, or at most: until `till`
    std::function<void()> begin, each;
    std::function<bool()> till;
};
struct ScriptRun {
    std::vector<ScriptStep> steps;
    size_t at = 0;
    float t = 0.0f;
    bool begun = false, ready = false;
    FILE* out = nullptr;
    // What is seen of the other one, in this copy's picture.
    float seen_from[3] = {0, 0, 0}, seen_far = 0.0f, seen_fast = 0.0f;
    bool  seen = false;
    std::set<int> acts, hands;
    int   worn = 0;
    std::string named;
    bool  still_wanted = false, still_done = false;
    double kb_out = 0.0, kb_in = 0.0;
    float peak_out = 0.0f, peak_in = 0.0f;
    int   samples = 0;
    double first_ms = 0.0;
} g_run;

bool script_there(const char* what) { return engine::saves::file_exists(g_script_dir + "/" + what); }
void script_mark(const char* what) {
    if (FILE* f = std::fopen((g_script_dir + "/" + what).c_str(), "w")) std::fclose(f);
}
void script_check(bool ok, const std::string& what) {
    if (!g_run.out) return;
    std::fprintf(g_run.out, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    std::fflush(g_run.out);
}
void script_still(const std::string& name) {
    RECT cr;
    engine::ViewConstants v = {};
    std::string err;
    (void)cr;
    fill_view(g_camera, float(g_renderer.width()), float(g_renderer.height()), drawn_time(g_frame_t), v);
    if (!g_renderer.capture(v, (g_script_dir + "/" + name).c_str(), err)) script_check(false, name + ": " + err);
}
void script_look_at(float x, float y, float z) {
    for (int i = 0; i < 40; ++i) {           // the camera swings round the player as it turns
        const float dx = x - g_camera.x, dy = y - g_camera.y, dz = z - g_camera.z;
        g_camera.yaw = std::atan2(dx, dz);
        g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        place_walk_camera(0.0f);
    }
}
void script_hold(const char* id, int n = 1) {
    const int item = g_items.find(id);
    if (item < 0) { script_check(false, std::string("no such item: ") + id); return; }
    if (g_surv.inventory().count_of(item) < n) g_surv.give(item, n - g_surv.inventory().count_of(item));
    g_surv.use_slot(g_surv.equipped());      // hands empty, then this in them
    equip_from_bag(item, g_me);
}
// A piece put where they stand and `ahead` of them, as a click with the hammer does.
void script_build(const char* id, float ahead, float side) {
    script_hold("hammer");
    build_refresh_menu();
    build_select(id);
    const float yaw = (g_guest ? 0.0f : 3.1415926f);
    const float x = g_feet[0] + std::sin(yaw) * ahead - std::cos(yaw) * side, z = g_feet[2] + std::cos(yaw) * ahead + std::sin(yaw) * side;
    script_look_at(x, g_world.ground_below(x, z, g_feet[1] + 3.0f), z);
}
void script_facts(const std::string& name) {
    std::vector<std::string> all;
    const float at[2] = {g_spawn.x, g_spawn.z};
    sv::facts(g_guest ? g_mirror->stores : world_stores(), at, 100.0f, all);
    if (FILE* f = std::fopen((g_script_dir + "/" + name).c_str(), "w")) {
        for (const std::string& s : all) std::fprintf(f, "%s\n", s.c_str());
        std::fclose(f);
    }
}
void script_watch() {
    ScriptRun& R = g_run;
    for (const sv::Person& p : drawn_people()) {
        if (p.id == g_me.id) continue;
        if (!R.seen) { R.seen = true; for (int k = 0; k < 3; ++k) R.seen_from[k] = p.at[k]; }
        R.seen_far = (std::max)(R.seen_far, std::hypot(p.at[0] - R.seen_from[0], p.at[2] - R.seen_from[2]));
        R.seen_fast = (std::max)(R.seen_fast, p.speed);
        R.acts.insert(int(p.act));
        R.hands.insert(p.is.hand);
        R.named = p.is.name;
        int n = 0;
        for (int w : p.is.wears) n += w >= 0 ? 1 : 0;
        R.worn = (std::max)(R.worn, n);
        if (p.act == sv::Act::Swing && p.act_t > 0.4f && !R.still_done) R.still_wanted = true;
    }
    if (R.still_wanted && !R.still_done) {
        R.still_done = true;
        for (const sv::Person& p : drawn_people()) if (p.id != g_me.id) script_look_at(p.at[0], p.at[1] + 1.0f, p.at[2]);
        script_still(g_script + "_sees.bmp");
    }
    const sv::Transport::Quality q = g_guest ? g_host_line.quality() : g_joined.empty() ? sv::Transport::Quality() : g_party.quality(g_joined[0]->id);
    if (g_guest || !g_joined.empty()) {
        R.kb_out += double(q.out) / 1024.0;
        R.kb_in += double(q.in) / 1024.0;
        R.peak_out = (std::max)(R.peak_out, q.out / 1024.0f);
        R.peak_in = (std::max)(R.peak_in, q.in / 1024.0f);
        ++R.samples;
    }
}
void script_seen(const char* whom) {
    const ScriptRun& R = g_run;
    char s[300];
    std::snprintf(s, sizeof s, "sees %s, called \"%s\", go %.1f m at %.1f m/s", whom, R.named.c_str(), double(R.seen_far), double(R.seen_fast));
    script_check(R.seen && R.seen_far > 4.0f && R.seen_fast > 3.0f, s);
    std::snprintf(s, sizeof s, "... in %d garments, with %d things in hand by turns, and swing", R.worn, int(R.hands.size()));
    script_check(R.worn >= 2 && R.hands.size() >= 3 && R.acts.count(int(sv::Act::Swing)) > 0, s);
    const double n = (std::max)(1, R.samples);
    std::snprintf(s, sizeof s, "%.1f KB/s out and %.1f in, %.1f and %.1f at most", R.kb_out / n, R.kb_in / n, double(R.peak_out), double(R.peak_in));
    script_check((std::max)(R.kb_out, R.kb_in) / n < 32.0, s);
}

// --- one satyr, and a tree (decision 4) -------------------------------------------------
// The satyr is the host's and is after the guest, whose own machine says what its blows met:
// one it stands for, one it rolls through, one it parries. Then it is killed.
void script_place(const char* name, const float at[3]) {
    const std::string to = g_script_dir + "/" + name;
    if (FILE* f = std::fopen((to + ".new").c_str(), "w")) { std::fprintf(f, "%.3f %.3f %.3f", double(at[0]), double(at[1]), double(at[2])); std::fclose(f); }
    std::error_code ec;
    std::filesystem::rename(to + ".new", to, ec);
}
bool script_placed(const char* name, float at[3]) {
    FILE* f = std::fopen((g_script_dir + "/" + name).c_str(), "r");
    const bool ok = f && std::fscanf(f, "%f %f %f", &at[0], &at[1], &at[2]) == 3;
    if (f) std::fclose(f);
    return ok;
}
struct ScriptFight {
    bool there = false, dead = false, staggers = false;
    float lands = 1.0e9f, at[3] = {0, 0, 0}, health = 0.0f, was = 0.0f;
    double kb_in = 0.0, kb_out = 0.0;
    float peak_in = 0.0f, peak_out = 0.0f, worst_in = 0.0f;
    int samples = 0;
    uint64_t met[4] = {0, 0, 0, 0}, dodged = 0;
    bool healing = false;                    // its oiled sponge, up to the blow
} g_fight;
int g_flesh_heard = 0;                       // of the other's blows at creatures, before this one
// How it stands with it, and always face to face.
void script_foe() {
    ScriptFight& F = g_fight;
    const int kind = g_creature_table.find("satyr");
    const bool was = F.there;
    F.there = false;
    F.lands = 1.0e9f;
    for (size_t i = 0; i < drawn_mobs().size(); ++i) {
        const engine::mobs::Mob& m = drawn_mobs()[i];
        if (m.kind != kind) continue;
        const sv::Picture::Body& b = g_mirror->picture.bodies()[i];
        F.there = true;
        F.staggers = F.staggers || b.stagger >= 0.0f;
        F.health = m.health;
        if (b.blow && b.at == g_me.id && b.lands > 0.0f) F.lands = b.lands;
        for (int k = 0; k < 3; ++k) F.at[k] = m.pos[k];
    }
    F.dead = F.dead || (was && !F.there);
    if (!F.there) return;
    script_look_at(F.at[0], F.at[1] + 1.1f, F.at[2]);
    if (!g_dodge.on && !g_poise.staggered()) g_char_yaw = std::atan2(F.at[0] - g_feet[0], F.at[2] - g_feet[2]);
    if (g_surv.health() < 0.6f * g_surv.max_health() && !g_surv.dead()) g_surv.rest();
}
void script_fights(std::vector<ScriptStep>& s) {
    auto met = [](Met m) { return g_judged[int(m)] - g_fight.met[int(m)]; };
    auto from_here = [] {
        for (int k = 0; k < 4; ++k) g_fight.met[k] = g_judged[k];
        g_fight.dodged = g_judged_dodged;
        g_fight.was = g_surv.health();
        g_fight.staggers = false;
    };
    // Off to one side, away from the hole.
    s.push_back({1.6f, [] { g_camera.yaw = 1.5707963f; g_camera.pitch = -0.1f; g_script_ahead = 1.0f; script_hold("stone_axe"); }, nullptr, nullptr});
    s.push_back({0.5f, [] { g_script_ahead = 0.0f; g_surv.rest(); script_place("fight", g_feet); }, nullptr, nullptr});
    s.push_back({30.0f, nullptr, nullptr, [] { script_foe(); return g_fight.there; }});
    s.push_back({30.0f, [from_here] {
        from_here();
        g_fight.kb_in = -g_run.kb_in;
        g_fight.kb_out = -g_run.kb_out;
        g_fight.samples = -g_run.samples;
        // Hurt, with an oiled sponge at work: a guest's healing is its own machine's.
        g_surv.damage(6.0f);
        const int salve = g_items.find("oiled_sponge");
        g_surv.give(salve, 1);
        for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
            if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == salve) { use_hotbar_slot(i); break; }
        g_fight.healing = g_surv.remedy().item == salve;
        script_check(g_fight.healing, "it uses an oiled sponge");
    }, [met] {
        if (met(Met::Body) == 0) g_fight.healing = g_surv.remedy().item >= 0;
        // Up to it, or it need not have noticed them.
        script_foe();
        g_script_ahead = g_fight.there && std::hypot(g_fight.at[0] - g_feet[0], g_fight.at[2] - g_feet[2]) > 3.0f && g_fight.lands > 1.0f ? 1.0f : 0.0f;
    }, [met] { return met(Met::Body) >= 1; }});
    s.push_back({0.4f, [met] {
        g_script_ahead = 0.0f;
        char b[160];
        std::snprintf(b, sizeof b, "a satyr's blow lands: %.1f health to %.1f", double(g_fight.was), double(g_surv.health()));
        script_check(met(Met::Body) >= 1 && g_surv.health() < g_fight.was, b);
        script_check(g_fight.healing && g_surv.remedy().item < 0, "... and ends the sponge, which was healing it till then");
    }, script_foe, nullptr});
    // Rolled through: crouch goes down, at a run, a tenth of a second before it lands.
    s.push_back({60.0f, from_here, [] {
        script_foe();
        const bool now = g_fight.lands < 0.12f, off = std::hypot(g_fight.at[0] - g_feet[0], g_fight.at[2] - g_feet[2]) > 3.0f;
        g_script_ahead = now || (off && g_fight.lands > 1.0f) ? 1.0f : 0.0f;
        if (now && !g_dodge.on) g_dodge.pressed = true;
        g_surv.rest();
    }, [] { return g_judged_dodged > g_fight.dodged; }});
    s.push_back({0.8f, [] {
        g_script_ahead = 0.0f;
        script_check(g_judged_dodged > g_fight.dodged, "one is rolled through");
    }, script_foe, nullptr});
    // Parried: what is in the hand goes up in the last moment.
    s.push_back({60.0f, from_here, [] {
        script_foe();
        if (g_fight.lands < 0.12f) { if (!g_guard.held) g_guard.press(); }
        else if (g_fight.lands > 0.3f) g_guard.release();
    }, [met] { return met(Met::Parry) >= 1; }});
    s.push_back({3.0f, [met] {
        g_guard.release();
        script_check(met(Met::Parry) >= 1, "one is parried, for no harm (" + std::to_string(int(g_judged[2])) + " met the guard late)");
    }, script_foe, [] { return g_fight.staggers; }});
    s.push_back({0.1f, [] { script_check(g_fight.staggers, "... and it is seen thrown off balance for it"); }, script_foe, nullptr});
    // And killed.
    s.push_back({40.0f, nullptr, [] {
        script_foe();
        const float d = std::hypot(g_fight.at[0] - g_feet[0], g_fight.at[2] - g_feet[2]);
        g_script_ahead = g_fight.there && d > 2.0f && !g_swing.busy() ? 1.0f : 0.0f;
        if (g_fight.there && d < 2.2f && !g_swing.busy()) g_want_chop = true;
    }, [] { return g_fight.dead; }});
    s.push_back({1.5f, [] {
        ScriptFight& F = g_fight;
        g_script_ahead = 0.0f;
        script_check(F.dead, "it is killed");
        const double n = (std::max)(1, F.samples + g_run.samples);
        char b[200];
        std::snprintf(b, sizeof b, "the fight takes %.1f KB/s in and %.1f out, %.1f in the worst moment; %d words of blows met came to the host too late", (F.kb_in + g_run.kb_in) / n, (F.kb_out + g_run.kb_out) / n,
                      double(g_run.peak_in), int(g_judged_late));
        script_check((F.kb_in + g_run.kb_in) / n < 32.0 && g_judged_late == 0, b);
        script_place("fought", g_feet);
    }, nullptr, nullptr});
    // UNDER A TREE, the way it leans: the host fells it.
    s.push_back({0.1f, [] {
        float best = 1.0e9f, at[3] = {0, 0, 0};
        uint32_t id = 0;
        for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
            const float d = std::hypot(k.x - g_feet[0], k.z - g_feet[2]);
            if (d < 10.0f || d > 60.0f || d > best || k.height < 10.0f || k.height > 22.0f) continue;
            float q[4];
            engine::tree_standing_rotation(k, q);
            const float lx = 2.0f * (q[0] * q[1] - q[2] * q[3]), lz = 2.0f * (q[1] * q[2] + q[0] * q[3]), l = std::hypot(lx, lz);
            if (l < 0.005f) continue;
            const float x = k.x + lx / l * 0.6f * k.height, z = k.z + lz / l * 0.6f * k.height, y = g_world.ground_below(x, z, k.y + 6.0f);
            // Level enough that it comes down on them, and nothing standing in its way.
            if (std::fabs(y - k.y) > 0.12f * k.height || y < 1.0f) continue;
            bool open = true;
            for (const worldgen::TreeInstance& o : g_world.tree_field().standing()) {
                const float ox = o.x - k.x, oz = o.z - k.z, along = (ox * lx + oz * lz) / l, off = std::fabs(ox * lz - oz * lx) / l;
                open = open && (o.id == k.id || along < 0.0f || along > 1.2f * k.height || off > 3.5f);
            }
            if (!open) continue;
            best = d;
            id = k.id;
            at[0] = x; at[1] = y + 0.3f; at[2] = z;
        }
        script_check(id != 0, "a tree to stand under");
        for (int k = 0; k < 3; ++k) g_snap_feet[k] = at[k];
        if (FILE* f = std::fopen((g_script_dir + "/tree_id").c_str(), "w")) { std::fprintf(f, "%u", id); std::fclose(f); }
        script_place("under", at);
    }, nullptr, nullptr});
    s.push_back({30.0f, nullptr, nullptr, [] { return script_there("under_ok"); }});
    s.push_back({0.1f, [] { g_snap_walk_frames = 60; }, nullptr, nullptr});
    s.push_back({60.0f, nullptr, nullptr, [] { return g_snap_walk_frames < 0 && !loading_blocks() && g_run.t > 2.0f; }});
    s.push_back({12.0f, [] { g_surv.rest(); g_felled_on[0] = 0.0f; script_mark("fell_it"); }, nullptr, [] { return g_felled_on[0] > 0.0f; }});
    s.push_back({1.5f, nullptr, nullptr, nullptr});
    s.push_back({0.1f, [] {
        script_check(g_felled_on[0] > 0.0f, "a tree the host fells comes down on it, for " + std::to_string(int(g_felled_on[0] + 0.5f)) + (g_surv.dead() ? ", which kills it" : ""));
        {
            // The guest's own particles, of a tree he only sees (TreeFelling::fall_on).
            const engine::TreeFelling::FxStats& x = g_felling.fx();
            script_check(x.landing_dust > 0 && x.crown_leaves > 0, "... raising " + std::to_string(x.landing_dust) + " of dust and " + std::to_string(x.crown_leaves) + " leaves here, in " + std::to_string(x.landing_bursts) + " places");
        }
        script_mark("felled_on");
    }, nullptr, nullptr});
}
void script_fights_host(std::vector<ScriptStep>& s) {
    s.push_back({120.0f, nullptr, nullptr, [] { return script_there("fight"); }});
    s.push_back({0.1f, [] {
        // Beyond them, so it is them it minds.
        float at[3] = {0, 0, 0};
        script_placed("fight", at);
        const float dx = at[0] - g_feet[0], dz = at[2] - g_feet[2], l = (std::max)(1.0f, std::hypot(dx, dz));
        float p[3] = {at[0] + dx / l * 7.0f, 0.0f, at[2] + dz / l * 7.0f};
        p[1] = g_world.ground_below(p[0], p[2], at[1] + 6.0f);
        for (float& k : g_fight.at) k = 0.0f;
        for (int k = 0; k < 4; ++k) g_fight.met[k] = g_sim.tally.met[k];
        g_creatures.spawn_at(g_creature_table.find("satyr"), p, std::atan2(-dx, -dz), g_clock.seconds());
    }, nullptr, nullptr});
    s.push_back({240.0f, nullptr, nullptr, [] { return script_there("fought"); }});
    s.push_back({0.1f, [] {
        const uint64_t* m = g_sim.tally.met;
        char b[200];
        std::snprintf(b, sizeof b, "the satyr's blows at the guest: %d missed, %d landed, %d met a guard, %d were parried; no word of %d", int(m[0] - g_fight.met[0]), int(m[1] - g_fight.met[1]), int(m[2] - g_fight.met[2]),
                      int(m[3] - g_fight.met[3]), int(g_sim.tally.unanswered));
        script_check(g_onlook.shows.tally["hit_creature"] > g_flesh_heard && g_onlook.shows.tally["blood"] > 0, "it hears the guest's axe bite, " + std::to_string(g_onlook.shows.tally["hit_creature"] - g_flesh_heard) + " times, and sees the blood");
        script_check(m[0] > g_fight.met[0] && m[1] > g_fight.met[1] && m[3] > g_fight.met[3] && g_sim.tally.unanswered == 0 && g_surv.health() >= g_surv.max_health() - 0.01f, b);
    }, nullptr, nullptr});
    s.push_back({60.0f, nullptr, nullptr, [] { return script_there("under"); }});
    s.push_back({0.1f, [] {
        float at[3];
        if (script_placed("under", at) && !g_joined.empty()) g_feed.let_jump(g_joined[0]->id, at);
        script_mark("under_ok");
    }, nullptr, nullptr});
    s.push_back({60.0f, nullptr, nullptr, [] { return script_there("fell_it"); }});
    s.push_back({0.1f, [] {
        unsigned id = 0;
        if (FILE* f = std::fopen((g_script_dir + "/tree_id").c_str(), "r")) { (void)std::fscanf(f, "%u", &id); std::fclose(f); }
        bool fell = false;
        g_felled_on[1] = 0.0f;
        for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) {
            if (t.id != id) continue;
            float q[4];
            engine::tree_standing_rotation(t, q);
            const float lean[3] = {2.0f * (q[0] * q[1] - q[2] * q[3]), 0.0f, 2.0f * (q[1] * q[2] + q[0] * q[3])};
            fell = g_felling.fell_toward(id, lean, false);
            break;
        }
        script_check(fell, "fells a tree towards the guest");
    }, nullptr, nullptr});
    s.push_back({30.0f, nullptr, nullptr, [] { return script_there("felled_on"); }});
    s.push_back({0.1f, [] { script_check(g_felled_on[1] > 0.0f, "... which by its own reckoning does them " + std::to_string(int(g_felled_on[1] + 0.5f))); }, nullptr, nullptr});
}

// --- the rules of play with others (decision 9) -------------------------------------------
// The host strikes at the guest with all he has, for nothing; each sees the other on his map,
// and what the other points out; then the guest goes to bed, and the night goes by for both.
void script_still_ui(const std::string& name);
int script_bed_at(const float at[3]) {
    const float q[4] = {0, 0, 0, 1};
    const uint32_t bed = g_structures.place(g_pieces.find("bed"), at, q, g_clock.seconds());
    test_shelter(at, 4, true);
    const float fp[3] = {at[0] + 2.5f + 1.0f, at[1], at[2]};
    g_structures.place(g_pieces.find("campfire"), fp, q, g_clock.seconds());
    build_world_changed();
    return int(bed);
}
struct ScriptNight { float health = 0.0f, worn = 0.0f, stood[3] = {0, 0, 0}, ping[2] = {0, 0}; double was = 0.0, skipped = 0.0; bool lay = false, dark = false; int pings = 0; } g_night;
void script_pings() {
    g_night.pings = g_pings_seen;
    g_night.ping[0] = g_ping_last.x;
    g_night.ping[1] = g_ping_last.z;
}
bool script_on_map(const char* name) {
    const std::vector<engine::ui::FriendView> all = g_host.friends();
    return all.size() == 1 && all[0].name == name;
}
void script_shares(std::vector<ScriptStep>& s, bool host);
void script_company(std::vector<ScriptStep>& s) {
    script_shares(s, false);
    s.push_back({0.5f, [] {
        script_hold("hammer");
        g_surv.rest();
        g_poise = engine::Poise();
        clear_player_afflictions();
        g_night = ScriptNight();
        g_night.health = g_surv.health();
        script_check(script_on_map("Host"), "the host is on its map");
        script_place("hit_me", g_feet);
    }, nullptr, nullptr});
    static bool hurt = false;
    s.push_back({60.0f, [] { hurt = false; }, [] { hurt = hurt || g_surv.health() < g_night.health || g_poise.worn > 0.0f || g_player_afflicted.a.any(); script_pings(); }, [] { return script_there("hit_done"); }});
    s.push_back({0.5f, nullptr, [] { script_pings(); }, nullptr});
    s.push_back({0.1f, [] {
        script_check(!hurt && g_surv.health() == g_night.health, "the host's axe, spear and arrow, from two metres off, do it nothing");
        char b[160];
        std::snprintf(b, sizeof b, "what the host points out it sees, once: %d, at %.1f and %.1f", g_night.pings, double(g_night.ping[0]), double(g_night.ping[1]));
        script_check(g_night.pings == 1 && std::fabs(g_night.ping[0] - (g_spawn.x + 31.5f)) < 0.01f && std::fabs(g_night.ping[1] - (g_spawn.z - 12.25f)) < 0.01f, b);
        g_ui.run("map.open() ping.set(" + std::to_string(g_spawn.x - 20.0f) + ", " + std::to_string(g_spawn.z + 8.0f) + ")");
    }, nullptr, nullptr});
    s.push_back({0.8f, nullptr, nullptr, nullptr});
    s.push_back({0.2f, [] { script_still_ui("guest_map.bmp"); g_ui.run("map.close()"); g_ui.run("engine.set('on_map', 0)"); }, nullptr, nullptr});
    s.push_back({30.0f, [] { script_mark("pointed"); }, nullptr, [] { return script_there("bed_up"); }});
    // To bed, by E on it.
    s.push_back({1.5f, [] {
        g_ui.run("engine.set('on_map', 1)");
        float at[3] = {0, 0, 0};
        script_placed("bed_at", at);
        for (int k = 0; k < 3; ++k) g_snap_feet[k] = at[k] + (k == 0 ? 1.1f : k == 1 ? 0.05f : 0.0f);
        g_physics.place_character(g_snap_feet[0], g_snap_feet[1], g_snap_feet[2]);
        g_feed.let_jump(g_me.id);
    }, nullptr, nullptr});
    s.push_back({0.2f, [] {
        float at[3] = {0, 0, 0};
        script_placed("bed_at", at);
        script_look_at(at[0], at[1] + 0.2f, at[2]);
        uint32_t bed = 0;
        const bool aimed = aim_bed(bed);
        script_check(aimed && !bed_is_mine(bed), "it stands at a bed the host has made");
        g_want_pick = true;
    }, nullptr, nullptr});
    s.push_back({0.5f, [] {
        uint32_t bed = 0;
        script_check(aim_bed(bed) && bed_is_mine(bed), "E makes it its own");
        for (int k = 0; k < 3; ++k) g_night.stood[k] = g_feet[k];
        g_surv.damage(6.0f);
        g_night.health = g_surv.health();
        g_night.was = g_clock.seconds();
        const std::string why = sleep_refusal(bed);
        script_check(why.empty(), "... at " + std::to_string(g_clock.hour()) + " h it can be slept in " + why);
        // On a bad line the answer is the last to come: the night has begun to pass by then, and
        // the clock gone to morning.
        if (g_session.keep_flags.find("--net-rough") != std::string::npos) g_link.lose = [](const sv::Answer& a) { return a.ask == sv::Ask::Sleep && !morning_already(); };
        g_want_pick = true;
    }, nullptr, nullptr});
    s.push_back({12.0f, nullptr, [] { g_night.lay = g_night.lay || abed(); g_night.dark = g_night.dark || g_sleep.dark > 0.99f; }, [] { return g_night.dark && !sleeping() && !abed(); }});
    s.push_back({0.5f, [] {
        char b[220];
        std::snprintf(b, sizeof b, "E again and it lies down; the night goes, %.1f h to %.1f, and it is up where it stood, health %.1f to %.1f", std::fmod(g_night.was / 3600.0, 24.0), double(g_clock.hour()),
                      double(g_night.health), double(g_surv.health()));
        script_check(g_night.lay && g_night.dark && g_clock.hour() > 5.9f && g_clock.hour() < 9.0f && g_clock.seconds() > g_night.was && g_surv.health() == g_surv.max_health() && !g_paused &&
                         std::hypot(g_feet[0] - g_night.stood[0], g_feet[2] - g_night.stood[2]) < 0.3f, b);
        g_link.lose = nullptr;
        script_mark("slept");
    }, nullptr, nullptr});
}
void script_company_host(std::vector<ScriptStep>& s) {
    static float hit[3], home[3];
    script_shares(s, true);
    s.push_back({240.0f, nullptr, nullptr, [] { return script_there("hit_me"); }});
    // Two metres from them, looking at them.
    s.push_back({0.8f, [] {
        script_placed("hit_me", hit);
        for (int k = 0; k < 3; ++k) home[k] = g_feet[k];
        float at[3] = {hit[0] + 1.7f, 0.0f, hit[2]};
        at[1] = g_world.ground_below(at[0], at[2], hit[1] + 2.0f) + 0.05f;
        g_physics.place_character(at[0], at[1], at[2]);
        g_feed.let_jump(g_me.id);
    }, nullptr, nullptr});
    auto aim = [] { script_look_at(hit[0], hit[1] + 1.1f, hit[2]); };
    s.push_back({0.3f, [aim] { script_check(script_on_map("Friend"), "the guest is on its map"); script_hold("stone_axe"); g_surv.rest(); aim(); }, nullptr, nullptr});
    for (int i = 0; i < 2; ++i) s.push_back({1.3f, [aim] {
        aim();
        const float d = g_joined.empty() ? 99.0f : std::hypot(g_joined[0]->feet[0] - g_feet[0], g_joined[0]->feet[2] - g_feet[2]);
        script_check(d < g_items[g_items.find("stone_axe")].tool.reach_m, "strikes at them with an axe, " + std::to_string(d) + " m off");
        g_want_chop = true;
    }, nullptr, nullptr});
    s.push_back({0.5f, [aim] { script_hold("spear"); g_surv.rest(); aim(); }, nullptr, nullptr});
    s.push_back({1.5f, [aim] { aim(); g_want_quick = true; }, nullptr, nullptr});
    s.push_back({1.5f, [] {
        // An arrow by the same road, through where they stand.
        const float from[3] = {hit[0] + 1.6f, hit[1] + 1.2f, hit[2]}, v[3] = {-30.0f, 0.0f, 0.0f};
        const uint32_t id = g_world.drops().throw_point("arrow", from, from, v, g_clock.seconds());
        g_world.drops().set_thrower(id, g_me.id);
        script_check(id != 0, "and with a spear and an arrow");
    }, nullptr, nullptr});
    s.push_back({0.2f, [] { point_out(g_spawn.x + 31.5f, g_spawn.z - 12.25f); script_mark("hit_done"); }, nullptr, nullptr});
    s.push_back({30.0f, nullptr, [] { script_pings(); }, [] { return script_there("pointed"); }});
    s.push_back({0.4f, nullptr, nullptr, nullptr});
    s.push_back({0.1f, [] {
        script_check(g_night.pings == 1 && std::fabs(g_night.ping[0] - (g_spawn.x - 20.0f)) < 0.01f, "sees what the guest points out");
        script_check(g_host.friends().empty(), "who has turned himself off its map since");
        // A bed under a roof, by a fire, and it is late.
        float at[3] = {hit[0], 0.0f, hit[2] + 6.0f};
        at[1] = g_world.ground_below(at[0], at[2], hit[1] + 4.0f);
        script_bed_at(at);
        g_clock.set((std::floor(g_clock.seconds() / 86400.0) + 1.0) * 86400.0 - 2.0 * 3600.0);
        g_renderer.set_time_of_day(g_clock.hour());
        g_night.was = g_clock.seconds();
        g_night.stood[0] = g_feet[0];
        g_night.stood[1] = g_feet[2];
        script_place("bed_at", at);
    }, nullptr, nullptr});
    s.push_back({1.5f, nullptr, nullptr, nullptr});
    // Up, and walking about, all through it.
    s.push_back({40.0f, [] { script_mark("bed_up"); g_camera.yaw = 1.5707963f; g_script_ahead = 0.3f; }, [] {
        if (g_people.all().empty()) return;
        const sv::Person& p = g_people.all()[0];
        if (p.act == sv::Act::Abed && !g_night.lay) { g_night.lay = true; script_look_at(p.at[0], p.at[1], p.at[2]); script_still("host_sees_abed.bmp"); g_camera.yaw = 1.5707963f; }
        g_night.dark = g_night.dark || sleeping() || feet_held();
    }, [] { return script_there("slept"); }});
    s.push_back({0.1f, [] {
        g_script_ahead = 0.0f;
        char b[200];
        std::snprintf(b, sizeof b, "sees them lie in it, and the night go by, %.1f h to %.1f, up and walking all the while: %.1f m", std::fmod(g_night.was / 3600.0, 24.0), double(g_clock.hour()),
                      double(std::hypot(g_feet[0] - g_night.stood[0], g_feet[2] - g_night.stood[1])));
        script_check(g_night.lay && !g_night.dark && g_clock.hour() > 5.9f && g_clock.hour() < 9.0f && std::hypot(g_feet[0] - g_night.stood[0], g_feet[2] - g_night.stood[1]) > 1.0f, b);
    }, nullptr, nullptr});
}

// --- a ship, and both of them aboard ----------------------------------------------------
// The guest launches her, takes the tiller and sails; the host climbs aboard and stands on her
// deck; then they change places. She is struck, given back, and lies there for the comparison.
struct ScriptSail {
    uint32_t ship = 0;
    float from[2] = {0, 0}, spot[3] = {0, 0, 0}, drift = 0.0f, stride = 0.0f, other = 0.0f, was[3] = {0, 0, 0}, lurch = 0.0f, fast = 0.0f, health = 0.0f;
    bool  spotted = false, any = false, seen = false;
    double t = 0.0;
} g_sail;
// From here on: how still this one is on her deck, how evenly she goes under it, and where
// on her the other is seen.
void script_aboard_from() {
    const uint32_t ship = g_sail.ship;
    g_sail = ScriptSail();
    g_sail.ship = ship;
    if (const engine::build::Raft* r = g_rafts.find(ship)) { g_sail.from[0] = r->pos[0]; g_sail.from[1] = r->pos[2]; g_sail.health = r->health; }
}
void script_aboard() {
    ScriptSail& Q = g_sail;
    const engine::build::Raft* r = g_rafts.find(Q.ship);
    if (!r) return;
    const double t = double(g_rafts.stepped);
    if (t <= Q.t) return;
    const float v = Q.any ? std::hypot(r->pos[0] - Q.was[0], r->pos[2] - Q.was[1]) / float(t - Q.t) : 0.0f;
    if (Q.any && Q.was[2] >= 0.0f) Q.lurch = (std::max)(Q.lurch, std::fabs(v - Q.was[2]));
    Q.fast = (std::max)(Q.fast, v);
    Q.was[0] = r->pos[0]; Q.was[1] = r->pos[2]; Q.was[2] = Q.any ? v : -1.0f;
    // Frame by frame, so that one that fails has what was seen of it: build/join_test/sail_<who>.txt.
    static FILE* out = nullptr;
    if (!out && (out = std::fopen((g_script_dir + (g_guest ? "/sail_guest.txt" : "/sail_host.txt")).c_str(), "w")) != nullptr)
        std::fprintf(out, "t dt v x z told told_x told_z owed_x owed_z paid_x paid_z vel_x vel_z ladder helm word drawn_at said gap cut now\n");
    if (out) {
        sv::Tracks::Seen w;
        const bool word = vessel_told(Q.ship, w);
        std::fprintf(out, "%.4f %.4f %.2f %.3f %.3f %d %.3f %.3f %.3f %.3f %.3f %.3f %.2f %.2f %d %d %d %.4f %.4f %.4f %d %.4f\n", t, t - Q.t, double(v), double(r->pos[0]), double(r->pos[2]),
                     r->told ? 1 : 0, double(r->told_at[0]), double(r->told_at[1]), double(r->owed[0]), double(r->owed[1]), double(r->paid[0]), double(r->paid[1]), double(r->vel[0]), double(r->vel[1]),
                     r->ladder, r->helm, word ? 1 : 0, w.at, w.said, double(w.gap), w.cut ? 1 : 0, host_moment());
        std::fflush(out);
    }
    Q.any = true;
    Q.t = t;
    if (g_me.deck == Q.ship) {
        if (!Q.spotted) { Q.spotted = true; for (int k = 0; k < 3; ++k) Q.spot[k] = g_me.deck_at[k]; }
        Q.drift = (std::max)(Q.drift, std::hypot(g_me.deck_at[0] - Q.spot[0], g_me.deck_at[2] - Q.spot[2]));
        Q.stride = (std::max)(Q.stride, g_char_speed);
    } else if (Q.spotted) Q.drift = 1.0e3f;
    for (const sv::Person& p : drawn_people()) {
        if (p.id == g_me.id || p.on != Q.ship) continue;
        float m[3];
        g_rafts.to_local(*r, p.at, m);
        static float first[3];
        if (!Q.seen) for (int k = 0; k < 3; ++k) first[k] = m[k];
        Q.seen = true;
        Q.other = (std::max)(Q.other, std::hypot(m[0] - first[0], m[2] - first[2]));
    }
}
void script_aboard_check(const char* how, float least) {
    const ScriptSail& Q = g_sail;
    const engine::build::Raft* r = g_rafts.find(Q.ship);
    const float d = r ? std::hypot(r->pos[0] - Q.from[0], r->pos[2] - Q.from[1]) : 0.0f;
    char b[260];
    std::snprintf(b, sizeof b, "%s: she goes %.1f m at up to %.1f m/s, lurching by %.2f m/s at most from one frame to the next; it keeps its place on her to %.3f m, at a stride of %.2f m/s, and sees the other on theirs to %.3f m",
                  how, double(d), double(Q.fast), double(Q.lurch), double(Q.drift), double(Q.stride), double(Q.other));
    script_check(d > least && Q.lurch < 1.0f && Q.spotted && Q.drift < 0.2f && Q.stride < 0.4f && Q.seen && Q.other < 0.2f, b);
}
void script_aboard_still(const std::string& name) {
    const engine::build::Raft* r = g_rafts.find(g_sail.ship);
    if (!r) return;
    const float yaw = g_camera.yaw, pitch = g_camera.pitch, far_off = g_cam_dist;
    // From off her quarter, over the water, both of them in it.
    const float at[3] = {5.5f, 3.2f, -8.5f}, on[3] = {0.0f, 1.3f, -2.5f};
    float w[3], q[3];
    g_rafts.to_world(*r, at, w);
    g_rafts.to_world(*r, on, q);
    const float keep[3] = {g_camera.x, g_camera.y, g_camera.z};
    g_camera.x = w[0]; g_camera.y = (std::max)(w[1], raft_sea_level() + 2.0f); g_camera.z = w[2];
    g_camera.yaw = std::atan2(q[0] - g_camera.x, q[2] - g_camera.z);
    g_camera.pitch = std::atan2(q[1] - g_camera.y, std::hypot(q[0] - g_camera.x, q[2] - g_camera.z));
    script_still(name);
    g_camera.x = keep[0]; g_camera.y = keep[1]; g_camera.z = keep[2];
    g_camera.yaw = yaw; g_camera.pitch = pitch; g_cam_dist = far_off;
}
void script_at_ship() {
    const engine::build::Raft* r = g_rafts.find(g_sail.ship);
    if (r) script_look_at(r->pos[0], r->pos[1] + 0.4f, r->pos[2]);
}
void script_jumps(std::vector<ScriptStep>& s, const std::string& jump);
// The last chest put up, 0 none.
uint32_t script_chest() {
    uint32_t id = 0;
    for (const engine::build::Placed& q : g_structures.pieces()) if (g_pieces[int(q.type)].stores()) id = (std::max)(id, q.id);
    return id;
}
// ONE CHEST, and both of them at it: the guest has it open, the host is told so and sees its
// lid up; shut, it is the host's.
void script_shares(std::vector<ScriptStep>& s, bool host) {
    static const auto up = [] { const auto it = g_lids_drawn.find(script_chest()); return it != g_lids_drawn.end() && it->second.now > 1.0f; };
    if (host) {
        static float by[3];
        s.push_back({240.0f, nullptr, nullptr, [] { return script_there("chest_want"); }});
        s.push_back({0.8f, [] {
            script_placed("chest_want", by);
            float to[3] = {by[0] + 3.0f, 0.0f, by[2]};
            to[1] = g_world.ground_below(to[0], to[2], by[1] + 2.0f) + 0.05f;
            g_physics.place_character(to[0], to[1], to[2]);
            g_feed.let_jump(g_me.id);
        }, nullptr, nullptr});
        s.push_back({60.0f, [] {
            const float q[4] = {0, 0, 0, 1};
            float at[3] = {by[0] + 1.5f, 0.0f, by[2] + 0.5f};
            at[1] = g_world.ground_below(at[0], at[2], g_feet[1] + 4.0f);
            g_structures.place(g_pieces.find("chest"), at, q, g_clock.seconds());
            build_world_changed();
            script_mark("chest_up");
        }, nullptr, [] { return script_there("chest_open"); }});
        s.push_back({1.5f, [] { open_chest(script_chest()); }, nullptr, nullptr});
        s.push_back({30.0f, [] {
            script_check(!chest_open() && up(), "a chest the guest has open is not the host's to open, and its lid is up here");
            script_mark("chest_tried");
        }, nullptr, [] { return script_there("chest_shut"); }});
        s.push_back({5.0f, [] { open_chest(script_chest()); }, nullptr, [] { return chest_open() != nullptr; }});
        s.push_back({0.5f, [] { script_check(chest_open() != nullptr, "shut, it is"); if (g_ui.ready()) g_ui.run("inventory.close()"); leave_chest(); }, nullptr, nullptr});
        return;
    }
    s.push_back({60.0f, [] { script_place("chest_want", g_feet); }, nullptr, [] { return script_there("chest_up") && script_chest() != 0; }});
    s.push_back({5.0f, [] { open_chest(script_chest()); }, nullptr, [] { return chest_open() && up(); }});
    s.push_back({30.0f, [] { script_check(chest_open() && up(), "it opens the chest the host put up, and the lid goes up"); script_mark("chest_open"); }, nullptr, [] { return script_there("chest_tried"); }});
    s.push_back({1.0f, [] { script_check(chest_open() != nullptr, "and still has it"); g_ui.run("inventory.close()"); leave_chest(); }, nullptr, nullptr});
    s.push_back({0.1f, [] { script_mark("chest_shut"); }, nullptr, nullptr});
}
// The nearest water with room to sail in: where a swimmer's feet are.
bool script_open_water(float sea[3]) {
    const engine::SeedGround& G = g_world.ground();
    const float lvl = raft_sea_level();
    for (float r = 60.0f; r < 3000.0f; r += 30.0f)
        for (int i = 0; i < 24; ++i) {
            const float a = 0.2618f * float(i), x = g_spawn.x + r * std::cos(a), z = g_spawn.z + r * std::sin(a);
            bool open = true;
            for (float q = 0.0f; q <= 120.0f && open; q += 20.0f)
                for (int k = 0; k < 12 && open; ++k) open = G.height(x + q * std::cos(0.5236f * float(k)), z + q * std::sin(0.5236f * float(k))) < lvl - 2.5f;
            if (open) { sea[0] = x; sea[1] = lvl - 1.2f; sea[2] = z; return true; }
        }
    return false;
}
void script_sails(std::vector<ScriptStep>& s) {
    static float sea[3];
    s.push_back({0.1f, [] {
        const bool found = script_open_water(sea);
        script_check(found, "there is open water, " + std::to_string(int(std::hypot(sea[0] - g_spawn.x, sea[2] - g_spawn.z))) + " m off");
        for (int k = 0; k < 3; ++k) g_snap_feet[k] = sea[k];
        script_place("sea", sea);
    }, nullptr, nullptr});
    script_jumps(s, "_sea");
    s.push_back({30.0f, nullptr, nullptr, [] { return script_there("bench_up"); }});
    s.push_back({1.0f, [] {
        script_hold("hammer");
        g_surv.give(g_items.find("wood"), 3);
        g_sail.health = float(g_surv.inventory().count_of(g_items.find("wood")));
        build_refresh_menu();
        build_select("holkas");
        g_build_turn = 4;                // broadside on
        script_look_at(sea[0], raft_sea_level(), sea[2] + 6.0f);
    }, nullptr, nullptr});
    s.push_back({8.0f, [] { g_raft_launched = 0; g_want_build = true; }, nullptr, [] { return g_raft_launched && g_rafts.find(g_raft_launched); }});
    s.push_back({0.5f, [] {
        g_sail.ship = g_raft_launched;
        const int paid = int(g_sail.health) - g_surv.inventory().count_of(g_items.find("wood"));
        script_check(g_rafts.list().size() == 1 && g_rafts.find(g_sail.ship) && paid == 1, "it launches a ship, for " + std::to_string(paid) + " wood " + g_ghost.why);
        script_hold("stone_axe");
        script_at_ship();
    }, script_at_ship, nullptr});
    // Swims up to her.
    s.push_back({12.0f, [] { g_script_ahead = 1.0f; }, script_at_ship, [] {
        const float body[3] = {g_feet[0], g_feet[1] + 0.8f, g_feet[2]};
        return g_rafts.find(g_sail.ship) && g_rafts.hull_distance(*g_rafts.find(g_sail.ship), body) < 0.9f;
    }});
    s.push_back({0.3f, [] { g_script_ahead = 0.0f; }, script_at_ship, nullptr});
    s.push_back({8.0f, [] {
        script_at_ship();
        update_prompt();
        script_check(g_prompt.find("[E] Take the tiller") == 0, "it can take her tiller: " + g_prompt);
        g_want_pick = true;
    }, nullptr, [] { return raft_aboard() != nullptr; }});
    s.push_back({30.0f, [] { script_check(raft_aboard() && g_physics.character_held(), "and does"); script_mark("launched"); }, nullptr, [] { return script_there("aboard"); }});
    // Out over the water with the host on her deck: by the oars, then under sail.
    s.push_back({1.5f, [] { g_rafts.step_ladder(1); }, nullptr, nullptr});
    s.push_back({6.0f, [] { script_aboard_from(); script_mark("sails"); }, script_aboard, nullptr});
    s.push_back({5.0f, [] { g_rafts.step_ladder(3); }, script_aboard, nullptr});
    s.push_back({0.1f, [] { script_aboard_check("at the tiller", 15.0f); script_aboard_still("guest_steers.bmp"); }, nullptr, nullptr});
    // She strikes something: seen here, and what it does to her said by the host.
    s.push_back({3.0f, [] {
        const engine::build::Raft& r = *g_rafts.find(g_sail.ship);
        g_sail.health = r.health;
        engine::build::Rafts::Ram rm;
        rm.id = r.id;
        rm.speed = g_rafts.def(r).vessel.ram_safe_ms + 1.0f;
        for (int k = 0; k < 3; ++k) rm.at[k] = r.pos[k];
        g_rafts.rams().push_back(rm);
    }, nullptr, [] { return g_rafts.find(g_sail.ship) && g_rafts.find(g_sail.ship)->health < g_sail.health; }});
    s.push_back({30.0f, [] {
        const engine::build::Raft& r = *g_rafts.find(g_sail.ship);
        const float want = g_sail.health - g_rafts.def(r).vessel.ram_damage;
        script_check(std::fabs(r.health - want) < 0.01f, "she strikes land: " + std::to_string(int(g_sail.health)) + " to " + std::to_string(int(r.health)));
    }, nullptr, [] { return script_there("host_rode"); }});
    // Up from the tiller, on her deck, for the other to have it. Not before what a still costs
    // a game is made good.
    s.push_back({4.0f, nullptr, nullptr, nullptr});
    s.push_back({30.0f, [] { raft_stand(); script_mark("helm_free"); }, nullptr, [] { return script_there("host_steers"); }});
    // Out of their way, on foot, as she goes; and the change of hands felt under it.
    s.push_back({0.25f, [] { script_aboard_from(); g_camera.yaw = g_rafts.find(g_sail.ship)->yaw; g_camera.pitch = 0.0f; g_script_ahead = 1.0f; }, script_aboard, nullptr});
    s.push_back({1.0f, [] { g_script_ahead = 0.0f; }, script_aboard, nullptr});
    s.push_back({12.0f, [] {
        const float lurch = g_sail.lurch;
        char b[120];
        std::snprintf(b, sizeof b, "it stands up on her deck and walks %.2f m along it; the host takes the tiller, and she lurches by %.2f m/s", double(g_sail.drift), double(lurch));
        script_check(!raft_aboard() && g_me.deck == g_sail.ship && g_sail.drift > 0.3f && lurch < 1.0f, b);
        script_aboard_from();
    }, script_aboard, [] { return script_there("host_sailed"); }});
    s.push_back({0.1f, [] { script_aboard_check("as a passenger", 8.0f); script_aboard_still("guest_rides.bmp"); script_mark("rode"); }, nullptr, nullptr});
    s.push_back({30.0f, nullptr, nullptr, [] { return script_there("host_home"); }});
    s.push_back({0.1f, [] { g_snap_feet[0] = g_spawn.x; g_snap_feet[1] = g_spawn.ground + 0.5f; g_snap_feet[2] = g_spawn.z; }, nullptr, nullptr});
    script_jumps(s, "_home");
}
void script_lets_jump_once(std::vector<ScriptStep>& s, const std::string& jump) {
    s.push_back({120.0f, nullptr, nullptr, [jump] { return script_there(("jump" + jump).c_str()); }});
    s.push_back({0.1f, [jump] {
        float at[3];
        if (script_placed(("jump" + jump).c_str(), at) && !g_joined.empty()) g_feed.let_jump(g_joined[0]->id, at);
        script_mark(("jump_ok" + jump).c_str());
    }, nullptr, nullptr});
}
void script_sails_host(std::vector<ScriptStep>& s) {
    static float sea[3];
    s.push_back({120.0f, nullptr, nullptr, [] { return script_there("sea"); }});
    script_lets_jump_once(s, "_sea");
    s.push_back({30.0f, [] {
        script_placed("sea", sea);
        const float q[4] = {0, 0, 0, 1}, at[3] = {sea[0] - 6.0f, raft_sea_level() - 0.6f, sea[2]};
        g_structures.place(g_pieces.find("workbench"), at, q, g_clock.seconds());
        build_world_changed();
        g_physics.place_character(sea[0] - 3.0f, sea[1], sea[2] - 1.0f);
        g_feed.let_jump(g_me.id);
        g_surv.rest();
        script_mark("bench_up");
    }, [] { g_surv.rest(); }, [] { return script_there("launched"); }});
    // Up out of the water, by E, as she lies there with the guest at the tiller.
    s.push_back({0.5f, [] {
        script_check(g_rafts.list().size() == 1 && g_rafts.list()[0].helm > 1, "a ship lies there, with the guest at the tiller");
        if (g_rafts.list().empty()) return;
        const engine::build::Raft& r = g_rafts.list()[0];
        g_sail.ship = r.id;
        g_physics.place_character(r.pos[0] - 1.0f, sea[1], r.pos[2] - 3.0f);
        g_feed.let_jump(g_me.id);
        script_at_ship();
    }, script_at_ship, nullptr});
    s.push_back({5.0f, [] {
        script_at_ship();
        update_prompt();
        script_check(g_prompt.find("[E] Climb aboard") == 0, "it can climb aboard: " + g_prompt);
        g_want_pick = true;
    }, nullptr, [] { return g_me.deck == g_sail.ship && g_physics.character_supported(); }});
    s.push_back({30.0f, [] { script_check(g_me.deck == g_sail.ship, "and stands on her deck"); script_mark("aboard"); }, nullptr, [] { return script_there("sails"); }});
    s.push_back({0.8f, nullptr, nullptr, nullptr});
    s.push_back({9.0f, script_aboard_from, script_aboard, nullptr});
    s.push_back({30.0f, [] { script_aboard_check("as a passenger", 12.0f); script_aboard_still("host_rides.bmp"); script_mark("host_rode"); }, nullptr, [] { return script_there("helm_free"); }});
    s.push_back({6.0f, nullptr, [] {
        script_aboard();
        if (g_rafts.find(g_sail.ship)->helm == 0 && !raft_aboard()) raft_take_helm(g_sail.ship);
    }, [] { return raft_aboard() != nullptr; }});
    s.push_back({1.5f, [] { script_check(raft_aboard() != nullptr, "given back, she is the host's to steer"); g_rafts.step_ladder(1); script_mark("host_steers"); }, script_aboard, nullptr});
    s.push_back({6.0f, script_aboard_from, script_aboard, nullptr});
    s.push_back({30.0f, [] { script_aboard_check("at the tiller", 8.0f); script_mark("host_sailed"); script_aboard_still("host_steers.bmp"); }, nullptr, [] { return script_there("rode"); }});
    s.push_back({0.1f, [] {
        raft_stand();
        g_snap_feet[0] = g_spawn.x; g_snap_feet[1] = g_spawn.ground + 0.5f; g_snap_feet[2] = g_spawn.z;
        g_snap_walk_frames = 60;
        g_feed.let_jump(g_me.id);
    }, nullptr, nullptr});
    s.push_back({60.0f, nullptr, nullptr, [] { return g_snap_walk_frames < 0 && !loading_blocks() && g_run.t > 1.0f; }});
    s.push_back({0.1f, [] { g_me.deck = 0; g_feed.let_jump(g_me.id); script_mark("host_home"); }, nullptr, nullptr});
    script_lets_jump_once(s, "_home");
}

// --- felled logs (logs.h) -----------------------------------------------------------------
// The host lays one ashore and one in the sea. The guest runs into the first and swims into the
// second: it goes as he touches it, by his own machine, and where it ends both have it.
struct ScriptLogs {
    uint64_t key[2] = {0, 0};
    uint32_t tree = 0;
    std::vector<uint64_t> before;
    float down[3] = {0, 0, 0};
    // The guest's: when he was against it and when it gave, how far it went, and at most in a frame.
    float met = -1.0f, mine = -1.0f, gave = -1.0f, from[3] = {0, 0, 0}, last[3] = {0, 0, 0}, went = 0.0f, leap = 0.0f, leap_s = 0.0f, at = 0.0f, frame = 0.0f;
    bool  any = false;
    double said = 0.0;
} g_logs;
bool script_log_middle(uint64_t key, float m[3]) {
    engine::TreeFelling::Solid o;
    if (!g_felling.solid(key, o)) return false;
    for (int k = 0; k < 3; ++k) m[k] = 0.5f * (o.a[k] + o.b[k]);
    return true;
}
void script_turned(const float q[4], const float v[3], float out[3]) {
    const float u[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]), 2.0f * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * u[0] + q[1] * u[2] - q[2] * u[1];
    out[1] = v[1] + q[3] * u[1] + q[2] * u[0] - q[0] * u[2];
    out[2] = v[2] + q[3] * u[2] + q[0] * u[1] - q[1] * u[0];
}
// Along x, its middle there.
void script_lays(uint64_t key, float x, float y, float z) {
    engine::TreeFelling::Solid o;
    if (!g_felling.solid(key, o)) return;
    const float q[4] = {0.0f, 0.0f, -0.70710678f, 0.70710678f}, none[3] = {0, 0, 0};
    float len = 0.0f, from = 0.0f;
    for (int c = 0; c < 3; ++c) { len += (o.b[c] - o.a[c]) * (o.b[c] - o.a[c]); from += (o.a[c] - o.pos[c]) * (o.b[c] - o.a[c]); }
    len = std::sqrt((std::max)(1.0e-6f, len));
    const float p[3] = {x - from / len - 0.5f * len, y + o.r, z};
    g_felling.put_there(key, p, q, none, none);
}
void script_at_log(int which) {
    ScriptLogs& L = g_logs;
    const uint64_t key = L.key[which];
    float m[3], p[3], r[4];
    if (!script_log_middle(key, m)) return;
    script_look_at(m[0], m[1], m[2]);
    engine::TreeFelling::Solid o;
    if (!g_felling.solid(key, o) || !g_felling.drawn(key, p, r)) return;
    // Its middle as it is drawn: a half's own origin is metres off its end.
    const float back[4] = {-o.rot[0], -o.rot[1], -o.rot[2], o.rot[3]}, off[3] = {m[0] - o.pos[0], m[1] - o.pos[1], m[2] - o.pos[2]};
    float in[3], out[3];
    script_turned(back, off, in);
    script_turned(r, in, out);
    for (int k = 0; k < 3; ++k) p[k] += out[k];
    for (const engine::PhysicsWorld::Met& t : g_physics.met())
        if (t.pressed && t.body == o.body && L.met < 0.0f) { L.met = g_run.t; for (int k = 0; k < 3; ++k) L.from[k] = p[k]; }
    // A frame that took long is not a leap: at most is what it went past what four metres a second make.
    const float frame = g_run.t - L.at, took = (std::max)(frame, L.frame), leap = std::hypot(std::hypot(p[0] - L.last[0], p[1] - L.last[1]), p[2] - L.last[2]);
    if (L.any && took > 0.0f && leap - 4.0f * took > L.leap - 4.0f * L.leap_s) { L.leap = leap; L.leap_s = took; }
    L.at = g_run.t;
    L.frame = frame;                         // what is drawn goes by the frame before's
    for (int k = 0; k < 3; ++k) L.last[k] = p[k];
    L.any = true;
    if (L.met < 0.0f) return;
    if (L.mine < 0.0f && g_own_logs.ours(key)) L.mine = g_run.t;
    const float d = std::hypot(p[0] - L.from[0], p[2] - L.from[2]);
    if (d > 0.005f && L.gave < 0.0f) L.gave = g_run.t;
    L.went = (std::max)(L.went, d);
}
void script_pushes(std::vector<ScriptStep>& s, int which, const char* laid, const char* ended, const std::string& jump, float secs, float least) {
    s.push_back({120.0f, nullptr, nullptr, [laid] { return script_there(laid); }});
    s.push_back({0.1f, [which, laid] {
        float at[3];
        script_placed(laid, at);
        unsigned long long a = 0, b = 0;
        if (FILE* f = std::fopen((g_script_dir + "/log_keys").c_str(), "r")) { (void)std::fscanf(f, "%llu %llu", &a, &b); std::fclose(f); }
        g_logs = ScriptLogs();
        g_logs.key[0] = a; g_logs.key[1] = b;
        for (int k = 0; k < 3; ++k) g_snap_feet[k] = at[k];
        g_snap_feet[2] += which ? 4.0f : 3.2f;
        g_snap_feet[1] += which ? -1.2f : 0.3f;
    }, nullptr, nullptr});
    script_jumps(s, jump);
    s.push_back({1.0f, nullptr, [which] { script_at_log(which); }, nullptr});
    s.push_back({secs, [which] { g_logs.leap = g_logs.leap_s = 0.0f; g_logs.any = false; g_script_ahead = 1.0f; script_at_log(which); }, [which] {
        script_at_log(which);
        // Ashore, back and at it again: he is up on it before one knock has done much.
        if (!which) g_script_ahead = std::fmod(g_run.t, 2.2f) < 1.4f ? 1.0f : -1.0f;
    }, nullptr});
    s.push_back({0.1f, [which, least] {
        g_script_ahead = 0.0f;
        const ScriptLogs& L = g_logs;
        if (!which) { const float went[3] = {L.went, 0.0f, 0.0f}; script_place("log_went", went); }
        // Afloat he may only brush it at first, as a wave has them.
        char b[260];
        std::snprintf(b, sizeof b, "%s it is its own to move %.3f s after it is touched, gives after %.3f s and goes %.2f m, at most %.2f m in a frame past what 4 m/s make; %d of them its own to move",
                      which ? "swum into, a floating log:" : "run into, a log ashore:", double(L.met >= 0.0f && L.mine >= 0.0f ? L.mine - L.met : -1.0f), double(L.met >= 0.0f && L.gave >= 0.0f ? L.gave - L.met : -1.0f), double(L.went), double((std::max)(0.0f, L.leap - 4.0f * L.leap_s)), int(g_own_logs.held()));
        script_check(L.met >= 0.0f && L.mine >= 0.0f && L.mine - L.met < 0.06f && L.gave >= 0.0f && L.gave - L.met < (which ? 0.4f : 0.1f) && L.went > least && L.leap - 4.0f * L.leap_s < 0.12f, b);
        script_still(which ? "guest_swims_log.bmp" : "guest_pushes_log.bmp");
    }, nullptr, nullptr});
    // Left alone it is the host's again, and lies, or floats, where he has it. He may be up on it
    // by now, which is not leaving it alone.
    s.push_back({1.5f, [] { g_camera.yaw += 3.1415926f; g_script_ahead = 1.0f; }, nullptr, nullptr});
    s.push_back({0.1f, [] { g_script_ahead = 0.0f; }, nullptr, nullptr});
    s.push_back({20.0f, nullptr, nullptr, [] { return g_own_logs.held() == 0 && g_run.t > 2.0f; }});
    s.push_back({3.0f, nullptr, nullptr, nullptr});
    s.push_back({0.1f, [which, ended] {
        float m[3] = {0, 0, 0};
        script_check(script_log_middle(g_logs.key[which], m) && g_own_logs.held() == 0, "left alone it is the host's again");
        script_place(ended, m);
    }, nullptr, nullptr});
}
void script_logs(std::vector<ScriptStep>& s) {
    script_pushes(s, 0, "log_down", "log_ended", "_log", 8.0f, 0.05f);
    script_pushes(s, 1, "log_afloat", "log_floats", "_float", 5.0f, 0.5f);
    s.push_back({30.0f, nullptr, nullptr, [] { return script_there("log_agreed"); }});
    s.push_back({0.1f, [] { g_snap_feet[0] = g_spawn.x; g_snap_feet[1] = g_spawn.ground + 0.5f; g_snap_feet[2] = g_spawn.z; }, nullptr, nullptr});
    script_jumps(s, "_dry");
}
void script_logs_host(std::vector<ScriptStep>& s) {
    // A tree not too thick to push, in two halves.
    s.push_back({20.0f, [] {
        g_logs = ScriptLogs();
        g_felling.logs(g_logs.before);
        float best = 1.0e9f;
        for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
            float base[3], h = 0.0f, r = 0.0f;
            int hits = 0;
            const float d = std::hypot(k.x - g_spawn.x, k.z - g_spawn.z);
            if (d < 25.0f || d > 100.0f || d > best || !g_felling.tree_info(k.id, base, h, r, hits) || r < 0.17f || r > 0.27f || h < 9.0f) continue;
            best = d;
            g_logs.tree = k.id;
        }
        for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
            if (k.id != g_logs.tree) continue;
            float q[4];
            engine::tree_standing_rotation(k, q);
            const float lean[3] = {2.0f * (q[0] * q[1] - q[2] * q[3]), 0.0f, 2.0f * (q[1] * q[2] + q[0] * q[3])};
            g_felling.fell_toward(k.id, lean, false);
            break;
        }
    }, nullptr, [] {
        std::vector<uint64_t> all;
        g_felling.logs(all);
        engine::TreeFelling::Solid o;
        for (uint64_t k : all)
            if (std::find(g_logs.before.begin(), g_logs.before.end(), k) == g_logs.before.end() && g_felling.solid(k, o) && g_run.t > 6.0f) { g_logs.key[0] = k; return true; }
        return false;
    }});
    s.push_back({3.0f, [] {
        engine::TreeFelling::WoodShape w;
        w.piece = true;
        w.key = g_logs.key[0];
        g_felling.chop_wood(w, 0.0f, 1.0e6f);
    }, nullptr, nullptr});
    s.push_back({0.1f, [] {
        std::vector<uint64_t> all, now;
        g_felling.logs(all);
        engine::TreeFelling::Solid o;
        for (uint64_t k : all) if (std::find(g_logs.before.begin(), g_logs.before.end(), k) == g_logs.before.end() && g_felling.solid(k, o)) now.push_back(k);
        script_check(now.size() == 2, "a tree is down, in " + std::to_string(now.size()) + " halves");
        if (now.size() != 2) return;
        for (int i = 0; i < 2; ++i) g_logs.key[i] = now[i];
        // Level ground, with nothing standing on it.
        float flattest = 1.0e9f;
        for (float dx = -60.0f; dx <= 60.0f; dx += 4.0f)
            for (float dz = -60.0f; dz <= 60.0f; dz += 4.0f) {
                const float x = g_spawn.x + dx, z = g_spawn.z + dz, y = g_world.ground_below(x, z, g_world.ground().height(x, z) + 3.0f);
                float rough = std::hypot(dx, dz) < 8.0f ? 1.0f : 0.0f;
                for (int i = 0; i < 8; ++i)
                    for (float r : {3.0f, 6.0f}) rough = (std::max)(rough, std::fabs(g_world.ground_below(x + r * std::cos(0.7854f * float(i)), z + r * std::sin(0.7854f * float(i)), y + 3.0f) - y) / r);
                for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) if (std::hypot(t.x - x, t.z - z) < 7.0f) rough += 1.0f;
                for (const worldgen::RockInstance& t : g_world.rock_field().rocks()) if (std::hypot(t.x - x, t.z - z) < 6.0f + t.size) rough += 1.0f;
                for (const engine::build::Placed& p : g_structures.pieces()) if (std::hypot(p.pos[0] - x, p.pos[2] - z) < 8.0f) rough += 1.0f;
                for (uint64_t k : g_logs.before) { float m[3]; if (script_log_middle(k, m) && std::hypot(m[0] - x, m[2] - z) < 10.0f) rough += 1.0f; }
                if (y > g_world.ground().params().sea_level + 1.0f && rough < flattest) { flattest = rough; g_logs.down[0] = x; g_logs.down[1] = y; g_logs.down[2] = z; }
            }
        script_lays(g_logs.key[0], g_logs.down[0], g_logs.down[1] + 0.1f, g_logs.down[2]);
        if (FILE* f = std::fopen((g_script_dir + "/log_keys").c_str(), "w")) { std::fprintf(f, "%llu %llu", (unsigned long long)g_logs.key[0], (unsigned long long)g_logs.key[1]); std::fclose(f); }
    }, nullptr, nullptr});
    s.push_back({3.0f, nullptr, nullptr, nullptr});
    s.push_back({0.1f, [] { float m[3]; if (script_log_middle(g_logs.key[0], m)) script_place("log_down", m); }, nullptr, nullptr});
    script_lets_jump_once(s, "_log");
    // How far it goes from where it lay, at the most: knocked, it may well roll back.
    static float lay[3], most;
    s.push_back({120.0f, [] { most = 0.0f; script_log_middle(g_logs.key[0], lay); }, [] {
        float m[3];
        if (script_log_middle(g_logs.key[0], m)) most = (std::max)(most, std::hypot(m[0] - lay[0], m[2] - lay[2]));
    }, [] { return script_there("log_ended"); }});
    s.push_back({0.1f, [] {
        float g[3] = {0, 0, 0}, m[3] = {9, 9, 9}, his[3] = {0, 0, 0};
        script_placed("log_ended", g);
        script_placed("log_went", his);
        script_log_middle(g_logs.key[0], m);
        const float d = std::hypot(std::hypot(g[0] - m[0], g[1] - m[1]), g[2] - m[2]);
        char b[160];
        std::snprintf(b, sizeof b, "the log the guest pushed went %.2f m here too, of his %.2f, and lies %.3f m from where he has it; %d lent", double(most), double(his[0]), double(d), int(g_lent.lent()));
        script_check(d < 0.05f && most > 0.05f && most > his[0] - 0.05f && g_lent.lent() == 0, b);
        // The other in the sea, off to one side of where the ship went.
        float sea[3] = {0, 0, 0};
        if (!script_placed("sea", sea)) script_check(script_open_water(sea), "there is open water for the other");   // nobody has sailed
        const float lvl = raft_sea_level();
        script_lays(g_logs.key[1], sea[0] + 25.0f, lvl - 0.3f, sea[2] - 40.0f);
    }, nullptr, nullptr});
    s.push_back({4.0f, nullptr, nullptr, nullptr});
    s.push_back({0.1f, [] { float m[3]; if (script_log_middle(g_logs.key[1], m)) { m[1] = raft_sea_level(); script_place("log_afloat", m); } }, nullptr, nullptr});
    script_lets_jump_once(s, "_float");
    s.push_back({120.0f, nullptr, nullptr, [] { return script_there("log_floats"); }});
    s.push_back({0.1f, [] {
        float g[3] = {0, 0, 0}, m[3] = {9, 9, 9};
        script_placed("log_floats", g);
        script_log_middle(g_logs.key[1], m);
        const float d = std::hypot(g[0] - m[0], g[2] - m[2]);
        char b[160];
        std::snprintf(b, sizeof b, "the floating one is %.2f m from where the guest has it; %d lent", double(d), int(g_lent.lent()));
        script_check(d < 0.6f && g_lent.lent() == 0, b);
        script_mark("log_agreed");
        g_logs.from[0] = 1.0e9f;
        g_logs.from[1] = -1.0e9f;
    }, nullptr, nullptr});
    // It is the sea it lies on, and not her deck or the bed.
    s.push_back({5.0f, nullptr, [] {
        float m[3];
        if (!script_log_middle(g_logs.key[1], m)) return;
        g_logs.from[0] = (std::min)(g_logs.from[0], m[1] - raft_sea_level());
        g_logs.from[1] = (std::max)(g_logs.from[1], m[1] - raft_sea_level());
    }, nullptr});
    s.push_back({0.1f, [] {
        char b[160];
        std::snprintf(b, sizeof b, "and rides the sea, between %.2f and %.2f m over its level", double(g_logs.from[0]), double(g_logs.from[1]));
        script_check(g_logs.from[1] - g_logs.from[0] > 0.02f && g_logs.from[0] > -1.0f && g_logs.from[1] < 1.0f, b);
    }, nullptr, nullptr});
    script_lets_jump_once(s, "_dry");
}

// --- the story (story.h) ----------------------------------------------------------------
// The guest comes on the hermit's hut, far from the host, and it is there; the host joins him,
// and both talk to the old man at once, each hearing what is for them. The eagle comes to the
// guest, twice. Then a shrine, an offering and what answers it, which the host puts an end to,
// far off: the Gift is the guest's alone. In the whole script the host has had a pick by then, and
// hears of the copper too; in the story's alone he is sent away.
const engine::progress::SiteInfo* script_site(const char* kind) {
    const engine::progress::SiteInfo* best = nullptr;
    for (const engine::progress::SiteInfo& i : g_site_info)
        if (i.kind_name == kind && (!best || std::hypot(i.x - g_spawn.x, i.z - g_spawn.z) < std::hypot(best->x - g_spawn.x, best->z - g_spawn.z))) best = &i;
    return best;
}
const engine::mobs::Mob* script_mob(const char* kind) {
    const int k = g_creature_table.find(kind);
    for (const engine::mobs::Mob& m : g_creatures.live()) if (m.kind == k) return &m;
    return nullptr;
}
int script_marks(const std::string& label) {
    int n = 0;
    for (const engine::player::Survival::MapMark& m : g_surv.marks(g_world.ground().field_id())) n += m.label == label ? 1 : 0;
    return n;
}
bool script_noted(const std::string& key) {
    const engine::progress::WorldState::Value* v = g_surv.player_state(g_world.ground().field_id()).get(key);
    return v && (v->type != engine::progress::WorldState::Value::Bool || v->b);
}
int script_built(const std::string& piece) {
    int n = 0;
    for (const engine::build::Placed& p : g_structures.pieces()) n += g_pieces[p.type].id == piece ? 1 : 0;
    return n;
}
int script_has(const char* id) { return g_surv.inventory().count_of(g_items.find(id)); }
// Beside him, on the side away from his house, or a quarter round from there.
void script_by_hermit(float round) {
    const engine::mobs::Mob* m = script_mob("hermit");
    const engine::progress::SiteInfo* hut = script_site("hermit_hut");
    if (!m || !hut) return;
    const float a = std::atan2(m->pos[2] - hut->z, m->pos[0] - hut->x) + round;
    g_snap_feet[0] = m->pos[0] + 1.6f * std::cos(a);
    g_snap_feet[1] = m->pos[1] + 0.3f;
    g_snap_feet[2] = m->pos[2] + 1.6f * std::sin(a);
}
void script_faces(const char* kind) { if (const engine::mobs::Mob* m = script_mob(kind)) script_look_at(m->pos[0], m->pos[1] + 1.3f, m->pos[2]); }
// E, a line at a time, until it has all been said.
void script_reads(std::vector<ScriptStep>& s) {
    static double last = 0.0;
    s.push_back({30.0f, [] { last = 0.0; }, [] { if (wall_s() - last > 0.25) { last = wall_s(); g_want_pick = true; } }, [] { return !talk_open(); }});
}
void script_talks(std::vector<ScriptStep>& s, const char* conversation, const char* mine, const char* theirs) {
    const std::string convo = conversation, me = mine, them = theirs;
    s.push_back({1.0f, nullptr, [] { script_faces("hermit"); }, nullptr});
    s.push_back({8.0f, [] {
        script_faces("hermit");
        update_prompt();
        script_check(g_prompt.compare(0, 11, "[E] Talk to") == 0, "beside the hermit: " + g_prompt);
        g_want_pick = true;
    }, nullptr, [] { return talk_open(); }});
    s.push_back({60.0f, [me] { script_mark(me.c_str()); }, nullptr, [them] { return script_there(them.c_str()); }});
    s.push_back({0.5f, [convo] {
        script_check(talk_open() && g_talk.id == (g_surv.held("horn_pick") ? "hermit_copper" : convo), "both talk to him at once, and this one hears " + g_talk.id);
        script_still_ui(g_script + "_talks.bmp");
    }, nullptr, nullptr});
    script_reads(s);
}
void script_tells(std::vector<ScriptStep>& s) {
    s.push_back({0.1f, [] {
        const engine::progress::SiteInfo* hut = script_site("hermit_hut");
        script_check(hut != nullptr && g_my.said && g_surv.self() != 0, "the host has been told what this character knows");
        if (!hut) return;
        g_snap_feet[0] = hut->x + 14.0f; g_snap_feet[2] = hut->z;
        g_snap_feet[1] = g_world.ground_below(g_snap_feet[0], g_snap_feet[2], hut->y + 30.0f) + 0.3f;
        script_mark("story");
    }, nullptr, nullptr});
    script_jumps(s, "_hut");
    s.push_back({30.0f, nullptr, nullptr, [] { return script_mob("hermit") && script_marks("Stranger's hut") == 1; }});
    s.push_back({2.0f, [] {
        size_t built = 0;
        const engine::progress::SiteInfo* hut = script_site("hermit_hut");
        for (const engine::build::Placed& p : g_structures.pieces()) built += p.world && std::hypot(p.pos[0] - hut->x, p.pos[2] - hut->z) < 20.0f ? 1 : 0;
        char b[200];
        std::snprintf(b, sizeof b, "it comes on the hermit's hut, %.0f m from the host: %d pieces, himself, and a mark on its map", std::hypot(hut->x - g_spawn.x, hut->z - g_spawn.z), int(built));
        script_check(built > 10 && script_mob("hermit") && script_marks("Stranger's hut") == 1, b);
        g_surv.give(g_items.find("horn_pick"), 1);
        script_mark("hut_up");
    }, nullptr, nullptr});
    s.push_back({90.0f, nullptr, nullptr, [] { return script_there("host_at_hut"); }});
    s.push_back({0.1f, [] { script_by_hermit(0.0f); }, nullptr, nullptr});
    script_jumps(s, "_him");
    script_talks(s, "hermit_copper", "guest_talks", "host_talks");
    s.push_back({10.0f, nullptr, nullptr, [] { return script_noted("told.hermit") && script_marks("Copper") == 3; }});
    s.push_back({0.1f, [] {
        script_check(script_noted("told.hermit") && script_marks("Copper") == 3, "heard out, " + std::to_string(script_marks("Copper")) + " seams of copper are on its map, and it is remembered");
        g_surv.give(g_items.find("copper_ore"), 1);
    }, nullptr, nullptr});
    // With ore in hand he remembers, and the smith's camp goes up in the forest.
    s.push_back({1.0f, nullptr, [] { script_faces("hermit"); }, nullptr});
    s.push_back({8.0f, [] { g_want_pick = true; }, nullptr, [] { return talk_open(); }});
    s.push_back({0.1f, [] { script_check(g_talk.id == "hermit_memory", "shown a piece of ore he remembers: " + g_talk.id); }, nullptr, nullptr});
    script_reads(s);
    s.push_back({20.0f, nullptr, nullptr, [] { return script_marks("Camp of pale stone") == 1 && script_built("cage_door_bar") > 0; }});
    s.push_back({0.1f, [] {
        script_check(script_marks("Camp of pale stone") == 1 && script_built("cage_door_bar") > 0, "a camp is on its map, and a cage stands in it of " + std::to_string(script_built("cage_door_bar")) + " bars at the door");
        script_mark("guest_talked");
    }, nullptr, nullptr});
    // THE EAGLE, who has been waiting.
    for (const char* visit : {"first_morning", "hermit", "copper", "rested"}) {
        const std::string v = visit;
        if (v != "first_morning" && !script_part("company")) continue;   // no night has been slept, and one is enough
        s.push_back({120.0f, [] { g_script_eagle = true; }, [] { g_surv.rest(); }, [] { return guide_can_listen(); }});
        s.push_back({3.0f, [v] {
            script_check(g_guide.visit_id() == v, "the eagle is down beside it, with " + g_guide.visit_id());
            script_look_at(g_guide.pos()[0], g_guide.pos()[1] + 0.6f, g_guide.pos()[2]);
            script_still_ui("guest_eagle.bmp");
            g_want_pick = true;
        }, nullptr, [] { return talk_open(); }});
        script_reads(s);
        s.push_back({10.0f, nullptr, nullptr, [v] { return script_noted("guide.done." + v); }});
        s.push_back({0.1f, [v] {
            script_check(script_noted("guide.done." + v) && !script_noted("guide.pending." + v) && (v != "rested" || script_marks("Satyr shrine") == 1),
                         v == "rested" ? "having slept a night, it is shown the shrine" : "and has been heard");
        }, nullptr, nullptr});
    }
    // THE SHRINE.
    s.push_back({0.1f, [] {
        g_script_eagle = false;
        const engine::progress::SiteInfo* at = script_site("satyr_shrine");
        g_surv.give(g_items.find("satyr_offering"), 1);
        g_snap_feet[0] = at->x - 3.0f; g_snap_feet[2] = at->z;
        g_snap_feet[1] = g_world.ground_below(g_snap_feet[0], g_snap_feet[2], at->y + 20.0f) + 0.3f;
    }, nullptr, nullptr});
    script_jumps(s, "_shrine");
    s.push_back({10.0f, [] {
        g_camera.pitch = 0.3f;
        update_prompt();
        script_check(g_prompt.find("Make an offering") != std::string::npos, "at the shrine: " + g_prompt);
        g_want_pick = true;
    }, [] { g_surv.rest(); }, [] { return script_mob("satyr_lord") != nullptr; }});
    s.push_back({1.0f, nullptr, [] { script_faces("satyr_lord"); g_surv.rest(); }, nullptr});
    s.push_back({0.1f, [] {
        script_check(script_mob("satyr_lord") && script_has("satyr_offering") == 0, "the offering is gone from its bag, and somebody has answered");
        script_faces("satyr_lord");
        script_still("guest_boss.bmp");
        script_mark("boss_up");
    }, nullptr, nullptr});
    s.push_back({30.0f, nullptr, [] { g_surv.rest(); }, [] { return script_has("naiads_breath") > 0 && script_has("satyr_horns") > 0 && !script_mob("satyr_lord"); }});
    s.push_back({0.1f, [] {
        script_check(script_has("naiads_breath") == 1 && script_has("satyr_horns") == 1 && g_surv.has_capability("dive") && !script_mob("satyr_lord"),
                     "he is dead, and it has the Gift and the trophy, one of each");
        script_mark("gifted");
        for (const engine::player::Survival::MapMark& m : g_surv.marks(g_world.ground().field_id()))
            if (m.label == "Camp of pale stone") { g_snap_feet[0] = m.pos[0] + 16.0f; g_snap_feet[2] = m.pos[2]; g_snap_feet[1] = g_world.ground_below(g_snap_feet[0], g_snap_feet[2], m.pos[1] + 30.0f) + 0.3f; }
    }, nullptr, nullptr});
    // THE SMITH. The host puts an end to his gaoler; the key is theirs who are by.
    script_jumps(s, "_camp");
    s.push_back({30.0f, nullptr, [] { g_surv.rest(); }, [] { return script_mob("hephaestus") && script_mob("cyclops_warden"); }});
    s.push_back({30.0f, [] { script_check(script_mob("hephaestus") && script_mob("cyclops_warden"), "at the camp, the smith and his warden"); script_mark("at_camp"); }, [] { g_surv.rest(); }, [] { return script_has("cage_key") == 1; }});
    s.push_back({0.1f, [] {
        script_check(script_has("cage_key") == 1, "the warden is dead, and it has the key");
        const engine::mobs::Mob* m = script_mob("hephaestus");
        float door[3] = {0, 0, 0};
        int n = 0;
        for (const engine::build::Placed& p : g_structures.pieces()) if (g_pieces[p.type].id == "cage_door_bar") { ++n; for (int k = 0; k < 3; ++k) door[k] += p.pos[k]; }
        if (!m || !n) return;
        const float dx = door[0] / float(n) - m->pos[0], dz = door[2] / float(n) - m->pos[2], l = (std::max)(0.1f, std::hypot(dx, dz)), out = (std::max)(l + 0.7f, 1.6f);
        g_snap_feet[0] = m->pos[0] + dx / l * out; g_snap_feet[2] = m->pos[2] + dz / l * out; g_snap_feet[1] = m->pos[1] + 0.4f;
    }, nullptr, nullptr});
    script_jumps(s, "_cage");
    s.push_back({1.0f, nullptr, [] { script_faces("hephaestus"); }, nullptr});
    s.push_back({8.0f, [] { script_faces("hephaestus"); script_still("guest_cage.bmp"); g_want_pick = true; }, nullptr, [] { return talk_open(); }});
    s.push_back({0.1f, [] { script_check(g_talk.id == "smith_freed", "through the bars: " + g_talk.id); }, nullptr, nullptr});
    script_reads(s);
    s.push_back({15.0f, nullptr, nullptr, [] { return script_has("hephaestus_tongs") == 1 && script_built("cage_door_bar") == 0; }});
    s.push_back({30.0f, [] {
        script_check(script_has("hephaestus_tongs") == 1 && script_has("cage_key") == 0 && script_built("cage_door_bar") == 0 && g_surv.has_capability("forge"),
                     "the cage is open, the key is spent, and it has his tongs, and with them the forge");
        script_mark("freed");
    }, nullptr, [] { return script_there("bench_at_camp"); }});
    // A furnace of its own making, and he comes to it when nobody is looking.
    s.push_back({3.0f, [] {
        sv::Request q = asking(sv::Ask::Place, 0);
        q.type = g_pieces.find("furnace");
        script_placed("bench_at_camp", q.point);
        q.point[0] += 1.6f;
        q.point[1] = g_world.ground_below(q.point[0], q.point[2], q.point[1] + 2.0f);
        for (int k = 0; k < 3; ++k) g_fight.at[k] = q.point[k];
        ask(q, [](const sv::Answer& a) { script_check(a.ok, std::string("puts up a furnace ") + sv::why_text(a.why)); });
        g_camera.yaw = std::atan2(g_feet[0] - q.point[0], g_feet[2] - q.point[2]);
        g_script_ahead = 1.0f;
    }, nullptr, nullptr});
    s.push_back({30.0f, [] { g_script_ahead = 0.0f; }, nullptr, [] {
        const engine::mobs::Mob* m = script_mob("hephaestus");
        return m && std::hypot(m->pos[0] - g_fight.at[0], m->pos[2] - g_fight.at[2]) < 3.5f;
    }});
    s.push_back({0.5f, [] {
        int n = 0;
        for (const engine::mobs::Mob& m : g_creatures.live()) n += m.kind == g_creature_table.find("hephaestus") ? 1 : 0;
        script_check(n == 1, "he has come to live by it, and there is one of him");
        script_mark("smith_moved");
        g_snap_feet[0] = g_spawn.x; g_snap_feet[1] = g_spawn.ground + 0.5f; g_snap_feet[2] = g_spawn.z;
    }, nullptr, nullptr});
    script_jumps(s, "_told");
}
void script_tells_host(std::vector<ScriptStep>& s) {
    auto puts = [&s] {
        s.push_back({0.1f, [] { g_snap_walk_frames = 60; g_feed.let_jump(g_me.id); }, nullptr, nullptr});
        s.push_back({60.0f, nullptr, nullptr, [] { return g_snap_walk_frames < 0 && !loading_blocks() && g_run.t > 1.0f; }});
        s.push_back({0.1f, [] { g_feed.let_jump(g_me.id); }, nullptr, nullptr});
    };
    s.push_back({120.0f, nullptr, nullptr, [] { return script_there("story"); }});
    script_lets_jump_once(s, "_hut");
    s.push_back({90.0f, nullptr, nullptr, [] { return script_there("hut_up"); }});
    s.push_back({0.1f, [] { script_check(script_mob("hermit") && script_marks("Stranger's hut") == 0, "the hermit's hut is up, and not on the host's map"); script_by_hermit(1.5707963f); }, nullptr, nullptr});
    puts();
    s.push_back({0.1f, [] { script_mark("host_at_hut"); }, nullptr, nullptr});
    script_lets_jump_once(s, "_him");
    script_talks(s, "hermit_rebuke", "host_talks", "guest_talks");
    s.push_back({0.1f, [] {
        const bool earned = g_surv.held("horn_pick");
        script_check(script_marks("Copper") == (earned ? 3 : 0) && script_noted("told.hermit") == earned, earned ? "it is told of the copper as well" : "sent away, it is told of no copper");
        g_snap_feet[0] = g_spawn.x; g_snap_feet[1] = g_spawn.ground + 0.5f; g_snap_feet[2] = g_spawn.z;
    }, nullptr, nullptr});
    puts();
    s.push_back({400.0f, nullptr, nullptr, [] { return script_there("jump_shrine"); }});
    script_lets_jump_once(s, "_shrine");
    s.push_back({90.0f, nullptr, nullptr, [] { return script_there("boss_up"); }});
    s.push_back({1.0f, [] {
        const engine::mobs::Mob* m = script_mob("satyr_lord");
        script_check(m != nullptr, "the offering has called the Satyr Lord");
        if (m) g_sim.die(m->id, g_me.id);
    }, nullptr, nullptr});
    s.push_back({60.0f, nullptr, nullptr, [] { return script_there("gifted"); }});
    s.push_back({0.1f, [] { script_check(!g_surv.held("naiads_breath") && g_progress.errors() == 0, "far from there, the host is given nothing; and the script has no error " + g_progress.last_error()); }, nullptr, nullptr});
    script_lets_jump_once(s, "_camp");
    s.push_back({60.0f, nullptr, nullptr, [] { return script_there("at_camp"); }});
    s.push_back({0.1f, [] {
        std::vector<uint32_t> his;
        const engine::mobs::Mob* smith = script_mob("hephaestus");
        for (const engine::mobs::Mob& m : g_creatures.live())
            if (smith && std::hypot(m.pos[0] - smith->pos[0], m.pos[2] - smith->pos[2]) < 60.0f && !g_creature_table.kinds[size_t(m.kind)].npc) his.push_back(m.id);
        for (uint32_t id : his) g_sim.die(id, g_me.id);
        script_check(his.size() >= 4, "ends the warden and his guards, " + std::to_string(his.size()) + " of them");
    }, nullptr, nullptr});
    script_lets_jump_once(s, "_cage");
    s.push_back({90.0f, nullptr, nullptr, [] { return script_there("freed"); }});
    s.push_back({0.1f, [] {
        script_check(script_built("cage_door_bar") == 0 && !g_surv.held("hephaestus_tongs"), "the cage is open here too, and the host has no tongs");
        const float* p = g_joined.empty() ? g_feet : g_joined[0]->feet;
        // Level ground near them, for a bench.
        float at[3] = {p[0], p[1], p[2]};
        for (int i = 0; i < 64; ++i) {
            const float a = 0.3927f * float(i), r = 5.0f + float(i / 16) * 2.0f, x = p[0] + r * std::cos(a), z = p[2] + r * std::sin(a), y = g_world.ground_below(x, z, p[1] + 4.0f);
            if (std::fabs(y - p[1]) > 1.0f || std::fabs(g_world.ground_below(x + 2.0f, z, y + 3.0f) - y) > 0.3f || std::fabs(g_world.ground_below(x, z + 1.5f, y + 3.0f) - y) > 0.3f || std::fabs(g_world.ground_below(x, z - 1.5f, y + 3.0f) - y) > 0.3f) continue;
            at[0] = x; at[1] = y; at[2] = z;
            break;
        }
        const float q[4] = {0, 0, 0, 1};
        g_structures.place(g_pieces.find("workbench"), at, q, g_clock.seconds());
        build_world_changed();
        script_place("bench_at_camp", at);
    }, nullptr, nullptr});
    s.push_back({90.0f, nullptr, nullptr, [] { return script_there("smith_moved"); }});
    script_lets_jump_once(s, "_told");
}

// --- what grows -----------------------------------------------------------------------
// The guest at a stone, a fallen branch and a sapling, put down beside each in turn: E on the
// first two, as the window has it, prompt and all, and the axe at the third. `far` is where the
// host has no plants of its own (forage.h), or it would prove nothing.
struct ScriptPlant {
    worldgen::ForageInstance f = {};
    bool found = false;
    int  had = 0, item = -1;
} g_plant;
// The host's: they are believed where they say they were put, until they are done with it.
void script_lets_jump(std::vector<ScriptStep>& s, const char* until) {
    const std::string end = until;
    s.push_back({180.0f, nullptr, [] {
        static int n = 0;
        float at[3];
        const std::string k = std::to_string(n);
        if (g_joined.empty() || !script_placed(("jump" + k).c_str(), at)) return;
        g_feed.let_jump(g_joined[0]->id, at);
        script_mark(("jump_ok" + k).c_str());
        ++n;
    }, [end] { return script_there(end.c_str()); }});
}
// The guest's: put down at g_snap_feet, once the host has been told to expect it.
void script_jumps(std::vector<ScriptStep>& s, const std::string& jump) {
    s.push_back({30.0f, [jump] { script_place(("jump" + jump).c_str(), g_snap_feet); }, nullptr, [jump] { return script_there(("jump_ok" + jump).c_str()); }});
    s.push_back({0.1f, [] { g_snap_walk_frames = 60; }, nullptr, nullptr});
    s.push_back({60.0f, nullptr, nullptr, [] { return g_snap_walk_frames < 0 && !loading_blocks() && g_run.t > 1.0f; }});
}
void script_forages(std::vector<ScriptStep>& s, bool far_off) {
    using Form = engine::Forage::Form;
    // Told apart over both visits: the host counts them all in one go.
    int n = far_off ? 3 : 0;
    const struct { Form form; const char* name; } kinds[] = {{Form::Stone, "a stone"}, {Form::Branch, "a fallen branch"}, {Form::Sapling, "a sapling"}};
    for (const auto& K : kinds) {
        const Form form = K.form;
        const std::string name = K.name, jump = std::to_string(n++);
        s.push_back({0.1f, [=] {
            const engine::Forage& F = g_world.forage();
            float best = 1.0e9f, at[3] = {0, 0, 0};
            g_plant = ScriptPlant();
            for (const worldgen::ForageInstance& f : F.plants()) {
                const float d = std::hypot(f.x - g_feet[0], f.z - g_feet[2]);
                if (F.form_of(f) != form || d > best || f.y < 1.5f || !F.ripe(f.id, g_world.game_time())) continue;
                if (far_off && std::hypot(f.x - g_spawn.x, f.z - g_spawn.z) < 245.0f) continue;
                for (int i = 0; i < 8; ++i) {
                    const float a = 0.7854f * float(i), x = f.x + 1.3f * std::cos(a), z = f.z + 1.3f * std::sin(a);
                    const float y = g_world.ground_below(x, z, f.y + 3.0f);
                    if (std::fabs(y - f.y) > 0.3f) continue;
                    best = d;
                    g_plant.f = f;
                    g_plant.found = true;
                    at[0] = x; at[1] = y + 0.2f; at[2] = z;
                    break;
                }
            }
            script_check(g_plant.found, name + (far_off ? " far from the host" : " near the host") + " to go to");
            for (int k = 0; k < 3; ++k) g_snap_feet[k] = g_plant.found ? at[k] : g_feet[k];
        }, nullptr, nullptr});
        script_jumps(s, jump);
        auto look = [form] {
            const float up = form == Form::Sapling ? 1.0f : form == Form::Stone ? 0.08f : 0.0f;
            script_look_at(g_plant.f.x, g_plant.f.y + up, g_plant.f.z);
        };
        // In the bag, and the world's word of it come too.
        auto got = [] {
            engine::Forage::Done d;
            return g_plant.item >= 0 && g_surv.inventory().count_of(g_plant.item) > g_plant.had && g_world.forage().done(g_plant.f.id, d);
        };
        s.push_back({1.0f, [=] {
            g_plant.item = g_items.find(g_world.forage().species(g_plant.f.species).item);
            g_surv.rest();
            script_hold("stone_axe");
            look();
        }, look, nullptr});
        s.push_back({6.0f, [=] {
            look();
            g_plant.had = g_surv.inventory().count_of(g_plant.item);
            if (form == Form::Sapling) g_want_chop = true;
            else {
                update_prompt();
                script_check(g_prompt.compare(0, 8, "[E] Pick") == 0, name + ": " + (g_prompt.empty() ? std::string("no prompt") : g_prompt));
                g_want_pick = true;
            }
        }, look, [got] { return got() || g_run.t > 5.0f; }});
        s.push_back({0.1f, [=] {
            engine::Forage::Done d;
            const bool told = g_world.forage().done(g_plant.f.id, d);
            char b[200];
            std::snprintf(b, sizeof b, "... %.0f m from where the host began: %s, and %d %s more in the bag",
                          double(std::hypot(g_plant.f.x - g_spawn.x, g_plant.f.z - g_spawn.z)),
                          !told ? "nothing came of it" : d.picked ? "it is gone" : "it is struck", g_plant.item < 0 ? 0 : g_surv.inventory().count_of(g_plant.item) - g_plant.had,
                          g_plant.item < 0 ? "things" : g_items[g_plant.item].id.c_str());
            script_check(g_plant.found && got(), b);
        }, nullptr, nullptr});
        if (form != Form::Stone) continue;
        // Asked for again, as if somebody quicker had had it: they are told.
        s.push_back({5.0f, [] {
            g_tree_msg[0] = 0;
            ask(asking(sv::Ask::PickPlant, g_plant.f.id), picked_some);
        }, nullptr, [] { return g_tree_msg[0] != 0; }});
        s.push_back({0.1f, [=] {
            script_check(std::string(g_tree_msg) == "It is already gone" && g_surv.inventory().count_of(g_plant.item) == g_plant.had + 1,
                         std::string("one that is gone is refused, and says so: ") + g_tree_msg);
        }, nullptr, nullptr});
    }
    if (!far_off) return;
    // Home, where what lies about is in sight of both (feed.h, kSight) and can be compared.
    s.push_back({0.1f, [] { g_snap_feet[0] = g_spawn.x; g_snap_feet[1] = g_spawn.ground + 0.5f; g_snap_feet[2] = g_spawn.z; }, nullptr, nullptr});
    script_jumps(s, std::to_string(n));
}

// --- the menus, and saving together ---------------------------------------------------------
std::string script_text(const std::string& path) {
    std::string s;
    if (FILE* f = std::fopen(path.c_str(), "r")) { char b[512]; if (std::fgets(b, sizeof b, f)) s = b; std::fclose(f); }
    return s;
}
// One element, wherever it is: `what` is Lua, with it as `e`.
bool script_ui(const std::string& id, const std::string& what) {
    return g_ui.run("local n = 0 for _, d in ipairs(rmlui.contexts['main'].documents) do local e = d:GetElementById('" + id + "') if e then n = n + 1 " + what +
                    " end end assert(n == 1, 'no " + id + "')");
}
bool script_click(const std::string& id) { return script_ui(id, "e:Click()"); }
bool script_says(const std::string& id, const std::string& words) { return script_ui(id, "assert(e.inner_rml:find([[" + words + "]], 1, true), e.inner_rml)"); }
bool script_types(const std::string& id, const std::string& text) { return script_ui(id, "Element.As.ElementFormControlInput(e).value = '" + text + "'"); }
void script_still_ui(const std::string& name) {
    g_renderer.set_capture_overlay(true);
    script_still(name);
    g_renderer.set_capture_overlay(false);
}
// Where this program would have started the next: the test does.
void script_relaunch(const std::string& flags) {
    if (FILE* f = std::fopen((g_script_dir + "/next_" + g_script).c_str(), "w")) { std::fprintf(f, "%s\n", flags.c_str()); std::fclose(f); }
    if (g_run.out) { std::fprintf(g_run.out, "done\n"); std::fflush(g_run.out); }
}
std::string script_bag(const engine::player::Survival& s) {
    std::map<std::string, int> all;
    for (int i = 0; i < engine::player::Inventory::kSlots; ++i) if (!s.inventory().at(i).empty()) all[g_items[s.inventory().at(i).item].id] += s.inventory().at(i).count;
    std::string out;
    for (const auto& a : all) out += (out.empty() ? "" : ", ") + std::to_string(a.second) + " " + a.first;
    return out;
}
std::string script_kept_bag() {
    engine::player::Survival s = g_surv;
    s.set_on_given(nullptr);
    std::string err;
    return s.load(engine::saves::character_path(g_char_name).c_str(), err) ? script_bag(s) : "nothing: " + err;
}
// Esc, and what it says of who is here.
void script_menu(std::vector<ScriptStep>& s) {
    s.push_back({0.8f, [] { g_ui.run("menu.open()"); }, nullptr, nullptr});
    s.push_back({0.5f, [] {
        const engine::ui::CompanyView v = company_view();
        const bool two = v.people.size() == 2 && v.people[0].you && script_says("company", "Host") && script_says("company", "Friend");
        script_check(two && v.guest == g_guest, "its menu says who is in the world");
        if (g_guest) script_check(v.host == "Host" && script_says("btn-to-menu", "Leave"), "... whose it is, and offers to leave it");
        else script_check(v.open && v.addresses.size() == 1 && v.addresses[0] == g_host_at && script_says("company", g_host_at), "... and what a friend types to come: " + (v.addresses.empty() ? std::string("nothing") : v.addresses[0]));
        script_still_ui(g_script + "_menu.bmp");
        g_ui.run("menu.resume()");
        script_check(!g_paused, "and is put away again");
    }, nullptr, nullptr});
}
// The host saves, and the guest has to have.
void script_saves_host(std::vector<ScriptStep>& s, const std::string& mark) {
    s.push_back({0.5f, [mark] { std::string err; script_check(save_session(err), "saves " + err); script_mark(mark.c_str()); }, nullptr, nullptr});
}
void script_saves(std::vector<ScriptStep>& s, const std::string& mark) {
    static int had = 0;
    s.push_back({60.0f, [] { had = g_guest_saves; }, nullptr, [mark] { return script_there(mark.c_str()) && g_guest_saves > 0; }});
    s.push_back({1.0f, [] {
        const std::string bag = script_bag(g_surv), kept = script_kept_bag();
        script_check(g_guest_saves > 0 && bag == kept, "the host saves, and so does it: " + kept);
        g_surv.give(g_items.find("stone"), 5);
    }, nullptr, nullptr});
    s.push_back({0.1f, [] { script_check(script_kept_bag() != script_bag(g_surv), "... and not by itself"); }, nullptr, nullptr});
}

// WHAT EACH IS SEEN AND HEARD TO DO (onlook.h): what this machine showed of its own player's
// doings from when both began until both have done, against what the other's showed of them.
std::string script_other() { return g_script == "host" ? "guest" : g_script == "guest" ? "host" : g_script == "srv_one" ? "srv_two" : "srv_one"; }
void script_begins(std::vector<ScriptStep>& s) {
    s.push_back({60.0f, [] { script_mark((g_script + "_begins").c_str()); }, nullptr, [] { return script_there((script_other() + "_begins").c_str()); }});
    s.push_back({0.1f, [] { g_shows.tally.clear(); g_onlook.shows.tally.clear(); }, nullptr, nullptr});
}
void script_compares(std::vector<ScriptStep>& s) {
    s.push_back({90.0f, [] {
        const std::string to = g_script_dir + "/" + g_script + "_did";
        if (FILE* f = std::fopen((to + ".new").c_str(), "w")) { for (const auto& k : g_shows.tally) std::fprintf(f, "%s %d\n", k.first.c_str(), k.second); std::fclose(f); }
        std::error_code ec;
        std::filesystem::rename(to + ".new", to, ec);
    }, nullptr, [] { return script_there((script_other() + "_did").c_str()); }});
    s.push_back({1.5f, nullptr, nullptr, nullptr});
    s.push_back({1.0f, [] {
        std::map<std::string, int> did, &seen = g_onlook.shows.tally;
        if (FILE* f = std::fopen((g_script_dir + "/" + script_other() + "_did").c_str(), "r")) {
            char b[64];
            int n = 0;
            while (std::fscanf(f, "%63s %d", b, &n) == 2) did[b] = n;
            std::fclose(f);
        }
        std::string all;
        bool ok = true;
        for (const char* k : {"axe_swing", "chop_wood", "wood_chip", "leaf", "dig", "dirt", "build_place", "throw"}) {
            all += (all.empty() ? "" : ", ") + std::string(k) + " " + std::to_string(did[k]) + "/" + std::to_string(seen[k]);
            ok = ok && did[k] == seen[k];
        }
        script_check(ok && did["axe_swing"] >= 5 && did["chop_wood"] >= 2 && did["dig"] >= 1 && did["build_place"] >= 2 && did["throw"] == 1, "of what the other did it saw and heard, theirs/here: " + all);
        const int steps = did["footstep"] + did["footstep_wood"], heard = seen["footstep"] + seen["footstep_wood"];
        script_check(steps > 5 && std::abs(heard - steps) <= 2 + steps / 4 && seen["throw_land"] >= 1, "... " + std::to_string(heard) + " footsteps of their " + std::to_string(steps) + ", and their spear land");
        g_flesh_heard = seen["hit_creature"];
    }, nullptr, nullptr});
}
// The nearest tree walked to, struck twice, and back again.
void script_chops(std::vector<ScriptStep>& s) {
    static float tree[3], back[3];
    auto walks = [](const float* to, float near_by) {
        const float d = std::hypot(to[0] - g_feet[0], to[2] - g_feet[2]);
        script_look_at(to[0], to[1] + 1.2f, to[2]);
        g_script_ahead = d > near_by ? 1.0f : 0.0f;
        return d <= near_by;
    };
    s.push_back({0.5f, [] {
        script_hold("stone_axe");
        float best = 1.0e9f;
        for (int k = 0; k < 3; ++k) back[k] = tree[k] = g_feet[k];
        for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) {
            const float d = std::hypot(t.x - g_feet[0], t.z - g_feet[2]);
            if (d < best && g_sim.props.species[size_t(t.species)].hardness <= 2) { best = d; tree[0] = t.x; tree[1] = t.y; tree[2] = t.z; }
        }
    }, nullptr, nullptr});
    s.push_back({20.0f, nullptr, [walks] { walks(tree, 1.5f); }, [] { return std::hypot(tree[0] - g_feet[0], tree[2] - g_feet[2]) <= 1.5f; }});
    s.push_back({0.5f, [] { g_script_ahead = 0.0f; g_surv.rest(); }, [walks] { walks(tree, 9.0e9f); }, nullptr});
    for (int i = 0; i < 2; ++i) s.push_back({1.4f, [] { g_want_chop = true; }, nullptr, nullptr});
    s.push_back({20.0f, nullptr, [walks] { walks(back, 1.0f); }, [] { return std::hypot(back[0] - g_feet[0], back[2] - g_feet[2]) <= 1.0f; }});
    s.push_back({0.5f, [] { g_script_ahead = 0.0f; }, nullptr, nullptr});
}
// What either does with their hands: walks, dresses, swings, digs and builds.
void script_plays(std::vector<ScriptStep>& s, float yaw) {
    static size_t bricks = 0, pieces = 0;
    static float from[3];
    auto still = [] { g_script_ahead = 0.0f; g_script_sprint = false; };
    script_begins(s);
    s.push_back({2.0f, [yaw] { for (int k = 0; k < 3; ++k) from[k] = g_feet[k]; g_camera.yaw = yaw; g_camera.pitch = -0.2f; g_script_ahead = 1.0f; }, nullptr, nullptr});
    s.push_back({1.0f, [] { g_script_sprint = true; }, nullptr, nullptr});
    s.push_back({0.5f, [still] {
        still();
        const float d = std::hypot(g_feet[0] - from[0], g_feet[2] - from[2]);
        char b[100];
        std::snprintf(b, sizeof b, "walks and runs %.1f m", double(d));
        script_check(d > 5.0f, b);
    }, nullptr, nullptr});
    for (const char* w : {"leather_cap", "leather_tunic", "leather_boots"}) s.push_back({0.3f, [w] { script_hold(w); }, nullptr, nullptr});
    s.push_back({0.8f, [] { script_hold("stone_axe"); g_surv.rest(); }, nullptr, nullptr});
    for (int i = 0; i < 2; ++i) s.push_back({1.3f, [] { g_want_chop = true; }, nullptr, nullptr});
    // A hole, three deep.
    s.push_back({0.6f, [yaw] {
        bricks = g_world.edits().brick_count();
        script_hold("horn_pick");
        g_surv.rest();
        const float x = g_feet[0] + std::sin(yaw) * 1.5f, z = g_feet[2] + std::cos(yaw) * 1.5f;
        script_look_at(x, g_world.ground_below(x, z, g_feet[1] + 2.0f), z);
    }, nullptr, nullptr});
    for (int i = 0; i < 3; ++i) {
        // Side by side: at the bottom of one hole the third would be out of reach, or not, by a hair.
        s.push_back({0.2f, [yaw, i] {
            const float side = 0.8f * float(i - 1), x = g_feet[0] + std::sin(yaw) * 1.4f + std::cos(yaw) * side, z = g_feet[2] + std::cos(yaw) * 1.4f - std::sin(yaw) * side;
            script_look_at(x, g_world.ground_below(x, z, g_feet[1] + 2.0f), z);
        }, nullptr, nullptr});
        s.push_back({1.4f, [] { g_want_chop = true; }, nullptr, nullptr});
    }
    s.push_back({1.0f, [] { script_check(g_world.edits().brick_count() > bricks, "digs"); }, nullptr, nullptr});
    // A bench and a floor by it.
    s.push_back({0.5f, [] { pieces = g_structures.pieces().size(); g_surv.give(g_items.find("wood"), 60); script_build("workbench", -2.5f, 0.0f); }, nullptr, nullptr});
    s.push_back({1.0f, [] { g_want_build = true; }, nullptr, nullptr});
    s.push_back({0.5f, [] { script_build("wood_floor_2x2", 0.0f, 3.0f); }, nullptr, nullptr});
    s.push_back({1.5f, [] { g_want_build = true; }, nullptr, nullptr});
    s.push_back({0.1f, [] {
        const size_t n = g_structures.pieces().size() - pieces;
        script_check(n >= 2, "builds a bench and a floor (" + std::to_string(n) + " pieces more; " + g_ghost.why + ")");
    }, nullptr, nullptr});
    // Wood set down and picked up again, with E.
    static int wood = 0;
    s.push_back({1.5f, [yaw] {
        const int item = g_items.find("wood");
        wood = g_surv.inventory().count_of(item);
        sv::Request q = asking(sv::Ask::SetDown, 0);
        q.stacks.push_back({item, 5, 0.0f});
        q.point[0] = g_feet[0] - std::cos(yaw) * 1.6f;
        q.point[2] = g_feet[2] + std::sin(yaw) * 1.6f;
        q.point[1] = g_feet[1] + 0.5f;
        g_surv.inventory().remove(item, 5);
        ask(q, nullptr);
    }, nullptr, nullptr});
    s.push_back({0.3f, [] {
        const engine::Drops::Drop* by = nullptr;
        for (const engine::Drops::Drop& d : g_world.drops().drops())
            if (d.item == "wood" && !d.gib && std::hypot(d.pos[0] - g_feet[0], d.pos[2] - g_feet[2]) < 3.0f) by = &d;
        script_check(by && g_surv.inventory().count_of(g_items.find("wood")) == wood - 5, "sets wood down, and it lies there");
        if (by) script_look_at(by->pos[0], by->pos[1], by->pos[2]);
    }, nullptr, nullptr});
    s.push_back({2.0f, [] { g_want_pick = true; }, nullptr, nullptr});
    s.push_back({0.1f, [] { script_check(g_surv.inventory().count_of(g_items.find("wood")) == wood, "and picks it up again"); }, nullptr, nullptr});
    s.push_back({0.8f, [yaw] { script_hold("spear"); g_surv.rest(); g_camera.yaw = yaw; g_camera.pitch = 0.1f; place_walk_camera(0.0f); }, nullptr, nullptr});
    s.push_back({2.5f, [] { g_want_quick = true; }, nullptr, nullptr});
    s.push_back({0.1f, [] { script_check(g_surv.inventory().count_of(g_items.find("spear")) == 0, "throws the spear in hand"); }, nullptr, nullptr});
    script_chops(s);
    script_compares(s);
}
void script_say_who() {
    script_check(true, "in the world " + std::string(g_guest ? "as " + std::to_string(g_me.id) : "as its host") + ", " + std::to_string(int((engine::startup_now_ms() - g_run.first_ms) * 0.001)) + " s after its first frame");
}
bool script_serving();                       // server_test.inl
void script_serves(std::vector<ScriptStep>& s);
// A second visit, for what is far off and for what is there when they are back.
bool script_comes_again() { return script_part("forages") || script_part("returns"); }
void script_make() {
    std::vector<ScriptStep>& s = g_run.steps;
    auto nothing = std::function<void()>();
    auto leave = [] { if (g_run.out) std::fprintf(g_run.out, "done\n"); PostQuitMessage(0); };
    if (script_serving()) { script_serves(s); return; }
    if (g_script == "host") {
        s.push_back({0.0f, [] {
            script_say_who();
            // Some to stand about and be told of, and none that would come for anybody.
            g_creature_table.spawns.clear();
            const int kind = g_creature_table.find("amalthea");
            for (int i = 0; i < 3 && kind >= 0; ++i) {
                const float x = g_spawn.x + 14.0f + 2.5f * float(i), z = g_spawn.z - 6.0f;
                const float p[3] = {x, g_world.ground_below(x, z, g_world.ground().height(x, z) + 3.0f), z};
                g_creatures.spawn_at(kind, p, 0.0f, g_clock.seconds());
            }
        }, nullptr, nullptr});
        s.push_back({90.0f, [] { script_mark("up"); }, nullptr, [] { return script_there("guest_in"); }});
        if (script_part("door")) script_menu(s);
        // A tree comes down between them and the sheep, the way it leans.
        s.push_back({0.5f, [] {
            const worldgen::TreeInstance* t = nullptr;
            float best = 1.0e9f;
            for (const worldgen::TreeInstance& k : g_world.tree_field().standing()) {
                const float d = std::hypot(k.x - g_spawn.x, k.z - g_spawn.z);
                if (d > 32.0f && d < 70.0f && d < best) { best = d; t = &k; }
            }
            if (!t) { script_check(false, "a tree to fell"); return; }
            float q[4];
            engine::tree_standing_rotation(*t, q);
            const float lean[3] = {2.0f * (q[0] * q[1] - q[2] * q[3]), 0.0f, 2.0f * (q[1] * q[2] + q[0] * q[3])};
            script_check(g_felling.fell_toward(t->id, lean, false), "fells a tree");
        }, nullptr, nullptr});
        if (script_part("plays")) script_plays(s, 3.1415926f);
        if (script_part("fights")) script_fights_host(s);
        if (script_part("company")) script_company_host(s);
        if (script_part("sails")) script_sails_host(s);
        if (script_part("logs")) script_logs_host(s);
        if (script_part("story")) script_tells_host(s);
        // What they come back to, if nobody has built or sailed.
        if (script_part("returns")) s.push_back({0.5f, [] {
            if (!script_part("plays")) {
                g_surv.give(g_items.find("wood"), 60);
                const float q[4] = {0, 0, 0, 1};
                for (int i = 0; i < 5; ++i) {
                    float at[3] = {g_spawn.x + (i ? 4.0f : -2.5f), 0.0f, g_spawn.z + 2.0f * float(i)};
                    at[1] = g_world.ground_below(at[0], at[2], g_spawn.ground + 4.0f);
                    g_structures.place(g_pieces.find(i ? "wood_floor_2x2" : "workbench"), at, q, g_clock.seconds());
                }
                build_world_changed();
            }
            if (!script_part("sails")) {
                float sea[3] = {0, 0, 0};
                script_check(script_open_water(sea), "there is open water for a ship");
                sea[1] = raft_sea_level();
                g_rafts.add(g_pieces.find("holkas"), sea, 0.0f);
            }
        }, nullptr, nullptr});
        script_lets_jump(s, "guest_done");
        script_saves_host(s, "saved1");
        s.push_back({60.0f, nothing, nullptr, [] { return script_there("has_saved1"); }});
        s.push_back({2.0f, nothing, nullptr, nullptr});
        // THE COMPARISON, and again when they have come back.
        auto gone = [&] {
            s.push_back({30.0f, nothing, nullptr, [] { return g_joined.empty(); }});
            s.push_back({0.5f, [] { script_check(g_joined.empty() && g_players.size() == 1, "they left, and are gone from the world"); g_run.seen = false; }, nullptr, nullptr});
        };
        for (const char* n : {"1", "2"}) {
            const std::string k = n;
            if (k == "2") {
                gone();
                if (!script_comes_again()) { s.push_back({0.1f, leave, nullptr, nullptr}); return; }
                // Built while nobody is told.
                s.push_back({0.5f, [] { script_build("wood_floor_2x2", 0.0f, -3.0f); }, nullptr, nullptr});
                s.push_back({1.0f, [] { g_want_build = true; }, nullptr, nullptr});
                s.push_back({90.0f, [] { script_mark("come_again"); }, nullptr, [] { return script_there("again_in"); }});
                // Off where the host's own ground is not, and what they throw there comes to rest on it.
                if (script_part("forages")) s.push_back({60.0f, nothing, nullptr, [] { return script_there("far"); }});
                if (script_part("forages")) s.push_back({0.1f, [] {
                    float at[3] = {0, 0, 0};
                    if (FILE* f = std::fopen((g_script_dir + "/far").c_str(), "r")) { (void)std::fscanf(f, "%f %f %f", &at[0], &at[1], &at[2]); std::fclose(f); }
                    if (!g_joined.empty()) g_feed.let_jump(g_joined[0]->id, at);
                    script_mark("far_ok");
                }, nullptr, nullptr});
                if (script_part("forages")) s.push_back({60.0f, nothing, nullptr, [] { return script_there("far_done"); }});
                if (script_part("forages")) s.push_back({0.1f, [] {
                    if (g_joined.empty()) return;
                    const float* p = g_joined[0]->feet;
                    const float away = std::hypot(p[0] - g_feet[0], p[2] - g_feet[2]);
                    float off = 1.0e9f;
                    for (const engine::Drops::Drop& d : g_world.drops().drops())
                        if (d.item == "spear" && std::hypot(d.pos[0] - p[0], d.pos[2] - p[2]) < 60.0f)
                            off = std::fabs(d.pos[1] - g_world.ground_below(d.pos[0], d.pos[2], d.pos[1] + 4.0f));
                    char b[160];
                    std::snprintf(b, sizeof b, "%.0f m off they stand on ground of the server's making, and their spear lies %.2f m from it", double(away), double(off));
                    script_check(away > 100.0f && far_ground_at(p[0], p[2]) && off < 1.5f, b);
                }, nullptr, nullptr});
                if (script_part("forages")) script_lets_jump(s, "foraged");
            }
            s.push_back({3.5f, [] { g_script_held = true; }, nullptr, nullptr});
            s.push_back({1.0f, [k] { script_mark(("hold" + k).c_str()); }, nullptr, nullptr});
            s.push_back({30.0f, [k] { script_facts("host" + k + ".facts"); if (k == "1" && script_part("plays")) script_seen("the guest"); }, nullptr, [k] { return script_there(("told" + k).c_str()); }});
            s.push_back({0.5f, [] { g_script_held = false; }, nullptr, nullptr});
            s.push_back({0.1f, [k] { script_mark(("go" + k).c_str()); }, nullptr, nullptr});
        }
        if (!script_part("returns")) { gone(); s.push_back({0.1f, leave, nullptr, nullptr}); return; }
        // The second time their program is ended with no word, at the tiller: the line is lost.
        script_lets_jump_once(s, "_ship");
        s.push_back({60.0f, nothing, nullptr, [] { return script_there("want_chest"); }});
        s.push_back({0.1f, [] {
            if (g_joined.empty()) return;
            const float* p = g_joined[0]->feet, q[4] = {0, 0, 0, 1}, at[3] = {p[0] + 1.0f, p[1], p[2]};
            g_structures.place(g_pieces.find("chest"), at, q, g_clock.seconds());
            build_world_changed();
        }, nullptr, nullptr});
        s.push_back({60.0f, nothing, nullptr, [] { return script_there("end_me"); }});
        s.push_back({40.0f, [] { script_check(g_rafts.list().size() == 1 && g_rafts.list()[0].helm > 1, "the guest has the tiller again");
            const engine::build::Placed* q = g_structures.find(script_chest());
            script_check(q && q->used_by > 1, "and a chest open"); }, nullptr, [] { return g_joined.empty(); }});
        s.push_back({0.2f, [] {
            script_check(g_joined.empty(), "a guest whose program ends is noticed, and gone");
            script_check(g_rafts.list().size() == 1 && g_rafts.list()[0].helm == 0 && !g_rafts.list()[0].told, "and the ship it steered is the host's again");
            const engine::build::Placed* q = g_structures.find(script_chest());
            script_check(q && q->used_by == 0, "and the chest it had open is anybody's");
        }, nullptr, nullptr});
        // And the third time it is the host who goes: without a word, or as he should.
        s.push_back({120.0f, [] { script_mark("come_last"); }, nullptr, [] { return script_there("last_in"); }});
        script_saves_host(s, "saved2");
        s.push_back({0.1f, [] {
            int n = 0;
            if (FILE* f = std::fopen((engine::saves::world_dir(world_name()) + "/rafts.txt").c_str(), "r")) {
                char b[512];
                while (std::fgets(b, sizeof b, f)) n += std::strncmp(b, "raft ", 5) == 0 ? 1 : 0;
                std::fclose(f);
            }
            script_check(n == 1, "with one ship in it");
        }, nullptr, nullptr});
        s.push_back({60.0f, nothing, nullptr, [] { return script_there("has_saved2"); }});
        s.push_back({30.0f, [leave] {
            if (script_there("crash")) { if (g_run.out) { std::fprintf(g_run.out, "done\n"); std::fflush(g_run.out); } script_mark("end_host"); return; }
            // As one who came by the menu: he saves on the way out.
            g_session.active = true;
            g_session.autosave_s = 0.0;
            leave();
        }, nullptr, nullptr});
    } else if (g_script == "menu") {
        // Joins as anybody would, by the main menu.
        s.push_back({1.0f, [] { script_check(g_session.front_end && script_click("btn-join-screen"), "Join a friend is on the main menu"); }, nullptr, nullptr});
        s.push_back({0.5f, [] { script_check(script_types("join-new-char", "Friend") && script_click("btn-join-new"), "a new character is made there"); }, nullptr, nullptr});
        s.push_back({0.5f, [] {
            std::string at = script_text(g_script_dir + "/address");
            script_check(script_types("address", at), "the address is typed: " + at);
        }, nullptr, nullptr});
        s.push_back({30.0f, [] { script_still_ui("menu_join.bmp"); script_check(script_click("btn-join"), "and Join pressed"); }, nullptr, nullptr});
    } else if (g_script == "back") {
        s.push_back({1.5f, nothing, nullptr, nullptr});
        s.push_back({0.1f, [leave] {
            script_check(g_session.front_end && !g_guest, "it is at the main menu");
            std::string says;
            for (const char* id : {"message-main", "message-join"}) {
                script_ui(id, "engine.log('menu says: ' .. e.inner_rml)");
                const std::string want = script_text(g_script_dir + "/want");
                if (!want.empty() && script_says(id, want)) says = std::string(id) + ": ..." + want + "...";
            }
            script_check(!says.empty(), "which says why, at " + says);
            script_still_ui("menu_back.bmp");
            leave();
        }, nullptr, nullptr});
    } else if (g_script == "last") {
        s.push_back({4.0f, [] { script_say_who(); }, nullptr, nullptr});
        s.push_back({0.5f, [] {
            // Through a line lost and a crash of its own.
            if (script_part("story"))
                script_check(script_has("naiads_breath") == 1 && script_has("satyr_horns") == 1 && script_noted("told.hermit") && script_marks("Copper") == 3,
                             "what the story gave it, it still has, and once: " + std::to_string(script_has("naiads_breath")) + " Gift, " + std::to_string(script_marks("Copper")) + " seams of copper");
            script_mark("last_in");
        }, nullptr, nullptr});
        script_saves(s, "saved2");
        s.push_back({60.0f, [] { script_mark("has_saved2"); }, nullptr, nullptr});
    } else {
        const bool again = g_script == "again";
        s.push_back({0.5f, [again] {
            script_say_who();
            script_check(g_mirror->mirror.ready(), "the world it is in was there before it stood in it");
            if (again && script_part("returns")) {
                script_check(g_structures.pieces().size() >= 5, "what was built is there, " + std::to_string(g_structures.pieces().size()) + " pieces, and what was while it was away");
                script_check(g_surv.inventory().count_of(g_items.find("hammer")) > 0, "with what its character had");
            }
            script_mark(again ? "again_in" : "guest_in");
        }, nullptr, nullptr});
        if (!again) {
            if (script_part("door")) script_menu(s);
            // Not on top of the host: off to one side of where both began.
            if (script_part("plays")) script_plays(s, 0.0f);
            else for (const char* w : {"leather_cap", "leather_tunic", "leather_boots"}) s.push_back({0.3f, [w] { script_hold(w); }, nullptr, nullptr});
            if (script_part("fights")) {
            script_fights(s);
            // Dead: what it had lies in a grave, and it wakes where it began, which has to be believed.
            s.push_back({0.2f, [] { g_surv.damage(10000.0f); }, nullptr, nullptr});
            s.push_back({10.0f, nothing, nullptr, [] { return !g_surv.dead() && g_run.t > 3.0f; }});
            s.push_back({1.5f, [] {
                script_check(!g_surv.dead() && std::hypot(g_feet[0] - g_spawn.x, g_feet[2] - g_spawn.z) < 6.0f, "dies, and wakes where it began");
                int graves = 0;
                for (const engine::Drops::Drop& d : g_world.drops().drops()) graves += d.shape == engine::Drops::Shape::Grave ? 1 : 0;
                script_check(graves == 1 && g_surv.inventory().count_of(g_items.find("hammer")) == 0, "what it had is in a grave");
                g_camera.yaw = 1.2f;
                g_script_ahead = 1.0f;
            }, nullptr, nullptr});
            s.push_back({1.0f, [] { g_script_ahead = 0.0f; script_hold("hammer"); }, nullptr, nullptr});
            } else {
                // A step from the host, the hammer in the bag. Not in the hand, where its prompt is the only one.
                s.push_back({1.0f, [] { g_camera.yaw = 1.2f; g_script_ahead = 1.0f; }, nullptr, nullptr});
                s.push_back({1.0f, [] { g_script_ahead = 0.0f; script_hold("hammer"); script_hold("stone_axe"); }, nullptr, nullptr});
            }
            if (script_part("company")) script_company(s);
            if (script_part("sails")) script_sails(s);
            if (script_part("logs")) script_logs(s);
            if (script_part("story")) script_tells(s);
            if (script_part("forages")) script_forages(s, false);
            s.push_back({0.1f, [] { script_mark("guest_done"); }, nullptr, nullptr});
            script_saves(s, "saved1");
            s.push_back({0.1f, [] { script_mark("has_saved1"); }, nullptr, nullptr});
        }
        else if (script_part("forages")) {
            s.push_back({0.1f, [] {
                float at[3] = {0, 0, 0};
                for (int i = 0; i < 256; ++i) {
                    const float a = 0.0245f * float(i), r = 300.0f + float(i % 4) * 20.0f, x = g_spawn.x + std::cos(a) * r, z = g_spawn.z + std::sin(a) * r;
                    const engine::SeedGround& G = g_world.ground();
                    const float y = G.height(x, z);
                    if (y < 3.0f || std::fabs(G.height(x + 3.0f, z) - y) > 0.8f || std::fabs(G.height(x, z + 3.0f) - y) > 0.8f) continue;
                    at[0] = x; at[1] = y + 0.5f; at[2] = z;
                    break;
                }
                script_check(at[0] != 0.0f, "somewhere far to go");
                for (int k = 0; k < 3; ++k) g_snap_feet[k] = at[k];
                if (FILE* f = std::fopen((g_script_dir + "/far.new").c_str(), "w")) { std::fprintf(f, "%.3f %.3f %.3f", double(at[0]), double(at[1]), double(at[2])); std::fclose(f); }
                std::error_code ec;
                std::filesystem::rename(g_script_dir + "/far.new", g_script_dir + "/far", ec);
            }, nullptr, nullptr});
            s.push_back({30.0f, nothing, nullptr, [] { return script_there("far_ok"); }});
            s.push_back({0.1f, [] { g_snap_walk_frames = 90; }, nullptr, nullptr});
            s.push_back({60.0f, nothing, nullptr, [] { return g_snap_walk_frames < 0 && !loading_blocks() && g_run.t > 3.0f; }});
            s.push_back({0.8f, [] { script_hold("spear"); g_camera.pitch = 0.05f; place_walk_camera(0.0f); }, nullptr, nullptr});
            s.push_back({6.0f, [] { g_want_quick = true; }, nullptr, nullptr});
            s.push_back({0.1f, [] { script_mark("far_done"); }, nullptr, nullptr});
            s.push_back({2.0f, nothing, nullptr, nullptr});
            script_forages(s, true);
            s.push_back({0.1f, [] { script_mark("foraged"); }, nullptr, nullptr});
        }
        const std::string k = again ? "2" : "1";
        s.push_back({120.0f, nothing, nullptr, [k] { return script_there(("hold" + k).c_str()); }});
        s.push_back({30.0f, [k, again] {
            script_facts("guest" + k + ".facts");
            if (!again && script_part("plays")) script_seen("the host");
            const sv::Mirror::Tally& t = g_mirror->mirror.tally;
            script_check(t.refused == 0, "refused nothing it was told (" + std::to_string(t.amiss) + " things asked for again by the marks)");
            script_check(g_link.tally.bad == 0, "and had nothing that could not be sent");
            for (const sv::Person& p : drawn_people()) if (p.id != g_me.id) script_look_at(p.at[0], p.at[1] + 0.8f, p.at[2]);
            script_still(g_script + "_end.bmp");
            script_mark(("told" + k).c_str());
        }, nullptr, [k] { return script_there(("go" + k).c_str()); }});
        if (!again || !script_part("returns")) s.push_back({0.1f, leave, nullptr, nullptr});
        else {
            s.push_back({0.1f, [] {
                script_check(g_rafts.list().size() == 1, "the ship is there");
                if (g_rafts.list().empty()) return;
                const engine::build::Raft& r = g_rafts.list()[0];
                g_sail.ship = r.id;
                g_snap_feet[0] = r.pos[0] + 2.6f * std::cos(r.yaw);
                g_snap_feet[1] = raft_sea_level() - 1.2f;
                g_snap_feet[2] = r.pos[2] - 2.6f * std::sin(r.yaw);
            }, nullptr, nullptr});
            script_jumps(s, "_ship");
            s.push_back({8.0f, [] { script_at_ship(); g_want_pick = true; }, nullptr, [] { return raft_aboard() != nullptr; }});
            s.push_back({3.0f, [] { script_check(raft_aboard() != nullptr, "and it is at her tiller"); g_rafts.step_ladder(1); }, nullptr, nullptr});
            // And with a chest open, for the host to have back.
            s.push_back({20.0f, [] { script_mark("want_chest"); }, nullptr, [] {
                const engine::build::Placed* q = g_structures.find(script_chest());
                return q && std::hypot(q->pos[0] - g_feet[0], q->pos[2] - g_feet[2]) < 4.0f;
            }});
            s.push_back({8.0f, [] { open_chest(script_chest()); }, nullptr, [] { const engine::build::Placed* q = chest_open(); return q && q->used_by == g_me.id; }});
            s.push_back({0.1f, [] { script_check(chest_open() != nullptr, "with a chest open beside it"); }, nullptr, nullptr});
            s.push_back({60.0f, [] { script_check(true, "waits to be ended"); script_mark("end_me"); }, nullptr, nullptr});
        }
    }
}

void company_script(float wall) {
    if (g_script.empty()) return;
    ScriptRun& R = g_run;
    if (!R.out) {
        R.out = std::fopen((g_script_dir + "/" + g_script + ".txt").c_str(), "w");
        if (!R.out) { PostQuitMessage(1); return; }
        script_make();
        R.first_ms = engine::startup_now_ms();
    }
    if (!R.ready) {
        const bool menu = g_script == "menu" || g_script == "back";
        if (menu ? !g_session.front_end : !g_walk || loading_blocks()) return;
        R.ready = true;
        g_captured = !menu;                   // the keys' own frames ask; the mouse itself is left alone
    }
    script_watch();
    R.t += wall;
    if (R.at >= R.steps.size()) return;
    ScriptStep& s = R.steps[R.at];
    if (!R.begun) { R.begun = true; R.t = 0.0f; if (s.begin) s.begin(); }
    else if (s.each) s.each();
    const bool done = s.till ? s.till() : R.t >= s.s;
    if (!done && R.t >= s.s) script_check(false, "waited " + std::to_string(int(s.s)) + " s in vain at step " + std::to_string(R.at));
    if (done || R.t >= s.s) { ++R.at; R.begun = false; }
}

// --- the one that starts them --------------------------------------------------------------

struct Copy {
    PROCESS_INFORMATION pi = {};
    bool started = false;
    bool start(const std::string& args, const std::string& program = std::string()) {
        char exe[MAX_PATH] = {0};
        if (program.empty()) GetModuleFileNameA(nullptr, exe, MAX_PATH);
        else std::snprintf(exe, sizeof exe, "%s", program.c_str());
        const std::string cl = std::string("\"") + exe + "\" " + args;
        STARTUPINFOA si = {};
        si.cb = sizeof si;
        std::vector<char> line(cl.begin(), cl.end());
        line.push_back('\0');
        started = CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) != 0;
        return started;
    }
    bool over(DWORD ms) { return !started || WaitForSingleObject(pi.hProcess, ms) == WAIT_OBJECT_0; }
    int code() { DWORD c = 999; if (started) GetExitCodeProcess(pi.hProcess, &c); return int(c); }
    void end() { if (started && !over(0)) { TerminateProcess(pi.hProcess, 77); over(5000); } }     // its own child, and no other
    ~Copy() { end(); if (started) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); } }
};

int run_join_test(const engine::TestRun&) {
    std::remove("build/join_test.txt");
    FILE* f = std::fopen("build/join_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto lines = [](const std::string& path) {
        std::vector<std::string> v;
        std::string t;
        if (FILE* q = std::fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, q)) > 0;) t.append(b, n); std::fclose(q); }
        for (size_t i = 0; i < t.size();) {
            size_t e = (std::min)(t.find('\n', i), t.size());
            std::string s = t.substr(i, e - i);
            if (!s.empty() && s.back() == '\r') s.pop_back();
            if (!s.empty()) v.push_back(s);
            i = e + 1;
        }
        return v;
    };
    const std::string all = GetCommandLineA();
    std::string wrong;
    if (!engine::test_only(all, g_script_only, wrong)) { check(false, wrong); std::fclose(f); return 1; }
    if (!g_script_only.empty()) std::fprintf(f, "ONLY %s, not the whole of it\n", g_script_only.c_str());
    const size_t which = all.find("--join-test ");
    const int only = which == std::string::npos ? -1 : (std::isdigit(uint8_t(all[which + 12])) ? std::atoi(all.c_str() + which + 12) : -1);
    for (const int ping : {0, 150}) {
        if (only >= 0 && only != ping) continue;
        const std::string dir = "build/join_test/" + std::to_string(ping);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        if (engine::saves::path_exists(dir)) { check(false, "VOID: " + dir + " is in use, and what is left in it would be taken for this run's"); continue; }
        engine::saves::make_dirs(dir + "/saves");
        std::fprintf(f, "\n%s\n", ping ? "150 ms and 2% of messages lost" : "One computer, as it is");
        const std::string at = "127.0.0.1:" + std::to_string(7650 + (ping ? 1 : 0));
        const std::string both = " --no-menu --no-audio --res 1280 720 --sea-state 0.2 --wind 7 --wind-dir 40 --script-dir " + dir + (g_script_only.empty() ? "" : " --script-only " + g_script_only);
        auto there = [&](const char* n) { return engine::saves::file_exists(dir + "/" + n); };
        auto wait_for = [&](const char* n, Copy& by, float s) {
            const double t0 = engine::startup_now_ms();
            while (!there(n) && !by.over(100) && engine::startup_now_ms() - t0 < double(s) * 1000.0) {}
            return there(n);
        };
        auto told = [&](const char* who) {
            std::vector<std::string> v = lines(dir + "/" + who + ".txt");
            bool done = false;
            for (const std::string& s : v) {
                if (s == "done") done = true;
                else check(s.compare(0, 2, "ok") == 0, std::string(who) + ": " + (s.size() > 6 ? s.substr(6) : s));
            }
            return done;
        };
        Copy host;
        host.start("--host " + at + both + " --saves-root " + dir + "/saves --world-name shared --char-name Host --script host");
        check(wait_for("up", host, 120.0f), "the host's world is up");
        if (!there("up")) { for (const std::string& s : lines("build/engine_error.txt")) std::fprintf(f, "      %s\n", s.c_str()); continue; }
        const std::string join = "--join " + at + both + " --saves-root " + dir + "/saves_guest --char-name Friend";
        // Those who are not the same are told so, by name, and build no world.
        if (!ping && script_part("door")) for (const char* as : {"protocol", "generator", "pieces.json"}) {
            Copy no;
            const double t0 = engine::startup_now_ms();
            no.start(join + " --script guest --join-as " + as);
            const bool over = no.over(30000);
            std::string why;
            for (const std::string& s : lines("build/join.txt")) why += s;
            const std::string want = std::string(as) == "pieces.json" ? "pieces.json" : std::string(as) == "generator" ? "world" : "version";
            char s[80];
            std::snprintf(s, sizeof s, " (%.1f s)", (engine::startup_now_ms() - t0) * 0.001);
            check(over && no.code() == 3 && why.find(want) != std::string::npos, std::string("another ") + as + " is refused: " + why + s);
        }
        const std::string rough = ping ? " --net-rough 150 2" : "";
        auto compare = [&](const char* n) {
            const std::vector<std::string> a = lines(dir + "/host" + n + ".facts"), b = lines(dir + "/guest" + n + ".facts");
            std::vector<std::string> how;
            const size_t d = sv::differences(a, b, 12, how);
            std::map<std::string, int> kinds;
            for (const std::string& s : a) ++kinds[s.substr(0, s.find_last_of(' ', s.find(';')))];
            std::string of;
            for (const auto& k : kinds) of += (of.empty() ? "" : ", ") + std::to_string(k.second) + " " + k.first;
            check(a.size() > 5 && d == 0, "the two worlds have " + std::to_string(d) + " differences (" + of + ")");
            for (const std::string& s : how) std::fprintf(f, "      %s\n", s.c_str());
        };
        // Refused as anybody would be, with nobody's script to end it: at the main menu, told why.
        auto write = [&](const char* n, const std::string& s) { if (FILE* q = std::fopen((dir + "/" + n).c_str(), "w")) { std::fputs(s.c_str(), q); std::fclose(q); } };
        if (!ping && script_part("door")) {
            write("want", "game files differ");
            Copy no;
            no.start(join + " --script back --join-as pieces.json");
            check(no.over(90000) && told("back") && no.code() == 0, "refused, the game stands at its main menu");
        }
        // In by the menu, whose next program is started here; or straight in.
        const std::string rest = " --no-audio --res 1280 720 --sea-state 0.2 --wind 7 --wind-dir 40 --script-dir " + dir + (g_script_only.empty() ? "" : " --script-only " + g_script_only);
        std::vector<std::string> next;
        if (script_part("door")) {
            write("address", at);
            {
                Copy menu;
                menu.start("--menu" + rest + " --saves-root " + dir + "/saves_guest --script menu");
                check(menu.over(90000) && told("menu"), "the host lets it in from the menu");
            }
            next = lines(dir + "/next_menu");
            check(next.size() == 1 && next[0].find("--join " + at + " --char-name Friend") == 0, "and the game starts again to join: " + (next.empty() ? std::string("not") : next[0]));
        }
        {
            Copy guest;
            guest.start((next.empty() ? join : next[0] + rest) + rough + " --script guest");
            check(wait_for("told1", guest, 900.0f), "the guest played it through");
            const bool over = guest.over(60000);
            check(told("guest") && over && guest.code() == 0, "and left of its own accord");
            compare("1");
        }
        const bool returns = script_part("returns");
        if (!script_comes_again()) {}
        else if (wait_for("come_again", host, 60.0f)) {
            Copy again;
            again.start(join + rough + " --script again");
            check(wait_for(returns ? "end_me" : "told2", again, 300.0f), "it came back");
            if (!returns) again.over(60000);
            told("again");
            compare("2");
            again.end();
        } else check(false, "the host waits for it to come back");
        // The host goes: his program ended with no word, or as he quits.
        const bool crash = returns && ping == 0;
        if (crash) write("crash", "1");
        auto stones = [&](const std::string& path) {
            int n = 0, slot = 0, k = 0;
            char id[96];
            for (const std::string& s : lines(path)) if (std::sscanf(s.c_str(), "slot %d %95s %d", &slot, id, &k) == 3 && std::string(id) == "stone") n += k;
            return n;
        };
        if (!returns) {}
        else if (wait_for("come_last", host, 60.0f)) {
            Copy last;
            last.start(join + rough + " --script last");
            check(wait_for("has_saved2", last, 120.0f), "it comes a last time");
            if (crash) { wait_for("end_host", host, 30.0f); host.end(); }
            const bool out = last.over(60000);
            check(told("last") && out, "the host gone, it goes too");
            const std::string kept = dir + "/saves_guest/characters/Friend.txt";
            const int in = stones(kept), beside = stones(kept + ".aside");
            check(crash ? beside == in + 5 : in >= 5 && beside == in, crash ? "its character is as the world was last saved, " + std::to_string(in) + " stones, and the " + std::to_string(beside) + " it had are kept beside it"
                                                                           : "the host saved as he quit, and so did it, with all " + std::to_string(in) + " stones");
            const std::vector<std::string> to = lines(dir + "/next_last");
            check(to.size() == 1 && to[0].find("--menu ") == 0, "on to the main menu: " + (to.empty() ? std::string("not") : to[0]));
            write("want", crash ? "The connection to the host was lost" : "The host has closed the world");
            Copy back;
            back.start((to.empty() ? std::string("--menu") : to[0]) + rest + " --script back");
            check(back.over(90000) && told("back") && back.code() == 0, "which says why it is there");
        } else check(false, "the host waits for it a last time");
        const bool over = host.over(90000);
        check(told("host") && over && host.code() == (crash ? 77 : 0), "the host went on throughout");
        for (const std::string& s : lines("build/host.txt")) std::fprintf(f, "      host.txt: %s\n", s.c_str());
    }
    std::fprintf(f, "\n%d failures\n", fails);
    std::fclose(f);
    return fails;
}

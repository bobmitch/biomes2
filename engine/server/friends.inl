// SCRIPTED FRIENDS (docs/adr-036 phase 3): people nobody plays, so that somebody else's body can
// be looked at before there is a second machine. --friends <n> and "Scripted friends" among the
// tunables put up to three beside the player, who keep up with them and run through everything a
// body can be seen at; --copy-test people has two do the same things on its own clock. The first
// of them is moved by the host, the next is at another machine as far as anybody here can tell
// (a Player and a Voice of its own, heard of by the queue alone), and so on by turns.
// Included by main.cpp.

struct ElsewhereFriend {                  // their machine, as far as it goes
    engine::player::Player p;
    sv::Voice voice;
    void open(int id, const std::string& name) {
        p.id = id;
        p.name = name;
        p.on_foot = true;
        p.surv.init(&g_items);
        p.surv.set_clock(&g_clock);
        p.surv.set_recipes(&g_recipes);
        voice.say = [id](const sv::Places& at) { g_link.cast(id, true, at); };
        voice.tell = [id](const sv::PersonState& s, double when) {
            sv::Request q;
            q.ask = sv::Ask::Look;
            q.person = s;
            q.when = when;
            return g_link.ask(id, q, nullptr);
        };
    }
    void speak(float dt) {
        voice.me(body_place(p));
        voice.look(person_state(p));
        voice.update(dt);
    }
};

float friend_ground(float x, float z) { return g_world.ground_below(x, z, g_world.ground().height(x, z) + 3.0f); }
void friend_hold(engine::player::Player& p, const char* id) {
    p.swing.clear();
    const int item = id ? g_items.find(id) : -1;
    if (p.surv.equipped() >= 0) p.surv.use_slot(p.surv.equipped());
    if (item < 0) return;
    if (p.surv.inventory().count_of(item) == 0) p.surv.give(item, 1);
    equip_from_bag(item, p);
}
void friend_wear(engine::player::Player& p, const char* id) {
    const int item = g_items.find(id);
    if (item < 0 || p.surv.worn(g_items[item].wear.slot) == item) return;
    p.surv.give(item, 1);
    for (int k = 0; k < engine::player::Inventory::kSlots; ++k) {
        const engine::player::Slot& sl = p.surv.inventory().at(k);
        if (!sl.empty() && sl.item == item) { p.surv.use_slot(k); return; }
    }
}
void friend_quiet(engine::player::Player& p) {
    p.swing.clear();
    p.guard = engine::player::Guard();
    p.bow = engine::player::BowDraw();
    p.arm = ThrowArm();
    p.dodge = DodgeRun();
    p.aim.cancel();
    p.crouch = p.swimming = p.abed = false;
    p.grounded = true;
    p.speed = 0.0f;
    p.poise = engine::Poise();
    p.afflicted = Afflicted();
}
// The clocks of what they are at, which for the player are run by the keys' own frames.
void friend_clocks(engine::player::Player& p, float step) {
    p.swing.update(step);
    p.poise.update(step, 5.0f);
    p.guard.update(step, true, 0.0f);
    if (p.dodge.on && (p.dodge.t += step) >= p.dodge.how.time_s) p.dodge.on = false;
    p.bow.update(step, p.bow.item >= 0 ? g_items[p.bow.item].bow.draw_s : 1.0f);
    if (p.arm.follow >= 0.0f && (p.arm.follow += step) >= p.arm.follow_s) p.arm = ThrowArm();
    if (p.arm.on) p.arm.t += step;
}

// One thing after another. `go` begins it, `keep` is a frame of it, and `still` is when
// they are to be looked at, seconds after it began: the one elsewhere is seen that much later.
struct FriendThing {
    const char* name;
    float length, still;
    std::function<void(engine::player::Player&)> go;
    std::function<void(engine::player::Player&, float t, float step)> keep;
    bool poses;                              // held against the pose: not where the feet go round by themselves
};
std::vector<FriendThing> friend_things() {
    using engine::player::Player;
    auto stroll = [](float speed) {
        return [speed](Player& p, float t, float step) {
            (void)t;
            p.speed = speed;
            p.yaw += speed / 1.6f * step;    // round a circle of 1.6 m
            p.feet[0] += std::sin(p.yaw) * speed * step;
            p.feet[2] += std::cos(p.yaw) * speed * step;
            p.feet[1] = friend_ground(p.feet[0], p.feet[2]);
        };
    };
    const auto still_there = [](Player&, float, float) {};
    return {
        {"walk", 2.0f, 1.2f, [](Player& p) { friend_hold(p, "stone_axe"); }, stroll(1.4f), false},
        {"run", 2.0f, 1.2f, [](Player& p) { friend_hold(p, "stone_axe"); }, stroll(5.0f), false},
        {"crouch", 1.4f, 1.0f, [](Player& p) { friend_hold(p, "stone_axe"); p.crouch = true; }, still_there, true},
        {"swing", 1.4f, 0.40f, [](Player& p) { friend_hold(p, "stone_axe"); p.swing.begin(g_items[held_tool(p)].tool); }, still_there, true},
        {"thrust", 1.4f, 0.30f, [](Player& p) { friend_hold(p, "spear"); p.swing.begin(g_items[held_tool(p)].tool); }, still_there, true},
        {"guard", 1.6f, 1.0f, [](Player& p) { friend_hold(p, "club"); friend_wear(p, "wooden_shield"); p.guard.press(); },
         [](Player& p, float t, float step) { if (t >= 0.6f && t - step < 0.6f) p.guard.knock = 0.0f; }, true},
        {"dodge", 1.3f, 0.30f, [](Player& p) { friend_hold(p, nullptr); p.dodge = DodgeRun(); p.dodge.on = true; p.dodge.how = p.surv.load().dodge; },
         [](Player& p, float, float step) {
             if (!p.dodge.on) { p.speed = 0.0f; return; }
             p.speed = 4.0f;
             p.feet[0] += std::sin(p.yaw) * 4.0f * step;
             p.feet[2] += std::cos(p.yaw) * 4.0f * step;
             p.feet[1] = friend_ground(p.feet[0], p.feet[2]);
         }, true},
        {"bow", 1.6f, 0.75f, [](Player& p) { friend_hold(p, "bow"); p.bow.begin(held_tool(p)); },
         [](Player& p, float t, float step) { if (t >= 1.0f && t - step < 1.0f) p.bow.loosed(g_items[p.bow.item].bow.recover_s); }, true},
        {"throw", 1.6f, 0.60f, [](Player& p) { friend_hold(p, "spear"); p.aim.begin(); },
         [](Player& p, float t, float step) {
             const int spear = g_items.find("spear");
             if (t < 0.7f) { p.arm.draw = (std::min)(1.0f, t / 0.5f); return; }
             if (t - step < 0.7f) { p.aim.cancel(); p.arm = ThrowArm(); p.arm.on = true; p.arm.item = spear; p.arm.u0 = g_moves.find(g_items[spear].thrown.move)->drawn; p.arm.len = g_items[spear].thrown.release_s; return; }
             if (p.arm.on && p.arm.t >= p.arm.len) {
                 p.surv.inventory().take(p.surv.equipped(), 1);
                 p.arm = ThrowArm();
                 p.arm.follow = 0.0f;
                 p.arm.follow_s = g_items[spear].thrown.recover_s;
                 p.arm.item = spear;
             }
         }, true},
        {"stagger", 1.4f, 0.20f, [](Player& p) { friend_hold(p, "stone_axe"); p.poise = engine::Poise(); p.poise.blow(1.0e6f, 10.0f, g_items.tuning.poise.stagger_s, 0.1f); p.poise.struck(0.0f, 1.0f, std::sin(p.yaw), std::cos(p.yaw)); }, still_there, true},
        {"flinch", 1.2f, 0.15f, [](Player& p) { friend_hold(p, "stone_axe"); p.flinched = 0.0f; }, still_there, true},
        {"punch", 1.2f, 0.20f, [](Player& p) { friend_hold(p, nullptr); p.swing.begin(g_items.tuning.fist); }, still_there, true},
        {"torch", 1.6f, 1.2f, [](Player& p) { friend_hold(p, "torch"); }, still_there, true},
        {"abed", 1.6f, 1.2f, [](Player& p) { friend_hold(p, "stone_axe"); p.abed = true; }, still_there, true},
        {"burning", 1.6f, 1.2f, [](Player& p) { friend_hold(p, "torch"); p.afflicted.a.left[engine::kBurning] = p.afflicted.a.left[engine::kBleeding] = 9.0f; }, still_there, true}};
}

// --- in the window ---------------------------------------------------------------------

int g_friends_want = 0;                      // --friends <n>
struct Friend {
    engine::player::Player here;             // what the host has of them, and all there is of one it moves
    std::unique_ptr<ElsewhereFriend> away;
    size_t thing = 0;
    float  t = -1.0f;                        // into it; under 0 between two
    engine::player::Player& self() { return away ? away->p : here; }
};
std::vector<std::unique_ptr<Friend> > g_friends;
const char* const kFriendNames[3] = {"Theseus", "Ariadne", "Orpheus"};

void friends_frame(float dt) {
    using engine::player::Player;
    static const std::vector<FriendThing> things = friend_things();
    const int want = (std::max)(0, (std::min)(3, g_friends_want));
    while (int(g_friends.size()) > want) {
        leave_world(g_friends.back()->here);
        g_friends.pop_back();
    }
    if (dt <= 0.0f || !g_walk || !g_surv_ok || loading_blocks()) return;
    // Round the player, ahead of where they first stood: a place each.
    auto spot = [&](size_t i, float at[2]) {
        const float a = 0.9f * (float(i) - 0.5f * float(want - 1));
        at[0] = g_feet[0] + 3.6f * std::sin(a);
        at[1] = g_feet[2] + 3.6f * std::cos(a);
    };
    auto put = [&](Friend& f, size_t i) {
        Player& p = f.self();
        float at[2];
        spot(i, at);
        p.feet[0] = at[0];
        p.feet[2] = at[1];
        p.feet[1] = friend_ground(at[0], at[1]);
        g_feed.let_jump(p.id);
    };
    while (int(g_friends.size()) < want) {
        const size_t i = g_friends.size();
        g_friends.emplace_back(new Friend);
        Friend& f = *g_friends.back();
        f.here.id = (hosting_wanted() ? 10 : 2) + int(i);      // a guest is one of the first
        f.here.name = kFriendNames[i];
        f.here.on_foot = true;
        f.here.elsewhere = i % 2 == 1;
        f.thing = i * things.size() / 3;
        join_world(f.here);
        if (f.here.elsewhere) {
            f.away.reset(new ElsewhereFriend);
            f.away->open(f.here.id, f.here.name);
            g_feed.join(f.here.id);
        }
        put(f, i);
        const char* const clothes[3][4] = {{"wool_tunic", "wool_leggings", "leather_boots", "leather_cap"}, {"leather_tunic", "leather_trousers", "leather_boots", "wool_hood"},
                                           {"wool_tunic", "leather_trousers", "wool_wraps", "leather_cap"}};
        for (const char* c : clothes[i]) friend_wear(f.self(), c);
    }
    const float sea = g_world.ground().table().sea_level;
    for (size_t i = 0; i < g_friends.size(); ++i) {
        Friend& f = *g_friends[i];
        Player& p = f.self();
        if (f.away && f.here.surv.dead()) f.here.surv.respawn();
        if (f.away) p.flinched += dt;
        friend_clocks(p, dt);
        float at[2];
        spot(i, at);
        const float dx = at[0] - p.feet[0], dz = at[1] - p.feet[2], far_off = std::hypot(dx, dz);
        if (far_off > 40.0f) { friend_quiet(p); f.t = -1.0f; put(f, i); }
        if (f.t < 0.0f) {
            // To their place, and then the next thing.
            const bool go = far_off > 1.2f;
            p.speed = !go ? 0.0f : far_off > 5.0f ? 5.0f : 1.4f;
            const float turn = std::remainder((go ? std::atan2(dx, dz) : std::atan2(g_feet[0] - p.feet[0], g_feet[2] - p.feet[2])) - p.yaw, 6.2831853f);
            p.yaw += (std::max)(-8.0f * dt, (std::min)(8.0f * dt, turn));
            p.feet[0] += std::sin(p.yaw) * p.speed * dt;
            p.feet[2] += std::cos(p.yaw) * p.speed * dt;
            if (!go && std::fabs(turn) < 0.1f && !p.swimming) {
                friend_quiet(p);
                p.surv.respawn();                              // being alight is real to one the host moves
                things[f.thing].go(p);
                f.t = 0.0f;
            }
        } else {
            things[f.thing].keep(p, f.t, dt);
            f.t += dt;
            if (f.t > things[f.thing].length + 0.4f || far_off > 12.0f) {
                friend_quiet(p);
                f.t = -1.0f;
                f.thing = (f.thing + 1) % things.size();
            }
        }
        const float ground = friend_ground(p.feet[0], p.feet[2]);
        p.swimming = ground < sea - 1.35f;
        p.grounded = !p.swimming;
        p.feet[1] = p.swimming ? sea - 1.35f : ground;
        if (f.away) f.away->speak(dt);
    }
}

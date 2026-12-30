#include "engine/server/company.h"

#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/physics/physics_world.h"
#include "engine/progress/progression.h"
#include "engine/progress/world_clock.h"
#include "engine/server/helm.h"
#include "engine/server/host.h"
#include "engine/server/link.h"
#include "engine/server/night.h"
#include "engine/server/simulation.h"
#include "engine/server/story.h"
#include "engine/world/game_world.h"
#include "engine/world/sun.h"

#include <cstdio>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>

namespace engine {
namespace server {

using player::Player;

uint64_t any_number() {
    static std::random_device any;
    static uint64_t n = 0;
    uint64_t r = 0;
    while (!r) r = (uint64_t(any()) << 32 | any()) ^ uint64_t(std::chrono::system_clock::now().time_since_epoch().count()) * 0x9E3779B97F4A7C15ull ^ (++n << 40);
    return r;
}

Player* Company::of(int id) const {
    if (w_.players) for (Player* p : *w_.players) if (p->id == id) return p;
    return nullptr;
}
bool Company::asks_for_himself(const Player& p) const { return p.id != w_.me && w_.link->wired(p.id); }

void Company::wire(const World& w) {
    w_ = w;
    Host& H = *w_.host;
    Feed& F = *w_.feed;
    H.init(*w_.world, *w_.sim, *w_.builds, *w_.mining);
    H.set_vessels(*w_.vessels);
    H.set_logs(*w_.lent);
    H.set_story(*w_.story);
    w_.lent->init(w_.sim->felling, *w_.physics, F.bodies, w_.world->ground().params().sea_level);
    w_.lent->bed = [this](float x, float z) { return w_.world->ground().height(x, z); };
    w_.lent->where = [this](int id, float feet[3]) {
        const Player* p = of(id);
        if (!p || !p->on_foot) return false;
        for (int k = 0; k < 3; ++k) feet[k] = p->feet[k];
        return true;
    };
    w_.lent->tell = [this](int id, const Event& e) { w_.link->post(id, e); };
    H.helmed = [this](uint32_t id, int player) {
        const build::Raft* r = w_.vessels->find(id);
        if (!r || player == 0 || player == w_.me) { w_.feed->bodies.leave_helm(id); return; }
        w_.feed->bodies.take_helm(id, Helm::there(*r), w_.feed->time());
    };
    H.crewed = [this](uint32_t id, int but) {
        for (const Player* p : *w_.players) if (p->id != but && p->deck == id) return true;
        return false;
    };
    H.body = [this](int id, Host::Body& b) {
        const Player* p = of(id);
        if (!p) return false;
        for (int k = 0; k < 3; ++k) b.feet[k] = b.at[k] = p->feet[k];
        b.radius = w_.physics->character_radius();
        return true;
    };
    H.placed = [this](int player, int type, const float at[3]) {
        if (*w_.script_on && (!w_.story->with(player) || w_.story->in(player))) w_.script->piece_placed((*w_.builds->table())[type].id, at, player);
    };
    H.look = [this](int id, const PersonState& s, double when) { w_.looks->set(id, s, w_.feed->bodies.look(id, s, when, w_.feed->time())); };
    H.named = [this](int id) { return party.name(id); };
    H.woke = [this](int id, const float at[3]) { if (id != w_.me) w_.feed->let_jump(id, at); };
    H.can_sleep = [this](uint32_t bed) { return can_sleep ? can_sleep(bed) : sleep_refusal(*w_.sim, *w_.builds, *w_.clock, *w_.items, bed).empty(); };
    H.pinged = [this](int id, const float at[3]) {
        // One of each at a time, however fast they come.
        float& wait = pings_[id];
        if (wait > 0.0f) return;
        wait = 0.2f;
        for (const auto& p : joined) {
            if (p->id == id) continue;
            Event e;
            e.tell = Tell::Ping;
            e.player = id;
            for (int k = 0; k < 3; ++k) e.at[k] = at[k];
            w_.link->post(p->id, e);
        }
        if (id != w_.me && pinged) pinged(id, at);
    };
    F.bodies.steers = [this](int player, uint32_t id) { const build::Raft* r = w_.vessels->find(id); return r && r->helm == player; };
    F.bodies.deck = [this](uint32_t id, const float on[3], float at[3]) { return w_.vessels->deck(id, on, at); };
    F.where = [this](int id, float at[2]) {
        const Player* p = of(id);
        if (p) { at[0] = p->feet[0]; at[1] = p->feet[2]; }
        return p != nullptr;
    };
    w_.story->tell = [this](int id, const Event& e) { w_.link->post(id, e); };
    w_.link->init(H);
    w_.link->on_amiss = [this](int id, What what, uint64_t key) { w_.feed->amiss(id, what, key); };
    w_.link->on_places = [this](int id, bool up, const Places& p) { if (up) w_.feed->bodies.take(id, p, w_.feed->time()); };
}

// --- in and out ------------------------------------------------------------------------------

uint64_t Company::run() {
    if (!run_) run_ = any_number();
    return run_;
}
void Company::rewound() {
    run_ = 0;
    party.set_run(run(), w_.story->book());
}

void Company::drop(Player& p) {
    w_.feed->leave(p.id);
    w_.link->forget(p.id);
    if (w_.world->drops().ready()) w_.world->drops().let_all_fall(p.id);
    std::vector<Player*>& all = *w_.players;
    all.erase(std::remove(all.begin(), all.end(), &p), all.end());
    senses_.erase(p.id);
    pings_.erase(p.id);
}

bool Company::open(const std::string& at, const Terms& ours, Welcome w, std::string& err) {
    party.came = [this](int id, const std::string& name, const float to[3]) {
        joined.emplace_back(new Player);
        Player& p = *joined.back();
        p.id = id;
        p.name = name;
        p.elsewhere = true;
        for (int k = 0; k < 3; ++k) p.feet[k] = to[k];
        if (enter) enter(p); else w_.players->push_back(&p);
        w_.story->come(id);
        w_.feed->join(id);
        w_.feed->let_jump(id, to);
        if (say) say(name + " is coming into your world");
        if (note) note("came: " + name + " as " + std::to_string(id));
    };
    party.went = [this](int id, const std::string& name, bool lost) {
        for (size_t i = 0; i < joined.size(); ++i) {
            if (joined[i]->id != id) continue;
            if (leave) leave(*joined[i]); else drop(*joined[i]);
            w_.story->gone(id);
            joined.erase(joined.begin() + std::ptrdiff_t(i));
            break;
        }
        if (say) say(lost ? "The line to " + name + " was lost" : name + " has left your world");
        // They have kept what they left with: so has the world, then.
        if (!lost && left) left();
        if (note) note(std::string(lost ? "lost: " : "left: ") + name);
    };
    party.turned_away = [this](const std::string& whose, const std::string& why) {
        if (note) note("turned away: " + whose + ": " + why);
        if (say) say("Somebody could not join: " + why);
    };
    w.run = run();
    w.book = w_.story->book();
    return party.open(at, *w_.link, ours, w, err);
}

void Company::close() {
    drain(1.5f);
    party.close();
}

void Company::saved() {
    for (const auto& p : joined) {
        Event e;
        e.tell = Tell::Save;
        e.upto = w_.host->done(p->id);
        w_.link->tell(p->id, e);
    }
}

void Company::drain(float most_s) {
    for (float t = 0.0f; t < most_s; t += 0.01f) {
        size_t waits = 0;
        for (const auto& p : joined) waits += w_.link->backlog(p->id);
        if (!waits) return;
        party.update(0.01f);
        w_.link->update(0.01f);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void Company::bolt(float x, float z) {
    for (const auto& p : joined) {
        Event e;
        e.tell = Tell::Strike;
        e.at[0] = x;
        e.at[2] = z;
        w_.link->post(p->id, e);
    }
}

// --- a frame ----------------------------------------------------------------------------------

void Company::frame(float dt) {
    for (auto& w : pings_) w.second = (std::max)(0.0f, w.second - dt);
    nights(dt);
    if (!party.is_open()) return;
    party.update(dt);
    // Whoever never says he has heard is sent the same for ever, and more kept for him.
    for (size_t i = joined.size(); i-- > 0;)
        if (i < joined.size() && w_.link->overdue(joined[i]->id) > 25.0f) party.send_away(joined[i]->id, "nothing reaches you");
    for (size_t i = joined.size(); i-- > 0;)
        if (i < joined.size() && w_.link->over(joined[i]->id) > 5.0f * Link::kWords) party.send_away(joined[i]->id, "you send more than can be read");
    words();
}

// What there is to tell those at another machine: a line to read.
void Company::words() {
    for (const auto& p : joined) {
        if (!asks_for_himself(*p)) continue;
        for (const std::string& s : p->said) {
            Event e;
            e.tell = Tell::Said;
            e.text = sendable(s, kMaxSaid);
            w_.link->post(p->id, e);
        }
        p->said.clear();
    }
}

int Company::lying() const { return w_.host->night.abed(); }

// THE NIGHT (night.h): who is in bed, told to everybody, and gone with half of them.
void Company::nights(float dt) {
    Night& N = w_.host->night;
    int people = 0;
    for (const Player* p : *w_.players) people += p->on_foot && !p->surv.dead() ? 1 : 0;
    std::vector<int> slept;
    for (const auto& p : joined) if (N.lies(p->id) && w_.story->in(p->id)) slept.push_back(p->id);
    if (N.update(dt, people, morning(*w_.clock, *w_.items))) {
        if (night_passes) night_passes();
        // What a first night earns is the script's (docs/adr-022).
        if (*w_.script_on) for (int id : slept) w_.script->slept(id);
    }
    // Whoever has just lain down, by name, to those who are up.
    for (Player* p : *w_.players) {
        if (!N.lies(p->id)) { lay_.erase(p->id); continue; }
        if (!lay_.insert(p->id).second) continue;
        for (Player* o : *w_.players)
            if (o != p && !N.lies(o->id)) {
                const std::string line = (p->id == w_.me && my_name ? *my_name : p->name) + " is in bed";
                if (tell) tell(*o, line); else o->said.push_back(line);
            }
    }
    const int now[3] = {N.abed(), Night::wanted(people), N.passing() ? 1 : 0};
    if (now[0] == night_[0] && now[1] == night_[1] && now[2] == night_[2]) return;
    for (int k = 0; k < 3; ++k) night_[k] = now[k];
    for (const auto& p : joined) {
        Event e;
        e.tell = Tell::Night;
        e.abed = now[0];
        e.wanted = now[1];
        e.passing = now[2] != 0;
        w_.link->post(p->id, e);
    }
    if (night_told) night_told(now[0], now[1], now[2] != 0);
}

// Those another machine moves, where it last said they are: what the world does to them, and
// what they can reach, goes by that.
void Company::elsewhere() {
    for (Player* p : *w_.players) {
        Place b;
        double when = 0.0;
        if (!p->elsewhere || !w_.feed->bodies.at(p->id, b, when)) continue;
        float at[3];
        if (!w_.feed->bodies.world(b, at)) continue;      // she is gone, and they have yet to say where that leaves them
        const build::Raft* on = w_.vessels->find(b.on);
        for (int k = 0; k < 3; ++k) { p->feet[k] = at[k]; p->deck_at[k] = b.pos[k]; }
        p->deck = b.on;
        p->deck_yaw = b.yaw;
        p->yaw = b.yaw + (on ? on->yaw : 0.0f);
        p->pitch = b.pitch;
        p->speed = b.speed;
        p->crouch = b.crouched;
        p->grounded = b.grounded;
        p->swimming = b.swimming;
        const auto l = w_.looks->all.find(p->id);
        p->on_foot = l != w_.looks->all.end() && l->second.is.there;
    }
}

// HOW LIGHT IT IS ON THEM, with no picture to measure: the day's by the hour and the cloud,
// if there is sky over them, and what fires and torches there are.
float Company::light_on(const Player& p) const {
    const float chest[3] = {p.feet[0], p.feet[1] + 1.2f, p.feet[2]}, up[3] = {0.0f, 1.0f, 0.0f};
    int prop = 0;
    const bool open = w_.physics->probe_ray(chest, up, 60.0f, prop) < 0.0f;
    float lux = sun::daylight(w_.clock->hour(), (std::min)(1.0f, w_.world->sea_state() / 0.85f)) * (open ? 1.0f : 0.02f);
    auto shines = [&](const float at[3], float lumens, float range) {
        const float d2 = (at[0] - chest[0]) * (at[0] - chest[0]) + (at[1] - chest[1]) * (at[1] - chest[1]) + (at[2] - chest[2]) * (at[2] - chest[2]);
        if (d2 >= range * range) return;
        const float k = 1.0f - d2 / (range * range);
        lux += lumens / (12.566371f * (std::max)(d2, 0.25f)) * k * k;
    };
    if (const build::PieceTable* t = w_.builds->table())
        for (const build::Placed& q : w_.builds->pieces()) {
            const build::PieceDef& d = (*t)[int(q.type)];
            if (d.burns() && !(d.fuelled() && q.out)) shines(q.pos, d.light_lumens, d.light_range);
        }
    for (const Player* o : *w_.players) {
        const auto l = w_.looks->all.find(o->id);
        if (l == w_.looks->all.end() || !l->second.is.lit) continue;
        const float hand[3] = {o->feet[0] + 0.3f, o->feet[1] + 1.5f, o->feet[2]};
        shines(hand, 200.0f, 14.0f);
    }
    return lux;
}

void Company::senses(float dt) {
    for (Player* p : *w_.players) {
        if (!p->elsewhere) continue;
        Sense& s = senses_[p->id];
        player::StealthInput in;
        in.body = p->on_foot;
        if (p->on_foot) {
            if ((s.look_again -= dt) <= 0.0f) { s.look_again = 0.25f; s.lux = light_on(*p); }
            in.speed = p->speed;
            in.crouching = p->crouch;
            in.swimming = p->swimming;
            in.grounded = p->grounded;
            in.wading = !p->swimming && p->feet[1] < w_.world->ground().params().sea_level - 0.25f;
            in.lux = s.lux;
            // A landing, from the highest they were; and a swing, as it begins.
            const bool air = !p->grounded && !p->swimming && p->deck == 0;
            if (air) s.peak = s.air ? (std::max)(s.peak, p->feet[1]) : p->feet[1];
            else if (s.air && s.peak - p->feet[1] > 0.4f) in.landed_m = s.peak - p->feet[1];
            s.air = air;
            Place b;
            double when = 0.0;
            if (w_.feed->bodies.at(p->id, b, when)) {
                in.swung = b.act == Act::Swing && (s.act != int(Act::Swing) || b.act_t < s.act_t - 0.1f);
                s.act = int(b.act);
                s.act_t = b.act_t;
            }
        }
        p->stealth.update(dt, in);
        // What they have come upon already is still to be said.
        if (!p->on_foot || (w_.story->with(p->id) && !w_.story->in(p->id))) continue;
        if (std::hypot(p->feet[0] - p->looked[0], p->feet[2] - p->looked[1]) < look_step_m) continue;
        p->looked[0] = p->feet[0];
        p->looked[1] = p->feet[2];
        come_upon(*p);
    }
}

void Company::come_upon(Player& p) {
    if (!w_.sites) return;
    const uint32_t fid = w_.world->ground().field_id();
    for (const progress::SiteInfo& s : *w_.sites) {
        const float dx = s.x - p.feet[0], dz = s.z - p.feet[2];
        if (dx * dx + dz * dz > discover_m * discover_m) continue;
        if (!(w_.story->with(p.id) ? w_.story->found(p.id, s.id) : p.surv.discover(fid, s.id))) continue;
        if (*w_.script_on) w_.script->site_discovered(s, p.id);
        w_.story->flush();
    }
}

}  // namespace server
}  // namespace engine

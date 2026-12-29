#include "engine/mobs/minds.h"

#include "engine/mobs/locomotion.h"
#include "engine/nav/nav_world.h"

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {
namespace mobs {

namespace {

const char* kMeta = "biomes.creature";
const char* kLogPath = "build/creature_log.txt";

uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Where its eyes are, over its feet, by size class: a sheep does not look
// out from a man's height.
float eye_height(Size s) {
    switch (s) {
        case Size::Small: return 0.7f;
        case Size::Large: return 2.2f;
        case Size::Giant: return 4.6f;
        case Size::Human:
        default: return 1.6f;
    }
}

int traceback(lua_State* L) {
    luaL_traceback(L, L, lua_tostring(L, 1), 1);
    return 1;
}

}  // namespace

// The creature handle's methods. Each finds its creature by id, so a handle
// kept past its creature's freezing raises an error rather than touching
// freed memory.
struct MindsApi {
    static Minds* self(lua_State* L) { return static_cast<Minds*>(lua_touserdata(L, lua_upvalueindex(1))); }
    static uint32_t id_of(lua_State* L) { return *static_cast<uint32_t*>(luaL_checkudata(L, 1, kMeta)); }
    static Mob& mob(lua_State* L) {
        const uint32_t id = id_of(L);
        Mob* m = self(L)->creatures_->find_live(id);
        if (!m) luaL_error(L, "creature %d is not live", int(id));
        return *m;
    }
    static int push3(lua_State* L, const float v[3]) {
        lua_pushnumber(L, v[0]);
        lua_pushnumber(L, v[1]);
        lua_pushnumber(L, v[2]);
        return 3;
    }
    static int id(lua_State* L) { lua_pushinteger(L, lua_Integer(mob(L).id)); return 1; }
    static int kind(lua_State* L) {
        const Mob& m = mob(L);
        lua_pushstring(L, self(L)->table_->kinds[size_t(m.kind)].id.c_str());
        return 1;
    }
    static int pos(lua_State* L) { return push3(L, mob(L).pos); }
    static int home(lua_State* L) { return push3(L, mob(L).home); }
    static int yaw(lua_State* L) { lua_pushnumber(L, mob(L).yaw); return 1; }
    static int state(lua_State* L) { lua_pushinteger(L, mob(L).state); return 1; }
    static int set_state(lua_State* L) {
        Mob& m = mob(L);
        const int s = int(luaL_checkinteger(L, 2));
        if (s != m.state) {
            m.state = s;
            m.state_t = 0.0f;
        }
        return 0;
    }
    static int state_time(lua_State* L) { lua_pushnumber(L, mob(L).state_t); return 1; }
    static int mark(lua_State* L) { return push3(L, mob(L).mark); }
    static int set_mark(lua_State* L) {
        Mob& m = mob(L);
        for (int k = 0; k < 3; ++k) m.mark[k] = float(luaL_checknumber(L, 2 + k));
        return 0;
    }
    static int move_to(lua_State* L) {
        Mob& m = mob(L);
        for (int k = 0; k < 3; ++k) m.goal[k] = float(luaL_checknumber(L, 2 + k));
        const char* g = luaL_optstring(L, 5, "walk");
        m.gait = std::strcmp(g, "run") == 0 ? 2 : 1;
        return 0;
    }
    static int stop(lua_State* L) { mob(L).gait = 0; return 0; }
    static int moving(lua_State* L) { lua_pushboolean(L, mob(L).gait != 0); return 1; }
    static int face(lua_State* L) {
        Mob& m = mob(L);
        self(L)->loco_->face(m, float(luaL_checknumber(L, 2)), float(luaL_checknumber(L, 3)));
        return 0;
    }
    static int player(lua_State* L) {
        const Mob& m = mob(L);
        const Minds::Player* p = self(L)->player_for(m);
        if (!p) { lua_pushnil(L); return 1; }
        return push3(L, p->feet);
    }
    static int player_distance(lua_State* L) {
        const Mob& m = mob(L);
        const Minds::Player* p = self(L)->player_for(m);
        if (!p) { lua_pushnil(L); return 1; }
        const float dx = p->feet[0] - m.pos[0], dy = p->feet[1] - m.pos[1], dz = p->feet[2] - m.pos[2];
        lua_pushnumber(L, std::sqrt(dx * dx + dy * dy + dz * dz));
        return 1;
    }
    static float random01(Minds* M, const Mob& m) {
        Minds::Mind& d = M->minds_[m.id];
        return float(mix(uint64_t(m.id) * 0x9E3779B1u ^ (uint64_t(++d.rolls) << 32)) >> 40) / float(1ull << 24);
    }
    static int random(lua_State* L) {
        const Mob& m = mob(L);
        lua_pushnumber(L, random01(self(L), m));
        return 1;
    }
    static int random_point(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        const float r = float(luaL_optnumber(L, 2, 15.0));
        if (!M->nav_) { lua_pushnil(L); return 1; }
        // About home, or about (x, z) when given (ADR-017: a herd wanders
        // about its own middle, not back towards what it ran from).
        float cx = m.home[0], cy = m.home[1], cz = m.home[2];
        if (lua_gettop(L) >= 4) {
            cx = float(luaL_checknumber(L, 3));
            cz = float(luaL_checknumber(L, 4));
            cy = m.pos[1];
        }
        for (int t = 0; t < 6; ++t) {
            const float a = random01(M, m) * 6.2831853f, d = r * std::sqrt(random01(M, m));
            const float p[3] = {cx + std::sin(a) * d, cy, cz + std::cos(a) * d};
            const float ext[3] = {2.0f, 6.0f, 2.0f};
            float q[3];
            if (M->nav_->nearest(p, ext, M->loco_->include_for(m.kind) & nav::kFlagWalk, q)) return push3(L, q);
        }
        lua_pushnil(L);
        return 1;
    }
    static int health(lua_State* L) { lua_pushnumber(L, mob(L).health); return 1; }
    static int max_health(lua_State* L) {
        const Mob& m = mob(L);
        lua_pushnumber(L, mob_max_health(*self(L)->table_, m));
        return 1;
    }
    static int stars(lua_State* L) { lua_pushinteger(L, mob(L).stars); return 1; }
    static int attack(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        const Minds::Player* p = M->player_for(m);
        lua_pushboolean(L, M->combat_ && M->combat_->begin(m, 0, p ? p->id : 1));
        return 1;
    }
    static int attacking(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        lua_pushboolean(L, M->combat_ && M->combat_->winding_up(m.id));
        return 1;
    }
    static int attack_reach(lua_State* L) {
        const Mob& m = mob(L);
        const CreatureKind::Attack& a = self(L)->table_->kinds[size_t(m.kind)].attack;
        lua_pushnumber(L, a.damage > 0.0f ? a.reach_m : 0.0);
        return 1;
    }
    // --- among creatures (ADR-017 decision 4) ---------------------------------
    static int attack_creature(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        const uint32_t t = uint32_t(luaL_checkinteger(L, 2));
        const bool ok = M->combat_ && t != m.id && M->creatures_->find_live(t) && M->combat_->begin(m, t);
        lua_pushboolean(L, ok);
        return 1;
    }
    static int creature(lua_State* L) {
        mob(L);
        Minds* M = self(L);
        const Mob* o = M->creatures_->find_live(uint32_t(luaL_checkinteger(L, 2)));
        if (!o) { lua_pushnil(L); return 1; }
        push3(L, o->pos);
        lua_pushstring(L, M->table_->kinds[size_t(o->kind)].id.c_str());
        return 4;
    }
    static int on_fire(lua_State* L) {
        const OnFire f = self(L)->table_->kinds[size_t(mob(L).kind)].on_fire;
        lua_pushstring(L, f == OnFire::Water ? "water" : f == OnFire::Panic ? "panic" : "fight");
        return 1;
    }
    // Rings outward, so the first found is about the nearest. Deep enough to
    // put a fire out (0.25 m, conditions_frame) with a little over.
    static int water(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        const float r = float(luaL_optnumber(L, 2, 20.0));
        if (M->nav_ && m.pos[1] < M->sea_ + r)
            for (float d = 3.0f; d <= r; d += 3.0f)
                for (int k = 0; k < 12; ++k) {
                    const float a = (float(k) + 0.5f * float(int(d / 3.0f) & 1)) * 0.5235988f;
                    const float p[3] = {m.pos[0] + std::sin(a) * d, M->sea_ - 0.6f, m.pos[2] + std::cos(a) * d};
                    const float ext[3] = {1.5f, 0.5f, 1.5f};
                    float q[3];
                    if (M->nav_->nearest(p, ext, M->loco_->include_for(m.kind), q) && q[1] < M->sea_ - 0.35f) return push3(L, q);
                }
        lua_pushnil(L);
        return 1;
    }
    static int flee_from(lua_State* L) {
        Mob& m = mob(L);
        Minds* M = self(L);
        const float tx = float(luaL_checknumber(L, 2)), tz = float(luaL_checknumber(L, 3));
        const float dist = float(luaL_optnumber(L, 4, 30.0));
        const char* g = luaL_optstring(L, 5, "run");
        if (!M->nav_) { lua_pushboolean(L, 0); return 1; }
        float ax = m.pos[0] - tx, az = m.pos[2] - tz;
        float al = std::sqrt(ax * ax + az * az);
        if (al < 1e-3f) { ax = std::sin(m.yaw); az = std::cos(m.yaw); al = 1.0f; }
        ax /= al;
        az /= al;
        // Straight away first, then fanning out either side: a cliff or the
        // sea behind it still leaves a way round. Each candidate must end
        // FURTHER from the threat than it is now.
        static const float kTurn[] = {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 1.5f, -1.5f};
        const unsigned short inc = M->loco_->include_for(m.kind) & nav::kFlagWalk;
        for (float a : kTurn) {
            const float c = std::cos(a), sn = std::sin(a);
            const float dx = ax * c - az * sn, dz = ax * sn + az * c;
            const float p[3] = {m.pos[0] + dx * dist, m.pos[1], m.pos[2] + dz * dist};
            const float ext[3] = {4.0f, 8.0f, 4.0f};
            float q[3];
            if (!M->nav_->nearest(p, ext, inc, q)) continue;
            const float nx = q[0] - tx, nz = q[2] - tz;
            if (nx * nx + nz * nz <= al * al + 4.0f) continue;
            for (int k = 0; k < 3; ++k) m.goal[k] = q[k];
            m.gait = std::strcmp(g, "walk") == 0 ? 1 : 2;
            lua_pushboolean(L, 1);
            return 1;
        }
        lua_pushboolean(L, 0);
        return 1;
    }
    static int kin(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        const float r = float(luaL_optnumber(L, 2, 20.0));
        float c[3] = {0, 0, 0};
        int n = 0;
        for (const Mob& o : M->creatures_->live()) {
            if (o.id == m.id || o.kind != m.kind) continue;
            const float dx = o.pos[0] - m.pos[0], dz = o.pos[2] - m.pos[2];
            if (dx * dx + dz * dz > r * r) continue;
            for (int k = 0; k < 3; ++k) c[k] += o.pos[k];
            ++n;
        }
        if (!n) { lua_pushnil(L); return 1; }
        for (int k = 0; k < 3; ++k) c[k] /= float(n);
        push3(L, c);
        lua_pushinteger(L, n);
        return 4;
    }
    static int alarm(lua_State* L) {
        const Mob& m = mob(L);
        Minds* M = self(L);
        const float r = float(luaL_checknumber(L, 2));
        const float t[3] = {float(luaL_checknumber(L, 3)), float(luaL_checknumber(L, 4)), float(luaL_checknumber(L, 5))};
        if (M->alarming_) { lua_pushinteger(L, 0); return 1; }
        // Copy the ids first: a hook may move things about, and the list is
        // the creatures' own.
        std::vector<uint32_t> told;
        for (const Mob& o : M->creatures_->live()) {
            if (o.id == m.id || o.kind != m.kind) continue;
            const float dx = o.pos[0] - m.pos[0], dz = o.pos[2] - m.pos[2];
            if (dx * dx + dz * dz <= r * r) told.push_back(o.id);
        }
        const uint32_t from = m.id;
        M->alarming_ = true;
        static const char* const kAlarm[] = {"x", "y", "z", "dist", "from"};
        for (uint32_t id : told) {
            Mob* o = M->creatures_->find_live(id);
            if (!o) continue;
            const float dx = t[0] - o->pos[0], dy = t[1] - o->pos[1], dz = t[2] - o->pos[2];
            const float ev[5] = {t[0], t[1], t[2], std::sqrt(dx * dx + dy * dy + dz * dz), float(from)};
            M->call(o->kind, "on_alarm", *o, 5, ev, kAlarm);
        }
        M->alarming_ = false;
        lua_pushinteger(L, lua_Integer(told.size()));
        return 1;
    }
    static int set_anim(lua_State* L) {
        Mob& m = mob(L);
        const char* a = luaL_checkstring(L, 2);
        m.anim = std::strcmp(a, "graze") == 0 ? 1 : (std::strcmp(a, "alert") == 0 ? 2 : 0);
        return 0;
    }
    static int fears_player(lua_State* L) {
        const Mob& m = mob(L);
        lua_pushboolean(L, self(L)->table_->kinds[size_t(m.kind)].fears.player);
        return 1;
    }
    static int hunts_player(lua_State* L) {
        const Mob& m = mob(L);
        lua_pushboolean(L, self(L)->table_->kinds[size_t(m.kind)].hunts.player);
        return 1;
    }
    static int log(lua_State* L) {
        const Mob& m = mob(L);
        char head[64];
        std::snprintf(head, sizeof head, "#%u: ", m.id);
        self(L)->log(head + std::string(luaL_checkstring(L, 2)));
        return 0;
    }
};

Minds::~Minds() { shutdown(); }

void Minds::shutdown() {
    if (L_) lua_close(L_);
    L_ = nullptr;
    minds_.clear();
    scripted_.clear();
}

void Minds::log(const std::string& s) {
    if (FILE* f = std::fopen(kLogPath, "a")) {
        std::fprintf(f, "%s\n", s.c_str());
        std::fclose(f);
    }
}

bool Minds::init(const CreatureTable* t, Creatures* c, Locomotion* loco, nav::NavWorld* nav, Combat* combat,
                 std::string& error) {
    shutdown();
    table_ = t;
    creatures_ = c;
    loco_ = loco;
    nav_ = nav;
    combat_ = combat;
    if (combat_) combat_->set_table(t);
    std::remove(kLogPath);
    L_ = luaL_newstate();
    luaL_openlibs(L_);
    lua_pushstring(L_, "game/scripts/?.lua;game/scripts/creatures/?.lua");
    lua_setglobal(L_, "CREATURE_PATH");
    luaL_dostring(L_, "package.path = CREATURE_PATH .. ';' .. package.path");

    // The handle's metatable: methods with this Minds as their upvalue.
    static const luaL_Reg kMethods[] = {
        {"id", MindsApi::id}, {"kind", MindsApi::kind}, {"pos", MindsApi::pos}, {"home", MindsApi::home},
        {"yaw", MindsApi::yaw}, {"state", MindsApi::state}, {"set_state", MindsApi::set_state},
        {"state_time", MindsApi::state_time}, {"mark", MindsApi::mark}, {"set_mark", MindsApi::set_mark},
        {"move_to", MindsApi::move_to}, {"stop", MindsApi::stop}, {"moving", MindsApi::moving},
        {"face", MindsApi::face}, {"player", MindsApi::player}, {"player_distance", MindsApi::player_distance},
        {"random", MindsApi::random}, {"random_point", MindsApi::random_point}, {"log", MindsApi::log},
        {"health", MindsApi::health}, {"max_health", MindsApi::max_health},
        {"stars", MindsApi::stars},
        {"attack", MindsApi::attack}, {"attacking", MindsApi::attacking},
        {"attack_reach", MindsApi::attack_reach},
        {"attack_creature", MindsApi::attack_creature}, {"creature", MindsApi::creature},
        {"flee_from", MindsApi::flee_from}, {"kin", MindsApi::kin}, {"alarm", MindsApi::alarm},
        {"fears_player", MindsApi::fears_player}, {"hunts_player", MindsApi::hunts_player},
        {"set_anim", MindsApi::set_anim}, {"on_fire", MindsApi::on_fire}, {"water", MindsApi::water},
        {nullptr, nullptr}};
    luaL_newmetatable(L_, kMeta);
    lua_newtable(L_);
    lua_pushlightuserdata(L_, this);
    luaL_setfuncs(L_, kMethods, 1);
    lua_setfield(L_, -2, "__index");
    lua_pop(L_, 1);

    // Every kind's script: a table of hooks, kept in the registry by kind.
    lua_newtable(L_);
    // One more past the last kind: what runs any of them that is alight.
    scripted_.assign(t->kinds.size() + 1, false);
    bool ok = true;
    for (size_t k = 0; k <= t->kinds.size(); ++k) {
        const std::string sc = k < t->kinds.size() ? t->kinds[k].script : std::string("creatures/on_fire.lua");
        if (sc.empty()) continue;
        const std::string path = "game/scripts/" + sc;
        lua_pushcfunction(L_, traceback);
        if (luaL_loadfile(L_, path.c_str()) != LUA_OK || lua_pcall(L_, 0, 1, -2) != LUA_OK) {
            const std::string e = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?";
            log(path + ": " + e);
            if (ok) error = path + ": " + e;
            ok = false;
            lua_pop(L_, 2);
            continue;
        }
        if (!lua_istable(L_, -1)) {
            log(path + ": does not return a table of hooks");
            if (ok) error = path + ": does not return a table";
            ok = false;
            lua_pop(L_, 2);
            continue;
        }
        lua_rawseti(L_, -3, lua_Integer(k));   // kinds[k] = the table
        lua_pop(L_, 1);                        // the traceback
        scripted_[k] = true;
    }
    lua_setfield(L_, LUA_REGISTRYINDEX, "biomes.kinds");
    return ok;
}

const Minds::Mind* Minds::mind(uint32_t id) const {
    const auto it = minds_.find(id);
    return it == minds_.end() ? nullptr : &it->second;
}

double Minds::unaware_s(const Mob& m, int player) const {
    const auto it = minds_.find(m.id);
    if (it == minds_.end() || it->second.serial != m.serial) return 1e9;
    double at = it->second.all_noticed;
    for (const auto& n : it->second.noticed)
        if (player == 0 || n.first == player) at = (std::max)(at, n.second);
    return clock_ - at;
}

void Minds::notice(Mind& d, int player, double at) {
    for (auto& n : d.noticed)
        if (n.first == player) { n.second = at; return; }
    d.noticed.push_back(std::make_pair(player, at));
}

const Minds::Player* Minds::player_for(const Mob& m) const {
    const Mind* d = mind(m.id);
    const Player* best = nullptr;
    float bd = 0.0f;
    for (const Player& p : players_) {
        if (!p.present) continue;
        if (d && d->who == p.id) return &p;
        const float dx = p.feet[0] - m.pos[0], dy = p.feet[1] - m.pos[1], dz = p.feet[2] - m.pos[2];
        const float q = dx * dx + dy * dy + dz * dz;
        if (!best || q < bd) { best = &p; bd = q; }
    }
    return best;
}

// kinds[kind][hook](handle, ev): `nev` named numbers as an event table, or
// with nev < 0 one plain number (on_think's dt).
void Minds::call(int kind, const char* hook, Mob& m, int nev, const float* ev, const char* const* names,
                 const char* ikey, long long ival, const char* skey, const char* sval) {
    if (!L_ || !scripted(kind)) return;
    const int top = lua_gettop(L_);
    lua_pushcfunction(L_, traceback);
    lua_getfield(L_, LUA_REGISTRYINDEX, "biomes.kinds");
    lua_rawgeti(L_, -1, lua_Integer(kind));
    lua_getfield(L_, -1, hook);
    if (!lua_isfunction(L_, -1)) { lua_settop(L_, top); return; }
    uint32_t* u = static_cast<uint32_t*>(lua_newuserdatauv(L_, sizeof(uint32_t), 0));
    *u = m.id;
    luaL_setmetatable(L_, kMeta);
    int nargs = 1;
    if (nev < 0) {
        lua_pushnumber(L_, ev[0]);
        ++nargs;
    } else if (nev > 0) {
        lua_createtable(L_, 0, nev + 2);
        for (int i = 0; i < nev; ++i) {
            lua_pushnumber(L_, ev[i]);
            lua_setfield(L_, -2, names[i]);
        }
        if (ikey) {
            lua_pushinteger(L_, lua_Integer(ival));
            lua_setfield(L_, -2, ikey);
        }
        if (skey) {
            lua_pushstring(L_, sval ? sval : "");
            lua_setfield(L_, -2, skey);
        }
        ++nargs;
    }
    if (lua_pcall(L_, nargs, 0, top + 1) != LUA_OK) {
        ++errors_;
        if (errors_ <= 50) {
            char head[96];
            std::snprintf(head, sizeof head, "%s.%s #%u: ", size_t(kind) < table_->kinds.size() ? table_->kinds[size_t(kind)].id.c_str() : "on_fire", hook, m.id);
            log(head + std::string(lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?"));
        }
        m.gait = 0;
    }
    lua_settop(L_, top);
}

void Minds::set_alight(Mob& m, bool on) {
    if (!table_) return;
    const int fire = int(table_->kinds.size());
    if (table_->kinds[size_t(m.kind)].on_fire == OnFire::Fight || !scripted(fire)) return;
    const auto it = minds_.find(m.id);
    if (it == minds_.end() || it->second.serial != m.serial || it->second.alight == on) return;
    it->second.alight = on;
    if (on) {
        if (combat_) combat_->drop_swing(m.id);
        call(fire, "on_start", m, 0, nullptr, nullptr);
    } else {
        m.gait = 0;            // its own script says where to now
        it->second.until = 0.0f;
    }
}

void Minds::hurt(Mob& m, float damage, const float from[3], uint32_t attacker, int player) {
    static const char* const kHurt[] = {"damage", "health", "x", "y", "z", "dist"};
    Mind& d = minds_[m.id];
    if (d.serial != m.serial) { d = Mind(); d.serial = m.serial; }   // another creature had this id
    if (!d.awake) {
        d.awake = true;
        call(m.kind, "on_wake", m, 0, nullptr, nullptr);
    }
    // It knows where that came from, whether or not it can see them.
    for (int k = 0; k < 3; ++k) d.seen[k] = from[k];
    if (attacker == 0) {
        notice(d, player, clock_);
        d.who = player;            // whoever strikes it has it
        d.who_seen = d.struck = clock_;
    }
    const float dx = from[0] - m.pos[0], dy = from[1] - m.pos[1], dz = from[2] - m.pos[2];
    const float ev[6] = {damage, m.health, from[0], from[1], from[2],
                         std::sqrt(dx * dx + dy * dy + dz * dz)};
    call(m.kind, "on_hurt", m, 6, ev, kHurt, "attacker", (long long)attacker);
}

void Minds::blow_met(Mob& m, int player, Combat::Met how) {
    static const char* const kNames[] = {"landed", "dist"};
    static const char* const kHow[] = {"missed", "body", "guard", "parry"};
    if (how >= Combat::Met::kCount) return;
    const auto it = minds_.find(m.id);
    if (it == minds_.end() || it->second.serial != m.serial || !it->second.awake || it->second.alight) return;
    ++it->second.blows_met[int(how)];
    float ev[2] = {how == Combat::Met::Missed ? 0.0f : 1.0f, 0.0f};
    for (const Player& p : players_)
        if (p.id == player) ev[1] = std::hypot(std::hypot(p.feet[0] - m.pos[0], p.feet[1] - m.pos[1]), p.feet[2] - m.pos[2]);
    call(m.kind, "on_blow", m, 2, ev, kNames, nullptr, 0, "how", kHow[int(how)]);
}

void Minds::update(float dt, const std::vector<Player>& players, const ClearFn& clear) {
    players_ = players;
    if (!creatures_ || !table_) return;
    std::vector<Mob>& live = creatures_->live();
    // Forget what is no longer live.
    std::unordered_map<uint32_t, bool> alive;
    for (const Mob& m : live) alive[m.id] = true;
    for (auto it = minds_.begin(); it != minds_.end();) it = alive.count(it->first) ? std::next(it) : minds_.erase(it);
    if (dt <= 0.0f) return;
    clock_ += dt;

    static const char* const kSee[] = {"x", "y", "z", "dist"};
    static const char* const kHear[] = {"x", "y", "z", "dist", "db"};
    for (size_t i = 0; i < live.size(); ++i) {
        Mob& m = live[i];
        Mind& d = minds_[m.id];
        if (d.serial != m.serial) { d = Mind(); d.serial = m.serial; }   // another creature had this id
        if (!d.awake) {
            d.awake = true;
            d.until = float(m.id % 7u) * 0.03f;   // out of step with each other
            call(m.kind, "on_wake", m, 0, nullptr, nullptr);
        }
        d.since += dt;
        d.until -= dt;
        if (d.until > 0.0f) continue;
        const Locomotion::Body* b = loco_ ? loco_->body(m.id) : nullptr;
        d.until = (b && b->close) ? 0.2f : 1.0f;
        const float tick = d.since;
        d.since = 0.0f;
        ++d.ticks;

        if (d.alight) {
            d.all_noticed = clock_;     // nobody creeps up on it either
            call(int(table_->kinds.size()), "on_think", m, -1, &tick, nullptr);
            continue;
        }
        const CreatureKind& K = table_->kinds[size_t(m.kind)];
        const uint32_t self_id = m.id;
        // How this creature finds one player.
        struct Sense { const Player* p; bool seeing, hearing; float dist, db; };
        auto sense = [&](const Player& p) {
            Sense s = {&p, false, false, 0.0f, perception::kSilent};
            bool& seeing = s.seeing;
            float& dist = s.dist;
            const float eye[3] = {m.pos[0], m.pos[1] + eye_height(K.size), m.pos[2]};
            const float chest[3] = {p.feet[0], p.feet[1] + 1.2f, p.feet[2]};
            const float to[3] = {chest[0] - eye[0], chest[1] - eye[1], chest[2] - eye[2]};
            dist = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
            const float fwd[3] = {std::sin(m.yaw), 0.0f, std::cos(m.yaw)};
            const float light = perception::light_factor(p.lux, K.dark_gain, light_);
            const float flat[3] = {to[0], 0.0f, to[2]};
            const float h = std::sqrt(to[0] * to[0] + to[2] * to[2]);
            // Grass hides them from out across it, not from beside them or
            // from a slope above (perception::grass_cover).
            const float hide = perception::grass_cover(p.cover, dist, -to[1], h, p.cover_rule);
            const float range = perception::sight_range(K.view_range_m, p.visibility * (1.0f - hide), light);
            // The cone is the HORIZONTAL field of view, and the kind says how
            // far up and down it looks (view_vertical_deg; 90 or more, any
            // way). As a 3D cone, a player on a slope two metres off, or lower
            // down 30 m away, fell out of 45 degrees.
            const bool vertical_ok = K.view_vertical_deg >= 90.0f ||
                                     std::fabs(to[1]) <= h * std::tan(K.view_vertical_deg * 0.017453293f);
            if (dist <= range && perception::in_cone(fwd, flat, K.view_cone_deg) && vertical_ok) {
                // A clear line from the eye, or from a head's width either
                // side of it, to the chest or the head: one point for an eye
                // let a trunk beside the creature blind it to a whole sector.
                const float head[3] = {p.feet[0], p.feet[1] + 1.7f, p.feet[2]};
                const float side[3] = {std::cos(m.yaw) * 0.35f, 0.0f, -std::sin(m.yaw) * 0.35f};
                for (int e = 0; e < 3 && !seeing; ++e) {
                    const float s = e == 0 ? 0.0f : (e == 1 ? 1.0f : -1.0f);
                    const float from[3] = {eye[0] + side[0] * s, eye[1], eye[2] + side[2] * s};
                    seeing = !clear || clear(from, chest) || clear(from, head);
                }
            }
            if (!seeing && perception::hears(p.level_db, dist, K.hear_range_m, K.hear_threshold_db)) {
                s.hearing = true;
                s.db = perception::level_at(p.level_db, dist);
            }
            return s;
        };
        // ... and which of them it minds (minds.h).
        Sense it = {nullptr, false, false, 0.0f, perception::kSilent};
        {
            Sense on = it, seen = it, heard = it;
            const int swinging = combat_ ? combat_->swinging_at(m.id) : 0;
            for (const Player& p : players_) {
                if (!p.present) continue;
                const Sense s = sense(p);
                if (s.seeing || s.hearing) notice(d, p.id, clock_);
                if (p.id == (swinging ? swinging : d.who)) on = s;
                if (s.seeing && (!seen.p || s.dist < seen.dist)) seen = s;
                if (s.hearing && (!heard.p || s.db > heard.db)) heard = s;
            }
            // The one it is on: seen, or lost a moment ago and followed to where it was.
            float on_dist = on.p ? on.dist : 0.0f;
            const bool struck = clock_ - d.struck < double(kStruckS);
            bool keep = on.p && (on.seeing || swinging || struck || clock_ - d.who_seen < double(kKeepS));
            if (keep && !on.seeing) {
                const float dx = d.seen[0] - m.pos[0], dz = d.seen[2] - m.pos[2];
                on_dist = std::sqrt(dx * dx + dz * dz);
            }
            if (keep && !swinging && !struck && seen.p && seen.p != on.p && seen.dist < on_dist * kSwitchShare) keep = false;
            it = keep ? on : (seen.p ? seen : (on.p && on.hearing ? on : (heard.p ? heard : on)));
            if (it.seeing || it.hearing) {
                d.who = it.p->id;
                if (it.seeing) d.who_seen = clock_;
            } else if (!keep) {
                d.who = 0;
            }
        }
        static const Player kNoOne;
        const Player& p = it.p ? *it.p : kNoOne;
        const bool seeing = it.seeing, hearing = it.hearing;
        float dist = it.dist;
        const float db = it.db;
        if (seeing) {
            for (int k = 0; k < 3; ++k) d.seen[k] = p.feet[k];
            // How far they are TO ITS BLOW, which is what a script weighs
            // against its reach. A giant's eyes are 3.4 m over their chest:
            // measured from there it had to stand on them to be "in reach".
            if (K.size == Size::Giant) {
                const float gx = p.feet[0] - m.pos[0], gz = p.feet[2] - m.pos[2];
                const float gy = p.feet[1] + 1.2f - (m.pos[1] + strike_height(K.size));
                dist = std::sqrt(gx * gx + gy * gy + gz * gz);
            }
            const float ev[4] = {p.feet[0], p.feet[1], p.feet[2], dist};
            call(m.kind, "on_see", m, 4, ev, kSee);
        } else if (d.seeing) {
            const float ev[4] = {d.seen[0], d.seen[1], d.seen[2], 0.0f};
            call(m.kind, "on_lose", m, 3, ev, kSee);
        }
        if (hearing) {
            const float ev[5] = {p.feet[0], p.feet[1], p.feet[2], dist, db};
            call(m.kind, "on_hear", m, 5, ev, kHear);
        }
        // OTHER CREATURES (ADR-017 decision 4), only those it fears or hunts,
        // nearest first. Coarser than its sight of the player on purpose:
        // the kind's range and cone with no light or posture in it, and
        // anything within kSenseNear metres is sensed whatever way it
        // faces. One ray each, for the nearest kSeeMax.
        if (!K.fears.kinds.empty() || !K.hunts.kinds.empty() || K.fears.any || K.fears.foreign || K.hunts.any ||
            K.hunts.foreign) {
            const float kSenseNear = 5.0f;
            const int kSeeMax = 3;
            struct Cand { uint32_t id; float d; };
            std::vector<Cand> cands;
            const Mob& me = live[i];
            const float fwd[3] = {std::sin(me.yaw), 0.0f, std::cos(me.yaw)};
            for (const Mob& o : live) {
                if (o.id == me.id) continue;
                if (!table_->fears(me.kind, o.kind) && !table_->hunts(me.kind, o.kind)) continue;
                const float to[3] = {o.pos[0] - me.pos[0], o.pos[1] - me.pos[1], o.pos[2] - me.pos[2]};
                const float dd = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
                if (dd > K.view_range_m) continue;
                const float flat[3] = {to[0], 0.0f, to[2]};
                if (dd > kSenseNear && !perception::in_cone(fwd, flat, K.view_cone_deg)) continue;
                cands.push_back(Cand{o.id, dd});
            }
            std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
            static const char* const kSeeC[] = {"x", "y", "z", "dist", "fear", "hunt"};
            int seen_n = 0;
            for (const Cand& cd : cands) {
                if (seen_n >= kSeeMax) break;
                Mob* self_m = creatures_->find_live(self_id);
                const Mob* o = creatures_->find_live(cd.id);
                if (!self_m || !o) break;
                const CreatureKind& OK = table_->kinds[size_t(o->kind)];
                float orad = 0.4f, oh = 1.8f;
                body_capsule(OK.size, orad, oh);
                const float eye[3] = {self_m->pos[0], self_m->pos[1] + eye_height(K.size), self_m->pos[2]};
                const float at[3] = {o->pos[0], o->pos[1] + oh * 0.6f, o->pos[2]};
                if (cd.d > kSenseNear && clear && !clear(eye, at)) continue;
                ++seen_n;
                const float ev[6] = {o->pos[0], o->pos[1], o->pos[2], cd.d,
                                     table_->fears(self_m->kind, o->kind) ? 1.0f : 0.0f,
                                     table_->hunts(self_m->kind, o->kind) ? 1.0f : 0.0f};
                const std::string okind = OK.id;
                ++minds_[self_id].creatures_seen;
                call(self_m->kind, "on_see_creature", *self_m, 6, ev, kSeeC, "id", (long long)cd.id, "kind",
                     okind.c_str());
            }
        }
        // A hook may have grown the live list (a script spawning), which
        // moves every Mob: find this one again by id.
        Mob* mm = creatures_->find_live(self_id);
        if (!mm) continue;
        Mind& dd2 = minds_[self_id];
        dd2.seeing = seeing;
        dd2.hearing = hearing;
        call(mm->kind, "on_think", *mm, -1, &tick, nullptr);
    }
}

}  // namespace mobs
}  // namespace engine

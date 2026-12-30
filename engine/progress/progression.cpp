#include "engine/progress/progression.h"

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace engine {
namespace progress {

namespace {

const char* kLogPath = "build/progression_log.txt";
const char* kHooks = "biomes.progression";

int traceback(lua_State* L) {
    luaL_traceback(L, L, lua_tostring(L, 1), 1);
    return 1;
}

Progression* self(lua_State* L) { return static_cast<Progression*>(lua_touserdata(L, lua_upvalueindex(1))); }

void push_pos(lua_State* L, const float p[3]) {
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, p[0]); lua_setfield(L, -2, "x");
    lua_pushnumber(L, p[1]); lua_setfield(L, -2, "y");
    lua_pushnumber(L, p[2]); lua_setfield(L, -2, "z");
}

// A position: any table with x, y and z, or {x, y, z}.
void read_pos(lua_State* L, int idx, float out[3]) {
    luaL_checktype(L, idx, LUA_TTABLE);
    static const char* kNames[3] = {"x", "y", "z"};
    for (int k = 0; k < 3; ++k) {
        lua_getfield(L, idx, kNames[k]);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, idx, k + 1);
        }
        if (!lua_isnumber(L, -1)) luaL_error(L, "a position is a table with x, y and z");
        out[k] = float(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
}

void push_site(lua_State* L, const SiteInfo& s, const SiteMeanings* m) {
    lua_createtable(L, 0, 8);
    lua_pushboolean(L, s.home); lua_setfield(L, -2, "home");
    lua_pushinteger(L, lua_Integer(s.id)); lua_setfield(L, -2, "id");
    lua_pushstring(L, s.kind_name.c_str()); lua_setfield(L, -2, "kind");
    const SiteMeaning* sm = m ? m->of(s.kind) : nullptr;
    lua_pushstring(L, sm ? sm->name.c_str() : s.kind_name.c_str()); lua_setfield(L, -2, "name");
    lua_pushnumber(L, s.x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, s.y); lua_setfield(L, -2, "y");
    lua_pushnumber(L, s.z); lua_setfield(L, -2, "z");
    lua_pushnumber(L, s.radius); lua_setfield(L, -2, "radius");
}

void push_json(lua_State* L, const jsonlite::Value& v) {
    switch (v.type) {
        case jsonlite::Value::Bool: lua_pushboolean(L, v.b); break;
        case jsonlite::Value::Number: lua_pushnumber(L, v.num); break;
        case jsonlite::Value::String: lua_pushstring(L, v.str.c_str()); break;
        case jsonlite::Value::Arr:
            lua_createtable(L, int(v.arr.size()), 0);
            for (size_t i = 0; i < v.arr.size(); ++i) {
                push_json(L, v.arr[i]);
                lua_rawseti(L, -2, lua_Integer(i + 1));
            }
            break;
        case jsonlite::Value::Obj:
            lua_createtable(L, 0, int(v.obj.size()));
            for (const auto& kv : v.obj) {
                push_json(L, kv.second);
                lua_setfield(L, -2, kv.first.c_str());
            }
            break;
        default: lua_pushnil(L); break;
    }
}

// --- world_state, and player_state (the same map, on the character) -------
// `arg` is the stack index of the key; `what` names the verb in errors.
int state_get(lua_State* L, WorldState* ws, int arg) {
    const WorldState::Value* v = ws ? ws->get(luaL_checkstring(L, arg)) : nullptr;
    if (!v) lua_pushnil(L);
    else if (v->type == WorldState::Value::Number) lua_pushnumber(L, v->num);
    else if (v->type == WorldState::Value::Bool) lua_pushboolean(L, v->b);
    else lua_pushstring(L, v->str.c_str());
    return 1;
}
int state_set(lua_State* L, WorldState* ws, int arg, const char* what) {
    const std::string key = luaL_checkstring(L, arg);
    if (!ws) { lua_pushboolean(L, 0); return 1; }
    if (lua_isnoneornil(L, arg + 1)) { ws->erase(key); lua_pushboolean(L, 1); return 1; }
    WorldState::Value v;
    const int t = lua_type(L, arg + 1);
    if (t == LUA_TBOOLEAN) { v.type = WorldState::Value::Bool; v.b = lua_toboolean(L, arg + 1) != 0; }
    else if (t == LUA_TNUMBER) { v.type = WorldState::Value::Number; v.num = lua_tonumber(L, arg + 1); }
    else if (t == LUA_TSTRING) { v.type = WorldState::Value::String; v.str = lua_tostring(L, arg + 1); }
    else return luaL_error(L, "%s.set: a number, a string, a boolean or nil", what);
    if (!ws->set(key, v))
        return luaL_error(L, "%s.set: '%s' is not one word, or the string has a newline", what, key.c_str());
    lua_pushboolean(L, 1);
    return 1;
}
int state_keys(lua_State* L, WorldState* ws) {
    lua_newtable(L);
    if (!ws) return 1;
    lua_Integer i = 1;
    for (const auto& kv : ws->all()) {   // a std::map: sorted
        lua_pushstring(L, kv.first.c_str());
        lua_rawseti(L, -2, i++);
    }
    return 1;
}
int ws_get(lua_State* L) { return state_get(L, self(L)->state(), 1); }
int ws_set(lua_State* L) { return state_set(L, self(L)->state(), 1, "world_state"); }
int ws_keys(lua_State* L) { return state_keys(L, self(L)->state()); }

WorldState* player_state_arg(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const Verbs& V = self(L)->verbs();
    return V.player_state ? V.player_state(who) : nullptr;
}
int ps_get(lua_State* L) { WorldState* ws = player_state_arg(L); return state_get(L, ws, 2); }
int ps_set(lua_State* L) {
    WorldState* ws = player_state_arg(L);
    const int n = state_set(L, ws, 2, "player_state");
    const Verbs& V = self(L)->verbs();
    if (ws && V.player_wrote) V.player_wrote(int(lua_tointeger(L, 1)), lua_tostring(L, 2));
    return n;
}
int ps_keys(lua_State* L) { WorldState* ws = player_state_arg(L); return state_keys(L, ws); }

int v_held(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const std::string item = luaL_checkstring(L, 2);
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.held && V.held(who, item));
    return 1;
}

// --- rocks -------------------------------------------------------------------
int r_nearest(lua_State* L) {
    const std::string kind = luaL_checkstring(L, 1);
    float p[3];
    read_pos(L, 2, p);
    const int n = int(luaL_checkinteger(L, 3));
    const float max_m = float(luaL_optnumber(L, 4, 5000.0));
    if (n <= 0 || n > 64) return luaL_error(L, "rocks.nearest: n is 1..64");
    if (max_m <= 0.0f || max_m > 12000.0f) return luaL_error(L, "rocks.nearest: max_m is in (0, 12000]");
    const Verbs& V = self(L)->verbs();
    std::vector<Verbs::RockSpot> got;
    std::string why = "no rock layer";
    if (!V.rocks_nearest || !V.rocks_nearest(kind, p, n, max_m, got, why))
        return luaL_error(L, "rocks.nearest: %s", why.c_str());
    lua_createtable(L, int(got.size()), 0);
    for (size_t i = 0; i < got.size(); ++i) {
        const float q[3] = {got[i].x, got[i].y, got[i].z};
        push_pos(L, q);
        lua_pushinteger(L, lua_Integer(got[i].id)); lua_setfield(L, -2, "id");
        lua_pushnumber(L, got[i].size); lua_setfield(L, -2, "size");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

// --- dialogue ------------------------------------------------------------------
int d_start(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const std::string id = luaL_checkstring(L, 2);
    uint32_t creature = 0;
    float at[3] = {0, 0, 0};
    bool have_at = false;
    if (lua_istable(L, 3)) {
        lua_getfield(L, 3, "creature");
        if (lua_isinteger(L, -1)) creature = uint32_t(lua_tointeger(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, 3, "at");
        if (lua_istable(L, -1)) { read_pos(L, lua_gettop(L), at); have_at = true; }
        lua_pop(L, 1);
    }
    const Verbs& V = self(L)->verbs();
    if (!creature && !have_at && V.player_pos) V.player_pos(who, at);
    std::string why = "no dialogue";
    if (!V.dialogue_start || !V.dialogue_start(who, id, creature, at, why)) {
        self(L)->log("dialogue.start '" + id + "': " + why);
        lua_pushnil(L);
        lua_pushstring(L, why.c_str());
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}
int d_npc(lua_State* L) {
    const DialogueTable* D = self(L)->dialogue();
    const jsonlite::Value* r = D ? D->npc(luaL_checkstring(L, 1)) : nullptr;
    if (!r) { lua_pushnil(L); return 1; }
    push_json(L, *r);
    return 1;
}
// --- build ---------------------------------------------------------------------
int b_prefab(lua_State* L) {
    const std::string id = luaL_checkstring(L, 1);
    float p[3];
    read_pos(L, 2, p);
    const float yaw = float(luaL_optnumber(L, 3, 0.0));
    const Verbs& V = self(L)->verbs();
    Verbs::PrefabBuilt out;
    std::string why = "no building layer";
    if (!V.prefab || !V.prefab(id, p, yaw, out, why)) {
        self(L)->log("build.prefab '" + id + "': " + why);
        lua_pushnil(L);
        lua_pushstring(L, why.c_str());
        return 2;
    }
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, out.placed); lua_setfield(L, -2, "placed");
    lua_pushnumber(L, out.deck);    lua_setfield(L, -2, "deck");
    lua_createtable(L, 0, int(out.marks.size()));
    for (const auto& m : out.marks) {
        const float q[3] = {m.second[0], m.second[1], m.second[2]};
        push_pos(L, q);
        lua_setfield(L, -2, m.first.c_str());
    }
    lua_setfield(L, -2, "marks");
    return 1;
}

// The world's pieces of a type near a place, taken away; the player's, found.
int b_remove(lua_State* L) {
    const std::string piece = luaL_checkstring(L, 1);
    float p[3];
    read_pos(L, 2, p);
    const float r = float(luaL_checknumber(L, 3));
    const Verbs& V = self(L)->verbs();
    lua_pushinteger(L, V.remove_pieces ? V.remove_pieces(piece, p, r) : 0);
    return 1;
}
int b_find(lua_State* L) {
    const std::string piece = luaL_checkstring(L, 1);
    const Verbs& V = self(L)->verbs();
    lua_newtable(L);
    if (!V.find_pieces) return 1;
    const std::vector<std::vector<float> > at = V.find_pieces(piece);
    for (size_t i = 0; i < at.size(); ++i) {
        const float q[3] = {at[i][0], at[i][1], at[i][2]};
        push_pos(L, q);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int m_explored(lua_State* L) {
    float p[3];
    read_pos(L, 1, p);
    const int who = int(luaL_checkinteger(L, 2));
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.explored && V.explored(who, p));
    return 1;
}

// --- guide -----------------------------------------------------------------
int g_visit(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const std::string id = luaL_checkstring(L, 2);
    const Verbs& V = self(L)->verbs();
    std::string why = "no guide";
    if (!V.guide_visit || !V.guide_visit(who, id, why)) {
        lua_pushnil(L);
        lua_pushstring(L, why.c_str());
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int d_exists(lua_State* L) {
    const DialogueTable* D = self(L)->dialogue();
    lua_pushboolean(L, D && D->find(luaL_checkstring(L, 1)) != nullptr);
    return 1;
}

// --- the world's people ----------------------------------------------------
int v_players_within(lua_State* L) {
    float p[3];
    read_pos(L, 1, p);
    const float r = float(luaL_checknumber(L, 2));
    lua_newtable(L);
    const Verbs& V = self(L)->verbs();
    if (!V.players_within) return 1;
    const std::vector<int> ids = V.players_within(p, r);
    for (size_t i = 0; i < ids.size(); ++i) {
        lua_pushinteger(L, ids[i]);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int v_player_pos(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const Verbs& V = self(L)->verbs();
    float p[3];
    if (!V.player_pos || !V.player_pos(who, p)) { lua_pushnil(L); return 1; }
    push_pos(L, p);
    return 1;
}
int v_give(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const std::string item = luaL_checkstring(L, 2);
    const int count = int(luaL_optinteger(L, 3, 1));
    const Verbs& V = self(L)->verbs();
    std::string why = "no inventory";
    const int n = V.give ? V.give(who, item, count, why) : -1;
    if (n < 0) { lua_pushnil(L); lua_pushstring(L, why.c_str()); return 2; }
    lua_pushinteger(L, n);
    return 1;
}
int v_spawn_creature(lua_State* L) {
    const std::string kind = luaL_checkstring(L, 1);
    float p[3];
    read_pos(L, 2, p);
    const Verbs& V = self(L)->verbs();
    const uint32_t id = V.spawn_creature ? V.spawn_creature(kind, p) : 0;
    if (!id) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, lua_Integer(id));
    return 1;
}

int v_remove_creature(lua_State* L) {
    const uint32_t id = uint32_t(luaL_checkinteger(L, 1));
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.remove_creature && V.remove_creature(id));
    return 1;
}
int v_arrive(lua_State* L) {
    const std::string kind = luaL_checkstring(L, 1);
    float p[3];
    read_pos(L, 2, p);
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.arrive && V.arrive(kind, p));
    return 1;
}
int v_carries(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const Verbs& V = self(L)->verbs();
    lua_pushinteger(L, V.carries ? V.carries(who, luaL_checkstring(L, 2)) : 0);
    return 1;
}
int v_take(lua_State* L) {
    const int who = int(luaL_checkinteger(L, 1));
    const std::string item = luaL_checkstring(L, 2);
    const int n = int(luaL_optinteger(L, 3, 1));
    const Verbs& V = self(L)->verbs();
    lua_pushinteger(L, V.take ? V.take(who, item, n) : 0);
    return 1;
}

bool opt_flag(lua_State* L, int idx, const char* name) {
    if (!lua_istable(L, idx)) return false;
    lua_getfield(L, idx, name);
    const bool b = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return b;
}

// --- edit ---------------------------------------------------------------------
int e_crater(lua_State* L) {
    float p[3];
    read_pos(L, 1, p);
    const float r = float(luaL_checknumber(L, 2)), d = float(luaL_checknumber(L, 3));
    if (r <= 0.0f || d <= 0.0f) return luaL_error(L, "edit.crater: radius and depth > 0");
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.crater && V.crater(p, r, d, opt_flag(L, 4, "bolt"), opt_flag(L, 4, "blast")));
    return 1;
}
int e_prepare(lua_State* L) {
    float p[3];
    read_pos(L, 1, p);
    const float r = float(luaL_checknumber(L, 2)), d = float(luaL_checknumber(L, 3));
    if (r <= 0.0f || d <= 0.0f) return luaL_error(L, "edit.prepare_crater: radius and depth > 0");
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.prepare_crater && V.prepare_crater(p, r, d));
    return 1;
}
int e_commit(lua_State* L) {
    const Verbs& V = self(L)->verbs();
    lua_pushboolean(L, V.commit_crater && V.commit_crater(opt_flag(L, 1, "bolt"), opt_flag(L, 1, "blast")));
    return 1;
}

int e_breach(lua_State* L) {
    const Verbs& V = self(L)->verbs();
    float p[3], out[3];
    read_pos(L, 1, p);
    if (!V.breach || !V.breach(p, opt_flag(L, 2, "bolt"), opt_flag(L, 2, "blast"), out)) {
        lua_pushnil(L);
        return 1;
    }
    push_pos(L, out);
    return 1;
}

// --- map ---------------------------------------------------------------------
int m_mark(lua_State* L) {
    float p[3];
    read_pos(L, 1, p);
    const std::string label = luaL_checkstring(L, 2);
    const Verbs& V = self(L)->verbs();
    if (!V.mark) return 0;
    int player = 0;          // 0: every player in the world
    std::string kind = "mark";
    uint32_t site = 0;
    bool own = false;
    if (lua_istable(L, 3)) {
        lua_getfield(L, 3, "own");
        own = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 3, "player");
        if (lua_isinteger(L, -1)) player = int(lua_tointeger(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, 3, "kind");
        if (lua_isstring(L, -1)) kind = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 3, "site");
        if (lua_isinteger(L, -1)) site = uint32_t(lua_tointeger(L, -1));
        lua_pop(L, 1);
    } else if (!lua_isnoneornil(L, 3)) {
        player = int(luaL_checkinteger(L, 3));
    }
    if (player != 0) {
        V.mark(player, p, label, kind, site, own);
        return 0;
    }
    // Every player in the world: far enough to be everyone.
    const std::vector<int> all = V.players_within ? V.players_within(p, 1.0e9f) : std::vector<int>{1};
    for (int who : all) V.mark(who, p, label, kind, site, own);
    return 0;
}

// --- sites.reveal and items.clue (ADR-016 decision 3) ------------------------
uint32_t mix32(uint32_t h) {
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return h;
}

int s_reveal(lua_State* L) {
    Progression* P = self(L);
    const Verbs& V = P->verbs();
    const std::string kind = luaL_checkstring(L, 1);
    int player = 1;
    std::string pick = "seeded", clue = kind;
    float from[3] = {0, 0, 0};
    bool have_from = false;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "player");
        if (lua_isinteger(L, -1)) player = int(lua_tointeger(L, -1));
        lua_pop(L, 1);
        lua_getfield(L, 2, "pick");
        if (lua_isstring(L, -1)) pick = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "clue");
        if (lua_isstring(L, -1)) clue = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "from");
        if (lua_istable(L, -1)) { read_pos(L, lua_gettop(L), from); have_from = true; }
        lua_pop(L, 1);
    }
    if (pick != "seeded" && pick != "nearest") return luaL_error(L, "sites.reveal: pick is \"seeded\" or \"nearest\"");
    // The candidates: every site of the kind this player has not got marked,
    // in id order, so the pick does not depend on the list's order.
    std::vector<const SiteInfo*> c;
    if (P->sites())
        for (const SiteInfo& s : *P->sites())
            if (s.kind_name == kind && !(V.marked_site && V.marked_site(player, s.id))) c.push_back(&s);
    if (c.empty()) { lua_pushnil(L); return 1; }
    std::sort(c.begin(), c.end(), [](const SiteInfo* a, const SiteInfo* b) { return a->id < b->id; });
    const SiteInfo* best = c[0];
    if (pick == "nearest") {
        if (!have_from && V.player_pos) have_from = V.player_pos(player, from);
        float bd = 1e30f;
        for (const SiteInfo* s : c) {
            const float dx = s->x - from[0], dz = s->z - from[2], d = dx * dx + dz * dz;
            if (d < bd) { bd = d; best = s; }
        }
    } else {
        // By the world and the clue: FNV-1a over the clue's name, mixed with
        // the field id. The same clue in the same world is the same site.
        uint32_t h = 2166136261u;
        for (char ch : clue) { h ^= uint8_t(ch); h *= 16777619u; }
        h = mix32(h ^ mix32(V.field_id ? V.field_id() : 0u));
        best = c[h % uint32_t(c.size())];
    }
    push_site(L, *best, P->meanings());
    return 1;
}

int i_clue(lua_State* L) {
    const Verbs& V = self(L)->verbs();
    const std::string item = luaL_checkstring(L, 1);
    std::string kind, pick;
    if (!V.item_clue || !V.item_clue(item, kind, pick)) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 2);
    lua_pushstring(L, kind.c_str()); lua_setfield(L, -2, "kind");
    lua_pushstring(L, pick.c_str()); lua_setfield(L, -2, "pick");
    return 1;
}

// --- sites -------------------------------------------------------------------
int s_list(lua_State* L) {
    Progression* P = self(L);
    const char* kind = luaL_optstring(L, 1, nullptr);
    lua_newtable(L);
    if (!P->sites()) return 1;
    lua_Integer i = 1;
    for (const SiteInfo& s : *P->sites()) {
        if (kind && s.kind_name != kind) continue;
        push_site(L, s, P->meanings());
        lua_rawseti(L, -2, i++);
    }
    return 1;
}
int s_nearest(lua_State* L) {
    Progression* P = self(L);
    const std::string kind = luaL_checkstring(L, 1);
    float p[3];
    read_pos(L, 2, p);
    const SiteInfo* best = nullptr;
    float bd = 1e30f;
    if (P->sites())
        for (const SiteInfo& s : *P->sites()) {
            if (s.kind_name != kind) continue;
            const float dx = s.x - p[0], dz = s.z - p[2], d = dx * dx + dz * dz;
            if (d < bd) { bd = d; best = &s; }
        }
    if (!best) { lua_pushnil(L); return 1; }
    push_site(L, *best, P->meanings());
    return 1;
}
int s_get(lua_State* L) {
    Progression* P = self(L);
    const uint32_t id = uint32_t(luaL_checkinteger(L, 1));
    if (P->sites())
        for (const SiteInfo& s : *P->sites())
            if (s.id == id) { push_site(L, s, P->meanings()); return 1; }
    lua_pushnil(L);
    return 1;
}
int s_meaning(lua_State* L) {
    Progression* P = self(L);
    const std::string kind = luaL_checkstring(L, 1);
    if (P->meanings())
        for (const SiteMeaning& m : P->meanings()->rows())
            if (m.kind == kind) { push_json(L, m.row); return 1; }
    lua_pushnil(L);
    return 1;
}

// --- the rest ------------------------------------------------------------------
int v_say(lua_State* L) {
    const Verbs& V = self(L)->verbs();
    const int who = int(luaL_checkinteger(L, 1));
    if (V.say) V.say(who, luaL_checkstring(L, 2));
    return 0;
}
int v_journal(lua_State* L) {
    const Verbs& V = self(L)->verbs();
    const int who = int(luaL_checkinteger(L, 1));
    if (V.journal) V.journal(who, luaL_checkstring(L, 2));
    return 0;
}
int v_clock(lua_State* L) {
    const Verbs& V = self(L)->verbs();
    lua_pushnumber(L, V.clock ? V.clock() : 0.0);
    return 1;
}
int v_log(lua_State* L) {
    self(L)->log(std::string("script: ") + luaL_checkstring(L, 1));
    return 0;
}

void set_funcs(lua_State* L, Progression* P, const luaL_Reg* fns) {
    lua_pushlightuserdata(L, P);
    luaL_setfuncs(L, fns, 1);
}

}  // namespace

Progression::~Progression() { shutdown(); }

void Progression::shutdown() {
    if (L_) lua_close(L_);
    L_ = nullptr;
}

void Progression::log(const std::string& s) {
    if (FILE* f = std::fopen(kLogPath, "a")) {
        std::fprintf(f, "%s\n", s.c_str());
        std::fclose(f);
    }
}

bool Progression::init(const std::string& script_path, const SiteMeanings* meanings,
                       const std::vector<SiteInfo>* sites, WorldState* state, const Verbs& verbs,
                       std::string& error) {
    shutdown();
    meanings_ = meanings;
    sites_ = sites;
    state_ = state;
    verbs_ = verbs;
    events_ = errors_ = 0;
    last_error_.clear();
    std::remove(kLogPath);
    L_ = luaL_newstate();
    luaL_openlibs(L_);
    lua_pushstring(L_, "game/scripts/?.lua");
    lua_setglobal(L_, "PROGRESSION_PATH");
    luaL_dostring(L_, "package.path = PROGRESSION_PATH .. ';' .. package.path");

    static const luaL_Reg kWorldState[] = {{"get", ws_get}, {"set", ws_set}, {"keys", ws_keys}, {nullptr, nullptr}};
    static const luaL_Reg kEdit[] = {
        {"crater", e_crater}, {"prepare_crater", e_prepare}, {"commit_crater", e_commit},
        {"breach", e_breach}, {nullptr, nullptr}};
    static const luaL_Reg kMap[] = {{"mark", m_mark}, {"explored", m_explored}, {nullptr, nullptr}};
    static const luaL_Reg kSites[] = {
        {"list", s_list}, {"nearest", s_nearest}, {"get", s_get}, {"meaning", s_meaning},
        {"reveal", s_reveal}, {nullptr, nullptr}};
    static const luaL_Reg kItems[] = {{"clue", i_clue}, {nullptr, nullptr}};
    static const luaL_Reg kPlayerState[] = {{"get", ps_get}, {"set", ps_set}, {"keys", ps_keys}, {nullptr, nullptr}};
    static const luaL_Reg kRocks[] = {{"nearest", r_nearest}, {nullptr, nullptr}};
    static const luaL_Reg kDialogue[] = {{"start", d_start}, {"npc", d_npc}, {"exists", d_exists}, {nullptr, nullptr}};
    static const luaL_Reg kBuild[] = {{"prefab", b_prefab}, {"remove", b_remove}, {"find", b_find}, {nullptr, nullptr}};
    static const luaL_Reg kGuide[] = {{"visit", g_visit}, {nullptr, nullptr}};
    static const luaL_Reg kGlobals[] = {
        {"players_within", v_players_within}, {"player_pos", v_player_pos}, {"give", v_give},
        {"spawn_creature", v_spawn_creature}, {"say", v_say}, {"journal", v_journal},
        {"clock", v_clock}, {"log", v_log}, {"held", v_held}, {"carries", v_carries}, {"take", v_take},
        {"remove_creature", v_remove_creature}, {"arrive", v_arrive}, {nullptr, nullptr}};
    struct Lib { const char* name; const luaL_Reg* fns; };
    const Lib libs[] = {{"world_state", kWorldState}, {"edit", kEdit}, {"map", kMap}, {"sites", kSites},
                        {"items", kItems}, {"player_state", kPlayerState}, {"rocks", kRocks},
                        {"dialogue", kDialogue}, {"build", kBuild}, {"guide", kGuide}};
    for (const Lib& lib : libs) {
        lua_newtable(L_);
        set_funcs(L_, this, lib.fns);
        lua_setglobal(L_, lib.name);
    }
    lua_pushglobaltable(L_);
    set_funcs(L_, this, kGlobals);
    lua_pop(L_, 1);

    lua_pushcfunction(L_, traceback);
    if (luaL_loadfile(L_, script_path.c_str()) != LUA_OK || lua_pcall(L_, 0, 1, -2) != LUA_OK) {
        error = script_path + ": " + (lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?");
        log(error);
        shutdown();
        return false;
    }
    if (!lua_istable(L_, -1)) {
        error = script_path + ": does not return a table of hooks";
        log(error);
        shutdown();
        return false;
    }
    lua_setfield(L_, LUA_REGISTRYINDEX, kHooks);
    lua_pop(L_, 1);   // the traceback
    return true;
}

bool Progression::push_hook(const char* name) {
    if (!L_) return false;
    lua_getfield(L_, LUA_REGISTRYINDEX, kHooks);
    lua_getfield(L_, -1, name);
    lua_remove(L_, -2);
    if (lua_isfunction(L_, -1)) return true;
    lua_pop(L_, 1);
    return false;
}

// The hook and its `nargs` arguments are on the stack.
void Progression::call(int nargs, const char* hook) {
    const int fn = lua_gettop(L_) - nargs;
    lua_pushcfunction(L_, traceback);
    lua_insert(L_, fn);
    ++events_;
    ++depth_;
    const int how = lua_pcall(L_, nargs, 0, fn);
    --depth_;
    if (how != LUA_OK) {
        ++errors_;
        last_error_ = std::string(hook) + ": " + (lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?");
        log(last_error_);
        lua_pop(L_, 1);
    }
    lua_pop(L_, 1);   // the traceback
    if (depth_ == 0 && verbs_.after) verbs_.after();
}

void Progression::offering_placed(const SiteInfo& s, const std::string& item, int player) {
    if (!push_hook("on_offering_placed")) return;
    push_site(L_, s, meanings_);
    lua_pushstring(L_, item.c_str());
    lua_pushinteger(L_, player);
    call(3, "on_offering_placed");
}

void Progression::creature_killed(const std::string& kind, const float pos[3], uint32_t id, int killer) {
    if (!push_hook("on_creature_killed")) return;
    lua_pushstring(L_, kind.c_str());
    push_pos(L_, pos);
    lua_createtable(L_, 0, 2);
    lua_pushinteger(L_, lua_Integer(id)); lua_setfield(L_, -2, "id");
    lua_pushinteger(L_, killer); lua_setfield(L_, -2, "killer");
    call(3, "on_creature_killed");
}

void Progression::tablet_read(const SiteInfo& s, int player) {
    if (!push_hook("on_tablet_read")) return;
    push_site(L_, s, meanings_);
    lua_pushinteger(L_, player);
    call(2, "on_tablet_read");
}

void Progression::site_discovered(const SiteInfo& s, int player) {
    if (!push_hook("on_site_discovered")) return;
    push_site(L_, s, meanings_);
    lua_pushinteger(L_, player);
    call(2, "on_site_discovered");
}

void Progression::item_received(const std::string& item, int count, int player) {
    if (!push_hook("on_item_received")) return;
    lua_pushstring(L_, item.c_str());
    lua_pushinteger(L_, count);
    lua_pushinteger(L_, player);
    call(3, "on_item_received");
}

void Progression::npc_talk(const std::string& kind, uint32_t id, int player, const float pos[3]) {
    if (!push_hook("on_npc_talk")) return;
    lua_pushstring(L_, kind.c_str());
    lua_pushinteger(L_, lua_Integer(id));
    lua_pushinteger(L_, player);
    push_pos(L_, pos);
    call(4, "on_npc_talk");
}

void Progression::session_start(int player) {
    if (!push_hook("on_session_start")) return;
    lua_pushinteger(L_, player);
    call(1, "on_session_start");
}

void Progression::slept(int player) {
    if (!push_hook("on_slept")) return;
    lua_pushinteger(L_, player);
    call(1, "on_slept");
}

void Progression::piece_placed(const std::string& piece, const float pos[3], int player) {
    if (!push_hook("on_piece_placed")) return;
    lua_pushstring(L_, piece.c_str());
    push_pos(L_, pos);
    lua_pushinteger(L_, player);
    call(3, "on_piece_placed");
}

void Progression::creature_arrived(const std::string& kind, uint32_t id, const float pos[3]) {
    if (!push_hook("on_creature_arrived")) return;
    lua_pushstring(L_, kind.c_str());
    lua_pushinteger(L_, lua_Integer(id));
    push_pos(L_, pos);
    call(3, "on_creature_arrived");
}

void Progression::guide_done(const std::string& id, int player) {
    if (!push_hook("on_guide_done")) return;
    lua_pushstring(L_, id.c_str());
    lua_pushinteger(L_, player);
    call(2, "on_guide_done");
}

void Progression::dialogue_done(const std::string& id, int player, uint32_t creature, const float pos[3]) {
    if (!push_hook("on_dialogue_done")) return;
    lua_pushstring(L_, id.c_str());
    lua_pushinteger(L_, player);
    push_pos(L_, pos);
    lua_pushinteger(L_, lua_Integer(creature)); lua_setfield(L_, -2, "creature");
    call(3, "on_dialogue_done");
}

}  // namespace progress
}  // namespace engine

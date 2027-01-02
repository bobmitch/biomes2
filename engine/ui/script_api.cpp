#include "engine/ui/script_api.h"

#include <RmlUi/Core/Log.h>
#include <RmlUi/Lua/IncludeLua.h>

#include <windows.h>

namespace engine {
namespace ui {

namespace {

const char* kHostKey = "biomes2.host";

Host* host_of(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kHostKey);
    Host* h = static_cast<Host*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return h;
}

const char* kind_name(TunableKind k) {
    return k == TunableKind::Toggle ? "toggle" : k == TunableKind::Choice ? "choice" : "range";
}

int l_quit(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->quit) h->quit();
    return 0;
}

int l_set_paused(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->set_paused) h->set_paused(lua_toboolean(L, 1) != 0);
    return 0;
}

int l_sound(lua_State* L) {
    Host* h = host_of(L);
    const char* id = luaL_checkstring(L, 1);
    bool ok = false;
    if (h && h->play_sound) {
        if (lua_isnumber(L, 2) && lua_isnumber(L, 3) && lua_isnumber(L, 4)) {
            const float p[3] = {float(lua_tonumber(L, 2)), float(lua_tonumber(L, 3)), float(lua_tonumber(L, 4))};
            ok = h->play_sound(id, p);
        } else {
            ok = h->play_sound(id, nullptr);
        }
    }
    lua_pushboolean(L, ok);
    return 1;
}

int l_paused(lua_State* L) {
    Host* h = host_of(L);
    lua_pushboolean(L, h && h->paused && h->paused());
    return 1;
}

int l_capture_mouse(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->capture_mouse) h->capture_mouse(lua_toboolean(L, 1) != 0);
    return 0;
}

int l_tunables(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h) return 1;
    int i = 1;
    for (const Tunable& t : h->tunables) {
        lua_newtable(L);
        lua_pushstring(L, t.id.c_str());      lua_setfield(L, -2, "id");
        lua_pushstring(L, t.group.c_str());   lua_setfield(L, -2, "group");
        lua_pushstring(L, t.label.c_str());   lua_setfield(L, -2, "label");
        lua_pushstring(L, kind_name(t.kind)); lua_setfield(L, -2, "kind");
        lua_pushnumber(L, t.min);             lua_setfield(L, -2, "min");
        lua_pushnumber(L, t.max);             lua_setfield(L, -2, "max");
        lua_pushnumber(L, t.step);            lua_setfield(L, -2, "step");
        lua_pushstring(L, t.unit.c_str());    lua_setfield(L, -2, "unit");
        lua_pushnumber(L, t.get ? t.get() : 0.0f);
        lua_setfield(L, -2, "value");
        lua_newtable(L);
        for (size_t c = 0; c < t.choices.size(); ++c) {
            lua_pushstring(L, t.choices[c].c_str());
            lua_rawseti(L, -2, lua_Integer(c + 1));
        }
        lua_setfield(L, -2, "choices");
        lua_rawseti(L, -2, i++);
    }
    return 1;
}

int l_get(lua_State* L) {
    Host* h = host_of(L);
    const char* id = luaL_checkstring(L, 1);
    const Tunable* t = h ? h->find(id) : nullptr;
    if (!t || !t->get) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushnumber(L, t->get());
    return 1;
}

int l_set(lua_State* L) {
    Host* h = host_of(L);
    const char* id = luaL_checkstring(L, 1);
    // Booleans are accepted for toggles, so a script can say set(id, true).
    const float v = lua_isboolean(L, 2) ? (lua_toboolean(L, 2) ? 1.0f : 0.0f) : float(luaL_checknumber(L, 2));
    const Tunable* t = h ? h->find(id) : nullptr;
    if (!t || !t->set) {
        Rml::Log::Message(Rml::Log::LT_WARNING, "engine.set: no tunable '%s'", id);
        lua_pushboolean(L, 0);
        return 1;
    }
    float c = v < t->min ? t->min : (v > t->max ? t->max : v);
    t->set(c);
    lua_pushboolean(L, 1);
    return 1;
}

void push_display(lua_State* L, const DisplayState& d) {
    lua_newtable(L);
    lua_pushinteger(L, d.width);  lua_setfield(L, -2, "width");
    lua_pushinteger(L, d.height); lua_setfield(L, -2, "height");
    lua_pushstring(L, d.borderless ? "borderless" : "windowed");
    lua_setfield(L, -2, "mode");
    lua_pushboolean(L, d.vsync);  lua_setfield(L, -2, "vsync");
    lua_pushboolean(L, d.forced); lua_setfield(L, -2, "forced");
}

int l_display(lua_State* L) {
    Host* h = host_of(L);
    push_display(L, h && h->display ? h->display() : DisplayState());
    return 1;
}

int l_display_modes(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->display_modes) return 1;
    int i = 1;
    for (const std::pair<int, int>& m : h->display_modes()) {
        lua_newtable(L);
        lua_pushinteger(L, m.first);  lua_setfield(L, -2, "width");
        lua_pushinteger(L, m.second); lua_setfield(L, -2, "height");
        lua_rawseti(L, -2, i++);
    }
    return 1;
}

int l_apply_display(lua_State* L) {
    Host* h = host_of(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    DisplayState d = h && h->display ? h->display() : DisplayState();
    lua_getfield(L, 1, "width");
    if (lua_isnumber(L, -1)) d.width = int(lua_tointeger(L, -1));
    lua_getfield(L, 1, "height");
    if (lua_isnumber(L, -1)) d.height = int(lua_tointeger(L, -1));
    lua_getfield(L, 1, "mode");
    if (lua_isstring(L, -1)) d.borderless = std::string(lua_tostring(L, -1)) == "borderless";
    lua_getfield(L, 1, "vsync");
    if (lua_isboolean(L, -1)) d.vsync = lua_toboolean(L, -1) != 0;
    lua_pop(L, 4);
    if (h && h->apply_display) h->apply_display(d);
    return 0;
}

int l_log(lua_State* L) {
    Rml::Log::Message(Rml::Log::LT_INFO, "[lua] %s", luaL_tolstring(L, 1, nullptr));
    lua_pop(L, 1);
    return 0;
}

int l_time(lua_State* L) {
    static LARGE_INTEGER f = {}, t0 = {};
    if (!f.QuadPart) {
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    lua_pushnumber(L, double(now.QuadPart - t0.QuadPart) / double(f.QuadPart));
    return 1;
}

void set_num(lua_State* L, const char* k, double v) { lua_pushnumber(L, v); lua_setfield(L, -2, k); }
void set_str(lua_State* L, const char* k, const std::string& v) { lua_pushstring(L, v.c_str()); lua_setfield(L, -2, k); }
void set_bool(lua_State* L, const char* k, bool v) { lua_pushboolean(L, v); lua_setfield(L, -2, k); }

int l_player(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->player) { lua_pushnil(L); return 1; }
    const PlayerView p = h->player();
    lua_newtable(L);
    set_num(L, "health", p.health);
    set_num(L, "max_health", p.max_health);
    set_num(L, "stamina", p.stamina);
    set_num(L, "max_stamina", p.max_stamina);
    set_num(L, "since_stamina", p.since_stamina);
    set_bool(L, "dead", p.dead);
    set_bool(L, "walking", p.walking);
    set_num(L, "day", p.day);
    set_num(L, "hour", p.hour);
    set_num(L, "equipped", p.equipped);
    set_str(L, "hand", p.hand);
    set_num(L, "armor", p.armor);
    set_num(L, "weight", p.weight);
    set_str(L, "load", p.load);
    lua_newtable(L);
    for (size_t k = 0; k < p.load_lines.size(); ++k) {
        lua_pushnumber(L, p.load_lines[k]);
        lua_rawseti(L, -2, lua_Integer(k + 1));
    }
    lua_setfield(L, -2, "load_lines");
    set_num(L, "poise_max", p.poise_max);
    set_num(L, "poise", p.poise);
    set_bool(L, "staggered", p.staggered);
    lua_pushnumber(L, p.draw);
    lua_setfield(L, -2, "draw");
    set_num(L, "breath", p.breath);
    set_num(L, "max_breath", p.max_breath);
    lua_newtable(L);
    for (size_t k = 0; k < p.capabilities.size(); ++k) {
        lua_pushstring(L, p.capabilities[k].c_str());
        lua_rawseti(L, -2, lua_Integer(k + 1));
    }
    lua_setfield(L, -2, "capabilities");
    lua_newtable(L);
    for (int k = 0; k < 5; ++k) {
        lua_pushstring(L, p.worn[k].c_str());
        lua_rawseti(L, -2, lua_Integer(k + 1));
    }
    lua_setfield(L, -2, "worn");
    lua_newtable(L);
    for (int k = 0; k < 5; ++k) {
        lua_pushnumber(L, p.worn_condition[k]);
        lua_rawseti(L, -2, lua_Integer(k + 1));
    }
    lua_setfield(L, -2, "worn_condition");
    lua_newtable(L);
    for (int k = 0; k < 5; ++k) {
        lua_pushstring(L, p.look[k].c_str());
        lua_rawseti(L, -2, lua_Integer(k + 1));
    }
    lua_setfield(L, -2, "look");
    set_bool(L, "crouching", p.crouching);
    set_num(L, "noise_db", p.noise_db);
    set_num(L, "visibility", p.visibility);
    set_num(L, "light", p.light);
    set_num(L, "lux", p.lux);
    set_num(L, "hurt", p.hurt);
    set_num(L, "deaths", p.deaths);
    set_bool(L, "death_grave", p.death_grave);
    set_bool(L, "death_bed", p.death_bed);
    set_num(L, "sleep", p.sleep);
    set_num(L, "sleep_day", p.sleep_day);
    set_num(L, "loading", p.loading);
    lua_newtable(L);
    for (size_t i = 0; i < p.foods.size(); ++i) {
        const FoodView& f = p.foods[i];
        lua_newtable(L);
        set_str(L, "id", f.id);
        set_str(L, "name", f.name);
        set_num(L, "value", f.value);
        set_num(L, "share", f.share);
        set_num(L, "time_left", f.time_left);
        set_bool(L, "can_eat", f.can_eat);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "foods");
    lua_newtable(L);
    for (size_t i = 0; i < p.conditions.size(); ++i) {
        lua_newtable(L);
        set_str(L, "id", p.conditions[i].id);
        set_num(L, "left", p.conditions[i].left);
        set_num(L, "meter", p.conditions[i].meter);
        set_str(L, "icon", p.conditions[i].icon);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "conditions");
    return 1;
}

void push_slots(lua_State* L, const std::vector<SlotView>& v) {
    lua_newtable(L);
    for (size_t i = 0; i < v.size(); ++i) {
        lua_newtable(L);
        set_str(L, "id", v[i].id);
        set_str(L, "name", v[i].name);
        set_num(L, "count", v[i].count);
        set_num(L, "condition", v[i].condition);
        set_num(L, "strength", v[i].strength);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
}

int l_inventory(lua_State* L) {
    Host* h = host_of(L);
    push_slots(L, h && h->inventory ? h->inventory() : std::vector<SlotView>());
    return 1;
}

// The chest open: its name, and its slots as the bag's are.
int l_chest(lua_State* L) {
    Host* h = host_of(L);
    const ChestView c = h && h->chest ? h->chest() : ChestView();
    if (!c.open) { lua_pushnil(L); return 1; }
    lua_pushstring(L, c.name.c_str());
    push_slots(L, c.slots);
    return 2;
}
// Two places and a count, 1-based in Lua and 0 for anywhere.
int chest_moves(lua_State* L, std::function<bool(int, int, int)> Host::*what) {
    Host* h = host_of(L);
    const int a = int(luaL_checkinteger(L, 1)), b = int(luaL_checkinteger(L, 2)), n = int(luaL_optinteger(L, 3, 0));
    lua_pushboolean(L, h && h->*what && (h->*what)(a - 1, b - 1, n));
    return 1;
}
int l_chest_put(lua_State* L) { return chest_moves(L, &Host::chest_put); }
int l_chest_take(lua_State* L) { return chest_moves(L, &Host::chest_take); }
int l_chest_move(lua_State* L) { return chest_moves(L, &Host::chest_move); }
int l_toss(lua_State* L) {
    Host* h = host_of(L);
    const int i = int(luaL_checkinteger(L, 1)), n = int(luaL_optinteger(L, 2, 0));
    lua_pushboolean(L, h && h->toss && h->toss(i - 1, n));
    return 1;
}

int l_item(lua_State* L) {
    Host* h = host_of(L);
    const char* id = luaL_checkstring(L, 1);
    if (!h || !h->item) { lua_pushnil(L); return 1; }
    const ItemView v = h->item(id);
    if (!v.found) { lua_pushnil(L); return 1; }
    lua_newtable(L);
    set_str(L, "id", v.id);
    set_str(L, "name", v.name);
    set_str(L, "description", v.description);
    set_str(L, "kind", v.kind);
    set_num(L, "stack", v.stack);
    set_num(L, "health", v.health);
    set_num(L, "stamina", v.stamina);
    set_num(L, "regen", v.regen);
    set_num(L, "duration", v.duration);
    set_num(L, "heal", v.heal);
    set_str(L, "wear_slot", v.wear_slot);
    lua_pushnumber(L, v.guard);
    lua_setfield(L, -2, "guard");
    set_str(L, "types", v.types);
    set_str(L, "builds", v.builds);
    set_str(L, "takes", v.takes);
    set_bool(L, "wears", v.wears);
    set_str(L, "mends", v.mends);
    set_str(L, "mends_at", v.mends_at);
    set_num(L, "armor", v.armor);
    set_num(L, "weight", v.weight);
    set_num(L, "noise", v.noise);
    set_num(L, "hand_speed", v.hand_speed);
    set_num(L, "damage", v.damage);
    set_num(L, "poise", v.poise);
    set_num(L, "wood_damage", v.wood_damage);
    set_num(L, "reach", v.reach);
    return 1;
}

int l_set_look(lua_State* L) {
    Host* h = host_of(L);
    const int part = int(luaL_checkinteger(L, 1));
    const std::string look = luaL_checkstring(L, 2);
    lua_pushboolean(L, h && h->set_look && h->set_look(part - 1, look));
    return 1;
}

int l_take_off(lua_State* L) {
    Host* h = host_of(L);
    const int part = int(luaL_checkinteger(L, 1));
    if (h && h->take_off) h->take_off(part - 1);
    return 0;
}

int l_use_slot(lua_State* L) {
    Host* h = host_of(L);
    const int i = int(luaL_checkinteger(L, 1));
    if (h && h->use_slot) h->use_slot(i - 1);
    return 0;
}

int l_move_slot(lua_State* L) {
    Host* h = host_of(L);
    const int a = int(luaL_checkinteger(L, 1)), b = int(luaL_checkinteger(L, 2));
    lua_pushboolean(L, h && h->move_slot && h->move_slot(a - 1, b - 1));
    return 1;
}

int l_split_slot(lua_State* L) {
    Host* h = host_of(L);
    const int a = int(luaL_checkinteger(L, 1)), b = int(luaL_checkinteger(L, 2));
    lua_pushboolean(L, h && h->split_slot && h->split_slot(a - 1, b - 1));
    return 1;
}

int l_prompt(lua_State* L) {
    Host* h = host_of(L);
    lua_pushstring(L, h && h->prompt ? h->prompt().c_str() : "");
    return 1;
}

int l_messages(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->messages) return 1;
    const std::vector<std::string> m = h->messages();
    for (size_t i = 0; i < m.size(); ++i) {
        lua_pushstring(L, m[i].c_str());
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_captured(lua_State* L) {
    Host* h = host_of(L);
    lua_pushboolean(L, h && h->captured && h->captured());
    return 1;
}

// One list of recipes, shared by the inventory's crafting column and the
// hammer's build menu: the two halves of one table, told apart by which
// host function filled the vector, never by a field here.
void push_recipes(lua_State* L, const std::vector<RecipeView>& v) {
    lua_newtable(L);
    for (size_t i = 0; i < v.size(); ++i) {
        const RecipeView& r = v[i];
        lua_newtable(L);
        set_str(L, "id", r.id);
        set_str(L, "name", r.name);
        set_str(L, "description", r.description);
        set_str(L, "category", r.category);
        set_str(L, "station", r.station);
        set_str(L, "output", r.output);
        set_num(L, "count", r.count);
        set_bool(L, "builds", r.builds);
        set_bool(L, "can_make", r.can_make);
        set_str(L, "blocked", r.blocked);
        set_bool(L, "selected", r.selected);
        lua_newtable(L);
        for (size_t k = 0; k < r.cost.size(); ++k) {
            lua_newtable(L);
            set_str(L, "id", r.cost[k].id);
            set_str(L, "name", r.cost[k].name);
            set_num(L, "need", r.cost[k].need);
            set_num(L, "have", r.cost[k].have);
            set_num(L, "stored", r.cost[k].stored);
            set_num(L, "worn", r.cost[k].worn);
            lua_rawseti(L, -2, lua_Integer(k + 1));
        }
        lua_setfield(L, -2, "cost");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
}

int l_recipes(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->recipes) { lua_newtable(L); return 1; }
    push_recipes(L, h->recipes());
    return 1;
}

int l_station(lua_State* L) {
    Host* h = host_of(L);
    const std::string s = h && h->station ? h->station() : std::string();
    const std::string id = h && h->station_id ? h->station_id() : std::string();
    lua_pushlstring(L, s.data(), s.size());
    lua_pushlstring(L, id.data(), id.size());
    return 2;
}

int l_leave_station(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->leave_station) h->leave_station();
    return 0;
}

int l_build_recipes(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->build_recipes) { lua_newtable(L); return 1; }
    push_recipes(L, h->build_recipes());
    return 1;
}

int l_build_select(lua_State* L) {
    Host* h = host_of(L);
    const char* id = luaL_checkstring(L, 1);
    if (h && h->build_select) h->build_select(id);
    return 0;
}

int l_craft(lua_State* L) {
    Host* h = host_of(L);
    const char* id = luaL_checkstring(L, 1);
    if (!h || !h->craft) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "no crafting");
        return 2;
    }
    const std::string why = h->craft(id);
    lua_pushboolean(L, why.empty());
    lua_pushstring(L, why.c_str());
    return 2;
}

int l_repairs(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->repairs || !h->mends_here || !h->mends_here()) { lua_pushnil(L); return 1; }
    const std::vector<RepairView> v = h->repairs();
    lua_newtable(L);
    for (size_t i = 0; i < v.size(); ++i) {
        lua_newtable(L);
        set_num(L, "place", v[i].place);
        set_bool(L, "worn", v[i].worn);
        set_str(L, "id", v[i].id);
        set_str(L, "name", v[i].name);
        set_num(L, "condition", v[i].condition);
        set_num(L, "after", v[i].after);
        lua_newtable(L);
        set_str(L, "id", v[i].cost.id);
        set_str(L, "name", v[i].cost.name);
        set_num(L, "need", v[i].cost.need);
        set_num(L, "have", v[i].cost.have);
        set_num(L, "stored", v[i].cost.stored);
        lua_setfield(L, -2, "cost");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_repair(lua_State* L) {
    Host* h = host_of(L);
    const int place = int(luaL_checkinteger(L, 1));
    const std::string why = h && h->repair ? h->repair(place) : std::string("no repairs");
    lua_pushboolean(L, why.empty());
    lua_pushstring(L, why.c_str());
    return 2;
}

void push_entries(lua_State* L, const std::vector<JournalView>& v) {
    lua_newtable(L);
    for (size_t i = 0; i < v.size(); ++i) {
        lua_newtable(L);
        set_num(L, "game_seconds", v[i].game_seconds);
        set_num(L, "day", v[i].day);
        set_num(L, "hour", v[i].hour);
        set_str(L, "cat", v[i].cat);
        set_str(L, "text", v[i].text);
        set_str(L, "subject", v[i].subject);
        set_bool(L, "toast", v[i].toast);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
}

int l_journal(lua_State* L) {
    Host* h = host_of(L);
    const int n = lua_isnumber(L, 1) ? int(lua_tointeger(L, 1)) : 0;
    if (!h || !h->journal) { lua_newtable(L); return 1; }
    push_entries(L, h->journal(n));
    return 1;
}

int l_toasts(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->toasts) { lua_newtable(L); return 1; }
    push_entries(L, h->toasts());
    return 1;
}

// engine.skills() -> { {id, name, group, description, level, progress,
// need, value, hidden, benefits = {...}, next_perk, next_perk_at}, ... }
int l_skills(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->skills) return 1;
    const std::vector<SkillView> v = h->skills();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_newtable(L);
        set_str(L, "id", v[i].id);
        set_str(L, "name", v[i].name);
        set_str(L, "group", v[i].group);
        set_str(L, "description", v[i].description);
        set_num(L, "level", v[i].level);
        set_num(L, "progress", v[i].progress);
        set_num(L, "need", v[i].need);
        set_num(L, "value", v[i].value);
        set_bool(L, "hidden", v[i].hidden);
        set_str(L, "next_perk", v[i].next_perk);
        set_num(L, "next_perk_at", v[i].next_perk_at);
        lua_newtable(L);
        for (size_t k = 0; k < v[i].benefits.size(); ++k) {
            lua_pushstring(L, v[i].benefits[k].c_str());
            lua_rawseti(L, -2, lua_Integer(k + 1));
        }
        lua_setfield(L, -2, "benefits");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

float field_or(lua_State* L, int idx, const char* k, float def) {
    lua_getfield(L, idx, k);
    const float v = lua_isnumber(L, -1) ? float(lua_tonumber(L, -1)) : def;
    lua_pop(L, 1);
    return v;
}

int l_map(lua_State* L) {
    Host* h = host_of(L);
    const MapInfo m = h && h->map_info ? h->map_info() : MapInfo();
    lua_newtable(L);
    lua_pushboolean(L, m.ready);      lua_setfield(L, -2, "ready");
    lua_pushnumber(L, m.extent);      lua_setfield(L, -2, "extent");
    lua_pushnumber(L, m.radius);      lua_setfield(L, -2, "radius");
    lua_pushinteger(L, m.width);      lua_setfield(L, -2, "width");
    lua_pushinteger(L, m.height);     lua_setfield(L, -2, "height");
    lua_pushnumber(L, m.x);           lua_setfield(L, -2, "x");
    lua_pushnumber(L, m.z);           lua_setfield(L, -2, "z");
    lua_pushnumber(L, m.fx);          lua_setfield(L, -2, "fx");
    lua_pushnumber(L, m.fz);          lua_setfield(L, -2, "fz");
    lua_pushnumber(L, m.spawn_x);     lua_setfield(L, -2, "spawn_x");
    lua_pushnumber(L, m.spawn_z);     lua_setfield(L, -2, "spawn_z");
    lua_newtable(L);
    for (size_t k = 0; k < m.spans.size(); ++k) {
        lua_pushnumber(L, m.spans[k]);
        lua_rawseti(L, -2, lua_Integer(k + 1));
    }
    lua_setfield(L, -2, "spans");
    lua_pushinteger(L, m.span + 1);   lua_setfield(L, -2, "span");
    lua_pushnumber(L, m.ping_s);      lua_setfield(L, -2, "ping_s");
    lua_pushstring(L, m.biome.c_str()); lua_setfield(L, -2, "biome");
    return 1;
}

MapShow read_show(lua_State* L) {
    MapShow s;
    if (lua_istable(L, 1)) {
        s.on = true;
        s.x = field_or(L, 1, "x", 0.0f);
        s.y = field_or(L, 1, "y", 0.0f);
        s.w = field_or(L, 1, "w", 0.0f);
        s.h = field_or(L, 1, "h", 0.0f);
        s.cx = field_or(L, 1, "cx", 0.0f);
        s.cz = field_or(L, 1, "cz", 0.0f);
        s.mpp = field_or(L, 1, "mpp", 10.0f);
    }
    return s;
}

int l_map_mini(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->map_mini) h->map_mini(read_show(L));
    return 0;
}

int l_map_show(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->map_show) return 0;
    MapShow s;
    if (lua_istable(L, 1)) {
        s.on = true;
        s.x = field_or(L, 1, "x", 0.0f);
        s.y = field_or(L, 1, "y", 0.0f);
        s.w = field_or(L, 1, "w", 0.0f);
        s.h = field_or(L, 1, "h", 0.0f);
        s.cx = field_or(L, 1, "cx", 0.0f);
        s.cz = field_or(L, 1, "cz", 0.0f);
        s.mpp = field_or(L, 1, "mpp", 10.0f);
    }
    h->map_show(s);
    return 0;
}

int l_map_to_screen(lua_State* L) {
    Host* h = host_of(L);
    float a = 0.0f, b = 0.0f;
    const bool mini = lua_isstring(L, 3) && std::string(lua_tostring(L, 3)) == "mini";
    if (h && h->map_to_screen)
        h->map_to_screen(float(luaL_checknumber(L, 1)), float(luaL_checknumber(L, 2)), mini, a, b);
    lua_pushnumber(L, a);
    lua_pushnumber(L, b);
    return 2;
}

int l_map_to_world(lua_State* L) {
    Host* h = host_of(L);
    float a = 0.0f, b = 0.0f;
    if (h && h->map_to_world) h->map_to_world(float(luaL_checknumber(L, 1)), float(luaL_checknumber(L, 2)), a, b);
    lua_pushnumber(L, a);
    lua_pushnumber(L, b);
    return 2;
}

int l_dialogue(lua_State* L) {
    Host* h = host_of(L);
    const DialogueView d = h && h->dialogue ? h->dialogue() : DialogueView();
    if (!d.open) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 4);
    set_str(L, "speaker", d.speaker);
    set_str(L, "text", d.text);
    lua_pushinteger(L, d.line);  lua_setfield(L, -2, "line");
    lua_pushinteger(L, d.lines); lua_setfield(L, -2, "lines");
    return 1;
}

int l_dialogue_next(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->dialogue_next) h->dialogue_next();
    return 0;
}

int l_creatures(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->creatures) return 1;
    const std::vector<CreatureView> v = h->creatures();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_createtable(L, 0, 10);
        lua_pushinteger(L, lua_Integer(v[i].id));  lua_setfield(L, -2, "id");
        lua_pushstring(L, v[i].kind.c_str());      lua_setfield(L, -2, "kind");
        lua_pushstring(L, v[i].name.c_str());      lua_setfield(L, -2, "name");
        lua_pushinteger(L, v[i].stars);            lua_setfield(L, -2, "stars");
        lua_pushnumber(L, v[i].health);            lua_setfield(L, -2, "health");
        lua_pushnumber(L, v[i].max_health);        lua_setfield(L, -2, "max_health");
        lua_pushnumber(L, v[i].dist);              lua_setfield(L, -2, "dist");
        lua_pushnumber(L, v[i].hurt_s);            lua_setfield(L, -2, "hurt_s");
        lua_pushboolean(L, v[i].npc);              lua_setfield(L, -2, "npc");
        set_bool(L, "bleeding", v[i].bleeding);
        set_bool(L, "burning", v[i].burning);
        lua_pushnumber(L, v[i].sx);                lua_setfield(L, -2, "sx");
        lua_pushnumber(L, v[i].sy);                lua_setfield(L, -2, "sy");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_people(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->people) return 1;
    const std::vector<PersonView> v = h->people();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_createtable(L, 0, 5);
        lua_pushinteger(L, v[i].id);           lua_setfield(L, -2, "id");
        lua_pushstring(L, v[i].name.c_str());  lua_setfield(L, -2, "name");
        lua_pushnumber(L, v[i].dist);          lua_setfield(L, -2, "dist");
        lua_pushnumber(L, v[i].sx);            lua_setfield(L, -2, "sx");
        lua_pushnumber(L, v[i].sy);            lua_setfield(L, -2, "sy");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_set_profile(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->set_profile) h->set_profile(lua_toboolean(L, 1) != 0);
    return 0;
}

void push_profile_rows(lua_State* L, const std::vector<ProfileRow>& rows, const char* field) {
    lua_createtable(L, int(rows.size()), 0);
    for (size_t i = 0; i < rows.size(); ++i) {
        lua_createtable(L, 0, 3);
        lua_pushstring(L, rows[i].name.c_str()); lua_setfield(L, -2, "name");
        lua_pushnumber(L, rows[i].ms);           lua_setfield(L, -2, "ms");
        lua_pushnumber(L, rows[i].max_ms);       lua_setfield(L, -2, "max");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, field);
}

int l_profile(lua_State* L) {
    Host* h = host_of(L);
    ProfileView v;
    if (h && h->profile) v = h->profile();
    lua_createtable(L, 0, 14);
    lua_pushboolean(L, v.on);              lua_setfield(L, -2, "on");
    lua_pushboolean(L, v.ready);           lua_setfield(L, -2, "ready");
    lua_pushboolean(L, v.vsync);           lua_setfield(L, -2, "vsync");
    lua_pushnumber(L, v.fps);              lua_setfield(L, -2, "fps");
    lua_pushnumber(L, v.frame_ms);         lua_setfield(L, -2, "frame_ms");
    lua_pushnumber(L, v.frame_max_ms);     lua_setfield(L, -2, "frame_max_ms");
    lua_pushnumber(L, v.gpu_ms);           lua_setfield(L, -2, "gpu_ms");
    lua_pushnumber(L, v.gpu_serial_ms);    lua_setfield(L, -2, "gpu_serial_ms");
    lua_pushinteger(L, v.width);           lua_setfield(L, -2, "width");
    lua_pushinteger(L, v.height);          lua_setfield(L, -2, "height");
    push_profile_rows(L, v.cpu, "cpu");
    push_profile_rows(L, v.gpu, "gpu");
    return 1;
}

int l_map_marks(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->map_marks) return 1;
    const std::vector<MapMarkView> v = h->map_marks();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_createtable(L, 0, 7);
        lua_pushinteger(L, lua_Integer(v[i].id)); lua_setfield(L, -2, "id");
        lua_pushnumber(L, v[i].x);                lua_setfield(L, -2, "x");
        lua_pushnumber(L, v[i].z);                lua_setfield(L, -2, "z");
        lua_pushstring(L, v[i].label.c_str());    lua_setfield(L, -2, "label");
        lua_pushstring(L, v[i].kind.c_str());     lua_setfield(L, -2, "kind");
        lua_pushboolean(L, v[i].mine);            lua_setfield(L, -2, "mine");
        lua_pushinteger(L, lua_Integer(v[i].site)); lua_setfield(L, -2, "site");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_friends(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->friends) return 1;
    const std::vector<FriendView> v = h->friends();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_createtable(L, 0, 5);
        lua_pushinteger(L, v[i].id); lua_setfield(L, -2, "id");
        set_str(L, "name", v[i].name);
        set_num(L, "x", v[i].x);
        set_num(L, "z", v[i].z);
        set_num(L, "turn", std::atan2(std::cos(v[i].yaw), std::sin(v[i].yaw)) * 57.29578);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int l_ping(lua_State* L) {
    Host* h = host_of(L);
    const float x = float(luaL_checknumber(L, 1)), z = float(luaL_checknumber(L, 2));
    if (h && h->ping) h->ping(x, z);
    return 0;
}
int l_pings(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->pings) return 1;
    const std::vector<PingView> v = h->pings();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_createtable(L, 0, 4);
        lua_pushinteger(L, v[i].player); lua_setfield(L, -2, "player");
        set_str(L, "name", v[i].name);
        set_num(L, "x", v[i].x);
        set_num(L, "z", v[i].z);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_raft(lua_State* L) {
    Host* h = host_of(L);
    if (!h || !h->raft) { lua_pushnil(L); return 1; }
    const RaftView v = h->raft();
    if (!v.aboard) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 36);
    lua_pushnumber(L, v.wind_x);        lua_setfield(L, -2, "wind_x");
    lua_pushnumber(L, v.wind_z);        lua_setfield(L, -2, "wind_z");
    lua_pushnumber(L, v.wind_speed);    lua_setfield(L, -2, "wind_speed");
    lua_pushnumber(L, v.head_x);        lua_setfield(L, -2, "head_x");
    lua_pushnumber(L, v.head_z);        lua_setfield(L, -2, "head_z");
    lua_pushnumber(L, v.speed);         lua_setfield(L, -2, "speed");
    lua_pushnumber(L, v.off_wind_deg);  lua_setfield(L, -2, "off_wind_deg");
    lua_pushnumber(L, v.drive);         lua_setfield(L, -2, "drive");
    lua_pushnumber(L, v.sail_share);    lua_setfield(L, -2, "sail_share");
    lua_pushnumber(L, v.hull);          lua_setfield(L, -2, "hull");
    lua_pushnumber(L, v.hull_max);      lua_setfield(L, -2, "hull_max");
    lua_pushinteger(L, v.ladder);       lua_setfield(L, -2, "ladder");
    lua_pushstring(L, v.sail.c_str());      lua_setfield(L, -2, "sail");
    lua_pushstring(L, v.point.c_str());     lua_setfield(L, -2, "point");
    lua_pushstring(L, v.relation.c_str());  lua_setfield(L, -2, "relation");
    lua_pushstring(L, v.tack.c_str());      lua_setfield(L, -2, "tack");
    lua_pushstring(L, v.turning.c_str());   lua_setfield(L, -2, "turning");
    lua_pushstring(L, v.beaufort.c_str());  lua_setfield(L, -2, "beaufort");
    lua_pushnumber(L, v.from_deg);      lua_setfield(L, -2, "from_deg");
    lua_pushnumber(L, v.north_deg);     lua_setfield(L, -2, "north_deg");
    lua_pushnumber(L, v.dead_deg);      lua_setfield(L, -2, "dead_deg");
    lua_pushnumber(L, v.polar_best);    lua_setfield(L, -2, "polar_best");
    lua_pushnumber(L, v.polar_worst);   lua_setfield(L, -2, "polar_worst");
    lua_pushnumber(L, v.best_share);    lua_setfield(L, -2, "best_share");
    lua_pushstring(L, v.name.c_str());  lua_setfield(L, -2, "name");
    lua_pushstring(L, v.icon.c_str());  lua_setfield(L, -2, "icon");
    lua_pushnumber(L, v.length);        lua_setfield(L, -2, "length");
    lua_pushnumber(L, v.beam);          lua_setfield(L, -2, "beam");
    lua_pushnumber(L, v.mast);          lua_setfield(L, -2, "mast");
    lua_pushnumber(L, v.brace_deg);     lua_setfield(L, -2, "brace_deg");
    lua_pushboolean(L, v.polar_full);   lua_setfield(L, -2, "polar_full");
    lua_createtable(L, int(v.polar.size()), 0);
    for (size_t i = 0; i < v.polar.size(); ++i) {
        lua_pushnumber(L, v.polar[i]);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "polar");
    return 1;
}

int l_map_pin(lua_State* L) {
    Host* h = host_of(L);
    const float x = float(luaL_checknumber(L, 1)), z = float(luaL_checknumber(L, 2));
    lua_pushinteger(L, lua_Integer(h && h->map_pin ? h->map_pin(x, z) : 0));
    return 1;
}

int l_map_unpin(lua_State* L) {
    Host* h = host_of(L);
    const uint32_t id = uint32_t(luaL_checkinteger(L, 1));
    lua_pushboolean(L, h && h->map_unpin && h->map_unpin(id));
    return 1;
}

int l_map_edit(lua_State* L) {
    Host* h = host_of(L);
    const uint32_t id = uint32_t(luaL_checkinteger(L, 1));
    const std::string label = luaL_checkstring(L, 2), kind = luaL_checkstring(L, 3);
    lua_pushboolean(L, h && h->map_edit && h->map_edit(id, label, kind));
    return 1;
}

int l_map_pin_kinds(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->map_pin_kinds) return 1;
    const std::vector<MapPinKindView> v = h->map_pin_kinds();
    for (size_t i = 0; i < v.size(); ++i) {
        lua_createtable(L, 0, 2);
        set_str(L, "kind", v[i].kind);
        set_str(L, "name", v[i].name);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

int l_view_point(lua_State* L) {
    Host* h = host_of(L);
    const float x = float(luaL_checknumber(L, 1)), z = float(luaL_checknumber(L, 2));
    const ViewPoint p = h && h->view_point ? h->view_point(x, z) : ViewPoint();
    lua_pushnumber(L, p.sx);
    lua_pushnumber(L, p.sy);
    lua_pushboolean(L, p.on);
    lua_pushnumber(L, p.dist);
    return 4;
}

int l_saves(lua_State* L) {
    Host* h = host_of(L);
    lua_newtable(L);
    if (!h || !h->saves) return 1;
    const SavesView v = h->saves();
    lua_newtable(L);
    for (size_t i = 0; i < v.worlds.size(); ++i) {
        const WorldSaveView& w = v.worlds[i];
        lua_newtable(L);
        set_str(L, "name", w.name);
        set_str(L, "why", w.why);
        set_str(L, "modified", w.modified);
        set_str(L, "seed", std::to_string(w.seed));
        set_num(L, "generator", w.generator);
        set_num(L, "day", w.day);
        set_num(L, "hour", w.hour);
        set_bool(L, "playable", w.playable);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "worlds");
    lua_newtable(L);
    for (size_t i = 0; i < v.characters.size(); ++i) {
        lua_newtable(L);
        set_str(L, "name", v.characters[i].name);
        set_str(L, "modified", v.characters[i].modified);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "characters");
    set_str(L, "last_world", v.last_world);
    set_str(L, "last_character", v.last_character);
    set_str(L, "world", v.world);
    set_str(L, "character", v.character);
    set_str(L, "message", v.message);
    set_str(L, "backdrop_seed", std::to_string(v.backdrop_seed));
    set_num(L, "generator", v.generator);
    set_bool(L, "front_end", v.front_end);
    set_bool(L, "active", v.active);
    set_bool(L, "friends", v.friends);
    set_str(L, "join_address", v.join_address);
    set_str(L, "join_character", v.join_character);
    set_str(L, "join_password", v.join_password);
    return 1;
}

std::string field_string(lua_State* L, int t, const char* k) {
    lua_getfield(L, t, k);
    std::string out;
    if (lua_isstring(L, -1)) out = lua_tostring(L, -1);
    lua_pop(L, 1);
    return out;
}

int l_play(lua_State* L) {
    Host* h = host_of(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    PlayRequest r;
    r.world = field_string(L, 1, "world");
    r.character = field_string(L, 1, "character");
    r.seed = field_string(L, 1, "seed");
    lua_getfield(L, 1, "create");
    r.create = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_getfield(L, 1, "friends");
    r.friends = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_pushstring(L, h && h->play ? h->play(r).c_str() : "no session host");
    return 1;
}

int l_delete_save(lua_State* L) {
    Host* h = host_of(L);
    const std::string kind = luaL_checkstring(L, 1), name = luaL_checkstring(L, 2);
    lua_pushstring(L, h && h->delete_save ? h->delete_save(kind, name).c_str() : "no session host");
    return 1;
}

int l_regenerate(lua_State* L) {
    Host* h = host_of(L);
    const std::string name = luaL_checkstring(L, 1);
    lua_pushstring(L, h && h->regenerate ? h->regenerate(name).c_str() : "no session host");
    return 1;
}

int l_save_and_quit(lua_State* L) {
    Host* h = host_of(L);
    const bool to_menu = lua_toboolean(L, 1) != 0;
    lua_pushstring(L, h && h->save_and_quit ? h->save_and_quit(to_menu).c_str() : "no session host");
    return 1;
}

int l_join(lua_State* L) {
    Host* h = host_of(L);
    const std::string address = luaL_checkstring(L, 1), character = luaL_checkstring(L, 2), password = luaL_optstring(L, 3, "");
    lua_pushstring(L, h && h->join ? h->join(address, character, password).c_str() : "no session host");
    return 1;
}
int l_joining(lua_State* L) {
    Host* h = host_of(L);
    lua_pushstring(L, h && h->joining ? h->joining().c_str() : "");
    return 1;
}
int l_join_stop(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->join_stop) h->join_stop();
    return 0;
}
int l_join_enter(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->join_enter) h->join_enter();
    return 0;
}
int l_let_friends(lua_State* L) {
    Host* h = host_of(L);
    if (h && h->let_friends) h->let_friends(lua_toboolean(L, 1) != 0);
    return 0;
}
int l_company(lua_State* L) {
    Host* h = host_of(L);
    const CompanyView v = h && h->company ? h->company() : CompanyView();
    lua_newtable(L);
    lua_newtable(L);
    for (size_t i = 0; i < v.people.size(); ++i) {
        lua_newtable(L);
        set_str(L, "name", v.people[i].name);
        set_bool(L, "you", v.people[i].you);
        set_bool(L, "host", v.people[i].host);
        set_num(L, "ping", v.people[i].ping_ms);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "people");
    lua_newtable(L);
    for (size_t i = 0; i < v.addresses.size(); ++i) {
        lua_pushstring(L, v.addresses[i].c_str());
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    lua_setfield(L, -2, "addresses");
    set_bool(L, "guest", v.guest);
    set_str(L, "host", v.host);
    set_bool(L, "wanted", v.wanted);
    set_bool(L, "open", v.open);
    set_str(L, "why", v.why);
    return 1;
}

}  // namespace

void open_engine_module(lua_State* L, Host* host) {
    lua_pushlightuserdata(L, host);
    lua_setfield(L, LUA_REGISTRYINDEX, kHostKey);
    static const luaL_Reg fns[] = {
        {"quit", l_quit},
        {"set_paused", l_set_paused},
        {"sound", l_sound},
        {"paused", l_paused},
        {"capture_mouse", l_capture_mouse},
        {"tunables", l_tunables},
        {"get", l_get},
        {"set", l_set},
        {"display", l_display},
        {"display_modes", l_display_modes},
        {"apply_display", l_apply_display},
        {"log", l_log},
        {"time", l_time},
        {"player", l_player},
        {"inventory", l_inventory},
        {"chest", l_chest},
        {"chest_put", l_chest_put},
        {"chest_take", l_chest_take},
        {"chest_move", l_chest_move},
        {"toss", l_toss},
        {"item", l_item},
        {"set_look", l_set_look},
        {"take_off", l_take_off},
        {"use_slot", l_use_slot},
        {"move_slot", l_move_slot},
        {"split_slot", l_split_slot},
        {"prompt", l_prompt},
        {"messages", l_messages},
        {"captured", l_captured},
        {"recipes", l_recipes},
        {"craft", l_craft},
        {"repairs", l_repairs},
        {"repair", l_repair},
        {"station", l_station},
        {"leave_station", l_leave_station},
        {"dialogue", l_dialogue},
        {"dialogue_next", l_dialogue_next},
        {"build_recipes", l_build_recipes},
        {"build_select", l_build_select},
        {"journal", l_journal},
        {"toasts", l_toasts},
        {"skills", l_skills},
        {"map", l_map},
        {"map_show", l_map_show},
        {"map_mini", l_map_mini},
        {"map_to_screen", l_map_to_screen},
        {"map_to_world", l_map_to_world},
        {"map_marks", l_map_marks},
        {"creatures", l_creatures},
        {"people", l_people},
        {"friends", l_friends},
        {"ping", l_ping},
        {"pings", l_pings},
        {"raft", l_raft},
        {"set_profile", l_set_profile},
        {"profile", l_profile},
        {"map_pin", l_map_pin},
        {"map_unpin", l_map_unpin},
        {"map_edit", l_map_edit},
        {"map_pin_kinds", l_map_pin_kinds},
        {"view_point", l_view_point},
        {"saves", l_saves},
        {"play", l_play},
        {"delete_save", l_delete_save},
        {"regenerate", l_regenerate},
        {"save_and_quit", l_save_and_quit},
        {"join", l_join},
        {"joining", l_joining},
        {"join_stop", l_join_stop},
        {"join_enter", l_join_enter},
        {"let_friends", l_let_friends},
        {"company", l_company},
        {nullptr, nullptr},
    };
    luaL_newlib(L, fns);
    lua_setglobal(L, "engine");
}

}  // namespace ui
}  // namespace engine

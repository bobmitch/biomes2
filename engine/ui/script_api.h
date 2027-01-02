// ---------------------------------------------------------------------------
// What Lua may ask of the engine: the `engine` module.
//
// The engine side is a table of callbacks and a registry of TUNABLES -- named
// numbers with a range, a getter and a setter -- filled in by the window loop
// (main.cpp), which owns the renderer, the camera and the window. Scripts
// never see a C++ object. They see numbers by name, so a panel can be built
// from the registry without the script knowing what any of them mean, and a
// new knob is one line in C++.
//
// Lua functions (all under the global `engine`):
//   engine.quit()
//   engine.set_paused(bool), engine.paused() -> bool
//   engine.capture_mouse(bool)
//   engine.tunables() -> { {id, group, label, kind, min, max, step, value,
//                           unit, choices = {..}}, ... }
//   engine.get(id) -> number, engine.set(id, number)
//   engine.display() -> {width, height, mode, vsync, forced}   mode: "windowed" | "borderless"
//   engine.display_modes() -> { {width, height}, ... }  what this monitor offers
//   engine.apply_display{width=, height=, mode=, vsync=}
//   engine.log(text)
//   engine.time() -> seconds since start (wall clock, runs while paused)
//   engine.sound(id [, x, y, z]) -> bool   a game/data/audio.json event, at a point or at
//                                          the listener (docs/adr-020-audio.md)
//
// The player (engine/player/survival.h). Slots are 1..32, the hotbar 1..8:
//   engine.player() -> {health, max_health, stamina, max_stamina, since_stamina, hurt,
//                       dead, walking, day, hour, equipped (slot or 0),
//                       worn = {head, chest, legs, feet} (item ids or ""), armor, poise_max, poise (0..1), staggered,
//                       worn_condition = {1..0, ...}, weight (kg worn), load (its name), load_lines = {kg, ...} (where the next load begins),
//                       breath, max_breath, capabilities = {"dive", ...},
//                       conditions = { {id = "bleed" or "burn", left (0..1 of its time), meter (0..1)}, ... },
//                       foods = { {id, name, value, share, time_left, can_eat}, ... }}
//   engine.inventory() -> { {id, name, count, condition (1 as made, 0 broken),
//                            strength (of its damage, so worn)}, ... } 32, id "" empty
//   engine.item(id) -> {id, name, description, kind, stack, health, stamina,
//                       regen, duration, wear_slot, armor, weight, noise, hand_speed, poise, wood_damage,
//                       damage, types and builds (in words), takes (a garment's, in words), reach, wears, mends (a material's name), mends_at (a station's id)} or nil
//   engine.set_look(part, look)   what a part (1 head, 2 chest, 3 legs, 4 feet) shows:
//                                 "" what is worn, "-" nothing, or a garment's
//                                 id. Its numbers stay the worn one's.
//   engine.take_off(part)         what is worn there, into the bag
//   engine.use_slot(i)            eat a food, equip or put away a tool, put
//                                 on a garment
//   engine.move_slot(from, to) -> bool, engine.split_slot(from, to) -> bool
//   engine.prompt() -> text       what E would do now, "" for nothing
//   engine.messages() -> { text, ... }  what happened since the last call
//   engine.captured() -> bool     whether the mouse is captured for looking
//
// Crafting and the journal (ADR-009). A recipe is KNOWN once every item in
// its cost has been held, so `recipes()` lists what the player has learned,
// each with what it needs, what they have of it, and why it cannot be made
// right now:
//   engine.recipes() -> { {id, name, description, category, station, output,
//                          count, builds, can_make, blocked, selected,
//                          cost = { {id, name, need, have}, ... }}, ... }
//                         what is MADE in the inventory: never a piece
//   engine.craft(id) -> ok, message
//   engine.station() -> name, id   the station being used (E on it), or "", ""
//   engine.leave_station()         back to the hands, and any chest shut
//   engine.chest() -> name, { as inventory's } or nil      the chest that is open
//   engine.chest_put(slot, to, n), chest_take(slot, to, n), chest_move(slot, to, n) -> bool
//                                  bag to chest, chest to bag, within it: n 0 all of it, to 0 anywhere
//   engine.toss(slot, n) -> bool   thrown down in front of them, n 0 all of it
//   engine.repairs() -> { {place, worn, id, name, condition, after, cost = {id, name, need, have}}, ... }
//                                  what the station in use would mend, or nil if it mends nothing
//   engine.repair(place) -> ok, message
// Building (ADR-009 phase 2) is the other half of the same table, and the
// hammer is what opens it: a piece is PLACED, never made into the bag, so
// these never appear in recipes() and the build menu is the only way to
// reach them. `selected` is the one the hammer currently holds.
//   engine.build_recipes() -> the same fields, pieces only
//   engine.build_select(id)       put that piece in the hammer's hand
//   engine.journal(count) -> { {day, hour, cat, text, subject, toast}, ... }
//                            newest first; count 0 or absent is all of it
//   engine.toasts() -> { ... }    the entries that announced themselves
//                                 since the last call (drained, as
//                                 messages() is), same fields
// An item's icon is the image "icon:<id>" (ui_render_d3d12.cpp).
//
// The map (ADR-016). The engine draws the painted image and the player into
// a rect; the script says whether it is shown, where, and at what zoom. The
// map is NORTH-UP with east on the right (engine/map/map_view.h).
//   engine.map() -> {ready, extent, radius, width, height (the target),
//                    x, z, fx, fz (the player and their facing),
//                    spawn_x, spawn_z}
//   engine.map_show{x=, y=, w=, h=, cx=, cz=, mpp=}   pixels, world centre,
//                    metres per pixel; w or h 0 is the whole target
//   engine.map_show(nil)                               hides it
//   engine.map_mini{x=, y=, w=, h=, cx=, cz=, mpp=}   the minimap's rect (all
//                    explicit), or nil to hide it; map().spans are its zoom
//                    steps in metres across and map().span the first
//   engine.map_to_screen(x, z[, "mini"]) -> px, py   through the full map's
//                    view last shown, or the minimap's
//   engine.map_marks() -> { {id, x, z, label, kind, mine, site}, ... }  this
//                    character's marks in this world; `mine` is a player's pin
//   engine.map_pin(x, z) -> id    a player's pin there: the first of the pin
//                    kinds, unnamed
//   engine.map_edit(id, label, kind) -> bool   renames it and sets its icon;
//                    false if it is not the player's, or no such pin kind
//   engine.map_pin_kinds() -> { {kind, name}, ... }   the icons offered
//   engine.map_unpin(id) -> bool  false if it is not the player's to remove
//   The icon for a mark kind is the image "icon:map.<kind>" (map.json).
//   engine.map_to_world(px, py) -> x, z
//
//   engine.friends() -> { {id, name, x, z, turn}, ... }  everybody else, for the map: turn is
//       degrees clockwise on it from pointing right
//   engine.ping(x, z)       points a place out to them
//   engine.pings() -> { {player, name, x, z}, ... }  what they have pointed out since last asked
//   engine.view_point(x, z) -> sx, sy, on, dist   where the ground there
//                    stands in the PLAY view: a fraction of the view (y
//                    down), whether that is on screen, metres from the
//                    player. Off screen, sx and sy lie outside 0..1 on the
//                    side to turn to, behind the camera included
//
// Creatures (ADR-017 decision 3): every live creature within 40 m whose
// head is on screen and in clear view, nearest first, for the nameplates.
// sx, sy are the head's place on screen as a FRACTION of the view (0..1,
// y down); hurt_s is seconds since the player last struck it, -1 never.
//   engine.raft() -> nil, or (aboard a raft, ADR-023) {wind_x, wind_z,
//                    wind_speed, beaufort, head_x, head_z, speed, off_wind_deg,
//                    drive, sail_share, sail, ladder, point, relation, tack,
//                    turning, hull, hull_max} -- RaftView says what each is
//   engine.creatures() -> { {id, kind, name, stars, npc, health, max_health,
//                            dist, hurt_s, sx, sy}, ... }
//   engine.people() -> { {id, name, dist, sx, sy}, ... }: everybody else playing
//                      who is in clear view within 120 m, nearest first
//
// Talking (docs/adr-022-guide-and-hermit.md): the conversation open now.
// What is said and when is progression.lua's; this is only the panel's view.
//   engine.dialogue() -> {speaker, text, line, lines} or nil (none open);
//                        line is 1-based
//   engine.dialogue_next()        the next line, or the end (E and a click
//                                 do the same in the window)
//
// The frame profile (F2, game/scripts/profile.lua). Off until asked for;
// while on the GPU alternates half-second windows of the whole frame and of
// every pass serialised behind a barrier (renderer.h's LiveGpu). Times in ms,
// each a mean over the last window with the worst single frame beside it:
//   engine.set_profile(bool)
//   engine.profile() -> {on, ready, fps, frame_ms, frame_max_ms, gpu_ms,
//                        gpu_serial_ms, width, height, vsync,
//                        cpu = { {name, ms, max}, ... },   in the loop's order
//                        gpu = { {name, ms, max}, ... }}   in the frame's order
// ---------------------------------------------------------------------------
#ifndef ENGINE_UI_SCRIPT_API_H
#define ENGINE_UI_SCRIPT_API_H

#include <functional>
#include <string>
#include <vector>

struct lua_State;

namespace engine {
namespace ui {

enum class TunableKind { Range, Toggle, Choice };

struct Tunable {
    std::string id;       // stable: settings files and scripts use it
    std::string group;    // "Graphics" is the options screen; the rest is the tuning panel
    std::string label;
    TunableKind kind = TunableKind::Range;
    float min = 0.0f, max = 1.0f, step = 0.01f;
    std::string unit;                     // shown after the value
    std::vector<std::string> choices;     // Choice: value i is choices[i]
    std::function<float()> get;
    std::function<void(float)> set;
};

struct DisplayState {
    int width = 1280, height = 720;
    bool borderless = false;
    bool vsync = true;
    bool forced = false;   // --res on the command line: saved settings must not override it
};

struct FoodView {
    std::string id, name;
    float value = 0.0f, share = 0.0f, time_left = 0.0f;
    bool can_eat = false;
};

struct PlayerView {
    float health = 0.0f, max_health = 0.0f, stamina = 0.0f, max_stamina = 0.0f;
    float since_stamina = 0.0f;
    bool dead = false, walking = false;
    int day = 1;
    float hour = 0.0f;
    int equipped = 0;   // 1-based slot, 0 for empty hands
    // CLOTHING: the item worn on the head, chest, legs and feet ("" none),
    // the armour and the weight of it all, the load that makes, and the
    // weights the lighter loads go up to.
    std::string worn[5];
    float worn_condition[5] = {1, 1, 1, 1, 1};
    float draw = -1.0f;    // how far back a bow's string is, 0 to 1; under 0, none is
    std::string look[5];   // what each SHOWS: "" what is worn, "-" nothing, or a garment's id
    float armor = 0.0f, weight = 0.0f;
    std::string load;
    std::vector<float> load_lines;
    // POISE (docs/adr-033): what they can take, the share left of it, and
    // whether it is broken this moment.
    float poise_max = 0.0f, poise = 1.0f;
    bool staggered = false;
    // What the equipped tool does: "", "axe", "torch", "dig", "hammer",
    // "weapon". The HUD needs it to know whether to offer the dig radius.
    std::string hand;
    std::vector<FoodView> foods;
    // What they have, or are on the way to (engine/conditions.h): `left` a share
    // of its time, 0 while it is only building, `meter` how near that is.
    struct ConditionView { std::string id; float left = 0.0f, meter = 0.0f; std::string icon; };   // icon: an item's, for a remedy's "heal"
    std::vector<ConditionView> conditions;
    // The player as creatures hear and see them (engine/player/stealth.h).
    bool crouching = false;
    float noise_db = -100.0f;   // source level, dB at 1 m; -100 silent
    float visibility = 0.0f;    // posture and speed, 0..1
    float light = 0.0f;         // the light share an ordinary eye gets, 0..1
    float lux = 0.0f;
    // 1 the moment a creature's blow lands, fading over kHurtFade: the
    // HUD's red edge.
    float hurt = 0.0f;
    // Deaths this session (the death screen opens when it rises), and how
    // the last one went: a grave was left, and they woke in their bed.
    int deaths = 0;
    bool death_grave = false, death_bed = false;
    // SLEEP in a claimed bed: how dark the screen is (0 awake, 1 asleep;
    // the engine fades it down and up), and the day they wake on.
    float sleep = 0.0f;
    int sleep_day = 0;
    // LOADING: how dark the loading screen is (1 until the world has streamed
    // in round the player and they are standing in it, then faded to 0).
    float loading = 0.0f;
    // BREATH (seconds left, and the most there can be) and the CAPABILITIES
    // held (ADR-015 decision 0): what Gifts this character carries.
    float breath = 0.0f, max_breath = 0.0f;
    std::vector<std::string> capabilities;
};

struct SlotView {
    std::string id, name;
    int count = 0;
    float condition = 1.0f;     // 1 as made, 0 broken (docs/adr-034)
    float strength = 1.0f;      // the share of its damage it does so worn
};

struct ItemView {
    bool found = false;
    std::string id, name, description, kind;
    int stack = 1;
    float health = 0.0f, stamina = 0.0f, regen = 0.0f, duration = 0.0f, heal = 0.0f;
    // A garment: where it is worn ("head", "chest", "legs"), its armour,
    // its weight (kg) and the dB it adds to a step; a tool's share of a run with it in the hand; a tool or weapon: its damage and reach.
    std::string wear_slot;
    float guard = -1.0f;       // the share of a blow that comes through it held up; under 0, it cannot be
    std::string builds;                    // in words: "bleeding 22"
    std::string types, takes;              // in words: how it hurts, what a garment turns or lets by
    bool wears = false;                    // it has a durability
    std::string mends, mends_at;           // the material's name, the station's id
    float armor = 0.0f, weight = 0.0f, noise = 0.0f, hand_speed = 1.0f, damage = 0.0f, reach = 0.0f;
    // Poise worn adds, or a blow takes; an axe's damage to wood (`damage` is
    // to a creature), 0 for anything else.
    float poise = 0.0f, wood_damage = 0.0f;
};

// One ingredient of a recipe, with what the player has of it, so the UI can
// show "Wood 2 / 3" without asking about the inventory itself.
struct RecipeCostView {
    std::string id, name;
    int need = 1, have = 0;     // in the bag and the chests in reach together
    int stored = 0;             // ... of which in chests
    int worn = 0;               // ... and of which on them, for an upgrade
};

// The chest that is open, its slots empty or not.
struct ChestView {
    bool open = false;
    std::string name;
    std::vector<SlotView> slots;
};

struct RecipeView {
    std::string id, name, description, category;
    std::string station;        // "" for the hands
    std::string output;         // the item or piece id
    int count = 1;
    bool builds = false;        // the output is a construction piece
    bool can_make = false;
    std::string blocked;        // why not, "" when it can
    bool selected = false;      // build recipes: the one in the hammer's hand
    std::vector<RecipeCostView> cost;
};

// A worn thing the station in use mends, and what that takes.
struct RepairView {
    int place = 0;              // a bag slot 1..32, or 33.. for a part of the body
    bool worn = false;
    std::string id, name;
    float condition = 1.0f, after = 1.0f;   // now, and with what is in the bag
    RecipeCostView cost;
};

struct JournalView {
    double game_seconds = 0.0;
    int day = 1;
    float hour = 0.0f;
    std::string cat, text, subject;
    bool toast = false;
};

// Skills (docs/adr-019-skills.md): one row per skill, its benefits already
// in words, and the next perk and the level it unlocks at.
struct SkillView {
    std::string id, name, group, description;
    int level = 0;
    float progress = 0.0f, need = 0.0f;   // XP toward the next level, and what it costs
    float value = 0.0f;                   // level + progress / need
    bool hidden = false;                  // hidden_at_zero and still at zero
    std::vector<std::string> benefits;    // "Stamina cost -18%"
    std::string next_perk;                // "critical hits", or ""
    int next_perk_at = 0;
};

// The map (ADR-016).
struct MapShow {
    bool on = false;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    float cx = 0.0f, cz = 0.0f, mpp = 10.0f;
};

struct MapMarkView {
    uint32_t id = 0, site = 0;
    float x = 0.0f, z = 0.0f;
    std::string label, kind;
    bool mine = false;
};

struct MapPinKindView { std::string kind, name; };

// A place in the play view (engine.view_point above).
struct ViewPoint {
    float sx = 0.5f, sy = 0.5f, dist = 0.0f;
    bool on = false;
};

// A raft being piloted (ADR-023), for the wind panel by the minimap. The
// directions are WORLD x and z (the minimap is north-up, east right, so a
// direction (x, z) is drawn at atan2(z, x) on screen). `point` is the point
// of sail ("running", "broad reach", "beam reach", "close-hauled", "in
// irons"), `relation` with / across / against the wind, `tack` "port" or
// "starboard" (the side the wind comes over), `turning` "going about" or
// "gybing" for a few seconds after the wind crosses the bow or the stern,
// else "". `drive` 0..1 is how
// well the sail takes the wind it has (best_share, whatever sail is set).
struct RaftView {
    bool aboard = false;
    float wind_x = 1.0f, wind_z = 0.0f, wind_speed = 0.0f;   // where the air goes, m/s
    float head_x = 0.0f, head_z = 1.0f, speed = 0.0f;        // the bow, and the way on her
    float off_wind_deg = 0.0f;   // from the bow to where the wind comes FROM, 0..180
    float drive = 0.0f, sail_share = 0.0f;
    float hull = 0.0f, hull_max = 0.0f;
    int ladder = 0;
    std::string sail, point, relation, tack, turning, beaufort;
    // THE GAUGE (boat-relative, bow up): where the wind comes FROM and where
    // north is, in degrees off the bow towards starboard (-180..180); the
    // dead zone's half width; and the POLAR -- the speed she would settle to
    // steering every 5 degrees off the wind's eye (polar[1] is dead into it;
    // the two sides are alike), at this wind and this sail, or at full sail
    // when it is stowed (polar_full). polar_best is its fastest, polar_worst
    // the slowest she still sails at. `best_share` 0..1 is what this heading
    // is worth of the fastest one.
    float from_deg = 0.0f, north_deg = 0.0f, dead_deg = 45.0f;
    std::vector<float> polar;
    float polar_best = 0.0f, polar_worst = 0.0f, best_share = 0.0f;
    bool polar_full = false;
    // The vessel herself: her name, her icon (map.json), her size, where her
    // mast stands (a share of the length, ahead of the middle) and how far
    // the yard is braced round (degrees, + the starboard end forward).
    std::string name, icon;
    float length = 0.0f, beam = 0.0f, mast = 0.0f, brace_deg = 0.0f;
};

struct DialogueView {
    bool open = false;
    std::string speaker, text;
    int line = 0, lines = 0;       // 1-based
};

struct CreatureView {
    uint32_t id = 0;
    std::string kind, name;
    int stars = 0;
    bool npc = false;        // a person (ADR-022): a name, no health bar
    float health = 0.0f, max_health = 1.0f, dist = 0.0f, hurt_s = -1.0f;
    bool bleeding = false, burning = false;
    float sx = 0.0f, sy = 0.0f;
};

// Somebody else playing, in clear view: their name, over their head.
struct PersonView {
    int id = 0;
    std::string name;
    float dist = 0.0f, sx = 0.0f, sy = 0.0f;
};

// ... and wherever they are, for the map; and a place one of them has pointed out.
struct FriendView { int id = 0; std::string name; float x = 0.0f, z = 0.0f, yaw = 0.0f; };
struct PingView { int player = 0; std::string name; float x = 0.0f, z = 0.0f; };

struct ProfileRow {
    std::string name;
    double ms = 0.0, max_ms = 0.0;
};
struct ProfileView {
    bool on = false, ready = false, vsync = false;
    double fps = 0.0, frame_ms = 0.0, frame_max_ms = 0.0, gpu_ms = 0.0, gpu_serial_ms = 0.0;
    int width = 0, height = 0;
    std::vector<ProfileRow> cpu, gpu;
};

struct MapInfo {
    bool ready = false;
    float extent = 0.0f, radius = 0.0f;
    int width = 0, height = 0;
    float x = 0.0f, z = 0.0f, fx = 0.0f, fz = -1.0f;
    float spawn_x = 0.0f, spawn_z = 0.0f;
    std::vector<float> spans;   // the minimap's zoom steps, metres across (map.json)
    int span = 0;               // the one it starts at
    float ping_s = 15.0f;       // a ping's time in the play view (map.json)
    std::string biome;          // the one the player stands in, as it is read; "" over deep water
};

// The main menu's view of build/saves/ and of this session.
struct WorldSaveView {
    std::string name, why, modified;   // why: when not playable
    unsigned long long seed = 0;
    int generator = 0, day = 1;
    float hour = 0.0f;
    bool playable = false;
};
struct CharacterSaveView { std::string name, modified; };
struct SavesView {
    std::vector<WorldSaveView> worlds;
    std::vector<CharacterSaveView> characters;
    std::string last_world, last_character;
    std::string world, character;      // the session's, when active
    std::string message;               // why the last request was refused
    unsigned long long backdrop_seed = 0;
    int generator = 0;
    bool front_end = false, active = false;
    bool friends = false;              // they may join whatever is played next
    std::string join_address, join_character, join_password;   // the last joined
};
// Who is in the world, and how a friend comes into it (docs/adr-036 phase 5).
struct CompanyView {
    struct One { std::string name; bool you = false, host = false; int ping_ms = -1; };   // -1: not known here
    std::vector<One> people;
    bool guest = false;                // it is somebody else's world:
    std::string host;                  // ... theirs
    bool wanted = false, open = false; // friends are to be let in, and can come
    std::string why;                   // ... or cannot, and why
    std::vector<std::string> addresses;   // what a friend types, the likeliest first
};
// What engine.play asks: a world and a character; `create` makes the world
// from `seed` ("" for a random one).
struct PlayRequest { std::string world, character, seed; bool create = false, friends = false; };

// An image the UI asks for by name ("icon:<id>"): RGBA8, premultiplied sRGB.
using ImageSource = std::function<bool(const std::string& name, std::vector<unsigned char>& rgba, int& w, int& h)>;

struct Host {
    std::vector<Tunable> tunables;
    std::function<void()> quit;
    std::function<void(bool)> set_paused;
    std::function<bool(const std::string&, const float*)> play_sound;   // pos nullptr: at the listener
    std::function<bool()> paused;
    std::function<void(bool)> capture_mouse;
    std::function<DisplayState()> display;
    std::function<std::vector<std::pair<int, int> >()> display_modes;
    std::function<void(const DisplayState&)> apply_display;
    // The player. Unset: the functions return nothing.
    std::function<PlayerView()> player;
    std::function<std::vector<SlotView>()> inventory;
    std::function<ItemView(const std::string&)> item;
    std::function<void(int)> take_off;                 // a part, 0-based
    std::function<void(int)> use_slot;                 // 0-based
    std::function<bool(int, const std::string&)> set_look;   // part (0-based), look
    std::function<bool(int, int)> move_slot;           // 0-based
    std::function<bool(int, int)> split_slot;
    std::function<std::string()> prompt;
    std::function<std::vector<std::string>()> messages;
    std::function<bool()> captured;
    // Crafting and the journal. `craft` returns a message: "" when it was
    // made, otherwise why it was not.
    std::function<std::vector<RecipeView>()> recipes;
    std::function<std::string(const std::string&)> craft;
    // Mending (docs/adr-034): whether the station in use mends anything at all,
    // what is worn that it does, and doing it ("" done, else why not).
    std::function<bool()> mends_here;
    std::function<std::vector<RepairView>()> repairs;
    std::function<std::string(int)> repair;
    // The station the player is using (E on it), as its piece's name
    // ("Workbench"), or "" for the hands; and leaving it (the inventory
    // closed, or opened with Tab).
    std::function<std::string()> station;
    std::function<std::string()> station_id;   // ... and what recipes call it ("workbench")
    std::function<void()> leave_station;       // and whatever chest is open
    // A chest: 0-based slots, of the bag and of it; `n` 0 the whole stack; `to` -1 anywhere.
    std::function<ChestView()> chest;
    std::function<bool(int from, int to, int n)> chest_put, chest_take, chest_move;
    std::function<bool(int slot, int n)> toss;         // onto the ground
    // The build menu: the piece recipes, and which one the hammer holds.
    std::function<std::vector<RecipeView>()> build_recipes;
    std::function<void(const std::string&)> build_select;
    std::function<std::vector<JournalView>(int)> journal;   // newest first; 0 = all
    std::function<std::vector<JournalView>()> toasts;       // drained
    std::function<std::vector<SkillView>()> skills;
    ImageSource image;
    // The map. Unset: map() says not ready and the rest do nothing.
    std::function<MapInfo()> map_info;
    std::function<void(const MapShow&)> map_show;
    std::function<void(const MapShow&)> map_mini;
    std::function<void(float, float, bool mini, float&, float&)> map_to_screen;
    std::function<std::vector<MapMarkView>()> map_marks;
    std::function<uint32_t(float x, float z)> map_pin;
    std::function<bool(uint32_t id)> map_unpin;
    std::function<bool(uint32_t id, const std::string& label, const std::string& kind)> map_edit;
    std::function<std::vector<MapPinKindView>()> map_pin_kinds;
    std::function<ViewPoint(float x, float z)> view_point;
    std::function<void(float, float, float&, float&)> map_to_world;
    // The nameplates (ADR-017). Unset: an empty list.
    std::function<std::vector<CreatureView>()> creatures;
    std::function<std::vector<PersonView>()> people;
    std::function<std::vector<FriendView>()> friends;
    std::function<void(float x, float z)> ping;         // point it out to them
    std::function<std::vector<PingView>()> pings;       // drained
    std::function<DialogueView()> dialogue;
    std::function<RaftView()> raft;     // unset or not aboard: engine.raft() is nil
    std::function<void()> dialogue_next;
    // The frame profile (F2). Unset: off, and nothing to show.
    std::function<void(bool)> set_profile;
    std::function<ProfileView()> profile;
    // The session and the main menu. play: "" entered, "relaunch" the engine
    // is starting again for it, else why not. delete_save moves a world or
    // a character to build/saves/trash. regenerate keeps an outdated world
    // under a versioned name and makes a fresh one from its seed.
    std::function<SavesView()> saves;
    std::function<std::string(const PlayRequest&)> play;
    std::function<std::string(const std::string& kind, const std::string& name)> delete_save;
    std::function<std::string(const std::string& world)> regenerate;
    std::function<std::string(bool to_menu)> save_and_quit;
    // Joining somebody's world, from the menu. join: "" they are being called, else why
    // not. joining: "" nobody is, "calling", "welcome", or why they were not let in,
    // said once. join_enter goes in, once welcome: the engine starts again for it.
    std::function<std::string(const std::string& address, const std::string& character, const std::string& password)> join;
    std::function<std::string()> joining;
    std::function<void()> join_stop, join_enter;
    std::function<CompanyView()> company;
    std::function<void(bool)> let_friends;

    const Tunable* find(const std::string& id) const {
        for (const Tunable& t : tunables)
            if (t.id == id) return &t;
        return nullptr;
    }
};

// Registers the `engine` table in L. The host must outlive the state.
void open_engine_module(lua_State* L, Host* host);

}  // namespace ui
}  // namespace engine

#endif

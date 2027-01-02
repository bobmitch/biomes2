// ---------------------------------------------------------------------------
// What the player can carry: the item table, and the player's tuning, read
// from game/data/items.json. Gameplay data, not world data: nothing here
// reaches the golden hash, and worldgen never reads it.
//
// An item is a resource, a food or a tool. A food gives health, stamina and
// health regeneration for a while (survival.h has the rules); a tool is
// equipped from the hotbar and changes what the hands do (the axe chops, the
// torch lights). An item's icon is a list of flat shapes in a unit square,
// painted at startup (icons.h) -- no image files.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_ITEMS_H
#define ENGINE_PLAYER_ITEMS_H

#include "engine/character/garment_shape.h"
#include "engine/conditions.h"
#include "engine/damage.h"
#include "engine/player/stealth.h"

#include <string>
#include <vector>

namespace jsonlite { struct Value; }

namespace engine {
namespace player {

enum class ItemKind { Resource, Food, Tool, Wear, Remedy };

// CLOTHING (items.json kind "wear"): worn on one part of the body, one
// garment a part. `armor` takes the edge off a physical blow (Survival::hit,
// Valheim's curve); `weight_kg`, summed over what is worn, picks the LOAD
// (PlayerTuning::Load): how fast they run, get their wind back and dodge.
enum WearSlot { kWearHead = 0, kWearChest = 1, kWearLegs = 2, kWearFeet = 3, kWearShield = 4, kWearSlots = 5 };   // a save's numbers: only ever added to
const int kWearCloth = kWearShield;    // the slots before it are clothes, a set of each cloth
// What a thing held up in the way does (docs/adr-037): the share of a blow's damage,
// poise and stamina that comes through to whoever holds it, and the poise a parry
// with it takes off the attacker.
struct GuardStats { float damage = 0.4f, poise = 0.6f, parry = 30.0f, stamina = 1.0f; };
// A SHIELD (a wear item's `shield`): how it guards, and the numbers its mesh is
// made from (held_item.cpp). On the left arm, beside whatever the right holds.
struct ShieldShape {
    bool has = false;
    GuardStats guard;
    float radius_m = 0.34f, thick_m = 0.016f;
    float wood[3] = {0.5f, 0.35f, 0.2f}, rim[3] = {0.3f, 0.18f, 0.1f}, boss[3] = {0.4f, 0.3f, 0.2f};   // sRGB
    std::string move = "shield_guard";   // moves.json: how it is held up
};
struct WearStats {
    int   slot = kWearChest;
    float armor = 0.0f;
    float poise = 0.0f;         // added to the body's own (docs/adr-033)
    float weight_kg = 0.0f;
    float noise_db = 0.0f;      // added to every gait on foot
    DamageTakes takes;          // what gets through it of each type, before armour (Survival::takes)
    GarmentShape look;          // `garment`: how it is drawn on the wearer; none, and it is not
    ShieldShape shield;
};
const char* wear_slot_name(int slot);   // "head", "chest", "legs", "feet", "shield"
// What a tool does in the hands. Digging is one of these rather than a
// mouse button (ADR-009 decision 13): what the hands do is the equipped
// tool's business, and digging was the one verb bolted to the mouse.
// Hammer places and removes construction pieces (ADR-009 phase 2) and does
// nothing yet; Weapon swings at creatures but fells no trees.
// Pick breaks ore out of a node (archetypes.json's `harvest` blocks, ADR-015
// decision 5) and fights; it fells no tree.
// Bow draws and looses (docs/adr-037): it is never swung.
enum class ToolUse { None, Axe, Torch, Dig, Hammer, Weapon, Pick, Bow };

// Can this tool be swung at a creature? The axe, a pick, a weapon and a torch
// can; a jackhammer and a hammer cannot.
inline bool swings(ToolUse u) { return u == ToolUse::Axe || u == ToolUse::Weapon || u == ToolUse::Pick || u == ToolUse::Torch; }

// WEAR (docs/adr-034). What a swing met, as far as the tool is concerned: the
// names items.json's `wear.contacts` uses. `_hard` is what it could not bite.
enum Contact { kTouchWood, kTouchWoodHard, kTouchPlant, kTouchFlesh, kTouchOre, kTouchOreHard, kTouchPiece, kTouchGround, kContacts };
constexpr int kToolUses = 7;   // ToolUse's
struct WearTuning {
    // Points of durability a swing costs, by the tool's use and what it met.
    // The dearest thing one swing met, not the sum: a sweep is one blow.
    float contact[kToolUses][kContacts] = {};
    // A worn tool hits softer: all of its damage down to dull_from of its
    // condition, falling from there to dull_damage of it as it breaks.
    float dull_from = 0.5f, dull_damage = 0.6f;
    float warn_at = 0.2f;          // the condition at which the player is told
    // Which part of the body a blow lands on, by WearSlot; the garment there
    // loses the blow's damage in points.
    float body[kWearSlots] = {0.2f, 0.4f, 0.25f, 0.15f, 0.0f};   // never a shield: it is what the guard is for
    // Repair from broken takes this many of the main material (never more than
    // the thing took to make), at `station` for what is made by hand.
    int   repair_units = 2;
    std::string station = "workbench";
    float strength(float condition) const {
        return condition >= dull_from ? 1.0f : dull_damage + (1.0f - dull_damage) * condition / dull_from;
    }
};

// A thing out of the bag: in a grave. `wear` is Slot's.
struct Carried {
    std::string item;
    int count = 0;
    float wear = 0.0f;
};

struct FoodStats {
    float health = 0.0f;       // added to max health while it lasts (at full value)
    float stamina = 0.0f;      // added to max stamina
    float regen = 0.0f;        // health a regeneration tick
    float duration_s = 600.0f; // seconds of play it lasts
};

// A REMEDY (items.json kind "remedy"): used up, it gives back heal_s of health a
// second for duration_s, until a blow lands (Survival::struck).
struct RemedyStats { float heal_s = 1.0f, duration_s = 30.0f; };

// One shape of an icon, in a unit square with y DOWN. Ellipse: centre and
// radii; rect: corners, turned by rot degrees about its middle; poly: points.
struct IconShape {
    enum Type { Ellipse, Rect, Poly } type = Ellipse;
    float a[4] = {0, 0, 0, 0};
    float rot = 0.0f;
    std::vector<float> pts;    // x, y pairs
    float col[4] = {1, 1, 1, 1};   // sRGB, alpha
};

// What a tool does to a creature (engine/mobs/combat.h) and how its swing
// is timed (engine/player/swing.h). damage 0: it hurts nothing, whatever it
// is for. A weapon's blow lands impact_s after the press -- where the head
// meets the wood in its clip -- and nothing else may be swung until
// recover_s after that.
// The deepest a tool's `dig.depth_m` may reach (the loader refuses more):
// the renderer's depth search is a table of lattice offsets out to it.
constexpr float kDigDepthMax = 16.0f;

struct ToolStats {
    float damage = 0.0f;
    float reach_m = 2.6f;      // from the eye along the swing
    // THE SWING'S WEDGE (engine/player/swing_volume.h): degrees of heading
    // across, centred on the view, and of pitch, two thirds of it below the
    // view line. Everything in it is struck once, a wall still shielding
    // what is behind it. 0 and 0 is the old single ray.
    float arc_deg = 90.0f;
    float arc_v_deg = 50.0f;
    float impact_s = 0.28f;    // press -> the blow lands, the clip's impact
    float recover_s = 0.32f;   // ... and after that, before the next swing
    std::string anim = "Sword_Attack";   // the clip the upper body plays
    float anim_s = 0.0f;       // how much of that clip to play, 0 for all
    // A MOVE instead of a clip (game/data/moves.json, docs/adr-030), fitted to
    // impact_s and recover_s; it may carry the body forward (its `travel`).
    std::string move;
    // The material tier: an AXE bites into wood whose species `hardness`
    // (archetypes.json) is at most this -- 1 wood, 2 stone, 3 copper; a PICK
    // breaks an ore node whose harvest `tool_tier` is at most this. 0 is no
    // gate, which only a test or an item table with no axes ever uses.
    int   tier = 0;
    // THE SKILLS A HIT TRAINS (docs/adr-019-skills.md): its TYPE (axes,
    // clubs, spears, unarmed -- damage and crits) and its USE (one_handed,
    // two_handed -- the swing's stamina). Ids in game/data/skills.json;
    // empty trains nothing. The engine never names one.
    std::string skill, use_skill;
    // A SNEAK ATTACK: a blow on a creature that has not noticed the player
    // -- not seen, heard or been struck by them for the last few seconds
    // (Minds::unaware_s) -- is multiplied by this. 1 for an ordinary
    // weapon; the hunting knife is what it is for.
    float sneak_mult = 1.0f;
    // THE GROUND (a pick's `dig` block): a swing that strikes nothing else
    // and lands on terrain under the crosshair takes a sphere of
    // `dig_radius_m` out of it (0.5, one edit voxel), if the hole's FLOOR
    // stays within `dig_depth_m` of the ORIGINAL (generated) air in any
    // direction (the point's own depth plus the radius) -- the player's own
    // digging never extends it, which is what makes depth the gate a better
    // pick raises. 0 depth: it does not dig.
    // Past `dig_below_m` of that depth a dig may throw a `dig_item` (the
    // chance from a hash of the lattice point, so a spot always gives the
    // same). `dig_xp` is the share of a mining strike's experience a dig
    // trains.
    float dig_depth_m = 0.0f;
    float dig_radius_m = 0.5f;
    std::string dig_item;
    float dig_chance = 0.0f;
    float dig_below_m = 1.0f;
    float dig_xp = 0.25f;
    // COMMITTED (docs/adr-031): from the press until this long after the blow
    // lands, the swing goes where it was aimed and the body is the swing's --
    // no walking, turning, jumping or changing hands. Never past recover_s.
    float free_s = 0.08f;
    // What a blow does to a CREATURE, when it is not `damage` (docs/adr-033 decision 7):
    // an axe's `damage` is what felling an oak in four swings takes, which on a
    // satyr was one blow. Under 0: `damage`. Wood, ore and pieces take `damage`.
    float creature_damage = -1.0f;
    float flesh() const { return creature_damage >= 0.0f ? creature_damage : damage; }
    float poise = 0.0f;        // what a blow wears off a creature's poise (engine/poise.h)
    DamageMix types;           // `types`: how a blow hurts, swung or thrown (engine/damage.h)
    float builds[kConditions] = {0, 0};   // what a blow builds of each condition (engine/conditions.h)
    GuardStats guard;          // `guard`: held up in the way itself (docs/adr-037)
};

// HOW AN ITEM IS DRAWN IN THE HAND (items.json `held`, docs/adr-025): the
// numbers engine/character/held_item.cpp builds its mesh from, in the grip
// socket's frame -- metres, +Y up the handle from the middle of the fist, +Z
// the way an edge faces. A material is one of a closed list (kHeldMaterials)
// and picks a shading class; a colour is sRGB as typed. Not loaded: nothing
// is drawn in the hand.
enum HeldHead { kHeadNone, kHeadAxe, kHeadPick, kHeadKnob, kHeadPoint, kHeadBlade, kHeadHammer, kHeadTorch };
const char* held_head_name(int head);
enum HeldMaterial { kMatWood, kMatStone, kMatCopper, kMatHorn, kMatLeather, kMatEmbers, kMatMetal, kHeldMaterials };
const char* held_material_name(int m);
struct HeldPart {
    int   material = kMatWood;
    float colour[3] = {0.54f, 0.36f, 0.19f};
};
struct HeldShape {
    bool  has = false;
    // The handle: butt_m below the fist to length_m above it, radius_m at the
    // fist, `taper` of that at the top.
    float length_m = 0.55f, butt_m = 0.12f, radius_m = 0.016f, taper = 0.85f;
    HeldPart haft;
    // The head: a kind, where its middle sits up the handle (at_m), and its
    // size -- length_m how far it reaches (out from the handle, or on up
    // past its top for a point, blade, knob or torch), width_m across that,
    // thick_m through it. curve_m bends a pick's point down at its tip;
    // back_m is a pick's second point, or an axe's poll, on the -Z side.
    int   head = kHeadNone;
    float at_m = 0.5f, head_length_m = 0.12f, width_m = 0.1f, thick_m = 0.03f, curve_m = 0.0f, back_m = 0.0f;
    HeldPart head_part;
    // Bindings round the handle: a lashing at the head, a grip.
    struct Wrap { float at_m = 0.0f, length_m = 0.06f; HeldPart part; };
    std::vector<Wrap> wraps;
    // How the right ARM carries it at rest: a clip of the animation library
    // blended over the right arm by `hold_weight` while it is in hand -- the
    // torch is held up before the body on Pistol_Idle_Loop's arm, whose fist
    // is thumb-up so the handle stands upright. Empty: the arm as the clips
    // have it.
    std::string hold_anim;
    float hold_weight = 1.0f;
};

// THROWN (items.json `throw`, docs/adr-027): what an item does when it is
// thrown from the hand rather than used. Any item in the hand may have one.
// The numbers are the physics world's: its gravity is 22 m/s^2, so a speed
// carries less than half as far here as it would on Earth.
struct ThrowStats {
    bool  has = false;
    float speed_min = 7.0f, speed_max = 22.0f;   // m/s, by the charge
    float charge_s = 0.9f;       // from the weakest throw to the hardest
    float loft_deg = 12.0f;      // raised above the view line, so a level look still carries
    float spin = 9.0f;           // end over end, rad/s
    float damage = 1.0f;         // to the first creature it meets in the air
    float poise = 0.0f;          // worn off a creature it hits; goes by speed when the damage does
    float stamina = 5.0f;
    float mass_kg = 0.7f;
    float float_kg_m3 = 600.0f;  // under 1000 it floats
    float friction = 0.65f;      // on the ground: wood on turf (1 stops dead, 0.2 is ice)
    float bounce = 0.12f;        // 0 none, 1 all of it
    // Whether the arc is drawn while aiming. Off for a weapon whose drop is
    // the skill of it (a bow).
    bool  arc = true;
    // POINT first along its path, sticking in what it meets, instead of
    // tumbling end over end (a spear; `flight`: "point").
    bool  point = false;
    // LEFT CLICK, without aiming, throws at this share of speed_max; 0: a click
    // without aiming does whatever the tool does.
    float quick = 0.0f;
    float recover_s = 0.4f;      // before the next throw
    bool  auto_pickup = false;   // taken back by coming near it, not only with E
    bool  damage_by_speed = false;   // `damage` is at speed_max, in proportion to the speed it HITS at
    std::string use_skill;       // trained by a hit, and its stamina (skills.json)
    std::string anim = "Punch_Cross";
    float anim_s = 0.0f;
    // THE ARM (docs/adr-030): with a `move` the thing leaves the hand when the
    // arm has come through. A quick throw pulls back over draw_s and lets go
    // release_s after; aimed, the arm draws with the strength and a click lets
    // go in release_s. No move: it goes on the click, and `anim` plays.
    std::string move;
    float draw_s = 0.2f, release_s = 0.08f;
    // An ARROW'S: once it has hit, it stays there this long and fades, and is never
    // taken back (docs/adr-037). 0: it lies there till somebody comes for it.
    float stays_s = 0.0f;
    // The STREAK behind it in the air (engine/render/trails.h): how long it lasts, and
    // how wide it is where it is new. 0 s: none.
    float trail_s = 0.0f, trail_m = 0.04f;
};

// A BOW (items.json `bow`, docs/adr-037 part 3): what it looses, and how. The
// arrow's own `throw` row says how fast it goes by the draw, and what it does.
struct BowStats {
    bool  has = false;
    std::string ammo;            // an item with a point-first `throw`
    float draw_s = 0.8f;         // to fully back
    float least = 0.25f;         // of a draw; under it, it is let down
    float stamina = 6.0f;        // to begin
    float hold_stamina = 4.0f;   // a second, held fully back
    float recover_s = 0.35f;
    float wear = 1.0f;           // points an arrow
    std::string move = "bow_draw";
    // Its mesh (held_item.cpp build_bow): half its height, and grip to string.
    float half_m = 0.6f, brace_m = 0.16f;
    float wood[3] = {0.45f, 0.3f, 0.17f}, cord[3] = {0.75f, 0.68f, 0.52f};   // sRGB
};

// WHAT HOLDING A TOOL COSTS A RUN (items.json `hands`; player.hands_speed):
// nothing for the few that are `light`, more with one hand taken, most with two.
enum Hands { kHandsLight = 0, kHandsOne = 1, kHandsTwo = 2 };

struct ItemDef {
    std::string id;            // stable: saves and the forage table name items by it
    std::string name;
    std::string description;
    // THE WORLD PROVIDES THIS ONE: chopped, picked, mined or killed for.
    // Nothing in the engine acts on it -- the forage table, the log block
    // and the mushrooms each name their own item already. It is there for
    // RecipeTable::reachable, which otherwise has to GUESS which items a
    // player can get without making them, and guesses "anything no recipe
    // outputs". That guess is right until an item is both gathered and
    // crafted (charcoal from a kiln as well as from a seam), and then the
    // whole table reads as a cycle. Saying so is one key.
    bool world = false;
    int stack = 1;
    ItemKind kind = ItemKind::Resource;
    ToolUse use = ToolUse::None;
    int hands = kHandsOne;     // a tool's; one unless its row says otherwise
    FoodStats food;
    RemedyStats remedy;
    ToolStats tool;
    WearStats wear;
    HeldShape held;
    ThrowStats thrown;
    BowStats bow;
    std::vector<IconShape> icon;
    // A CLUE (ADR-016 decision 3): holding it reveals a site of `clue_kind`
    // on the map, picked by `clue_pick` -- "seeded" (by the world and this
    // item's id, so one clue means one site for everyone) or "nearest". The
    // engine raises on_item_received when it enters a bag; what it then
    // reveals is progression.lua's. Empty: not a clue.
    std::string clue_kind, clue_pick;
    // The colour its bundle is drawn on the ground (items.json `drop_colour`,
    // sRGB as typed). The drop layer has one mesh, so this is how a pile of
    // wool reads as wool and not as wood (ADR-017 decision 2).
    bool has_drop_colour = false;
    float drop_colour[3] = {0.5f, 0.5f, 0.5f};
    // ... and its SHAPE there (items.json `drop_shape`, ADR-018 decision
    // 2): 0 bundle (three logs, the default), 1 branch, 2 haunch (a joint
    // of meat on a bone), 3 fleece, 8 lump, 11 pouch. Drops::Shape's values.
    // Not said, anything but the logs' own wood is a pouch.
    int drop_shape = 11;
    // Never despawns where it lies (Drops::lasts): a tool, a garment, and what there is
    // one of -- a key, a trophy, a Gift.
    bool lasts() const { return kind == ItemKind::Tool || kind == ItemKind::Wear || stack == 1 || !grants.empty(); }
    // CAPABILITIES (ADR-015 decision 0): what HOLDING this item lets its
    // holder do -- `"grants": ["dive"]`. A Gift is a capability, never an
    // item id: a harvest block asks for `"needs": "dive"`, and moving the
    // capability to another boss or a potion is a data edit. Names come
    // from the table's closed `capabilities` list.
    std::vector<std::string> grants;
    // How much it takes before it breaks (WearTuning's points); 0: it never
    // wears. Tools and garments only.
    float durability = 0.0f;
    // What a contact costs THIS one, over its use's row (`contacts`, points);
    // under 0, the row's. A spear's point on a trunk or a rock.
    float contact[kContacts] = {-1, -1, -1, -1, -1, -1, -1, -1};
    float contact_cost(const WearTuning& w, int c) const { return contact[c] >= 0.0f ? contact[c] : w.contact[int(use)][c]; }
    // What mends it, when that is not worked out from its recipe
    // (Survival::repair_rule): `repair` {item, units, station}, each optional.
    std::string repair_item, repair_station;
    int repair_units = 0;
};
// How whole one worn so far is (Slot::wear): 1 as made, 0 broken. 1 always for what does not wear.
inline float condition_of(const ItemDef& d, float wear) {
    if (d.durability <= 0.0f) return 1.0f;
    return wear >= 0.9999f ? 0.0f : 1.0f - (wear > 0.0f ? wear : 0.0f);
}

// One icon shape from its JSON ({"c": "#rrggbb", "e"|"r"|"p": [...]}), for
// anything else painted the items' way -- the map's icons (ADR-016).
IconShape parse_icon_shape(const jsonlite::Value& v);

// The player's numbers (items.json "player"). Valheim's where it has one.
struct PlayerTuning {
    float base_health = 25.0f;
    float base_stamina = 50.0f;
    float regen_interval_s = 10.0f;     // health regenerates in ticks this far apart
    float regen_base = 0.0f;            // health a tick with no food
    float stamina_regen = 6.0f;         // a second, once the delay has passed
    float stamina_regen_delay_s = 1.0f; // after any use
    float sprint_drain = 10.0f;         // a second, moving at a sprint on land
    float swim_drain = 6.0f;            // a second, swimming under way
    float jump_cost = 10.0f;
    float axe_cost = 8.0f;              // a swing, hit or miss
    float punch_cost = 4.0f;            // a punch, hit or miss
    // EMPTY HANDS SWING TOO: a punch, with the stats a tool's `tool` block
    // has (items.json player.fist). It hits a creature and a sapling; it
    // fells no tree and breaks nothing anyone built.
    ToolStats fist = {6.0f, 1.9f, 60.0f, 45.0f, 0.22f, 0.30f, "Punch_Jab", 0.0f};
    float swing_buffer_s = 0.3f;        // a click this near the end of a swing is kept for the next
    float dig_cost = 5.0f;              // a dig
    // THE DODGE (docs/adr-032): crouch pressed at a jog or a sprint. It covers
    // `jog_m` (or `sprint_m`) in `time_s`, no creature's blow lands between
    // safe_s[0] and safe_s[1] of it, and the next may start again_s after.
    struct Dodge {
        float jog_m = 3.8f, sprint_m = 4.8f, time_s = 0.65f;
        float safe_s[2] = {0.05f, 0.38f};
        float stamina = 12.0f, again_s = 0.12f;
        std::string clip = "Roll";
        float clip_s[2] = {0.0f, 1.1f};   // the part of it that is played
    } dodge;
    // THE LOADS (docs/adr-033 decision 3), lightest first: the weight WORN, never
    // what is in the bag or the hand, is in the first whose to_kg it is not over.
    // `speed` is a share of the jog and the sprint, `regen` of the stamina that
    // comes back; `dodge` is the block above with what the row changes. The last
    // has no limit, and there is always one.
    struct Load {
        std::string name;
        float to_kg = 1e9f, speed = 1.0f, regen = 1.0f;
        Dodge dodge;
    };
    std::vector<Load> loads = std::vector<Load>(1);
    const Load& load_for(float kg) const;
    // A jog's and a sprint's share with a tool in the hand, by Hands. Apart from
    // the load on purpose: a hotbar key never changes the dodge.
    float hands_speed[3] = {1.0f, 0.9f, 0.8f};
    // POISE (docs/adr-033): the body's own (what is worn adds to it), whole again
    // back_s after the last blow. Broken, a stagger of stagger_s: a step of step_m
    // away from the blow, a dodge allowed in its last dodge_cut_s, and no other
    // for immune_s after. `moves` (moves.json) is how it looks, on every
    // two-legged body: struck from ahead, from behind.
    struct PoiseTuning {
        float base = 10.0f, back_s = 5.0f, stagger_s = 0.5f, immune_s = 1.0f, dodge_cut_s = 0.2f, step_m = 0.5f;
        std::string moves[2] = {"stagger", "stagger_fore"};
    } poise;
    // THE GUARD (docs/adr-037): it covers arc_deg ahead; raised no more than
    // parry_s before the blow it is a parry, not again until again_s after it was
    // last down. Up, `poise` is added to the body's own; a blow met costs `stamina`
    // a point of its damage and `wear` points of the weapon. `move`: moves.json.
    struct GuardTuning {
        float arc_deg = 120.0f, parry_s = 0.2f, again_s = 0.4f, poise = 15.0f, stamina = 0.8f, wear = 2.0f;
        std::string move = "guard";
    } guard;
    // Shoving a felled log out of the way. Walking into one pushes with
    // push_newtons, a nudge; keep at it and it builds to heave_newtons over
    // heave_ramp_s -- setting your shoulder to it -- which costs heave_cost
    // stamina a second, by the weight being strained against. Jolt's own
    // default is 100 N, which will not move anything made of wood.
    float push_newtons = 400.0f;
    float heave_newtons = 1300.0f;
    float heave_ramp_s = 0.9f;
    float heave_cost = 7.0f;
    // ... and what walking INTO one hands over: the share of the
    // character's own momentum. 1, all of it, which is also what a
    // controller that stops dead actually loses. A real body is not a
    // billiard ball -- the legs buckle, the feet slip, the chest gives,
    // none of it modelled -- so 0.6 was tried as the honest discount and
    // is why it is a knob; it made WALKING into a log worth a centimetre a
    // knock, which is the one thing this was built for.
    float bump_transfer = 1.0f;
    float drown_damage = 5.0f;          // a second, swimming with no stamina left -- or out of breath
    // BREATH (ADR-015 decision 0's `dive`): seconds the head may be under
    // water before it starts to drown, and what the `dive` capability makes
    // of it. Refilled breath_refill times as fast as it is spent.
    float breath_s = 20.0f;
    float dive_breath_s = 60.0f;
    float breath_refill = 6.0f;
    float fall_safe_m = 4.0f;           // a fall up to this does nothing ...
    float fall_lethal_m = 20.0f;        // ... rising linearly to fall_max_damage here
    float fall_max_damage = 100.0f;
    int   food_slots = 3;
    float food_decay_power = 0.3f;      // a food's value is (time left / duration)^power
    float food_refresh_at = 0.5f;       // the same food can be eaten again below this share of its time
};

// What a felled tree leaves and what it takes to break up (items.json
// "logs", engine/trees/felling.h). Gameplay, never world data.
struct LogTuning {
    float wood_density = 650.0f;     // kg/m^3, for a falling trunk's momentum
    float chop_damage = 15.0f;       // health one swing of the reference axe takes
    float health_per_m3 = 70.0f;     // a trunk piece's health, by its own volume
    float min_health = 30.0f;
    float split_at = 0.5f;           // where a whole log breaks, along its length
    int   billets = 2;               // rounds of firewood a broken half leaves
    std::string wood_item = "wood";
    float wood_per_m3 = 9.0f;        // ... and what one is worth, by its volume
    float billet_max_m = 1.2f;       // a round is no longer than this
    // The canopy comes off at the first thing the crown touches -- a tree
    // lands on its branches and they break -- and shed_after_s only catches
    // one that touched nothing and is still leaning somewhere.
    float shed_after_s = 8.0f;
    // ... and how much of a standing tree's mass is in that canopy. The
    // branches, twigs and leaves above the bole are mostly air: a tenth is
    // generous. Modelled as solid trunk the whole way up they weighed as
    // much as the bole, which put the centre of mass at half the height
    // instead of a third -- a slow topple, and far too much spin to shed
    // once it was down.
    float crown_mass_share = 0.1f;
    // How a tree goes over. It pivots on its stump (a hinge) until it has
    // tipped hinge_release_deg, then slips off and falls free; the spin is
    // only the nudge that breaks an upright tree's equilibrium, since a
    // pendulum balanced on its end never falls on its own.
    float topple_spin_rad_s = 0.05f;   // a tree the player cut, on its hinge
    float knock_spin_rad_s = 0.35f;    // ... and one shoved over by another, free
    float hinge_release_deg = 45.0f;
    float debris_toss = 0.6f;        // ... with this share of the speed it had there
    float impact_per_chop = 8000.0f; // joules of impact worth one chop of damage
    float impact_min_speed = 2.5f;   // slower than this and nothing is hurt
    // A tree that has tipped less than this is LEANING, not falling, and
    // anything it touches it was already touching: crowns interlock in a
    // wood, and a trunk whose top is six metres of branches is pressed
    // against its neighbours long before anyone cuts it. Without the gate
    // a faller spent its one blow per neighbour at 2-4 m/s in the first
    // quarter-second, and dropped its crown there too.
    float impact_lean_deg = 15.0f;
    float impact_keep = 0.6f;        // the speed a faller keeps after felling another
    int   debris_pieces = 3;         // clumps the crown comes off as
    float debris_rest_s = 2.5f;      // ... how long they lie there once settled ...
    float debris_fade_s = 2.5f;      // ... and how long they take to go
};

// An item lying on the ground (items.json `drops`, engine/props/drops.h).
// What a billeted log leaves and, later, what a destroyed building piece
// refunds -- one bundle, drawn the same whatever made it.
struct DropTuning {
    float merge_m = 1.4f;        // a new bundle this near one of the same item joins it
    float despawn_days = 3.0f;   // game days before it goes, against the clock
    float size = 0.42f;          // the bundle, metres across
    float fade_s = 1.0f;         // ... and how long it takes to go
    // THROWN loot (ADR-018 decision 1): what a kill pops out of the body.
    float pop_up_ms = 3.6f;      // upward, m/s
    float pop_out_ms = 2.2f;     // outward, m/s, each its own bearing
    float pop_spin = 7.0f;       // tumble, rad/s
    int   max_thrown = 8;        // separate objects a kill throws at most
    float settle_speed = 0.15f;  // a flying drop slower than this ...
    float settle_s = 0.4f;       // ... for this long has come to rest
    float air_max_s = 8.0f;      // ... and none flies longer
    float catch_grace_s = 0.2f;  // touch catch ignores a drop this young
    // THE PULL: a drop picked up flies to the player and is theirs when it
    // gets there. Its flight lasts pull_s + pull_s_per_m a metre, at most
    // pull_max_s, rises pull_lift_m on the way and ends at pull_shrink of its size.
    float pull_s = 0.2f, pull_s_per_m = 0.06f, pull_max_s = 0.6f;
    float pull_lift_m = 0.25f;
    float pull_shrink = 0.4f;
    // What each drop SHAPE is made of, for the sea (ADR-026 phase 0): kg/m^3
    // over its drawn hull, by Drops::Shape's index (bundle, branch, haunch,
    // fleece, gib_meat, gib_bone, gib_fleece, grave, lump, gib_pebble). A
    // drop's mass is nominal, so its density cannot come from its body.
    // Under the water's 1000 it floats, over it sinks.
    // (10 is a held thing's, which has its own: ThrowStats.)
    static const int kFloats = 12;
    float float_kg_m3[kFloats] = {600.0f, 550.0f, 1060.0f, 250.0f, 1060.0f, 1900.0f, 250.0f, 2600.0f, 2600.0f, 2600.0f, 600.0f, 500.0f};
    // What lies within build range of one of these stations never despawns
    // (items.json `drops.keep_by`); empty: everything does.
    std::string keep_by = "workbench";
};

// What floats (items.json `buoyancy`, ADR-026 phase 0): the sea every
// dynamic body is buoyed in (PhysicsWorld::Buoyancy). Felled wood floats by
// its own 650 kg/m^3 (physics_world.cpp's kWood); drops by `drops.float_kg_m3`.
struct BuoyancyTuning {
    float water_kg_m3 = 1000.0f;
    float linear_drag = 0.5f;
    float angular_drag = 0.05f;
    float carcass_kg_m3 = 980.0f;   // a dead creature's ragdoll: floats low
};

struct StartItem {
    std::string id;
    int count = 1;
    int slot = -1;     // -1: wherever it lands
};

class ItemTable {
public:
    bool load(const char* path, std::string& error);
    int find(const std::string& id) const;   // -1 if none
    const ItemDef& operator[](int i) const { return items_[size_t(i)]; }
    int size() const { return int(items_.size()); }
    bool valid(int i) const { return i >= 0 && i < size(); }

    PlayerTuning tuning;
    StealthTuning stealth;          // the `stealth` block: the player as heard and seen
    LogTuning logs;                 // the `logs` block: felled trees, and the wood in them
    DropTuning drops;               // the `drops` block: items lying on the ground
    ConditionTuning conditions;     // the `conditions` block: bleeding and burning, everybody's
    WearTuning wear;                // the `wear` block: what wears a thing out, and mending it
    BuoyancyTuning buoyancy;        // the `buoyancy` block: what floats
    float day_length_s = 1800.0f;   // real seconds of play for 24 game hours
    // The hour a FRESH game starts at, and deliberately not --time's default
    // of 14, which every headless mode takes and which every measured view,
    // still and A/B baseline in CLAUDE.md was taken at. 4.5 is 47 real
    // seconds before sunrise (05:08) at a 30-minute day: one game hour is
    // 75 real seconds, so a start hour is a short wait, not a long one.
    float start_hour = 14.0f;
    // SLEEP (the `clock` block's `sleep_wake_hour`, `sleep_latest_hour`): a
    // claimed bed may be slept in from sundown until `sleep_latest_hour`
    // (no naps -- only a night's sleep), and the sleeper wakes at
    // `sleep_wake_hour` with their health full.
    float sleep_wake_hour = 6.0f;
    float sleep_latest_hour = 3.0f;
    std::vector<StartItem> start;
    // The closed list of capabilities (items.json `capabilities`): an item's
    // `grants` and an ore's `needs` must name one. id -> what it means.
    std::vector<std::pair<std::string, std::string> > capabilities;
    bool is_capability(const std::string& c) const {
        for (const auto& kv : capabilities) if (kv.first == c) return true;
        return false;
    }

private:
    std::vector<ItemDef> items_;
};

}  // namespace player
}  // namespace engine

#endif

// ---------------------------------------------------------------------------
// The player's survival state: health, stamina, what has been eaten, the
// inventory, what is in hand and the game's clock. The rules are Valheim's:
//
// - Health and stamina have a small base (25 and 50). Food raises the MAXIMUM
//   of each for as long as it lasts; up to three foods at once, each a
//   different one. A food's value is (time left / duration)^0.3 of its full
//   amount: near full for most of its time, then falling away at the end.
// - The same food cannot be eaten again until it is below half its time; then
//   eating it refreshes it. With every slot full, a new food replaces one
//   that is below half; otherwise "too full".
// - Health regenerates in ticks (every 10 s) by the foods' regen. Stamina
//   regenerates continuously, after a short delay since it was last used, and
//   not while swimming.
// - Sprinting and swimming drain stamina; a jump, a swing of the axe and a
//   dig cost it. With none left: no sprint, no jump, no swing; swimming with
//   none left drowns (health lost a second).
// - A fall further than 4 m hurts, rising to 100 at 20 m; into water it does
//   not. At zero health the player dies: the window loop respawns them at the
//   spawn with their foods gone (the inventory is kept, for now).
//
// No GPU, no window, no physics: the window loop passes in what the body did
// (Motion), and asks before it spends anything. So a headless test drives it
// directly (--survival-test).
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_SURVIVAL_H
#define ENGINE_PLAYER_SURVIVAL_H

#include "engine/player/inventory.h"
#include "engine/player/items.h"
#include "engine/player/journal.h"
#include "engine/player/recipes.h"
#include "engine/player/skills.h"
#include "engine/progress/world_clock.h"
#include "engine/progress/world_state.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace engine {
namespace player {

struct ActiveFood {
    int item = -1;
    float time_left = 0.0f;   // seconds of play
};

// What is healing them (items.json `remedy`), one at a time. item -1: nothing.
struct ActiveRemedy {
    int item = -1;
    float time_left = 0.0f;
};

// What the body did this frame.
struct Motion {
    bool  body = false;        // a character exists (walking, not flying)
    bool  moving = false;      // asked to move
    bool  sprinting = false;   // asked to sprint, and allowed to
    bool  swimming = false;
    bool  in_water = false;    // wading or swimming
    bool  grounded = false;
    float feet_y = 0.0f;
    // For the skills (ADR-019): moving crouched trains sneaking, and twice
    // as fast with a creature within the table's sneak_near_m.
    bool  crouching = false;
    bool  creature_near = false;
    // The HEAD is under water: breath runs down, and out of it they drown.
    bool  head_under = false;
};

enum class EatResult { Eaten, Refreshed, Replaced, SameFood, TooFull, NotFood };

// Why a craft did not happen. Ok is the only one that spends anything.
// AtStation: the station is in reach, but the thing is MADE AT it -- E on the
// station opens its crafting -- and the player is not using it.
// (NothingToMend is a repair's.)
enum class CraftResult { Ok, NoRecipe, Unknown, NoStation, AtStation, LowStation, Missing, NoRoom, NeedsBuilding, Dead, NothingToMend };

class Survival {
public:
    void init(const ItemTable* table);
    // The world's clock, which dates the journal's entries. Read, never moved: it
    // is not a character's (progress/world_clock.h). None: everything at 0.
    void set_clock(const progress::WorldClock* c) { clock_ = c; }
    // A new PERSON and nothing else: base stats, the start inventory, an
    // empty journal and no records. The world's clock stands: a new character
    // walking into an existing world takes its hour (ADR-015 decision 10).
    void new_character();
    // Everything carried, for a grave: every stack in the bag (equipped
    // included, as Valheim takes it) and everything worn, as (item id, count),
    // all of it left empty with nothing in hand.
    std::vector<Carried> strip_inventory();

    // A frame of play: `dt` seconds (0 while paused). The foods,
    // regeneration, the drains, drowning and falls.
    void update(float dt, const Motion& m);

    // Stamina for an action: spends it and says true, or spends nothing.
    bool spend(float cost);
    // Stamina taken by something that does not ask (a blow): what is there,
    // down to zero.
    void drain(float cost);
    bool can_sprint() const { return stamina_ > 0.0f; }

    // Eats one of `item` (does not touch the inventory).
    EatResult eat(int item);
    // A REMEDY running: one at a time, a second refused while it is, as one is by
    // somebody unhurt. Its time runs on at full health.
    const ActiveRemedy& remedy() const { return remedy_; }
    float remedy_share() const;        // 0..1 of its time left
    // SOMETHING HIT THEM -- a creature, guarded or not, a falling tree, the ground
    // after a fall -- and that ends it. Bleeding, burning and drowning are no blow,
    // nor is one parried or dodged. hit() says so itself; what calls damage() for
    // a blow must.
    void struck();
    // What 1-8, or a right click in the inventory, does with a slot: eats a
    // food or uses a remedy (taking one) or equips / unequips a tool. A message, or "".
    std::string use_slot(int slot);
    // Inventory moves that keep the equipped slot with its item.
    bool move_slot(int from, int to);
    bool split_slot(int from, int to);
    // Into the inventory: what did not fit. This is the ONE place a player
    // comes to have held a thing, so it is where discovery happens
    // (ADR-009 decision 3) -- anything that hands the player an item must
    // come through here, or its recipes are never learned.
    // `again`: out of a chest, or off the ground where somebody laid it, so to one who has
    // had its like it is no find (a clue would reveal another place each time).
    int give(int item, int count, float wear = 0.0f, bool again = false);
    // ... and into that slot, which is empty, all of it. False, and nothing given, if not.
    bool give_at(int slot, int item, int count, float wear);
    // OUT of a slot, `n` of it (0 all): for a chest or the ground. What was in the hand
    // is not any more.
    bool take_out(int slot, int n, int& item, int& count, float& wear);

    // --- Crafting (ADR-009 decisions 1-3) -------------------------------
    // The recipe table; null means no crafting at all (headless modes that
    // do not load one). Safe to call again: the known set is recomputed.
    void set_recipes(const RecipeTable* r);
    const RecipeTable* recipes() const { return recipes_; }

    // The stations within reach, by name and level, as the build layer
    // finds them each frame. Empty until that layer exists, so today only
    // station-less recipes can be made -- which is the hands, and is the
    // whole of phase 1.
    void set_stations(const std::vector<std::pair<std::string, int> >& s) { stations_ = s; }
    int station_level(const std::string& name) const;   // 0 for none in reach
    // The station the player is USING (E on it opened its crafting), or ""
    // for the hands (the inventory opened with Tab). An ITEM recipe with a
    // station is made only there: in reach is not enough (AtStation). A
    // build recipe is the hammer's and only needs the station in reach.
    // `level` is THAT station's, where it is known: what is made there goes by it and
    // not by a better one further off. 0 takes the best in reach.
    void set_at_station(const std::string& s, int level = 0) { at_station_ = s; at_level_ = level; }
    const std::string& at_station() const { return at_station_; }
    // craft_message with the station named: "Made at a tanning rack".
    std::string craft_why(int recipe, CraftResult r) const;

    // CAPABILITIES (ADR-015 decision 0): what this character can do because
    // of something they have HELD -- an item's `grants`. Derived from the
    // held set, never stored, so a Gift survives dropping it and death
    // ("holding is permanent", decision 8), and a capability moved to
    // another item in the table moves in every save.
    bool has_capability(const std::string& c) const;
    std::vector<std::string> capabilities() const;

    // BREATH: seconds of it left, and how long the head may be under at all
    // (longer with `dive`). Not saved: a character comes up full.
    float breath() const { return breath_; }
    float max_breath() const;

    // Has this item ever been held? The discovery set, saved.
    bool held(const std::string& id) const { return held_.count(id) != 0; }
    const std::set<std::string>& held_items() const { return held_; }
    // Every ingredient held: the recipe is known, whatever is in the bag now.
    bool known(int recipe) const;
    // Could it be made right now -- known, station in reach, materials in
    // the bag, room for the result?
    CraftResult can_craft(int recipe) const;
    using Holding = std::vector<std::pair<int, int> >;   // item, how many
    // WHAT IS IN THE CHESTS BY THEM, by item, as the build layer finds it each frame
    // (server/store.h): what they can make, build and mend counts it, and the bag is
    // always spent first. Nothing is taken from here: the host is asked for `short_of`
    // what the bag has not got, and craft and repair are handed it.
    void set_chests(std::vector<int> held) { chests_ = std::move(held); }
    int  in_chests(int item) const { return item >= 0 && size_t(item) < chests_.size() ? chests_[size_t(item)] : 0; }
    int  at_hand(int item) const { return inv_.count_of(item) + in_chests(item); }
    // ... and for a recipe, which may be made over from what they have ON as well.
    int  have_for(int recipe, int item) const { return at_hand(item) + worn_for(recipe, item); }
    int  worn_for(int recipe, int item) const;      // ... how many of those are on them
    Holding short_of(int recipe) const;
    Holding short_for_repair(int place) const;
    // ... and make it: spends the cost and gives the output, or changes
    // nothing at all. Never partial.
    // `drawn`: what of its cost has been fetched from chests for it.
    CraftResult craft(int recipe, const Holding& drawn = Holding());
    // A BUILD recipe's cost, taken for a piece about to be placed: the
    // same gates as craft() minus the output, which goes into the world
    // rather than the bag. The build layer calls this and `refund` when a
    // piece comes back down (ADR-009 decision 12: everything refunds in
    // full).
    CraftResult take_for_build(int recipe);
    // ... and the same question asked without taking anything, which is
    // what the BUILD MENU greys a row by. can_craft() cannot answer it:
    // it refuses every piece with NeedsBuilding, correctly, because a
    // piece is not made into a bag.
    CraftResult can_build(int recipe) const;
    void refund(int recipe);
    // The same asked of a HOST: `held` is spoken for until settle() says it was
    // spent, or was not. Ok and nothing held with free materials.
    // `drawn`: what the bag has not got of it, for the host to take from chests.
    CraftResult hold_for_build(int recipe, Holding& held, Holding* drawn = nullptr);
    bool hold(int item, int count, Holding& held);
    void settle(const Holding& held, bool spent);
    static const char* craft_message(CraftResult r);

    // FREE MATERIALS: a debug dial for build testing (the tuning panel's
    // Build group, `--free-build`). Every recipe reads as known, every
    // cost is waived and nothing is taken or refunded, so a hundred walls
    // cost nothing and no wood sits in the bag -- which is the point: a
    // stack of materials for testing is a slot that cannot hold a tool.
    // It is a pure OVERRIDE and session state, never saved: `known_` and
    // the held set are untouched, so switching it off restores the real
    // discovery exactly and no toast fires either way. The station gate
    // still holds -- with free materials a workbench is one click, so the
    // mode tests the real rules in everything but the cost.
    void set_free_materials(bool b) { free_materials_ = b; }
    bool free_materials() const { return free_materials_; }

    // --- Skills (docs/adr-019-skills.md) ---------------------------------
    // The table; null means no skills (every effect neutral, no XP). Safe
    // to call again: every skill goes back to 0 (a reload remaps instead).
    void set_skill_table(const SkillTable* t) { skills_.set_table(t); }
    Skills& skills() { return skills_; }
    const Skills& skills() const { return skills_; }
    // XP into a skill, and a journal toast for every level it rose ("Axes
    // rose to 12 -- critical hits unlocked"). s < 0 does nothing.
    void train(int skill, float xp);
    // An action's skill by the table's `actions` block, or -1.
    int skill_for(Action a) const { return skills_.table() ? skills_.table()->skill_for(a) : -1; }
    int skill_id(const std::string& id) const { return skills_.table() ? skills_.table()->find(id) : -1; }

    Journal& journal() { return journal_; }
    const Journal& journal() const { return journal_; }

    // --- WEAR AND REPAIR (docs/adr-034) ---------------------------------
    // 1 as made, 0 broken; what never wears is always 1.
    float condition(int item, float wear) const;
    bool broken(int item, float wear) const { return condition(item, wear) <= 0.0f; }
    // The tool in hand has met something that cost it `points`. Broken, it is
    // kept, out of the hand, and cannot be taken up again until it is mended.
    void wear_hand(float points);
    // A blow of `points` on part of the body: the garment there takes it.
    // Broken, it comes off into the bag -- or, with no room, hangs there
    // turning nothing.
    void wear_garment(int part, float points);
    float worn_wear(int part) const { return part < 0 || part >= kWearSlots ? 0.0f : worn_wear_[part]; }
    // Something broke since the last call (a sound's cue).
    bool take_broke() { const bool b = broke_; broke_ = false; return b; }

    // What mends an item: its row's `repair`, else worked out from its recipe
    // -- the ingredient it takes most of, at the station it is made at, never
    // more of it than making a new one. item < 0: nothing does.
    struct RepairRule {
        int item = -1, units = 0;       // `units` of `item` from broken to whole
        std::string station;
    };
    RepairRule repair_rule(int item) const;
    // Everything worn that the station in use mends: a PLACE is a bag slot, or
    // Inventory::kSlots + a part of the body.
    struct Repair {
        int place = -1, item = -1;
        float condition = 1.0f, after = 1.0f;   // ... and with what is in the bag
        int material = -1, need = 0, have = 0;
    };
    std::vector<Repair> repairs() const;
    bool mends_here() const;            // ... whether or not anything is worn
    // As far as the material goes: one unit is 1 / units of its durability.
    CraftResult repair(int place, const Holding& drawn = Holding());

    int equipped() const { return equipped_; }   // a slot, -1 for empty hands
    // CLOTHING: the ITEM worn on each part of the body (head, chest, legs,
    // feet), -1 for none. These are SLOTS OF THEIR OWN: a thing put on leaves
    // the bag, and what it replaces takes its place there (use_slot).
    int worn(int part) const;
    // Off, into the bag's first empty slot; a full bag refuses. A message, or "".
    std::string take_off(int part);
    // WHAT A PART SHOWS, apart from what it wears: "" the garment worn, "-"
    // nothing (headgear hidden), or a garment's id worn over it for its look
    // alone. Every number -- armour, poise -- is the worn one's. Kept through
    // taking off, changing and dying: it is a choice about the character.
    // set_look refuses an id that is not a garment for that part.
    const std::string& look(int part) const;
    bool set_look(int part, const std::string& look);
    // The item to DRAW there, -1 for none. A part with nothing on shows nothing.
    int shown(int part) const;
    float armor() const;           // every worn garment's, summed
    float poise_max() const;       // the body's own and every worn garment's (docs/adr-033)
    float worn_kg() const;         // every worn garment's weight, and nothing else's
    float worn_noise() const;      // ... and the dB they add to a gait
    // A run's share with a tool in the hand -- the one that is, or `item` -- its
    // slowdown eased by the tool's use skill (Effect::CarryMult).
    float hand_speed() const;
    float hand_speed(int item) const;
    const PlayerTuning::Load& load() const { return tuning().load_for(worn_kg()); }
    // A PHYSICAL BLOW (a creature, a falling tree) through the armour:
    // Valheim's curve -- under half the blow, armour comes straight off it;
    // over, the blow is dmg^2 / (4 armour), so armour never makes one
    // vanish. Takes the health and returns what was taken. The garment on the
    // part it lands on (WearTuning::body) wears by the blow's whole damage.
    // `types` first meets what they are wearing (takes), then the armour.
    float hit(float dmg, const DamageMix& types = DamageMix());
    // What gets through the clothes of each type: every garment's by how much of
    // the body it covers (WearTuning::body), a bare part all of it.
    DamageTakes takes() const;
    static float armor_reduce(float dmg, float armor);
    ToolUse hand() const;

    void damage(float hp);
    bool dead() const { return dead_; }
    void respawn();
    // Forget a fall in progress (the body was moved by hand).
    void reset_fall() { airborne_ = false; }

    float health() const { return health_; }
    float stamina() const { return stamina_; }
    float max_health() const;
    float max_stamina() const;
    const std::vector<ActiveFood>& foods() const { return foods_; }
    float food_value(const ActiveFood& f) const;      // 0..1 of its full amounts
    float food_share(const ActiveFood& f) const;      // 0..1 of its time left
    bool  can_eat_again(const ActiveFood& f) const;
    float since_stamina_use() const { return since_use_; }
    float last_fall() const { return last_fall_; }    // metres, the last landing's
    float last_fall_damage() const { return last_fall_damage_; }

    // A NIGHT'S SLEEP: the health to its maximum. The foods are untouched --
    // they run down in seconds of play, not on the clock the caller moves.
    void   rest();

    Inventory& inventory() { return inv_; }
    const Inventory& inventory() const { return inv_; }
    const ItemTable& table() const { return *table_; }
    const PlayerTuning& tuning() const { return table_->tuning; }

    // For the HUD's message line; the caller drains them.
    std::vector<std::string> take_messages();
    void say(const std::string& m) { msgs_.push_back(m); }

    // THE CHARACTER'S SAVE (ADR-015 decision 10): text, items by id, so
    // the item table can change under a save. Inventory, equipped slot,
    // health, stamina, foods, the held set, the journal and the per-world
    // records -- everything that goes WITH A PERSON into any world.
    //
    // NOT THE CLOCK. Two characters in one world share one day, so the
    // clock is the world's (saves.h writes it into world.txt) and a
    // character carried into a second world takes that world's hour, not
    // the one it left. A save from before the
    // split has a `clock` line, which `load` does not apply and reports
    // through `legacy_clock` (negative when there is none) so the caller
    // reading an old flat build/ save can hand it to the world.
    bool save(const char* path, std::string& error) const;
    bool load(const char* path, std::string& error, double* legacy_clock = nullptr);

    // PER-WORLD RECORDS ON THE CHARACTER (decision 10's fourth row): what a
    // person knows ABOUT a world is theirs, keyed by its field id, so a
    // character who marked a shrine in one world does not see that mark in
    // another and finds it again on coming back. Map marks are the first;
    // the bed and the explored area will be the same shape. There is no
    // map UI yet (ADR-015's open question), so a mark is recorded, saved,
    // listed for the scripts, and written to the journal.
    //
    // ADR-016 phase 4 gave a mark a KIND (the icon it is drawn with, a name
    // from game/data/map.json), an OWNER and the SITE it marks, and an id a
    // player's pin is removed by. A script's mark and the engine's cannot be
    // removed by the player: a tablet's reveal is not a note they wrote.
    enum class MarkBy { Script = 0, Player = 1, Engine = 2 };
    struct MapMark {
        uint32_t world = 0;
        uint32_t id = 0;              // unique on this character
        float pos[3] = {0, 0, 0};
        std::string label;
        std::string kind = "mark";    // the icon; one word
        MarkBy by = MarkBy::Script;
        uint32_t site = 0;            // the layer 11 site it marks, 0 for none
    };
    uint32_t add_mark(uint32_t world, const float pos[3], const std::string& label,
                      const std::string& kind = "mark", MarkBy by = MarkBy::Script, uint32_t site = 0);
    // A player's own mark renamed and given another icon; false if there is no
    // such mark or it is not theirs. An empty label is none ("-" in the save).
    bool edit_player_mark(uint32_t world, uint32_t id, const std::string& label, const std::string& kind);
    // False if there is no such mark or it is not the player's to remove.
    bool remove_player_mark(uint32_t world, uint32_t id);
    // Every mark of `kind` in `world` by `by` (the engine's death mark, which
    // is one, replaced each death).
    void remove_marks(uint32_t world, const std::string& kind, MarkBy by);
    bool site_marked(uint32_t world, uint32_t site) const;
    std::vector<MapMark> marks(uint32_t world) const;
    size_t mark_count() const { return marks_.size(); }
    // Sites this character has come near, per world: on_site_discovered is
    // raised ONCE for each, so a pin the player deletes does not come back.
    // Returns true the first time.
    bool discover(uint32_t world, uint32_t site);
    bool discovered(uint32_t world, uint32_t site) const;
    // Where this character last STOOD in a world, and the way they faced:
    // a session ends there and the next one in that world starts there.
    struct Place { float pos[3] = {0, 0, 0}; float yaw = 0.0f; };
    void set_place(uint32_t world, const float pos[3], float yaw);
    bool place(uint32_t world, Place& out) const;
    // The BED this character claimed in a world: where death returns them.
    // The caller checks the bed still stands; nothing here knows about pieces.
    void set_bed(uint32_t world, const float pos[3]);
    void clear_bed(uint32_t world);
    bool bed(uint32_t world, float out[3]) const;
    // PLAYER STATE (ADR-022 decision 3): what a person keeps about a world,
    // as world state is what the PLACE keeps -- a flat map of one-word keys
    // to a number, a string or a boolean, per world (keyed by field id), with
    // WorldState's own rules and no key given a meaning here. The gates the
    // eagle and the hermit answer to are kept in it. Saved with the
    // character ("pstate" lines); the first ask for a world makes it.
    progress::WorldState& player_state(uint32_t world) { return pstate_[world]; }
    const progress::WorldState* player_state_of(uint32_t world) const {
        auto it = pstate_.find(world);
        return it == pstate_.end() ? nullptr : &it->second;
    }
    // THIS CHARACTER'S OWN NUMBER, 0 until it has needed one, and the last lot of the story
    // it has had from each world's book (server/story.h): kept with the bag the lots went
    // into, so a host can tell what never came, or came and was lost with a crash.
    uint64_t self() const { return self_; }
    void set_self(uint64_t n) { self_ = n; }
    uint32_t told(uint64_t book) const { const auto t = told_.find(book); return t == told_.end() ? 0 : t->second; }
    void set_told(uint64_t book, uint32_t number) { told_[book] = number; }
    // Something entered the bag through give() -- found, crafted, a Gift
    // or a boss's drop alike -- which is what makes a CLUE item reveal
    // (ADR-016 decision 3). Called with the item and how many went in.
    void set_on_given(std::function<void(int item, int count)> fn) { on_given_ = std::move(fn); }

    // THE ITEM TABLE CHANGED UNDER A LIVE PLAYER (the F12 reload). A slot
    // and a food hold an INDEX, so every one of them has to be read back
    // through the id it used to mean: `previous` is the table as it was,
    // `table_` is already the new one. An item the new table has not got
    // takes its slot with it, exactly as a save's load drops one -- the
    // same rule, because it is the same problem.
    //
    // `held_` is ids and is untouched, so discovery survives a rename of
    // everything else; `known_` is rebuilt by set_recipes.
    void remap_items(const ItemTable& previous);

private:
    void clamp_to_max();
    // Mark an item held, and announce whatever that unlocked. `announce`
    // is false while a new game is being set up and while a save is being
    // read: the recipes are known either way, but nobody wants a toast for
    // what they started with or for what they already had.
    void note_held(int item, bool announce);
    void refresh_known(bool announce, const std::string& because);
    // The craft performed on `inv`: on a copy it answers can_craft, on the
    // real inventory it is the craft.
    // `more`: what of the cost does not come out of `inv`.
    CraftResult resolve_craft(int recipe, Inventory& inv, const Holding& more) const;
    Holding chests_for(int recipe) const;
    // WHAT AN UPGRADE IS MADE FROM (RecipeDef::upgrade_of), and so where the new one
    // goes: a part of the body, else a slot -- the hand's, else the least worn in the
    // bag. Neither: it came out of a chest (`more`), or there is none.
    struct Upgraded {
        int part = -1, slot = -1;
        float wear = 0.0f;           // and the new one's
    };
    Upgraded upgraded(int recipe, const Holding& more) const;
    // The same for a BUILD recipe: on a copy it answers can_build, on the
    // real inventory it is take_for_build.
    CraftResult resolve_build(int recipe, Inventory& inv, const Holding& more) const;

    const ItemTable* table_ = nullptr;
    const RecipeTable* recipes_ = nullptr;
    std::set<std::string> held_;                 // every item id ever held
    std::vector<unsigned char> known_;           // parallel to the recipe table
    std::vector<std::pair<std::string, int> > stations_;
    std::vector<int> chests_;            // by item, what the chests by them hold
    std::string at_station_;
    int at_level_ = 0;
    Journal journal_;
    Skills skills_;
    Inventory inv_;
    std::vector<ActiveFood> foods_;
    ActiveRemedy remedy_;
    float health_ = 25.0f, stamina_ = 50.0f;
    float breath_ = 25.0f;
    float regen_timer_ = 0.0f;
    float since_use_ = 100.0f;
    int   equipped_ = -1;
    int   worn_[kWearSlots] = {-1, -1, -1, -1, -1};   // items, not slots
    float worn_wear_[kWearSlots] = {0, 0, 0, 0, 0};
    bool  broke_ = false;
    uint32_t blows_ = 0;               // taken, for where the next one lands
    std::string needs_mending(int item) const;
    std::string look_[kWearSlots];
    // An equipped slot that no longer holds a tool, or a part wearing what the
    // table no longer has for it.
    void fix_slots();
    bool  dead_ = false;
    bool  airborne_ = false;
    bool  free_materials_ = false;   // the debug dial above; never saved
    float peak_y_ = 0.0f;
    float last_fall_ = 0.0f, last_fall_damage_ = 0.0f;
    const progress::WorldClock* clock_ = nullptr;
    double now() const { return clock_ ? clock_->seconds() : 0.0; }
    std::vector<MapMark> marks_;                 // every world's, saved together
    uint32_t next_mark_ = 1;
    std::set<std::pair<uint32_t, uint32_t>> discovered_;   // (world, site), every world's
    std::vector<std::pair<uint32_t, Place> > places_;      // every world's
    std::vector<std::pair<uint32_t, Place> > beds_;        // every world's (yaw unused)
    std::map<uint32_t, progress::WorldState> pstate_;      // every world's (ADR-022)
    uint64_t self_ = 0;
    std::map<uint64_t, uint32_t> told_;
    std::function<void(int, int)> on_given_;
    std::vector<std::string> msgs_;
};

}  // namespace player
}  // namespace engine

#endif

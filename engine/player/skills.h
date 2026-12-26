// ---------------------------------------------------------------------------
// Skills (docs/adr-019-skills.md): doing a thing trains it, 0 to 100, and a
// level buys smooth benefits and, from a milestone, PERKS.
//
// The table is game/data/skills.json. A skill is a ROW: an id, a name, a
// group for the UI, a `rate` on the XP it is given, and its EFFECTS -- a
// closed vocabulary of numbers the engine reads (Effect below), each with a
// value at its `from` level and at 100, interpolated between. An effect
// whose `from` is over 0 is a PERK: nothing below that level.
//
// THE ENGINE NEVER NAMES A SKILL. It names ACTIONS (Action below), and the
// table's `actions` block binds each to the skill it trains; a weapon names
// its own type and use in items.json (ToolStats::skill / use_skill). So a
// new weapon type is a row here and a word on an item, and no code.
//
// THE CURVE is Valheim's, in data: a level L costs base + scale (L+1)^power
// XP to leave. The VALUE a benefit reads is the level plus the share of the
// way to the next, so a skill improves a little with every action. Death
// loses that share (ADR-019 decision 6) and never a level.
//
// No GPU, no window: Survival owns one per character and saves it with the
// character; the window loop feeds it XP and reads its effects.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_SKILLS_H
#define ENGINE_PLAYER_SKILLS_H

#include <cstdio>
#include <string>
#include <vector>

namespace engine {
namespace player {

// What a skill can change. The NEUTRAL value (no skill, or an effect a
// skill does not have, or a perk below its level) is 1 for a multiplier
// and 0 for anything added.
enum class Effect {
    StaminaMult = 0,     // on the action's stamina cost
    DamageMult,          // on a weapon type's damage, or woodcutting's on wood
    NoiseDb,             // added to the crouched gait's level (dB)
    VisibilityMult,      // on the crouched visibility
    RadiusM,             // pick-up reach, metres (neutral 0: none)
    CritChance,          // 0..1 a swing
    CritMult,            // a crit's damage multiplier
    CarryMult,           // how much is left of what a tool in the hand takes off a run
    kCount
};
const char* effect_name(Effect e);
float effect_neutral(Effect e);

// The actions the engine reports. A weapon hit is not here: the weapon
// names its own skills.
enum class Action { Sprint = 0, Jump, Sneak, Swim, Chop, Pickup, Mine, kCount };
const char* action_name(Action a);

struct EffectDef {
    Effect effect = Effect::StaminaMult;
    float from = 0.0f;        // the level it starts at; over 0 it is a perk
    float start = 0.0f;       // its value at `from`
    float end = 0.0f;         // ... and at 100
    std::string name;         // a perk's name for the toast ("critical hits")
};

struct SkillDef {
    std::string id, name, group, description;
    float rate = 1.0f;        // on every XP it is given
    bool hidden_at_zero = false;   // a skill nothing trains yet (thrown)
    std::vector<EffectDef> effects;
};

struct SkillTable {
    std::vector<SkillDef> skills;
    float base = 0.5f, scale = 0.5f, power = 1.5f;   // the curve
    float xp_scale = 1.0f;
    // XP an action gives: per second for sprint, sneak and swim; per event
    // for the rest. `hit` is per creature a swing strikes.
    float xp_sprint_s = 0.5f, xp_jump = 1.0f, xp_sneak_s = 0.5f, xp_swim_s = 0.5f;
    float xp_chop = 1.0f, xp_pickup = 1.0f, xp_hit = 1.0f, xp_mine = 1.0f;
    float sneak_near_m = 20.0f;    // sneaking with a creature this close trains double
    float sneak_near_mult = 2.0f;
    int action_skill[int(Action::kCount)] = {-1, -1, -1, -1, -1, -1, -1};

    bool load(const char* path, std::string& error);
    int find(const std::string& id) const;
    int size() const { return int(skills.size()); }
    const SkillDef& operator[](int i) const { return skills[size_t(i)]; }
    int skill_for(Action a) const { return action_skill[int(a)]; }
    // XP to leave level L (0..99).
    float need(int level) const;
};

class Skills {
public:
    static const int kMax = 100;

    // Every skill at 0. Safe to call again (a new character, a reload).
    void set_table(const SkillTable* t);
    const SkillTable* table() const { return t_; }
    void reset();

    int   level(int s) const;
    float progress(int s) const;          // XP gathered toward the next level
    float need(int s) const;              // XP the next level costs (0 at 100)
    float value(int s) const;             // level + progress / need, 0..100
    // An effect's value for skill `s` at its current value; neutral when
    // s < 0 or the skill has no such effect (or a perk below its level).
    float effect(int s, Effect e) const;
    // The same, at a given value: the panel's "next perk at" and the tests.
    float effect_at(int s, Effect e, float value) const;

    // XP into a skill (scaled by its rate and the table's xp_scale);
    // returns how many levels it rose. s < 0 does nothing.
    struct LevelUp {
        int skill = -1;
        int level = 0;
        std::string perk;     // a perk that switched on at this level, or ""
    };
    int add_xp(int s, float xp);
    std::vector<LevelUp> take_level_ups();

    // ADR-019 decision 6: the progress toward every next level is gone; the
    // levels stay.
    void on_death();

    // Set directly (a test, a debug key). Clamped; progress kept below need.
    void set(int s, int level, float progress = 0.0f);

    // The character file's lines: "skill <id> <level> <progress>".
    void save(FILE* f) const;
    // One line's worth; false if `id` is not in the table (dropped).
    bool load_line(const char* id, int level, float progress);
    // The table changed under a live character (F12): `t` is the new one
    // and `previous` a copy of the old; every level is read back by id.
    void retable(const SkillTable* t, const SkillTable& previous);

private:
    struct State { int level = 0; float progress = 0.0f; };
    const SkillTable* t_ = nullptr;
    std::vector<State> s_;
    std::vector<LevelUp> ups_;
};

}  // namespace player
}  // namespace engine

#endif

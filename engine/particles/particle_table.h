#pragma once
// ---------------------------------------------------------------------------
// The particle table: game/data/particles.json (ADR-008 decision 3).
//
// A KIND IS A ROW OF DATA, not a C++ type. This is the decision the whole
// design turns on: the engine knows a closed vocabulary of modules -- emit
// shapes, forces, collision responses, draw modes -- and a row composes
// them, so a new effect is a row and zero C++. A genuinely new MODULE is
// C++, and that is meant to be rare; if it stops being rare the vocabulary
// is wrong and wants revisiting, not extending.
//
// Everything here is presentation and gameplay-adjacent, never upstream of
// the golden hash. The shape follows creature_table.h, down to the
// two-pass load, because the reasons are the same: a table the designer
// edits, validated once at load with an error that names the row.
//
// Phase 2 builds the BALLISTIC layer only. The loader REFUSES an ambient
// or medium row rather than accepting one that would quietly never draw --
// an unimplemented layer should fail loudly at load, not silently at
// runtime, and relaxing the check is one line when phase 4 arrives.
// ---------------------------------------------------------------------------
#include <string>
#include <vector>

namespace engine {
namespace particles {

// Which of ADR-008's three categories a kind belongs to. Only Ballistic is
// built; the others are named so the table can say what it means and the
// loader can say what is not ready.
enum class Layer { Ballistic, Ambient, Medium };

// Cutout is alpha-tested and lit through lighting.hlsli like everything
// else; Additive is emissive and unlit. Between them they are
// order-independent, which is what lets the whole layer sort nothing
// (ADR-008 decision 13: soft alpha is knowingly foreclosed).
// Cloud is the third draw mode, for dust and anything else that is a
// volume of motes rather than a solid speck: still alpha-TESTED, so the
// layer still sorts nothing (ADR-008 decision 13), but cut as a cloud of
// specks whose coverage thins with age instead of as one opaque disc.
// Flame is the fourth: a soft blob in the ADDITIVE pass (blended, so it
// may be soft where the cutout pass may not), stood upright, swelling then
// thinning as it rises and cooling from yellow-white to red. Many of them
// overlapping is a flame; one is a lick of one. It sorts nothing either --
// addition commutes.
// WHICH PASS draws a kind. Cutout and Cloud share the scene's alpha-tested
// pass, Additive and Flame the blended one after it, and Translucent is
// ADR-013's: sorted, after the composite, where the sea draws. Keep this in
// step with PT_MODE_* in shaders/particle_common.hlsli -- particles.cpp's
// `bounce[3]` is the one place the two are mapped onto each other.
// Glint (ADR-019): a soft pale mote in the ADDITIVE pass that holds its
// colour (a spark cools to red), twinkles over its life and is never
// smaller than a few pixels -- a cue that something lies there to be
// picked up, not a thing that burns.
enum class Draw { Cutout, Additive, Cloud, Flame, Translucent, Glint, Spray };

// The SHAPE a cutout speck is cut to. A disc cannot show that it is
// turning, so the tumble in the draw needs something with an axis; a
// triangle is a splinter, which is what comes off wood.
// `drop` is WATER in the air: drawn out along its own flight and lit as a
// drop is, by all that is round it (particles_draw.hlsl).
enum class Cut { Disc, Triangle, Drop };

// Which BAKED CARD a translucent kind wears (sixway.h). The six-way bake is
// one shape per layer of a texture array, made at startup, and a kind picks
// its layer here: smoke billows, dust is torn and wispy. It rides in the
// particle's CUT bits, which only cutout kinds read -- a translucent kind
// has no cut -- so it costs no new bit in a word that has none to spare.
// A SPRAY row's cards are its own bake (spray_cards.h), not the six-way one:
// `sheet` water still hanging together, `mist` what it breaks down to.
enum class Card { Smoke, Dust, Sheet, Mist };
static const int kCardCount = 2;   // the six-way bake's: smoke and dust

enum class EmitShape { Point, Cone, Sphere, Disc };
enum class Collide { None, Bounce, Stick, Die };

// Decision 7: a kind may cast light, and emissive is not the same as
// illuminating. `Group` is one light at the live particles' centroid with
// their lumens summed -- the glow mushrooms' pattern, one light for nine
// of them -- and it is the default for anything bursty: at any distance
// where a shower's illumination reads at all, the shower is smaller than
// its own falloff, so the centroid and the true sum are the same picture.
// `Each` is one light per particle and stays small by rule, not by taste.
enum class LightMode { None, Group, Each };

// A lighting kind's live particles are split into GROUPS by where they
// were emitted, because one centroid over a whole kind is wrong the moment
// two fires throw sparks: the light would hang in the air between them.
// A group is a light, so `light.max_lights` is how many groups the kind
// may hold, and this is the ceiling on that.
// The most particles ONE BURST may carry: Particles::kMaxPerBurst, which
// is the spawn dispatch's width. It lives here, on the portable side,
// because the LOADER is what has to refuse a row asking for more -- it
// used to be clamped in silence, so a cloud row could ask for 112 motes,
// get 64, and read as nothing at all with every check green.
static const int kMaxBurstCount = 256;

static const int kMaxLightGroups = 8;
// ...and over the whole table, which is what the GPU buffer is sized to.
static const int kMaxGroupsTotal = 64;
// `Each` scans its kind's ring serially to find the newest live few
// (particles.hlsl says why), so its budget is capped where that is cheap.
// Decision 7: "two to four, not two hundred".
static const int kMaxEachBudget = 64;

struct Range {
    float lo = 0.0f, hi = 0.0f;
    float mid() const { return 0.5f * (lo + hi); }
};

struct Emit {
    EmitShape shape = EmitShape::Cone;
    float half_angle_deg = 30.0f;
    Range speed{1.0f, 3.0f};
    Range count{4.0f, 8.0f};
};

// `on_hit` names another kind, so a chip striking stone throws a puff and
// combinations nobody anticipated are data rather than code. Resolved in
// the load's second pass, because a row may name one declared after it.
struct OnHit {
    std::string kind_id;
    int kind = -1;       // index into ParticleTable::kinds, -1 none
    float chance = 0.0f;
};

struct Light {
    LightMode mode = LightMode::None;
    float lumens = 0.0f;      // per particle; a group sums its live ones
    float range_m = 0.0f;
    int max_lights = 1;       // the row's own cap, decision 7
    float lumens_max = 0.0f;  // ...and its lumens ceiling
    // Unshadowed by DEFAULT, so it lights through walls: for a burst a
    // metre from the fire that threw it nobody will see that, and the
    // 24 shadow slots are spoken for. Shadowed is opt-in and stays rare.
    bool shadow = false;
};

// Layer C's row (ADR-008 decision 5). An ambient field has no spawn
// moment and no lifetime, so none of the ballistic modules apply to it:
// what it has instead is a BOX, a count, how it moves, and a `where` --
// the field whose value at the camera decides how many of it there are.
//
// WHICH BIOMES is NOT here. Invariant 7: no biome is named in engine code
// or, by the same argument, in a table the engine owns. A biome's own row
// in archetypes.json carries an `ambient` block naming this kind's id,
// exactly as it carries `fog`, `trees` and `forage`, and AmbientField
// reads it there.
struct Ambient {
    int   count = 2000;              // motes in the box at full density
    float box_m[3] = {40.0f, 18.0f, 40.0f};
    float fall_m_s = 0.2f;
    float drift = 0.5f;              // the share of the mean wind it is carried at
    float sway_m = 0.4f;             // how far it wanders across the fall
    float min_px = 1.2f;             // never drawn thinner than this, coverage cut to match
    // --- the `where`: a field, evaluated at the camera ---
    float altitude_m[2] = {-1.0e9f, 1.0e9f};
    float hours[2] = {0.0f, 24.0f};  // lo > hi wraps midnight
    float rain_max = 1.0f;           // gone by this much rain
};

struct ParticleKind {
    std::string id;
    Layer layer = Layer::Ballistic;
    Draw draw = Draw::Cutout;
    Cut  cut = Cut::Disc;
    Card card = Card::Smoke;   // translucent only
    // How thick a CLOUD mote is: the share of its pixels it keeps
    // (ADR-008 decision 13). Per kind, because a cloud reads by its
    // motes OVERLAPPING, and an axe chip's puff at arm's length and
    // a tree's landing cloud at ten metres are not the same density.
    float opacity = 0.06f;
    Range size_m{0.02f, 0.05f};
    float colour[3] = {1.0f, 1.0f, 1.0f};   // LINEAR; the file is sRGB 0-255
    Range life_s{1.0f, 2.0f};
    Emit emit;
    bool gravity = false, drag_on = false, wind = false, buoyant = false;
    // A leaf sheers from side to side as it falls, and drag cannot do that:
    // drag only ever pulls a particle towards the air's own motion.
    bool flutter_on = false;
    float drag = 1.0f;        // per second, on speed
    float buoyancy = 0.0f;    // m/s^2 upward, for things lighter than air
    float flutter = 0.0f;     // m/s^2 across the fall
    Collide collide = Collide::None;
    float restitution = 0.2f;
    float friction = 0.5f;
    OnHit on_hit;
    Light light;
    Ambient ambient;
    // The default scatter of this kind's origin when the caller names none.
    // The EMITTER usually knows better -- a fire is half a metre across and
    // a torch is not, and the same spark row serves both -- so a burst may
    // pass its own; this is only the fallback.
    float emit_radius_m = 0.0f;
    int budget = 1000;        // live particles this kind may hold
};

struct ParticleTable {
    std::vector<ParticleKind> kinds;
    int total_budget = 40000;   // the global cap: what the pool is sized to

    int find(const std::string& id) const;
    // Replaces the table, or leaves it untouched and fills `error`. The
    // error names the row, because a table is edited by hand.
    bool load(const char* path, std::string& error);
};

const char* layer_name(Layer l);
const char* draw_name(Draw d);
const char* cut_name(Cut c);
const char* card_name(Card c);
const char* shape_name(EmitShape s);
const char* collide_name(Collide c);
const char* light_name(LightMode m);

}  // namespace particles
}  // namespace engine

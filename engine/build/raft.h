// ---------------------------------------------------------------------------
// The raft: the first thing that crosses water (docs/adr-023-raft.md).
//
// A raft is a piece TYPE (pieces.json `raft`, kind `raft`, placement
// `water`) -- so the build menu, the recipe, the ghost, the station rule
// and the draw are the build layer's own -- and a VESSEL once placed, which
// is this class. Not a Structures piece: the build cell, the merged
// collider, the BVH, the surface cache, the navmesh and the grass all
// assume a piece never moves, and a raft moves every frame.
//
// ITS PHYSICS IS ITS OWN. A heading, a speed ALONG IT and a yaw rate --
// piloted, she goes where her bow points, the logs acting as a keel --
// integrated in substeps of at most 1/60 s against: the sail (its share of
// the area times the APPARENT wind squared times what a square sail braced
// to its best trim drives along the bow, sail_trim), windage, the rudder
// sculled as a paddle, and drag. Empty, she holds her place and only a
// shove moves her, sideways too. Heave,
// pitch and roll are springs towards the plane fitted to the water at five
// points of the hull, and the tilt is CLAMPED -- which is what "it never
// capsizes" is, by construction.
//
// It touches the world through four callbacks, so this file knows nothing
// of the renderer and the guard can drive it on a world of its own: the
// water's surface over a point (ww_sea_at: the swimmer's sea, waves
// included, dug water calm), the wind at a point (the weather's mean times
// the gust field there), whether a point is rock (the EDITED field), and
// the ground under a point.
//
// WHOSE MACHINE MOVES HER (docs/adr-036 decisions 1 and 3; phase 5). Whether she is
// there, her health, her sinking and who has the tiller (`helm`) are the host's. Where
// she goes is her helmsman's machine's, and with nobody there the host's: a machine
// that does not move her is TOLD where she is (put_at), and she is `told`. How she sits
// in the water is worked out by EVERY machine for itself, told or not: the sea is a
// function of the seed and the clock, so all that is sent of her pose is a point on the
// map and a heading, and she rides the waves that are drawn round her. A guest's list is
// a copy (set_copy): nothing here is born, hurt or gone but by the host's word.
//
// RAMMING is a hull point where the water is shallower than the draft: its
// closing speed past `ram_safe_ms` is damage, and the velocity into it is
// taken away. An EMPTY raft holds its place and only bobs (decision 18).
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_RAFT_H
#define ENGINE_BUILD_RAFT_H

#include "engine/build/piece_table.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace engine {
namespace build {

struct Raft {
    uint32_t id = 0;
    int   type = -1;            // the raft's base type (its sail stowed)
    float pos[3] = {0, 0, 0};   // the waterline's middle
    float yaw = 0.0f;           // forward is (sin yaw, cos yaw); +yaw turns LEFT
    float pitch = 0.0f, roll = 0.0f;   // radians about the model's x and z
    float vel[2] = {0, 0};      // world x and z, m/s
    float vy = 0.0f, pitch_rate = 0.0f, roll_rate = 0.0f, yaw_rate = 0.0f;
    float health = 0.0f;
    // THE LADDER (decision 9): -1 paddle back, 0 stop, 1 paddle forward,
    // 2 reefed, 3 half, 4 full. Stop and the paddles are the sail stowed.
    int   ladder = 0;
    float tiller = 0.0f;        // -1 port .. 1 starboard, this frame
    bool  sinking = false;
    float sink_t = 0.0f;
    float ram_cd = 0.0f;
    int   contacts = 0;         // hull points aground, last step
    // What the last step saw, for the HUD and the reports.
    float wind[2] = {0, 0};     // the air at the raft, m/s
    float drive = 0.0f;         // the sail's push along the heading, N
    float water_y = 0.0f;       // the fitted water's height at the middle
    float push[2] = {0, 0};     // newtons, this frame's shove (Rafts::push)
    // THE RIG, as it is drawn: the yard's turn about the mast from square
    // across (radians, + when the wind is on the starboard side: the
    // windward yardarm goes forward), and how full the sail is (0 slack, 1
    // taut). Both eased towards what the wind asks, as a crew hauls them.
    float brace = 0.0f;
    float fill = 0.0f;
    // WHO STANDS ON IT this frame (Rafts::load): kilograms, and where in the
    // model's x and z. Cleared by the next step.
    float load_kg = 0.0f, load_at[2] = {0, 0};
    // The player at the tiller, 0 nobody: the host's word (its own player's included).
    int helm = 0;
    // Another machine moves her, to here: x, z and yaw.
    bool  told = false;
    float told_at[3] = {0, 0, 0};
    bool  fresh = false;        // ... and nobody here has seen her anywhere yet
    float told_v[2] = {0, 0};   // how fast that place goes, of which no sudden change is taken (put_at)
    float seen_v[2] = {0, 0};   // ... and how fast she did, last step: `vel` is that smoothed
    // What she has still to be brought, the same three, for having changed hands: whoever
    // moves her now had her a little way off, and she is taken there over two or three seconds,
    // or she would be seen to leap; and how fast it is being given, from a standstill, or
    // whoever is on her deck would feel her lurch.
    float owed[3] = {0, 0, 0}, paid[3] = {0, 0, 0};
    // As others are told of her (server/things.h): on her way, or where she lies.
    bool  moving = false;
    float lay[3] = {0, 0, 0}, quiet = 0.0f;
    int   lay_ladder = 0;
    // Those who lean on her, and for how much longer (Rafts::shove).
    struct Shove { int player = 0; float f[2] = {0, 0}, left = 0.0f; };
    std::vector<Shove> shoves;
    // LAUNCHED FROM ABOVE THE WATER (Rafts::drop): in the air till her keel meets it, then
    // livelier on her springs for a few seconds. `launched` is how long ago, `wet` how much
    // of her draft she has been in since: what she presses on the water with.
    bool  dropping = false;
    float launched = 1.0e9f, wet = 1.0f;
    // Lately enough that whoever first hears of her should see her fall too.
    bool launching() const { return dropping || launched < 1.0f; }
    int sail() const { return ladder >= 2 ? ladder - 1 : 0; }
};

class Rafts {
public:
    static const int kLadderMin = -1, kLadderMax = 4;
    using WaterFn = std::function<float(float x, float z)>;
    using WindFn = std::function<void(float x, float z, float out[2])>;
    using SolidFn = std::function<bool(float x, float y, float z)>;
    using GroundFn = std::function<float(float x, float z, float from_y)>;

    void init(const PieceTable* t) { table_ = t; }
    void set_world(const WaterFn& water, const WindFn& wind, const SolidFn& solid, const GroundFn& ground) {
        water_ = water; wind_ = wind; solid_ = solid; ground_ = ground;
    }
    bool ready() const { return table_ && water_ && wind_ && solid_; }
    // THE WAKES' SHARE OF THE WATER (ADR-026): the height the wake field adds
    // at a point, already in the water function's answer. A vessel's own fit
    // takes back (1 - wake_ride) of it. Unset, every vessel rides it whole.
    using WakeFn = std::function<float(float x, float z)>;
    void set_wake(const WakeFn& w) { wake_ = w; }
    // The lowest ground that counts as DRY to step onto: still water plus
    // the beach's run-up (the swash), set by the caller as the sea changes.
    void set_dry_level(float y) { dry_level_ = y; }

    // A raft of `type` (any of its four sail types: the base is kept)
    // floating at `pos` heading `yaw`, at full health. Returns its id.
    uint32_t add(int type, const float pos[3], float yaw);
    // LAUNCHED: held level with her keel `drop_m` over the water, and let go. Every machine
    // drops her for itself, as it floats her for itself.
    void drop(uint32_t id);
    bool remove(uint32_t id);
    void clear();
    Raft* find(uint32_t id);
    const Raft* find(uint32_t id) const;
    const std::vector<Raft>& list() const { return rafts_; }
    const PieceDef& def(const Raft& r) const { return (*table_)[r.type]; }
    // What is drawn: the hull's type, and the rig's for this sail and fill,
    // posed at the mast and turned by the brace.
    int hull_type(const Raft& r) const;
    int rig_type(const Raft& r) const;
    void rig_pose(const Raft& r, float pos[3], float rot[4]) const;

    // THIS MACHINE'S PLAYER at the tiller: the vessel they steer, 0 none.
    uint32_t aboard() const { return aboard_; }
    void board(uint32_t id);
    void leave();
    // Who that is, and whether this list is a guest's copy of the host's.
    void set_me(int player, bool copy) { me_ = player; copy_ = copy; }
    bool copy() const { return copy_; }
    // The tiller held this frame (-1 port .. 1 starboard), and one step of
    // the ladder (W +1, S -1).
    void steer(float tiller);
    void step_ladder(int by);

    // --- with others (docs/adr-036 phase 5) ----------------------------------------
    // The host's: the tiller given to a player who asked for it. False if somebody has
    // it, or she is going down. They let go of any other.
    bool take_helm(uint32_t id, int player);
    // ... and given back, by them (with where she was and how she went, by their own
    // machine) or because they are gone.
    void release(uint32_t id, int player, const float at[3], const float vel[2], int ladder);
    void let_go(int player);
    const Raft* steered_by(int player) const;
    // Another machine's word of where she is just now. `cut`: with nothing between.
    void put_at(uint32_t id, const float at[3], int ladder, bool cut, float dt = 0.0f);
    // ... and she is this machine's to move from here on.
    void own(uint32_t id);
    // Where she really is, whatever is still owed: what others are told.
    static void place(const Raft& r, float at[3]) { for (int k = 0; k < 3; ++k) at[k] = r.told ? r.told_at[k] : (k == 0 ? r.pos[0] : k == 1 ? r.pos[2] : r.yaw) + r.owed[k]; }
    // Somebody at another machine leans on her for so long. Nobody can shove a vessel
    // that is steered.
    void shove(uint32_t id, int player, const float force[2], float secs);
    // A copy's: as the host has her. False for a type that is no vessel here.
    bool put(const Raft& as);
    // A point of the world on her, and where one of hers is.
    void to_local(const Raft& r, const float w[3], float m[3]) const;
    // Over her deck, or in her: `over` metres up at most.
    bool over_deck(const Raft& r, const float m[3], float side, float over) const;
    // WHERE SOMEBODY ON HER IS (messages.h, Place::on). False: there is no such vessel, or
    // that is no place on her.
    bool deck(uint32_t id, const float m[3], float w[3], float* yaw = nullptr) const;
    // Seconds stepped so far: where she is, is as of this.
    double stepped = 0.0;

    // A frame. Substeps itself at 1/60 s or less.
    void step(float dt);
    // A SHOVE this frame (a player walking or swimming into it), newtons,
    // world x and z. Cleared by the next step.
    void push(uint32_t id, const float force[2]);
    // The hull's wave-making drag at v along the bow, newtons (signed).
    static float wave_drag(const VesselDef& V, float v);
    // SOMEONE ON THE DECK this frame, kg at world point p: the hull floats
    // lower and leans towards them as much as the water under it says
    // (its waterplane's area and second moments). Cleared by the next step.
    void load(uint32_t id, const float p[3], float kg);
    // A LANDING on the deck: an impulse straight down, N s, at world point
    // p -- the hull heaves down and pitches and rolls about its middle, and
    // the springs bring it back. Returns the heave it was given, m/s down.
    float kick(uint32_t id, const float p[3], float impulse);
    // A blow (a creature's, decision 12): true if it sank it.
    bool damage(uint32_t id, float dmg);

    // What happened, drained by the caller.
    struct Ram { uint32_t id = 0; float speed = 0.0f, damage = 0.0f; float at[3] = {0, 0, 0}; };
    std::vector<Ram>& rams() { return rams_; }
    // A hull that fell into the water, and how fast: the last step's alone, so nobody need
    // drain it.
    struct Plunge { uint32_t id = 0; float speed = 0.0f; };
    const std::vector<Plunge>& plunges() const { return plunges_; }
    // A raft that began to sink with someone aboard: they are thrown off.
    std::vector<uint32_t>& thrown() { return thrown_; }
    // A raft that has gone under for good.
    struct Sunk { uint32_t id = 0; float pos[3] = {0, 0, 0}; };
    std::vector<Sunk>& sunk() { return sunk_; }

    // Its pose, and points on it.
    void rotation(const Raft& r, float q[4]) const;
    void to_world(const Raft& r, const float m[3], float w[3]) const;
    void seat(const Raft& r, float out[3]) const;
    // The HULL's box (the logs and the deck, not the mast) in model space.
    void hull_box(const Raft& r, float lo[3], float hi[3]) const;
    // The nearest raft whose hull a ray from `o` along unit `d` meets
    // within `maxd`: its id and the distance; 0 for none.
    uint32_t ray(const float o[3], const float d[3], float maxd, float& t) const;
    // IS A POINT IN A SHIP'S HOLD: inside a planked hull's lines (HolkasLines)
    // and under its sheer, so the sea is outside it. A raft has no hold.
    bool in_hold(const float p[3]) const;
    // How far a point is from a raft's hull box.
    float hull_distance(const Raft& r, const float p[3]) const;
    // Where to step off: the nearest DRY ground within `leave_m` of the
    // hull, with room to stand. False if there is none.
    bool step_off_point(const Raft& r, float out[3]) const;

    // THE SPEED MAP (VesselDef's speeds): what full sail times `share` makes
    // in a true wind of `wind` m/s from `from_deg` off the bow (0 ahead, 180
    // astern); 0 in the no-go zone. The weather's range sets what the
    // lightest air and a full gale are (set_wind_range, from WeatherSettings).
    static float sail_target(const VesselDef& V, float wind, float from_deg, float share);
    static void set_wind_range(float lo, float hi) { s_wind_lo = lo; s_wind_hi = hi; }
    // HER RESISTANCE along the bow at v (signed): what the sail and the oars
    // push with at the speed they make.
    static float resistance(const VesselDef& V, float v);
    // THE SPEED SHE SETTLES TO, fore and aft, in a wind of `wind` m/s coming
    // FROM `from_rad` off the bow (0 dead ahead, either side the same) with
    // `share` of the sail set: the speed map, or -- in the no-go zone, or
    // with the sail stowed -- what the windage drifts her at. Negative is
    // drifting astern. The gauge's polar ring is drawn from it.
    static float steady_speed(const VesselDef& V, float wind, float from_rad, float share);
    // THE SAIL AS A WING: lift and drag at `alpha_deg` of attack.
    static void sail_coef(const VesselDef& V, float alpha_deg, float& cl, float& cd);
    // TRIMMED: with the APPARENT wind `beta_deg` off the bow (0 dead ahead,
    // 180 astern), the sail angle from the centreline -- no less than
    // brace_deg, at most 90 (square across) -- that drives hardest. Returns
    // the drive along the bow over a running sail's (so 1 is dead astern;
    // <= 0 is a sail that cannot fill), with that angle and the sail's
    // normal force coefficient.
    static float sail_trim(const VesselDef& V, float beta_deg, float& delta_deg, float& cn);

    // Saved with the world (decision 13), types by id.
    bool save(const std::string& path, uint64_t field_id, std::string& err) const;
    bool load(const std::string& path, uint64_t field_id, std::string& err);

private:
    void step_one(Raft& r, float dt);
    void bring(Raft& r, float dt);
    void rests(Raft& r, float dt);
    int  count_aground(const Raft& r, float water_mid) const;

    static float s_wind_lo, s_wind_hi;
    const PieceTable* table_ = nullptr;
    WaterFn water_;
    WakeFn wake_;
    WindFn wind_;
    SolidFn solid_;
    GroundFn ground_;
    std::vector<Raft> rafts_;
    uint32_t next_id_ = 1;
    uint32_t aboard_ = 0;
    int  me_ = 1;
    bool copy_ = false;
    float dry_level_ = -1e30f;
    std::vector<Ram> rams_;
    std::vector<Plunge> plunges_;
    std::vector<uint32_t> thrown_;
    std::vector<Sunk> sunk_;
};

}  // namespace build
}  // namespace engine

#endif

// ---------------------------------------------------------------------------
// Felling: chopping trees down, and what is left afterwards.
//
// Standing trees within kColliderRadius of anybody get a static trunk
// capsule, so you walk round them rather than through. A chop is a ray from
// the eye; enough damage on one trunk (more for a thicker one) fells it.
// Felling marks the tree's layer-8 id as felled -- it stops standing -- and
// replaces it with a stump, static, drawn from the bottom of the same mesh,
// and a LOG, a Jolt rigid body drawn from the top of it, given a nudge away
// from the axe and left to gravity.
//
// What falls is a tree; what stays is a trunk. A tree the player cuts goes
// over on a HINGE at its stump, down its own lean, slowly at first and
// faster as it goes -- a free body turns about its centre of mass halfway
// up and throws its butt out sideways, which read as a kick. One knocked
// down by another tree is thrown instead, because a one-axis hinge will not
// go against a lean. Either way it keeps its crown all the way down -- that
// is what makes the fall read, and it is the tree's whole length that
// sweeps whatever it lands on -- and sheds it against the FIRST THING ITS
// CROWN MEETS, which is what branches do: the body is swapped for the
// bole's shape alone, and the crown becomes DEBRIS, a few clumps of
// branches and leaves that spill off the top, settle, lie there and fade
// out. Nothing permanent in the world is ever more than a trunk.
//
// While it is a whole tree it is two capsules, not one, and that is about
// MASS rather than shape: the bole is solid wood, and everything above it
// -- branches, twigs and leaves, mostly air -- carries
// `logs.crown_mass_share` of the body and no more.
//
// A trunk is firewood in waiting. Every piece of one carries health in the
// same currency the axe does (items.json `logs`): chop a whole log through
// and it breaks in two at `split_at`; chop a half through and it comes apart
// into `billets`, short rounds that E picks up as wood. A piece is drawn as a
// BAND of the species' own mesh (kTreePiece), so no new geometry exists
// anywhere -- one tree mesh, cut by its own heights.
//
// And a tree that falls on another hurts it, by the energy it carried where
// it struck: enough and the second tree comes down too, away from the blow,
// carrying its own momentum into whatever it lands on.
//
// Pieces and stumps persist. A save holds each of them, anchored to the same
// field id the dig edits are, so a log comes back where it came to rest and
// the tree it was never stands again. Debris is not saved: it is a moment,
// not a thing.
//
// NO GRAPHICS HERE (ADR-036): this is what a server runs, sixty steps a second
// (`step`, after each of the bodies'). It measures a tree by PropShapes, which
// come off the models that are drawn; what it throws and sounds like goes out
// through `Effects`, and what is to be drawn is asked for (`draw_list`).
// ---------------------------------------------------------------------------
#ifndef ENGINE_FELLING_H
#define ENGINE_FELLING_H

#include "engine/physics/heft.h"
#include "engine/player/items.h"
#include "engine/world/touched.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace worldgen { struct TreeInstance; }

namespace engine {

class GameWorld;
class PhysicsWorld;
struct PropShapes;
struct TreeGpuInstance;

class TreeFelling {
public:
    static constexpr float kReach = 3.2f;            // metres from the eye
    static constexpr float kColliderRadius = 40.0f;  // trunks near anybody
    // A clump of crown is done falling when it has been under kDebrisSlow for
    // kDebrisSlowFor, or after kDebrisAir whatever it is doing. Its body then
    // goes and it lies where it is: a light sphere on a slope rolls for ever,
    // and while one is rolling it keeps knocking the log awake.
    static constexpr float kDebrisSlow = 1.2f;       // m/s
    static constexpr float kDebrisSlowFor = 0.3f;
    static constexpr float kDebrisAir = 5.0f;
    // ... and a log has arrived once it has been under kRestSpeed for
    // kRestFor. Same reason: a bare trunk is a capsule, and it would creep
    // down any slope for ever.
    static constexpr float kRestSpeed = 0.35f;
    // What a landing has to be doing to raise dust, and how far apart two
    // of its contacts count as different places. Below the speed it is a
    // log settling, which raises none; nearer than that it is one impact
    // seen twice.
    static constexpr float kDustSpeed = 2.0f;    // m/s at the moving end
    static constexpr float kDustApart = 1.2f;    // metres
    // ...and what a landing has to be WORTH, in joules at the contact
    // (half m v squared on the piece's own mass), to tear more than dust
    // out of the ground. A round of firewood dropped is a few hundred
    // joules and raises dust; a bole coming down is tens of kilojoules and
    // throws turf. Energy rather than speed, because a three-tonne oak and
    // a billet arriving at the same speed are not the same event.
    static constexpr float kTurfJoules = 2000.0f;    // grass torn up
    static constexpr float kDirtJoules = 8000.0f;    // ...and soil with it
    // How long at rest before a piece may raise dust again, so a log
    // knocked about later is not silent for having landed once.
    static constexpr float kDustForget = 1.0f;       // seconds
    static constexpr float kRestFor = 0.5f;

    // What one swing did.
    enum ChopResult {
        kChopNothing = 0,   // nothing in reach
        kChopHit,           // a tree or a log took it and held
        kChopFelled,        // a standing tree came down
        kChopSplit,         // a whole log broke in two
        kChopBilleted,      // half a log came apart into firewood
        kChopTooHard        // the wood is harder than the axe (Blow::need_tier)
    };
    struct Blow {
        int      result = kChopNothing;
        uint32_t tree = 0;        // the layer-8 tree it belongs to
        bool     piece = false;   // a felled log, not a standing tree
        int      stage = 0;       // of the piece: 0 the whole bole, 1 a half
        int      hits = 0;        // chops in, and ...
        int      need = 0;        // ... chops the whole thing takes
        int      wood = 0;        // wood in the billets kChopBilleted made
        int      need_tier = 0;   // kChopTooHard: the least axe tier that bites
    };

    struct LogState;
    // All three outlive this. It does nothing until the shapes are in.
    void init(GameWorld* w, const PropShapes* s, PhysicsWorld* p) { world_ = w; shapes_ = s; physics_ = p; }
    // WHAT IT LOOKS AND SOUNDS LIKE, for whoever has eyes and ears: a burst of a
    // particle row (how many were thrown is the answer), a sound event
    // (docs/adr-020-audio.md) with its gain, and a standing tree shaking from
    // `time`. A server has none of them.
    struct Effects {
        std::function<int(const char* row, const float pos[3], const float dir[3], float radius, float size, int count)> burst;
        std::function<void(const char* id, const float pos[3], float gain)> sound;
        std::function<void(uint32_t tree, float time)> shake;
    };
    void set_effects(Effects e) { show_ = std::move(e); }
    // IN A COPY of somebody else's world all of it is raised from what is SEEN of the wood
    // (fall_on, and these), by the rules it is raised by where it happens: it is never sent.
    // The crown met the ground, and broke up, a clump of it at `at`; a half come apart into firewood; and the
    // standing trees told to be hurt since this was last asked, for whoever draws them to shake.
    void crown_down(const LogState& l);
    void crown_breaks(const float at[3], float r);
    void comes_apart(const LogState& l);
    std::vector<uint32_t> take_hurt() { std::vector<uint32_t> h; h.swap(hurt_); return h; }
    void shake(uint32_t tree, float time) const { if (show_.shake) show_.shake(tree, time); }
    // items.json's `logs` block. Without it LogTuning's own defaults stand.
    void set_tuning(const player::LogTuning& t) { tune_ = t; }
    const player::LogTuning& tuning() const { return tune_; }

    // Where every player is standing, for a tree to come down ON: their feet,
    // and the capsule physics walks them round in. Set every frame by
    // whoever has players; with none set nothing can hit them, which is
    // what a flying camera and a headless report want.
    struct Body { int player = 1; float feet[3] = {0, 0, 0}; float height = 1.7f, radius = 0.35f; };
    void set_players(const std::vector<Body>& all) { bodies_ = all; }
    void set_player(const float feet[3], float height, float radius);   // one, player 1
    void clear_player() { bodies_.clear(); }

    // A blow that landed on the player since the list was cleared. Felling
    // knows nothing about health -- main.cpp hands these to Survival, where
    // damage and death live. The arithmetic is a standing tree's exactly:
    // the mass the falling body met AT the point it touched, the closing
    // speed there, `impact_per_chop` joules to a chop of damage. So a crown
    // that would take a sapling down takes the woodcutter with it, and a
    // round of firewood rolling past is a graze or nothing at all.
    struct PlayerHit {
        int      player = 1;   // who
        uint32_t tree = 0;     // whose log it was
        int      stage = 0;    // 0 the whole bole, 1 a half, 2 a round
        float    speed = 0.0f, mass = 0.0f, energy = 0.0f, damage = 0.0f;
    };
    // ONE PER LOG AND PLAYER, added to as the blow bears down, exactly as `Impact`
    // is: the peak rule hands out a dozen small increments over a fall,
    // which is one event and not twelve. A caller that drains the list
    // every frame (the window loop, where it becomes health) therefore
    // gets that frame's share; one that reads it at the end (the test)
    // gets the whole blow.
    const std::vector<PlayerHit>& player_hits() const { return player_hits_; }
    void clear_player_hits() { player_hits_.clear(); }

    // ON A MACHINE THAT IS TOLD OF THE WOOD (docs/adr-036 decision 4), what comes down on
    // its player is worked out from how it was seen to move: `pos` and `rot` as it was
    // drawn `dt` seconds before `now`. By the same arithmetic, into player_hits().
    struct Falling;
    void fall_on(const std::vector<Falling>& all);

    // WHAT THE PLAYER HAS BUILT, as target segments (ADR-009 decision 12:
    // "Buildings are a FOURTH target in that same loop"). Felling knows
    // nothing about `engine/build` and must not: the caller hands it a
    // capsule and an id a frame, exactly as it hands over the player, and
    // gets back blows in the axe's own currency to spend on whatever a
    // piece's health is.
    //
    // IT IS THE PIECE'S OWN BOX, not a capsule the caller fitted. The
    // loop's test is segment against segment, so a capsule is derived
    // here -- the longest axis, the next longest as its radius -- and
    // then the contact point is GATED against the box itself. Without
    // the gate a 0.12 m wall is a cylinder a metre thick and a tree
    // falling a metre in front of one goes through it.
    struct BuildTarget {
        uint32_t id = 0;
        float c[3] = {0, 0, 0};    // world centre
        float h[3] = {0, 0, 0};    // half extents in the piece's own frame
        float cs = 1.0f, sn = 0.0f;   // its yaw, as Structures::Box carries it
    };
    void set_build_targets(const BuildTarget* t, size_t n) {
        build_targets_.assign(t, t + n);
    }
    void clear_build_targets() { build_targets_.clear(); }
    // A LOG, or a piece of one: `moving` from when it has left where it lay by more
    // than kStirred until physics has it still, and then its pose is only where it is
    // by now. Lying, it is where it came to lie: on a slope, or where the sea laps at
    // it, one wakes and settles again all day by a hand's breadth, which is nobody's
    // business. A round fading into wood is a picture and not among them.
    static constexpr float kStirred = 0.1f;      // metres, at its further end
    struct LogState {
        uint64_t key = 0;
        uint32_t tree = 0, model = 0;
        float    scale = 1.0f;
        int      stage = 0;
        bool     crowned = false, moving = false;
        int      held = 0;               // the player whose machine moves it, 0 the host's
        float    lo = 0.0f, hi = 0.0f, health = 0.0f;
        float    pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
    };

    struct Falling { LogState now; float pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1}, dt = 0.0f; };

    // Everything of a felled tree that is moving: a point and how far from it it
    // could touch something, crown and all. None and there is nothing to hand it.
    void moving(std::vector<std::array<float, 4> >& out) const;

    // ONE PER (log, piece), added to as the blow bears down: the same peak
    // rule, for the same reason, as `Impact` and `PlayerHit`.
    struct BuildHit {
        uint32_t id = 0;
        uint32_t tree = 0;
        int      stage = 0;
        float    speed = 0.0f, mass = 0.0f, energy = 0.0f, damage = 0.0f;
    };
    const std::vector<BuildHit>& build_hits() const { return build_hits_; }
    void clear_build_hits() { build_hits_.clear(); }

    // Keep trunk colliders round everybody (x, z). Every frame: it looks again
    // only when somebody has moved a few metres or a tree has gone.
    void stream(const std::vector<std::array<float, 2> >& round);
    // ONE STEP, straight after the bodies' own (PhysicsWorld::update_bodies):
    // read every piece's pose, shed the crown of a log that has tipped, age the
    // debris, let a falling trunk hurt what it lands on.
    void step(float dt);
    // The stumps, pieces and debris as they are to be DRAWN: between the
    // bodies' last two steps (PhysicsWorld::set_between).
    void draw_list(std::vector<TreeGpuInstance>& out) const;
    // ... and one at a time, for whoever has them from somebody else (server/picture.h):
    // the stumps, a log as `s` has it, and the crown of one that is about to lose it, in
    // the clumps it comes off as. `fade` 1 is all there.
    void look_stumps(std::vector<TreeGpuInstance>& out) const;
    bool look(const LogState& s, float fade, TreeGpuInstance& out) const;
    struct Clump {
        uint32_t tree = 0, model = 0;
        float    scale = 1.0f, lo = 0.0f, hi = 0.0f, r = 0.3f;
        float    pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};    // its middle
    };
    void crown_of(const LogState& s, std::vector<Clump>& out) const;
    static void look(const Clump& c, float fade, TreeGpuInstance& out);
    // Everything felled gone and every tree standing again: another world, or
    // a test's next go.
    void clear();

    // One swing from `eye` along `dir`, taking `damage` health off whatever
    // it meets -- items.json's tool.damage, of which the reference axe's
    // `logs.chop_damage` is one chop of a standing tree.
    // `tier` is the axe's material tier (items.json tool.tier): wood whose
    // species is harder takes nothing and the swing answers kChopTooHard,
    // standing tree or felled log alike. 0 gates nothing (tests).
    int chop(const float eye[3], const float dir[3], float time, float damage, Blow* out = nullptr,
             int tier = 0);
    // WOOD AS A SWING FINDS IT (the swing volume, engine/player/
    // swing_volume.h): every standing trunk -- ground to crown base, a
    // little generous for bark and flare -- and every whole log or half
    // within `radius` of `p`, as capsules. A round of firewood is not
    // among them: E picks it up, and a swing at a pile should reach past it.
    struct WoodShape {
        bool     piece = false;   // a felled log, not a standing tree
        uint64_t key = 0;         // the tree's id, or the piece's key
        float    a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
        float    r = 0.0f;
    };
    void wood_near(const float p[3], float radius, std::vector<WoodShape>& out) const;
    // One blow at ONE piece of wood a swing reached: chop's arithmetic,
    // without its ray. kChopNothing if it has gone.
    int chop_wood(const WoodShape& w, float time, float damage, Blow* out = nullptr, int tier = 0);
    // The least axe tier that cuts a species' wood (archetypes.json
    // `hardness`, 1 when it says nothing).
    int species_hardness(int species) const;
    // The axe it wants, if that is more than `tier`, or 0: what chop_wood will say.
    int too_hard(const WoodShape& w, int tier) const;
    // Would a swing meet wood -- a standing trunk or a log -- and how far
    // along the ray? Takes nothing off it (a punch asks this).
    bool wood_in_reach(const float eye[3], const float dir[3], float& dist) const;

    // E: the nearest round of firewood the ray meets within `reach`.
    struct Pick { uint64_t key = 0; int wood = 0; float dist = 0.0f; };
    bool aim_wood(const float eye[3], const float dir[3], float reach, Pick& out) const;
    // Take it: the wood it was worth, 0 if it has gone.
    int take_wood(uint64_t key);

    // --- as another machine is told of it (ADR-036 phase 3, server/things.h) ---
    // A TREE somebody has touched: the health off it while it stands, and once it
    // does not, its stump, which one torn out by the roots has not got.
    struct TreeState {
        uint32_t id = 0;
        float    damage = 0.0f;
        bool     felled = false, stump = false;
        uint32_t model = 0;
        float    scale = 1.0f, base[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
    };
    bool tree_state(uint32_t id, TreeState& out) const;      // false: untouched
    void put_tree(const TreeState& s);
    void touched_trees(std::vector<uint64_t>& ids) const;    // every one
    Touched& touched() { return touched_; }
    bool log_state(uint64_t key, LogState& out) const;
    // Every log here is told of. What there is of them to walk into is server/logs.h's.
    void set_told(bool told) { told_ = told; }
    void put_log(const LogState& s);
    void take_log(uint64_t key);
    void logs(std::vector<uint64_t>& keys) const;

    // --- whose it is to move (docs/adr-036 decision 1, server/logs.h) ---
    // A log as a thing to take hold of: a whole bole or a half, its crown off, not one
    // coming apart. False for any other.
    struct Solid {
        uint32_t body = 0;                      // 0: nothing of it to walk into here
        int      held = 0;
        float    pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
        float    a[3] = {0, 0, 0}, b[3] = {0, 0, 0}, r = 0.0f, mass = 0.0f;   // its ends
    };
    bool solid(uint64_t key, Solid& out) const;
    // The host's word on it. Held, its body only goes where `lead` sends it.
    void hold(uint64_t key, int player);
    // A body for one that is told of, led; and none.
    void embody(uint64_t key, bool on);
    // One that is led is to be there, `dt` from now; 0 it is put there.
    void lead(uint64_t key, const float pos[3], const float rot[4], float dt);
    // Where its body here has got to, for one that is told of.
    void is_at(uint64_t key, const float pos[3], const float rot[4]);
    // Physics' own again, or led again: from where it is, or from there, going so.
    void set_led(uint64_t key, bool on);
    void put_there(uint64_t key, const float pos[3], const float rot[4], const float vel[3], const float spin[3]);
    // IT IS DRAWN going on from there to where it is, over a moment: what two machines had
    // differently is not seen to jump. Further than kEaseMost it is.
    void ease(uint64_t key, const float pos[3], const float rot[4]);
    static constexpr float kEaseMost = 4.0f, kEaseTau = 0.15f;
    // ... and as drawn now. False if it has no body.
    bool drawn(uint64_t key, float pos[3], float rot[4]) const;
    void run_ease(float dt);

    // Persistence, next to the dig edits and with the same field id.
    bool save(const char* path, uint32_t field_id, std::string& error) const;
    bool load(const char* path, uint32_t field_id, std::string& error, bool& mismatch);

    // Diagnostics.
    size_t colliders() const { return colliders_.size(); }
    size_t felled() const { return stumps_.size(); }
    size_t pieces() const { return pieces_.size(); }
    size_t debris() const { return debris_.size(); }
    bool log_pose(uint32_t id, float pos[3], float rot[4], bool& active) const;
    // That tree's oldest surviving piece: what stage it is and its health.
    bool piece_state(uint32_t id, int& stage, float& health, float& max_health) const;
    // ... and how fast it is going, which is what "still moving" means.
    bool piece_motion(uint32_t id, float& lin, float& ang) const;
    // Damage a STANDING tree has taken, and the health it has.
    bool tree_damage(uint32_t id, float& taken, float& health) const;

    // A falling trunk landing on something, since the list was cleared: a
    // standing tree, or a log already on the ground. ONE PER PAIR, added to
    // as the blow bears down -- `damage` is what it has cost in all, and
    // `speed`, `mass` and `energy` are the hardest moment of it. Frame by
    // frame it is thirty entries of a health apiece, which is neither what
    // happened nor readable.
    struct Impact {
        uint32_t faller = 0;
        uint64_t struck = 0;       // a tree id, or a piece key if `piece`
        bool     piece = false;    // what it landed on was a felled log
        int      stage = 0;        // ... and which stage of one
        uint32_t tree = 0;         // ... and the tree that log came from
        float    speed = 0.0f;     // the CLOSING speed where it struck, m/s
        float    mass = 0.0f;      // the mass the blow met there (not the tree's)
        float    energy = 0.0f;    // joules it carried there
        float    damage = 0.0f;    // health it took off
        bool     felled = false;   // enough to bring the tree down ...
        bool     broke = false;    // ... or to break the log it landed on
    };
    const std::vector<Impact>& impacts() const { return impacts_; }
    void clear_impacts() { impacts_.clear(); }

    // Where the crown's clumps ended up, measured as each one stops: how far
    // it travelled from where it came off the tree, and how long it took.
    // A clump that rolls away down the hill is the thing this watches.
    struct DebrisStats {
        int   stopped = 0;
        float travel_sum = 0.0f, travel_max = 0.0f, stop_sum = 0.0f;
        float mean_travel() const { return stopped ? travel_sum / float(stopped) : 0.0f; }
        float mean_stop_s() const { return stopped ? stop_sum / float(stopped) : 0.0f; }
    };
    const DebrisStats& debris_stats() const { return debris_stats_; }
    void clear_debris_stats() { debris_stats_ = DebrisStats(); }

    // Wood to leave on the ground: a log chopped into rounds does not leave
    // the rounds, it leaves BUNDLES (ADR-009 decision 12b, engine/props/
    // drops.h) -- the same object a destroyed wooden wall will leave, so
    // wood looks like wood whatever it came out of. The rounds themselves
    // fade away over kBilletFade; these are where they were. Drained by the
    // caller each frame, as impacts() is: felling knows nothing about the
    // item table or the drop layer.
    struct Dropped {
        float pos[3] = {0, 0, 0};
        int   wood = 0;
    };
    // FRUIT out of a crown as it breaks up, where the species bears any. Whether
    // this tree does, and how much, is a roll of the tree's own id: felled twice, in
    // two sessions or on two machines, it is the same tree.
    struct Fruit {
        std::string item;
        int   count = 0;
        float pos[3] = {0, 0, 0}, vel[3] = {0, 0, 0};
    };
    const std::vector<Fruit>& fruit() const { return fruit_; }
    void clear_fruit() { fruit_.clear(); }
    int fruit_of(uint32_t tree, int species) const;
    const std::vector<Dropped>& dropped() const { return dropped_; }
    void clear_dropped() { dropped_.clear(); }
    // How long a round takes to go once it has become wood.
    static constexpr float kBilletFade = 0.7f;

    // Every felled tree as solid shapes, for the navmesh (ADR-007): its
    // stump, a short vertical cylinder, and every piece of its trunk as a
    // capsule where physics has it now, with whether it has come to rest.
    // Debris is left out: it is gone in seconds and not worth a rebuild.
    struct Shape {
        uint64_t id = 0;
        uint32_t tree = 0;      // the one it was
        bool capsule = false;
        float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
        float r = 0.0f;
        bool resting = true;
    };
    void shapes(std::vector<Shape>& out) const;
    // Base, height, trunk radius and the chops a tree needs, for a test that
    // wants one to fell.
    bool tree_info(uint32_t id, float base[3], float& height, float& trunk_r, int& hits) const;
    // Health taken off a standing tree so far.
    float tree_damage(uint32_t id) const { const auto it = damage_.find(id); return it == damage_.end() ? 0.0f : it->second; }
    // Fell a standing tree outright, toward `dir` (horizontal). For the
    // tests, which need a tree to go a particular way. `knocked` (the
    // default, --fell-chain's) throws it as a free body, as a tree struck by
    // another is; false CUTS it -- hinged at its stump, as the axe leaves
    // one -- which only goes reliably where `dir` is the tree's own lean.
    bool fell_toward(uint32_t id, const float dir[3], bool knocked = true);

    // A BLAST at c (ADR-015's breach, Zeus' bolt): every standing tree within
    // `uproot_r` (horizontally) is torn out WHOLE -- no stump, since the
    // ground it stood in is about to go -- and thrown up and out at up to
    // `speed` m/s, hardest at the middle, tumbling away from it; every one
    // out to `knock_r` is knocked over outward, a free body as a tree struck
    // by another is, and keeps its stump. Everything after that is the
    // ordinary felling: the crown comes off where it meets the ground, the
    // logs hurt what they land on (the player included), and they lie there
    // to be chopped into firewood.
    struct BlastResult { int uprooted = 0, knocked = 0; };
    BlastResult blast(const float c[3], float uproot_r, float knock_r, float speed);

    // WHAT FELLING THREW, counted by cause, for the tests. A pixel count
    // cannot see a soft cloud (ADR-014's lesson), and `--particle-burst`
    // proves the layer while saying nothing about whether felling USES it --
    // so the guard asserts on what this class asked the particle layer for.
    struct FxStats {
        int landing_bursts = 0, landing_dust = 0;   // a piece meeting the ground
        int crown_leaves = 0;                        // the crown breaking up
        int impact_bursts = 0, impact_chips = 0, impact_leaves = 0;   // tree on tree
        int roll_bursts = 0, roll_dust = 0, roll_grit = 0;   // a log rolling
        float roll_joules = 0.0f;                    // the energy that paid for them
        int firewood_rounds = 0, splinters = 0, bark_flakes = 0, sawdust = 0;   // a log into rounds
    };
    const FxStats& fx() const { return fx_; }
    // For --fell: set this tree's (0: any tree's) first piece ROLLING at `speed` m/s across
    // its own length, spinning to match, as a kick down a slope would.
    bool roll_piece(uint32_t id, float speed);
    void reset_fx() { fx_ = FxStats(); }

private:
    bool target(const float eye[3], const float dir[3], const worldgen::TreeInstance** tree,
                uint64_t* piece, float* dist) const;
    int chop_tree(const worldgen::TreeInstance& t, float time, float damage, Blow* out, int tier);
    int chop_piece(uint64_t key, float time, float damage, Blow* out, int tier);
    // One section of a felled trunk: the band [lo, hi] of the species' mesh,
    // in model metres, as a dynamic capsule. Stage 0 is the whole bole, 1 a
    // half of it, 2 a round of firewood.
    struct Piece {
        uint64_t key = 0;
        uint32_t tree = 0;
        uint32_t model = 0;
        float    scale = 1.0f;
        int      stage = 0;
        bool     crowned = false;       // still carrying the crown, mid-fall
        // As it is told of (LogState): on its way somewhere, or lying where it lay.
        bool     moving = false;
        float    lay_pos[3] = {0, 0, 0}, lay_rot[4] = {0, 0, 0, 1};
        float    lo = 0.0f, hi = 0.0f;  // model-local y
        float    ax_lo[2] = {0, 0}, ax_hi[2] = {0, 0};   // the trunk's axis there
        float    cap_lo = 0.0f, cap_hi = 0.0f;           // the end discs' scale
        float    r = 0.0f;              // capsule radius, world metres
        float    mass = 0.0f;           // kg of wood in it
        float    health = 0.0f, max_health = 0.0f;
        int      wood = 0;              // stage 2: what E gets for it
        float    pos[3] = {0, 0, 0};
        float    rot[4] = {0, 0, 0, 1};
        float    hit_time = -100.0f;
        float    age = 0.0f;
        float    slow_s = 0.0f;    // how long it has been creeping rather than moving
        // A round that has been turned into wood on the ground (ADR-009
        // decision 12b): it is no longer a thing to pick up, only the
        // sight of the log coming apart, and it goes in under a second.
        bool     fading = false;
        float    fade = 1.0f;
        // Where this piece has already thrown dust as it came down. A log
        // lands along its LENGTH, over a second or so and at several
        // places, so one puff at one point is not what a falling tree
        // looks like -- but a body at rest is in contact every frame, so
        // the points it has already used have to be remembered.
        static const int kDustMarks = 6;
        float    dust_at[kDustMarks][3] = {};
        int      dust_n = 0;
        // Rolling (roll_frame): the energy lost to the ground and not yet
        // spent on a burst, and how long before the next may go.
        float    roll_owed = 0.0f;
        float    roll_cool = 0.0f;
        float    ground_s = 1e9f;   // seconds since it last met the ground
        uint32_t body = 0;
        uint32_t hinge = 0;        // the stump it is still pivoting on, while it falls
        int      held = 0;         // LogState::held
        Heft     heft;             // ... and what it then weighs when it meets something
        // ease(): how much is left of it, its middle's way off and its turn.
        float    ease_k = 0.0f, ease_off[3] = {0, 0, 0}, ease_rot[4] = {0, 0, 0, 1};
        // What each thing it has met has already taken from it, as the
        // ENERGY of the hardest blow so far. A pair is not done after one
        // touch: a tree that brushes a neighbour at twenty degrees goes on
        // bearing down on it, and what snaps the trunk is the peak of that,
        // not the first contact. Only the INCREASE counts, so a log lying
        // against a trunk -- whose energy never rises -- cannot saw it down.
        // Tree ids and piece keys share the map; piece keys start above
        // every tree id, so the two can never collide.
        std::unordered_map<uint64_t, float> struck;
        // The tree whose fall brought this one down (kNoFaller: it was cut or
        // blasted), kept by every piece it breaks into. That tree has done
        // all it may to this one: a struck tree FALLS and no more, however
        // hard the blow. Not saved -- a fall is over long before a load.
        static const uint64_t kNoFaller = ~0ull;
        uint64_t felled_by = kNoFaller;
        // ...and what of that energy has not yet been PAID OUT as chips and
        // leaves (impacts_frame). A blow grows over a dozen frames, and a
        // burst on every frame of it would be a dozen thin sprays; owed and
        // spent a chop at a time it is two or three that each read.
        std::unordered_map<uint64_t, float> fx_owed;
    };
    // The crown, coming apart: a band of the mesh on a light sphere, which
    // falls, settles, lies there and fades. Never saved.
    struct Debris {
        uint32_t tree = 0, model = 0;
        float    scale = 1.0f;
        float    lo = 0.0f, hi = 0.0f;
        float    pos[3] = {0, 0, 0};
        float    rot[4] = {0, 0, 0, 1};
        float    age = 0.0f;       // since it came off the tree
        float    slow_s = 0.0f;    // ... and how long it has been barely moving
        float    still_s = 0.0f;   // ... and how long it has lain where it is
        float    fade = 1.0f;
        float    spawn[3] = {0, 0, 0};   // where it came off the tree
        uint32_t body = 0;         // 0 once it has come to rest: see update()
    };
    struct Stump {
        uint32_t id = 0, model = 0;
        float    scale = 1.0f;
        float    base[3] = {0, 0, 0};
        float    rot[4] = {0, 0, 0, 1};
        float    r = 0.0f, top = 0.0f;
        float    slope[2] = {0, 0};   // the ground's, for the flare (TreeField::ground_slope)
        uint32_t body = 0;
    };

    // `knocked`: hit by another falling tree rather than cut. A cut tree
    // goes over slowly on a hinge at its stump, down its own lean; a
    // knocked one is being shoved sideways, so it gets a free body and a
    // real kick -- which is what being hit by three tonnes of oak is.
    // `uprooted` (a blast): no stump, and the log runs from the root.
    // Returns the falling piece, or null.
    Piece* fell(uint32_t id, uint32_t model, float scale, const float base[3],
                const float stand_rot[4], const float away[3], bool knocked, bool uprooted = false);
    bool   crown_touched(const Piece& p) const;
    void   shed_crown(Piece& p);
    void   release_hinge(Piece& p);
    void   split(Piece& p, float time);
    int    billet(Piece& p, float time);
    void   impacts_frame();
    // A landing's dust: its count and size from the energy (felling.cpp).
    void   landing_dust(const float q[3], float joules, float spread);
    // A rolling log's trail: what it is LOSING, spent in bursts.
    void   roll_frame(Piece& p, float dt, const float lin[3], bool ground);
    // A round coming apart into firewood (billet): splinters, bark, sawdust.
    void   firewood_burst(const Piece& q, const float centre[3]);
    std::vector<BuildTarget> build_targets_;
    std::vector<BuildHit>    build_hits_;
    Piece* make_piece(const Piece& from, float lo, float hi, int stage, const float pos[3],
                      const float rot[4], const float vel[3], const float spin[3], bool asleep);
    void   piece_geometry(Piece& p) const;
    void   stump_body(Stump& s) const;
    void   lie(Piece& p, bool active) const;
    void   weigh(Piece& p) const;
    void   middle(const Piece& p, const float pos[3], const float rot[4], float out[3]) const;
    void   eased(const Piece& p, float pos[3], float rot[4]) const;
    int    hits_needed(float trunk_r) const;
    float  tree_health(float trunk_r) const { return float(hits_needed(trunk_r)) * tune_.chop_damage; }

    GameWorld*    world_ = nullptr;
    const PropShapes* shapes_ = nullptr;
    Effects       show_;
    PhysicsWorld* physics_ = nullptr;
    bool told_ = false;
    player::LogTuning tune_;
    std::unordered_map<uint32_t, uint32_t> colliders_;   // tree id -> body
    std::unordered_map<uint32_t, float>    collider_y_;  // the base each was built at
    std::unordered_map<uint32_t, float>    damage_;      // health off a standing tree: hurt_tree writes it
    float  hurt_tree(uint32_t id, float d) { touched_.note(id); return damage_[id] += d; }
    Touched touched_;                                    // trees, not logs
    std::unordered_map<uint64_t, Piece>    pieces_;
    struct Swung;
    struct Hit;
    // The line of it as it swings. False: it only leans.
    bool swung(const Piece& p, const float pos[3], const float rot[4], Swung& f) const;
    void hit_bodies(Piece& p, const std::function<bool(const float c[3], const float d[3], float r, Hit&)>& meets);
    void seen_on_ground(Piece& p, const Falling& g, float& fell);
    void impact_fx(Piece& p, float crown_r, uint64_t struck, const Hit& h, float added, const float* shake_c, float shake_r);
    void landed(Piece& p, const float q[3], float sp);
    int  rounds_of(float len) const;
    std::vector<uint32_t> hurt_;
    struct SeenFall {
        Piece p;
        Heft  heft;
        bool  seen = false;
        float gone = 0.0f;                 // frames since it was
        float fell = 0.0f;                 // m/s it has come down at
    };
    std::unordered_map<uint64_t, SeenFall> seen_;

    std::unordered_map<uint32_t, Stump>    stumps_;
    std::vector<Debris>                    debris_;
    DebrisStats                            debris_stats_;
    std::vector<Dropped>                   dropped_;
    std::vector<Fruit>                     fruit_;
    void bear(const Piece& p);             // its crown is coming off: what it bore
    std::vector<Impact>                    impacts_;
    std::vector<PlayerHit>                 player_hits_;
    FxStats                                fx_;
    std::vector<Body>                      bodies_;
    // Above every tree id, so a piece's Shape key can never be a stump's.
    uint64_t next_piece_ = 0x100000000ull;
    unsigned long long field_version_ = 0;
    std::vector<std::array<float, 2> > round_;   // who the colliders were last kept round
    bool ready() const;
    int  burst(const char* row, const float pos[3], const float dir[3], float radius, float size = 1.0f, int count = 0) const {
        return show_.burst ? show_.burst(row, pos, dir, radius, size, count) : 0;
    }
};

}  // namespace engine

#endif  // ENGINE_FELLING_H

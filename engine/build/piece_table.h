// ---------------------------------------------------------------------------
// What a construction piece IS: game/data/pieces.json, read at startup.
// (docs/adr-009-materials-recipes-construction.md, decisions 1b and 10.)
//
// SIZES ARE PARAMETERS, NOT TWELVE AUTHORED MESHES. The wall set alone is
// 1x1, 1x2, 2x1 and 2x2 -- width x height, so 1x2 is a metre wide and two
// tall; for floors and roofs the pair reads width x depth. Four sizes times
// wall, floor and roof is twelve rows before a second material exists, and
// twelve hand-built meshes is how a piece table becomes unmaintainable. So
// a piece is a SHAPE and its numbers, and the mesh, the collision hull and
// the SNAP POINTS are all derived from them -- a 3x1 wall is one more row
// and no code, and a snap point can never be out of step with the geometry
// it sits on because nobody typed it twice.
//
// `kind` is a closed vocabulary, as a particle kind is: wall, floor,
// roof_45, post, beam. A STATION is not a kind -- it is any piece with a
// `station` block, which is what lets a workbench be an ordinary piece that
// happens to permit building round it.
//
// EVERY KIND READS ITS NUMBERS THE SAME WAY: w across, h up, thickness
// deep, except a floor and a roof, whose h is DEPTH because they lie
// down. A post and a beam used to be the exception -- a post was square
// from `thickness` and ignored its `w`, a beam was `thickness` tall and
// ignored its `h` -- so two of the three numbers in those rows were a
// lie. A POST STANDS (h up) AND A BEAM LIES (w along), and that, with
// their sockets, is the whole difference between them.
//
// The 1 m pieces are called PANELS and the 2 m ones WALLS. That is `name`
// and `category` and nothing in the engine depends on it: they are used for
// different work (one is trim and detail, the other is a room), and a
// purely presentational split belongs in the data.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_PIECE_TABLE_H
#define ENGINE_BUILD_PIECE_TABLE_H

#include <cstdint>
#include <string>
#include <vector>

namespace engine {
namespace build {

// CAMPFIRE is the first kind that is not a box to the EYE. Everything the
// layer derives from the box -- the lightmap's six faces, the collision
// hull, the snap points, the GI box -- still comes from its box, which is
// the fire's footprint; what is DRAWN is a ring of stones, a teepee of logs
// and a bed of embers, built from the same numbers (`draw_verts`). A second
// shape that wants this is the moment to make it a general "model" kind.
// A STAIR IS LAST, and the order is not cosmetic: the kind rides in the
// draw's packed `look` word in its low three bits (build_renderer.cpp), so
// adding one in the middle would renumber every piece's grain.
// The four after it -- a GABLE and three roof pieces -- are appended for the
// same reason, and the draw does not see their numbers at all: it is told
// a LOOK (build_renderer.cpp's `look_kind`), where a cap and both corners
// are roofs and a gable is a kind of its own in the eighth slot.
// A RAFT is last of all (ADR-023): a piece TYPE for the menu, the recipe,
// the ghost and the draw, and a VESSEL once placed -- engine/build/raft.h
// owns it, not Structures, because everything Structures hangs off a
// placement assumes the piece never moves.
enum class PieceKind { Wall, Floor, Roof45, Post, Beam, Campfire, Stair,
                       Gable, RoofCap, RoofHip, RoofValley, Spit, Rack, Raft,
                       // A BLOCK OF ASHLAR (ADR-028): w across, h up, thickness deep, a
                       // solid box to everything but the eye, which is drawn dressed
                       // stones in half-metre courses (build_block).
                       Block,
                       // A CHEST: w long, h to the top of its lid, thickness deep, drawn in
                       // planks (build_chest).
                       Chest,
                       // A WORKBENCH and A BED: w across, h up, thickness deep (a bed's
                       // length), a box to all but the eye (furniture.h).
                       Bench, Bed,
                       // AN OLIVE PRESS, as they are: w along its beam.
                       Press };

// HOW A RAFT SAILS (pieces.json `vessel`, ADR-023). Every speed is data,
// because they get tuned in play. Forces in newtons, speeds in m/s, the
// model's +z is the bow and -x the STARBOARD side (the view is right-handed:
// facing +z, screen right is -x).
// Where a raft's mast is stepped, along its length from the middle: the
// rig turns about the vertical through it.
static constexpr float kRaftMastZ = 0.35f;

// WHAT HULL A VESSEL IS (pieces.json shape.kind): a raft's logs, or a
// planked ship's lines -- the HOLKAS, a Greek merchantman about ten metres
// long and three across (HolkasLines below). Both are PieceKind::Raft to
// everything that asks "is this a vessel": the menu, the ghost, the vessel
// layer (engine/build/raft.h), the save. The form says how it is drawn,
// what it collides as, and where its mast is stepped.
enum class VesselForm { Raft, Holkas };

struct VesselDef {
    VesselForm form = VesselForm::Raft;
    float mast_z = kRaftMastZ;    // where the mast is stepped, along the length (derived)
    float mass_kg = 1000.0f;      // with the water it drags along (added mass)
    float draft_m = 0.16f;        // the hull's bottom under the waterline (the origin)
    float seat[3] = {0.0f, 0.2f, -0.95f};   // the passenger's feet, model space
    // The four sail levels as shares of the sail's area: stowed, reefed,
    // half, full. Stowed must be 0 -- the paddle steps are the stowed sail.
    float sail_levels[4] = {0.0f, 1.0f / 3.0f, 2.0f / 3.0f, 1.0f};
    // THE SPEEDS SHE MAKES ARE DESIGNED, NOT SOLVED (the speed map, raft.cpp
    // sail_target). Full sail on her best point of sail makes sail_min_speed
    // in the lightest air the weather blows (WeatherSettings::wind_min) and
    // sail_max_speed in a full gale (wind_max), rising as the wind's share of
    // that range to the power wind_curve (under 1: a breeze is worth most of
    // a gale). Off her best point it is scaled by the POINT OF SAIL: nothing
    // within no_go_deg of the true wind, sail_floor of the best just outside
    // it, the best at best_deg, run_share of the way from the floor to the
    // best dead before the wind. A sail level of `share` takes
    // share_floor + (1 - share_floor) x share of it. The oars make
    // paddle_speed ahead and paddle_back_speed astern.
    //
    // THE FORCES ONLY SAY HOW SHE GETS THERE: the sail and the oars push with
    // exactly what her own resistance (drag_fwd, drag_lin, wave_drag) asks at
    // the speed they make, so she reaches it, carries her way and slows as her
    // mass and that resistance say -- and the speed itself is the number here.
    // A sail is always worth more than the oars outside the no-go zone when
    // sail_min_speed x sail_floor beats paddle_speed: the loader checks it.
    float sail_min_speed = 2.0f;
    float sail_max_speed = 3.0f;
    float wind_curve = 0.5f;
    float no_go_deg = 50.0f;
    float best_deg = 115.0f;
    float sail_floor = 0.8f;
    float run_share = 0.6f;
    float share_floor = 0.4f;
    float paddle_speed = 1.5f;
    float paddle_back_speed = 1.0f;
    // THE SAIL AS A WING (the third pass): a square sail BRACED round to
    // the wind -- the yard turned as far as `brace_deg` from the centreline
    // at the sharpest, square across when running -- trimmed to whatever
    // angle drives hardest. Lift rises to `lift_max` at `stall_deg` of
    // attack and falls away past it; drag runs from `drag_min` to `drag_flat`
    // (a flat plate square to the wind, which is running). A wind within
    // about brace_deg of the bow cannot fill it at all: that is the dead
    // zone, and it comes out of the trim rather than being a number.
    float brace_deg = 45.0f;
    float lift_max = 0.9f;
    float stall_deg = 18.0f;
    float drag_min = 0.06f;
    float drag_flat = 1.3f;
    float brace_tau = 1.0f;       // seconds for the yard to be hauled round to a new trim
    float fill_wind = 8.0f;       // m/s of apparent wind that fills the sail out taut
    // Derived (not data): the APPARENT wind's dead zone, brace_deg.
    float dead_deg = 45.0f;
    float windage = 0.6f;          // N per (m/s)^2: the hull and the passenger, whenever the sail is not driving her
    float drag_fwd = 70.0f;       // N per (m/s)^2, fore and aft
    float drag_side = 240.0f;     // ... and abeam: the logs resist sliding sideways
    float drag_lin = 25.0f;       // N per m/s, both ways, so it comes to a stop
    // WAVE-MAKING: past its HULL SPEED a displacement hull climbs its own bow
    // wave and its drag rises steeply -- wave_drag newtons at hull speed,
    // times (v / hull speed)^8 -- so speed stops following the wind. Hull
    // speed is hull_fr x sqrt(g x the hull's length): 0.4-0.45 for a raft
    // or a barge, more for a long fine hull, which is how a better ship
    // goes faster in the same wind.
    float hull_fr = 0.45f;
    float wave_drag = 25.0f;
    float hull_speed = 2.44f;     // derived (not data): hull_fr sqrt(g L)
    float max_speed = 6.0f;
    float turn_still = 0.18f;     // rad/s of turn sculling in still water
    float turn_per_ms = 0.30f;    // ... and more per m/s of way on her
    float turn_max = 0.7f;
    float turn_tau = 0.5f;        // seconds for the turn to answer the tiller
    float heave_hz = 0.8f;         // how fast it follows the water's height ...
    float tilt_hz = 0.7f;         // ... and its slope
    float max_tilt_deg = 22.0f;   // pitch and roll are CLAMPED: it never capsizes
    float ram_safe_ms = 1.3f;     // closing on land slower than this costs nothing
    float ram_damage = 40.0f;     // health a m/s over it
    float ram_cooldown_s = 0.6f;
    float sink_s = 2.5f;          // settling under at zero health
    float min_depth_m = 0.5f;     // water under the hull to be placed
    float leave_m = 5.0f;         // how far off the hull dry ground may be to step onto
    float board_m = 3.2f;         // reach from the hand to the hull to board it
    // PUSHED (a player walking or swimming into it): up to push_n newtons,
    // easing off as the raft reaches push_speed. An EMPTY raft's way dies
    // away over moored_tau_s, so a shove glides it a few metres and it
    // holds its place again. GROUNDED it rubs: ground_friction x g, times
    // the share of the hull aground, takes its speed away.
    float push_n = 800.0f;
    float push_speed = 1.5f;
    float moored_tau_s = 3.0f;
    float ground_friction = 0.3f;
    // HOW HARD IT PRESSES THE WATER (ADR-026's wakes): the head, per metre of
    // draft, its hull's wake source presses with -- negative takes the wakes'
    // own `hull_pressure` -- and how much white water its run stirs in. A
    // raft is a raft-shaped pressure; a ship's is a chain along her waterline.
    float wake_pressure = -1.0f;
    float wake_stir = 1.0f;
    // HOW MUCH OF THE WAKES SHE RIDES: the share of the wake field her own
    // heave and trim read (Rafts::set_wake). A raft bobs on every ring, 1; a
    // long hull averages them, and would otherwise squat in her own trough
    // and trim to her own bow wave, as a linear wake makes them.
    float wake_ride = 1.0f;
    // HOW MUCH WATER HER BOW THROWS when it drives into a wave (bow_spray.h):
    // a share of what the impact asks. 0 throws none.
    float bow_spray = 1.0f;
    // LAUNCHED, she falls in from this far over the water (her keel's height
    // over it): the splash, the rings and the bob. 0 sets her down on it.
    float drop_m = 1.0f;
    // WHAT SHE SOUNDS LIKE going through the water: a placed loop of audio.json's (none:
    // silent), and how loud she is beside another.
    std::string sound;
    float sound_gain = 1.0f;
    // HER PLAN ON THE SAILING GAUGE: an icon of map.json's `icons`, bow up,
    // filling its square (the gauge gives it the hull's own proportions).
    std::string gauge_icon = "vessel_raft";
};

// ---------------------------------------------------------------------------
// THE HOLKAS'S LINES: one description of the hull that the mesh, the
// colliders, the ramming points and the boarding box all read, so what is
// drawn, what is stood on and what runs aground cannot drift apart.
//
// Model space as every vessel's: +z the bow, x across (-x starboard), y up,
// the origin the waterline's middle. `s` runs -1 at the sternpost to +1 at
// the stem; a section is swept by `t`, 0 at the keel to 1 at the sheer.
// The form is a round-bilged, full-bodied merchantman -- the Kyrenia ship's
// kind -- with a sheer that rises to both ends, more at the stern, a stem
// that stands a little proud of the sheer and a sternpost that curls up and
// forward. Every length is a share of the row's `h` (the length overall)
// and `w` (the beam), so a longer or beamier row is the same ship drawn
// bigger.
// ---------------------------------------------------------------------------
struct HolkasLines {
    float L = 10.0f, B = 3.0f;
    float z_stern = -4.35f, z_bow = 4.45f;   // the hull's ends, where the posts stand
    float draft = 1.0f;          // the keel under the waterline, amidships
    float freeboard = 0.95f;     // the sheer over the waterline, amidships
    float floor_y = 0.2f;        // the hold's floorboards
    float deck_y = 0.55f;        // the half-decks fore and aft
    float z_aft_deck = -2.55f;   // the stern deck reaches forward to here
    float z_fore_deck = 2.95f;   // ... and the foredeck back to here
    float plank = 0.055f;        // the planking's thickness
    float mast_z = 0.55f;        // the mast's step, just forward of amidships
    explicit HolkasLines(float w = 3.0f, float h = 10.0f);
    float s_of(float z) const { return z >= 0.0f ? z / z_bow : z / -z_stern; }
    float z_of(float s) const { return s >= 0.0f ? s * z_bow : -s * z_stern; }
    float half_breadth(float s) const;   // the plan at the sheer, metres
    float sheer(float s) const;          // the gunwale's height over the waterline
    float keel(float s) const;           // the keel's depth UNDER the waterline (positive down)
    float shape(float s, float t) const; // the section: x over half_breadth, 0 keel .. 1 sheer
    // A point of the OUTER skin at (s, t) on `side` (+1 port, -1 starboard).
    void point(float s, float t, float side, float out[3]) const;
    // The half breadth INSIDE the planking at height y and station z.
    float inner_half_breadth(float z, float y) const;
    // The section's girth amidships, keel to sheer: what a strake's width is
    // measured against (they taper towards the ends, as real strakes do).
    float girth() const;
};

// A HULL'S COLLIDER BOX, in model space: a centre, half extents, and a turn
// about the vertical. A ship's deck, floor and bulwarks are several of these
// (PieceDef::vessel_boxes); a raft's is its one hull box.
struct VesselBox {
    float c[3] = {0, 0, 0};
    float h[3] = {0, 0, 0};
    float yaw = 0.0f;
};

// ---------------------------------------------------------------------------
// THE PIECES THAT ARE NOT A BOX TO THE LIGHT. A gable is a triangle and a
// hip is two triangles meeting on a diagonal; the light knows oriented boxes
// and nothing else (build_gi.h), and one box round a triangle fills half its
// area with wood that is not there. So such a piece reports PARTS: boxes of
// its own, each with its own yaw and pitch inside the piece's frame. A cap
// is two plates exactly; a triangle is a staircase of strips.
//
// A STAIRCASE IS EITHER HOLED OR PROUD, and which one is a choice. Strips
// cut at their MIDDLE height keep the area exact and leave a sliver open at
// every step; cut at their WORST they cover everything and stand a sliver
// proud. A gable's top edge is under a roof plate whose vertical thickness
// is more than half a gable strip's step, so the middle is safe there and
// exact. A HIP or a VALLEY has no such cover -- the holes would be sky
// through a roof -- so its strips are conservative and stand proud on the
// OTHER plane's side of the diagonal: above the roof outside a hip, below it
// in the attic under a valley, never an opening.
struct GiPart {
    float c[3] = {0, 0, 0};       // centre, model space
    float h[3] = {0, 0, 0};       // half extents in the part's own frame
    float cy = 1.0f, sy = 0.0f;   // the part's x axis in the model, (cy, 0, sy)
    float cp = 1.0f, sp = 0.0f;   // and its pitch, as the piece's own gi_cp / gi_sp
};
static constexpr int kMaxGiParts = 8;
// A gable's strips (8: a step of an eighth of its run, so the sliver a
// middle-cut strip leaves under the top edge is h / 16 -- 12.5 cm at 45
// degrees against a roof plate 17 cm thick vertically), and a corner's per
// triangle (4, so 8 in all).
static constexpr int kGableStrips = 8;
static constexpr int kCornerStrips = 4;
// A GABLE'S BEAM, along its sloping top: drawn only, like a wall's rails.
// Its top is the top edge, so a roof's plate meets it; its depth is
// measured square to the slope and it stands proud of both faces, which is
// what lets it read as a timber laid on the wall rather than a painted edge.
static constexpr float kGableBeamDeep = 0.14f;
static constexpr float kGableBeamProud = 0.03f;
static constexpr float kMatGableBeam = -4.0f;

// WHERE TWO PIECES MAY BE JOINED: a bare POINT, and nothing else.
//
// A socket used to carry a normal, a tangent, half the length of its own
// edge and a KIND, with a short symmetric table saying which kinds mate.
// All of that existed to answer one question -- WHICH WAY SHOULD THE
// GHOST TURN -- and the answer was never worth its price. A pose
// inferred from two mating faces is ambiguous (a ridge offers both the
// plate that carries on up the slope and the one turned half round
// against it), so R had to exist to step through the ambiguity, and R is
// what made the whole thing unlearnable: "snapping appears to now be
// overly complicated and hard to easily and consistently place common
// build items contiguously".
//
// SNAPPING MOVES THE GHOST AND NEVER TURNS IT (decision 9c, which is
// Valheim's rule). With no pose to infer, a socket needs no frame; with
// no frame there is nothing for a kind to protect, so any point may meet
// any point. What comes of it is decided by the two things the player
// can see: where they are pointing, and which way they have already
// turned the wheel.
//
// THE SKELETON IS ZERO-THICKNESS. A piece has thickness to the eye and
// to physics and none at all to construction: along any axis the piece
// is under a metre through, its points collapse to the MIDDLE of that
// axis. So a wall is its mid-thickness plane, a floor is the plane
// halfway through its slab, and a post and a beam are their centrelines
// -- centrally in their models, which is what makes a beam lie half
// sunk into the post it crosses rather than perched on top of it. (A
// roof is the exception worth naming: its lattice is laid out in PLAN
// and lifted onto the PLATE, so a roof's points are on its upper face.)
//
// Two consequences, both wanted. A storey is exactly 2.00 m foot to
// foot rather than 2.12, because a floor slab contributes nothing to
// it, and every join lands on a whole metre. And pieces INTERPENETRATE
// by half a thickness wherever they meet -- a wall standing on a floor
// is set 6 cm into the slab. That is the trade the lattice is bought
// with: a shape made to cover the join is cheaper than a lattice that
// has to know about thickness, and placement refuses no overlap at all.
//
// AND IT IS A 1 m LATTICE. Along any extent of a whole metre or more the
// points run every metre, both ends included; any extent under a metre
// collapses to the origin. A 2 x 2 floor therefore has NINE points (four
// corners, four edge middles, one centre), a 2 m beam three along its
// line, and a 1 m panel just its two ends. That last is not an accident
// of the arithmetic but the point of it: the spans are n = round(extent),
// so a 1 m edge is ONE span and grows no midpoint -- and a midpoint on a
// 1 m piece is exactly what used to give a panel a third slot straddling
// both halves of a 2 m wall, the easiest of the three to point at and
// the one that tiles with nothing.
struct SnapPoint {
    float p[3] = {0, 0, 0};
};

// A station's reach (ADR-009 decision 10): a piece with one of these lets
// things be built within `radius_m` of it.
struct StationDef {
    bool  is = false;
    std::string name;          // what a recipe's `station` names
    int   level = 1;
    float radius_m = 50.0f;
    // Used only under cover (engine/build/cover.h). USED, never "built
    // near": the walls and roof that cover a workbench need one in reach.
    bool  needs_cover = false;
};

// What stands BESIDE a station and lets more be made there (pieces.json
// `upgrades`): each kind of one within `within_m` adds its `levels`, once.
struct UpgradeDef {
    std::string station;               // empty: it upgrades nothing
    int   levels = 1;
    float within_m = 4.0f;
};

// What counts as covered, and what rain does to a fire that is not
// (pieces.json `cover`; the measurement is engine/build/cover.h's).
struct CoverRule {
    float reach_m = 20.0f;   // how far off a wall or a roof still counts
    float walls = 0.7f;      // the share of the horizon that must be closed
    float rock_m = 5.0f;     // how near terrain must be to count as a wall
    float douse_s = 15.0f;   // seconds of play full rain takes to put a fire out
};

// THE FINE CASCADE'S PITCH, as the occluder rule above measures against.
// It must equal NearField::kCasCell, and renderer.cpp static_asserts that
// where both headers are visible -- worldgen and the build layer do not
// include the renderer, and a number copied without a check is the gotcha
// this file's own history is made of.
static constexpr float kGiPitch = 0.5f;
// TWO CELLS OF AREA. One cell is a single probe's worth of information:
// the trilinear fetch blends a blocked probe with seven unblocked ones and
// washes it out to an eighth. Two is the least that can survive that, and
// saying it in cells rather than in metres is what makes the rule follow
// the pitch. It lands at 0.5 m^2, which puts a table's 1 m^2 comfortably
// in and a chair's 0.25 comfortably out -- the calibration decision 1
// asks for, with the line between the two rather than on either.
static constexpr int   kGiOccludeCells = 2;
static constexpr float kGiOccludeArea = float(kGiOccludeCells) * kGiPitch * kGiPitch;

// ---------------------------------------------------------------------------
// THE LIGHTMAP (docs/adr-012, phase 0): a texel grid per piece FACE, in the
// piece's own UV space.
//
// A FACE IS A QUAD OF THE MESH, and that is the whole of the derivation.
// Every kind in the table is built from six quads -- `add_box` emits six,
// and the roof's own `quad()` is called six times -- each a ring of four
// vertices v0 v1 v2 v3 with u running v0 -> v1 and v along v0 -> v3. So the
// faces, their metric extents and their UV space all come out of the SAME
// numbers the mesh does, and a new row in pieces.json gets a lightmap with
// no art and nothing typed twice. That is ADR-009 decision 1b, and it is
// what the snap lattice and the collision hull already obey.
//
// A face's texel counts are ceil(extent / kLightmapTexel), never under one:
// a 12 cm wall edge is one texel across, which is right -- it is 12 cm of
// wood -- and a face too big to tile at this density is REFUSED by the
// loader rather than clamped. A silent cap in this layer has been wrong
// three times out of three (ADR-010 decision 12).
//
// The six rects are shelf-packed into ONE TILE per piece TYPE, so every
// instance of a type has the same internal layout and the atlas allocator
// only ever hands out a tile ORIGIN. They are separated by one texel, not
// surrounded by one: a shared gutter halves what the thin faces cost (a
// 2 x 2 wall's four edges are 8 x 1 each, so a border all round them is
// three quarters gutter), and the mapping below never samples outside a
// face's own texels anyway -- the separation is there for a wider filter
// and for phase 1's dilation, not for bilinear.
//
// THE MAPPING IS CLAMPED-CENTRE: u = 0 lands on the centre of the first
// texel and u = 1 on the centre of the last, so a bilinear fetch mixes only
// texels belonging to this face, at any size, with no dilation pass and no
// dependence on what is in the gutter. A one-texel face is constant over
// its whole face, which is what one texel means.
static constexpr float kLightmapTexel = 0.125f;
// ...and a BLOCK of masonry's (PieceDef::lm_texel says why).
static constexpr float kBlockTexel = 0.25f;
// The most texels a single face may be asked for along one axis -- 64 m at
// the density above, which is far past anything a piece is. The loader
// refuses a row over it; it is not a clamp.
static constexpr int kMaxFaceTexels = 256;
// The most quads a piece's mesh may have. Six is what every kind emits, and
// the point of the number is that a kind which grew a seventh would be
// caught here rather than losing a face in silence.
static constexpr int kMaxFaces = 6;

// ---------------------------------------------------------------------------
// THE RAILS ON A WALL'S INSIDE. Two braces laid across the planking, one
// near the foot and one near the head, standing proud of the face: what
// tells a wall's two sides apart now that both of them are planked the
// same way up.
//
// THE HEIGHT IS AN INSET FROM EACH END, NOT A SHARE OF THE WALL, and that
// is the whole of why they line up: every wall stands on the same
// whole-metre lattice, so a 1 m panel's lower rail and a 2 m wall's lower
// rail are at the same height above the floor and a run of mixed pieces
// reads as ONE rail across the lot. A share of the height would put every
// size at its own level. It is the studs' own argument -- half a metre
// apart ANCHORED AT x = 0, so a stud lands on each edge whatever the piece
// is -- turned on its side.
//
// They are DRAWN only (`draw_verts`): the hull, the snap lattice, the GI
// box and the lightmap's six faces all stay the box, exactly as a thatched
// roof's straw and a campfire's logs do.
static constexpr float kBraceRise = 0.22f;    // the rail's middle, from the end
static constexpr float kBraceDeep = 0.15f;    // how tall the rail is
static constexpr float kBraceProud = 0.045f;  // how far it stands off the face
static constexpr float kBraceBite = 0.01f;    // and how far it sinks IN, so no
                                              // two faces are coplanar
// WHAT A BRACE'S VERTICES SAY THEY ARE MADE OF. The positive `mat` values
// are the campfire's and the thatch's, and both of those leave the
// ordinary grain path for a look of their own; a rail is wood like the
// wall under it and wants that path, only with its grain ALONG itself and
// without the sheathing's studs painted over it. Negative is what says so
// in one compare and leaves `i.mat > 0.5f` and `straw_cut` untouched.
static constexpr float kMatBrace = -1.0f;

// ---------------------------------------------------------------------------
// A STAIR. Three shapes from one set of numbers, which is the whole of how
// this layer answers "simple for the light, detailed for the eye":
//
//   the PLATE   -- a pitched slab, a roof's own geometry (`d.verts`): six
//                  quads, so it is the lightmap's six faces and the GI's
//                  oriented box, and the light sees a ramp.
//   the STEPS   -- a box per step over that plate (`d.collide_verts`):
//                  what PHYSICS and the NAVMESH get, so a foot lands on a
//                  tread rather than hovering half a riser over it.
//   the JOINERY -- treads with a nosing, risers set back under it and a
//                  stringer down each side (`d.draw_verts`): what is seen.
//
// WHY THE STEPS AND NOT THE RAMP FOR COLLISION, which was the open
// question. Both of the engine's walkers are built for steps and neither
// is comfortable with this ramp: Jolt's `CharacterVirtual::ExtendedUpdate`
// has `mWalkStairsStepUp` at 0.4 m and sticks to the floor on the way
// down, and Recast's `rcFilterLowHangingWalkableObstacles` exists to flow
// a walkable region up a stairway. Against that, `rcMarkWalkableTriangles`
// is called at 45 degrees here and tests `norm.y > cos(45)` STRICTLY -- so
// a 2 m climb over a 2 m run, which is exactly 45, would not be walkable
// at all as a ramp, and raising that limit would also hand every 45 degree
// ROOF to the navmesh. A tread is flat and that question never arises.
//
// The number of steps is derived: `shape.step_rise` is the riser height a
// row asks for and the count is the climb over it, rounded, so a stair's
// going and rise come out of its size as everything else here does.
static constexpr float kStairRisePerStep = 0.2f;   // the default `step_rise`
static constexpr int   kMaxSteps = 32;             // refused past this, never clamped
static constexpr float kStairNosing = 0.03f;       // how far a tread overhangs its riser
static constexpr float kStairTread = 0.06f;        // the tread board's own thickness
static constexpr float kStairRiserT = 0.04f;       // and the riser board's
static constexpr float kStairString = 0.09f;       // the carriage board down each side,
static constexpr float kStairProud = 0.01f;        // how far it stands off the plate
static constexpr float kStairHang = 0.06f;         // and how far below the soffit it runs
// A tread and a riser are BOARDS LAID ACROSS the stair, so their grain
// runs across it and they wear the boards scan; a stringer is a stick
// running up the slope and wears the timber one. Negative for the reason
// kMatBrace is: they stay on the ordinary grain and scan path.
static constexpr float kMatStep = -2.0f;
static constexpr float kMatString = -3.0f;

// One face's rect inside its type's tile: the origin in texels, and how
// many texels it is. Derived; nothing in the data names a face.
struct Face {
    float o[2] = {0, 0};
    int   n[2] = {1, 1};
};

struct PieceDef {
    std::string id;
    std::string name;
    std::string category;      // "building/walls", ... the build menu's grouping
    PieceKind kind = PieceKind::Wall;
    float w = 1.0f, h = 1.0f;  // metres: width x height (wall) or width x depth (floor, roof)
    // A ROOF'S RISE over its depth, 0 meaning "the same as the depth",
    // which is the 45 degrees the kind is named for. A 2 x 2 plate that
    // rises 1 is 26.6 degrees, and every socket, the mesh and the hull
    // follow from it: the pitch is a PARAMETER like every other number
    // here, so a shallower roof is one more row and no code.
    float rise = 0.0f;
    float thickness = 0.12f;
    // How long a texel of its surface cache is, metres. A block of stone takes
    // twice the boards' 12.5 cm: a 2 m cube has six 2 m faces, which at the
    // boards' density is over the trace's groupshared tile (kTileTexels).
    float lm_texel = kLightmapTexel;
    // A STAIR'S STEPS: the riser height the row asks for, and the count
    // derived from it (see kStairRisePerStep). Zero for every other kind.
    float step_rise = kStairRisePerStep;
    int   steps = 0;
    // A HOLE THROUGH IT, in metres, centred on the face: `shape.opening`.
    // Zero for everything that is solid, which is every row but a window.
    //
    // IT IS A PIXEL, NOT A MESH. The mesh stays ONE box -- the surface
    // cache allots a tile per piece and BG_FACES is 6, so a frame built
    // of four boxes would have twenty-four faces and no lightmap -- and
    // the two big faces discard the opening instead, in the draw AND in
    // the shadow pass. Physics and the navmesh keep the solid box, which
    // is what stops anyone climbing through a window, and the frame has
    // no reveal: at 0.12 m there is nothing to see edge-on.
    //
    // THE LIGHT THROUGH IT IS `occludes_light`, not this. ADR-011
    // decision 2 made that one bit on purpose -- the same bit serves a
    // railing, a lattice and an open frame -- so the GI ignores the WHOLE
    // piece, frame included. The frame's share of the face is the error
    // that buys, and `shape.parts` is the exact fix (gaps.md).
    float opening[2] = {0.0f, 0.0f};
    bool  has_opening() const { return opening[0] > 0.0f && opening[1] > 0.0f; }
    float health = 200.0f;
    float colour[3] = {0.45f, 0.31f, 0.18f};   // sRGB as typed
    // WHAT IT IS MADE OF, as against what it is painted (ADR-009 decision
    // 11b, whose own example JSON wrote `"material": "wood"` and whose
    // loader never read it). An index into the table's `materials`, never
    // a name here: three unrelated things want this axis and none of them
    // wants a string compare per piece per frame.
    //
    //   the BOUNCE's albedo   -- what a wall passes on is a property of
    //     the timber, not of the paint. It was `colour`'s own luminance,
    //     so a wall painted dark threw less light than the same wall
    //     painted pale, which is backwards for anything but a thin wash.
    //   `occludes_light`      -- a pane is a material, not a shape, so
    //     glass defaults the bit that ADR-011 decision 2 made a window.
    //   the STRUCTURAL rule   -- "stone on a wood frame is a different
    //     question from stone on stone" is the player's own reason for
    //     deferring it, and it cannot be asked at all without this.
    int material = 0;
    // WHAT THE PIECE GIVES OFF (ADR-010 decision 7): linear nits, the
    // colour as typed times `emissive.nits`, zero for everything that
    // does not emit. The probe volume's rays return it (build_gi.h) and
    // the draw adds it to the ambient target, so one number in the data
    // both lights the room and makes the piece look lit.
    //
    // AN AREA EMITTER, NOT A LAMP FILAMENT. A few rays a probe make a
    // small bright thing noise, so a candle, a torch or a carried lantern
    // stays a local light with its own shadow; this is for a face of real
    // size -- a lamp panel, a hearth, later a window with daylight behind
    // it -- whose radiance is what a cell's rays genuinely sample.
    float emissive[3] = {0, 0, 0};
    bool emits() const { return emissive[0] > 0.0f || emissive[1] > 0.0f || emissive[2] > 0.0f; }
    // AND WHAT IT BURNS, which is a different thing (ADR-010 decision 7's
    // own words): "a few rays a probe make a small bright thing noise, so
    // a candle, a torch or a carried lantern stays a LOCAL LIGHT with its
    // own shadow; [emissive] is for a face of real size". A flame is a
    // centimetre across -- no ray budget will ever find it reliably --
    // and it wants hard shadows anyway, which a bake cannot give.
    //
    // So a piece may carry BOTH, and they are not the same light twice: a
    // candle's `light` is what it casts, and its `emissive` is the flame
    // and the glow on the wax, which is a square centimetre of actual
    // surface and lights nothing. A mushroom lamp is the other way round
    // -- a square metre of panel, all emissive and no light.
    float light_lumens = 0.0f;
    float light_colour[3] = {1.0f, 1.0f, 1.0f};   // linear, luminance 1
    float light_range = 0.0f;
    float light_height = 0.0f;    // up the piece's own y, from its origin
    float light_flicker = 1.0f;
    bool  light_shadow = true;
    // Whether its BOUNCE goes into the surface cache (local_lights.h).
    // `false` is a decorative light: lit, shadowing, and costing the
    // cache nothing.
    bool  light_bounce = true;
    // HOW IT IS PLACED. `Lattice` is every structural piece: it snaps to
    // the 1 m skeleton, which is what makes a run of walls straight and
    // a storey exactly 2.00 m. `Surface` is for the things that merely
    // STAND on something -- a candle, and the furniture after it -- which
    // have no business on a lattice meant for walls: they go where you
    // point, on top of whatever is there, and snap to nothing.
    // `Water` is a raft's (ADR-023): on still water, where the aim meets
    // sea level, over enough depth -- and handed to engine/build/raft.h.
    enum class PlaceMode { Lattice, Surface, Water };
    PlaceMode place = PlaceMode::Lattice;
    bool  burns() const { return light_lumens > 0.0f && light_range > 0.0f; }
    // WHAT IT BURNS, if it is a fire that goes out (pieces.json `fuel`):
    // it is lit for `per_day` units of `fuel_item` a game day, starts with
    // `fuel_start` (what its recipe paid) and holds at most `fuel_max`. A
    // piece with fuel_max 0 burns for ever, as a candle does. The fuel is
    // kept as the GAME TIME it runs out (Placed::burns_until), so nothing
    // ticks: the clock running on, or jumping, is the fire burning down.
    std::string fuel_item;
    int   fuel_start = 0, fuel_max = 0;
    float fuel_per_day = 1.0f;
    bool  fuelled() const { return fuel_max > 0; }
    // HEAT: how far off it keeps a sleeper warm while it burns (0: gives
    // none). A bed is slept in only within some piece's reach.
    float heat_m = 0.0f;
    // A BED (pieces.json `"bed": true`): E on it makes it where its owner
    // wakes after a death, in this world. The record is the CHARACTER's
    // (Survival::set_bed, keyed by the field id); whether the bed still
    // stands is asked of the structures when it is needed.
    bool  bed = false;
    // WHAT IT COOKS (pieces.json `cook`, docs/adr-017-wildlife.md decision
    // 6): `cook_slots` things at once, only while a LIT fire (a fuelled
    // piece not out) stands within `cook_fire_m` of it. Each rule turns its
    // `raw` item into `cooked` after cook_s seconds of play, and into
    // `burnt` burn_s after that. Item ids are checked against items.json by
    // the caller (this table does not know the items).
    struct CookRule {
        std::string raw, cooked, burnt;
        float cook_s = 25.0f, burn_s = 25.0f;
    };
    std::vector<CookRule> cook;
    int   cook_slots = 0;
    float cook_fire_m = 1.3f;
    bool  cooks() const { return cook_slots > 0; }
    int   cook_rule(const std::string& raw) const {
        for (size_t i = 0; i < cook.size(); ++i)
            if (cook[i].raw == raw) return int(i);
        return -1;
    }
    StationDef station;
    UpgradeDef upgrades;
    // WHAT IT HOLDS (pieces.json `store`): so many slots, for anybody to use.
    int   store_slots = 0;
    bool  stores() const { return store_slots > 0; }
    // Something the player USES (E or a station): a workbench, a bed, a
    // campfire, a spit. Derived by the loader from the blocks above (a
    // station, `bed`, `fuel`, `cook`, `store`); pieces.json's `"interactable"`
    // overrides. Creatures do not spawn near one (creatures.json
    // `zones.clear_of_build_m`).
    bool interactable = false;
    // A RAFT (ADR-023): how it sails, which sail level this type draws
    // (0 stowed .. 3 full), and the types drawing each level. The loader
    // derives `id@1` .. `id@3` from the row; they have no recipe and are
    // never in the menu. -1 for every other kind.
    VesselDef vessel;
    // THE RIG IS DRAWN APART from the hull (the third pass): it turns about
    // the mast as the yard is braced, and its sail fills with the wind. The
    // row's own type is the whole raft, stowed -- what the ghost and the
    // menu show -- and the loader derives `id@hull` (the hull alone) and
    // `id@s<level>b<fill>` (the rig with the sail at that level, 0 stowed,
    // filled to that step of kRigFills, 0 slack). `vessel_base` is the row.
    static const int kRigFills = 6;
    int sail = 0, fill = 0;
    int vessel_base = -1;
    int hull_type = -1;
    int rig_types[4][kRigFills] = {{-1, -1, -1, -1, -1, -1}, {-1, -1, -1, -1, -1, -1},
                                   {-1, -1, -1, -1, -1, -1}, {-1, -1, -1, -1, -1, -1}};
    bool vessel_variant = false;   // derived, not a row of its own
    enum class VesselPart { Whole, Hull, Rig };
    VesselPart vessel_part = VesselPart::Whole;
    bool is_vessel() const { return kind == PieceKind::Raft; }
    std::vector<SnapPoint> snaps;
    // THE SCANS THIS TYPE WEARS, from its material by its kind: the
    // primary on a wall's outside, a floor's top and a roof's shakes, the
    // secondary on the inside, the underside and the rims. Empty for a
    // kind with a look of its own (the campfire) or a material with none.
    std::string scan_primary, scan_secondary;
    // A THIRD SCAN for a roof's RAFTERS (its material's timber): the scan
    // library's rows hold two, so the renderer gives it a row of its own
    // straight after the type's, and the shader reads row + 1. Empty for
    // every kind with no rafters.
    std::string scan_detail;
    // EVERY LIGHTMAP FACE IS A TRIANGLE laid out as the parallelogram on its
    // legs (a hip's or a valley's planes): only u + w <= 1 is the piece, and
    // the texels past the diagonal are traced in open air -- they see sky.
    // A detailed vertex projected there is pulled back inside.
    bool lm_triangles = false;
    // What the primary scan is retinted to: the piece's own colour, or its
    // COVER material's albedo where it has one (straw is straw-coloured
    // whatever the timber under it is painted).
    float scan_primary_srgb[3] = {0.45f, 0.31f, 0.18f};
    // ... and what the other three are retinted to: the piece's colour,
    // unless the row says (a raft's `scans` block: its sail, its bark and
    // its rope are not the colour of its timber).
    float scan_secondary_srgb[3] = {0.45f, 0.31f, 0.18f};
    float scan_detail_srgb[3] = {0.45f, 0.31f, 0.18f};
    float scan_detail_b_srgb[3] = {0.45f, 0.31f, 0.18f};
    // The DETAIL row's second scan: empty is scan_detail again. A raft's
    // rope (its detail row is bark for the logs, and rope).
    std::string scan_detail_b;
    // A THIRD ROW, straight after the detail row (the shader reads row + 2):
    // a ship's deck planking and its cargo's terracotta. Empty for every
    // other piece, which claims two rows at most.
    std::string scan_extra, scan_extra_b;
    float scan_extra_srgb[3] = {0.45f, 0.31f, 0.18f};
    float scan_extra_b_srgb[3] = {0.45f, 0.31f, 0.18f};
    // A SHIP'S COLLIDERS (VesselBox), model space: its hold floor, its
    // half-decks and its bulwarks, so the player stands IN it and the rail
    // keeps them in. Empty for a raft, whose collider is its hull box.
    std::vector<VesselBox> vessel_boxes;
    // A ROOF'S COVER (`cover` on the row): thatch laid over the plate in the
    // DRAWN mesh only -- the plate stays the box the lighting,
    // the hull and the snaps are made of. -1 for none. `course` is how far
    // apart the courses' lower edges are along the slope (the exposure) and
    // `thickness` how deep the straw is at its thickest.
    int   cover = -1;
    float cover_course = 0.36f;
    float cover_thickness = 0.20f;
    // WHERE A COVERED ROOF ENDS, AND WHAT IT SHOWS THERE (thatch.h). Its
    // edges, model space, `n` the plane's up normal and `points` a mark a
    // metre for finding what carries it on; and the vertex GROUPS of its
    // straw: a group is drawn when every edge in `all`, and any in `any`, is
    // open. Group 0 is always drawn.
    struct RoofEdge {
        enum Kind { Eave, Ridge, Side };
        float a[3], b[3], n[3];
        int kind, points;
    };
    struct StrawGroup { uint32_t all, any; };
    std::vector<RoofEdge> roof_edges;
    std::vector<StrawGroup> straw_groups;

    // The model's own axis-aligned bounds, origin at the middle of its
    // FOOT (so a wall stands on y 0 and a floor lies at y 0).
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    // The longest corner of that box from the origin, which no rotation
    // can lengthen: the bounding sphere the snap search rejects pieces on
    // before it looks at a single point of them.
    float radius = 0.0f;
    // THE SHAPE THE LIGHT SEES (ADR-010 decision 11). For every kind but a
    // roof this is `lo`/`hi` said as a centre and half extents, with no
    // pitch, and nothing is lost: those pieces ARE boxes.
    //
    // A ROOF IS NOT, and its AABB is the whole wedge it leans over --
    // `wood_roof_2x2` is a solid 2 x 2.17 x 2 round a plate of 2 x 2.83 x
    // 0.12, THIRTEEN TIMES the volume. That is the same mistake the
    // collision hull was moved off (a roofed room could not be walked
    // into) and the navmesh was moved off (a box stamped as a prism fills
    // the air under a roof); the GI was the last consumer still on it, and
    // a layer whose whole purpose is to say how enclosed a room is cannot
    // afford to fill the room. So a roof reports its PLATE: the same slab,
    // PITCHED about the piece's own x axis.
    //
    // The pitch is a pair rather than an angle for the same reason the yaw
    // is: the shader has no trigonometry to spare and `bg_box_rays` wants
    // the sine and cosine anyway. Local y is (0, cp, -sp) in the piece's
    // own (yawed) frame and local z is (0, sp, cp), so a roof's local y is
    // its plate normal and its local z runs up the slope. cp 1, sp 0 is no
    // pitch at all, which is every other kind.
    //
    // The drawn plate is SHEARED (its end caps are vertical, which is what
    // lets an eave meet a wall's top edge square) and this is a ROTATED
    // box, so they differ by a sliver about t*sin(pitch) deep at each end
    // -- 8.5 cm on a 45 degree roof, against a box that was wrong by 8 m3.
    float gi_c[3] = {0, 0, 0};          // centre, model space
    float gi_h[3] = {0, 0, 0};          // half extents, in the pitched frame
    float gi_cp = 1.0f, gi_sp = 0.0f;   // the pitch
    // ...AND WHERE ONE BOX IS NOT THE SHAPE, its parts (GiPart above): a
    // gable, a ridge cap, a hip and a valley. Empty for every other kind,
    // which reports the one box above. When it is not empty, `gi_c`/`gi_h`
    // are only the piece's bounds, said as a box, for what wants a size.
    std::vector<GiPart> gi_parts;
    // DOES THE LIGHT TRACE IT AT ALL (ADR-011 phase 0, decisions 1 and
    // 2)? Two bits, and only one of them is data.
    //
    // `gi_section` is the largest of the GI box's three faces: the widest
    // shadow the piece can cast, whichever way it is turned, in m^2.
    //
    // `occludes` is DERIVED from it against the fine cascade's own pitch,
    // because a prop smaller than the pitch is unrepresentable in the
    // field however exactly its ray was traced -- a 0.3 m vase in a 0.5 m
    // lattice contributes less than one probe of information, and no
    // trilinear fetch can carry its shadow. Tracing it would be computing
    // something the consumer cannot receive. Derived rather than hand-set
    // because a missing flag has been wrong in this layer three times out
    // of three (BG_BOXES 48 against 80 placed, kMaxPerBurst clamping a row
    // in silence, the join cap), and forty hand-written bools are forty
    // chances at the same thing; derived, it also self-corrects if the
    // pitch ever changes. `"occludes": true|false` on the row is the
    // override, and it is for LIGHT PATHS, not for size -- something small
    // standing in a doorway blocks far more than its area implies, and no
    // size rule catches that.
    //
    // `occludes_light` is the separate bit, and it is what a WINDOW is: a
    // pane transmits 0.85-0.90, so calling it a hole is a 10-15% error
    // where the 0.5 m lattice itself measured 20%, and it costs one bit.
    // The same bit serves a railing, a grate, a lattice and an open frame,
    // and a shutter is the bit flipped at run time. A piece with it false
    // still collides, still takes damage, still draws and still feeds the
    // navmesh: only the GI is told to ignore it.
    //
    // READ BY NOTHING YET. Phase 0 derives and reports them so that the
    // disagreements are found while the picture cannot move; `gi_occluder`
    // is the one question a consumer will ask.
    float gi_section = 0.0f;
    bool  occludes = true;
    bool  occludes_set = false;      // the row overrode it: for the report
    bool  occludes_light = true;
    bool  gi_occluder() const { return occludes && occludes_light; }
    // THE RAILS ACROSS ITS INSIDE (see kBraceRise): derived -- every wall
    // with room for them has them -- with `"brace": false` on the row as
    // the override, which is what a lamp panel and anything else that is
    // a wall only in its shape wants.
    bool  brace = false;
    bool  brace_set = false;         // the row said so itself: for the report
    // The drawn mesh, and the hull the merged cell collider is built from
    // (the same box, wound for Jolt). Model space.
    // `lm` is the vertex's texel coordinate IN ITS TYPE'S TILE (see Face
    // above): the atlas fetch is this plus the instance's tile origin. It
    // is on the vertex rather than worked out in the shader because the
    // face a vertex belongs to is known here and nowhere else -- the pixel
    // shader has the instance struct and the interpolants, and no way to
    // ask which quad it is on.
    //
    // `mat` says what a vertex of a DETAILED mesh is made of (0 the
    // piece's own grain -- every box -- then 1 stone, 2 a log, 3 the ember
    // bed), because a campfire is three things in one draw and the pixel
    // shader has no other way to tell them apart.
    //
    // `tan` is a ROUND stick's axis in model space (a rafter, a campfire's
    // log), zero on everything else. A tube's smooth normal is square to its
    // axis all the way round, so the pixel shader cannot recover which way
    // the grain runs from the normal alone -- and a scan wrapped round a
    // rafter needs exactly that.
    //
    // STRAW (thatch.cpp) has no axis: its `tan` is its occlusion, its tuft's
    // tone and its group (StrawGroup).
    //
    // `uv` is an EXPLICIT texture coordinate in metres, written by the mesh
    // builders (around and along a tube, across a sheet, planar on a box's
    // face). What MOVES -- a raft -- is textured by it, where a placed
    // piece's model-space projection is offset by where it stands and so
    // would slide over a thing that bobs.
    struct Vertex { float pos[3]; float nrm[3]; float lm[2]; float mat; float tan[3]; float uv[2]; };
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    // WHAT IS DRAWN, when it is not the box above: empty for every kind but
    // a campfire. Its `lm` is projected onto the box face it most faces, so
    // the surface cache lights it with the box's own texels.
    std::vector<Vertex> draw_verts;
    std::vector<uint32_t> draw_idx;
    // ...AND THE SAME THING FROM AFAR, for a kind whose drawn mesh is too fine
    // to carry past a few metres: empty for every kind but a block. A type that
    // has one also CASTS as its box (`verts`), which is the same to a shadow.
    std::vector<Vertex> lod_verts;
    std::vector<uint32_t> lod_idx;
    // WHAT IT COLLIDES AS, when that is neither the box nor what is drawn:
    // empty for every kind but a stair, whose hull is its PLATE plus a box
    // per step -- the drawn mesh has nosings that would catch a capsule
    // and stringers that are not walked on, and the plate alone would put
    // a foot up to half a riser off its tread.
    std::vector<Vertex> collide_verts;
    std::vector<uint32_t> collide_idx;
    std::vector<float> hull;        // xyz triples
    std::vector<uint32_t> hull_idx;
    // THE LIGHTMAP'S TILE, derived from the mesh (see Face): one rect per
    // quad, and the tile's size in texels. `lm_texels` is what a face
    // actually uses, against lm_w x lm_h which is what it costs -- the
    // packer's efficiency, which --build-test prints.
    std::vector<Face> faces;
    int lm_w = 0, lm_h = 0;
    int lm_texels = 0;
};

// WHAT A PIECE IS MADE OF. A named row, because the three things that
// want it want to compare materials with each other -- a rule about
// stone on wood is a statement about two of these, and a per-piece field
// could never express it.
//
// It carries what has a CONSUMER and nothing else. Health stays on the
// piece (a 1 m panel and a 3 m wall of the same timber are not equally
// strong) and so does the drawn grain, which is a function of the kind.
struct MaterialDef {
    std::string id;
    // LINEAR, and the bounce's own albedo. Authored sRGB like every other
    // colour in the engine and linearised once, here, so nothing
    // downstream has to remember which space it is in.
    float albedo[3] = {0.12f, 0.06f, 0.025f};
    // ADR-011 decision 2: one bit, not a glass special case -- the same
    // one serves a railing, a lattice, a grate and an open frame. A row
    // may still override it; this is what the material says by default.
    bool occludes_light = true;
    // WHAT IT LOOKS LIKE UP CLOSE: scan set names (scans.json) by role.
    // Empty is "no scan", and the draw keeps its procedural grain.
    std::string scan_boards, scan_shingles, scan_timber;
    // ...and `cover`: what this material looks like laid OVER something
    // else -- straw, for a roof's thatch (PieceDef::cover).
    std::string scan_cover;
    float albedo_srgb[3] = {0.45f, 0.31f, 0.18f};   // as typed, for retinting a scan
};

// A CHEST'S LID meets its box this high, and turns on a line there along its back.
inline float chest_rim(const PieceDef& d) { return 0.60f * d.h; }
inline float chest_hinge(const PieceDef& d) { return 0.5f * d.thickness - 0.004f; }

class PieceTable {
public:
    bool load(const char* path, std::string& error);
    const MaterialDef& material(int i) const { return m_[size_t(i < 0 || i >= int(m_.size()) ? 0 : i)]; }
    int materials() const { return int(m_.size()); }
    int find_material(const std::string& id) const;   // -1 if none
    int find(const std::string& id) const;     // -1 if none
    const PieceDef& operator[](int i) const { return p_[size_t(i)]; }
    int size() const { return int(p_.size()); }
    bool valid(int i) const { return i >= 0 && i < size(); }
    // The station of this name with the highest level, or -1.
    int find_station(const std::string& name) const;
    // Every scan set any piece wears, once each: what the renderer has to
    // load before the pieces themselves are known to it.
    std::vector<std::string> scan_names() const;
    const CoverRule& cover() const { return cover_; }
    // How far off a chest may stand for what is in it to be crafted, built and
    // mended with (pieces.json `storage.craft_m`), metres; 0: only the bag.
    float craft_from_m() const { return craft_from_m_; }

private:
    void build_geometry(PieceDef& d);
    // The faces and the tile, from the mesh build_geometry just made.
    // Throws if a face wants more than kMaxFaceTexels or the mesh is not
    // quads: a lightmap that silently lost a face is a lighting bug that
    // looks like a shading bug.
    static void build_lightmap(PieceDef& d);
    std::vector<PieceDef> p_;
    std::vector<MaterialDef> m_;
    CoverRule cover_;
    float craft_from_m_ = 10.0f;
};

}  // namespace build
}  // namespace engine

#endif

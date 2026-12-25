// ---------------------------------------------------------------------------
// GROOMS (docs/adr-029 decision 9): a hairstyle is a row of
// game/data/hair.json, and its strands are GROWN here, at startup, from the
// skin of the model that wears it.
//
// A groom is PARTS (the hair, a beard, a mane), each a region of skin and how
// what grows there lies: its length, its comb, a parting, layers, clumps, waves.
// A strand is marched from its root round the model's own signed distance field,
// so hair lies ON a skull, falls past it and meets the shoulders because they are
// there, on any model the engine can load or build.
//
// Built once per (groom, model) pair, on the CPU, in the model's BIND space.
// Nothing here knows about the GPU: hair_system.h uploads what this makes.
// ---------------------------------------------------------------------------
#ifndef ENGINE_HAIR_GROOM_H
#define ENGINE_HAIR_GROOM_H

#include "engine/character/character_model.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace engine {
namespace hair {

typedef std::vector<std::pair<float, float> > Curve;   // sorted knots, linear between, flat past the ends
float curve_at(const Curve& c, float x);

struct PartDef {
    std::string name;
    int   strands = 10000;
    // WHERE IT GROWS. A polygon of (degrees round from the front, metres over
    // `centre`), mirrored left and right; or, for a body with no face, a BAND
    // along the ridge of the skin of `joints`: |x| under band_x and the skin
    // facing at least band_up upwards (negative: downwards, a chin).
    std::vector<std::pair<float, float> > region;
    std::vector<std::string> joints;
    float band_x = 0.0f, band_up = 0.0f, band_z0 = -1e9f, band_z1 = 1e9f;
    // A band's heights over `centre`, frayed as its sides are; and `all`: skin
    // facing any way at all, for a pelt.
    float band_y0 = -1e9f, band_y1 = 1e9f;
    bool  band_all = false;
    float edge = 0.006f;               // how far the region's edge frays, m
    // HOW IT LIES.
    Curve length;                      // by degrees round, m
    float top_length = 0.0f;           // at the crown; 0 the curve's own
    float length_var = 0.10f;          // a share
    bool  parted = false;
    float part_x = 0.0f;               // the parting's x, m
    float comb_side = 1.0f, comb_back = 0.6f, comb_fwd = 0.0f, comb_down = 0.3f;
    float front_back = 0.0f;           // extra backward comb at the front hairline
    float lift = 0.6f;                 // how much of the root's direction is out of the skin
    float fall = 0.08f;                // metres over which gravity takes the comb over
    float turn = 40.0f;                // how fast a strand turns to where it is going, 1/m
    float volume = 0.018f;             // how far the outermost layer stands off, m
    float clumps = 260.0f, clump = 0.5f;
    float locks = 0.0f, lock = 0.5f;   // clumps gathered again into so many heavy locks
    float mess = 0.0f;                 // radians: each tuft combed a little its own way
    float stray = 0.0f;                // the share of front tufts that got away, down over the face
    float wave = 0.0f, wave_len = 0.07f, curl = 0.0f;   // m; curl 0 flat waves, 1 a helix
    float wave_build = 0.0f;           // 0 waved from the root, 1 straight there and all of it at the ends
    float frizz = 0.0015f;             // m at the tip
    float fly = 0.03f;                 // share of strands that keep to themselves
};

struct GroomDef {
    std::string id;
    std::string joint = "Head";        // what the groom rides on
    float centre[3] = {0.0f, 0.125f, -0.003f};   // from that joint, bind space: the middle of the skull
    // A PELT: it covers limbs that move apart from its joint (a pelvis's legs), so
    // no part of the skin is rigid to it. It is kept out of the body as posed alone.
    bool  pelt = false;
    float extent = 0.27f;              // half the SDF's box round the centre, m
    int   points = 16;                 // a strand
    int   guides = 900;
    std::vector<PartDef> parts;
    // The look.
    float colour[3] = {0.10f, 0.055f, 0.03f};   // linear, as the whole head of it looks
    float colour_var = 0.25f;          // strand to strand
    float grey = 0.0f;                 // share of strands with no pigment
    float roughness = 0.32f;
    float gloss = 0.7f;                // the white highlight, a share of a clean fibre's own
    float shift_deg = 2.5f;
    float strand_um = 80.0f;           // across, at full strand count
    float tip = 0.35f;                 // a tip's width over its root's
    // The physics.
    float stiff_root = 90.0f, stiff_tip = 2.0f;   // how hard it is held to the groom's shape, 1/s
    float stiff_fade = 0.55f;          // the share of its length over which that fades
    float bend = 40.0f;                // 1/s
    float drag = 5.0f;                 // 1/s: 9.8 / drag is how fast loose hair falls
    float friction = 0.35f;            // how much of its neighbours' speed it takes
    float gravity = 1.0f;
};

struct HairTable {
    std::vector<GroomDef> grooms;
    // Which groom the player's pack wears, by the pack's name (male, female).
    std::vector<std::pair<std::string, std::string> > player;
    int  find(const std::string& id) const;
    bool load(const char* path, std::string& error);
};

// A signed distance field over a box, metres, negative inside.
struct Sdf {
    int   nx = 0, ny = 0, nz = 0;
    float lo[3] = {0, 0, 0}, cell = 0.006f;
    std::vector<float> d;
    float at(const float p[3], float grad[3] = nullptr) const;   // trilinear; a large number off the box
};

// What the GPU gets.
struct GroomMesh {
    int strands = 0, points = 0, guides = 0;
    std::vector<int> palette;          // the model's joints it is skinned to, at most 16
    int head = 0;                      // the groom's own joint, in the palette
    float lo[3] = {0, 0, 0}, size = 1.0f;   // the packed points' box (a cube)
    std::vector<uint32_t> rest;        // strands x points x 2: x | y << 16, z | width << 16
    std::vector<uint32_t> info;        // strands x 4: g0 | g1 << 16, g2 | w0 << 16 | w1 << 24, joints, weights
    std::vector<float> guide_rest;     // guides x points x 4: bind position, the segment's length to the next
    std::vector<uint32_t> guide_info;  // guides x 2: joints, weights
    Sdf sdf;                           // what moves with the head: what the simulation is kept out of
    float centre[3] = {0, 0, 0};       // bind space
    float radius = 0.25f;              // of everything, about the centre
    // Dual scattering's averages for this colour and roughness.
    float sigma[3] = {0, 0, 0}, a_f[3] = {0, 0, 0}, a_b[3] = {0, 0, 0};
    std::string note;
    double build_ms = 0.0;
};

// WHAT HAIR LIES ON, whatever that is made of: points spread evenly over a skinned
// surface, each with the way out of it and the joints it moves with. The GPU poses
// them every frame and makes a field round the head of where each is nearest
// (hair_sim.hlsl, cs_body_*). Made once, at load or when what is worn changes.
struct BodySurface {
    struct Point {
        float    p[3];                 // bind space
        uint32_t n;                    // 10 bits an axis, 0..1023 for -1..1; bit 30: moves with the head
        uint32_t joints, weights;      // of the BODY's joints
    };
    static_assert(sizeof(Point) == 24, "BodyPoint in hair_sim.hlsl");
    static const size_t kMost = 65536; // an index is 16 bits there
    std::vector<Point> points;
};
// Adds `worn` -- the body itself, or a garment skinned to joints of the same names --
// to what is there. Its share above `head` is left to the head's own finer field.
bool add_surface(const CharacterModel& body, const CharacterModel& worn, const std::string& head, BodySurface& out,
                 std::string& error, bool nothing_rigid = false);

// The body as it is DRAWN, for a test to ask: `bones` 3 x 4 rows a joint, model to
// world, the field in metres round the world point `at`.
void posed_field(const CharacterModel& m, const float* bones, const float at[3], float half, float cell, Sdf& out);

bool build_groom(const GroomDef& def, const CharacterModel& model, GroomMesh& out, std::string& error);

// The colour's averages alone (a live colour change; also build_groom's last step).
void groom_optics(const GroomDef& def, GroomMesh& out);

// Which triangles of a packed character are its SCULPTED hair (by index / 3):
// welded pieces of a hair material too tall to be an eyebrow. What strand hair
// replaces, and what is drawn where there is none.
void sculpted_hair(const CharacterModel& m, std::vector<uint8_t>& tri);

// How much of each vertex's skin lies under a groom's hair, 0..255.
void scalp_cover(const GroomDef& def, const CharacterModel& m, std::vector<uint8_t>& cover);

}  // namespace hair
}  // namespace engine

#endif  // ENGINE_HAIR_GROOM_H

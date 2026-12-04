// ---------------------------------------------------------------------------
// The engine's window and frame loop.
//
// Windows-only, like tools/view. CI stays headless and gates worldgen/ on both
// Linux and Windows, so nothing about determinism coverage depends on this
// binary. See ADR-003.
//
// Run from the repository root: shaders are compiled from source at startup
// and their paths are relative, the same convention validate.exe uses for
// archetypes.json and the golden hashes.
//
//   WASD / QE   move; fly, shift to go faster. Walking: a jog, Shift
//               sprints, Caps Lock (toggled) walks
//   mouse       look (click to capture, Esc to release); walking, it
//               orbits the third-person camera round the character
//   wheel       walking: camera distance, in to first person; flying: speed
//   Tab         walk (the character, a capsule under physics) / fly
//   Space       jump; in the sea, swim up -- and out over a ledge
//   Ctrl        in the sea, dive
//   [ ]         sea state, calm to storm
//   M           shaded / wireframe
//   T           surface texture: flat, detail (default), 1 m/10 m grid, both
//   F5          reload every shader and remesh
//   F2          write a capture to build/shot.bmp
//   click       (once captured) chop the tree in front of you; enough
//               swings fell it, and the log falls under physics
//   right click (once captured) dig where the screen centre meets the
//               ground; held, keep digging
//   , .         dig radius, 0.5 m (one voxel) to 8 m; Shift: exposure
//   - =         tree draw distance, 100 to 2000 m in 50 m steps
//   F6 / F9     save / load: dig edits and felled trees, under build/
//   F8          snapshot: camera, time, weather, edits, what is built and
//               a still, under
//               build/snapshots/<time>/; --snapshot <that dir> stands you there
//   L           sun shadows on / off
//   G           ground cover (grass, flowers, bushes) on / off
//   Y O J       TAA, ambient occlusion, contact shadows on / off
//   Esc         pause menu (resume, options, controls, quit) -- game/scripts
//   F1 or `     the tuning panel: time, weather, fog, exposure, live
// ---------------------------------------------------------------------------
#include "engine/render/renderer.h"
#include "engine/render/water_wave.h"
#include "engine/render/weather.h"
#include "engine/render/shader_compile.h"
#include "engine/render/sky.h"
#include "engine/camera.h"
#include "engine/particles/env_probe.h"
#include "engine/particles/particle_test.h"
#include "engine/physics/physics_world.h"
#include "engine/trees/felling.h"
#include "engine/ui/ui.h"
#include "engine/player/icons.h"
#include "engine/build/piece_table.h"
#include "engine/build/placement.h"
#include "engine/build/structures.h"
#include "engine/player/survival.h"
#include "engine/player/swing.h"
#include "engine/mobs/combat.h"
#include "engine/mobs/creatures.h"
#include "engine/mobs/locomotion.h"
#include "engine/mobs/minds.h"
#include "engine/nav/nav_world.h"
#include <array>
#include <memory>
#include "DetourNavMesh.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace {

engine::Renderer  g_renderer;
engine::Camera    g_camera;
engine::PhysicsWorld g_physics;
engine::TreeFelling  g_felling;
// Where the player starts: worldgen::find_spawn, the most central point well
// inside the calmest biome. Every mode that starts "at spawn" starts here.
worldgen::SpawnPoint g_spawn;
bool  g_walk = false;
bool  g_want_chop = false;
bool  g_want_pick = false;   // E: pick up what the crosshair is on (a glowing mushroom)
bool  g_want_save = false, g_want_load = false;
// F8: a snapshot -- everything needed to stand exactly here again
// (write_snapshot; --snapshot <dir> reads it back).
bool  g_want_snapshot = false;
std::string g_snapshot_dir;          // --snapshot: the folder being reproduced
int   g_snap_walk_frames = -1;       // frames until the snapshot's character is placed
float g_snap_feet[3] = {0, 0, 0};
float g_snap_cam_dist = -1.0f;
char  g_tree_msg[160] = "";
// Digging (right mouse): a sphere carved where the screen centre meets the
// ground. The smallest removes ONE 0.5 m edit voxel; , and . step the size.
// Held, it digs again every kDigRepeat seconds.
const float kDigRadii[] = {0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f};
const int   kDigSizes = int(sizeof(kDigRadii) / sizeof(kDigRadii[0]));
const float kDigReach = 80.0f;
// How far from the head E reaches to pick something up.
const float kPickReach = 2.5f;
const float kDigRepeat = 0.2f;
int   g_dig_size = 0;
bool  g_want_dig = false, g_dig_held = false;
// Which half of the jackhammer is held down: left carves, right fills
// (ADR-009 decision 13). Recorded at the press, so a held button repeats
// the same verb.
bool  g_dig_fill = false;
float g_dig_timer = 0.0f;
// The capsule's feet, read back from Jolt each frame. Kept here so the camera
// and the raymarch's capsule agree with what physics actually did, rather than
// with what was asked for.
float g_feet[3] = {0.0f, 0.0f, 0.0f};
// Where the mesh shapes handed to physics actually are, and whether their
// vertices lie on the isosurface. If a shape is not the terrain, nothing about
// Jolt's behaviour will explain why the character goes through it.
double g_mesh_resid_max = 0.0;
// Which LOD the worst one came from. A surface-nets vertex is placed by
// linear interpolation along an edge, so the density there is only as close
// to zero as the field is linear over one voxel -- at an 8 m voxel beside an
// overhang, where layer 6 moves the surface tens of metres, "far from zero"
// is the expected answer and not a fault. Without the voxel beside it the
// number cannot be read at all.
double g_mesh_resid_voxel = 0.0;
unsigned long long g_mesh_verts_checked = 0;
double g_mesh_y_lo = 1e9, g_mesh_y_hi = -1e9;
size_t g_mesh_max_verts = 0, g_mesh_max_idx = 0;
// The player's capsule lives in ONE place, PhysicsWorld, and everything
// here asks it. There used to be a copy of its two numbers right here,
// used by the view constants AND by --overhang's verdict, so shortening
// the body to its honest 1.80 m moved physics and left the test doing
// its arithmetic at 2.30: the capsule was correctly stopped under a
// slab and the report called it "a COLLISION FAILURE" because it put
// the head half a metre too high. Two sources of truth for one number,
// and only one of them changed.
const float kEyeAboveFeet = 1.60f;

// --- The player in walk mode: a character and a third-person camera -------
//
// The camera orbits a point over the feet at the camera's own yaw and pitch
// (the mouse), g_cam_dist behind it; the wheel sets the distance, and in
// close enough it becomes the old first-person eye with the character
// hidden. Movement is relative to the camera; the character turns to face
// where it is going. A ray through physics (terrain, trunks, rocks) and the
// terrain height pull the camera in so it never sits inside a hill.
engine::CharacterAnimator g_anim;
engine::AnimLibrary g_anim_lib;   // the Universal Animation Library, retargeted
// On foot: a jog by default, Shift sprints, Caps Lock (toggled) walks --
// each near the speed its clip covers (5.4, 8.3 and 1.0 m/s), so the
// stride a clip shows is the stride physics moves.
const float kJogSpeed = 5.0f, kSprintSpeed = 8.0f, kWalkSpeed = 1.4f;
float g_cam_dist = 4.5f;        // wanted, metres; 0 is first person
float g_cam_dist_now = 4.5f;    // after collision, eased back out
float g_char_yaw = 0.0f;        // the character's facing, Camera's convention
float g_char_speed = 0.0f;      // horizontal, m/s, from what physics did
bool  g_crouch = false;         // crouched (Left Ctrl toggles, on land; ADR-007)
float g_prev_feet[3] = {0.0f, 0.0f, 0.0f};
bool  g_have_prev_feet = false;
std::vector<float> g_bones;
const float kCamDistMin = 1.2f, kCamDistMax = 18.0f;
const float kFirstPersonBelow = 0.9f;   // zooming in past this goes to the eye
const float kCamPivot = 1.55f;          // over the feet: the shoulders

bool first_person() { return g_cam_dist < kFirstPersonBelow; }

// The wheel: in walk mode the camera's distance, 15% a notch, through first
// person at the near end; in flight, the flying speed.
void zoom(float notches) {
    if (!g_walk) {
        g_camera.speed = (std::max)(2.0f, (std::min)(g_camera.speed * std::pow(1.25f, notches), 2000.0f));
        return;
    }
    if (first_person()) {
        if (notches < 0.0f) g_cam_dist = g_cam_dist_now = kCamDistMin;
        return;
    }
    g_cam_dist *= std::pow(0.85f, notches);
    if (g_cam_dist < kCamDistMin) g_cam_dist = 0.0f;
    if (g_cam_dist > kCamDistMax) g_cam_dist = kCamDistMax;
}

// After physics has moved the capsule: the character's speed, facing and
// pose. (vx, vz) is the velocity asked for, which decides the facing.
void update_character(float dt, float t, float vx, float vz) {
    if (!g_anim.ready()) return;
    float speed = 0.0f;
    if (g_have_prev_feet && dt > 1e-5f) {
        const float dx = g_feet[0] - g_prev_feet[0], dz = g_feet[2] - g_prev_feet[2];
        speed = std::sqrt(dx * dx + dz * dz) / dt;
        if (speed > 30.0f) speed = 0.0f;   // a teleport, not a stride
    }
    const float vy = (g_have_prev_feet && dt > 1e-5f) ? (g_feet[1] - g_prev_feet[1]) / dt : 0.0f;
    for (int k = 0; k < 3; ++k) g_prev_feet[k] = g_feet[k];
    g_have_prev_feet = true;
    g_char_speed += (speed - g_char_speed) * (1.0f - std::exp(-12.0f * dt));
    if (first_person()) {
        g_char_yaw = g_camera.yaw;
    } else if (vx * vx + vz * vz > 0.01f) {
        // Turn towards the way we are going, the short way round, quickly.
        const float want = std::atan2(vx, vz);
        float d = want - g_char_yaw;
        d -= 6.2831853f * std::floor((d + 3.14159265f) / 6.2831853f);
        const float step = 12.0f * dt;
        g_char_yaw += d > step ? step : (d < -step ? -step : d);
    }
    engine::LocomotionInput in;
    in.dt = dt;
    in.speed = g_char_speed;
    in.grounded = g_physics.character_supported();
    in.swimming = g_physics.medium() == engine::Medium::Swimming;
    in.vertical = vy;
    in.time = t;
    in.torch = g_renderer.carried_torch();
    in.crouch = g_crouch;
    g_anim.update(in);
}

// How wide the player lays the ground cover over, and how far -- a tip
// displacement as a fraction of a blade's height, where ~1 is lying over.
// Both were tuned on stills by the analytic spike this replaced.
const float kPushRadius = 0.5f;
const float kPushStrength = 1.4f;
bool g_trample = true;           // --no-trample, for A/B
// --particle-burst (ADR-008 phase 2): the guard that the particle layer
// has something to draw. Nothing else in the engine can see it.
bool  g_particle_burst = false;
// Where the lighting burst was thrown, and whether there was ground to
// throw it over: the group light's subject (ADR-008 decision 7).
float g_particle_lit[3] = {0.0f, 0.0f, 0.0f};
bool  g_particle_lit_ok = false;
int   g_particle_emitted = 0;
int   g_particle_fail = 0;
float g_particle_at[3] = {0.0f, 0.0f, 0.0f};
// Where the landing bursts were thrown, so on_hit has a collision to hang
// its dust on, and whether that ground is in shot.
float g_particle_land[3] = {0.0f, 0.0f, 0.0f};
bool  g_particle_landed = false;
bool  g_particle_in_frame = false;
int   g_particle_sparks = 0;   // the ADDITIVE pass's own subjects
float g_last_feet[2] = {0.0f, 0.0f};
bool  g_have_last_feet = false;

// Defined below, where the creature globals are.
void stamp_trample();

// Sparks off the campfires (ADR-008 phase 3). A fire is a steady source
// rather than an event, so this is the one emitter on a clock: a small
// burst every `every` seconds from each fire near the camera, rising on
// its own buoyancy and blown with the wind like everything else.
//
// Only fires in reach: a spark is centimetres across and the per-kind
// budget is a thousand, so spending it on fires over the horizon would
// starve the one the player is standing at -- the trample map's rule
// about whose trail matters, in a different coat.
void spark_frame(float dt) {
    static float acc = 0.0f;
    static unsigned tick = 0;
    const float every = 0.11f;
    acc += dt;
    if (acc < every) return;
    acc = 0.0f;
    ++tick;
    const float reach2 = 45.0f * 45.0f;
    for (const engine::LocalLight& l : g_renderer.lights()) {
        // A FLAME, not every light. `flicker` is already the engine's own
        // word for it (0 steady, 1 a flame), so the cave mushrooms -- which
        // are local lights too, 4 lumens of steady blue -- do not throw
        // orange sparks, which they would have the moment anyone walked
        // into a cave.
        if (l.flicker < 0.5f) continue;
        const float dx = l.pos[0] - g_camera.x, dy = l.pos[1] - g_camera.y,
                    dz = l.pos[2] - g_camera.z;
        if (dx * dx + dy * dy + dz * dz > reach2) continue;
        // HOW BIG THE FIRE IS decides both the rate and the scatter, from
        // the one number the light already carries. A campfire is 1500 lm
        // and half a metre across; a torch is 200 lm and a flame on a
        // stick. One rule, and nothing to keep in step by hand when
        // another kind of fire turns up.
        const float radius = 0.5f * std::sqrt((std::max)(l.lumens, 1.0f) / 1500.0f);
        // A torch should look like a small campfire, not like a fire with
        // most of its sparks missing: the RATE has a floor and only the
        // radius really falls away with the flame. Straight lumens gave a
        // torch one burst every four ticks, which read as the odd stray
        // ember rather than as a flame.
        const float want = (std::max)(1.0f, l.lumens * (1.0f / 750.0f));
        int bursts = int(want);
        // The fraction, without per-light state: a hash of the light and
        // the tick, so a torch's one burst every few ticks is steady over
        // time rather than a lump when the clock happens to line up.
        const unsigned h = (l.id * 2654435761u) ^ (tick * 40503u);
        if (float((h >> 8) & 0xffffu) * (1.0f / 65536.0f) < want - float(bursts)) ++bursts;
        const float at[3] = {l.pos[0], l.pos[1] + 0.22f, l.pos[2]};
        const float up[3] = {0.0f, 1.0f, 0.0f};
        for (int b = 0; b < bursts; ++b) g_renderer.emit_particles("spark", at, up, radius);
    }
}

// A FOOTSTEP's grit (particles.json's `grit`): a few specks kicked up
// and back off the boot as it plants, gone in under a second. The cheapest
// particle in the game to walk out and look at -- the table, the emit path,
// the pool and the draw, end to end, at arm's length -- which is what it is
// for: every other emitter needs a tree, a fire or a fight to fire it.
//
// It is a one-shot burst per step and NOT a running emitter. The ballistic
// layer has no such thing as a persistent emitter, which is the design and
// not an omission: a kind is a row and a burst is an event, so there is
// nothing to start and nothing to clear.
//
// A step is THE ANIMATOR'S OWN FOOTFALL, not a timer and not a distance of
// our own: the gait phase is advanced by distance over the blended stride,
// so its two halves are the two feet planting, and the grit cannot drift
// out of step with the leg that threw it however fast the player is going.
// Crouching has a phase of its own, so a sneaking player throws none --
// which is the right answer for a mechanic built on being unheard.
void footstep_frame() {
    static int   half = -1;       // which foot the animator had down
    static float walked = 0.0f;   // ...or how far since the last step, with none
    if (!g_walk || !g_physics.character_supported() ||
        g_physics.medium() != engine::Medium::Dry) {
        half = -1;
        walked = 0.0f;
        return;
    }
    bool step = false;
    if (g_anim.ready() && g_char_speed > 0.4f) {
        // THE ANIMATOR'S OWN FOOTFALL. Its gait phase is advanced by
        // distance over the blended stride, so the phase's two halves are
        // the two feet planting and the grit cannot drift out of step with
        // the leg that threw it, at a walk or at a sprint.
        const int now = int(g_anim.phase() * 2.0f) & 1;
        step = half >= 0 && now != half;
        half = now;
        walked = 0.0f;
    } else if (g_have_last_feet) {
        // With no character pack -- and in the headless modes, which move
        // the capsule without animating it -- there is no phase to read, so
        // a stride of travel stands in for one. Worth having rather than
        // falling silent: an emitter nothing can reach is an emitter
        // nothing tests, which is how the game's own emitters went quiet
        // with every check in the engine green.
        const float dx = g_feet[0] - g_last_feet[0], dz = g_feet[2] - g_last_feet[1];
        walked += std::sqrt(dx * dx + dz * dz);
        if (walked >= 0.8f) { step = true; walked = 0.0f; }
        half = -1;
    }
    if (!step) return;
    // Up, and BACK the way they came: a planting foot pushes the ground
    // behind it, which is where the grit goes.
    float dir[3] = {0.0f, 1.0f, 0.0f};
    if (g_have_last_feet) {
        const float dx = g_feet[0] - g_last_feet[0], dz = g_feet[2] - g_last_feet[1];
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d > 1e-4f) { dir[0] = -dx / d * 0.6f; dir[2] = -dz / d * 0.6f; }
    }
    const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    for (int i = 0; i < 3; ++i) dir[i] /= dl;
    const float at[3] = {g_feet[0], g_feet[1] + 0.04f, g_feet[2]};
    g_renderer.emit_particles("grit", at, dir);
}

// Hand the renderer this frame's pose (or nothing), and the torch's hand.
void publish_character() {
    // What is standing in the ground cover, pressed into the trample map
    // (trample.h): the player, the creatures near them, and every felled log
    // and stump. In that order, because the map takes 64 capsules a frame
    // and the player's own trail is the one nobody will forgive missing.
    if (g_trample) stamp_trample();
    // ...and the grit off the boot, from the same two positions.
    footstep_frame();
    // ... and where they are standing for a tree to come down ON. Only on
    // foot: a flying camera is not a body and cannot be hit.
    if (g_walk)
        g_felling.set_player(g_feet, 2.0f * g_physics.character_half_extent(),
                             g_physics.character_radius());
    else
        g_felling.clear_player();
    g_last_feet[0] = g_feet[0];
    g_last_feet[1] = g_feet[2];
    g_have_last_feet = true;
    const bool show = g_walk && g_anim.ready() && !first_person();
    if (show) g_anim.skin(g_feet, g_char_yaw, g_bones);
    g_renderer.character().set_pose(g_bones, show);
    static int hand = -2;
    if (hand == -2) hand = g_anim.ready() ? g_renderer.character().model().find("hand_r") : -1;
    float p[3];
    if (show && g_anim.joint_world(hand, g_feet, g_char_yaw, p)) {
        // A little ahead of and above the fist, where a flame would be.
        p[0] += 0.12f * std::sin(g_char_yaw);
        p[1] += 0.25f;
        p[2] += 0.12f * std::cos(g_char_yaw);
        g_renderer.set_torch_anchor(p);
    } else {
        g_renderer.set_torch_anchor(nullptr);
    }
}

// The walk-mode camera, after the mouse has turned it: the eye in first
// person, else behind the pivot, pulled in by anything in between.
void place_walk_camera(float dt) {
    if (first_person()) {
        g_camera.x = g_feet[0];
        g_camera.y = g_feet[1] + kEyeAboveFeet;
        g_camera.z = g_feet[2];
        g_cam_dist_now = 0.0f;
        return;
    }
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float pivot[3] = {g_feet[0], g_feet[1] + kCamPivot, g_feet[2]};
    const float back[3] = {-fwd[0], -fwd[1], -fwd[2]};
    const float margin = 0.3f;
    float allowed = g_cam_dist;
    int prop = 0;
    const float hit = g_physics.probe_ray(pivot, back, g_cam_dist + margin, prop);
    if (hit >= 0.0f) allowed = (std::max)(0.0f, hit - margin);
    // The heightfield too: physics holds only what has streamed near the
    // player, and the ray can slip between two chunks' shapes.
    const engine::WorldGpu& wg = g_renderer.world();
    for (int i = 0; i < 12 && allowed > 0.2f; ++i) {
        const float x = pivot[0] + back[0] * allowed, z = pivot[2] + back[2] * allowed;
        if (pivot[1] + back[1] * allowed >= wg.height(x, z) + 0.35f) break;
        allowed *= 0.85f;
    }
    // In at once, out gently: a trunk passing between must not make the
    // camera pump.
    if (allowed < g_cam_dist_now || dt <= 0.0f) g_cam_dist_now = allowed;
    else g_cam_dist_now += (allowed - g_cam_dist_now) * (1.0f - std::exp(-5.0f * dt));
    g_camera.x = pivot[0] + back[0] * g_cam_dist_now;
    g_camera.y = pivot[1] + back[1] * g_cam_dist_now;
    g_camera.z = pivot[2] + back[2] * g_cam_dist_now;
}

// Where a swing of the axe comes from: the eye in first person, the head
// otherwise -- the camera is metres behind, out of reach of any trunk.
void chop_origin(float eye[3]) {
    if (g_walk && !first_person()) {
        eye[0] = g_feet[0]; eye[1] = g_feet[1] + kEyeAboveFeet; eye[2] = g_feet[2];
    } else {
        eye[0] = g_camera.x; eye[1] = g_camera.y; eye[2] = g_camera.z;
    }
}

// Layer 9 in a report: what is resident and drawn, the largest outcrop, and
// the nearest outcrop and boulder over 2 m to (x, z), for a --cam. With
// `probe` (a mode where physics runs): colliders round each of those two and
// a ray straight down its axis, which must hit a PROP near the mesh's top --
// not the terrain under it, and not nothing.
void write_rock_report(FILE* f, float x, float z, bool probe) {
    const std::vector<worldgen::RockInstance>& rs = g_renderer.rock_field().rocks();
    size_t outcrops = 0;
    double big = 0.0;
    for (const worldgen::RockInstance& r : rs) { outcrops += r.kind; big = (std::max)(big, double(r.size)); }
    std::fprintf(f, "rocks: %zu resident (%zu outcrops, largest %.1f m), %zu drawn, %zu triangles, %zu colliders\n",
                 rs.size(), outcrops, big, g_renderer.rocks().drawn(), g_renderer.rocks().triangles(),
                 g_renderer.rocks().colliders());
    const worldgen::RockInstance* lg = nullptr;
    for (const worldgen::RockInstance& r : rs)
        if (r.kind == 1 && (!lg || r.size > lg->size)) lg = &r;
    if (lg) std::fprintf(f, "  largest outcrop: (%.1f, %.1f, %.1f) %.1f m across\n", lg->x, lg->y, lg->z, lg->size);
    for (int kind = 0; kind < 2; ++kind) {
        const worldgen::RockInstance* best = nullptr;
        float bd = 1e30f;
        for (const worldgen::RockInstance& r : rs) {
            if (r.kind != kind || (kind == 0 && r.size < 2.0f)) continue;
            const float dx = r.x - x, dz = r.z - z;
            if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; best = &r; }
        }
        if (!best) continue;
        std::fprintf(f, "  nearest %s: (%.1f, %.1f, %.1f) %.1f m across, %.0f m away\n",
                     kind ? "outcrop" : "boulder >2 m", best->x, best->y, best->z, best->size, std::sqrt(bd));
        if (!probe) continue;
        g_renderer.rocks().sync_colliders(&g_physics, rs, g_renderer.rock_field().version() + 1000u + kind,
                                          best->x, best->z);
        const engine::RockModel& rm = g_renderer.rocks().model(engine::rock_model(best->kind, best->variant));
        const float top = best->y + rm.height * best->size;
        const float from[3] = {best->x, top + 30.0f, best->z};
        const float down[3] = {0.0f, -1.0f, 0.0f};
        int prop = 0;
        const float hit = g_physics.probe_ray(from, down, 80.0f, prop);
        std::fprintf(f, "    collision: ray down its axis hits %s at y %.2f; mesh top %.2f (tilted up to 8 deg); "
                        "%zu rock colliders, %d shapes%s%s\n",
                     hit < 0.0f ? "NOTHING" : (prop ? "a prop" : "TERRAIN"), hit < 0.0f ? 0.0f : from[1] - hit, top,
                     g_renderer.rocks().colliders(), g_renderer.rocks().shapes_built(),
                     g_physics.prop_error().empty() ? "" : ", last shape error: ", g_physics.prop_error().c_str());
    }
}

// The caves' glowing mushrooms in a report: what is populated, drawn and
// picked, and the nearest cluster for a --cam.
void write_mushroom_report(FILE* f, float x, float y, float z) {
    engine::GlowMushrooms& gm = g_renderer.mushrooms();
    std::fprintf(f, "mushrooms: %zu caves populated, %zu clusters, %zu mushrooms, %zu drawn, %zu picked\n",
                 gm.caves_populated(), gm.clusters(), gm.mushrooms(), gm.drawn(), gm.picked());
    const float p[3] = {x, y, z};
    float c[3];
    if (gm.nearest(p, c))
        std::fprintf(f, "  nearest cluster: (%.1f, %.1f, %.1f), %.1f m away\n", c[0], c[1], c[2],
                     std::sqrt((c[0] - x) * (c[0] - x) + (c[1] - y) * (c[1] - y) + (c[2] - z) * (c[2] - z)));
}

// What the particle layer's lighting kinds are putting into the light list
// (ADR-008 decision 7), and -- the thing worth reading -- what each one is
// WORTH against the placed lights beside it. A particle light has no
// reserved budget: it joins the one importance sort, lumens over distance
// squared, so a fire near the camera outranks a shower across the clearing
// by arithmetic rather than by a rule anybody has to maintain. This line
// prints that arithmetic rather than asserting the rule.
void write_particle_light_report(FILE* f, float x, float y, float z) {
    if (!g_renderer.particles().ready()) return;
    std::vector<engine::LocalLight> pl;
    g_renderer.particles().lights(pl);
    float total = 0.0f;
    for (size_t i = 0; i < pl.size(); ++i) total += pl[i].lumens;
    std::fprintf(f, "particle lights: %zu alight, %.0f lm in all%s\n", pl.size(), total,
                 g_renderer.particle_lights() ? "" : " (SUPPRESSED, --no-particle-lights)");
    auto importance = [&](const engine::LocalLight& l) {
        const float dx = l.pos[0] - x, dy = l.pos[1] - y, dz = l.pos[2] - z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        return l.lumens / (d2 > 1.0f ? d2 : 1.0f);
    };
    // The best placed light, for scale.
    const engine::LocalLight* top = nullptr;
    for (const engine::LocalLight& l : g_renderer.lights())
        if (!top || importance(l) > importance(*top)) top = &l;
    for (size_t i = 0; i < pl.size(); ++i) {
        const float dx = pl[i].pos[0] - x, dy = pl[i].pos[1] - y, dz = pl[i].pos[2] - z;
        std::fprintf(f, "  %08x: %.0f lm at (%.1f, %.1f, %.1f), %.1f m off, importance %.2f",
                     pl[i].id, pl[i].lumens, pl[i].pos[0], pl[i].pos[1], pl[i].pos[2],
                     std::sqrt(dx * dx + dy * dy + dz * dz), importance(pl[i]));
        if (top)
            std::fprintf(f, " against the best placed light's %.2f (%s)", importance(*top),
                         importance(*top) > importance(pl[i]) ? "the placed one wins"
                                                              : "this one wins");
        std::fprintf(f, "\n");
    }
}

// Hand this frame's streamed height patches to physics, and drop the ones
// whose chunk is gone. Called before the character moves, so it never steps on
// terrain that was retired a frame ago.
// The finest LODs only (engine::kCollisionMaxLod, in streamer.h). Building
// bodies at every LOD cost about 1.4 ms a frame once the sync ran during
// flight as well (--tab-test, fly phase, uncapped).
const int kPhysicsMaxLod = engine::kCollisionMaxLod;

void sync_physics_terrain() {
    const std::vector<engine::Renderer::PatchEvent>& added = g_renderer.patches_added();
    for (size_t i = 0; i < added.size(); ++i) {
        if (added[i].key.lod > kPhysicsMaxLod) continue;
        g_physics.set_chunk(added[i].key, added[i].origin, added[i].voxel,
                            added[i].h.data());
    }
    // The real triangles for chunks the cheap shape cannot hold. These land
    // later than the heights and replace them.
    const std::vector<engine::Renderer::MeshPatchEvent>& meshes =
        g_renderer.mesh_patches_added();
    for (size_t i = 0; i < meshes.size(); ++i) {
        const engine::Renderer::MeshPatchEvent& e = meshes[i];
        // Not handed to physics, so not measured as though it were: the check
        // below is about the shapes the character can stand on.
        if (e.key.lod > kPhysicsMaxLod) continue;
        const size_t nv = e.verts.size() / 3;
        for (size_t k = 0; k < nv; k += 7) {
            const float vy = e.verts[k * 3 + 1];
            if (vy < g_mesh_y_lo) g_mesh_y_lo = vy;
            if (vy > g_mesh_y_hi) g_mesh_y_hi = vy;
            // No skirt to exclude: the renderer leaves skirt vertices out of
            // the patch, so every vertex here is a surface vertex.
            const float d = g_renderer.world().density(e.verts[k * 3 + 0], vy,
                                                      e.verts[k * 3 + 2]);
            const double a = d < 0.0f ? -double(d) : double(d);
            if (a > g_mesh_resid_max) {
                g_mesh_resid_max = a;
                g_mesh_resid_voxel = engine::lod_voxel(e.key.lod);
            }
            ++g_mesh_verts_checked;
        }
        if (nv > g_mesh_max_verts) g_mesh_max_verts = nv;
        if (e.idx.size() > g_mesh_max_idx) g_mesh_max_idx = e.idx.size();

        g_physics.set_chunk_mesh(meshes[i].key, meshes[i].verts.data(),
                                 unsigned(meshes[i].verts.size() / 3),
                                 meshes[i].idx.data(),
                                 unsigned(meshes[i].idx.size()));
    }
    const std::vector<engine::ChunkKey>& gone = g_renderer.patches_removed();
    for (size_t i = 0; i < gone.size(); ++i) g_physics.remove_chunk(gone[i]);
}

// Hand physics the sea the renderer is about to draw: same level, same sea
// state, same clock. `t` must be the time this frame passes to fill_view, or
// the swimmer bobs on a swell that is somewhere else on screen. --no-water
// turns the physics off with the drawing, because a sea you cannot see but
// can float on is the same disagreement the other way round.
void sync_sea(float t) {
    engine::SeaParams s;
    s.on = g_renderer.water();
    s.level = g_renderer.world().params().sea_level;
    // The weather at this frame's clock, so the sea is the one about to be
    // drawn even before record_scene asks for it.
    g_renderer.update_weather(t);
    s.state = g_renderer.sea_state();
    s.sea = g_renderer.sea();
    s.swash = g_renderer.swash();
    s.time = t;
    g_physics.set_sea(s);
}

// One frame of physics for the window loop. --tab-test drives this same
// function, so what it measures is what the window does.
//
// The terrain sync runs EVERY frame, walking or not. A chunk's heights reach
// physics exactly once, in the frame its readback lands, and Renderer::render
// clears those events at the start of the next frame. Syncing only while
// walking threw away every chunk loaded during flight, so pressing Tab dropped
// the character into a physics world with no ground in it: --tab-test measured
// 0 terrain bodies at the drop and the feet at -334 m six seconds later.
// How hard the character shoves what it walks into, and what that costs.
// Defined below, with the survival globals it reads; declared here because
// every path that steps physics goes through step_window_physics.
void push_frame(float dt);

void step_window_physics(float dt, float t, float vx, float vz, bool jump, float swim) {
    sync_physics_terrain();
    if (!g_walk) return;
    sync_sea(t);
    push_frame(dt);
    g_physics.update(dt, vx, vz, jump, swim);
    g_physics.character_position(g_feet);
}
bool g_captured = false;
// The UI layer (engine/ui, game/): absent in every headless mode. Paused
// stops the game clock, physics and the camera; the frame still draws, so the
// tuning panel's changes show behind the menu.
engine::ui::Ui   g_ui;
engine::ui::Host g_host;
bool g_paused = false;
// The display as the options screen sees it. Borderless renders at
// g_display.width x height and DXGI stretches it to the monitor; windowed
// renders at the client size.
engine::ui::DisplayState g_display;
// The window's client size, and so every mode's render size: --res W H
// (1280 x 720 by default), so a cost can be measured at the resolution it
// will be played at.
float g_res_w = 1280.0f, g_res_h = 720.0f;
// --dig-tunnel's geometry, for --adapt-test's walk in: the entrance (x, z),
// the heading, the floor's height and the ground's at the entrance.
struct TestTunnel { bool dug = false; float x0 = 0, z0 = 0, fx = 0, fz = 1, floor_y = 0, h0 = 0; } g_tunnel;
bool g_want_shot = false;
// Time of day running on its own (H): an hour every ten seconds.
bool g_time_lapse = false;

void set_capture(HWND hwnd, bool on) {
    if (on == g_captured) return;
    g_captured = on;
    ShowCursor(on ? FALSE : TRUE);
    if (on) {
        SetCapture(hwnd);
    } else {
        ReleaseCapture();
    }
}


// Insert: jump to the next placed cave, nearest first (Shift+Insert back).
// The order is taken from where the jumps started, and kept while each jump
// is followed by another, so repeated presses walk out through every cave.
std::vector<int> g_cave_order;
int   g_cave_at = -1;
float g_cave_from[2] = {0.0f, 0.0f};

void jump_to_cave(int step) {
    const worldgen::SeedWorld& w = g_renderer.world().world();
    if (w.caves.empty()) {
        std::snprintf(g_tree_msg, sizeof g_tree_msg, "no caves in this world");
        return;
    }
    const float px = g_walk ? g_feet[0] : g_camera.x, pz = g_walk ? g_feet[2] : g_camera.z;
    // Moved away since the last jump (or never jumped): order afresh from here.
    bool fresh = g_cave_at < 0 || g_cave_order.size() != w.caves.size();
    if (!fresh) {
        const worldgen::SeedWorld::Cave& c = w.caves[size_t(g_cave_order[size_t(g_cave_at)])];
        const float dx = px - c.x, dz = pz - c.z;
        if (dx * dx + dz * dz > 200.0f * 200.0f) fresh = true;
    }
    if (fresh) {
        g_cave_order.resize(w.caves.size());
        for (size_t i = 0; i < w.caves.size(); ++i) g_cave_order[i] = int(i);
        std::sort(g_cave_order.begin(), g_cave_order.end(), [&](int a, int b) {
            const float ax = w.caves[size_t(a)].x - px, az = w.caves[size_t(a)].z - pz;
            const float bx = w.caves[size_t(b)].x - px, bz = w.caves[size_t(b)].z - pz;
            return ax * ax + az * az < bx * bx + bz * bz;
        });
        g_cave_at = step > 0 ? 0 : int(w.caves.size()) - 1;
        g_cave_from[0] = px; g_cave_from[1] = pz;
    } else {
        const int n = int(w.caves.size());
        g_cave_at = ((g_cave_at + step) % n + n) % n;
    }
    const worldgen::SeedWorld::Cave& c = w.caves[size_t(g_cave_order[size_t(g_cave_at)])];
    const float yaw = std::atan2(c.hx, c.hz);   // forward is (sin yaw, cos yaw)
    if (g_walk) {
        // On the ground just outside the bowl, facing in.
        const float back = w.entrances[size_t(c.seg_begin)].ra * 1.8f + 2.0f;
        const float x = c.x - c.hx * back, z = c.z - c.hz * back;
        g_physics.place_character(x, g_renderer.world().height(x, z) + 1.0f, z);
        g_char_yaw = yaw;
        g_camera.yaw = yaw;
        g_have_prev_feet = false;
    } else {
        g_camera.x = c.x - c.hx * 25.0f;
        g_camera.z = c.z - c.hz * 25.0f;
        g_camera.y = c.y + 12.0f;
        g_camera.yaw = yaw;
        g_camera.pitch = -0.35f;
    }
    const float dx = c.x - g_cave_from[0], dz = c.z - g_cave_from[1];
    std::snprintf(g_tree_msg, sizeof g_tree_msg, "cave %d/%d: %s, %.0f m tunnel, floor %.0f m down, %.0f m from start",
                  g_cave_at + 1, int(w.caves.size()), g_renderer.world().table()[size_t(c.biome)].name.c_str(),
                  c.length, c.y - c.floor_y, std::sqrt(dx * dx + dz * dz));
}

// --- The player's survival (engine/player): health, stamina, food, the
// inventory, what is in hand and the game's clock. Loaded in every mode (a
// --shot --ui shows a fresh game's HUD); RUN only by the window loop, where
// the clock moves and the body spends stamina. Headless modes keep the clock
// where --time put it.
engine::player::ItemTable g_items;
engine::player::RecipeTable g_recipes;
// What the player can build (ADR-009 phase 2). The piece table and the
// structures map live here, as the felling does: the renderer owns only
// the draw.
engine::build::PieceTable  g_pieces;
engine::build::Structures  g_structures;
engine::build::Placement   g_placement;
engine::build::Ghost       g_ghost;
bool  g_build_ok = false;       // game/data/pieces.json loaded and the draw is up
// Which BUILD recipe is in hand, as a RECIPE INDEX and not a position in
// the menu below: the menu is rebuilt whenever discovery moves, and a
// position would quietly come to mean a different piece the moment a new
// recipe was learned earlier in the table.
int   g_build_recipe = -1;
int   g_build_turn = 0;         // the player's own rotation, 22.5 degree steps
bool  g_build_free = false;     // Alt: free placement while held
engine::build::SnapMode g_snap_mode = engine::build::SnapMode::Snap;   // Q toggles it
std::vector<int> g_build_menu;  // the known build recipes, in table order
uint32_t g_build_placed = 0;    // the last piece put down (reports)
// What each placed piece cost, so taking it back can give it all back.
// Not saved: a loaded structure refunds by its piece's own recipe instead.
std::unordered_map<uint32_t, int> g_build_recipe_of;
const float kBuildReach = 5.0f;
bool g_want_build = false, g_want_unbuild = false;
engine::player::Survival  g_surv;
bool  g_surv_ok = false;        // game/data/items.json loaded
bool  g_recipes_ok = false;     // game/data/recipes.json too: crafting is on
bool  g_surv_run = false;       // the window loop is running it
float g_tree_hit_quiet = 10.0f; // seconds since a log last hit the player
std::vector<std::string> g_hud_msgs;   // the HUD's message line, drained by the script
std::string g_prompt;           // what E would do now
bool  g_jump_was_down = false;
float g_jump_window = 0.0f;     // seconds a paid-for jump stays asked for
bool  g_torch_in_hand = false;  // the equipped torch, as last handed to the renderer
// The player as creatures hear and see them (engine/player/stealth.h,
// docs/adr-007-*): crouch (Left Ctrl toggles, on land), and this frame's
// noisy events, gathered where they happen and handed over once a frame.
engine::player::Stealth g_stealth;
bool  g_ev_jumped = false, g_ev_swung = false, g_ev_dug = false;
bool  g_stealth_air = false;    // airborne last frame (a landing ends it)
float g_stealth_peak = 0.0f;    // the feet's highest point since leaving the ground

std::string lower_case(std::string t) {
    for (char& c : t) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return t;
}

// A message for the player: the HUD's line, and the window title's.
void hud_say(const std::string& m) {
    g_hud_msgs.push_back(m);
    if (g_hud_msgs.size() > 32) g_hud_msgs.erase(g_hud_msgs.begin());
    std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s", m.c_str());
}

void drain_survival_messages() {
    for (const std::string& m : g_surv.take_messages()) hud_say(m);
}

// Shoving a felled log out of the way. Jolt's character pushes a dynamic
// body with at most mMaxStrength, and its default 100 N moves nothing made
// of wood. Walking into one gives `push_newtons`, a nudge; keep at it and it
// builds to `heave_newtons` over `heave_ramp_s` -- setting your shoulder to
// it -- and that costs stamina by the weight being strained against, so you
// cannot lean on a tonne of oak indefinitely. Out of stamina there is only
// the nudge. The strength is set for the step about to run and the lean is
// read from the step before it, which is a frame of lag on a ramp that takes
// the best part of a second.
float g_heave = 0.0f;        // 0 a nudge .. 1 a full heave
float g_heave_mass = 0.0f;   // what it was last leaning on, kg, for a report
// A log you can just about roll: the weight heave_cost is quoted at.
const float kHeaveRefMass = 400.0f;

void push_frame(float dt) {
    const engine::player::PlayerTuning& t = g_items.tuning;
    const engine::PhysicsWorld::Push& p = g_physics.push();
    g_heave_mass = p.on ? p.mass : 0.0f;
    const bool spent = g_surv_run && g_surv.stamina() <= 0.5f;
    if (p.on && !spent) {
        g_heave = (std::min)(1.0f, g_heave + dt / (std::max)(0.05f, t.heave_ramp_s));
        if (g_surv_run) {
            const float k = (std::min)(2.0f, (std::max)(0.4f, p.mass / kHeaveRefMass));
            g_surv.drain(t.heave_cost * k * g_heave * dt);
        }
    } else {
        g_heave = (std::max)(0.0f, g_heave - dt / 0.3f);
    }
    g_physics.set_push_strength(t.push_newtons + (t.heave_newtons - t.push_newtons) * g_heave);
    g_physics.set_bump_transfer(t.bump_transfer);
}

// 1-8, or a right click in the inventory: eat, equip, put away.
// Is the jackhammer in hand? Digging is a TOOL, not a mouse button
// (ADR-009 decision 13): what the hands do is the equipped tool's business.
bool dig_in_hand() {
    return g_surv_ok && g_surv.hand() == engine::player::ToolUse::Dig;
}

void use_hotbar_slot(int slot) {
    if (!g_surv_ok) return;
    const std::string m = g_surv.use_slot(slot);
    if (!m.empty()) hud_say(m);
    drain_survival_messages();
}

// --- What the UI is told about crafting and the journal (ADR-009) -------
// Only KNOWN recipes are listed, since the whole point of the discovery
// rule is that you cannot see what you have not met. Each carries what it
// needs and what the player has of it, so the script never has to work out
// "Wood 2 / 3" from the inventory itself.
int  build_recipe_in_hand();   // below, with the rest of the build layer
void build_refresh_menu();

// The known recipes, one half of the table at a time: `want_builds` false
// is the inventory's crafting column, true is the hammer's build menu. A
// piece is PLACED and never made into the bag, so the two lists are
// disjoint by construction and neither has to explain the other's rows --
// the crafting column used to carry every wall with "That is built, not
// crafted" on it, which is a list of things you cannot do.
std::vector<engine::ui::RecipeView> recipe_views(bool want_builds) {
    std::vector<engine::ui::RecipeView> out;
    if (!g_surv_ok || !g_recipes_ok) return out;
    // The menu decides what is in hand, and it is rebuilt here rather
    // than relied on: the build frame refreshes it every frame, but the
    // UI can ask before the first one has run.
    if (want_builds) build_refresh_menu();
    const int in_hand = want_builds ? build_recipe_in_hand() : -1;
    for (int i = 0; i < g_recipes.size(); ++i) {
        if (!g_surv.known(i)) continue;
        const engine::player::RecipeDef& d = g_recipes[i];
        if (d.hidden) continue;
        if (d.builds() != want_builds) continue;
        // A piece the table does not describe cannot be built or shown.
        if (want_builds && (!g_build_ok || g_pieces.find(d.piece) < 0)) continue;
        engine::ui::RecipeView v;
        v.selected = i == in_hand;
        v.id = d.id;
        v.name = d.name;
        v.description = d.description;
        v.category = d.category;
        v.station = d.station;
        v.output = d.builds() ? d.piece : d.item;
        v.count = d.count;
        v.builds = d.builds();
        const engine::player::CraftResult c = want_builds ? g_surv.can_build(i) : g_surv.can_craft(i);
        v.can_make = c == engine::player::CraftResult::Ok;
        if (!v.can_make) v.blocked = engine::player::Survival::craft_message(c);
        for (const engine::player::Ingredient& g : d.cost) {
            engine::ui::RecipeCostView cv;
            cv.id = g.item;
            cv.need = g.count;
            const int it = g_items.find(g.item);
            cv.name = it >= 0 ? g_items[it].name : g.item;
            cv.have = it >= 0 ? g_surv.inventory().count_of(it) : 0;
            v.cost.push_back(cv);
        }
        out.push_back(v);
    }
    return out;
}

engine::ui::JournalView journal_view(const engine::player::JournalEntry& e) {
    engine::ui::JournalView v;
    v.game_seconds = e.game_seconds;
    v.day = int(e.game_seconds / 86400.0) + 1;
    v.hour = float(std::fmod(e.game_seconds, 86400.0) / 3600.0);
    v.cat = engine::player::journal_cat_name(e.cat);
    v.text = e.text;
    v.subject = e.subject;
    v.toast = e.toast;
    return v;
}

// Newest first; `count` 0 is all of it.
std::vector<engine::ui::JournalView> journal_views(int count) {
    std::vector<engine::ui::JournalView> out;
    if (!g_surv_ok) return out;
    const std::vector<engine::player::JournalEntry>& e = g_surv.journal().entries();
    const size_t want = count > 0 && size_t(count) < e.size() ? size_t(count) : e.size();
    for (size_t i = 0; i < want; ++i) out.push_back(journal_view(e[e.size() - 1 - i]));
    return out;
}

// F10: walk (third person) or fly.
void toggle_walk() {
    g_walk = !g_walk;
    if (g_walk) {
        // Drop in where the camera is, so the first frames are a
        // short fall rather than a long one.
        g_physics.place_character(g_camera.x, g_camera.y, g_camera.z);
        g_char_yaw = g_camera.yaw;
        g_have_prev_feet = false;
    }
    g_surv.reset_fall();
    g_crouch = false;
    g_stealth_air = false;
}

// Wood the felling layer has just left on the ground, and the drops' own
// frame. A log chopped into rounds does not leave the rounds any more
// (ADR-009 decision 12b): the rounds fade out over kBilletFade and a
// BUNDLE is left in each one's place -- the same object a destroyed
// building piece will leave, so wood looks like wood whatever made it.
void drops_frame(float dt) {
    for (const engine::TreeFelling::Dropped& g : g_felling.dropped()) {
        g_renderer.drops().add(g_felling.tuning().wood_item, g.wood, g.pos,
                               g_renderer.game_time());
        // The round coming apart: chips where it was, thrown upward and
        // outward, so the swap from geometry to bundle is covered by
        // something happening rather than a thing blinking out.
        const float up[3] = {0.0f, 1.0f, 0.0f};
        g_renderer.emit_particles("wood_chip", g.pos, up);
    }
    g_felling.clear_dropped();
    g_renderer.drops().update(dt, g_renderer.game_time());
}

// --- Building (ADR-009 phase 2) ----------------------------------------

bool hammer_in_hand() {
    return g_surv_ok && g_surv.hand() == engine::player::ToolUse::Hammer;
}

// The BUILD recipes the player knows, in table order: what the wheel
// cycles through. Rebuilt whenever discovery moves, which is cheap and
// happens a handful of times a session.
void build_refresh_menu() {
    g_build_menu.clear();
    if (!g_recipes_ok || !g_build_ok) return;
    for (int i = 0; i < g_recipes.size(); ++i) {
        const engine::player::RecipeDef& d = g_recipes[i];
        if (!d.builds() || d.hidden || !g_surv.known(i)) continue;
        if (g_pieces.find(d.piece) < 0) continue;
        g_build_menu.push_back(i);
    }
    bool still = false;
    for (size_t i = 0; i < g_build_menu.size(); ++i)
        if (g_build_menu[i] == g_build_recipe) { still = true; break; }
    if (!still) g_build_recipe = g_build_menu.empty() ? -1 : g_build_menu[0];
}

int build_recipe_in_hand() { return g_build_recipe; }

// What the build menu's click does (engine.build_select): put that piece
// in the hammer's hand. A named function rather than the host lambda, so
// --build-test can drive the same code with no UI up.
void build_select(const std::string& id) {
    if (!g_recipes_ok) return;
    const int r = g_recipes.find(id);
    for (size_t i = 0; i < g_build_menu.size(); ++i)
        if (g_build_menu[i] == r) { g_build_recipe = r; return; }
}

// Shift + wheel's quick-swap: a step through the menu from whatever is
// in hand, without opening anything. (The bare wheel TURNS the ghost.)
void build_step(int by) {
    const int n = int(g_build_menu.size());
    if (n <= 0) return;
    int at = 0;
    for (int i = 0; i < n; ++i)
        if (g_build_menu[size_t(i)] == g_build_recipe) { at = i; break; }
    g_build_recipe = g_build_menu[size_t(((at + by) % n + n) % n)];
}

// Where the player's hands are, and where they are looking from: the
// camera for the RAY, the head for the REACH. In third person those are
// metres apart, which is the whole of the drops' pick-up lesson.
void build_aim_from(engine::build::Aim& a) {
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    for (int k = 0; k < 3; ++k) { a.eye[k] = eye[k]; a.dir[k] = fwd[k]; a.hand[k] = hand[k]; }
    a.reach = kBuildReach;
    a.turn = g_build_turn;
    // Alt is a momentary override of whatever Q has chosen: holding a key
    // is right for "just this once", a mode is right for "from now on".
    a.mode = g_build_free ? engine::build::SnapMode::Free : g_snap_mode;
    float hit[3];
    float dist = 0.0f;
    // LONG ENOUGH TO REACH THE FAR SIDE OF THE HAND'S REACH, which in
    // third person is the camera distance further along the ray. It was
    // a flat reach + 4 m, and the camera sits 4.5 m back by default and
    // as far as 18 m on the wheel -- so the ground more than a few
    // metres ahead of the player was simply not found, and zoomed out
    // none of it was. `Placement` clamps the hit to the real reach; this
    // only has to find the surface.
    float back = 0.0f;
    for (int k = 0; k < 3; ++k) back += (hand[k] - eye[k]) * (hand[k] - eye[k]);
    back = std::sqrt(back);
    a.has_ground = g_renderer.aim_terrain(eye, fwd, back + kBuildReach + 1.0f, hit, dist);
    if (a.has_ground) for (int k = 0; k < 3; ++k) a.ground[k] = hit[k];
}

// A PIECE CAME OR WENT, so four other systems have to hear about it
// (ADR-009 decision 8, phase 3): the navmesh (or a creature walks through
// the wall), the near field's fill and the sky-access flood (or the probes
// light the inside with open sky), and the grass (or it grows through the
// floor). `Structures` bumps its generation on place / remove / damage and
// nothing else may touch the map, so there is exactly one place to drain
// and exactly one place to hang this off.
//
// Drained once and handed to all four, the way a dig's box is. It is a
// free function rather than something inside build_frame because the
// headless modes place pieces without a ghost. (Defined below, where the
// navmesh is.) Returns the number of boxes it handed on, for the reports.
size_t build_world_changed();

// The ghost, once a frame: what would be placed and whether it may be.
void build_frame(float dt) {
    (void)dt;
    if (!g_build_ok) return;
    build_world_changed();
    g_build_free = (GetKeyState(VK_MENU) & 0x8000) != 0;   // Alt: free placement
    build_refresh_menu();
    const float at[3] = {g_walk ? g_feet[0] : g_camera.x, g_walk ? g_feet[1] : g_camera.y,
                         g_walk ? g_feet[2] : g_camera.z};
    g_structures.update(at);
    g_renderer.set_structures(&g_structures);
    // THE STATIONS IN REACH, every frame, for the whole survival layer:
    // the crafting column's rows, and take_for_build's own gate when the
    // hammer puts a wall up. Placement asks `station_for` separately,
    // because a piece also has to be in reach of the bench; this is the
    // player-only half, and it is what makes a workbench mean anything to
    // a recipe. Without it nothing with a `station` could ever be made --
    // the torch included.
    if (g_surv_ok) {
        std::vector<std::pair<std::string, int> > st;
        g_structures.stations_near(at, st);
        g_surv.set_stations(st);
    }
    g_ghost = engine::build::Ghost();
    const int r = build_recipe_in_hand();
    if (!hammer_in_hand() || !g_captured || g_paused || r < 0) {
        g_renderer.set_ghost(nullptr);
        return;
    }
    engine::build::Aim a;
    a.type = g_pieces.find(g_recipes[r].piece);
    a.station = g_recipes[r].station;
    build_aim_from(a);
    g_ghost = g_placement.solve(a);
    // Can it be paid for? Asked last, because "no wood" should not hide
    // "it would go through something".
    if (g_ghost.ok) {
        const engine::player::CraftResult c = g_surv.can_build(r);
        if (c == engine::player::CraftResult::Missing) {
            g_ghost.ok = false;
            g_ghost.why = "not enough materials";
        }
    }
    g_renderer.set_ghost(&g_ghost);
}

// Left click with the hammer: pay for it and put it there.
void build_place() {
    const int r = build_recipe_in_hand();
    if (r < 0) { hud_say("Nothing to build yet"); return; }
    if (!g_ghost.ok) {
        hud_say(g_ghost.why.empty() ? std::string("Cannot build there") : g_ghost.why);
        return;
    }
    const engine::player::CraftResult c = g_surv.take_for_build(r);
    if (c != engine::player::CraftResult::Ok) {
        hud_say(engine::player::Survival::craft_message(c));
        return;
    }
    const uint32_t id = g_structures.place(g_ghost.type, g_ghost.pos, g_ghost.rot,
                                           g_surv.game_seconds(), g_ghost.grounded);
    if (!id) {
        g_surv.refund(r);
        hud_say("Cannot build there");
        return;
    }
    g_build_placed = id;
    g_build_recipe_of[id] = r;      // what to give back if it comes down
    // THE FACING CARRIES OVER to the next piece, and the wheel is FOLDED
    // INTO IT and reset: the pose just placed already holds the turn, so
    // leaving the dial where it was would apply it twice and every piece
    // in a run would come out a notch further round.
    g_placement.keep_facing(g_ghost.rot);
    g_build_turn = 0;
    const engine::build::PieceDef& pd = g_pieces[g_ghost.type];
    if (pd.station.is) {
        g_surv.journal().add(g_surv.game_seconds(), engine::player::JournalCat::Build,
                             "Raised a " + lower_case(pd.name) + ".", std::string(), true);
    }
    hud_say("Built " + lower_case(pd.name));
    // The navmesh is NOT told yet: stamping a building into it is phase 3
    // (ADR-009 decision 8), along with the near field and the sky-access
    // flood. Until then a creature walks through a wall.
}

// Right click with the hammer: take it back, in full.
void build_remove() {
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    uint32_t id = 0;
    float dist = 0.0f;
    if (!g_structures.aim(eye, fwd, hand, kBuildReach, id, dist)) {
        hud_say("Nothing of yours in reach");
        return;
    }
    const engine::build::Placed* q = g_structures.find(id);
    const std::string name = q ? g_pieces[q->type].name : std::string("piece");
    std::unordered_map<uint32_t, int>::iterator it = g_build_recipe_of.find(id);
    if (it != g_build_recipe_of.end()) {
        g_surv.refund(it->second);
        g_build_recipe_of.erase(it);
    }
    g_structures.remove(id);
    hud_say("Took back the " + lower_case(name));
}

// E: a bundle of wood under the crosshair, else a round of firewood, else
// the ripe forage plant there, else a glowing mushroom.
void pick_up() {
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    engine::Drops::Pick dp;
    if (g_renderer.drops().aim(eye, fwd, hand, kPickReach, 0.0f, dp)) {
        const int item = g_items.find(dp.item);
        if (item < 0) { hud_say("items.json does not list " + dp.item); return; }
        // g_surv_ok, not g_surv_run, as the forage and mushroom branches
        // below: a headless mode with the item table loaded can pick a
        // bundle up, which is what lets --fell drive THIS function rather
        // than stand in for it.
        const int room = g_surv_ok ? g_surv.inventory().room_for(item) : 0;
        if (room <= 0) { hud_say("Your inventory is full"); return; }
        const int n = g_renderer.drops().take(dp.id, room);
        if (n <= 0) return;
        const int left = g_surv_ok ? g_surv.give(item, n) : 0;
        hud_say("+" + std::to_string(n - left) + " " + g_items[item].name);
        return;
    }
    engine::TreeFelling::Pick wp;
    if (g_felling.aim_wood(hand, fwd, kPickReach, wp)) {
        const int item = g_items.find(g_felling.tuning().wood_item);
        if (item < 0) { hud_say("items.json does not list " + g_felling.tuning().wood_item); return; }
        if (g_surv_run && g_surv.inventory().room_for(item) <= 0) { hud_say("Your inventory is full"); return; }
        const int n = g_felling.take_wood(wp.key);
        if (n <= 0) return;
        const int left = g_surv_run ? g_surv.give(item, n) : 0;
        hud_say("+" + std::to_string(n - left) + " " + g_items[item].name +
                (left > 0 ? " (inventory full)" : ""));
        return;
    }
    engine::Forage::Hit fh;
    if (g_renderer.aim_forage(eye, fwd, hand, kPickReach, fh)) {
        const engine::Forage::Species& sp = g_renderer.forage().species(fh.species);
        const int item = g_items.find(sp.item);
        if (item < 0) { hud_say(sp.name + " gives " + sp.item + ", which items.json does not list"); return; }
        if (g_surv.inventory().room_for(item) <= 0) { hud_say("Your inventory is full"); return; }
        const int n = g_renderer.forage().pick(fh.id, g_renderer.game_time());
        const int left = g_surv.give(item, n);
        hud_say("+" + std::to_string(n - left) + " " + g_items[item].name + (left > 0 ? " (inventory full)" : ""));
        return;
    }
    const int item = g_items.find(g_renderer.mushrooms().config().item);
    if (item >= 0 && g_surv.inventory().room_for(item) <= 0) { hud_say("Your inventory is full"); return; }
    if (g_renderer.pick_mushroom(eye, fwd, hand, kPickReach)) {
        if (item >= 0) {
            g_surv.give(item, 1);
            hud_say("+1 " + g_items[item].name);
        } else {
            hud_say("picked a glowing mushroom");
        }
    } else {
        hud_say("Nothing to pick up in reach");
    }
}

// What E would pick, for the HUD's prompt. Cheap when nothing is near:
// Forage::aim looks at the plants within reach before any ray is marched.
void update_prompt() {
    g_prompt.clear();
    if (!g_captured || g_paused) return;
    // With the hammer out the crosshair is the BUILD line: what is in
    // hand, and why it cannot go where you are pointing. The build menu
    // (right mouse) is where the piece is chosen; this is what the wheel's
    // quick-swap changed to, and the reason the ghost is red.
    if (hammer_in_hand()) {
        const int r = build_recipe_in_hand();
        if (r < 0) {
            g_prompt = "Nothing to build yet -- [right] build menu";
        } else {
            g_prompt = g_recipes[r].name;
            g_prompt += "   (snap: ";
            g_prompt += engine::build::snap_mode_name(g_build_free ? engine::build::SnapMode::Free
                                                                   : g_snap_mode);
            g_prompt += g_ghost.snapped ? ", joined" : "";
            g_prompt += ")";
            if (!g_ghost.ok && !g_ghost.why.empty()) g_prompt += " -- " + g_ghost.why;
            else
                g_prompt += "   [click] build   [wheel] turn   [Q] snap   [right] menu";
        }
        return;
    }
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    engine::Drops::Pick dp;
    if (g_renderer.drops().aim(eye, fwd, hand, kPickReach, 0.0f, dp)) {
        const int item = g_items.find(dp.item);
        g_prompt = "[E] Pick up " + std::to_string(dp.count) + " " +
                   (item >= 0 ? lower_case(g_items[item].name) : dp.item);
        return;
    }
    engine::TreeFelling::Pick wp;
    if (g_felling.aim_wood(hand, fwd, kPickReach, wp)) {
        g_prompt = "[E] Pick up wood";
        return;
    }
    engine::Forage::Hit fh;
    if (g_renderer.aim_forage(eye, fwd, hand, kPickReach, fh)) {
        const engine::Forage::Species& sp = g_renderer.forage().species(fh.species);
        const int item = g_items.find(sp.item);
        g_prompt = "[E] Pick " + lower_case(item >= 0 ? g_items[item].name : sp.name);
    }
}

// A frame of the player as creatures perceive them: what the body did, this
// frame's noisy events, and the light on them (ADR-007).
void stealth_frame(float dt) {
    engine::player::StealthInput in;
    in.body = g_walk;
    if (g_walk) {
        const engine::Medium md = g_physics.medium();
        in.speed = g_char_speed;
        in.crouching = g_crouch;
        in.swimming = md == engine::Medium::Swimming;
        in.wading = md == engine::Medium::Wading;
        in.grounded = g_physics.character_supported();
        in.jumped = g_ev_jumped;
        in.swung = g_ev_swung;
        in.dug = g_ev_dug;
        // A landing: the drop from the highest point since the feet left.
        const bool air = !in.grounded && !in.swimming && !in.wading;
        if (air) {
            if (!g_stealth_air || g_feet[1] > g_stealth_peak) g_stealth_peak = g_feet[1];
        } else if (g_stealth_air) {
            in.landed_m = (std::max)(0.0f, g_stealth_peak - g_feet[1]);
        }
        g_stealth_air = air;
        const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
        in.lux = g_renderer.illuminance_at(chest);
    }
    g_ev_jumped = g_ev_swung = g_ev_dug = false;
    g_stealth.update(dt, in);
}

// --- Creatures (engine/mobs, ADR-007) -----------------------------------------
// The table (game/data/creatures.json), the zones and their creatures, and an
// animator per drawn creature (presentation: not saved, made on first sight).
engine::mobs::CreatureTable g_creature_table;
engine::mobs::Creatures     g_creatures;
bool  g_creatures_ok = false;
std::unordered_map<uint32_t, engine::CharacterAnimator> g_mob_anim;
engine::mobs::Locomotion    g_loco;          // paths, bodies near the player, the mesh beyond
bool  g_mob_wander = true;                   // the stand-in behaviour for kinds with no script
engine::mobs::Minds g_minds;                 // perception and the Lua behaviours
bool  g_minds_ok = false;
engine::mobs::Combat g_combat;               // blows: windups, what lands, what the axe hits
engine::player::Swing g_swing;               // the player's own: it lands at the clip's impact
float g_hurt = 0.0f;                         // the screen's red, 1 at a blow, fading over kHurtFade
const float kHurtFade = 0.8f;                // seconds
uint32_t g_killed = 0;                       // creatures killed this session (the reports)

// --- The navmesh (engine/nav, ADR-007 decision 4) ------------------------------
// Tiles within kNavRadius of the player, built from the field on workers.
engine::nav::NavWorld g_nav;
bool  g_nav_ok = false;
const float kNavRadius = 192.0f;   // the active zones' 128 m and room for a path out of them
std::vector<engine::nav::Obstacle> g_nav_extra;     // obstacles a test lays (--nav-report)
std::unordered_map<uint64_t, bool> g_nav_logs;      // felled piece key -> at rest, as last seen

// What a tile needs from engine state (main thread): the trunks, rocks,
// stumps and resting logs in its box, and a copy of the edited bricks.
void gather_nav(engine::nav::TileInput& in) {
    const float x0 = float(in.tx) * in.size - 4.0f, x1 = float(in.tx + 1) * in.size + 4.0f;
    const float z0 = float(in.tz) * in.size - 4.0f, z1 = float(in.tz + 1) * in.size + 4.0f;
    auto inside = [&](float x, float z, float r) { return x + r >= x0 && x - r <= x1 && z + r >= z0 && z - r <= z1; };
    if (g_renderer.trees_on() && g_renderer.trees().ready()) {
        const engine::TreeRenderer& tr = g_renderer.trees();
        for (const worldgen::TreeInstance& t : g_renderer.tree_field().standing()) {
            if (!inside(t.x, t.z, 3.0f)) continue;
            const engine::TreeLook& lk = tr.look(t.species);
            const float sc = t.height / lk.nominal_height;
            engine::nav::Obstacle o;
            o.a[0] = o.b[0] = t.x;
            o.a[2] = o.b[2] = t.z;
            o.a[1] = t.y - 0.5f;
            o.b[1] = t.y + 3.0f;
            // The trunk, widened part way to the root flare at the ground.
            o.r = tr.model(t.species, t.variant).trunk_radius * sc * (1.0f + 0.4f * lk.roots);
            in.obstacles.push_back(o);
        }
    }
    for (const worldgen::RockInstance& rk : g_renderer.rock_field().rocks()) {
        if (!inside(rk.x, rk.z, rk.size)) continue;
        engine::nav::Obstacle o;
        o.a[0] = o.b[0] = rk.x;
        o.a[2] = o.b[2] = rk.z;
        o.a[1] = rk.ground - 0.5f;
        // Boulders are flattened balls, outcrops wide low boxes.
        o.b[1] = rk.y + rk.size * (rk.kind == 0 ? 0.6f : 0.45f);
        o.r = rk.size * 0.5f;
        in.obstacles.push_back(o);
    }
    std::vector<engine::TreeFelling::Shape> sh;
    g_felling.shapes(sh);
    for (const engine::TreeFelling::Shape& f : sh) {
        if (f.capsule && !f.resting) continue;   // rolling: steered round, stamped when it stops
        if (!inside(f.a[0], f.a[2], f.r + 20.0f)) continue;
        engine::nav::Obstacle o;
        o.capsule = f.capsule;
        std::memcpy(o.a, f.a, sizeof o.a);
        std::memcpy(o.b, f.b, sizeof o.b);
        o.r = f.r;
        in.obstacles.push_back(o);
    }
    for (const engine::nav::Obstacle& o : g_nav_extra) in.obstacles.push_back(o);
    // What the player has built (ADR-009 decision 8, phase 3): the hulls,
    // in the world, for the worker to rasterise. The gather is the main
    // thread's, as the trunks' and the bricks' are, so the worker never
    // touches the piece map while a placement is changing it.
    {
        const float blo[3] = {x0, -1e5f, z0}, bhi[3] = {x1, 1e5f, z1};
        g_structures.hull_triangles(blo, bhi, in.build_verts, in.build_tris);
    }
    const float brick_m = float(engine::kBrickSide) * engine::kEditVoxel;
    for (const auto& b : g_renderer.edits().all()) {
        const float bx = float(b.first.x) * brick_m, bz = float(b.first.z) * brick_m;
        if (bx + brick_m < x0 || bx > x1 || bz + brick_m < z0 || bz > z1) continue;
        in.bricks.push_back(std::make_pair(b.first, std::make_shared<engine::Brick>(b.second)));
    }
}

size_t build_world_changed() {
    static std::vector<float> boxes;
    g_structures.take_changed(boxes);
    const size_t n = boxes.size() / 6;
    for (size_t i = 0; i + 5 < boxes.size(); i += 6) {
        const float lo[3] = {boxes[i], boxes[i + 1], boxes[i + 2]};
        const float hi[3] = {boxes[i + 3], boxes[i + 4], boxes[i + 5]};
        g_renderer.build_changed(lo, hi);
        if (g_nav_ok) g_nav.invalidate_box(lo, hi);
    }
    boxes.clear();
    return n;
}

void nav_invalidate_around(const float c[3], float r) {
    const float lo[3] = {c[0] - r, c[1] - r, c[2] - r}, hi[3] = {c[0] + r, c[1] + r, c[2] + r};
    g_nav.invalidate_box(lo, hi);
}

// A frame of the navmesh: rebuild where a felled log came to rest or started
// to roll, then stream the tiles round the player.
void nav_frame() {
    if (!g_nav_ok) return;
    static std::vector<engine::TreeFelling::Shape> sh;
    g_felling.shapes(sh);
    std::unordered_map<uint64_t, bool> now;
    for (const engine::TreeFelling::Shape& f : sh) {
        if (!f.capsule) continue;
        now[f.id] = f.resting;
        const auto it = g_nav_logs.find(f.id);
        if (it == g_nav_logs.end() || it->second != f.resting) {
            const float lo[3] = {(std::min)(f.a[0], f.b[0]) - f.r, (std::min)(f.a[1], f.b[1]) - f.r,
                                 (std::min)(f.a[2], f.b[2]) - f.r};
            const float hi[3] = {(std::max)(f.a[0], f.b[0]) + f.r, (std::max)(f.a[1], f.b[1]) + f.r,
                                 (std::max)(f.a[2], f.b[2]) + f.r};
            g_nav.invalidate_box(lo, hi);
        }
    }
    g_nav_logs.swap(now);
    const float x = g_walk ? g_feet[0] : g_camera.x, z = g_walk ? g_feet[2] : g_camera.z;
    g_nav.update(x, z, kNavRadius);
}

// The blended weight of biome b at (x, z): layer 4's own weights.
float biome_weight_at(float x, float z, int b) {
    const engine::WorldGpu& wg = g_renderer.world();
    int bio[4];
    float bw[4];
    const int n = worldgen::biome_mix(wg.world(), wg.params(), x, z, bio, bw);
    float s = 0.0f;
    for (int i = 0; i < n; ++i)
        if (bio[i] == b) s += bw[i];
    return s;
}

// Ground a creature can stand on at (x, z): dry, under a 0.6 slope, out of
// channels and cave mouths, and not on a trunk or rock where physics has
// them (within 40 m of the player). The 2.5D generated height: phase 3's
// navmesh, built from the edited field, replaces this.
bool creature_ground(float x, float z, float& y) {
    const engine::WorldGpu& wg = g_renderer.world();
    y = wg.height(x, z);
    // On the navmesh where it has a tile (walkable, dry): a creature spawns
    // where it can walk, edits, trunks, rocks and logs included.
    if (g_nav_ok && g_nav.has_tile(x, z)) {
        const float p[3] = {x, y, z}, ext[3] = {0.3f, 4.0f, 0.3f};
        float q[3];
        if (!g_nav.nearest(p, ext, engine::nav::kFlagWalk, q)) return false;
        if (std::fabs(q[0] - x) > 0.3f || std::fabs(q[2] - z) > 0.3f) return false;
        y = q[1];
        return true;
    }
    if (y < wg.table().sea_level + 0.3f) return false;
    const float e = 1.0f;
    const float gx = (wg.height(x + e, z) - wg.height(x - e, z)) / (2.0f * e);
    const float gz = (wg.height(x, z + e) - wg.height(x, z - e)) / (2.0f * e);
    if (gx * gx + gz * gz > 0.36f) return false;
    float rw = 0.0f, rd = 0.0f;
    const float rdist = worldgen::nearest_river(wg.world(), wg.params(), x, z, rw, rd);   // rw set by the call: read after
    if (rdist < rw + 1.5f) return false;
    if (worldgen::cave_mouth_near(wg.world(), x, z, 4.0f)) return false;
    const float from[3] = {x, y + 3.0f, z}, down[3] = {0.0f, -1.0f, 0.0f};
    int prop = 0;
    if (g_physics.probe_ray(from, down, 6.0f, prop) >= 0.0f && prop) return false;
    return true;
}

// Whether the player could see a body with these feet and head from `cam`:
// in the view widened by 10 degrees, and a clear physics ray to either.
bool player_could_see(const engine::Camera& cam, float aspect, const float feet[3], const float head[3]) {
    float f[3], r[3], u[3];
    cam.basis(f, r, u);
    const float eye[3] = {cam.x, cam.y, cam.z};
    const float kWiden = 10.0f * 0.017453293f;
    const float tv = std::tan(std::atan(0.5773503f) + kWiden);        // 60 degrees vertical (fill_view)
    const float th = std::tan(std::atan(0.5773503f * aspect) + kWiden);
    auto in_view = [&](const float p[3]) {
        const float d[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
        const float zf = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        if (zf <= 0.0f) return false;
        const float xr = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / zf;
        const float yu = (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / zf;
        return std::fabs(xr) <= th && std::fabs(yu) <= tv;
    };
    if (!in_view(feet) && !in_view(head)) return false;
    auto clear = [&](const float p[3]) {
        const float d[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
        const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len < 0.5f) return true;
        const float dir[3] = {d[0] / len, d[1] / len, d[2] / len};
        int prop = 0;
        return g_physics.probe_ray(eye, dir, len - 0.3f, prop) < 0.0f;
    };
    return clear(head) || clear(feet);
}

engine::mobs::SpawnEnv creature_env(const engine::Camera& cam, float aspect) {
    engine::mobs::SpawnEnv env;
    env.ground = creature_ground;
    env.biome_weight = biome_weight_at;
    env.visible = [cam, aspect](const float feet[3], const float head[3]) {
        return player_could_see(cam, aspect, feet, head);
    };
    return env;
}

// Everything standing in the ground cover this frame. A capsule each, swept
// from last frame's place to this one where the thing moves fast enough to
// leave gaps between stamps.
void stamp_trample() {
    engine::TrampleMap& tm = g_renderer.trample();
    if (!tm.ready()) return;

    // The player. Their feet move up to 13 cm a frame at a sprint, which is
    // a quarter of the stamp's own width, so the sweep is what makes a trail
    // rather than a dotted line.
    if (g_walk) {
        const float x0 = g_have_last_feet ? g_last_feet[0] : g_feet[0];
        const float z0 = g_have_last_feet ? g_last_feet[1] : g_feet[2];
        tm.add(x0, z0, g_feet[0], g_feet[2], kPushRadius, kPushStrength);
    }

    // Creatures, nearest first, as far out as blades draw -- past that the
    // clump cards carry the ground and a trail is under a pixel. Their width
    // is the body capsule combat and the navmesh use, so a large one lays a
    // wider path than a small one without a number of its own.
    if (g_creatures_ok) {
        static std::unordered_map<uint32_t, std::pair<float, float> > last;
        std::unordered_map<uint32_t, std::pair<float, float> > now;
        const std::vector<engine::mobs::Mob>& live = g_creatures.live();
        std::vector<size_t> order(live.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        const float* from = g_walk ? g_feet : nullptr;
        if (from) {
            auto d2 = [&](size_t i) {
                const float dx = live[i].pos[0] - from[0], dz = live[i].pos[2] - from[2];
                return dx * dx + dz * dz;
            };
            std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d2(a) < d2(b); });
        }
        int done = 0;
        for (size_t k = 0; k < order.size(); ++k) {
            const engine::mobs::Mob& m = live[order[k]];
            if (m.kind < 0 || size_t(m.kind) >= g_creature_table.kinds.size()) continue;
            if (from) {
                const float dx = m.pos[0] - from[0], dz = m.pos[2] - from[2];
                if (dx * dx + dz * dz > 60.0f * 60.0f) break;   // sorted: the rest are further
            }
            float r = 0.4f, h = 1.8f;
            engine::mobs::body_capsule(g_creature_table.kinds[size_t(m.kind)].size, r, h);
            const auto it = last.find(m.id);
            const float x0 = it == last.end() ? m.pos[0] : it->second.first;
            const float z0 = it == last.end() ? m.pos[2] : it->second.second;
            // A creature that was frozen, or thawed somewhere else, would
            // otherwise sweep a line across everything in between.
            const float jx = m.pos[0] - x0, jz = m.pos[2] - z0;
            const bool jumped = jx * jx + jz * jz > 9.0f;
            tm.add(jumped ? m.pos[0] : x0, jumped ? m.pos[2] : z0, m.pos[0], m.pos[2], r, kPushStrength);
            now[m.id] = std::make_pair(m.pos[0], m.pos[2]);
            if (++done >= 12) break;    // the map's budget is 64 capsules a frame
        }
        last.swap(now);                 // a creature that left takes its place with it
    }

    // Felled logs and their stumps, which lie on the grass rather than walk
    // over it: stamped every frame at full strength, so the ground under one
    // stays flat for as long as it is there and comes back when it is moved.
    // A rolling log needs no sweep -- it moves centimetres a frame, well
    // inside its own radius, so consecutive stamps overlap.
    {
        static std::vector<engine::TreeFelling::Shape> sh;
        g_felling.shapes(sh);
        for (const engine::TreeFelling::Shape& f : sh) {
            if (g_walk) {
                const float dx = f.a[0] - g_feet[0], dz = f.a[2] - g_feet[2];
                if (dx * dx + dz * dz > 70.0f * 70.0f) continue;
            }
            tm.add(f.a[0], f.a[2], f.b[0], f.b[2], f.r, engine::TrampleMap::kMaxLean);
        }
    }
}

// The nearest live creatures, posed (idle for now: they stand where they
// spawned) and handed to the character renderer.
void publish_creatures(float dt, const float from[3]) {
    engine::CharacterRenderer& cr = g_renderer.character();
    if (!g_creatures_ok || !cr.ready()) return;
    const std::vector<engine::mobs::Mob>& live = g_creatures.live();
    std::vector<size_t> order(live.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto d2 = [&](size_t i) {
        const float dx = live[i].pos[0] - from[0], dz = live[i].pos[2] - from[2];
        return dx * dx + dz * dz;
    };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d2(a) < d2(b); });
    size_t n = (std::min)(order.size(), size_t((std::max)(0, g_creature_table.zones.max_drawn)));
    n = (std::min)(n, size_t(engine::CharacterRenderer::kMaxBodies - 1));
    static std::vector<float> bones, tints, one;
    bones.clear();
    tints.clear();
    std::unordered_map<uint32_t, bool> seen;
    for (size_t i = 0; i < n; ++i) {
        const engine::mobs::Mob& m = live[order[i]];
        seen[m.id] = true;
        auto it = g_mob_anim.find(m.id);
        float first = 0.0f;
        if (it == g_mob_anim.end()) {
            it = g_mob_anim.emplace(m.id, engine::CharacterAnimator()).first;
            it->second.bind(&cr.model(), g_anim.clips() ? &g_anim_lib : nullptr);
            first = float(m.id % 97u) * 0.031f;   // out of step with its neighbours
        }
        engine::LocomotionInput in;
        in.dt = dt + first;
        in.grounded = true;
        if (const engine::mobs::Locomotion::Body* lb = g_loco.body(m.id)) {
            in.speed = lb->speed;
            in.grounded = lb->grounded;
            in.swimming = lb->swimming;
            in.vertical = lb->vertical;
        }
        it->second.update(in);
        it->second.skin(m.pos, m.yaw, one);
        bones.insert(bones.end(), one.begin(), one.end());
        const float* t = g_creature_table.kinds[size_t(m.kind)].tint;
        tints.insert(tints.end(), t, t + 3);
    }
    for (const uint32_t id : g_combat.take_started()) {
        const auto a = g_mob_anim.find(id);
        if (a != g_mob_anim.end()) a->second.trigger_action();
    }
    for (auto it = g_mob_anim.begin(); it != g_mob_anim.end();)
        it = seen.count(it->first) ? std::next(it) : g_mob_anim.erase(it);
    cr.set_creatures(bones, tints, n);
}

// The player as creatures perceive them (none while flying), and the ray
// their sight is blocked by.
engine::mobs::Minds::Player minds_player() {
    engine::mobs::Minds::Player p;
    p.present = g_walk;
    for (int k = 0; k < 3; ++k) p.feet[k] = g_feet[k];
    p.level_db = g_stealth.level_db();
    p.visibility = g_stealth.visibility();
    p.lux = g_stealth.lux();
    return p;
}

bool minds_clear(const float a[3], const float b[3]) {
    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 0.5f) return true;
    const float dir[3] = {d[0] / len, d[1] / len, d[2] / len};
    int prop = 0;
    return g_physics.probe_ray(a, dir, len - 0.3f, prop) < 0.0f;
}

// The tool in hand, for what a swing does to a creature. Empty hands, or a
// tool with no `tool` block, do nothing: damage 0.
engine::player::ToolStats hand_tool() {
    engine::player::ToolStats t;
    t.damage = 0.0f;
    if (!g_surv_run) return t;
    const int slot = g_surv.equipped();
    if (!engine::player::Inventory::valid(slot)) return t;
    const engine::player::Slot& sl = g_surv.inventory().at(slot);
    if (sl.empty() || !g_items.valid(sl.item)) return t;
    return g_items[sl.item].tool;
}

// The player's blow at a creature: the nearest its ray reaches. True if
// one was hit (a tree is not chopped in the same swing). Called at the
// swing's IMPACT, with the tool it began with.
bool swing_at_creature(const float eye[3], const float dir[3], const engine::player::ToolStats& tool) {
    if (!g_creatures_ok) return false;
    if (tool.damage <= 0.0f) return false;
    bool died = false;
    float point[3] = {0, 0, 0};
    const uint32_t id = g_combat.strike(g_creatures.live(), eye, dir, tool.reach_m, tool.damage, died, point);
    if (!id) return false;
    // Blood where the blow landed, thrown back towards whoever struck:
    // `strike` gives the point, which is why it is taken before anything
    // that might kill the creature and lose it.
    {
        const float back[3] = {-dir[0] * 0.7f, -dir[1] * 0.7f + 0.9f, -dir[2] * 0.7f};
        g_renderer.emit_particles("blood", point, back);
    }
    engine::mobs::Mob* m = g_creatures.find_live(id);
    if (!m) return false;
    const std::string name = g_creature_table.kinds[size_t(m->kind)].name;
    const float from[3] = {g_feet[0], g_feet[1], g_feet[2]};
    if (died) {
        // The hook first, while it is still live and can be found by id.
        if (g_minds_ok) g_minds.hurt(*m, tool.damage, from);
        g_creatures.kill(id);
        ++g_killed;
        hud_say(name + " dies");
    } else {
        if (g_minds_ok) g_minds.hurt(*m, tool.damage, from);
        std::snprintf(g_tree_msg, sizeof g_tree_msg, "hit the %s", name.c_str());
    }
    return true;
}

// The swing's IMPACT: the moment in the animation where the head meets the
// wood. Aimed from where the player stands and looks NOW, not from where
// they were when the button went down, so a turn away mid-swing is a miss
// -- the player's side of the rule a creature's windup gives them.
// Returns what the chop did (TreeFelling::kChop*), so a test can drive the
// PLAYER'S OWN swing rather than calling `TreeFelling::chop` behind it.
// That distinction is not pedantry: every particle the axe throws is
// emitted here and nowhere else, so a test that chops directly proves the
// felling and says nothing about the chips -- which is how both stopped
// being thrown with every check in the engine still green.
int land_swing(float t, engine::TreeFelling::Blow* out = nullptr) {
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    float eye[3];
    chop_origin(eye);
    g_ev_swung = true;          // the axe is heard where it bites, not on the press
    // A creature in the swing's way takes it; the tree behind it does not
    // (one swing, one target).
    if (swing_at_creature(eye, fwd, g_swing.tool())) return engine::TreeFelling::kChopNothing;
    // A WEAPON fights and fells nothing: a club is for what comes at you,
    // and a tree is the axe's job. The creature above took its blow either
    // way, so this gate is only about the wood.
    if (g_surv_ok && g_surv.hand() == engine::player::ToolUse::Weapon)
        return engine::TreeFelling::kChopNothing;
    // What the tool takes off wood. With no item table in hand the
    // reference chop stands, so a chop still fells a tree.
    const float tool_dmg = g_swing.tool().damage;
    const float dmg = tool_dmg > 0.0f ? tool_dmg : g_felling.tuning().chop_damage;
    engine::TreeFelling::Blow b;
    const int r = g_felling.chop(eye, fwd, t, dmg, &b);
    if (out) *out = b;
    // Wood chips where the axe bit (ADR-008 phase 2). The blow carries no
    // point of its own, so the bite is taken a short way down the swing --
    // about where an axe meets a trunk from the swinger's eye. They fly
    // back towards whoever swung and upwards, as they do off a real one.
    if (r != engine::TreeFelling::kChopNothing) {
        const float bite = 1.2f;
        const float at[3] = {eye[0] + fwd[0] * bite, eye[1] + fwd[1] * bite,
                             eye[2] + fwd[2] * bite};
        const float dir[3] = {-fwd[0] + up[0] * 0.8f, -fwd[1] + up[1] * 0.8f,
                              -fwd[2] + up[2] * 0.8f};
        g_renderer.emit_particles("wood_chip", at, dir);
        // ... and a standing tree shakes leaves down with it. Not a felled
        // log: a bole on the ground has no crown left to shake (the crown
        // came off against the ground, see Felling).
        if (!b.piece) {
            const float crown[3] = {at[0] + up[0] * 5.0f, at[1] + up[1] * 5.0f,
                                    at[2] + up[2] * 5.0f};
            const float down[3] = {0.0f, -1.0f, 0.0f};
            g_renderer.emit_particles("leaf", crown, down);
        }
    }
    switch (r) {
    case engine::TreeFelling::kChopNothing:
        std::snprintf(g_tree_msg, sizeof g_tree_msg, "nothing in reach");
        break;
    case engine::TreeFelling::kChopHit:
        std::snprintf(g_tree_msg, sizeof g_tree_msg, b.piece ? "cut %d/%d" : "chop %d/%d", b.hits, b.need);
        break;
    case engine::TreeFelling::kChopFelled: hud_say("Timber!"); break;
    case engine::TreeFelling::kChopSplit:  hud_say("The log breaks in two"); break;
    case engine::TreeFelling::kChopBilleted:
        hud_say("Firewood -- " + std::to_string(b.wood) + " wood to pick up");
        break;
    default: break;
    }
    return r;
}

// The creatures' blows: windups run on, and one that comes due takes health
// (and stamina) off the player and paints the screen red for a moment. A
// blow is only felt while the player is on foot and alive.
void combat_frame(float dt) {
    engine::mobs::Combat::Target t;
    t.present = g_walk && g_surv_run && !g_surv.dead();
    for (int k = 0; k < 3; ++k) t.feet[k] = g_feet[k];
    g_combat.update(dt, g_creatures.live(), t, [](const engine::mobs::Combat::Blow& b) {
        if (!g_surv_run) return;
        g_surv.damage(b.damage);
        g_surv.drain(b.stamina);
        g_hurt = 1.0f;
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(b.kind)];
        hud_say(K.name + " hits you");
    });
    if (g_hurt > 0.0f) g_hurt = (std::max)(0.0f, g_hurt - dt / kHurtFade);
}

// What fell on the player: a trunk coming down, a log rolling into them.
// The damage is worked out where the blow is (felling.h) in the axe's own
// currency, so a crown that would take a sapling down takes them with it --
// which is the whole point, and why standing in the wrong place while a
// tree goes over is how people die in their first hour.
void felling_hits_frame(float dt) {
    const std::vector<engine::TreeFelling::PlayerHit>& hits = g_felling.player_hits();
    float dmg = 0.0f;
    int stage = 0;
    for (size_t i = 0; i < hits.size(); ++i) {
        dmg += hits[i].damage;
        stage = hits[i].stage;
    }
    g_felling.clear_player_hits();
    if (dmg <= 0.0f) { g_tree_hit_quiet += dt; return; }
    if (g_surv.dead()) return;
    g_surv.damage(dmg);
    g_hurt = 1.0f;
    // Blood at the chest. The HUD line is said once for a dozen frames of
    // one tree bearing down (below), but the BLEEDING is not one event --
    // it goes on as long as the weight does, which is what it should look
    // like; the per-kind budget is what stops it piling up.
    {
        const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
        const float up2[3] = {0.0f, 1.0f, 0.0f};
        g_renderer.emit_particles("blood", chest, up2);
    }
    // A tree bearing down on them hurts for a dozen frames running, and
    // that is ONE thing happening: the health goes every frame, the line
    // is said once.
    if (g_tree_hit_quiet > 0.75f)
        hud_say(stage == 0 ? "A falling tree hits you" : "A log hits you");
    g_tree_hit_quiet = 0.0f;
}

// A frame of the creatures: zones round the player wake and freeze, spawns
// come due on the game clock, the nearest are drawn.
void creatures_frame(float dt, bool paused, float aspect) {
    if (!g_creatures_ok) return;
    const float player[3] = {g_walk ? g_feet[0] : g_camera.x, g_walk ? g_feet[1] : g_camera.y,
                             g_walk ? g_feet[2] : g_camera.z};
    if (!paused) {
        const double now = g_surv_ok ? g_surv.game_seconds() : double(g_renderer.time_of_day()) * 3600.0;
        g_creatures.update(now, player, creature_env(g_camera, aspect));
        g_minds.update(dt, minds_player(), minds_clear);
        combat_frame(dt);
        if (g_mob_wander) g_loco.wander(dt, g_creatures.live(), now);
        g_loco.update(dt, g_creatures.live(), player);
    }
    publish_creatures(dt, player);
}

// A frame of the player's survival in the window: the clock, the drains,
// falls and drowning, death and the respawn, and the torch in hand.
void survival_frame(float dt, bool moving, bool sprinting) {
    if (!g_surv_run) return;
    engine::player::Motion m;
    m.body = g_walk;
    if (g_walk) {
        m.moving = moving;
        m.sprinting = sprinting;
        m.swimming = g_physics.medium() == engine::Medium::Swimming;
        m.in_water = g_physics.medium() != engine::Medium::Dry;
        m.grounded = g_physics.character_supported();
        m.feet_y = g_feet[1];
    }
    felling_hits_frame(dt);
    spark_frame(dt);
    g_surv.update(dt, m);
    if (g_time_lapse && dt > 0.0f) g_surv.advance_clock(double(dt) * 360.0);   // H: an hour every ten seconds
    if (g_surv.dead()) {
        g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
        g_have_prev_feet = false;
        g_surv.respawn();
        g_surv.reset_fall();
        g_swing.clear();          // a swing in flight dies with them
        drain_survival_messages();
        hud_say("You wake where you began");
    }
    drain_survival_messages();
    const bool torch = g_surv.hand() == engine::player::ToolUse::Torch;
    if (torch != g_torch_in_hand) {
        g_torch_in_hand = torch;
        g_renderer.set_carried_torch(torch);
    }
    // The sky's light is integrated over the hemisphere (~0.3 ms) whenever
    // the hour moves; at 48x that would be every frame. In steps of 6 game
    // seconds (0.025 degrees of sun, an eighth of a real second) it is one
    // frame in eight.
    g_renderer.set_time_of_day(float(std::floor(double(g_surv.hour()) * 600.0) / 600.0));
    g_renderer.set_game_time(g_surv.game_seconds());
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_ui.ready() && g_ui.on_message(hwnd, msg, wp, lp, g_captured)) return 0;
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                if (g_display.borderless) g_renderer.resize(UINT(g_display.width), UINT(g_display.height));
                else g_renderer.resize(LOWORD(lp), HIWORD(lp));
            }
            return 0;
        case WM_MOUSEWHEEL: {
            const float notches = float(GET_WHEEL_DELTA_WPARAM(wp)) / float(WHEEL_DELTA);
            // With a piece in hand the wheel TURNS it, 22.5 degrees a
            // notch -- the thing a builder does between every placement,
            // where choosing a piece happens once and now has a menu of
            // its own. Shift + wheel is still the quick-swap. With empty
            // hands it is the camera's distance (walking) or the speed
            // (flying).
            if (hammer_in_hand() && g_captured && build_recipe_in_hand() >= 0) {
                if (GetKeyState(VK_SHIFT) & 0x8000) build_step(-int(notches));
                else g_build_turn = ((g_build_turn + int(notches)) % 16 + 16) % 16;
                return 0;
            }
            zoom(notches);
            return 0;
        }
        case WM_LBUTTONDOWN:
            // The first click captures the mouse; once captured, what a
            // click does is the EQUIPPED TOOL's business (ADR-009 decision
            // 13) -- the jackhammer digs, everything else swings.
            if (!g_captured) set_capture(hwnd, true);
            else if (dig_in_hand()) { g_want_dig = true; g_dig_fill = false; g_dig_held = true; g_dig_timer = 0.0f; }
            else if (hammer_in_hand()) g_want_build = true;
            else g_want_chop = true;
            return 0;
        case WM_LBUTTONUP:
            if (!g_dig_fill) g_dig_held = false;
            return 0;
        case WM_RBUTTONDOWN:
            // The jackhammer's other half: fill where the dig would carve.
            // With no survival loaded there is no tool to equip, so right
            // mouse keeps the old binding and the debug dig still works.
            //
            // With the hammer out right mouse opens the BUILD MENU, and
            // that is the script's (game.on_key("rmb") in ui.cpp, which
            // consumes it before this runs). What is left here is the
            // fallback for a session with no UI at all: take the piece
            // back, which was this button's job before the menu existed.
            if (!g_captured) set_capture(hwnd, true);
            else if (dig_in_hand() || !g_surv_ok) { g_want_dig = true; g_dig_fill = g_surv_ok; g_dig_held = true; g_dig_timer = 0.0f; }
            else if (hammer_in_hand()) g_want_unbuild = true;
            return 0;
        case WM_RBUTTONUP:
            if (g_dig_fill || !g_surv_ok) g_dig_held = false;
            return 0;
        case WM_MBUTTONDOWN:
            // The hammer's remove. It moved off right mouse when that
            // became the build menu, and a wheel CLICK is where a builder
            // reaches for it anyway -- the wheel's turn already picks the
            // piece.
            if (g_captured && hammer_in_hand()) g_want_unbuild = true;
            return 0;
        case WM_SYSKEYDOWN:
            // F10 is a system key: it arrives here, never as WM_KEYDOWN.
            if (wp == VK_F10) { toggle_walk(); return 0; }
            break;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                if (g_captured) set_capture(hwnd, false);
                else PostQuitMessage(0);
                return 0;
            }
            if (wp == VK_OEM_4 || wp == VK_OEM_6) {
                // [ and ]: calm to storm without leaving the water. Seeing the
                // surface change under one camera is the only way to judge
                // whether the weather actually reads as weather. Fixes the
                // dial; \ hands it back to the automatic weather. The sea
                // answers over weather.sea_lag_s, as it would to a real wind.
                const float d = (wp == VK_OEM_6) ? 0.1f : -0.1f;
                g_renderer.set_sea_state(g_renderer.sea_state() + d);
                return 0;
            }
            if (wp == VK_OEM_5) {
                g_renderer.weather().set_auto();
                return 0;
            }
            if (wp == VK_OEM_1) {
                // ;: turn the wind 45 degrees.
                const engine::WeatherState& w = g_renderer.weather_state();
                float h = std::atan2(w.wind_dir[1], w.wind_dir[0]) + 0.78539816f;
                if (h < 0.0f) h += 6.2831853f;
                g_renderer.weather().set_heading(h);
                return 0;
            }
            if (wp == VK_F3) {
                // The volumetric clouds (ADR-005), for A/B; with Shift, the rain (C3).
                if (GetKeyState(VK_SHIFT) & 0x8000) g_renderer.set_rain_on(!g_renderer.rain_on());
                else g_renderer.set_clouds(!g_renderer.clouds());
                return 0;
            }
            if (wp == VK_F4) {
                // The sea's ripples (FFT detail), for A/B.
                g_renderer.set_wave_detail(!g_renderer.wave_detail());
                return 0;
            }
            if (wp == VK_F7) {
                // Screen-space reflections on the sea, for A/B.
                g_renderer.set_ssr(!g_renderer.ssr());
                return 0;
            }
            if (wp == 'K') {
                // Cycle the water debug views.
                float m = g_renderer.water_debug() + 1.0f;
                if (m > 8.5f) m = 0.0f;
                g_renderer.set_water_debug(m);
                return 0;
            }
            if (wp == 'T') {
                // Surface texture: flat, noise detail, metric grid, both.
                float m = g_renderer.texture_mode() + 1.0f;
                if (m > 3.5f) m = 0.0f;
                g_renderer.set_texture_mode(m);
                return 0;
            }
            if (wp == 'M') {
                // Wireframe over the same camera: where the chunk boundaries
                // are, and which LOD a piece of ground came from.
                const engine::Mode m = g_renderer.mode();
                g_renderer.set_mode(m == engine::Mode::Mesh ? engine::Mode::Wireframe
                                                            : engine::Mode::Mesh);
                return 0;
            }
            // Left Ctrl crouches (a toggle, as Valheim's), on land: in the
            // water Ctrl dives while held. Right Ctrl (extended) does nothing.
            if (wp == VK_CONTROL && !(lp & (1 << 24)) && !(lp & (1 << 30))) {
                if (g_walk && g_physics.medium() != engine::Medium::Swimming) g_crouch = !g_crouch;
                return 0;
            }
            // F10 flies / walks (Tab is the inventory's now, the script's).
            if (wp == VK_F10) { toggle_walk(); return 0; }
            // 1-8 use the hotbar. The UI's script does it when the UI is up
            // (it sees the key first); this is the fallback without one.
            if (wp >= '1' && wp <= '8') { use_hotbar_slot(int(wp - '1')); return 0; }
            if (wp == VK_F2) { g_want_shot = true; return 0; }
            if (wp == VK_INSERT) { jump_to_cave((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1); return 0; }
            if (wp == VK_OEM_MINUS || wp == VK_OEM_PLUS) {
                // The tree draw-distance slider. Terrain is unaffected: it
                // reaches the horizon under the same haze either way.
                float d = g_renderer.tree_settings().max_dist + (wp == VK_OEM_PLUS ? 50.0f : -50.0f);
                d = d < 100.0f ? 100.0f : (d > 2000.0f ? 2000.0f : d);
                g_renderer.tree_settings().max_dist = d;
                return 0;
            }
            if (wp == 'L') { g_renderer.set_shadows(!g_renderer.shadows()); return 0; }
            if (wp == 'G') { g_renderer.set_foliage(!g_renderer.foliage_on()); return 0; }
            if (wp == 'Y') { g_renderer.set_taa(!g_renderer.taa()); return 0; }
            if (wp == 'O') { g_renderer.set_ao(!g_renderer.ao()); return 0; }
            if (wp == 'J') { g_renderer.set_contact(!g_renderer.contact()); return 0; }
            // Exposure and tonemap (ADR-004 L1): U cycles AgX -> ACES -> raw,
            // and , . step the exposure compensation by half a stop.
            if (wp == 'U') { g_renderer.set_tonemap((g_renderer.tonemap() + 2u) % 3u); return 0; }
            // Time of day (ADR-004 L2): Page Up / Page Down step half an hour,
            // H runs the clock at an hour every ten seconds.
            // Shift for five minutes at a time.
            if (wp == VK_PRIOR || wp == VK_NEXT) {
                const float step = (GetKeyState(VK_SHIFT) & 0x8000) ? 5.0f / 60.0f : 0.5f;
                if (g_surv_run) g_surv.advance_clock(double(wp == VK_PRIOR ? step : -step) * 3600.0);
                else g_renderer.set_time_of_day(g_renderer.time_of_day() + (wp == VK_PRIOR ? step : -step));
                return 0;
            }
            // Local lights (ADR-004 L3): F carries a torch; V drops a campfire
            // on the ground four metres ahead; C clears the campfires.
            if (wp == 'F') { g_renderer.set_carried_torch(!g_renderer.carried_torch()); return 0; }
            // E picks up what the crosshair is on: for now a glowing mushroom
            // in a cave (engine/props/glow_mushrooms.h), counted, no inventory.
            if (wp == 'E') { if (g_captured) g_want_pick = true; return 0; }
            // The hammer's own keys: Q turns SNAPPING on and off, and
            // holding Alt is a momentary "free" over whatever it says
            // (ADR-009 decision 9c). Turning the ghost is the WHEEL, not
            // a key -- see WM_MOUSEWHEEL above.
            //
            // R IS GONE. It stepped through the joins the pose solver
            // would not choose, and with the solver gone there is no
            // list to step: a snap is a translation, so the join you get
            // is the one nearest the crosshair and the way to pick
            // another is to point at it. What R used to reach -- a wall
            // across the end of a run, the second slope of a gable -- is
            // now a turn of the wheel, which is a key whose effect you
            // can see before you commit to it.
            if (wp == 'Q' && hammer_in_hand() && g_captured) {
                g_snap_mode = g_snap_mode == engine::build::SnapMode::Free
                                  ? engine::build::SnapMode::Snap
                                  : engine::build::SnapMode::Free;
                hud_say(std::string("Snap: ") + engine::build::snap_mode_name(g_snap_mode));
                return 0;
            }
            if (wp == 'V') {
                float f[3], r[3], u[3];
                g_camera.basis(f, r, u);
                const float hl = std::sqrt(f[0] * f[0] + f[2] * f[2]);
                engine::LocalLight l = engine::make_campfire();
                l.pos[0] = g_camera.x + (hl > 1e-3f ? f[0] / hl : 0.0f) * 4.0f;
                l.pos[2] = g_camera.z + (hl > 1e-3f ? f[2] / hl : 1.0f) * 4.0f;
                // On the EDITED ground, found down from eye height: the
                // generated height left a fire dropped into a pit floating
                // where the surface had been, and one in a tunnel on the
                // ground above it. Eye height inside rock (ahead is a rising
                // hill): from over the generated surface instead.
                const float eye = g_walk ? g_feet[1] + 1.6f : g_camera.y;
                const float gen = g_renderer.world().height(l.pos[0], l.pos[2]);
                const float from = g_renderer.edited_density(l.pos[0], eye, l.pos[2]) > 0.0f ? gen + 1.0f : eye;
                l.pos[1] = g_renderer.ground_below(l.pos[0], l.pos[2], from, true) + 0.5f;
                g_renderer.add_light(l);
                return 0;
            }
            if (wp == 'C') { g_renderer.clear_lights(); return 0; }
            // The mist (ADR-004 L4), for A/B.
            if (wp == 'N') { g_renderer.set_fog(!g_renderer.fog()); return 0; }
            // The canopy map's shade (L6), for A/B.
            if (wp == 'B') { g_renderer.set_canopy(!g_renderer.canopy()); return 0; }
            // The screen-space bounce (L6), for A/B.
            if (wp == 'X') { g_renderer.set_ssgi(!g_renderer.ssgi()); return 0; }
            // The heightfield GI (L6), for A/B.
            if (wp == 'Z') { g_renderer.set_hfgi(!g_renderer.hfgi()); return 0; }
            if (wp == 'P') { g_renderer.set_pom(!g_renderer.pom()); return 0; }
            if (wp == 'H') { g_time_lapse = !g_time_lapse; return 0; }
            if (wp == VK_OEM_COMMA || wp == VK_OEM_PERIOD) {
                // , . the dig's size; with Shift, exposure by half a stop.
                if (GetKeyState(VK_SHIFT) & 0x8000) {
                    g_renderer.set_ev_comp(g_renderer.ev_comp() + (wp == VK_OEM_PERIOD ? 0.5f : -0.5f));
                } else {
                    g_dig_size += (wp == VK_OEM_PERIOD) ? 1 : -1;
                    g_dig_size = g_dig_size < 0 ? 0 : (g_dig_size >= kDigSizes ? kDigSizes - 1 : g_dig_size);
                    std::snprintf(g_tree_msg, sizeof g_tree_msg, "dig radius %.2f m", kDigRadii[g_dig_size]);
                }
                return 0;
            }
            if (wp == VK_F6) { g_want_save = true; return 0; }
            if (wp == VK_F8) { g_want_snapshot = true; return 0; }
            if (wp == VK_F9) { g_want_load = true; return 0; }
            if (wp == VK_F5) {
                std::string err;
                if (!g_renderer.reload_shaders(err)) {
                    MessageBoxA(hwnd, err.c_str(), "Shader reload failed",
                                MB_OK | MB_ICONWARNING);
                }
                return 0;
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

// --lights <n>, and --lights-report: n campfires on the ground round the
// camera, from a fixed sequence so a still is repeatable. 64 go within 60 m
// and the disc grows with the count, so density stays that of a large camp:
// 255 crammed into the same disc overflowed every cluster, which measured a
// test mistake rather than the engine.
void scatter_lights(int n) {
    const float rmax = 60.0f * std::sqrt((std::max)(float(n), 64.0f) / 64.0f);
    const engine::WorldGpu& wg = g_renderer.world();
    uint32_t h = 0x9e3779b9u;
    for (int i = 0; i < n; ++i) {
        h = h * 1664525u + 1013904223u;
        const float a = float(h >> 8) / 16777216.0f * 6.2831853f;
        h = h * 1664525u + 1013904223u;
        const float r = 8.0f + float(h >> 8) / 16777216.0f * (rmax - 8.0f);
        engine::LocalLight l = engine::make_campfire();
        l.pos[0] = g_camera.x + r * std::cos(a);
        l.pos[2] = g_camera.z + r * std::sin(a);
        l.pos[1] = wg.height(l.pos[0], l.pos[2]) + 0.5f;
        g_renderer.add_light(l);
    }
}

void fill_view(const engine::Camera& cam, float w, float h, float t,
               engine::ViewConstants& v) {
    float fwd[3], right[3], up[3];
    cam.basis(fwd, right, up);
    v.cam_pos[0] = cam.x;     v.cam_pos[1] = cam.y;     v.cam_pos[2] = cam.z;
    v.cam_fwd[0] = fwd[0];    v.cam_fwd[1] = fwd[1];    v.cam_fwd[2] = fwd[2];
    v.cam_right[0] = right[0]; v.cam_right[1] = right[1]; v.cam_right[2] = right[2];
    v.cam_up[0] = up[0];      v.cam_up[1] = up[1];      v.cam_up[2] = up[2];
    v.time = t;
    v.aspect = h > 0.0f ? w / h : 1.0f;
    v.tan_half_fov = 0.5773503f;   // 60 degrees vertical
    v.pad0 = 0.0f;
    // The capsule is only drawn in walk mode; a radius of zero switches it off
    // rather than needing a second shader.
    // The raymarch draws the capsule about its centre, so the feet are lifted
    // by the half extent.
    v.cap_pos[0] = g_feet[0];
    v.cap_pos[1] = g_feet[1] + 0.5f * g_physics.character_height();
    v.cap_pos[2] = g_feet[2];
    v.cap_r = g_walk ? g_physics.character_radius() : 0.0f;
    v.cap_half = g_physics.character_half_height();
}

// F8: a folder that stands someone else exactly here. snapshot.txt's "args:"
// line is command-line flags (camera, time, fixed weather, exposure, torch,
// walking), which --snapshot <dir> appends to the command line; edits.bin,
// trees.bin and structures.bin are F6's saves; shot.bmp and shot.bmp.txt
// are this view as a still, its exposure report included (the meter, the
// histogram), so what the screen showed can be compared with what a rerun
// shows. Returns the folder, or "" if it could not be written.
std::string write_snapshot(const engine::ViewConstants& view) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[64];
    std::snprintf(name, sizeof name, "%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    CreateDirectoryA("build/snapshots", nullptr);
    const std::string dir = std::string("build/snapshots/") + name;
    if (!CreateDirectoryA(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return "";
    std::string err;
    g_renderer.save_edits((dir + "/edits.bin").c_str(), err);
    g_felling.save((dir + "/trees.bin").c_str(), g_renderer.world().field_id(), err);
    // What the player has BUILT. A snapshot is for standing exactly where
    // someone was, and since ADR-009 phase 2 that is as likely to be a hut
    // as a hillside -- without it a snapshot reproduces the view with the
    // building gone, which is what makes a report about one impossible to
    // follow up. F6 writes build/structures.bin; this is its own copy.
    if (g_build_ok) g_structures.save((dir + "/structures.bin").c_str(), g_renderer.world().field_id(), err);
    FILE* f = std::fopen((dir + "/snapshot.txt").c_str(), "w");
    if (!f) return "";
    const engine::WeatherState& ws = g_renderer.weather_state();
    float heading = std::atan2(ws.wind_dir[1], ws.wind_dir[0]) * 57.29578f;
    if (heading < 0.0f) heading += 360.0f;
    std::fprintf(f, "args: --cam %.3f %.3f %.3f %.5f %.5f --time %.4f --sea-state %.4f --wind %.3f --wind-dir %.2f "
                    "--swell %.3f --ev-comp %.2f",
                 g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch, g_renderer.time_of_day(),
                 g_renderer.sea_state(), ws.wind_speed, heading, ws.swell_hs, g_renderer.ev_comp());
    if (g_renderer.rain_override() >= 0.0f) std::fprintf(f, " --rain %.3f", g_renderer.rain_override());
    // The ground's wetness is the weather's recent history, not its state
    // now: fixing the storm dial alone left a soaked tunnel dry on replay,
    // and dry soil is twice as bright.
    {
        float wet_now = 0.0f, puddle_now = 0.0f;
        g_renderer.wetness(wet_now, puddle_now);
        std::fprintf(f, " --wet %.3f", wet_now);
    }
    if (g_renderer.carried_torch()) std::fprintf(f, " --torch");
    if (engine::WorldGpu::world_seed != 0)
        std::fprintf(f, " --seed %llu", static_cast<unsigned long long>(engine::WorldGpu::world_seed));
    // Campfires (V), each where it stands.
    for (const engine::LocalLight& l : g_renderer.lights())
        std::fprintf(f, " --fire %.3f %.3f %.3f", l.pos[0], l.pos[1], l.pos[2]);
    if (g_walk) std::fprintf(f, " --snap-walk %.3f %.3f %.3f %.3f", g_feet[0], g_feet[1], g_feet[2], g_cam_dist);
    std::fprintf(f, "\n");
    std::fprintf(f, "# Reproduce: engine.exe --snapshot %s   (window, standing here)\n", dir.c_str());
    std::fprintf(f, "#            engine.exe --snapshot %s --shot build/repro.bmp   (this view as a still)\n",
                 dir.c_str());
    std::fprintf(f, "# world: field id %08x; walking: %s; feet (%.2f, %.2f, %.2f); edits: %zu voxels in %zu bricks\n",
                 g_renderer.world().field_id(), g_walk ? "yes" : "no", g_feet[0], g_feet[1], g_feet[2],
                 g_renderer.edits().edited_voxels(), g_renderer.edits().brick_count());
    std::fprintf(f, "# near field: %s, %s; heightfield GI %s\n", g_renderer.near_field_on() ? "on" : "off",
                 g_renderer.near_field().ready() ? "ready" : "not ready", g_renderer.hfgi() ? "on" : "off");
    std::fprintf(f, "# campfires: %zu; pieces built: %zu; not kept: logs' poses beyond trees.bin, "
                    "the clock's own weather\n",
                 g_renderer.lights().size(), g_build_ok ? g_structures.pieces().size() : size_t(0));
    std::fclose(f);
    g_renderer.capture(view, (dir + "/shot.bmp").c_str(), err);
    // What the meter made of it: the still adapts instantly, so this is the
    // fully adapted eye -- the number to compare a rerun against.
    const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
    if (ex.valid) {
        if (FILE* fa = std::fopen((dir + "/snapshot.txt").c_str(), "a")) {
            std::fprintf(fa, "# exposure (adapted): EV100 %.2f, metered mean %.4g nits, band %.4g..%.4g nits\n",
                         ex.ev100, ex.metered, ex.lo_nits, ex.hi_nits);
            std::fclose(fa);
        }
    }
    return dir;
}

// --- The script host: what game/scripts may read and set ---------------------
//
// Every knob is a Tunable (engine/ui/script_api.h): a name, a range, a getter
// and a setter. The "Graphics" group is the options screen and is saved to
// build/settings.lua by the script; every other group is the tuning panel,
// for auditioning values live, and is NOT saved -- the authored values stay
// in archetypes.json, where the panel's findings belong once settled.

std::vector<std::pair<int, int> > display_modes(HWND hwnd) {
    MONITORINFOEXA mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    std::vector<std::pair<int, int> > out;
    DEVMODEA dm = {};
    dm.dmSize = sizeof dm;
    for (DWORD i = 0; EnumDisplaySettingsA(mi.szDevice, i, &dm); ++i)
        if (dm.dmPelsWidth >= 800 && dm.dmPelsHeight >= 600)
            out.push_back(std::make_pair(int(dm.dmPelsWidth), int(dm.dmPelsHeight)));
    std::sort(out.begin(), out.end(), [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
        return a.first != b.first ? a.first > b.first : a.second > b.second;
    });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

engine::ui::DisplayState current_display(HWND hwnd) {
    engine::ui::DisplayState d = g_display;
    d.vsync = g_renderer.vsync();
    if (!d.borderless) {
        RECT cr;
        GetClientRect(hwnd, &cr);
        d.width = int(cr.right - cr.left);
        d.height = int(cr.bottom - cr.top);
    }
    return d;
}

// Windowed: a framed window with that client size, centred on its monitor.
// Borderless: a popup over the whole monitor, the swapchain at the asked
// size and stretched by DXGI -- so a lower resolution costs what it should
// while the window stays full screen. No exclusive mode: flip-model
// borderless presents as fast, and alt-tab never loses the device.
void apply_display(HWND hwnd, engine::ui::DisplayState d) {
    g_renderer.set_vsync(d.vsync);
    MONITORINFO mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    d.width = (std::max)(640, (std::min)(d.width, 7680));
    d.height = (std::max)(360, (std::min)(d.height, 4320));
    g_display = d;
    if (d.borderless) {
        const RECT& m = mi.rcMonitor;
        SetWindowLongPtrA(hwnd, GWL_STYLE, LONG_PTR(WS_POPUP | WS_VISIBLE));
        SetWindowPos(hwnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        g_renderer.resize(UINT(d.width), UINT(d.height));
    } else {
        const DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        SetWindowLongPtrA(hwnd, GWL_STYLE, LONG_PTR(style));
        RECT rc = {0, 0, LONG(d.width), LONG(d.height)};
        AdjustWindowRect(&rc, style, FALSE);
        const RECT& wa = mi.rcWork;
        const int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
        const int x = wa.left + (std::max)(0, int(wa.right - wa.left - ww) / 2);
        const int y = wa.top + (std::max)(0, int(wa.bottom - wa.top - wh) / 2);
        SetWindowPos(hwnd, nullptr, x, y, ww, wh, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER);
        RECT cr;
        GetClientRect(hwnd, &cr);
        g_renderer.resize(UINT(cr.right - cr.left), UINT(cr.bottom - cr.top));
    }
}

void register_tunables() {
    using engine::ui::Tunable;
    using engine::ui::TunableKind;
    std::vector<Tunable>& T = g_host.tunables;
    auto range = [&](const std::string& id, const char* group, const std::string& label, float mn, float mx,
                     float step, const char* unit, std::function<float()> get, std::function<void(float)> set) {
        Tunable t;
        t.id = id; t.group = group; t.label = label;
        t.kind = TunableKind::Range;
        t.min = mn; t.max = mx; t.step = step; t.unit = unit;
        t.get = std::move(get); t.set = std::move(set);
        T.push_back(t);
    };
    auto toggle = [&](const char* id, const char* group, const char* label,
                      std::function<bool()> get, std::function<void(bool)> set) {
        Tunable t;
        t.id = id; t.group = group; t.label = label;
        t.kind = TunableKind::Toggle;
        t.min = 0.0f; t.max = 1.0f; t.step = 1.0f;
        t.get = [get]() { return get() ? 1.0f : 0.0f; };
        t.set = [set](float v) { set(v > 0.5f); };
        T.push_back(t);
    };
    auto choice = [&](const char* id, const char* group, const char* label, std::vector<std::string> names,
                      std::function<float()> get, std::function<void(float)> set) {
        Tunable t;
        t.id = id; t.group = group; t.label = label;
        t.kind = TunableKind::Choice;
        t.min = 0.0f; t.max = float(names.size() - 1); t.step = 1.0f;
        t.choices = std::move(names);
        t.get = std::move(get); t.set = std::move(set);
        T.push_back(t);
    };
    // Static, so the getters and setters below name it rather than capture a
    // reference to a local that dies with this function.
    static engine::Renderer& R = g_renderer;

    // Graphics: the options screen, saved.
    const char* G = "Graphics";
    toggle("shadows", G, "Sun shadows", [&] { return R.shadows(); }, [&](bool b) { R.set_shadows(b); });
    toggle("light_shadows", G, "Torch and fire shadows", [&] { return R.light_shadows(); },
           [&](bool b) { R.set_light_shadows(b); });
    toggle("ao", G, "Ambient occlusion", [&] { return R.ao(); }, [&](bool b) { R.set_ao(b); });
    toggle("contact", G, "Contact shadows", [&] { return R.contact(); }, [&](bool b) { R.set_contact(b); });
    toggle("taa", G, "Temporal anti-aliasing", [&] { return R.taa(); }, [&](bool b) { R.set_taa(b); });
    toggle("pom", G, "Parallax occlusion", [&] { return R.pom(); }, [&](bool b) { R.set_pom(b); });
    toggle("hfgi", G, "Terrain bounce light", [&] { return R.hfgi(); }, [&](bool b) { R.set_hfgi(b); });
    toggle("canopy", G, "Canopy shade", [&] { return R.canopy(); }, [&](bool b) { R.set_canopy(b); });
    toggle("foliage", G, "Grass and flowers", [&] { return R.foliage_on(); }, [&](bool b) { R.set_foliage(b); });
    // The sward, live: what cs_emit places per square metre inside
    // near_radius, how wide vs_blade draws a blade, and how many blades one
    // placement fans into. Density is the cost: the near list is per blade
    // INSTANCE, and each instance draws `tuft` of them.
    range("grass_density", G, "Grass density", 16.0f, 192.0f, 4.0f, "/m2",
          [&] { return R.foliage_settings().max_blades; },
          [&](float v) { R.foliage_settings().max_blades = v; });
    range("grass_width", G, "Grass thickness", 0.5f, 3.0f, 0.05f, "x",
          [&] { return R.foliage_settings().blade_width; },
          [&](float v) { R.foliage_settings().blade_width = v; });
    range("grass_tuft", G, "Blades per clump", 1.0f, 3.0f, 1.0f, "",
          [&] { return R.foliage_settings().tuft; },
          [&](float v) { R.foliage_settings().tuft = std::floor(v + 0.5f); });
    // Where ground cover stops, clump cards and bushes included -- the whole
    // chain in proportion (FoliageSettings::set_range), as "Tree draw
    // distance" is the trees' reach with their impostors in it. The top is
    // what the tile pool holds.
    range("grass_distance", G, "Grass draw distance", 50.0f, 300.0f, 10.0f, "m",
          [&] { return R.foliage_settings().range(); },
          [&](float v) { R.foliage_settings().set_range(v); });
    toggle("trees", G, "Trees", [&] { return R.trees_on(); }, [&](bool b) { R.set_trees(b); });
    // The player's Brightness: a display gamma (dark vision's last step).
    range("brightness", G, "Brightness", 0.6f, 1.8f, 0.05f, "", [&] { return R.dark_vision().brightness; },
          [&](float v) { R.dark_vision().brightness = v; });
    range("tree_distance", G, "Tree draw distance", 100.0f, 2000.0f, 50.0f, "m",
          [&] { return R.tree_settings().max_dist; }, [&](float v) { R.tree_settings().max_dist = v; });
    choice("texture", G, "Surface texture", {"Flat", "Scans", "Grid", "Scans + grid"},
           [&] { return R.texture_mode(); }, [&](float v) { R.set_texture_mode(std::floor(v + 0.5f)); });
    // The scans' anisotropic filtering: 1, 2, 4, 8, 16 as choices 0..4.
    choice("aniso", G, "Texture filtering", {"Trilinear", "Anisotropic 2x", "Anisotropic 4x", "Anisotropic 8x",
                                             "Anisotropic 16x"},
           [&] { return std::floor(std::log2(R.scan_aniso()) + 0.5f); },
           [&](float v) { R.set_scan_aniso(std::exp2(std::floor(v + 0.5f))); });
    // The sun's cascades. What it buys is the near two: a dappled wood's
    // sunflecks and how close a shadow stays to its caster's foot. The
    // labels carry the atlas's memory, since that is the thing a player
    // with a small card is choosing against.
    choice("shadow_quality", G, "Shadow resolution",
           {"Low (64 MB)", "Medium (256 MB)", "High (256 MB)", "Very high (576 MB)", "Ultra (1024 MB)"},
           [&] { return R.shadow_quality(); }, [&](float v) { R.set_shadow_quality(v); });

    // Time.
    range("time", "Time", "Time of day", 0.0f, 24.0f, 0.05f, "h",
          [&] { return R.time_of_day(); }, [&](float v) { R.set_time_of_day(v); });
    toggle("time_lapse", "Time", "Run the clock (1 h / 10 s)", [] { return g_time_lapse; },
           [](bool b) { g_time_lapse = b; });

    // Weather. Setting the storm or the wind fixes the dial; "automatic"
    // hands it back to the seed's weather.
    const char* W = "Weather";
    toggle("weather_auto", W, "Automatic weather", [&] { return R.weather().automatic(); },
           [&](bool b) { if (b) R.weather().set_auto(); else R.set_sea_state(R.sea_state()); });
    range("storm", W, "Storm", 0.0f, 1.0f, 0.01f, "", [&] { return R.sea_state(); },
          [&](float v) { R.set_sea_state(v); });
    range("wind", W, "Wind speed", 0.0f, 30.0f, 0.5f, "m/s", [&] { return R.weather_state().wind_speed; },
          [&](float v) { R.weather().set_wind(v); });
    range("wind_dir", W, "Wind heading", 0.0f, 359.0f, 1.0f, "deg",
          [&] {
              const engine::WeatherState& w = R.weather_state();
              float h = std::atan2(w.wind_dir[1], w.wind_dir[0]) * 57.29578f;
              return h < 0.0f ? h + 360.0f : h;
          },
          [&](float v) { R.weather().set_heading(v * 0.01745329f); });
    range("swell", W, "Swell height", 0.0f, 4.0f, 0.05f, "m", [&] { return R.weather_state().swell_hs; },
          [&](float v) { R.weather().set_swell(v); });
    toggle("rain_auto", W, "Rain follows the storm", [&] { return R.rain_override() < 0.0f; },
           [&](bool b) { R.set_rain(b ? -1.0f : R.rain_intensity()); });
    range("rain", W, "Rain", 0.0f, 1.0f, 0.01f, "", [&] { return R.rain_intensity(); },
          [&](float v) { R.set_rain(v); });
    toggle("wet_auto", W, "Wetness follows the rain", [&] { return R.wet_override() < 0.0f; },
           [&](bool b) {
               float wet = 0.0f, puddle = 0.0f;
               R.wetness(wet, puddle);
               R.set_wet(b ? -1.0f : wet);
           });
    range("wet", W, "Wetness", 0.0f, 1.0f, 0.01f, "",
          [&] {
              float wet = 0.0f, puddle = 0.0f;
              R.wetness(wet, puddle);
              return wet;
          },
          [&](float v) { R.set_wet(v); });
    toggle("clouds", W, "Clouds", [&] { return R.clouds(); }, [&](bool b) { R.set_clouds(b); });
    toggle("rain_drawn", W, "Rain drawn", [&] { return R.rain_on(); }, [&](bool b) { R.set_rain_on(b); });
    toggle("lightning", W, "Lightning", [&] { return R.lightning_on(); }, [&](bool b) { R.set_lightning(b); });

    // Fog. The height layers as their sea-level VISIBILITY (the 2% contrast
    // distance, 3.912 / sigma) and their thickness (the e-folding height);
    // the shader still takes sigma.
    // Bare ground past the near field (scan_library.h GroundLook): the
    // authored values are archetypes.json's ground_look.
    const char* GL = "Terrain";
    engine::GroundLook& gl = R.ground_look();
    range("ground_variation", GL, "Ground: macro variation", 0.0f, 2.0f, 0.05f, "x",
          [&gl] { return gl.variation; }, [&gl](float v) { gl.variation = v; });
    range("ground_fade_from", GL, "Ground: scan fades from", 0.0f, 400.0f, 5.0f, "m",
          [&gl] { return gl.fade[0]; }, [&gl](float v) { gl.fade[0] = v; });
    range("ground_fade_to", GL, "Ground: scan is its mean by", 10.0f, 1000.0f, 5.0f, "m",
          [&gl] { return gl.fade[1]; }, [&gl](float v) { gl.fade[1] = v; });
    toggle("ground_hex", GL, "Ground: hex-tiling", [&gl] { return gl.hex; }, [&gl](bool b) { gl.hex = b; });
    range("ground_far_detail", GL, "Ground: far detail", 0.0f, 1.5f, 0.05f, "x",
          [&gl] { return gl.far_detail; }, [&gl](float v) { gl.far_detail = v; });
    range("ground_far_scale", GL, "Ground: far detail scale", 2.0f, 20.0f, 0.1f, "x tile",
          [&gl] { return gl.far_scale; }, [&gl](float v) { gl.far_scale = v; });
    // Rock (scan_library.h RockLook): archetypes.json's rock_look.
    engine::RockLook& rl = R.rock_look();
    toggle("rock_hex", GL, "Rock: hex-tiling", [&rl] { return rl.hex; }, [&rl](bool b) { rl.hex = b; });
    range("rock_hex_turn", GL, "Rock: hex turns up to", 0.0f, 180.0f, 1.0f, "deg",
          [&rl] { return rl.hex_turn_deg; }, [&rl](float v) { rl.hex_turn_deg = v; });
    range("rock_far", GL, "Rock: far layer", 0.0f, 1.0f, 0.05f, "x",
          [&rl] { return rl.far_share; }, [&rl](float v) { rl.far_share = v; });
    range("rock_far_scale", GL, "Rock: far layer scale", 2.0f, 12.0f, 0.1f, "x tile",
          [&rl] { return rl.far_scale; }, [&rl](float v) { rl.far_scale = v; });
    range("rock_far_from", GL, "Rock: far layer from", 0.0f, 200.0f, 1.0f, "m",
          [&rl] { return rl.far_fade[0]; }, [&rl](float v) { rl.far_fade[0] = v; });
    range("rock_far_to", GL, "Rock: far layer whole by", 1.0f, 400.0f, 1.0f, "m",
          [&rl] { return rl.far_fade[1]; }, [&rl](float v) { rl.far_fade[1] = v; });

    const char* F = "Fog";
    toggle("mist", F, "Mist (near, patchy)", [&] { return R.fog(); }, [&](bool b) { R.set_fog(b); });
    range("mist_density", F, "Mist density", 0.0f, 5.0f, 0.05f, "x", [&] { return R.fog_density(); },
          [&](float v) { R.set_fog_density(v); });
    range("mist_top", F, "Mist thins above", 0.0f, 400.0f, 5.0f, "m",
          [&] { return R.fog_settings().mist_top[0]; }, [&](float v) { R.fog_settings().mist_top[0] = v; });
    toggle("height_fog", F, "Height fog (exploration)", [&] { return R.height_fog(); },
           [&](bool b) { R.set_height_fog(b); });
    range("height_fog_scale", F, "Height fog density", 0.0f, 5.0f, 0.05f, "x",
          [&] { return R.height_fog_scale(); }, [&](float v) { R.set_height_fog_scale(v); });
    auto layer = [&](const char* id, const char* label, float* lp, float vmin, float vmax, float vstep,
                     float hmax, float hstep) {
        range(std::string(id) + "_vis", F, std::string(label) + ": visibility at sea level", vmin, vmax, vstep,
              "m", [lp] { return lp[0] > 0.0f ? 3.912f / lp[0] : 1e6f; },
              [lp](float v) { lp[0] = 3.912f / (v > 1.0f ? v : 1.0f); });
        range(std::string(id) + "_height", F, std::string(label) + ": thickness", 5.0f, hmax, hstep, "m",
              [lp] { return lp[1]; }, [lp](float v) { lp[1] = v; });
    };
    engine::FogSettings& fs = R.fog_settings();
    layer("ground", "Ground layer", fs.ground, 100.0f, 20000.0f, 50.0f, 500.0f, 5.0f);
    layer("valley", "Valley layer (dawn peak)", fs.valley, 50.0f, 5000.0f, 10.0f, 300.0f, 5.0f);
    layer("deep", "Deep layer", fs.deep, 2000.0f, 200000.0f, 500.0f, 5000.0f, 50.0f);
    range("valley_noon", F, "Valley layer left at noon", 0.0f, 1.0f, 0.01f, "",
          [&] { return R.fog_settings().valley_noon; }, [&](float v) { R.fog_settings().valley_noon = v; });
    range("valley_wind", F, "Wind that clears the valleys", 1.0f, 20.0f, 0.5f, "m/s",
          [&] { return R.fog_settings().valley_wind; }, [&](float v) { R.fog_settings().valley_wind = v; });

    // Exposure.
    // The near field's probes (near_field.h Schedule): how often the box round
    // the camera is traced, and how long probes remember, in Hz and seconds.
    {
        const char* NF = "Near field";
        static engine::NearField::Schedule& S = R.near_field_schedule();
        range("nf_near_memory", NF, "Probes' memory", 0.05f, 3.0f, 0.05f, "s",
              [] { return S.near_memory; }, [](float v) { S.near_memory = v; });
        range("nf_coarse_memory", NF, "Coarse level's memory", 0.1f, 5.0f, 0.1f, "s",
              [] { return S.coarse_memory; }, [](float v) { S.coarse_memory = v; });
        range("nf_light_memory", NF, "By a moving light", 0.02f, 1.0f, 0.02f, "s",
              [] { return S.light_memory; }, [](float v) { S.light_memory = v; });
        // How fast daylight dies down a cave (sky_access.h): archetypes.json
        // `underground` sky_falloff_m; for cave designs to come.
        range("nf_sky_falloff", NF, "Daylight's falloff down a cave", 2.0f, 60.0f, 1.0f, "m",
              [] { return S.sky_falloff; }, [](float v) { S.sky_falloff = v; });
    }
    // A LOCAL LIGHT'S BOUNCE, which has no ground truth in this engine:
    // 0.2 of what the light puts at 1.5 m, wrapped round the normal. Live,
    // and 0 is the A/B for anything that reads as a second shadow round a
    // campfire -- the fill's own visibility is the light's shadow eroded
    // towards it, so it is the only thing in the frame that can put a
    // second edge inside a local light's shadow.
    range("local_fill", "Lighting", "Light bounce fill", 0.0f, 0.5f, 0.02f, "",
          [&] { return R.local_fill(); }, [&](float v) { R.set_local_fill(v); });
    // And how far towards the light its visibility is tested from. 0 ships:
    // any reach lights a shadow NEAR the thing casting it, which is
    // backwards, and this is here so that can be looked at again rather
    // than taken on trust.
    range("fill_reach", "Lighting", "Bounce fill reach", 0.0f, 2.0f, 0.1f, "m",
          [&] { return R.local_fill_reach(); }, [&](float v) { R.set_local_fill_reach(v); });
    // The cascades' normal offset, in texels. It trades acne on rough
    // ground against light LEAKING along the foot of anything vertical --
    // lifting the receiver by it moves the shadow boundary off the wall by
    // that over tan(sun elevation), which under a low sun is several times
    // the offset, and a building is nothing but vertical feet.
    range("shadow_normal_offset", "Lighting", "Shadow normal offset", 0.0f, 3.0f, 0.05f, "texels",
          [&] { return R.shadow_normal_offset(); }, [&](float v) { R.set_shadow_normal_offset(v); });
    range("shadow_bias", "Lighting", "Shadow depth bias", 0.0f, 0.2f, 0.005f, "m",
          [&] { return R.shadow_bias(); }, [&](float v) { R.set_shadow_bias(v); });
    // HOW DARK A WINDOWLESS SHED IS AT NOON, and since 2026-12-03 it is
    // 0: the near field answers 1.9% on the geometry alone, so a constant
    // over it was deciding the look in the one case it touches rather than
    // guarding anything. **It touches exactly one case.** With an opening
    // the picture is the same image at 0.05 and at 0 (0.072 mean |dLuma|,
    // 0.01% of pixels over 2 levels): at 13.7% of the open hemispheres the
    // `max` in gi_diffuse never picks the floor, so every ratio either way
    // -- a doorway worth 7.2x the sealed room against 2.2x -- is the
    // sealed DENOMINATOR moving and not an opening getting brighter.
    // The argument for 0.05 was never wrong, only misplaced: a timber
    // shell IS boards with gaps, which belongs in the piece's own
    // transmission (decision 2's `occludes_light` machinery) where a
    // stone cellar does not pay it too. Until that bit exists a sealed
    // timber shed is darker here than it physically should be. Live,
    // because what a shed should feel like is found by standing in one.
    range("build_enclosure", "Build", "Sealed room keeps", 0.0f, 0.25f, 0.01f, "",
          [&] { return R.build_floor(); }, [&](float v) { R.set_build_floor(v); });
    // HOW MUCH OF A ROOM'S LIGHT COMES FROM A LAMP (ADR-010 decision 7).
    // 0 is `--no-build-emit`: the panel still glows and the room it is in
    // goes dark, which is the A/B for anything that looks like light from
    // nowhere. Live, because what a lit room should feel like is found by
    // standing in one and not by arithmetic.
    range("build_emit", "Build", "Lamps light the room", 0.0f, 4.0f, 0.1f, "",
          [&] { return R.build_emit(); }, [&](float v) { R.set_build_emit(v); });
    // THE ONLY TUNING NUMBER SNAPPING HAS (placement.h): how near a join
    // has to be -- to the crosshair, or to one of the ghost's own points,
    // whichever is nearer -- before the ghost takes it. One module is the
    // reasoned value and it is here live anyway, because how grabby a
    // snap should feel is found by building with it, not by arithmetic.
    range("build_snap_radius", "Build", "Snap radius",
          0.25f, 2.0f, 0.05f, "m", [] { return g_placement.snap_radius(); },
          [](float v) { g_placement.set_snap_radius(v); });
    // INFINITE MATERIALS for build testing (survival.h). In the tuning
    // panel rather than the options screen because it is a debug dial,
    // live and never saved: `, the panel, this toggle, and every piece in
    // the build menu is buildable for nothing with the bag untouched.
    toggle("build_free", "Build", "Free materials (debug)",
           [] { return g_surv_ok && g_surv.free_materials(); },
           [](bool b) { if (g_surv_ok) g_surv.set_free_materials(b); });
    const char* E = "Exposure";
    range("ev_comp", E, "Exposure compensation", -4.0f, 4.0f, 0.25f, "EV", [&] { return R.ev_comp(); },
          [&](float v) { R.set_ev_comp(v); });
    choice("tonemap", E, "Tonemap", {"Raw", "AgX", "ACES"}, [&] { return float(R.tonemap()); },
           [&](float v) { R.set_tonemap(unsigned(v + 0.5f)); });
    range("agx_saturation", E, "AgX saturation", 0.5f, 2.0f, 0.05f, "", [&] { return R.agx_saturation(); },
          [&](float v) { R.set_agx_saturation(v); });
    range("agx_power", E, "AgX power (contrast)", 0.5f, 2.5f, 0.05f, "", [&] { return R.agx_power(); },
          [&](float v) { R.set_agx_power(v); });
    // Dark vision (renderer.h DarkVision): the eye's floor by its sky, how it
    // adapts, and the display's dark floor.
    {
        engine::Renderer::DarkVision& dv = R.dark_vision();
        range("ev_floor_open", E, "Darkest the eye adapts to, open sky", -3.0f, 4.0f, 0.25f, "EV100",
              [&dv] { return dv.floor_open; }, [&dv](float v) { dv.floor_open = v; });
        range("ev_floor_under", E, "Darkest the eye adapts to, underground", -3.0f, 6.0f, 0.25f, "EV100",
              [&dv] { return dv.floor_under; }, [&dv](float v) { dv.floor_under = v; });
        range("ev_floor_lit", E, "Darkest the eye adapts to, a light in view", -4.0f, 4.0f, 0.25f, "EV100",
              [&dv] { return dv.floor_lit; }, [&dv](float v) { dv.floor_lit = v; });
        range("indoor_stops", E, "Indoors: stops under the open sky's own", 0.0f, 14.0f, 0.25f, "stops",
              [&dv] { return dv.indoor_stops; }, [&dv](float v) { dv.indoor_stops = v; });
        range("lit_key", E, "A light in the dark: its lit part over grey", 0.0f, 4.0f, 0.25f, "stops",
              [&dv] { return dv.lit_key; }, [&dv](float v) { dv.lit_key = v; });
        range("adapt_dark", E, "Into the dark", 0.1f, 10.0f, 0.1f, "s",
              [&dv] { return dv.dark; }, [&dv](float v) { dv.dark = v; });
        range("adapt_light", E, "Into the light", 0.1f, 5.0f, 0.05f, "s",
              [&dv] { return dv.light; }, [&dv](float v) { dv.light = v; });
        toggle("dark_display", E, "Dark vision display floor", [&dv] { return dv.on; }, [&dv](bool b) { dv.on = b; });
        range("dark_lift", E, "Dark floor lift", 0.0f, 0.06f, 0.0025f, "",
              [&dv] { return dv.lift; }, [&dv](float v) { dv.lift = v; });
        range("dark_threshold", E, "Colour fades below", 0.01f, 3.0f, 0.01f, "nits",
              [&dv] { return dv.threshold; }, [&dv](float v) { dv.threshold = v; });
    }

    // Digging (right mouse; , . step it). The HUD reads this too.
    {
        std::vector<std::string> names;
        for (int i = 0; i < kDigSizes; ++i) {
            char b[32];
            std::snprintf(b, sizeof b, "%.2f m", kDigRadii[i]);
            names.push_back(b);
        }
        choice("dig_radius", "Dig", "Dig radius", names, [] { return float(g_dig_size); },
               [](float v) {
                   const int i = int(v + 0.5f);
                   g_dig_size = i < 0 ? 0 : (i >= kDigSizes ? kDigSizes - 1 : i);
               });
    }

    // Lights.
    toggle("torch", "Lights", "Carry a torch", [&] { return R.carried_torch(); },
           [&](bool b) { R.set_carried_torch(b); });

    // Trees: the depth prepass, live, for A/B (--no-tree-prepass).
    toggle("tree_prepass", "Trees", "Depth prepass", [&] { return R.tree_prepass(); },
           [&](bool b) { R.set_tree_prepass(b); });
    // Terrain: its depth prepass, live, for A/B (--no-terrain-prepass).
    toggle("terrain_prepass", "Terrain", "Depth prepass", [&] { return R.terrain_prepass(); },
           [&](bool b) { R.set_terrain_prepass(b); });
}

// Brings the UI up over the window loop. Failure leaves the engine as it was
// before the UI existed (Esc releases the mouse, then quits); the reason is
// in build/ui_log.txt.
void setup_ui(HWND hwnd) {
    register_tunables();
    g_host.quit = [] { PostQuitMessage(0); };
    g_host.set_paused = [](bool p) { g_paused = p; };
    g_host.paused = [] { return g_paused; };
    g_host.capture_mouse = [hwnd](bool on) { set_capture(hwnd, on); };
    g_host.display = [hwnd] { return current_display(hwnd); };
    g_host.display_modes = [hwnd] { return display_modes(hwnd); };
    g_host.apply_display = [hwnd](const engine::ui::DisplayState& d) { apply_display(hwnd, d); };
    if (g_surv_ok) {
        g_host.player = [] {
            engine::ui::PlayerView p;
            p.health = g_surv.health();
            p.max_health = g_surv.max_health();
            p.stamina = g_surv.stamina();
            p.max_stamina = g_surv.max_stamina();
            p.since_stamina = g_surv.since_stamina_use();
            p.dead = g_surv.dead();
            p.walking = g_walk;
            p.day = g_surv.day();
            p.hour = g_surv.hour();
            p.equipped = g_surv.equipped() + 1;
            switch (g_surv.hand()) {
                case engine::player::ToolUse::Axe: p.hand = "axe"; break;
                case engine::player::ToolUse::Torch: p.hand = "torch"; break;
                case engine::player::ToolUse::Dig: p.hand = "dig"; break;
                case engine::player::ToolUse::Hammer: p.hand = "hammer"; break;
                case engine::player::ToolUse::Weapon: p.hand = "weapon"; break;
                default: break;
            }
            p.crouching = g_walk && g_crouch;
            p.noise_db = g_stealth.level_db();
            p.visibility = g_stealth.visibility();
            p.light = g_stealth.light();
            p.lux = g_stealth.lux();
            p.hurt = g_hurt;
            for (const engine::player::ActiveFood& f : g_surv.foods()) {
                engine::ui::FoodView v;
                v.id = g_items[f.item].id;
                v.name = g_items[f.item].name;
                v.value = g_surv.food_value(f);
                v.share = g_surv.food_share(f);
                v.time_left = f.time_left;
                v.can_eat = g_surv.can_eat_again(f);
                p.foods.push_back(v);
            }
            return p;
        };
        g_host.inventory = [] {
            std::vector<engine::ui::SlotView> v(engine::player::Inventory::kSlots);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i) {
                const engine::player::Slot& sl = g_surv.inventory().at(i);
                if (sl.empty()) continue;
                v[size_t(i)].id = g_items[sl.item].id;
                v[size_t(i)].name = g_items[sl.item].name;
                v[size_t(i)].count = sl.count;
            }
            return v;
        };
        g_host.item = [](const std::string& id) {
            engine::ui::ItemView v;
            const int i = g_items.find(id);
            if (i < 0) return v;
            const engine::player::ItemDef& d = g_items[i];
            v.found = true;
            v.id = d.id;
            v.name = d.name;
            v.description = d.description;
            v.kind = d.kind == engine::player::ItemKind::Food ? "food"
                   : d.kind == engine::player::ItemKind::Tool ? "tool" : "resource";
            v.stack = d.stack;
            v.health = d.food.health;
            v.stamina = d.food.stamina;
            v.regen = d.food.regen;
            v.duration = d.food.duration_s;
            return v;
        };
        g_host.use_slot = [](int i) { use_hotbar_slot(i); };
        g_host.move_slot = [](int a, int b) { return g_surv.move_slot(a, b); };
        g_host.split_slot = [](int a, int b) { return g_surv.split_slot(a, b); };
        g_host.prompt = [] { return g_prompt; };
        g_host.messages = [] {
            std::vector<std::string> m;
            m.swap(g_hud_msgs);
            return m;
        };
        g_host.captured = [] { return g_captured; };
        g_host.recipes = [] { return recipe_views(false); };
        g_host.build_recipes = [] { return recipe_views(true); };
        g_host.build_select = [](const std::string& id) { build_select(id); };
        g_host.craft = [](const std::string& id) {
            if (!g_recipes_ok) return std::string("no crafting");
            const int r = g_recipes.find(id);
            const engine::player::CraftResult c = g_surv.craft(r);
            if (c == engine::player::CraftResult::Ok) return std::string();
            return std::string(engine::player::Survival::craft_message(c));
        };
        g_host.journal = [](int count) { return journal_views(count); };
        g_host.toasts = [] {
            std::vector<engine::ui::JournalView> v;
            if (!g_surv_ok) return v;
            for (const engine::player::JournalEntry& e : g_surv.journal().take_toasts())
                v.push_back(journal_view(e));
            return v;
        };
        g_host.image = [](const std::string& name, std::vector<unsigned char>& rgba, int& w, int& h) {
            const int i = g_items.find(name);
            if (i < 0) return false;
            engine::player::paint_icon(g_items[i], 64, rgba);
            w = h = 64;
            return true;
        };
    }
    std::string err;
    if (!g_ui.init(hwnd, g_renderer.device(), g_renderer.width(), g_renderer.height(), &g_host, err)) {
        if (FILE* ef = std::fopen("build/engine_error.txt", "w")) {
            std::fprintf(ef, "ui init failed (running without it):\n%s\n", err.c_str());
            std::fclose(ef);
        }
        return;
    }
    g_renderer.set_overlay([](ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT w, UINT h) {
        g_ui.draw(cmd, rtv, w, h);
    });
}

// --survival-test: the player's rules and the forage layer, headless.
// build/survival_test.txt says PASS or FAIL per check; the run's exit code
// is the number of failures. Three parts:
//   A. the rules (engine/player/survival.h) on a TEST item table it writes
//      itself (build/survival_test_items.json: four foods and an axe), so a
//      retuned items.json moves nothing here;
//   B. the shipping seed's forage round the spawn: streamed, the nearest
//      plant picked, ripe again exactly regrow_days later, picks saved and
//      loaded;
//   C. stills: that plant before and after the pick (build/forage_ripe.bmp,
//      build/forage_picked.bmp), and the HUD and the inventory over the
//      world with a few foods eaten (build/survival_hud.bmp,
//      build/survival_inventory.bmp).
// --nav-report (ADR-007, phase 3): the navmesh round the spawn. Tiles built
// and their cost, how much walkable land the mesh covers, trunks kept out, a
// path across the meadow, a swim, a log laid across that path, a dig under
// the mesh; build/nav_report.txt and a top-down map, build/nav_report.bmp.
namespace {

void write_bmp24(const char* path, int w, int h, const std::vector<uint8_t>& rgb) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    const int row = (w * 3 + 3) & ~3;
    const uint32_t size = 54u + uint32_t(row * h);
    uint8_t hd[54] = {'B', 'M'};
    auto put32 = [&](int at, uint32_t v) { for (int k = 0; k < 4; ++k) hd[at + k] = uint8_t(v >> (8 * k)); };
    put32(2, size); put32(10, 54); put32(14, 40); put32(18, uint32_t(w)); put32(22, uint32_t(h));
    hd[26] = 1; hd[28] = 24;
    std::fwrite(hd, 1, 54, f);
    std::vector<uint8_t> line(size_t(row), 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t* c = &rgb[(size_t(y) * w + x) * 3];
            line[size_t(x) * 3] = c[2]; line[size_t(x) * 3 + 1] = c[1]; line[size_t(x) * 3 + 2] = c[0];
        }
        std::fwrite(line.data(), 1, line.size(), f);
    }
    std::fclose(f);
}

// Distance in plan from p to the segment a-b.
float plan_dist(const float p[3], const float a[3], const float b[3]) {
    const float sx = b[0] - a[0], sz = b[2] - a[2], l2 = sx * sx + sz * sz;
    float u = l2 > 1e-6f ? ((p[0] - a[0]) * sx + (p[2] - a[2]) * sz) / l2 : 0.0f;
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    const float dx = p[0] - (a[0] + sx * u), dz = p[2] - (a[2] + sz * u);
    return std::sqrt(dx * dx + dz * dz);
}

// Plan distance between segments p-q and a-b (sampled; fine for a check).
float seg_dist(const float p[3], const float q[3], const float a[3], const float b[3]) {
    float best = 1e30f;
    for (int i = 0; i <= 64; ++i) {
        const float u = float(i) / 64.0f;
        const float x[3] = {p[0] + (q[0] - p[0]) * u, 0.0f, p[2] + (q[2] - p[2]) * u};
        best = (std::min)(best, plan_dist(x, a, b));
    }
    return best;
}

}  // namespace

int run_nav_report() {
    std::remove("build/nav_report.txt");
    FILE* f = std::fopen("build/nav_report.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[400];
    check(g_nav_ok, "the navmesh started");
    if (!g_nav_ok) { std::fclose(f); return fails; }
    const engine::WorldGpu& wg = g_renderer.world();
    const float sea = wg.table().sea_level;
    const float kR = 224.0f;   // the report reaches further than play (192 m) for the swim
    using engine::nav::kFlagWalk;
    using engine::nav::kFlagWade;
    using engine::nav::kFlagSwim;
    const unsigned short kGround = kFlagWalk | kFlagWade, kAll = kFlagWalk | kFlagWade | kFlagSwim;

    // Stand at the spawn; stream the world, physics, trees and rocks, and the tiles.
    g_walk = true;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    auto settle = [&](int min_frames, int max_frames) {
        LARGE_INTEGER fq, a, b;
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&a);
        int i = 0;
        for (; i < max_frames; ++i) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, float(i) / 60.0f, v);
            g_renderer.render(v);
            g_nav.update(g_spawn.x, g_spawn.z, kR);
            if (i >= min_frames && g_nav.settled()) break;
        }
        QueryPerformanceCounter(&b);
        return std::make_pair(i, double(b.QuadPart - a.QuadPart) * 1000.0 / double(fq.QuadPart));
    };
    const auto first = settle(60, 20000);
    const engine::nav::NavWorld::Stats st0 = g_nav.stats();
    std::fprintf(f, "\nA. tiles within %.0f m of the spawn (%.0f, %.1f, %.0f)\n", kR, g_spawn.x, g_spawn.ground, g_spawn.z);
    std::snprintf(buf, sizeof buf, "      %zu tiles with polys, %zu empty, %lld polys; built %zu, failed %zu; "
                  "%.0f ms a tile (max %.0f), %.0f thousand field samples a tile; settled in %d frames, %.1f s",
                  st0.tiles, st0.empty, st0.polys, st0.built, st0.failed, st0.built ? st0.ms_total / double(st0.built) : 0.0,
                  st0.ms_max, st0.built ? double(st0.samples) / double(st0.built) / 1000.0 : 0.0, first.first,
                  first.second / 1000.0);
    std::fprintf(f, "%s\n", buf);
    check(g_nav.settled() && st0.failed == 0 && st0.tiles > 0, "every tile built " + st0.last_error);

    // B. Coverage: dry, gentle land within 100 m.
    std::fprintf(f, "\nB. coverage\n");
    uint64_t hs = 0x9E3779B97F4A7C15ull;
    auto rnd = [&]() { hs ^= hs << 13; hs ^= hs >> 7; hs ^= hs << 17; return float(hs >> 40) / float(1u << 24); };
    int land = 0, on = 0, near_trunk = 0;
    std::vector<std::array<float, 3> > onmesh;
    const auto& trees = g_renderer.tree_field().standing();
    for (int i = 0; i < 4000 && land < 2000; ++i) {
        const float a = rnd() * 6.2831853f, r = 100.0f * std::sqrt(rnd());
        const float x = g_spawn.x + std::sin(a) * r, z = g_spawn.z + std::cos(a) * r;
        const float y = wg.height(x, z);
        if (y < sea + 0.3f) continue;
        const float gx = (wg.height(x + 1.0f, z) - wg.height(x - 1.0f, z)) * 0.5f;
        const float gz = (wg.height(x, z + 1.0f) - wg.height(x, z - 1.0f)) * 0.5f;
        if (gx * gx + gz * gz > 0.5f) continue;   // under ~35 degrees
        bool trunk = false;
        for (const worldgen::TreeInstance& t : trees)
            if ((t.x - x) * (t.x - x) + (t.z - z) * (t.z - z) < 2.25f) { trunk = true; break; }
        if (trunk) { ++near_trunk; continue; }
        ++land;
        const float p[3] = {x, y, z}, ext[3] = {0.75f, 1.5f, 0.75f};
        float q[3];
        if (g_nav.nearest(p, ext, kGround, q) && std::fabs(q[0] - x) < 0.75f && std::fabs(q[2] - z) < 0.75f) {
            ++on;
            onmesh.push_back({q[0], q[1], q[2]});
        }
    }
    std::snprintf(buf, sizeof buf, "%d of %d points on dry ground under 35 degrees (and 1.5 m from a trunk) are on the mesh: %.1f%%",
                  on, land, land ? 100.0 * on / land : 0.0);
    check(land > 0 && on * 100 >= land * 75, buf);

    // C. Trunks: no tree's axis is on the mesh.
    std::fprintf(f, "\nC. trunks\n");
    int tested = 0, through = 0;
    float worst = 1e30f;   // the least clearance past the trunk, over every tree
    for (const worldgen::TreeInstance& t : trees) {
        const float dx = t.x - g_spawn.x, dz = t.z - g_spawn.z;
        if (dx * dx + dz * dz > 100.0f * 100.0f) continue;
        const engine::TreeLook& lk = g_renderer.trees().look(t.species);
        const float tr = g_renderer.trees().model(t.species, t.variant).trunk_radius * t.height / lk.nominal_height;
        const float p[3] = {t.x, t.y, t.z}, ext[3] = {tr + 0.5f, 1.5f, tr + 0.5f};
        float q[3];
        ++tested;
        if (g_nav.nearest(p, ext, kAll, q)) {
            const float d = std::sqrt((q[0] - t.x) * (q[0] - t.x) + (q[2] - t.z) * (q[2] - t.z));
            worst = (std::min)(worst, d - tr);
            if (d < tr + 0.2f) {
                if (through < 12) {
                    unsigned char ar = 0;
                    float q2[3];
                    g_nav.nearest(p, ext, kAll, q2, &ar);
                    int gathered = 0;
                    engine::nav::TileInput ti;
                    ti.tx = int(std::floor(t.x / 64.0f)); ti.tz = int(std::floor(t.z / 64.0f)); ti.size = 64.0f;
                    gather_nav(ti);
                    for (const auto& o : ti.obstacles) if (!o.capsule && o.a[0] == t.x && o.a[2] == t.z) gathered = 1;
                    std::fprintf(f, "      tree %u species %u at (%.2f, %.2f, %.2f) r %.2f: mesh at (%.2f, %.2f, %.2f) %.2f m off, area %d, gathered %d, ground %.2f\n",
                                 t.id, unsigned(t.species), t.x, t.y, t.z, tr, q[0], q[1], q[2], d, int(ar), gathered,
                                 g_renderer.ground_below(t.x, t.z, t.y + 10.0f));
                }
                ++through;
            }
        }
    }
    std::snprintf(buf, sizeof buf, "the mesh keeps 0.2 m clear of every trunk: %d of %d trees within 100 m nearer; "
                  "least clearance %.2f m past the bark (the agent is 0.4 m)", through, tested, worst);
    check(tested > 0 && through == 0, buf);

    // D. Paths across the meadow, 80 m in eight directions.
    std::fprintf(f, "\nD. paths, 80 m from the spawn\n");
    const float start[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
    std::vector<float> best_path;
    float best_end[3] = {0, 0, 0};
    int complete_n = 0, sane = 0;
    for (int k = 0; k < 8; ++k) {
        const float a = float(k) * 0.78539816f;
        const float b[3] = {g_spawn.x + std::sin(a) * 80.0f, 0.0f, g_spawn.z + std::cos(a) * 80.0f};
        float bb[3] = {b[0], wg.height(b[0], b[2]), b[2]};
        std::vector<float> pts;
        float len = 0.0f;
        bool complete = false;
        const bool ok = g_nav.path(start, bb, kGround, pts, &len, &complete);
        std::fprintf(f, "      %3.0f deg: %s, %zu corners, %.1f m (%.2f x straight)\n", a * 57.29578f,
                     !ok ? "no path" : (complete ? "complete" : "partial"), pts.size() / 3, len, len / 80.0f);
        if (ok && complete) {
            ++complete_n;
            if (len < 80.0f * 2.0f) ++sane;
            if (best_path.empty()) { best_path = pts; std::memcpy(best_end, bb, sizeof best_end); }
        }
    }
    check(complete_n > 0 && sane == complete_n,
          std::to_string(complete_n) + " of 8 reach their target, each under twice the straight line");

    // E. A swim: the nearest deep water, from the spawn's land.
    std::fprintf(f, "\nE. a swim\n");
    float water[3] = {0, 0, 0};
    bool found = false;
    for (float r = 8.0f; r < 190.0f && !found; r += 4.0f)
        for (int k = 0; k < 32 && !found; ++k) {
            const float a = float(k) * 0.19634954f;
            const float x = g_spawn.x + std::sin(a) * r, z = g_spawn.z + std::cos(a) * r;
            if (wg.height(x, z) < sea - 2.5f) {
                // 12 m on into the deep, if it stays deep.
                const float x2 = x + std::sin(a) * 12.0f, z2 = z + std::cos(a) * 12.0f;
                const bool deeper = wg.height(x2, z2) < sea - 2.5f;
                water[0] = deeper ? x2 : x; water[1] = sea; water[2] = deeper ? z2 : z;
                found = true;
            }
        }
    std::vector<float> swim_path;
    if (!found) {
        std::fprintf(f, "      no deep water within 190 m of the spawn: not tested\n");
    } else {
        float len = 0.0f, len2 = 0.0f;
        bool c_all = false, c_ground = false;
        std::vector<float> p2;
        const bool ok = g_nav.path(start, water, kAll, swim_path, &len, &c_all);
        g_nav.path(start, water, kGround, p2, &len2, &c_ground);
        unsigned char area = 0;
        float q[3];
        const float ext[3] = {1.0f, 2.0f, 1.0f};
        g_nav.nearest(water, ext, kAll, q, &area);
        std::snprintf(buf, sizeof buf, "to (%.0f, %.0f), %.0f m of water under it: amphibious %s (%.0f m), on foot %s; the water's area %d (swim %d)",
                      water[0], water[2], sea - wg.height(water[0], water[2]), ok && c_all ? "complete" : "NOT complete",
                      len, c_ground ? "complete" : "stops short", int(area), int(engine::nav::kAreaSwim));
        check(ok && c_all && !c_ground && area == engine::nav::kAreaSwim, buf);
    }

    // F. A log laid across the first complete path: rebuilt, the path goes round.
    std::fprintf(f, "\nF. a log across the path\n");
    std::vector<float> log_path;
    engine::nav::Obstacle log;
    if (best_path.size() >= 6) {
        // Half way along the path's first long leg.
        size_t leg = 0;
        float leg_len = 0.0f;
        for (size_t i = 0; i + 1 < best_path.size() / 3; ++i) {
            const float* p = &best_path[i * 3];
            const float* q = &best_path[i * 3 + 3];
            const float l = std::sqrt((q[0] - p[0]) * (q[0] - p[0]) + (q[2] - p[2]) * (q[2] - p[2]));
            if (l > leg_len) { leg_len = l; leg = i; }
        }
        const float* p = &best_path[leg * 3];
        const float* q = &best_path[leg * 3 + 3];
        const float mx = 0.5f * (p[0] + q[0]), mz = 0.5f * (p[2] + q[2]);
        const float dx = (q[0] - p[0]) / leg_len, dz = (q[2] - p[2]) / leg_len;
        const float gy = wg.height(mx, mz);
        log.capsule = true;
        log.r = 0.35f;
        // Lying level on the highest ground under it, as a log comes to rest.
        log.a[0] = mx - dz * 5.0f; log.a[2] = mz + dx * 5.0f;
        log.b[0] = mx + dz * 5.0f; log.b[2] = mz - dx * 5.0f;
        float top = -1e30f;
        for (int k = 0; k <= 40; ++k) {
            const float u = float(k) / 40.0f;
            top = (std::max)(top, g_renderer.ground_below(log.a[0] + (log.b[0] - log.a[0]) * u,
                                                          log.a[2] + (log.b[2] - log.a[2]) * u, gy + 20.0f));
        }
        log.a[1] = log.b[1] = top + log.r;
        (void)gy;
        float before = 0.0f;
        for (size_t i = 0; i + 1 < best_path.size() / 3; ++i)
            before = (std::max)(before, -seg_dist(&best_path[i * 3], &best_path[i * 3 + 3], log.a, log.b));
        g_nav_extra.assign(1, log);
        float lo[3], hi[3];
        for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(log.a[k], log.b[k]) - 1.0f; hi[k] = (std::max)(log.a[k], log.b[k]) + 1.0f; }
        g_nav.invalidate_box(lo, hi);
        const size_t built0 = g_nav.stats().built;
        const double ms0 = g_nav.stats().ms_total;
        const auto re = settle(1, 20000);
        const size_t rebuilt = g_nav.stats().built - built0;
        float len = 0.0f;
        bool complete = false;
        g_nav.path(start, best_end, kGround, log_path, &len, &complete);
        float clear = 1e30f;
        for (size_t i = 0; i + 1 < log_path.size() / 3; ++i)
            clear = (std::min)(clear, seg_dist(&log_path[i * 3], &log_path[i * 3 + 3], log.a, log.b));
        std::snprintf(buf, sizeof buf, "a 10 m log (r 0.35) across it at (%.0f, %.0f): %zu tiles rebuilt in %.0f ms (%.0f ms a tile), "
                      "the path %s, %.1f m, its nearest pass %.2f m from the log's axis",
                      mx, mz, rebuilt, re.second, rebuilt ? (g_nav.stats().ms_total - ms0) / double(rebuilt) : 0.0,
                      complete ? "complete" : "NOT complete", len, clear);
        check(rebuilt > 0 && complete && clear >= log.r + 0.3f, buf);
    } else {
        check(false, "no path to lay a log across");
    }

    // G. A dig under the mesh: the tile sees the hole.
    std::fprintf(f, "\nG. a dig\n");
    if (!onmesh.empty()) {
        // An on-mesh point 25-60 m from the spawn, away from the log.
        float pt[3] = {onmesh[0][0], onmesh[0][1], onmesh[0][2]};
        for (const auto& o : onmesh) {
            const float dx = o[0] - g_spawn.x, dz = o[2] - g_spawn.z, d = std::sqrt(dx * dx + dz * dz);
            if (d > 25.0f && d < 60.0f && plan_dist(o.data(), log.a, log.b) > 12.0f) { pt[0] = o[0]; pt[1] = o[1]; pt[2] = o[2]; break; }
        }
        g_renderer.dig(pt[0], pt[1] - 1.0f, pt[2], 3.0f, -4.0f, 1);
        nav_invalidate_around(pt, 5.0f);
        const auto re = settle(1, 20000);
        const float ext[3] = {0.3f, 8.0f, 0.3f};
        float q[3];
        const bool still = g_nav.nearest(pt, ext, kAll, q) && std::fabs(q[0] - pt[0]) < 0.3f && std::fabs(q[2] - pt[2]) < 0.3f;
        std::snprintf(buf, sizeof buf, "a 3 m sphere dug 1 m under (%.1f, %.1f, %.1f): rebuilt in %.0f ms; the mesh there %s",
                      pt[0], pt[1], pt[2], re.second,
                      still ? (std::string("drops to ") + std::to_string(q[1] - pt[1]).substr(0, 5) + " m").c_str() : "is gone (unwalkable)");
        check(!still || q[1] < pt[1] - 2.0f, buf);
    }

    // H. WHAT THE PLAYER HAS BUILT (ADR-009 decision 8, phase 3).
    // A hut on open ground: the mesh must go ROUND its walls and IN at its
    // doorway. Before this a creature walked through a wall, because the
    // tile's obstacle list held trunks, rocks, stumps and logs and nothing
    // a player had made.
    //
    // The pieces are rasterised as HULL TRIANGLES, not stamped as
    // obstacles: a wall is not a cylinder, and a box stamped as a solid
    // prism fills the air under a roof. Rasterising also means NO
    // INFLATION, which is what makes the doorway passable at all -- the
    // obstacles above are widened by a whole 0.5 m cell because a thin
    // trunk can fall between two cell centres, and a 2 m doorway widened
    // half a metre either side and then eroded by the agent's own 0.5 m
    // has nothing left of it.
    std::fprintf(f, "\nH. a hut\n");
    {
        // Flattest open ground 12-30 m from the spawn that is on the mesh
        // and clear of the log and the dig.
        float site[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
        float flattest = 1e30f;
        for (const auto& o : onmesh) {
            const float dx = o[0] - g_spawn.x, dz = o[2] - g_spawn.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d < 12.0f || d > 30.0f) continue;
            if (plan_dist(o.data(), log.a, log.b) < 14.0f) continue;
            float lo = 1e30f, hi = -1e30f;
            for (int k = 0; k < 9; ++k) {
                const float ox = float(k % 3 - 1) * 3.0f, oz = float(k / 3 - 1) * 3.0f;
                const float y = wg.height(o[0] + ox, o[2] + oz);
                lo = (std::min)(lo, y);
                hi = (std::max)(hi, y);
            }
            if (hi - lo < flattest) { flattest = hi - lo; site[0] = o[0]; site[1] = o[1]; site[2] = o[2]; }
        }
        const float hy = wg.height(site[0], site[2]);
        const int t_floor = g_pieces.find("wood_floor_2x2");
        const int t_wall = g_pieces.find("wood_wall_2x2");
        const int t_roof = g_pieces.find("wood_roof_2x2");
        auto yaw_q = [](float deg, float q[4]) {
            const float r = deg * 3.14159265f / 180.0f;
            q[0] = 0.0f; q[1] = std::sin(r * 0.5f); q[2] = 0.0f; q[3] = std::cos(r * 0.5f);
        };
        if (t_floor < 0 || t_wall < 0 || t_roof < 0) {
            check(false, "the hut's piece types exist");
        } else {
            const float top = hy + 0.12f;
            // TWO COURSES OF WALL and the roof above them, which is the
            // hut someone can stand up in -- and which one course is NOT:
            // the lower-course variant is measured at the end of this
            // section, and its inside carries no mesh at all.
            std::vector<uint32_t> hut, course2;
            uint32_t door[2] = {0, 0};
            auto wall_ring = [&](float base, int course) {
                for (int side = 0; side < 4; ++side)
                    for (int half = 0; half < 2; ++half) {
                        const float al = half ? 1.0f : -1.0f;
                        float p[3], q[4];
                        if (side == 0) { p[0] = site[0] + al; p[2] = site[2] - 2.0f; yaw_q(0.0f, q); }
                        else if (side == 1) { p[0] = site[0] + al; p[2] = site[2] + 2.0f; yaw_q(0.0f, q); }
                        else if (side == 2) { p[0] = site[0] - 2.0f; p[2] = site[2] + al; yaw_q(90.0f, q); }
                        else { p[0] = site[0] + 2.0f; p[2] = site[2] + al; yaw_q(90.0f, q); }
                        p[1] = base;
                        const uint32_t id = g_structures.place(t_wall, p, q, 0.0);
                        // The north wall's left half is the DOORWAY, in
                        // both courses: held back so it can be taken away.
                        if (side == 0 && half == 0) door[course] = id;
                        else if (course) course2.push_back(id);
                        else hut.push_back(id);
                    }
            };
            float q0[4];
            yaw_q(0.0f, q0);
            for (int i = 0; i < 4; ++i) {
                const float px = site[0] + ((i & 1) ? 1.0f : -1.0f), pz = site[2] + ((i & 2) ? 1.0f : -1.0f);
                const float p[3] = {px, wg.height(px, pz), pz};
                hut.push_back(g_structures.place(t_floor, p, q0, 0.0));
            }
            wall_ring(top, 0);
            wall_ring(top + 2.0f, 1);
            for (int r = 0; r < 2; ++r) {
                float p[3], q[4];
                yaw_q(r ? 180.0f : 0.0f, q);
                p[0] = site[0];
                p[1] = top + 4.0f;
                p[2] = site[2] + (r ? 1.0f : -1.0f);
                course2.push_back(g_structures.place(t_roof, p, q, 0.0));
            }

            const float inside[3] = {site[0], hy + 0.3f, site[2]};
            const float outside[3] = {site[0], hy, site[2] - 7.0f};
            const float ext[3] = {0.45f, 2.0f, 0.45f};
            // On the mesh AT this point, not merely the nearest poly:
            // Detour returns the closest point of any poly overlapping the
            // search box, which for an enclosed room is one outside it.
            auto on_mesh_at = [&](const float p[3], float out[3]) {
                if (!g_nav.nearest(p, ext, kGround, out)) return false;
                return std::fabs(out[0] - p[0]) < 0.6f && std::fabs(out[2] - p[2]) < 0.6f;
            };

            // Walled up to start with, so "no way in" is measured first.
            const size_t built0 = g_nav.stats().built;
            build_world_changed();
            const auto re = settle(1, 20000);
            const size_t rebuilt = g_nav.stats().built - built0;
            {
                std::vector<float> pts;
                float len = 0.0f;
                bool complete = false;
                const bool reaches = g_nav.path(outside, inside, kGround, pts, &len, &complete) && complete;
                float q[3];
                const bool floor_on_mesh = on_mesh_at(inside, q);
                std::snprintf(buf, sizeof buf,
                              "sealed, 4 m across, two courses of wall and a roof, at (%.0f, %.0f): %zu "
                              "tiles rebuilt in %.0f ms; a path in from 7 m out is %s, and its floor is %s",
                              site[0], site[2], rebuilt, re.second,
                              reaches ? "COMPLETE" : "not complete",
                              floor_on_mesh ? "on the mesh (an island)" : "off the mesh");
                check(rebuilt > 0 && !reaches, buf);
            }

            // The doorway, both courses: a 2 m x 4 m opening.
            {
                const size_t b1 = g_nav.stats().built;
                for (int c = 0; c < 2; ++c)
                    if (door[c]) g_structures.remove(door[c]);
                build_world_changed();
                const auto re2 = settle(1, 20000);
                std::vector<float> dpts;
                float dlen = 0.0f;
                bool dcomplete = false;
                const bool ok = g_nav.path(outside, inside, kGround, dpts, &dlen, &dcomplete);
                const float straight = 7.0f;
                float q[3];
                const bool floor_on_mesh = on_mesh_at(inside, q);
                const float* endp = dpts.empty() ? outside : &dpts[dpts.size() - 3];
                const float miss = std::sqrt((endp[0] - inside[0]) * (endp[0] - inside[0]) +
                                             (endp[2] - inside[2]) * (endp[2] - inside[2]));
                std::snprintf(buf, sizeof buf,
                              "the doorway opened (%zu tiles, %.0f ms): the floor is %s and the path in is "
                              "%s, %.1f m against %.1f m straight, ending %.2f m from the middle",
                              g_nav.stats().built - b1, re2.second,
                              floor_on_mesh ? "on the mesh" : "OFF the mesh",
                              ok && dcomplete ? "complete" : "NOT complete", dlen, straight, miss);
                check(ok && dcomplete && floor_on_mesh && dlen > straight && miss < 0.6f, buf);

                // ... and it goes THROUGH the doorway and not through a
                // wall: no sampled point of it stands on the ring of walls
                // anywhere but the doorway's own half of the north side.
                int through_wall = 0;
                for (size_t i = 0; i + 5 < dpts.size(); i += 3) {
                    const float* a = &dpts[i];
                    const float* b = &dpts[i + 3];
                    for (int k = 0; k <= 40; ++k) {
                        const float u = float(k) / 40.0f;
                        const float px = a[0] + (b[0] - a[0]) * u, pz = a[2] + (b[2] - a[2]) * u;
                        const float ex = std::fabs(px - site[0]), ez = std::fabs(pz - site[2]);
                        const bool on_ring = (ex > 1.7f && ex < 2.3f && ez < 2.3f) ||
                                             (ez > 1.7f && ez < 2.3f && ex < 2.3f);
                        const bool in_door = pz < site[2] - 1.5f && px < site[0];
                        if (on_ring && !in_door) ++through_wall;
                    }
                }
                std::snprintf(buf, sizeof buf,
                              "and it crosses the ring of walls only at the doorway (%d sampled points of "
                              "it stand on a wall elsewhere)",
                              through_wall);
                check(through_wall == 0, buf);
            }

            // ONE COURSE AND A ROOF: the --build-test hut, and a hut a
            // creature cannot get into however wide its door. Reported,
            // not asserted -- it is a fact about Recast's quantisation
            // and the eaves, not about this wiring (docs/gaps.md).
            {
                const size_t b2 = g_nav.stats().built;
                for (uint32_t id : course2)
                    if (id) g_structures.remove(id);
                course2.clear();
                for (int r = 0; r < 2; ++r) {
                    float p[3], q[4];
                    yaw_q(r ? 180.0f : 0.0f, q);
                    p[0] = site[0];
                    p[1] = top + 2.0f;
                    p[2] = site[2] + (r ? 1.0f : -1.0f);
                    course2.push_back(g_structures.place(t_roof, p, q, 0.0));
                }
                build_world_changed();
                settle(1, 20000);
                std::vector<float> pts;
                float len = 0.0f;
                bool complete = false;
                const bool ok = g_nav.path(outside, inside, kGround, pts, &len, &complete);
                float q[3];
                std::fprintf(f, "      one course and the roof on top of it (the --build-test hut), "
                                "doorway still open, %zu tiles: the floor is %s and the path in is %s\n",
                             g_nav.stats().built - b2, on_mesh_at(inside, q) ? "on the mesh" : "OFF the mesh",
                             ok && complete ? "complete" : "NOT complete");
            }

            for (uint32_t id : course2)
                if (id) g_structures.remove(id);
            for (uint32_t id : hut)
                if (id) g_structures.remove(id);
            build_world_changed();
            settle(1, 20000);
        }
    }

    // I. The map: 256 m round the spawn at 0.5 m a pixel.
    {
        const int N = 512;
        const float m_px = 0.5f, x0 = g_spawn.x - 128.0f, z0 = g_spawn.z - 128.0f;
        std::vector<uint8_t> img(size_t(N) * N * 3);
        // Hillshade, sea blue.
        for (int py = 0; py < N; ++py)
            for (int px = 0; px < N; ++px) {
                const float x = x0 + (float(px) + 0.5f) * m_px, z = z0 + (float(py) + 0.5f) * m_px;
                const float h = wg.height(x, z);
                const float hx = wg.height(x + 1.0f, z) - h, hz = wg.height(x, z + 1.0f) - h;
                float l = 0.55f + 0.35f * (-hx * 0.7f - hz * 0.7f);
                l = l < 0.1f ? 0.1f : (l > 1.0f ? 1.0f : l);
                uint8_t* c = &img[(size_t(py) * N + px) * 3];
                if (h < sea) { c[0] = uint8_t(30 * l); c[1] = uint8_t(60 * l); c[2] = uint8_t(120 * l); }
                else { c[0] = c[1] = c[2] = uint8_t(120 * l); }
            }
        // The mesh's detail triangles, by area.
        const dtNavMesh* nm = g_nav.mesh();
        auto plot_tri = [&](const float* a, const float* b, const float* c, const uint8_t col[3]) {
            const float ax = (a[0] - x0) / m_px, az = (a[2] - z0) / m_px, bx = (b[0] - x0) / m_px, bz = (b[2] - z0) / m_px;
            const float cx = (c[0] - x0) / m_px, cz = (c[2] - z0) / m_px;
            const int minx = (std::max)(0, int(std::floor((std::min)({ax, bx, cx}))));
            const int maxx = (std::min)(N - 1, int(std::ceil((std::max)({ax, bx, cx}))));
            const int minz = (std::max)(0, int(std::floor((std::min)({az, bz, cz}))));
            const int maxz = (std::min)(N - 1, int(std::ceil((std::max)({az, bz, cz}))));
            const float den = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz);
            if (std::fabs(den) < 1e-9f) return;
            for (int py = minz; py <= maxz; ++py)
                for (int px = minx; px <= maxx; ++px) {
                    const float X = float(px) + 0.5f, Z = float(py) + 0.5f;
                    const float w0 = ((bz - cz) * (X - cx) + (cx - bx) * (Z - cz)) / den;
                    const float w1 = ((cz - az) * (X - cx) + (ax - cx) * (Z - cz)) / den;
                    if (w0 < 0.0f || w1 < 0.0f || w0 + w1 > 1.0f) continue;
                    uint8_t* d = &img[(size_t(py) * N + px) * 3];
                    for (int k = 0; k < 3; ++k) d[k] = uint8_t((int(d[k]) + 2 * int(col[k])) / 3);
                }
        };
        for (int i = 0; i < nm->getMaxTiles(); ++i) {
            const dtMeshTile* t = nm->getTile(i);
            if (!t || !t->header) continue;
            for (int ip = 0; ip < t->header->polyCount; ++ip) {
                const dtPoly* poly = &t->polys[ip];
                if (poly->getType() != DT_POLYTYPE_GROUND) continue;
                const dtPolyDetail* pd = &t->detailMeshes[ip];
                const unsigned char ar = poly->getArea();
                const uint8_t col[3] = {uint8_t(ar == engine::nav::kAreaSwim ? 60 : (ar == engine::nav::kAreaWade ? 60 : 90)),
                                        uint8_t(ar == engine::nav::kAreaSwim ? 140 : (ar == engine::nav::kAreaWade ? 220 : 210)),
                                        uint8_t(ar == engine::nav::kAreaSwim ? 255 : (ar == engine::nav::kAreaWade ? 220 : 80))};
                for (int j = 0; j < pd->triCount; ++j) {
                    const unsigned char* tr = &t->detailTris[(pd->triBase + unsigned(j)) * 4];
                    const float* v[3];
                    for (int k = 0; k < 3; ++k)
                        v[k] = tr[k] < poly->vertCount ? &t->verts[poly->verts[tr[k]] * 3]
                                                       : &t->detailVerts[(pd->vertBase + tr[k] - poly->vertCount) * 3];
                    plot_tri(v[0], v[1], v[2], col);
                }
            }
        }
        auto dot = [&](float x, float z, int r, uint8_t R, uint8_t G, uint8_t B) {
            const int cx = int((x - x0) / m_px), cz = int((z - z0) / m_px);
            for (int dz = -r; dz <= r; ++dz)
                for (int dx = -r; dx <= r; ++dx) {
                    const int px = cx + dx, py = cz + dz;
                    if (px < 0 || py < 0 || px >= N || py >= N || dx * dx + dz * dz > r * r) continue;
                    uint8_t* d = &img[(size_t(py) * N + px) * 3];
                    d[0] = R; d[1] = G; d[2] = B;
                }
        };
        auto line = [&](const std::vector<float>& pts, uint8_t R, uint8_t G, uint8_t B) {
            for (size_t i = 0; i + 1 < pts.size() / 3; ++i)
                for (int k = 0; k <= 200; ++k) {
                    const float u = float(k) / 200.0f;
                    dot(pts[i * 3] + (pts[i * 3 + 3] - pts[i * 3]) * u, pts[i * 3 + 2] + (pts[i * 3 + 5] - pts[i * 3 + 2]) * u, 1, R, G, B);
                }
        };
        for (const worldgen::TreeInstance& t : trees) dot(t.x, t.z, 1, 200, 40, 30);
        line(best_path, 255, 230, 40);
        line(swim_path, 255, 255, 255);
        line(log_path, 255, 140, 0);
        if (log.capsule) {
            std::vector<float> lg = {log.a[0], log.a[1], log.a[2], log.b[0], log.b[1], log.b[2]};
            line(lg, 230, 40, 230);
        }
        dot(g_spawn.x, g_spawn.z, 3, 255, 0, 0);
        write_bmp24("build/nav_report.bmp", N, N, img);
        std::fprintf(f, "\nbuild/nav_report.bmp: 256 m round the spawn (red), +x right, +z down, 0.5 m a pixel. Green walkable, "
                        "cyan wading, blue swimming, dark red trunks, yellow the first path, orange the same round the log "
                        "(magenta), white the swim.\n");
    }
    g_nav_extra.clear();
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

// --mimic-test (ADR-007, phase 5): the mimic's script against a player whose
// sound, visibility and light the test sets, at places along a line of clear
// sight from it: heard and turned to, unheard, seen and walked to, run at,
// stared at; out of the cone; lost, searched for, given up; by moonlight
// and by torchlight; a chase through a save. build/mimic_test.txt and the
// stare from behind the player, build/mimic_stare.bmp.
int run_mimic_test() {
    std::remove("build/mimic_test.txt");
    FILE* f = std::fopen("build/mimic_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[500];
    check(g_nav_ok && g_creatures_ok && g_minds_ok, "the navmesh, the creature table and the scripts");
    if (!g_nav_ok || !g_creatures_ok || !g_minds_ok) { std::fclose(f); return fails; }
    const int mimic = g_creature_table.find("mimic");
    const engine::WorldGpu& wg = g_renderer.world();
    using engine::mobs::Mob;
    static const char* kState[] = {"IDLE", "ALERT", "APPROACH", "CHASE", "STARE", "SEARCH", "LOOK",
                                   "RETURN", "ATTACK"};
    auto sname = [](int st) { return st >= 0 && st < 9 ? kState[st] : "?"; };
    enum { IDLE, ALERT, APPROACH, CHASE, STARE, SEARCH, LOOK, RETURN, ATTACK };
    // Reaching the player is STARE for a kind with no attack and ATTACK for
    // one with it (game/scripts/creatures/mimic.lua); the mimic has one.
    auto reached = [&](int st) { return st == STARE || st == ATTACK; };
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    float tsim = 0.0f;

    // Settle at the spawn.
    g_walk = true;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    for (int i = 0; i < 20000; ++i) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
        tsim += 1.0f / 60.0f;
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        g_renderer.render(v);
        g_nav.update(g_spawn.x, g_spawn.z, kNavRadius);
        if (i >= 90 && g_nav.settled()) break;
    }
    const unsigned short walk = engine::nav::kFlagWalk;
    auto on_mesh = [&](float x, float z, float out[3]) {
        const float p[3] = {x, wg.height(x, z), z}, ext[3] = {0.6f, 4.0f, 0.6f};
        return g_nav.nearest(p, ext, walk, out) && std::fabs(out[0] - x) < 0.6f && std::fabs(out[2] - z) < 0.6f;
    };
    // Trunk colliders round a point, then a clear ray from a mimic's eyes to
    // a player's chest.
    auto sight_clear = [&](const float m[3], const float p[3]) {
        const float eye[3] = {m[0], m[1] + 1.6f, m[2]}, chest[3] = {p[0], p[1] + 1.2f, p[2]};
        return minds_clear(eye, chest);
    };
    // ... AND THE SAME RAY WITH THE WORLD LOADED AS THE TEST WILL HAVE IT.
    // A ray is only as honest as the colliders it passes through, and
    // nothing in this engine is a collider until something is NEAR it:
    // trunks, stumps and resting logs are streamed within 40 m of one
    // point (TreeFelling::update) and terrain mesh shapes round the
    // PLAYER. The search below ran with the player still at the spawn and
    // the trunks loaded round the MIMIC, so the far half of every 48 m
    // sight line it checked ran through an empty world and came back
    // clear. It picked a site with a trunk two metres from the far end,
    // and section 3 was red for it from the day v18 moved the world --
    // the mimic was right not to see them, and the check was wrong to
    // promise it could. This stands the player where the test will stand
    // them, lets the world arrive, and asks again.
    int confirmed = 0;
    auto sight_confirm = [&](const float m[3], const float p[3]) {
        g_physics.place_character(p[0], p[1] + 0.05f, p[2]);
        for (int i = 0; i < 40; ++i) {
            MSG mm = {};
            while (PeekMessageA(&mm, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&mm); DispatchMessageA(&mm); }
            g_physics.place_character(p[0], p[1] + 0.05f, p[2]);
            step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += 1.0f / 60.0f;
            g_felling.update(g_feet[0], g_feet[2], 1.0f / 60.0f);
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants cv = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, cv);
            g_renderer.render(cv);
            g_nav.update(g_feet[0], g_feet[2], kNavRadius);
        }
        ++confirmed;
        return sight_clear(m, p);
    };
    // A mimic's place and a line both ways of clear sight over the mesh, out
    // to 48 m ahead and 16 m behind, with points 30 m out 15 and 30 degrees
    // off the line.
    float M[3] = {0, 0, 0}, dir[2] = {0, 1};
    bool found = false;
    for (int ring = 0; ring < 6 && !found; ++ring)
        for (int k = 0; k < 12 && !found; ++k) {
            const float ra = float(k) * 0.5235988f + float(ring) * 0.3f, rr = 20.0f + 15.0f * float(ring);
            float m0[3];
            if (!on_mesh(g_spawn.x + std::sin(ra) * rr, g_spawn.z + std::cos(ra) * rr, m0)) continue;
            g_felling.update(m0[0], m0[2]);
            for (int j = 0; j < 16 && !found; ++j) {
                const float a = float(j) * 0.3926991f, dx = std::sin(a), dz = std::cos(a);
                bool ok = true;
                const float dists[] = {-16.0f, -15.0f, -3.0f, -0.8f, 2.0f, 10.0f, 20.0f, 25.0f, 30.0f, 38.0f, 45.0f, 48.0f};
                for (float d : dists) {
                    float q[3];
                    if (!on_mesh(m0[0] + dx * d, m0[2] + dz * d, q) || !sight_clear(m0, q)) { ok = false; break; }
                }
                for (float off : {0.2617994f, 0.5235988f}) {
                    float q[3];
                    const float b = a + off;
                    if (ok && (!on_mesh(m0[0] + std::sin(b) * 30.0f, m0[2] + std::cos(b) * 30.0f, q) || !sight_clear(m0, q)))
                        ok = false;
                }
                // The two lines the test asserts are SEEN along, re-cast
                // with the player standing at the far end of each. The
                // cheap pass above stays as the pre-filter -- it is free
                // and it does reject the hopeless sites near the mimic.
                const float conf[2][2] = {{45.0f, 0.0f}, {30.0f, 0.2617994f}};
                for (int c = 0; c < 2 && ok; ++c) {
                    float q[3];
                    const float b = a + conf[c][1];
                    if (!on_mesh(m0[0] + std::sin(b) * conf[c][0], m0[2] + std::cos(b) * conf[c][0], q) ||
                        !sight_confirm(m0, q))
                        ok = false;
                }
                if (ok) { std::memcpy(M, m0, sizeof M); dir[0] = dx; dir[1] = dz; found = true; }
            }
        }
    std::snprintf(buf, sizeof buf, "a place for the mimic with clear sight 48 m ahead and 16 behind: "
                  "(%.1f, %.1f, %.1f) facing (%.2f, %.2f), %d line(s) confirmed with the player standing "
                  "at the far end", M[0], M[1], M[2], dir[0], dir[1], confirmed);
    check(found, buf);
    if (!found) { std::fclose(f); return fails; }
    const float face_yaw = std::atan2(dir[0], dir[1]);
    auto at = [&](float ahead, float off_deg, float out[3]) {
        const float b = face_yaw + off_deg * 0.017453293f;
        return on_mesh(M[0] + std::sin(b) * ahead, M[2] + std::cos(b) * ahead, out);
    };

    // The player: where, how loud and visible, in what light.
    struct Act { float speed = 0.0f; bool crouch = false; float lux = 50000.0f; };
    Act act;
    float player[3] = {0, 0, 0};
    auto put_player = [&](const float p[3]) {
        g_physics.place_character(p[0], p[1] + 0.05f, p[2]);
        g_physics.character_position(g_feet);
        std::memcpy(player, p, sizeof player);
    };
    struct Seen { std::vector<std::pair<float, int> > states; };
    uint32_t mid = 0;
    auto run = [&](float seconds, Seen* seen, const std::function<bool()>& until) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        for (; t < seconds; t += dt) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);   // standing where put
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += dt;
            g_felling.update(g_feet[0], g_feet[2], dt);
            engine::player::StealthInput si;
            si.body = true;
            si.grounded = true;
            si.speed = act.speed;
            si.crouching = act.crouch;
            si.lux = act.lux;
            g_stealth.update(dt, si);
            g_minds.update(dt, minds_player(), minds_clear);
            g_loco.update(dt, C.live(), g_feet);
            const Mob* w = C.find_live(mid);
            if (seen && w && (seen->states.empty() || seen->states.back().second != w->state))
                seen->states.push_back(std::make_pair(t, w->state));
            if (until && until()) break;
        }
        return t;
    };
    auto fresh = [&]() {
        // The last scenario's player out of the way and quiet before the new
        // mimic wakes, or it starts out alerted or chasing.
        float away[3] = {M[0] - dir[0] * 150.0f, 0.0f, M[2] - dir[1] * 150.0f};
        away[1] = wg.height(away[0], away[2]);
        put_player(away);
        act = Act();
        C.clear();
        run(0.2f, nullptr, nullptr);    // bodies and minds go
        mid = C.spawn_at(mimic, M, face_yaw, 10.0 * 3600.0);
        run(0.3f, nullptr, nullptr);    // it wakes
    };
    auto trace = [&](const Seen& s) {
        std::string t;
        for (const auto& e : s.states) {
            char b[48];
            std::snprintf(b, sizeof b, "%s%s at %.1f s", t.empty() ? "" : ", ", sname(e.second), e.first);
            t += b;
        }
        return t.empty() ? std::string("no change") : t;
    };
    auto state = [&]() { const Mob* w = C.find_live(mid); return w ? w->state : -1; };
    auto gait = [&]() { const Mob* w = C.find_live(mid); return w ? w->gait : -1; };
    auto has = [](const Seen& s, int st) {
        for (const auto& e : s.states) if (e.second == st) return true;
        return false;
    };
    auto first_t = [](const Seen& s, int st) {
        for (const auto& e : s.states) if (e.second == st) return e.first;
        return -1.0f;
    };

    // 1. Heard from behind: stops, turns, sees, runs.
    std::fprintf(f, "\n1. a jog 15 m behind it (60 dB: it hears to its 20 m)\n");
    {
        fresh();
        float p[3];
        at(-15.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 5.0f;
        Seen s;
        int gait_alert = -1;
        run(8.0f, &s, [&] {
            if (state() == ALERT && gait_alert < 0) gait_alert = gait();
            return state() == CHASE;
        });
        std::snprintf(buf, sizeof buf, "%s; standing when alerted: %s", trace(s).c_str(), gait_alert == 0 ? "yes" : "no");
        check(has(s, ALERT) && first_t(s, ALERT) < 1.5f && gait_alert == 0 && state() == CHASE && first_t(s, CHASE) < 6.0f, buf);
    }
    // 2. A walk 15 m behind (50 dB: heard to 6.3 m) and a crouch-walk 3 m
    // behind (35 dB: 1.1 m): nothing. A crouch-walk 0.8 m behind: heard.
    std::fprintf(f, "\n2. quieter\n");
    {
        fresh();
        float p[3];
        at(-15.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 1.4f;
        Seen s;
        run(3.0f, &s, nullptr);
        check(!has(s, ALERT) && !has(s, CHASE), "a walk 15 m behind: " + trace(s));
        fresh();
        at(-3.0f, 0.0f, p);
        put_player(p);
        act.speed = 1.4f;
        act.crouch = true;
        Seen s2;
        run(3.0f, &s2, nullptr);
        check(!has(s2, ALERT), "a crouch-walk 3 m behind: " + trace(s2));
        fresh();
        at(-0.8f, 0.0f, p);
        put_player(p);
        act.speed = 1.4f;
        act.crouch = true;
        Seen s3;
        run(2.0f, &s3, [&] { return state() == ALERT; });
        check(has(s3, ALERT), "a crouch-walk 0.8 m behind: " + trace(s3));
    }
    // 3. Seen ahead: not standing still at 45 m (0.7 x 50 = 35 m), but
    // sprinting (50 m); walks, runs inside 40 m, and closes to just inside
    // its own reach, where it attacks (--combat-test has the blows).
    std::fprintf(f, "\n3. ahead, 45 m\n");
    float stare_yaw_err = 99.0f;
    {
        fresh();
        float p[3];
        at(45.0f, 0.0f, p);
        put_player(p);
        act = Act();
        Seen s0;
        run(3.0f, &s0, nullptr);
        check(!has(s0, APPROACH) && !has(s0, CHASE), "standing still at 45 m by day: " + trace(s0));
        act.speed = 8.0f;
        // WHY IT DOES OR DOES NOT SEE, at the moment the sprint starts:
        // range, the angle off its facing, both rays, and the two terms
        // the range is multiplied by. Section 4 has printed this for its
        // own case since it was written; section 3 went red and had
        // nothing to read.
        {
            const Mob* w = C.find_live(mid);
            const float eye[3] = {w->pos[0], w->pos[1] + 1.6f, w->pos[2]};
            const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
            const float head2[3] = {g_feet[0], g_feet[1] + 1.7f, g_feet[2]};
            float ang = std::atan2(chest[0] - eye[0], chest[2] - eye[2]) - w->yaw;
            ang -= 6.2831853f * std::floor((ang + 3.14159265f) / 6.2831853f);
            const float dx2 = chest[0] - eye[0], dz2 = chest[2] - eye[2], dy2 = chest[1] - eye[1];
            const float flat = std::sqrt(dx2 * dx2 + dz2 * dz2);
            g_stealth.update(1.0f / 60.0f, [&] {
                engine::player::StealthInput si;
                si.body = true; si.grounded = true; si.speed = 8.0f;
                si.crouching = false; si.lux = act.lux;
                return si;
            }());
            std::fprintf(f, "      %.1f m flat (%.1f m rise), %.1f deg off its facing, ray to chest %d "
                            "to head %d, visibility %.2f, lux %.0f, range %.0f m\n",
                         flat, dy2, ang * 57.29578f, int(minds_clear(eye, chest)),
                         int(minds_clear(eye, head2)), g_stealth.visibility(), g_stealth.lux(),
                         g_creature_table.kinds[size_t(mimic)].view_range_m * g_stealth.visibility());
            // WHAT blocks it: the GENERATED ground along the line, against
            // the ray's own height, so a rise is told from a trunk, a rock
            // or a chunk with no collider.
            {
                float worst = -1e9f, at_m = 0.0f;
                for (float t2 = 1.0f; t2 < flat; t2 += 1.0f) {
                    const float u = t2 / flat;
                    const float gx = eye[0] + (chest[0] - eye[0]) * u;
                    const float gz = eye[2] + (chest[2] - eye[2]) * u;
                    const float ry = eye[1] + (chest[1] - eye[1]) * u;
                    const float gh = wg.height(gx, gz);
                    if (gh - ry > worst) { worst = gh - ry; at_m = t2; }
                }
                float hit_t = -1.0f;
                {
                    const float dd[3] = {chest[0] - eye[0], chest[1] - eye[1], chest[2] - eye[2]};
                    const float l2 = std::sqrt(dd[0] * dd[0] + dd[1] * dd[1] + dd[2] * dd[2]);
                    const float u2[3] = {dd[0] / l2, dd[1] / l2, dd[2] / l2};
                    int prop = 0;
                    hit_t = g_physics.probe_ray(eye, u2, l2 - 0.3f, prop);
                    if (hit_t < 0.0f)
                        std::fprintf(f, "      the ray is clear; the GENERATED ground comes within "
                                        "%.2f m of the line at %.0f m along\n", -worst, at_m);
                    else
                        std::fprintf(f, "      the ray is STOPPED at %.1f m by a %s; the GENERATED "
                                        "ground rises to %+.2f m above the line at %.0f m along, so "
                                        "a %s is what blocks it\n",
                                     hit_t, prop ? "prop" : "terrain mesh", worst, at_m,
                                     worst > 0.0f ? "rise" : "trunk, rock or log");
                }
            }
        }
        Seen s;
        int gait_approach = -1, gait_chase = -1;
        float chase_dist = -1.0f;
        run(40.0f, &s, [&] {
            const Mob* w = C.find_live(mid);
            if (state() == APPROACH && gait_approach < 0) gait_approach = gait();
            if (state() == CHASE && gait_chase < 0) {
                gait_chase = gait();
                chase_dist = std::sqrt((w->pos[0] - player[0]) * (w->pos[0] - player[0]) + (w->pos[2] - player[2]) * (w->pos[2] - player[2]));
            }
            return reached(state());
        });
        run(1.0f, nullptr, nullptr);   // it turns to face
        const Mob* w = C.find_live(mid);
        const float want = std::atan2(player[0] - w->pos[0], player[2] - w->pos[2]);
        float e = want - w->yaw;
        e -= 6.2831853f * std::floor((e + 3.14159265f) / 6.2831853f);
        stare_yaw_err = std::fabs(e) * 57.29578f;
        const float d = std::sqrt((w->pos[0] - player[0]) * (w->pos[0] - player[0]) + (w->pos[2] - player[2]) * (w->pos[2] - player[2]));
        std::snprintf(buf, sizeof buf, "sprinting: %s; walking when approaching %s, running from %.1f m %s; reaches them "
                      "%.1f m off, %.0f degrees off facing the player",
                      trace(s).c_str(), gait_approach == 1 ? "yes" : "NO", chase_dist, gait_chase == 2 ? "yes" : "NO", d,
                      stare_yaw_err);
        check(has(s, APPROACH) && gait_approach == 1 && gait_chase == 2 && chase_dist <= 40.5f && reached(state()) &&
                  gait() == 0 && d < 3.0f && stare_yaw_err < 25.0f, buf);
        // The still: from the side of the pair, wherever a camera sees both
        // (a trunk stood behind the player's shoulder).
        const float bx = player[0] - w->pos[0], bz = player[2] - w->pos[2], bl = std::sqrt(bx * bx + bz * bz);
        const float mx = 0.5f * (player[0] + w->pos[0]), mz = 0.5f * (player[2] + w->pos[2]);
        for (int k = 0; k < 12; ++k) {
            const float a = std::atan2(bz, -bx) + float(k) * 0.5235988f;   // round the pair from its side
            const float cx = mx + std::cos(a) * 5.0f, cz = mz + std::sin(a) * 5.0f;
            const float cam[3] = {cx, (std::max)(wg.height(cx, cz), player[1]) + 1.6f, cz};
            const float head_m[3] = {w->pos[0], w->pos[1] + 1.5f, w->pos[2]}, head_p[3] = {player[0], player[1] + 1.5f, player[2]};
            g_camera.x = cam[0]; g_camera.y = cam[1]; g_camera.z = cam[2];
            if (minds_clear(cam, head_m) && minds_clear(cam, head_p)) break;
        }
        g_camera.yaw = std::atan2(mx - g_camera.x, mz - g_camera.z);
        g_camera.pitch = -0.1f;
        const bool walk_was = g_walk;
        g_walk = true;     // the player's body drawn beside it
        g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
        g_char_yaw = std::atan2(-bx, -bz);
        g_cam_dist = 4.5f;
        g_have_prev_feet = false;
        for (int i = 0; i < 20; ++i) update_character(1.0f / 60.0f, tsim, 0.0f, 0.0f);
        publish_character();
        for (int i = 0; i < 20; ++i) publish_creatures(1.0f / 60.0f, player);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        std::string err;
        g_renderer.capture(v, "build/mimic_stare.bmp", err);
        g_walk = walk_was;
        std::fprintf(f, "      build/mimic_stare.bmp: the stare, from behind the player\n");
    }
    // 4. The cone: 30 m out, 30 degrees off (outside its 22.5) and 15 off.
    std::fprintf(f, "\n4. the cone (45 degrees wide)\n");
    {
        fresh();
        float p[3];
        at(30.0f, 30.0f, p);
        put_player(p);
        act = Act();
        act.speed = 8.0f;
        Seen s;
        run(3.0f, &s, nullptr);
        check(!has(s, APPROACH) && !has(s, CHASE), "sprinting 30 m out, 30 degrees off its facing: " + trace(s));
        fresh();
        at(30.0f, 15.0f, p);
        put_player(p);
        act.speed = 8.0f;
        Seen s2;
        run(3.0f, &s2, [&] { return state() == CHASE; });
        {
            const Mob* w = C.find_live(mid);
            const float eye[3] = {w->pos[0], w->pos[1] + 1.6f, w->pos[2]};
            const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
            const float ang = std::atan2(chest[0] - eye[0], chest[2] - eye[2]) - w->yaw;
            std::fprintf(f, "      mimic at (%.1f, %.1f, %.1f) yaw %.3f (set %.3f); player feet (%.1f, %.1f, %.1f) put at (%.1f, %.1f, %.1f); "
                         "%.1f m, %.1f deg off, ray clear %d, visibility %.2f lux %.0f\n",
                         w->pos[0], w->pos[1], w->pos[2], w->yaw, face_yaw, g_feet[0], g_feet[1], g_feet[2], p[0], p[1], p[2],
                         std::sqrt((chest[0] - eye[0]) * (chest[0] - eye[0]) + (chest[2] - eye[2]) * (chest[2] - eye[2])),
                         ang * 57.29578f, int(minds_clear(eye, chest)), g_stealth.visibility(), g_stealth.lux());
        }
        check(has(s2, CHASE), "15 degrees off: " + trace(s2));
    }
    // 5. Lost mid-chase: searches where it last saw them, looks about, goes home.
    std::fprintf(f, "\n5. lost\n");
    {
        fresh();
        float p[3];
        at(30.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 8.0f;
        Seen s;
        run(3.0f, &s, [&] { return state() == CHASE; });
        run(1.5f, &s, nullptr);
        float mark[3];
        std::memcpy(mark, player, sizeof mark);
        // Gone: 150 m behind it, silent.
        float far_p[3] = {M[0] - dir[0] * 150.0f, 0.0f, M[2] - dir[1] * 150.0f};
        far_p[1] = wg.height(far_p[0], far_p[2]);
        put_player(far_p);
        act.speed = 0.0f;
        float look_dist = -1.0f;
        run(90.0f, &s, [&] {
            const Mob* w = C.find_live(mid);
            if (state() == LOOK && look_dist < 0.0f)
                look_dist = std::sqrt((w->pos[0] - mark[0]) * (w->pos[0] - mark[0]) + (w->pos[2] - mark[2]) * (w->pos[2] - mark[2]));
            return state() == IDLE && first_t(s, RETURN) >= 0.0f;
        });
        const Mob* w = C.find_live(mid);
        const float home = std::sqrt((w->pos[0] - M[0]) * (w->pos[0] - M[0]) + (w->pos[2] - M[2]) * (w->pos[2] - M[2]));
        std::snprintf(buf, sizeof buf, "%s; looked about %.1f m from where it lost them; home again %.1f m off", trace(s).c_str(),
                      look_dist, home);
        check(has(s, SEARCH) && has(s, LOOK) && has(s, RETURN) && state() == IDLE && look_dist >= 0.0f && look_dist < 1.5f &&
                  home < 1.5f, buf);
    }
    // 7. Open slopes: the mimic facing up or down a slope, a player walking
    // (0.85 visibility) by day 8, 20 and 35 m along it, in its cone. Each is
    // seen unless something real hides them; what hid the rest is counted.
    std::fprintf(f, "\n7. open slopes\n");
    {
        struct Site { float p[3]; float up[2]; float grade; };
        std::vector<Site> sites;
        for (int k = 0; k < 400 && sites.size() < 12; ++k) {
            const float a = float(k) * 2.39996f, r = 15.0f + 140.0f * float(k % 37) / 37.0f;
            const float x = g_spawn.x + std::sin(a) * r, z = g_spawn.z + std::cos(a) * r;
            const float gx = (wg.height(x + 2.0f, z) - wg.height(x - 2.0f, z)) / 4.0f;
            const float gz = (wg.height(x, z + 2.0f) - wg.height(x, z - 2.0f)) / 4.0f;
            const float g = std::sqrt(gx * gx + gz * gz);
            if (g < 0.25f || g > 0.75f) continue;
            Site st;
            if (!on_mesh(x, z, st.p)) continue;
            st.up[0] = gx / g; st.up[1] = gz / g; st.grade = g;
            bool near_other = false;
            for (const Site& o : sites)
                if ((o.p[0] - x) * (o.p[0] - x) + (o.p[2] - z) * (o.p[2] - z) < 900.0f) near_other = true;
            if (!near_other) sites.push_back(st);
        }
        int tried = 0, seen_n = 0, hid_vertical = 0, hid_chest_ray = 0, hid_both_rays = 0, hid_range = 0, unplaced = 0;
        float worst_v = 0.0f;
        for (const Site& st : sites)
            for (int updown = 0; updown < 2; ++updown)
                for (float d : {8.0f, 20.0f, 35.0f}) {
                    const float sgn = updown == 0 ? 1.0f : -1.0f;
                    float q[3];
                    if (!on_mesh(st.p[0] + st.up[0] * d * sgn, st.p[2] + st.up[1] * d * sgn, q)) { ++unplaced; continue; }
                    ++tried;
                    // The checks as Minds makes them, to say which hides.
                    const float eye[3] = {st.p[0], st.p[1] + 1.6f, st.p[2]};
                    const float chest[3] = {q[0], q[1] + 1.2f, q[2]}, head[3] = {q[0], q[1] + 1.7f, q[2]};
                    const float h = std::sqrt((chest[0] - eye[0]) * (chest[0] - eye[0]) + (chest[2] - eye[2]) * (chest[2] - eye[2]));
                    const float v = std::atan2(std::fabs(chest[1] - eye[1]), h) * 57.29578f;
                    worst_v = (std::max)(worst_v, v);
                    g_felling.update(q[0], q[2]);
                    const bool rc = minds_clear(eye, chest), rh = minds_clear(eye, head);
                    const float dist = std::sqrt(h * h + (chest[1] - eye[1]) * (chest[1] - eye[1]));
                    // And the creature itself.
                    fresh();
                    {
                        Mob* w = C.find_live(mid);
                        // Re-seat this mimic at the site, facing along the slope.
                        w->pos[0] = st.p[0]; w->pos[1] = st.p[1]; w->pos[2] = st.p[2];
                        std::memcpy(w->home, st.p, sizeof w->home);
                        w->yaw = std::atan2(st.up[0] * sgn, st.up[1] * sgn);
                        C.clear();
                        run(0.1f, nullptr, nullptr);
                        mid = C.spawn_at(mimic, st.p, std::atan2(st.up[0] * sgn, st.up[1] * sgn), 10.0 * 3600.0);
                    }
                    put_player(q);
                    act = Act();
                    act.speed = 1.4f;
                    Seen sv;
                    run(1.5f, &sv, [&] { return state() == APPROACH || state() == CHASE || reached(state()); });
                    const bool seen = has(sv, APPROACH) || has(sv, CHASE) || has(sv, STARE) || has(sv, ATTACK);
                    if (seen) { ++seen_n; continue; }
                    if (dist > 50.0f * 0.85f) ++hid_range;
                    else if (v > 60.0f) ++hid_vertical;
                    else if (!rc && !rh) ++hid_both_rays;
                    else if (!rc) ++hid_chest_ray;
                    int prop = 0;
                    const float dl = std::sqrt((head[0] - eye[0]) * (head[0] - eye[0]) + (head[1] - eye[1]) * (head[1] - eye[1]) +
                                               (head[2] - eye[2]) * (head[2] - eye[2]));
                    const float hd3[3] = {(head[0] - eye[0]) / dl, (head[1] - eye[1]) / dl, (head[2] - eye[2]) / dl};
                    const float hit = g_physics.probe_ray(eye, hd3, dl, prop);
                    const float hp[3] = {eye[0] + hd3[0] * hit, eye[1] + hd3[1] * hit, eye[2] + hd3[2] * hit};
                    const float gh = wg.height(hp[0], hp[2]);
                    std::fprintf(f, "      hidden: grade %.2f, %s %.0f m, %.1f m off, %.0f deg, rays %s/%s; the head ray hits %s "
                                 "%.1f m out, %.2f m %s the generated ground; eye %.2f m over it\n",
                                 st.grade, updown == 0 ? "up" : "down", d, dist, v, rc ? "clear" : "blocked",
                                 rh ? "clear" : "blocked", prop ? "a PROP" : "terrain", hit, std::fabs(hp[1] - gh),
                                 hp[1] > gh ? "over" : "under", eye[1] - wg.height(eye[0], eye[2]));
                }
        std::snprintf(buf, sizeof buf, "%zu slope sites (grade 0.25-0.75), %d placements (%d off the mesh): %d seen; hidden by "
                      "range %d, the vertical limit %d, the chest ray alone %d, both rays %d; steepest look %.0f degrees",
                      sites.size(), tried, unplaced, seen_n, hid_range, hid_vertical, hid_chest_ray, hid_both_rays, worst_v);
        std::fprintf(f, "      %s\n", buf);
        // Every one not seen is hidden by something real: rock or a trunk
        // across every line of sight. Not the vertical limit, not range.
        const int unexplained = tried - seen_n - hid_both_rays - hid_chest_ray - hid_range - hid_vertical;
        check(tried > 0 && hid_vertical == 0 && hid_range == 0 && unexplained == 0, buf);
    }

    // 6. By moonlight (0.19 lx: 15% of its sight) a sprinter 25 m off is not
    // seen; by torchlight (60 lx on them: 79%) they are. A save keeps the chase.
    std::fprintf(f, "\n6. night\n");
    {
        fresh();
        float p[3];
        at(25.0f, 0.0f, p);
        put_player(p);
        act = Act();
        act.speed = 8.0f;
        act.lux = 0.19f;
        Seen s;
        run(3.0f, &s, nullptr);
        check(!has(s, APPROACH) && !has(s, CHASE), "a sprinter 25 m off by moonlight: " + trace(s));
        act.lux = 60.0f;
        Seen s2;
        run(3.0f, &s2, [&] { return state() == CHASE; });
        check(has(s2, CHASE), "the same with a torch: " + trace(s2));
        // Through a save.
        std::string err;
        C.save("build/mimic_test.bin", err);
        engine::mobs::Creatures D;
        D.set_table(&g_creature_table);
        D.set_world(wg.field_id());
        const bool loaded = D.load("build/mimic_test.bin", err);
        D.update(10.0 * 3600.0, player, engine::mobs::SpawnEnv());
        const Mob* a = C.find_live(mid);
        const Mob* b = D.find_live(mid);
        check(loaded && a && b && b->state == CHASE && b->gait == a->gait && b->mark[0] == a->mark[0] && b->mark[2] == a->mark[2],
              "a chase saved and read back: state, gait and the place it saw them");
    }
    C.clear();
    run(0.05f, nullptr, nullptr);
    std::snprintf(buf, sizeof buf, "no script errors (%zu; build/creature_log.txt)", g_minds.errors());
    check(g_minds.errors() == 0, buf);
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

// --combat-test (ADR-007's "Later": combat): blows both ways. Section A is
// the arithmetic on a table of its own, so retuning creatures.json moves
// nothing here: the windup, a step out of reach, a step round behind, the
// recovery, and the player's ray against a body. Section B is the shipping
// world at the spawn: a mimic that sees the player walks up, swings, and
// takes health off them; the player swings back until it dies; and a mimic
// left half dead is still half dead after a freeze and a thaw.
// build/combat_test.txt, still build/combat_hit.bmp. Exit code = failures.
int run_combat_test() {
    std::remove("build/combat_test.txt");
    FILE* f = std::fopen("build/combat_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[500];
    using engine::mobs::Combat;
    using engine::mobs::Mob;

    // ---- A. the arithmetic, on a table of its own -------------------------
    std::fprintf(f, "A. blows, on a test table (damage 10, reach 2.0 m, windup 0.5 s, recover 1.5 s, arc 90)\n");
    {
        engine::mobs::CreatureTable T;
        engine::mobs::CreatureKind k;
        k.id = k.name = "dummy";
        k.health = 30.0f;
        k.attack.damage = 10.0f;
        k.attack.reach_m = 2.0f;
        k.attack.windup_s = 0.5f;
        k.attack.recover_s = 1.5f;
        k.attack.arc_deg = 90.0f;
        k.attack.stamina = 5.0f;
        T.kinds.push_back(k);
        engine::mobs::CreatureKind quiet;     // no attack at all
        quiet.id = quiet.name = "quiet";
        T.kinds.push_back(quiet);

        Combat cb;
        cb.set_table(&T);
        std::vector<Mob> live;
        Mob m;
        m.id = 1;
        m.kind = 0;
        m.health = k.health;
        m.yaw = 0.0f;                          // facing +z
        live.push_back(m);
        Mob q;
        q.id = 2;
        q.kind = 1;
        q.health = 30.0f;
        live.push_back(q);

        Combat::Target p;
        p.present = true;
        float hits = 0.0f, taken = 0.0f;
        auto hit = [&](const Combat::Blow& b) { ++hits; taken += b.damage; };
        auto place = [&](float x, float z) { p.feet[0] = x; p.feet[1] = 0.0f; p.feet[2] = z; };
        auto step = [&](float seconds) {
            for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) cb.update(1.0f / 60.0f, live, p, hit);
        };

        check(!cb.begin(live[1]), "a kind with no attack cannot swing");
        place(0.0f, 1.5f);                      // in front, in reach
        check(cb.begin(live[0]), "it swings");
        check(!cb.begin(live[0]), "... and not again while that one is in flight");
        check(cb.winding_up(1), "the windup is running");
        step(0.3f);
        std::snprintf(buf, sizeof buf, "nothing has landed 0.3 s in (hits %.0f)", hits);
        check(hits == 0.0f, buf);
        step(0.3f);
        std::snprintf(buf, sizeof buf, "the blow lands at 0.5 s: %.0f hit, %.0f damage", hits, taken);
        check(hits == 1.0f && taken == 10.0f, buf);
        check(cb.busy(1) && !cb.winding_up(1), "it is recovering, not winding up");
        check(!cb.begin(live[0]), "... and cannot swing again yet");
        step(1.6f);
        check(!cb.busy(1), "after recover_s it can swing again");

        // A step back during the windup is a miss.
        place(0.0f, 1.5f);
        check(cb.begin(live[0]), "it swings again");
        step(0.3f);
        place(0.0f, 3.0f);                      // out of reach before it lands
        step(0.3f);
        std::snprintf(buf, sizeof buf, "a step out of reach during the windup misses (hits %.0f, missed %llu)",
                      hits, (unsigned long long)cb.blows_missed());
        check(hits == 1.0f && cb.blows_missed() == 1, buf);

        // A step round behind it is a miss too: the arc is its facing.
        step(1.6f);
        place(0.0f, 1.5f);
        check(cb.begin(live[0]), "it swings a third time");
        step(0.3f);
        place(0.0f, -1.5f);                     // behind it, still within reach
        step(0.3f);
        std::snprintf(buf, sizeof buf, "a step round behind it misses (hits %.0f, missed %llu)",
                      hits, (unsigned long long)cb.blows_missed());
        check(hits == 1.0f && cb.blows_missed() == 2, buf);

        // The player's ray: the nearest body it enters, and death at zero.
        const float eye[3] = {0.0f, 1.6f, -2.0f}, fwd[3] = {0.0f, 0.0f, 1.0f};
        live[0].pos[0] = 0.0f; live[0].pos[1] = 0.0f; live[0].pos[2] = 0.0f;
        live[1].pos[0] = 0.0f; live[1].pos[1] = 0.0f; live[1].pos[2] = 6.0f;   // behind it
        bool died = false;
        float where[3] = {0, 0, 0};
        uint32_t id = cb.strike(live, eye, fwd, 2.6f, 12.0f, died, where);
        std::snprintf(buf, sizeof buf, "a swing reaches the near body (#%u), not the one behind it, for 12: health %.0f",
                      id, live[0].health);
        check(id == 1 && !died && live[0].health == 18.0f, buf);
        const float away[3] = {1.0f, 0.0f, 0.0f};
        check(cb.strike(live, eye, away, 2.6f, 12.0f, died, where) == 0, "a swing past it hits nothing");
        const float back[3] = {0.0f, 1.6f, -4.0f};
        check(cb.strike(live, back, fwd, 2.6f, 12.0f, died, where) == 0,
              "... and so does one swung from out of reach");
        cb.strike(live, eye, fwd, 2.6f, 12.0f, died, where);
        std::snprintf(buf, sizeof buf, "a second takes it to %.0f, still alive", live[0].health);
        check(!died && live[0].health == 6.0f, buf);
        cb.strike(live, eye, fwd, 2.6f, 12.0f, died, where);
        std::snprintf(buf, sizeof buf, "a third kills it (health %.0f)", live[0].health);
        check(died && live[0].health == 0.0f, buf);

        // The player's swing is in two parts too (engine/player/swing.h):
        // the press starts the animation, the blow lands at its impact.
        engine::player::ToolStats pt;       // the test's own tool, not items.json
        pt.damage = 12.0f;
        pt.impact_s = 0.4f;
        pt.recover_s = 0.2f;
        engine::player::Swing sw;
        check(sw.begin(pt), "the player swings");
        check(!sw.begin(pt), "... and not again while that one is in flight");
        float waited = 0.0f;
        int impacts = 0;
        for (int i = 0; i < 23; ++i) {     // just short of 0.4 s at 1/60
            if (sw.update(1.0f / 60.0f)) ++impacts;
            waited += 1.0f / 60.0f;
        }
        std::snprintf(buf, sizeof buf, "nothing has landed %.2f s in (impacts %d)", waited, impacts);
        check(impacts == 0 && sw.before_impact(), buf);
        for (int i = 0; i < 3; ++i) {
            if (sw.update(1.0f / 60.0f)) ++impacts;
            waited += 1.0f / 60.0f;
        }
        std::snprintf(buf, sizeof buf, "the blow lands at impact_s (%.2f s in, impacts %d)", waited, impacts);
        check(impacts == 1 && !sw.before_impact(), buf);
        check(!sw.begin(pt), "it is recovering, and cannot swing again yet");
        for (int i = 0; i < 11; ++i)
            if (sw.update(1.0f / 60.0f)) ++impacts;
        std::snprintf(buf, sizeof buf, "one impact a swing, no more (impacts %d)", impacts);
        check(impacts == 1 && !sw.busy(), buf);
        check(sw.begin(pt), "after recover_s it can swing again");
        engine::player::ToolStats inst = pt;    // a tool that lands at once
        inst.impact_s = 0.0f;
        inst.recover_s = 0.0f;
        engine::player::Swing fast;
        check(fast.begin(inst), "a tool with no windup swings");
        check(fast.update(1.0f / 60.0f) && !fast.busy(),
              "... and lands on its first frame, free to swing again");

        // A click inside a swing: kept only near its end, and swung the
        // moment it frees up. The window loop's own rule.
        engine::player::Swing bf;       // pt is 0.4 + 0.2 = 0.6 s of swing
        bf.begin(pt);
        bf.update(1.0f / 60.0f);
        check(!bf.buffer(0.3f), "a click early in a swing is thrown away");
        for (int i = 0; i < 24; ++i) bf.update(1.0f / 60.0f);    // ~0.18 s left
        check(bf.buffer(0.3f), "one within swing_buffer_s of its end is kept");
        check(bf.buffer(0.3f) && !bf.take_buffered(),
              "a second replaces it, and nothing comes back while the swing runs");
        bool came = false;
        int steps = 0;
        for (; steps < 30 && !came; ++steps) {
            bf.update(1.0f / 60.0f);
            came = bf.take_buffered();
        }
        std::snprintf(buf, sizeof buf, "the kept click comes back when the swing ends (%.2f s later)",
                      float(steps) / 60.0f);
        check(came && !bf.busy(), buf);
        check(!bf.take_buffered(), "... once only, never a queue");
        check(bf.begin(pt), "and it swings");
        for (int i = 0; i < 25; ++i) bf.update(1.0f / 60.0f);
        check(bf.buffer(0.3f), "another click is kept");
        bf.clear();
        check(!bf.buffered() && !bf.busy(), "... and dies with the swing, as a death clears both");
    }

    // ---- B. the shipping world, at the spawn ------------------------------
    std::fprintf(f, "\nB. a mimic at the spawn (game/data/creatures.json, game/data/items.json)\n");
    check(g_nav_ok && g_creatures_ok && g_minds_ok && g_surv_ok,
          "the navmesh, the creature table, the scripts and the item table");
    if (!g_nav_ok || !g_creatures_ok || !g_minds_ok || !g_surv_ok) {
        std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
        std::fclose(f);
        return fails;
    }
    const int mimic = g_creature_table.find("mimic");
    const engine::mobs::CreatureKind& MK = g_creature_table.kinds[size_t(mimic)];
    const engine::WorldGpu& wg = g_renderer.world();
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    g_combat.clear();
    float tsim = 0.0f;
    g_walk = true;
    g_surv_run = true;
    g_surv.new_game(12.0f);
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    for (int i = 0; i < 20000; ++i) {
        MSG msg = {};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
        tsim += 1.0f / 60.0f;
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        g_renderer.render(v);
        g_nav.update(g_spawn.x, g_spawn.z, kNavRadius);
        if (i >= 90 && g_nav.settled()) break;
    }
    float player[3] = {g_feet[0], g_feet[1], g_feet[2]};
    // A mimic 10 m away on the mesh, facing the player, in broad daylight.
    const unsigned short walkflag = engine::nav::kFlagWalk;
    float M[3] = {0, 0, 0};
    bool placed = false;
    for (int k = 0; k < 16 && !placed; ++k) {
        const float a = float(k) * 0.3926991f;
        const float x = player[0] + std::sin(a) * 10.0f, z = player[2] + std::cos(a) * 10.0f;
        const float q[3] = {x, wg.height(x, z), z}, ext[3] = {1.0f, 4.0f, 1.0f};
        float out[3];
        if (!g_nav.nearest(q, ext, walkflag, out)) continue;
        const float eye[3] = {out[0], out[1] + 1.6f, out[2]}, chest[3] = {player[0], player[1] + 1.2f, player[2]};
        if (!minds_clear(eye, chest)) continue;
        std::memcpy(M, out, sizeof M);
        placed = true;
    }
    std::snprintf(buf, sizeof buf, "a mimic 10 m from the spawn with clear sight: (%.1f, %.1f, %.1f)", M[0], M[1], M[2]);
    check(placed, buf);
    if (!placed) {
        std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
        std::fclose(f);
        return fails;
    }
    const float face = std::atan2(player[0] - M[0], player[2] - M[2]);
    const uint32_t mid = C.spawn_at(mimic, M, face, 12.0 * 3600.0);

    // The window's own creature loop, with the player standing where they
    // were put, loud and lit so it sees them at once.
    auto run = [&](float seconds, const std::function<bool()>& until) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        for (; t < seconds; t += dt) {
            MSG msg = {};
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
            g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            tsim += dt;
            g_felling.update(g_feet[0], g_feet[2], dt);
            engine::player::StealthInput si;
            si.body = true;
            si.grounded = true;
            si.speed = 5.0f;         // a jog: heard and seen
            si.lux = 50000.0f;
            g_stealth.update(dt, si);
            engine::player::Motion mo;
            mo.body = true;
            mo.grounded = true;
            mo.feet_y = g_feet[1];
            g_surv.update(dt, mo);
            g_minds.update(dt, minds_player(), minds_clear);
            combat_frame(dt);
            g_loco.update(dt, C.live(), g_feet);
            if (until && until()) break;
        }
        return t;
    };
    auto mob = [&]() { return C.find_live(mid); };
    auto aim = [&](const Mob& w, float eye[3], float dir[3]) {
        eye[0] = player[0];
        eye[1] = player[1] + 1.6f;
        eye[2] = player[2];
        const float to[3] = {w.pos[0] - eye[0], (w.pos[1] + 0.9f) - eye[1], w.pos[2] - eye[2]};
        const float len = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
        for (int c = 0; c < 3; ++c) dir[c] = to[c] / len;
    };

    // 1. It comes, and it hits: the player loses health and stamina.
    std::fprintf(f, "\n1. it attacks\n");
    {
        const float h0 = g_surv.health(), s0 = g_surv.stamina();
        const float waited = run(25.0f, [&] { return g_combat.blows_landed() > 0; });
        const Mob* w = mob();
        const float gap = w ? std::sqrt((w->pos[0] - player[0]) * (w->pos[0] - player[0]) +
                                        (w->pos[2] - player[2]) * (w->pos[2] - player[2])) : -1.0f;
        std::snprintf(buf, sizeof buf, "it reached the player and its blow landed after %.1f s (state %d, %.1f m off)",
                      waited, w ? w->state : -1, gap);
        check(g_combat.blows_landed() > 0, buf);
        std::snprintf(buf, sizeof buf, "health %.1f -> %.1f (its damage %.0f), stamina %.1f -> %.1f",
                      h0, g_surv.health(), MK.attack.damage, s0, g_surv.stamina());
        check(g_surv.health() <= h0 - MK.attack.damage + 0.01f, buf);
        std::snprintf(buf, sizeof buf, "the red wash is up (hurt %.2f)", g_hurt);
        check(g_hurt > 0.5f, buf);
        // It keeps swinging, but not faster than its recovery allows.
        const unsigned long long one = g_combat.blows_landed();
        run(MK.attack.recover_s * 0.5f, nullptr);
        std::snprintf(buf, sizeof buf, "it does not swing again inside its recovery (%llu blows)",
                      (unsigned long long)g_combat.blows_landed());
        check(g_combat.blows_landed() == one, buf);
        run(MK.attack.recover_s + MK.attack.windup_s + 0.5f, nullptr);
        std::snprintf(buf, sizeof buf, "... and does once it is over (%llu blows)",
                      (unsigned long long)g_combat.blows_landed());
        check(g_combat.blows_landed() > one, buf);
    }

    // 2. The player swings back: the axe takes it down.
    std::fprintf(f, "\n2. the player swings back\n");
    {
        const int axe = g_items.find("axe");
        check(axe >= 0 && g_items.valid(axe) && g_items[axe].tool.damage > 0.0f,
              "the axe does damage (game/data/items.json)");
        g_surv.use_slot(0);    // the axe in hand (slot 1 of a new game)
        check(g_surv.hand() == engine::player::ToolUse::Axe, "the axe is in hand");
        check(mob() != nullptr, "the mimic is still alive");
        if (mob() && axe >= 0) {
            const float full = MK.health;
            const engine::player::ToolStats axe_tool = g_items[axe].tool;
            int swings = 0;
            bool killed = false;
            for (; swings < 20 && !killed; ++swings) {
                const Mob* cur = mob();
                if (!cur) { killed = true; break; }
                const float before = cur->health;
                // The press starts the swing; the blow lands impact_s later,
                // at the axe's own impact in its clip.
                g_swing.clear();
                g_swing.begin(axe_tool);
                float waited = 0.0f;
                bool landed = false;
                for (int i = 0; i < 240 && !landed; ++i) {
                    landed = g_swing.update(1.0f / 60.0f);
                    waited += 1.0f / 60.0f;
                }
                float eye[3], dir[3];
                const Mob* now = mob();
                bool hit = false;
                const float was = now ? now->health : 0.0f;
                if (now && swings == 0) {
                    // The first one goes through the window's own path: the
                    // camera aimed as a player aims it, and land_swing at
                    // the impact (chop_origin, the ray, the tree behind).
                    aim(*now, eye, dir);
                    g_camera.yaw = std::atan2(dir[0], dir[2]);
                    g_camera.pitch = std::asin(dir[1]);
                    land_swing(tsim);
                    const Mob* w2 = mob();
                    hit = !w2 || w2->health < was;
                } else if (now) {
                    aim(*now, eye, dir);
                    hit = swing_at_creature(eye, dir, g_swing.tool());
                }
                const Mob* after = mob();
                if (swings == 0) {
                    std::snprintf(buf, sizeof buf,
                                  "the blow lands %.2f s after the press (impact_s %.2f), not on it",
                                  waited, axe_tool.impact_s);
                    check(landed && std::fabs(waited - axe_tool.impact_s) < 0.03f, buf);
                    // It may be dead already: the axe's damage is data, and
                    // one swing of a sharp enough one is the whole mimic.
                    std::snprintf(buf, sizeof buf, "the first swing hits: health %.0f -> %s of %.0f",
                                  before, after ? std::to_string(int(after->health)).c_str() : "dead", full);
                    check(hit && (!after || after->health < before), buf);
                }
                if (!after) killed = true;
                run(0.4f, nullptr);
            }
            std::snprintf(buf, sizeof buf, "%d swings of the axe (%.0f damage against %.0f health) killed it",
                          swings, g_items[axe].tool.damage, full);
            check(killed && !mob(), buf);
            std::snprintf(buf, sizeof buf, "it is out of the live list and counted (%u killed, %zu live)",
                          g_killed, C.live().size());
            check(g_killed >= 1 && C.live().empty(), buf);
        }
    }

    // 3. A wounded mimic stays wounded through a save, and the still.
    std::fprintf(f, "\n3. a wound is saved, and the still\n");
    {
        C.clear();
        g_combat.clear();
        const uint32_t id2 = C.spawn_at(mimic, M, face, 12.0 * 3600.0);
        // It has to walk over before a swing can reach it.
        run(25.0f, [&] {
            const Mob* w = C.find_live(id2);
            if (!w) return false;
            const float dx = w->pos[0] - player[0], dz = w->pos[2] - player[2];
            return dx * dx + dz * dz < 2.0f * 2.0f;
        });
        if (const Mob* cur = C.find_live(id2)) {
            float eye[3], dir[3];
            aim(*cur, eye, dir);
            // A measured scratch, not the axe: what is being tested is that
            // a WOUND survives a save, and the axe's damage is data -- one
            // swing of a sharp enough one leaves nothing to save.
            engine::player::ToolStats scratch;
            scratch.damage = MK.health * 0.25f;
            scratch.reach_m = 2.6f;
            swing_at_creature(eye, dir, scratch);
        }
        const Mob* hurt_mob = C.find_live(id2);
        const float left = hurt_mob ? hurt_mob->health : -1.0f;
        std::string err;
        C.save("build/combat_test.bin", err);
        engine::mobs::Creatures D;
        D.set_table(&g_creature_table);
        D.set_world(wg.field_id());
        const bool loaded = D.load("build/combat_test.bin", err);
        D.update(12.0 * 3600.0, player, engine::mobs::SpawnEnv());
        const Mob* back = D.find_live(id2);
        std::snprintf(buf, sizeof buf, "a wounded mimic (%.0f of %.0f) comes back wounded: %.0f",
                      left, MK.health, back ? back->health : -1.0f);
        check(loaded && back && std::fabs(back->health - left) < 0.01f && left < MK.health, buf);

        // The still: over the player's shoulder, the mimic in front of them.
        if (const Mob* w = C.find_live(id2)) {
            const float bx = w->pos[0] - player[0], bz = w->pos[2] - player[2];
            const float d = std::sqrt(bx * bx + bz * bz);
            const float fx = bx / d, fz = bz / d;        // player -> mimic
            const float rx = -fz, rz = fx;               // and across it
            // Behind the player and off to one side, or the player's own
            // back fills the frame and hides what they are fighting.
            g_camera.x = player[0] - fx * 4.0f + rx * 2.6f;
            g_camera.z = player[2] - fz * 4.0f + rz * 2.6f;
            g_camera.y = player[1] + 2.0f;
            const float mid[3] = {(player[0] + w->pos[0]) * 0.5f, 0.0f, (player[2] + w->pos[2]) * 0.5f};
            g_camera.yaw = std::atan2(mid[0] - g_camera.x, mid[2] - g_camera.z);
            g_camera.pitch = -0.16f;
            g_feet[0] = player[0]; g_feet[1] = player[1]; g_feet[2] = player[2];
            g_char_yaw = g_camera.yaw;
            g_cam_dist = 4.5f;
            g_have_prev_feet = false;
            for (int i = 0; i < 20; ++i) update_character(1.0f / 60.0f, tsim, 0.0f, 0.0f);
            publish_character();
            for (int i = 0; i < 20; ++i) publish_creatures(1.0f / 60.0f, player);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            g_renderer.capture(v, "build/combat_hit.bmp", err);
            std::fprintf(f, "      build/combat_hit.bmp: the player facing a wounded mimic\n");
        }
    }

    C.clear();
    run(0.05f, nullptr);
    std::snprintf(buf, sizeof buf, "no script errors (%zu; build/creature_log.txt)", g_minds.errors());
    check(g_minds.errors() == 0, buf);
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

// --move-test (ADR-007, phase 4): creatures walking, running and swimming
// along the navmesh, with physics bodies near the player and on the mesh
// beyond, the hand-over between, and a walk that freezes and resumes.
// build/move_test.txt, stills build/move_walk.bmp and build/move_swim.bmp.
int run_move_test() {
    std::remove("build/move_test.txt");
    FILE* f = std::fopen("build/move_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[500];
    check(g_nav_ok && g_creatures_ok, "the navmesh and the creature table");
    if (!g_nav_ok || !g_creatures_ok) { std::fclose(f); return fails; }
    const int mimic = g_creature_table.find("mimic");
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(mimic)];
    const engine::WorldGpu& wg = g_renderer.world();
    const float sea = wg.table().sea_level;
    using engine::mobs::Mob;
    const unsigned short walk = engine::nav::kFlagWalk;
    g_mob_wander = false;
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    double now = 10.0 * 3600.0;
    float tsim = 0.0f;

    // The world, physics and tiles round a point, the player standing there.
    float player[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
    auto settle_at = [&](float x, float z) {
        g_walk = true;
        g_physics.place_character(x, wg.height(x, z) + 1.0f, z);
        g_have_prev_feet = false;
        for (int i = 0; i < 20000; ++i) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
            tsim += 1.0f / 60.0f;
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            g_renderer.render(v);
            g_nav.update(x, z, kNavRadius);
            if (i >= 90 && g_nav.settled()) break;
        }
        player[0] = g_feet[0]; player[1] = g_feet[1]; player[2] = g_feet[2];
    };
    // Frames of play: physics and the creatures, the player standing.
    struct Trace { float max_off_mesh = 0.0f, max_hjump = 0.0f, max_vjump = 0.0f; bool was_near = false, was_far = false; };
    auto run = [&](float seconds, uint32_t watch, Trace* tr, bool until_stop) {
        const float dt = 1.0f / 60.0f;
        float t = 0.0f;
        for (; t < seconds; t += dt) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(dt, tsim, 0.0f, 0.0f, false, 0.0f);
            tsim += dt;
            now += dt * 48.0;
            const Mob* w0 = watch ? C.find_live(watch) : nullptr;
            const float before[3] = {w0 ? w0->pos[0] : 0.0f, w0 ? w0->pos[1] : 0.0f, w0 ? w0->pos[2] : 0.0f};
            g_loco.update(dt, C.live(), player);
            const Mob* w = watch ? C.find_live(watch) : nullptr;
            if (w && tr) {
                const engine::mobs::Locomotion::Body* b = g_loco.body(watch);
                if (b) { tr->was_near = tr->was_near || b->close; tr->was_far = tr->was_far || !b->close; }
                const float dx = w->pos[0] - before[0], dz = w->pos[2] - before[2];
                tr->max_hjump = (std::max)(tr->max_hjump, std::sqrt(dx * dx + dz * dz));
                tr->max_vjump = (std::max)(tr->max_vjump, std::fabs(w->pos[1] - before[1]));
                float q[3];
                const float ext[3] = {0.5f, 3.0f, 0.5f};
                if (b && b->grounded && !b->swimming && g_nav.nearest(w->pos, ext, walk | engine::nav::kFlagWade, q) &&
                    std::fabs(q[0] - w->pos[0]) < 0.3f && std::fabs(q[2] - w->pos[2]) < 0.3f)
                    tr->max_off_mesh = (std::max)(tr->max_off_mesh, std::fabs(w->pos[1] - q[1]));
            }
            if (until_stop && w && w->gait == 0) break;
        }
        return t;
    };
    // A point on the walkable mesh near (x, z).
    auto on_mesh = [&](float x, float z, float out[3]) {
        const float p[3] = {x, wg.height(x, z), z}, ext[3] = {3.0f, 6.0f, 3.0f};
        return g_nav.nearest(p, ext, walk, out);
    };
    auto hd = [](const float a[3], const float b[3]) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2]));
    };

    settle_at(g_spawn.x, g_spawn.z);
    std::fprintf(f, "player at (%.1f, %.1f, %.1f); %s walks %.1f m/s, runs %.1f\n", player[0], player[1], player[2],
                 K.name.c_str(), K.walk_speed, K.run_speed);

    // A start and a goal: on the mesh, a complete path between them.
    float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    bool found = false;
    float plen = 0.0f;
    for (int k = 0; k < 16 && !found; ++k) {
        const float ang = float(k) * 0.3926991f;
        if (!on_mesh(player[0] + std::sin(ang) * 12.0f, player[2] + std::cos(ang) * 12.0f, a)) continue;
        if (!on_mesh(player[0] + std::sin(ang) * 32.0f, player[2] + std::cos(ang) * 32.0f, b)) continue;
        std::vector<float> pts;
        bool complete = false;
        if (g_nav.path(a, b, walk, pts, &plen, &complete) && complete && plen < 30.0f) found = true;
    }
    check(found, "a start 12 m out and a goal 20 m beyond it, on the mesh");

    // A. Walk, near: a physics body.
    if (found) {
        std::fprintf(f, "\nA. a walk near the player\n");
        const uint32_t id = C.spawn_at(mimic, a, 0.0f, now);
        Mob* m = C.find_live(id);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof b);
        Trace tr;
        const float t = run(40.0f, id, &tr, true);
        m = C.find_live(id);
        const float off = hd(m->pos, b), v = plen / t;
        std::snprintf(buf, sizeof buf, "walked %.1f m of path in %.1f s (%.2f m/s, %.0f%% of %.1f), %.2f m from the goal; "
                      "a physics body all the way: %s; feet within %.2f m of the mesh",
                      plen, t, v, 100.0f * v / K.walk_speed, K.walk_speed, off, tr.was_near && !tr.was_far ? "yes" : "NO",
                      tr.max_off_mesh);
        check(m->gait == 0 && off < 1.0f && v > 0.75f * K.walk_speed && v < 1.15f * K.walk_speed && tr.was_near &&
                  !tr.was_far && tr.max_off_mesh < 0.6f, buf);

        // B. Run back.
        std::fprintf(f, "\nB. a run back\n");
        m->gait = 2;
        std::memcpy(m->goal, a, sizeof a);
        Trace tr2;
        const float t2 = run(20.0f, id, &tr2, true);
        m = C.find_live(id);
        const float v2 = plen / t2;
        std::snprintf(buf, sizeof buf, "ran it back in %.1f s (%.2f m/s, %.0f%% of %.1f), %.2f m from the goal",
                      t2, v2, 100.0f * v2 / K.run_speed, K.run_speed, hd(m->pos, a));
        check(m->gait == 0 && hd(m->pos, a) < 1.0f && v2 > 0.7f * K.run_speed && v2 < 1.15f * K.run_speed, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // C. Walk, far: on the mesh, no physics.
    std::fprintf(f, "\nC. a walk 70 m out\n");
    {
        float c0[3], c1[3];
        bool ok = false;
        float len = 0.0f;
        for (int k = 0; k < 16 && !ok; ++k) {
            const float ang = float(k) * 0.3926991f;
            if (!on_mesh(player[0] + std::sin(ang) * 70.0f, player[2] + std::cos(ang) * 70.0f, c0)) continue;
            if (!on_mesh(player[0] + std::sin(ang) * 95.0f, player[2] + std::cos(ang) * 95.0f, c1)) continue;
            std::vector<float> pts;
            bool complete = false;
            ok = g_nav.path(c0, c1, walk, pts, &len, &complete) && complete && hd(c0, player) > 60.0f;
        }
        if (!ok) {
            check(false, "no start 70 m out with a goal beyond");
        } else {
            const uint32_t id = C.spawn_at(mimic, c0, 0.0f, now);
            Mob* m = C.find_live(id);
            m->gait = 1;
            std::memcpy(m->goal, c1, sizeof c1);
            Trace tr;
            const float t = run(60.0f, id, &tr, true);
            m = C.find_live(id);
            const float v = len / t;
            std::snprintf(buf, sizeof buf, "walked %.1f m in %.1f s (%.2f m/s), %.2f m from the goal; no physics body: %s; "
                          "feet within %.2f m of the mesh", len, t, v, hd(m->pos, c1), tr.was_near ? "NO" : "yes",
                          tr.max_off_mesh);
            check(m->gait == 0 && hd(m->pos, c1) < 1.0f && !tr.was_near && v > 0.75f * K.walk_speed &&
                      v < 1.15f * K.walk_speed && tr.max_off_mesh < 0.3f, buf);
        }
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // D. The hand-over: running in from 50 m to 15 m.
    std::fprintf(f, "\nD. running in from 50 m: mesh to physics\n");
    {
        float c0[3], c1[3];
        bool ok = false;
        for (int k = 0; k < 16 && !ok; ++k) {
            const float ang = float(k) * 0.3926991f;
            if (!on_mesh(player[0] + std::sin(ang) * 50.0f, player[2] + std::cos(ang) * 50.0f, c0)) continue;
            if (!on_mesh(player[0] + std::sin(ang) * 15.0f, player[2] + std::cos(ang) * 15.0f, c1)) continue;
            std::vector<float> pts;
            bool complete = false;
            float len = 0.0f;
            ok = g_nav.path(c0, c1, walk, pts, &len, &complete) && complete && len < 45.0f;
        }
        if (!ok) {
            check(false, "no straight run in from 50 m");
        } else {
            const uint32_t id = C.spawn_at(mimic, c0, 0.0f, now);
            Mob* m = C.find_live(id);
            m->gait = 2;
            std::memcpy(m->goal, c1, sizeof c1);
            Trace tr;
            run(20.0f, id, &tr, true);
            m = C.find_live(id);
            const float step = K.run_speed / 60.0f;
            std::snprintf(buf, sizeof buf, "on the mesh, then a body: %s; the biggest step in a frame %.3f m across "
                          "(a run's is %.3f), %.3f m up or down; %.2f m from the goal",
                          tr.was_far && tr.was_near ? "yes" : "NO", tr.max_hjump, step, tr.max_vjump, hd(m->pos, c1));
            check(tr.was_far && tr.was_near && tr.max_hjump < 2.0f * step + 0.02f && tr.max_vjump < 0.3f &&
                      hd(m->pos, c1) < 1.0f, buf);
        }
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // E. Freeze mid-walk, save, load, come back: it walks on to its goal.
    std::fprintf(f, "\nE. a walk frozen half way, saved and resumed\n");
    if (found) {
        engine::mobs::SpawnEnv none;
        none.ground = [](float, float, float&) { return false; };   // no spawning here
        const uint32_t id = C.spawn_at(mimic, a, 0.0f, now);
        C.update(now, player, none);
        Mob* m = C.find_live(id);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof b);
        run(4.0f, id, nullptr, false);
        const Mob at = *C.find_live(id);
        const float away[3] = {player[0] + 2000.0f, player[1], player[2]};
        C.update(now, away, none);
        run(0.1f, 0, nullptr, false);   // its body goes
        std::string err;
        const bool saved = C.save("build/move_test.bin", err);
        C.clear();
        const bool loaded = saved && C.load("build/move_test.bin", err);
        C.update(now, player, none);    // thaws
        Mob* back = C.find_live(id);
        const bool same = back && back->gait == 1 && back->pos[0] == at.pos[0] && back->pos[2] == at.pos[2] &&
                          back->goal[0] == b[0] && back->goal[2] == b[2];
        float t = 0.0f;
        if (back) t = run(40.0f, id, nullptr, true);
        back = C.find_live(id);
        std::snprintf(buf, sizeof buf, "frozen %.1f m along, walking: %s; saved and read back %s; thawed walking to the same "
                      "goal %s; there %.1f s later, %.2f m off",
                      hd(at.pos, a), at.gait == 1 ? "yes" : "no", loaded ? "yes" : ("NO " + err).c_str(), same ? "yes" : "NO",
                      t, back ? hd(back->pos, b) : -1.0f);
        check(at.gait == 1 && loaded && same && back && back->gait == 0 && hd(back->pos, b) < 1.0f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // H-K. Creatures and each other: head on near and far, four to one
    // place, one standing in the way. Frame by frame, the closest any two
    // came (two capsules touch at 0.7 m).
    auto frames_pair = [&](float seconds, const std::vector<uint32_t>& ids, float& closest) {
        closest = 1e30f;
        float t = 0.0f;
        for (; t < seconds; t += 1.0f / 60.0f) {
            run(1.0f / 60.0f, 0, nullptr, false);
            bool moving = false;
            for (size_t i = 0; i < ids.size(); ++i) {
                const Mob* a1 = C.find_live(ids[i]);
                if (a1 && a1->gait) moving = true;
                for (size_t j = i + 1; j < ids.size(); ++j) {
                    const Mob* b1 = C.find_live(ids[j]);
                    if (a1 && b1) closest = (std::min)(closest, hd(a1->pos, b1->pos));
                }
            }
            if (!moving) break;
        }
        return t;
    };
    auto head_on = [&](const char* label, const float p0[3], const float p1[3]) {
        const uint32_t x = C.spawn_at(mimic, p0, 0.0f, now), y = C.spawn_at(mimic, p1, 0.0f, now);
        Mob* mx = C.find_live(x);
        mx->gait = 1;
        std::memcpy(mx->goal, p1, sizeof mx->goal);
        Mob* my = C.find_live(y);
        my->gait = 1;
        std::memcpy(my->goal, p0, sizeof my->goal);
        float closest = 0.0f;
        const float t = frames_pair(60.0f, {x, y}, closest);
        mx = C.find_live(x);
        my = C.find_live(y);
        std::snprintf(buf, sizeof buf, "%s: both there in %.1f s (%.2f and %.2f m off their goals); never nearer than %.2f m",
                      label, t, hd(mx->pos, p1), hd(my->pos, p0), closest);
        check(hd(mx->pos, p1) < 1.0f && hd(my->pos, p0) < 1.0f && closest >= 0.6f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);
    };
    std::fprintf(f, "\nH-K. creatures and each other\n");
    if (found) head_on("head on, 12-32 m from the player (bodies)", a, b);
    {
        float c0[3], c1[3];
        bool ok = false;
        for (int k = 0; k < 16 && !ok; ++k) {
            const float ang = float(k) * 0.3926991f;
            if (!on_mesh(player[0] + std::sin(ang) * 70.0f, player[2] + std::cos(ang) * 70.0f, c0)) continue;
            if (!on_mesh(player[0] + std::sin(ang) * 90.0f, player[2] + std::cos(ang) * 90.0f, c1)) continue;
            std::vector<float> pts;
            bool complete = false;
            float len = 0.0f;
            ok = g_nav.path(c0, c1, walk, pts, &len, &complete) && complete && len < 26.0f;
        }
        if (ok) head_on("head on, 70-90 m out (on the mesh)", c0, c1);
        else check(false, "no straight 20 m 70 m out for the head-on test");
    }
    if (found) {
        // Four from round a point, all to it.
        const float g0[3] = {b[0], b[1], b[2]};
        std::vector<uint32_t> ids;
        for (int k = 0; k < 4; ++k) {
            const float ang = float(k) * 1.5707963f + 0.4f;
            float q[3];
            if (on_mesh(g0[0] + std::sin(ang) * 9.0f, g0[2] + std::cos(ang) * 9.0f, q)) {
                const uint32_t id = C.spawn_at(mimic, q, 0.0f, now);
                Mob* m = C.find_live(id);
                m->gait = 1;
                std::memcpy(m->goal, g0, sizeof m->goal);
                ids.push_back(id);
            }
        }
        float closest = 0.0f;
        const float t = frames_pair(40.0f, ids, closest);
        float furthest = 0.0f;
        int standing = 0;
        for (uint32_t id : ids) {
            const Mob* m = C.find_live(id);
            furthest = (std::max)(furthest, hd(m->pos, g0));
            standing += m->gait == 0 ? 1 : 0;
        }
        std::snprintf(buf, sizeof buf, "%zu walk 9 m to one point: all standing in %.1f s (%d of %zu), the furthest %.2f m from it, "
                      "never two nearer than %.2f m", ids.size(), t, standing, ids.size(), furthest, closest);
        check(ids.size() >= 3 && standing == int(ids.size()) && furthest < 3.0f && closest >= 0.6f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);

        // One standing half way along the path from a to b; another walks it.
        std::vector<float> pts;
        float len = 0.0f;
        bool complete = false;
        g_nav.path(a, b, walk, pts, &len, &complete);
        float mid[3] = {0.5f * (a[0] + b[0]), 0.0f, 0.5f * (a[2] + b[2])};
        float q[3];
        // The point of the path nearest half way.
        float bestd = 1e30f;
        for (size_t i = 0; i + 1 < pts.size() / 3; ++i)
            for (int k = 0; k <= 20; ++k) {
                const float u = float(k) / 20.0f;
                const float pp[3] = {pts[i * 3] + (pts[i * 3 + 3] - pts[i * 3]) * u, 0.0f, pts[i * 3 + 2] + (pts[i * 3 + 5] - pts[i * 3 + 2]) * u};
                const float dd = std::fabs(hd(pp, a) - hd(pp, b));
                if (dd < bestd) { bestd = dd; mid[0] = pp[0]; mid[2] = pp[2]; }
            }
        on_mesh(mid[0], mid[2], q);
        const uint32_t stander = C.spawn_at(mimic, q, 0.0f, now);
        const uint32_t walker = C.spawn_at(mimic, a, 0.0f, now);
        Mob* m = C.find_live(walker);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof m->goal);
        float closest2 = 0.0f;
        const float t2 = frames_pair(60.0f, {walker, stander}, closest2);
        m = C.find_live(walker);
        const engine::mobs::Locomotion::Body* bw = g_loco.body(walker);
        std::snprintf(buf, sizeof buf, "one standing on the path half way: the walker there in %.1f s (alone %.1f m of path), "
                      "%.2f m off; never nearer than %.2f m to it; %d sidesteps in hand",
                      t2, len, hd(m->pos, b), closest2, bw ? bw->detours : -1);
        check(hd(m->pos, b) < 1.0f && closest2 >= 0.6f, buf);
        C.clear();
        run(0.1f, 0, nullptr, false);

        // The PLAYER standing on the path: creatures do not steer round the
        // player (a chasing one has to come up to them), so the body stops
        // it and it must sidestep.
        g_physics.place_character(q[0], q[1] + 0.05f, q[2]);
        const uint32_t w2 = C.spawn_at(mimic, a, 0.0f, now);
        m = C.find_live(w2);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof m->goal);
        float closest3 = 1e30f;
        int most = 0;
        float t3 = 0.0f;
        for (; t3 < 60.0f; t3 += 1.0f / 60.0f) {
            run(1.0f / 60.0f, 0, nullptr, false);
            float pf[3];
            g_physics.character_position(pf);
            const Mob* mm = C.find_live(w2);
            closest3 = (std::min)(closest3, hd(mm->pos, pf));
            if (const engine::mobs::Locomotion::Body* bb = g_loco.body(w2)) most = (std::max)(most, bb->detours);
            if (mm->gait == 0) break;
        }
        m = C.find_live(w2);
        std::snprintf(buf, sizeof buf, "the player standing on the path half way: the walker there in %.1f s, %.2f m off "
                      "(slid round the body: %d sidesteps); never nearer than %.2f m to the player", t3, hd(m->pos, b), most, closest3);
        check(hd(m->pos, b) < 1.0f && closest3 >= 0.6f, buf);
        g_physics.place_character(player[0], player[1] + 0.05f, player[2]);
        C.clear();
        run(0.1f, 0, nullptr, false);

        // A 2 m log across the path that the mesh has not seen (one still
        // settling): physics stops the walker, and it must step round.
        {
            // Across the path's direction at the half-way point.
            float ux = b[0] - a[0], uz = b[2] - a[2];
            for (size_t i = 0; i + 1 < pts.size() / 3; ++i) {
                const float pp[3] = {pts[i * 3], 0.0f, pts[i * 3 + 2]};
                const float qq[3] = {pts[i * 3 + 3], 0.0f, pts[i * 3 + 5]};
                if (plan_dist(q, pp, qq) < 0.5f) { ux = qq[0] - pp[0]; uz = qq[2] - pp[2]; break; }
            }
            const float ul = std::sqrt(ux * ux + uz * uz);
            ux /= ul; uz /= ul;
            const float la[3] = {q[0] - uz * 1.0f, q[1] + 0.35f, q[2] + ux * 1.0f};
            const float lb[3] = {q[0] + uz * 1.0f, q[1] + 0.35f, q[2] - ux * 1.0f};
            const uint32_t logb = g_physics.add_static_capsule(la, lb, 0.35f);
            const uint32_t w3 = C.spawn_at(mimic, a, 0.0f, now);
            m = C.find_live(w3);
            m->gait = 1;
            std::memcpy(m->goal, b, sizeof m->goal);
            int most3 = 0;
            float t4 = 0.0f;
            for (; t4 < 60.0f; t4 += 1.0f / 60.0f) {
                run(1.0f / 60.0f, 0, nullptr, false);
                if (const engine::mobs::Locomotion::Body* bb = g_loco.body(w3)) most3 = (std::max)(most3, bb->detours);
                if (C.find_live(w3)->gait == 0) break;
            }
            m = C.find_live(w3);
            std::snprintf(buf, sizeof buf, "a 2 m log across the path the mesh has not seen: the walker there in %.1f s, %.2f m off, "
                          "after %d sidesteps", t4, hd(m->pos, b), most3);
            check(hd(m->pos, b) < 1.0f && most3 >= 1, buf);
            g_physics.remove_body(logb);
            C.clear();
            run(0.1f, 0, nullptr, false);
        }

        // L. A HUT ACROSS THE PATH (ADR-009 decision 8, phase 3).
        // --nav-report H already asks the navmesh whether a route round a
        // wall exists; this walks a CREATURE down it. The two are not the
        // same claim -- a path query is the mesh's own answer, and what
        // phase 3 is for is a mimic that does not walk through a hut --
        // and this layer has been bitten twice by a test that stood in
        // for the caller.
        {
            const int t_floor = g_pieces.find("wood_floor_2x2");
            const int t_wall = g_pieces.find("wood_wall_2x2");
            if (!g_build_ok || t_floor < 0 || t_wall < 0) {
                check(false, "the hut's piece types exist");
            } else {
                // Four metres square, centred on the half-way point, and
                // SEALED: the walker has to go round it.
                const float hy = wg.height(q[0], q[2]);
                std::vector<uint32_t> hut;
                auto yq = [](float deg, float out[4]) {
                    const float r = deg * 3.14159265f / 180.0f;
                    out[0] = 0.0f; out[1] = std::sin(r * 0.5f); out[2] = 0.0f; out[3] = std::cos(r * 0.5f);
                };
                float q0[4];
                yq(0.0f, q0);
                for (int i = 0; i < 4; ++i) {
                    const float px = q[0] + ((i & 1) ? 1.0f : -1.0f), pz = q[2] + ((i & 2) ? 1.0f : -1.0f);
                    const float p[3] = {px, wg.height(px, pz), pz};
                    hut.push_back(g_structures.place(t_floor, p, q0, 0.0));
                }
                for (int course = 0; course < 2; ++course)
                    for (int side = 0; side < 4; ++side)
                        for (int half = 0; half < 2; ++half) {
                            const float al = half ? 1.0f : -1.0f;
                            float p[3], qq[4];
                            if (side == 0) { p[0] = q[0] + al; p[2] = q[2] - 2.0f; yq(0.0f, qq); }
                            else if (side == 1) { p[0] = q[0] + al; p[2] = q[2] + 2.0f; yq(0.0f, qq); }
                            else if (side == 2) { p[0] = q[0] - 2.0f; p[2] = q[2] + al; yq(90.0f, qq); }
                            else { p[0] = q[0] + 2.0f; p[2] = q[2] + al; yq(90.0f, qq); }
                            p[1] = hy + 0.12f + 2.0f * float(course);
                            hut.push_back(g_structures.place(t_wall, p, qq, 0.0));
                        }
                const size_t built_before = g_nav.stats().built;
                const size_t nboxes = build_world_changed();
                // The tiles it touches, rebuilt before anything walks.
                // IT HAS TO RENDER. A tile waits on the tree and rock
                // fields (`NavWorld::set_ready`) and those only advance on
                // a rendered frame, so a settle loop of physics alone
                // dispatches no job at all: the first version of this sat
                // through twenty thousand frames with `want` raised and
                // `have` behind it, and the walker set off across a mesh
                // that had never heard of the hut (0 tiles rebuilt, 143
                // frames inside the walls).
                auto settle_nav = [&]() {
                    for (int i = 0; i < 4000; ++i) {
                        MSG mm = {};
                        while (PeekMessageA(&mm, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&mm); DispatchMessageA(&mm); }
                        step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
                        tsim += 1.0f / 60.0f;
                        engine::ViewConstants vv = {};
                        fill_view(g_camera, g_res_w, g_res_h, tsim, vv);
                        g_renderer.render(vv);
                        g_nav.update(player[0], player[2], kNavRadius);
                        if (i >= 30 && g_nav.settled()) break;
                    }
                };
                settle_nav();
                const uint32_t w4 = C.spawn_at(mimic, a, 0.0f, now);
                m = C.find_live(w4);
                m->gait = 1;
                std::memcpy(m->goal, b, sizeof m->goal);
                float inside_worst = 1e30f;
                int in_hut = 0;
                float t5 = 0.0f;
                for (; t5 < 90.0f; t5 += 1.0f / 60.0f) {
                    run(1.0f / 60.0f, 0, nullptr, false);
                    const Mob* mm = C.find_live(w4);
                    if (!mm) break;
                    const float ex = std::fabs(mm->pos[0] - q[0]), ez = std::fabs(mm->pos[2] - q[2]);
                    // Inside the ring of walls, by the agent's own radius:
                    // a creature brushing the outside of a wall is fine.
                    if (ex < 1.6f && ez < 1.6f) ++in_hut;
                    inside_worst = (std::min)(inside_worst, (std::max)(ex, ez));
                    if (mm->gait == 0) break;
                }
                m = C.find_live(w4);
                const float arrived = m ? hd(m->pos, b) : 1e30f;
                std::vector<float> hvv;
                std::vector<int> htt;
                const float glo[3] = {q[0] - 8.0f, -1e5f, q[2] - 8.0f};
                const float ghi[3] = {q[0] + 8.0f, 1e5f, q[2] + 8.0f};
                g_structures.hull_triangles(glo, ghi, hvv, htt);
                std::snprintf(buf, sizeof buf,
                              "a sealed 4 m hut across the path at (%.0f, %.0f) -- %zu pieces, %zu hull "
                              "triangles to the worker, %zu boxes handed on, %zu tiles rebuilt: the "
                              "walker is there in %.1f s, %.2f m off, and its closest approach to the "
                              "middle was %.2f m (%d frames inside the walls)",
                              q[0], q[2], hut.size(), htt.size() / 3, nboxes,
                              g_nav.stats().built - built_before, t5, arrived, inside_worst, in_hut);
                check(arrived < 1.5f && in_hut == 0, buf);
                for (uint32_t id : hut)
                    if (id) g_structures.remove(id);
                build_world_changed();
                C.clear();
                run(0.1f, 0, nullptr, false);
                settle_nav();
            }
        }
    }

    // F. The still of a walk: one walking past the camera.
    if (found) {
        const uint32_t id = C.spawn_at(mimic, a, 0.0f, now);
        Mob* m = C.find_live(id);
        m->gait = 1;
        std::memcpy(m->goal, b, sizeof b);
        run(3.0f, id, nullptr, false);
        m = C.find_live(id);
        // From its side, 5 m off.
        const float yaw = m->yaw, sx = std::cos(yaw), sz = -std::sin(yaw);
        g_camera.x = m->pos[0] + sx * 5.0f;
        g_camera.z = m->pos[2] + sz * 5.0f;
        g_camera.y = (std::max)(wg.height(g_camera.x, g_camera.z), m->pos[1]) + 1.4f;
        g_camera.yaw = std::atan2(-sx, -sz);
        g_camera.pitch = -0.08f;
        const bool walk_was = g_walk;
        g_walk = false;
        for (int i = 0; i < 30; ++i) publish_creatures(1.0f / 60.0f, player);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, tsim, v);
        std::string err;
        g_renderer.capture(v, "build/move_walk.bmp", err);
        g_walk = walk_was;
        std::fprintf(f, "\nbuild/move_walk.bmp: mid-walk from 5 m, speed %.2f m/s\n", g_loco.body(id) ? g_loco.body(id)->speed : -1.0f);
        C.clear();
        run(0.1f, 0, nullptr, false);
    }

    // G. A swim: from the beach nearest the spawn into deep water, near the player.
    std::fprintf(f, "\nG. a swim\n");
    {
        float deep[3] = {0, 0, 0}, shore[3] = {0, 0, 0};
        bool got = false;
        for (float r = 8.0f; r < 400.0f && !got; r += 4.0f)
            for (int k = 0; k < 32 && !got; ++k) {
                const float ang = float(k) * 0.19634954f;
                const float x = g_spawn.x + std::sin(ang) * r, z = g_spawn.z + std::cos(ang) * r;
                if (wg.height(x, z) > sea - 3.0f) continue;
                // Back towards the spawn to dry land.
                for (float back = 2.0f; back < 60.0f; back += 1.0f) {
                    const float bx = x - std::sin(ang) * back, bz = z - std::cos(ang) * back;
                    if (wg.height(bx, bz) > sea + 0.5f) {
                        shore[0] = bx; shore[2] = bz; shore[1] = wg.height(bx, bz);
                        deep[0] = x + std::sin(ang) * 6.0f; deep[2] = z + std::cos(ang) * 6.0f; deep[1] = sea;
                        got = wg.height(deep[0], deep[2]) < sea - 2.5f;
                        break;
                    }
                }
            }
        if (!got) {
            std::fprintf(f, "      no beach found within 400 m: not tested\n");
        } else {
            settle_at(shore[0], shore[2]);
            float s0[3];
            on_mesh(shore[0], shore[2], s0);
            const uint32_t id = C.spawn_at(mimic, s0, 0.0f, now);
            Mob* m = C.find_live(id);
            m->gait = 1;
            std::memcpy(m->goal, deep, sizeof deep);
            Trace tr;
            const float t = run(90.0f, id, &tr, true);
            m = C.find_live(id);
            const engine::mobs::Locomotion::Body* bd = g_loco.body(id);
            std::snprintf(buf, sizeof buf, "from (%.0f, %.0f) to (%.0f, %.0f), %.1f m of water: %.1f s, %.2f m off; "
                          "swimming at the end: %s; feet %.2f m under the surface (floats at 1.35)",
                          s0[0], s0[2], deep[0], deep[2], sea - wg.height(deep[0], deep[2]), t, hd(m->pos, deep),
                          bd && bd->swimming ? "yes" : "NO", sea - m->pos[1]);
            check(bd && bd->close && bd->swimming && hd(m->pos, deep) < 2.0f && sea - m->pos[1] > 0.6f &&
                      sea - m->pos[1] < 2.0f, buf);
            // Its still, from the shore side.
            const float dx = m->pos[0] - s0[0], dz = m->pos[2] - s0[2], dl = std::sqrt(dx * dx + dz * dz);
            g_camera.x = m->pos[0] - dx / dl * 6.0f;
            g_camera.z = m->pos[2] - dz / dl * 6.0f;
            g_camera.y = sea + 2.0f;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = -0.2f;
            g_walk = false;
            for (int i = 0; i < 20; ++i) publish_creatures(1.0f / 60.0f, player);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, tsim, v);
            std::string err;
            g_renderer.capture(v, "build/move_swim.bmp", err);
            std::fprintf(f, "build/move_swim.bmp: the swimmer from 6 m\n");
        }
        C.clear();
        run(0.1f, 0, nullptr, false);
    }
    std::fprintf(f, "\n%zu physics bodies left (0 expected)\n", g_physics.walkers());
    check(g_physics.walkers() == 0, "every body given back");
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

// --mob-test (ADR-007, phase 2): spawning, freezing, saving and thawing,
// against the shipping creatures.json at the spawn. build/mob_test.txt, and
// build/mob_test.bmp (the nearest creature from 5 m); the exit code is the
// number of failures.
int run_mob_test() {
    std::remove("build/mob_test.txt");
    FILE* f = std::fopen("build/mob_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[400];
    using engine::mobs::Mob;
    using engine::mobs::ZoneKey;
    check(g_creatures_ok, "game/data/creatures.json loads");
    if (!g_creatures_ok) { std::fclose(f); return fails; }
    const engine::mobs::CreatureTable& T = g_creature_table;
    const int mimic = T.find("mimic");
    check(mimic >= 0 && !T.spawns.empty(), "the mimic and its spawn rule");
    if (mimic < 0 || T.spawns.empty()) { std::fclose(f); return fails; }
    const engine::mobs::SpawnRule& R = T.spawns[0];

    // Stand at the spawn and let the world and physics settle round it.
    g_walk = true;
    g_physics.place_character(g_spawn.x, g_spawn.ground + 1.0f, g_spawn.z);
    for (int i = 0; i < 240; ++i) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
        g_camera.yaw = 0.0f; g_camera.pitch = 0.0f;
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, float(i) / 60.0f, v);
        g_renderer.render(v);
    }
    const float aspect = g_res_w / g_res_h;
    const engine::mobs::SpawnEnv env = creature_env(g_camera, aspect);
    const float home[3] = {g_feet[0], g_feet[1], g_feet[2]};
    std::snprintf(buf, sizeof buf, "player at (%.1f, %.1f, %.1f), facing +z; %s weight here %.2f\n", home[0], home[1],
                  home[2], R.biome_name.c_str(), biome_weight_at(home[0], home[2], R.biome));
    std::fputs(buf, f);

    // A. A day of spawning, a game minute a step.
    std::fprintf(f, "\nA. 24 game hours at the spawn\n");
    engine::mobs::Creatures& C = g_creatures;
    C.clear();
    double now = 8.0 * 3600.0;
    int bad_dist = 0, bad_biome = 0, bad_seen = 0, bad_zone = 0, bad_cap = 0, born = 0;
    std::unordered_map<uint32_t, bool> known;
    for (int step = 0; step < 24 * 60; ++step) {
        now += 60.0;
        C.update(now, home, env);
        for (const Mob& m : C.live()) {
            if (known.count(m.id)) continue;
            known[m.id] = true;
            ++born;
            const float dx = m.pos[0] - home[0], dz = m.pos[2] - home[2];
            if (dx * dx + dz * dz < R.min_player_m * R.min_player_m) ++bad_dist;
            if (biome_weight_at(m.pos[0], m.pos[2], R.biome) < R.min_weight) ++bad_biome;
            const float head[3] = {m.pos[0], m.pos[1] + 1.7f, m.pos[2]};
            if (player_could_see(g_camera, aspect, m.pos, head)) ++bad_seen;
            std::fprintf(f, "      #%u at (%.1f, %.1f, %.1f), %.1f m away, %s %.2f, %02d:%02d\n", m.id, m.pos[0],
                         m.pos[1], m.pos[2], std::sqrt(dx * dx + dz * dz), R.biome_name.c_str(),
                         biome_weight_at(m.pos[0], m.pos[2], R.biome), int(std::fmod(now / 3600.0, 24.0)),
                         int(std::fmod(now / 60.0, 60.0)));
        }
        if (C.live_of_kind(mimic) > R.max_active) ++bad_cap;
        for (const Mob& m : C.live())
            if (C.in_zone(C.zone_of(m.pos[0], m.pos[2]), mimic) > R.max_per_zone) ++bad_zone;
    }
    const engine::mobs::Creatures::Stats& st = C.stats();
    std::snprintf(buf, sizeof buf, "      %zu zones awake; %llu attempts, %llu rolls won, %llu spawned, %llu capped, "
                  "%llu with no point\n", C.active_zones(), (unsigned long long)st.attempts,
                  (unsigned long long)st.rolls_won, (unsigned long long)st.spawned, (unsigned long long)st.capped,
                  (unsigned long long)st.no_point);
    std::fputs(buf, f);
    check(born > 0, "mimics spawned: " + std::to_string(born));
    check(bad_dist == 0, "none within " + std::to_string(int(R.min_player_m)) + " m of the player");
    check(bad_biome == 0, "every one where " + R.biome_name + " weighs at least the rule's minimum");
    check(bad_seen == 0, "none where the player could see it");
    check(bad_cap == 0 && C.live_of_kind(mimic) <= R.max_active,
          "never more than " + std::to_string(R.max_active) + " awake at once (now " +
              std::to_string(C.live_of_kind(mimic)) + ")");
    check(bad_zone == 0, "never more than " + std::to_string(R.max_per_zone) + " in a zone");

    // B. Walk away: every one freezes as it stands, and its zone's clock stops.
    std::fprintf(f, "\nB. the player leaves (2 km east)\n");
    const std::vector<Mob> before = C.live();
    const ZoneKey kz = C.zone_of(home[0], home[2]);
    const float away[3] = {home[0] + 2000.0f, home[1], home[2]};
    now += 60.0;
    C.update(now, away, env);
    bool none_left = true;
    for (const Mob& m : C.live())
        for (const Mob& b : before) none_left = none_left && m.id != b.id;
    check(none_left && C.frozen_count() >= before.size(),
          "all " + std::to_string(before.size()) + " freeze (" + std::to_string(C.frozen_count()) + " frozen)");
    const double wait0 = C.zone_wait(kz, 0);
    for (int step = 0; step < 10 * 60; ++step) { now += 60.0; C.update(now, away, env); }
    const double wait1 = C.zone_wait(kz, 0);
    std::snprintf(buf, sizeof buf, "the spawn's zone's clock stands while frozen: %.1f s to wait, then %.1f after 10 game hours",
                  wait0, wait1);
    check(wait0 >= 0.0 && wait0 == wait1, buf);

    // C. Save, load into a fresh copy: every creature where it was.
    std::fprintf(f, "\nC. save and load\n");
    std::string err;
    const bool saved = C.save("build/mob_test.bin", err);
    engine::mobs::Creatures D;
    D.set_table(&T);
    D.set_world(g_renderer.world().field_id());
    const bool loaded = saved && D.load("build/mob_test.bin", err);
    check(saved && loaded, "build/mob_test.bin written and read back " + err);
    engine::mobs::Creatures other;
    other.set_table(&T);
    other.set_world(g_renderer.world().field_id() ^ 1u);
    check(saved && !other.load("build/mob_test.bin", err), "a save of another world is refused");

    // D. Come back (with the loaded copy): the same creatures, as they were.
    std::fprintf(f, "\nD. the player returns\n");
    now += 60.0;
    D.update(now, home, env);
    int same = 0;
    for (const Mob& b : before)
        for (const Mob& m : D.live())
            if (m.id == b.id && m.kind == b.kind && m.pos[0] == b.pos[0] && m.pos[1] == b.pos[1] &&
                m.pos[2] == b.pos[2] && m.yaw == b.yaw && m.health == b.health && m.born == b.born)
                ++same;
    check(same == int(before.size()), std::to_string(same) + " of " + std::to_string(before.size()) +
                                           " back exactly where and as they were");
    std::snprintf(buf, sizeof buf, "the zone's clock resumes where it stood: %.1f s (frozen at %.1f)",
                  D.zone_wait(kz, 0), wait0);
    check(D.zone_wait(kz, 0) == wait0, buf);

    // E. A still of the nearest one from 5 m.
    if (!D.live().empty()) {
        C = D;
        const Mob* nearest_mob = nullptr;
        float best = 1e30f;
        for (const Mob& m : C.live()) {
            const float dx = m.pos[0] - home[0], dz = m.pos[2] - home[2];
            if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; nearest_mob = &m; }
        }
        const Mob m = *nearest_mob;
        // Face it: the camera 5 m off along its own facing, looking back.
        const float fx = std::sin(m.yaw), fz = std::cos(m.yaw);
        g_camera.x = m.pos[0] + fx * 5.0f;
        g_camera.z = m.pos[2] + fz * 5.0f;
        g_camera.y = (std::max)(g_renderer.world().height(g_camera.x, g_camera.z), m.pos[1]) + 1.6f;
        g_camera.yaw = std::atan2(-fx, -fz);
        g_camera.pitch = -0.12f;
        g_walk = false;   // the player's own body out of the picture
        for (int i = 0; i < 30; ++i) publish_creatures(1.0f / 30.0f, home);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        err.clear();
        const bool shot = g_renderer.capture(v, "build/mob_test.bmp", err);
        std::snprintf(buf, sizeof buf, "build/mob_test.bmp: #%u from 5 m, --cam %.2f %.2f %.2f %.4f %.4f (%zu bodies) %s",
                      m.id, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch,
                      g_renderer.character().creatures(), err.c_str());
        check(shot && g_renderer.character().creatures() > 0, buf);
    }
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILURES" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

// --craft-test (ADR-009 phase 1): recipes, discovery and the journal, on a
// TABLE IT WRITES ITSELF -- so retuning game/data/recipes.json moves nothing
// here -- and then once over the SHIPPING tables, which is the only thing
// that can catch a typo in the data everybody actually plays.
// build/craft_test.txt says PASS or FAIL per check; the exit code is the
// number of failures. No device, no window, no world: pure CPU.
int run_craft_test() {
    using namespace engine::player;
    std::remove("build/craft_test.txt");
    FILE* f = std::fopen("build/craft_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };

    const char* kItems = "build/craft_test_items.json";
    const char* kRecipes = "build/craft_test_recipes.json";
    const char* kSave = "build/craft_test_player.txt";

    std::fprintf(f, "A. the rules, on tables this test writes\n");
    ItemTable T;
    RecipeTable R;
    {
        FILE* jf = std::fopen(kItems, "w");
        std::fprintf(jf, "{\"player\": {\"base_health\": 25, \"base_stamina\": 50},\n"
                         " \"start\": [{\"item\": \"knife\", \"slot\": 0}],\n"
                         " \"items\": [\n"
                         "  {\"id\": \"wood\", \"name\": \"Wood\", \"stack\": 50},\n"
                         "  {\"id\": \"stone\", \"name\": \"Stone\", \"stack\": 50},\n"
                         "  {\"id\": \"flint\", \"name\": \"Flint\", \"stack\": 50},\n"
                         "  {\"id\": \"knife\", \"name\": \"Knife\", \"kind\": \"tool\", \"use\": \"weapon\"},\n"
                         "  {\"id\": \"mallet\", \"name\": \"Mallet\", \"kind\": \"tool\", \"use\": \"hammer\"},\n"
                         "  {\"id\": \"spade\", \"name\": \"Spade\", \"kind\": \"tool\", \"use\": \"dig\"},\n"
                         "  {\"id\": \"pick\", \"name\": \"Pick\", \"kind\": \"tool\", \"use\": \"axe\"}\n"
                         " ]}\n");
        std::fclose(jf);
        std::string err;
        check(T.load(kItems, err), "test item table loads " + err);
        if (T.size() == 0) { std::fclose(f); return 1; }
    }
    auto write_recipes = [&](bool with_late) {
        FILE* jf = std::fopen(kRecipes, "w");
        std::fprintf(jf, "{\"recipes\": [\n"
                         "  {\"id\": \"mallet\", \"name\": \"Mallet\", \"item\": \"mallet\", "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 3}]},\n"
                         "  {\"id\": \"spade\", \"name\": \"Spade\", \"item\": \"spade\", "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 2}, {\"item\": \"stone\", \"count\": 1}]},\n"
                         "  {\"id\": \"bench\", \"name\": \"Bench\", \"piece\": \"bench\", "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 4}]},\n"
                         "  {\"id\": \"shed\", \"name\": \"Shed\", \"piece\": \"shed\", "
                         "\"station\": \"bench\", \"cost\": [{\"item\": \"wood\", \"count\": 2}]},\n"
                         "  {\"id\": \"planks\", \"name\": \"Planks\", \"item\": \"wood\", \"count\": 2, "
                         "\"station\": \"bench\", \"cost\": [{\"item\": \"stone\", \"count\": 1}]},\n"
                         "  {\"id\": \"secret\", \"name\": \"Secret\", \"item\": \"pick\", \"hidden\": true, "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 1}]}%s\n"
                         " ]}\n",
                     with_late ? ",\n  {\"id\": \"late\", \"name\": \"Late\", \"item\": \"pick\", "
                                 "\"cost\": [{\"item\": \"wood\", \"count\": 1}]}"
                               : "");
        std::fclose(jf);
    };
    write_recipes(false);
    {
        std::string err;
        check(R.load(kRecipes, T, err), "test recipe table loads " + err);
        if (R.size() == 0) { std::fclose(f); return 1; }
    }
    const int WOOD = T.find("wood"), STONE = T.find("stone"), MALLET = T.find("mallet");
    const int r_mallet = R.find("mallet"), r_spade = R.find("spade"),
              r_bench = R.find("bench"), r_planks = R.find("planks"), r_secret = R.find("secret"),
              r_shed = R.find("shed");

    // The loader refuses what it promised to refuse (decision 2).
    {
        auto refuses = [&](const char* body, const char* what) {
            FILE* jf = std::fopen("build/craft_test_bad.json", "w");
            std::fprintf(jf, "%s", body);
            std::fclose(jf);
            RecipeTable bad;
            std::string err;
            check(!bad.load("build/craft_test_bad.json", T, err), std::string("refused: ") + what);
        };
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"nope\", \"cost\": [{\"item\": \"wood\"}]}]}",
                "an unknown output item");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"cost\": [{\"item\": \"nope\"}]}]}",
                "an unknown ingredient");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"wood\", \"cost\": [{\"item\": \"wood\"}]}]}",
                "a recipe that costs its own output");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"cost\": []}]}",
                "a recipe with no cost at all");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"piece\": \"p\", "
                "\"cost\": [{\"item\": \"wood\"}]}]}", "a recipe that makes both an item and a piece");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"cost\": [{\"item\": \"wood\"}]},"
                "{\"id\": \"x\", \"item\": \"spade\", \"cost\": [{\"item\": \"stone\"}]}]}", "one id twice");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"station\": \"nowhere\", "
                "\"cost\": [{\"item\": \"wood\"}]}]}", "a station no recipe builds");
    }

    Survival s;
    s.init(&T);
    s.set_recipes(&R);
    s.new_game(8.0f);

    // Discovery is a property of MATERIALS (decision 3).
    check(!s.known(r_mallet) && !s.known(r_spade), "knowing nothing at the start");
    check(s.held("knife") && !s.held("wood"), "the start item is held, nothing else is");
    check(s.journal().take_toasts().empty(), "a new game announces nothing");

    s.give(WOOD, 10);
    check(s.known(r_mallet), "holding wood teaches the mallet");
    check(!s.known(r_spade), "... and not the spade, which also wants stone");
    {
        const std::vector<JournalEntry> t = s.journal().take_toasts();
        check(t.size() == 1, "one toast for the group, however many it unlocked");
        check(t.size() == 1 && t[0].text.find("Mallet") != std::string::npos &&
                  t[0].text.find("Wood") != std::string::npos,
              t.empty() ? std::string("(no toast)") : "the toast names the material and the recipe: " + t[0].text);
    }
    // A hidden recipe is known and never announced.
    check(s.known(r_secret), "a hidden recipe is known like any other");
    {
        bool mentioned = false;
        for (const JournalEntry& e : s.journal().entries())
            if (e.subject == "secret" || e.text.find("Secret") != std::string::npos) mentioned = true;
        check(!mentioned, "... and is in neither the journal nor a toast");
    }

    s.give(STONE, 2);
    check(s.known(r_spade), "stone completes the spade");
    check(s.journal().take_toasts().size() == 1, "a second material, a second toast");

    // Crafting spends exactly the cost, and nothing else.
    const int wood_before = s.inventory().count_of(WOOD);
    check(s.craft(r_mallet) == CraftResult::Ok, "the mallet is made");
    check(s.inventory().count_of(WOOD) == wood_before - 3, "it spent exactly three wood");
    check(s.inventory().count_of(MALLET) == 1, "... and the mallet is in the bag");
    check(s.held("mallet"), "making a thing counts as holding it");
    {
        bool logged = false;
        for (const JournalEntry& e : s.journal().entries())
            if (e.cat == JournalCat::Craft && e.subject == "mallet") logged = true;
        check(logged, "the journal records what was made");
    }

    // A station recipe cannot be made with no station in reach, and can
    // with one. A build recipe is never crafted at all.
    check(s.can_craft(r_planks) == CraftResult::NoStation, "no bench, no planks");
    {
        std::vector<std::pair<std::string, int> > st;
        st.push_back(std::make_pair(std::string("bench"), 1));
        s.set_stations(st);
        check(s.can_craft(r_planks) == CraftResult::Ok, "a bench in reach, and the planks can be made");
        s.set_stations(std::vector<std::pair<std::string, int> >());
        check(s.can_craft(r_planks) == CraftResult::NoStation, "... and not once it is out of reach again");
    }
    check(s.can_craft(r_bench) == CraftResult::NeedsBuilding, "a piece is built, not crafted");

    // ... and the BUILD MENU asks the other question of the same row
    // (can_build): the same gates on the cost and the station, no room
    // check -- the output goes into the WORLD -- and neither question
    // ever answers the other's, which is what greys a tile correctly.
    check(s.can_build(r_bench) == CraftResult::Ok, "... and the build menu can build it");
    check(s.can_build(r_mallet) == CraftResult::NoRecipe, "an item cannot be built");
    check(s.can_build(r_shed) == CraftResult::NoStation, "no bench, no shed");
    {
        std::vector<std::pair<std::string, int> > st;
        st.push_back(std::make_pair(std::string("bench"), 1));
        s.set_stations(st);
        check(s.can_build(r_shed) == CraftResult::Ok, "a bench in reach, and the shed can go up");
        const int wood = s.inventory().count_of(WOOD);
        check(s.take_for_build(r_shed) == CraftResult::Ok, "taking its cost for a placement");
        check(s.inventory().count_of(WOOD) == wood - 2, "... spent exactly two wood");
        check(!s.held("shed"), "... and put nothing in the bag: a piece goes into the WORLD");
        s.refund(r_shed);
        check(s.inventory().count_of(WOOD) == wood, "... and taking it back down refunds in full");
        s.set_stations(std::vector<std::pair<std::string, int> >());
    }
    {
        const int wood = s.inventory().count_of(WOOD);
        s.inventory().remove(WOOD, wood);
        check(s.can_build(r_bench) == CraftResult::Missing, "no wood, no bench");
        check(s.take_for_build(r_bench) == CraftResult::Missing, "... and the hammer is refused too");
        check(s.inventory().count_of(WOOD) == 0, "... having spent nothing");
        s.give(WOOD, wood);
    }

    // Not enough, and nothing moves.
    {
        const int wood = s.inventory().count_of(WOOD), stone = s.inventory().count_of(STONE);
        s.inventory().remove(WOOD, wood);      // spend it all
        check(s.craft(r_mallet) == CraftResult::Missing, "no wood, no mallet");
        check(s.inventory().count_of(STONE) == stone, "a refused craft spends nothing");
        check(s.known(r_mallet), "... and the recipe is still known with the bag empty");
        s.give(WOOD, wood);
    }

    // A save's round trip: the held set and the journal, and the known list
    // DERIVED from the first rather than stored.
    const size_t entries = s.journal().size();
    {
        std::string e2;
        check(s.save(kSave, e2), "the player saves " + e2);
        Survival r2;
        r2.init(&T);
        r2.set_recipes(&R);
        r2.new_game(8.0f);
        check(r2.load(kSave, e2), "... and loads back " + e2);
        check(r2.held("wood") && r2.held("stone") && r2.held("mallet"), "the held set came back");
        check(r2.known(r_mallet) && r2.known(r_spade), "the recipes are known again");
        check(r2.journal().size() == entries, "the journal came back whole");
        check(r2.journal().take_toasts().empty(), "... and reading a save raises no toasts");
    }

    // The point of deriving: a recipe added to the table LATER is known in
    // a save written before it existed.
    {
        write_recipes(true);
        RecipeTable R2;
        std::string e2;
        check(R2.load(kRecipes, T, e2), "a table with one more recipe loads " + e2);
        Survival r3;
        r3.init(&T);
        r3.set_recipes(&R2);
        r3.new_game(8.0f);
        check(r3.load(kSave, e2), "the OLD save loads against it " + e2);
        const int r_late = R2.find("late");
        check(r3.known(r_late), "a recipe added after the save was written is known retroactively");
        check(r3.journal().take_toasts().empty(), "... silently, with no toast storm on load");
        write_recipes(false);
    }

    // --- B. the shipping tables ------------------------------------------
    std::fprintf(f, "\nB. game/data/items.json and game/data/recipes.json\n");
    {
        ItemTable SI;
        RecipeTable SR;
        std::string err;
        const bool items_ok = SI.load("game/data/items.json", err);
        check(items_ok, "the shipping item table loads " + err);
        const bool rec_ok = items_ok && SR.load("game/data/recipes.json", SI, err);
        check(rec_ok, "the shipping recipe table loads " + err);
        if (rec_ok) {
            Survival sp;
            sp.init(&SI);
            sp.set_recipes(&SR);
            sp.new_game(14.0f);
            const int r_hammer = SR.find("hammer"), r_club = SR.find("club");
            check(r_hammer >= 0 && r_club >= 0, "the hammer and the club are in the table");
            check(!sp.known(r_hammer), "a new game does not know the hammer yet");
            check(sp.hand() == ToolUse::None, "and starts with empty hands");
            const int w = SI.find("wood");
            sp.give(w, 8);
            check(sp.known(r_hammer) && sp.known(r_club), "picking up wood teaches the hammer and the club");
            const std::vector<JournalEntry> t = sp.journal().take_toasts();
            check(t.size() == 1, "one toast for both");
            check(sp.craft(r_hammer) == CraftResult::Ok, "the hammer is made from the hands");
            check(sp.craft(r_club) == CraftResult::Ok, "and the club, from what is left");
            check(sp.inventory().count_of(w) == 1, "8 wood less 3 and 4 leaves 1");
            // The jackhammer is granted, never learned: it is in `start`
            // and in no recipe, so nothing announces it.
            check(SR.find("jackhammer") < 0, "the jackhammer is granted, not a recipe");
            const int jh = SI.find("jackhammer");
            check(jh >= 0 && SI[jh].use == ToolUse::Dig, "... and it is a digging tool");
            // Equipping it is what moves digging off the mouse button.
            int slot = -1;
            for (int i = 0; i < Inventory::kSlots; ++i)
                if (!sp.inventory().at(i).empty() && sp.inventory().at(i).item == jh) slot = i;
            check(slot >= 0, "the jackhammer is in the start inventory");
            if (slot >= 0) {
                sp.use_slot(slot);
                check(sp.hand() == ToolUse::Dig, "equipped, the hands dig");
            }
            const int axe = SI.find("axe");
            check(axe >= 0 && engine::player::swings(SI[axe].use), "the axe swings");
            const int club = SI.find("club");
            check(club >= 0 && engine::player::swings(SI[club].use), "so does the club");
            check(jh >= 0 && !engine::player::swings(SI[jh].use), "the jackhammer does not");
        }
    }

    std::fprintf(f, "\n%d failure%s\n", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

int run_survival_test(HWND hwnd) {
    using namespace engine::player;
    std::remove("build/survival_test.txt");
    FILE* f = std::fopen("build/survival_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    auto num = [](const char* fmt, double a, double b = 0.0, double c = 0.0) {
        char buf[200];
        std::snprintf(buf, sizeof buf, fmt, a, b, c);
        return std::string(buf);
    };
    auto close_to = [](double a, double b, double tol) { return std::fabs(a - b) <= tol; };

    // --- A. the rules -----------------------------------------------------
    std::fprintf(f, "A. the rules, on build/survival_test_items.json\n");
    {
        FILE* jf = std::fopen("build/survival_test_items.json", "w");
        std::fprintf(jf, "{\"player\": {\"base_health\": 25, \"base_stamina\": 50, \"regen_interval_s\": 10, "
                         "\"stamina_regen\": 6, \"stamina_regen_delay_s\": 1, \"sprint_drain\": 10, \"swim_drain\": 6, "
                         "\"jump_cost\": 10, \"drown_damage\": 5, \"fall_safe_m\": 4, \"fall_lethal_m\": 20, "
                         "\"fall_max_damage\": 100, \"food_slots\": 3, \"food_decay_power\": 0.3, \"food_refresh_at\": 0.5},\n"
                         " \"clock\": {\"day_length_min\": 30},\n"
                         " \"start\": [{\"item\": \"axe\", \"slot\": 0}],\n"
                         " \"items\": [\n"
                         "  {\"id\": \"a\", \"name\": \"A\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 10, \"stamina\": 20, \"regen\": 2, \"duration_s\": 100}},\n"
                         "  {\"id\": \"b\", \"name\": \"B\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 20, \"stamina\": 10, \"regen\": 1, \"duration_s\": 200}},\n"
                         "  {\"id\": \"c\", \"name\": \"C\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 5, \"stamina\": 5, \"regen\": 1, \"duration_s\": 50}},\n"
                         "  {\"id\": \"d\", \"name\": \"D\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 8, \"stamina\": 8, \"regen\": 1, \"duration_s\": 100}},\n"
                         "  {\"id\": \"axe\", \"name\": \"Axe\", \"kind\": \"tool\", \"use\": \"axe\"}\n"
                         " ]}\n");
        std::fclose(jf);
        ItemTable T;
        std::string err;
        const bool loaded = T.load("build/survival_test_items.json", err);
        check(loaded, "test table loads " + err);
        if (!loaded) { std::fclose(f); return 1; }
        const int A = T.find("a"), B = T.find("b"), C = T.find("c"), D = T.find("d"), AXE = T.find("axe");
        Survival s;
        s.init(&T);
        s.new_game(8.0f);
        Motion idle;
        auto run = [&](float secs, const Motion& m) {
            for (float t = 0.0f; t < secs - 1e-4f; t += 0.1f) s.update((std::min)(0.1f, secs - t), m);
        };
        check(s.health() == 25.0f && s.max_health() == 25.0f && s.stamina() == 50.0f, "a new game: 25 health, 50 stamina");
        check(s.inventory().at(0).item == AXE, "the axe starts in slot 1");
        check(s.day() == 1 && close_to(s.hour(), 8.0, 1e-3), "day 1, 08:00");
        s.give(A, 3);
        check(s.inventory().at(1).item == A && s.inventory().at(1).count == 3, "three A land in slot 2 (the first free)");
        s.use_slot(1);
        check(s.foods().size() == 1 && close_to(s.max_health(), 35, 1e-3) && close_to(s.health(), 35, 1e-3) &&
              close_to(s.stamina(), 70, 1e-3) && s.inventory().at(1).count == 2,
              num("eating A: max health %.1f (35), stamina %.1f (70), two left", s.max_health(), s.stamina()));
        s.use_slot(1);
        check(s.foods().size() == 1 && s.inventory().at(1).count == 2, "A again at full time: refused, none eaten");
        run(51.0f, idle);
        {
            const float v = s.food_value(s.foods()[0]);
            check(close_to(v, std::pow(0.49, 0.3), 2e-3) && close_to(s.max_health(), 25 + 10 * v, 1e-3),
                  num("51 s of 100: value %.3f ((0.49)^0.3 = %.3f), max health %.2f", v, std::pow(0.49, 0.3), s.max_health()));
            check(close_to(s.day(), 1, 0) && close_to(s.hour(), 8.0 + 51.0 * 48.0 / 3600.0, 1e-3),
                  num("the clock ran 48x: %.4f h (%.4f)", s.hour(), 8.0 + 51.0 * 48.0 / 3600.0));
        }
        s.use_slot(1);
        check(s.foods().size() == 1 && close_to(s.food_share(s.foods()[0]), 1.0, 1e-4) && s.inventory().at(1).count == 1,
              "A again under half its time: refreshed");
        s.give(B, 2);
        s.give(C, 2);
        s.give(D, 2);
        s.eat(B);
        s.use_slot(s.inventory().at(3).item == C ? 3 : 4);
        check(s.foods().size() == 3, num("A, B, C eaten: %.0f foods", double(s.foods().size())));
        check(s.eat(D) == EatResult::TooFull, "D with three foods all over half: too full");
        run(30.0f, idle);
        {
            const EatResult r = s.eat(D);
            bool has_c = false, has_d = false;
            for (const ActiveFood& a : s.foods()) { has_c |= a.item == C; has_d |= a.item == D; }
            check(r == EatResult::Replaced && !has_c && has_d && s.foods().size() == 3,
                  "30 s on, C is under half: D replaces it");
        }
        run(101.0f, idle);
        check(s.foods().size() == 1 && s.foods()[0].item == B, num("101 s later A and D have worn off, B is left (%.0f foods)", double(s.foods().size())));
        bool wore = false;
        for (const std::string& m : s.take_messages()) wore |= m.find("wore off") != std::string::npos;
        check(wore, "a food wearing off says so");
        {
            s.damage(15.0f);
            const float h0 = s.health();
            run(10.0f, idle);
            check(close_to(s.health() - h0, 1.0, 1e-3), num("10 s with B: +%.2f health (B's regen 1)", s.health() - h0));
        }
        {
            run(5.0f, idle);
            const float st0 = s.max_stamina();
            check(close_to(s.stamina(), st0, 1e-3), "stamina fills to its max at rest");
            s.spend(10.0f);
            const float a = s.stamina();
            run(0.5f, idle);
            const float b = s.stamina();
            run(1.0f, idle);
            check(close_to(b, a, 1e-4) && s.stamina() > b + 2.0f,
                  num("after a spend: %.2f held for the delay, then %.2f", b, s.stamina()));
            Motion sprint;
            sprint.body = true; sprint.moving = true; sprint.sprinting = true; sprint.grounded = true;
            const float c = s.stamina();
            run(1.0f, sprint);
            check(close_to(c - s.stamina(), 10.0, 0.05), num("a second of sprint: -%.2f (10)", c - s.stamina()));
            run(20.0f, sprint);
            check(s.stamina() == 0.0f && !s.can_sprint() && !s.spend(10.0f), "sprinted out: 0, no sprint, no jump");
            Motion swim;
            swim.body = true; swim.moving = true; swim.swimming = true; swim.in_water = true;
            const float h0 = s.health();
            run(2.0f, swim);
            // One regeneration tick (B's +1) can fall inside the two seconds.
            const float lost = h0 - s.health();
            check((close_to(lost, 10.0, 0.05) || close_to(lost, 9.0, 0.05)) && s.stamina() == 0.0f,
                  num("2 s swimming with none: -%.2f health (drowning, 5 a second, less a regen tick)", lost));
        }
        {
            run(30.0f, idle);
            auto fall = [&](float from, bool water) {
                Motion g;
                g.body = true; g.grounded = true; g.feet_y = 0.0f;
                s.update(0.016f, g);
                Motion a = g;
                a.grounded = false;
                for (int k = 0; k <= 10; ++k) { a.feet_y = from * float(k) / 10.0f; s.update(0.016f, a); }
                for (int k = 10; k >= 1; --k) { a.feet_y = from * float(k) / 10.0f; s.update(0.016f, a); }
                g.in_water = water;
                g.grounded = !water;
                s.update(0.016f, g);
            };
            const float h0 = s.health();
            fall(7.0f, false);
            check(close_to(s.last_fall(), 7.0, 0.2) && close_to(s.last_fall_damage(), 18.75, 1.5) &&
                      close_to(h0 - s.health(), s.last_fall_damage(), 0.2) && !s.dead(),
                  num("a 7 m fall: %.1f m, %.1f damage (18.75), health %.1f", s.last_fall(), s.last_fall_damage(), s.health()));
            const float h1 = s.health();
            fall(15.0f, true);
            check(close_to(s.health(), h1, 0.2), "15 m into water: no damage");
            fall(30.0f, false);
            check(s.dead(), "30 m onto ground: dead");
            s.respawn();
            check(!s.dead() && s.health() == 25.0f && s.foods().empty(), "respawned: 25 health, no food");
        }
        {
            s.use_slot(0);
            check(s.hand() == ToolUse::Axe && s.equipped() == 0, "slot 1: the axe in hand");
            s.move_slot(0, 12);
            check(s.equipped() == 12 && s.hand() == ToolUse::Axe, "moving it keeps it in hand");
            s.use_slot(12);
            check(s.hand() == ToolUse::None, "using it again puts it away");
            Inventory& inv = s.inventory();
            const int had = inv.count_of(A);
            const int left = s.give(A, 120);
            check(left == 0 && inv.count_of(A) == had + 120, num("120 more A fit in stacks of 50 (%.0f left over, %.0f had)", left, had));
            int stacks = 0;
            for (int i = 0; i < Inventory::kSlots; ++i) stacks += inv.at(i).item == A ? 1 : 0;
            check(stacks == 3, num("as three stacks (%.0f)", stacks));
            int full = -1, empty = -1;
            for (int i = 0; i < Inventory::kSlots; ++i) {
                if (full < 0 && inv.at(i).item == A && inv.at(i).count == 50) full = i;
                if (empty < 0 && inv.at(i).empty()) empty = i;
            }
            s.split_slot(full, empty);
            check(inv.at(full).count == 25 && inv.at(empty).count == 25, "splitting 50: 25 and 25");
        }
        {
            s.eat(B);
            s.give(D, 3);
            std::string e2;
            const bool saved = s.save("build/survival_test_player.txt", e2);
            Survival r;
            r.init(&T);
            r.new_game(0.0f);
            const bool loaded2 = r.load("build/survival_test_player.txt", e2);
            bool same = saved && loaded2 && close_to(r.health(), s.health(), 1e-3) && close_to(r.stamina(), s.stamina(), 1e-3) &&
                        r.foods().size() == s.foods().size() && close_to(r.game_seconds(), s.game_seconds(), 1e-2);
            for (int i = 0; i < Inventory::kSlots && same; ++i)
                same = r.inventory().at(i).item == s.inventory().at(i).item && r.inventory().at(i).count == s.inventory().at(i).count;
            check(same, "a player save loads back as it was " + e2);
        }
    }

    // --- A2. stealth and perception (ADR-007) ---------------------------------
    // The default tuning (stealth.h), not items.json's, so retuning the data
    // moves nothing here; and the mimic's numbers from the ADR.
    std::fprintf(f, "\nA2. the player as heard and seen, against the mimic (range 20 m, 34 dB; 50 m, 45 deg)\n");
    {
        namespace pc = engine::perception;
        using engine::player::Stealth;
        using engine::player::StealthInput;
        Stealth st;
        const float kHear = 20.0f, kThr = 34.0f, kView = 50.0f, kCone = 45.0f;
        check(st.gait_level(0.0f, false, false, false) <= pc::kSilent, "standing still is silent");
        check(close_to(st.gait_level(1.4f, true, false, false), 35, 1e-3) &&
                  close_to(st.gait_level(1.4f, false, false, false), 50, 1e-3) &&
                  close_to(st.gait_level(5.0f, false, false, false), 60, 1e-3) &&
                  close_to(st.gait_level(8.0f, false, false, false), 70, 1e-3),
              "gaits: crouch walk 35, walk 50, jog 60, sprint 70 dB");
        check(close_to(st.gait_level(1.4f, false, false, true), 54, 1e-3) &&
                  close_to(st.gait_level(2.0f, false, true, false), 55, 1e-3) &&
                  close_to(st.gait_level(0.0f, false, true, false), 40, 1e-3),
              "wading walk 54, swimming 55, treading water 40 dB");
        // Hearing: inverse square against the threshold, inside the range.
        check(pc::hears(60, 19.9f, kHear, kThr) && !pc::hears(60, 20.5f, kHear, kThr),
              num("a jog is heard to the range's edge: %.1f m", pc::hear_distance(60, kHear, kThr)));
        check(pc::hears(50, 6.0f, kHear, kThr) && !pc::hears(50, 6.6f, kHear, kThr),
              num("a walk is heard to %.2f m (6.31)", pc::hear_distance(50, kHear, kThr)));
        check(pc::hears(35, 1.0f, kHear, kThr) && !pc::hears(35, 1.3f, kHear, kThr),
              num("a crouch walk is heard to %.2f m (1.12)", pc::hear_distance(35, kHear, kThr)));
        check(pc::hears(82, 20.0f, kHear, kThr) && !pc::hears(82, 21.0f, kHear, kThr) && !pc::hears(82, 5.0f, 0.0f, kThr),
              "the axe is heard to the range and no further; a deaf creature hears nothing");
        // Spikes and their decay; no footsteps in the air.
        {
            StealthInput in;
            in.body = true;
            in.grounded = true;
            in.jumped = true;
            st.update(1.0f / 60.0f, in);
            const float j = st.level_db();
            in.jumped = false;
            for (int i = 0; i < 60; ++i) st.update(1.0f / 60.0f, in);
            const float later = st.level_db();
            check(close_to(j, 62, 1e-3) && close_to(later, 32, 0.6),
                  num("a jump 62 dB, a second later %.1f (decays 30 dB/s)", later));
            in.landed_m = 5.0f;
            st.update(1.0f / 60.0f, in);
            check(close_to(st.level_db(), 74, 1e-3), num("landing after 5 m: %.1f dB (64 + 2/m)", st.level_db()));
            for (int i = 0; i < 240; ++i) st.update(1.0f / 60.0f, StealthInput());
            in = StealthInput();
            in.body = true;
            in.grounded = false;
            in.speed = 5.0f;
            st.update(1.0f / 60.0f, in);
            check(st.level_db() <= pc::kSilent, "a jog's footsteps stop in the air");
            in.grounded = true;
            in.swung = true;
            st.update(1.0f / 60.0f, in);
            check(close_to(st.level_db(), 82, 1e-3), "a swing of the axe: 82 dB over a jog's 60");
        }
        // Sight.
        check(close_to(st.gait_visibility(0, true, false), 0.35, 1e-4) &&
                  close_to(st.gait_visibility(1.4f, true, false), 0.50, 1e-4) &&
                  close_to(st.gait_visibility(1.4f, false, false), 0.85, 1e-4) &&
                  close_to(st.gait_visibility(8.0f, false, false), 1.0, 1e-4),
              "visibility: crouched 0.35 / 0.5, walking 0.85, sprinting 1");
        const pc::LightCurve lc;
        const float l10 = pc::light_factor(10.0f, 1.0f, lc), l60 = pc::light_factor(60.0f, 1.0f, lc);
        const float lmoon = pc::light_factor(0.19f, 1.0f, lc), lnv = pc::light_factor(0.19f, 100.0f, lc);
        check(pc::light_factor(1e5f, 1.0f, lc) == 1.0f && pc::light_factor(400.0f, 1.0f, lc) == 1.0f &&
                  close_to(l10, 0.59, 0.01) && close_to(l60, 0.79, 0.01) && close_to(lmoon, 0.15, 0.01) &&
                  pc::light_factor(0.001f, 1.0f, lc) == lc.floor,
              num("light: day 1, 10 lx %.2f, torch 60 lx %.2f, moon %.2f, cave the floor", l10, l60, lmoon));
        check(lnv > 0.6f, num("night vision (gain 100) by moonlight: %.2f", lnv));
        const float eye[3] = {0, 1.6f, 0}, fwd[3] = {0, 0, 1};
        auto at = [&](float deg, float d, float out[3]) {
            const float r = deg * 0.017453293f;
            out[0] = std::sin(r) * d; out[1] = 1.2f; out[2] = std::cos(r) * d;
        };
        float p20[3], p25[3], pb[3], p42[3], p43[3];
        at(20, 30, p20); at(25, 30, p25); at(180, 5, pb); at(0, 42, p42); at(0, 43, p43);
        check(pc::sees(eye, fwd, p20, kView, kCone, 1, 1, true) && !pc::sees(eye, fwd, p25, kView, kCone, 1, 1, true) &&
                  !pc::sees(eye, fwd, pb, kView, kCone, 1, 1, true),
              "the 45 degree cone: 20 off seen, 25 off and behind not");
        check(pc::sees(eye, fwd, p42, kView, kCone, 0.85f, 1, true) && !pc::sees(eye, fwd, p43, kView, kCone, 0.85f, 1, true) &&
                  !pc::sees(eye, fwd, p20, kView, kCone, 1, 1, false),
              "a walker by day is seen to 42.5 m; a blocked ray sees nothing");
        check(close_to(pc::sight_range(kView, 0.5f, 1), 25, 1e-3) && close_to(pc::sight_range(kView, 1, lmoon), 7.5, 0.5),
              num("a crouched walker by day: 25 m; a sprinter by moonlight: %.1f m", pc::sight_range(kView, 1, lmoon)));
    }

    // --- B. the world's forage ---------------------------------------------
    std::fprintf(f, "\nB. forage round the spawn (seed %llu)\n", static_cast<unsigned long long>(engine::WorldGpu::world_seed));
    engine::Forage& fo = g_renderer.forage();
    bool have_plant = false;
    worldgen::ForageInstance plant = {};
    double t0 = 14.0 * 3600.0;
    {
        check(g_surv_ok, "game/data/items.json loads");
        check(fo.ready() && fo.species_count() > 0, num("forage species: %.0f", fo.species_count()));
        fo.update(g_spawn.x, g_spawn.z, true);
        const std::vector<worldgen::ForageInstance>& ps = fo.plants();
        std::vector<uint32_t> patches;
        int within = 0;
        for (const worldgen::ForageInstance& p : ps) {
            const float dx = p.x - g_spawn.x, dz = p.z - g_spawn.z;
            if (dx * dx + dz * dz > 150.0f * 150.0f) continue;
            ++within;
            const uint32_t cell = p.id & ~(3u << 26);
            if (std::find(patches.begin(), patches.end(), cell) == patches.end()) patches.push_back(cell);
        }
        std::fprintf(f, "      %zu tiles, %zu plants resident; within 150 m of spawn %d plants in %zu patches\n",
                     fo.tiles(), ps.size(), within, patches.size());
        check(within > 0, "some plants within 150 m of the spawn");
        const float sp[3] = {g_spawn.x, g_spawn.ground, g_spawn.z};
        have_plant = fo.nearest(sp, true, t0, plant);
        if (have_plant) {
            const float dx = plant.x - g_spawn.x, dz = plant.z - g_spawn.z;
            std::fprintf(f, "      nearest: %08x (%s, plant %u of its patch) at (%.2f, %.2f, %.2f), %.0f m from spawn\n",
                         plant.id, fo.species(plant.species).name.c_str(), unsigned(plant.plant), plant.x, plant.y, plant.z,
                         std::sqrt(dx * dx + dz * dz));
            const float ge = g_renderer.edited_density(plant.x, plant.y + 0.05f, plant.z);
            const float gr = g_renderer.edited_density(plant.x, plant.y - 0.05f, plant.z);
            check(ge <= 0.0f && gr > 0.0f, num("it stands on the ground (density %.3f over, %.3f under)", ge, gr));
        }
        check(have_plant, "a ripe plant to test with");
    }
    if (have_plant) {
        const engine::Forage::Species& sp = fo.species(plant.species);
        const double regrow = double(sp.regrow_days) * 86400.0;
        const int n = fo.pick(plant.id, t0);
        check(n >= sp.yield_min && n <= sp.yield_max, num("picked: %.0f (%.0f to %.0f)", n, sp.yield_min, sp.yield_max));
        check(fo.pick(plant.id, t0) == 0 && !fo.ripe(plant.id, t0), "picked again at once: nothing");
        check(!fo.ripe(plant.id, t0 + regrow - 60.0) && fo.ripe(plant.id, t0 + regrow),
              num("bears again after %.1f game days (%.0f real minutes), not a minute before", sp.regrow_days,
                  regrow / 48.0 / 60.0));
        std::string err;
        const uint64_t fid = g_renderer.world().field_id();
        const bool saved = fo.save("build/survival_test_forage.bin", fid, err);
        fo.forget_picks();
        const bool back = fo.ripe(plant.id, t0);
        const bool loaded = fo.load("build/survival_test_forage.bin", fid, err);
        check(saved && back && loaded && !fo.ripe(plant.id, t0), "picks save and load " + err);
        check(!fo.load("build/survival_test_forage.bin", fid ^ 1ull, err), "another world's picks are refused");
        fo.forget_picks();
    }

    // --- C. stills ------------------------------------------------------------
    std::fprintf(f, "\nC. stills\n");
    if (have_plant) {
        // 2.2 m from the plant, its eye 1.3 m over the plant's foot, looking at it.
        const float dir[2] = {0.6f, 0.8f};
        g_camera.x = plant.x - dir[0] * 2.2f;
        g_camera.z = plant.z - dir[1] * 2.2f;
        g_camera.y = plant.y + 1.3f;
        g_camera.yaw = std::atan2(dir[0], dir[1]);
        g_camera.pitch = -std::atan2(1.15f, 2.2f);
        g_renderer.set_game_time(t0);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        std::string err;
        bool ok = g_renderer.capture(v, "build/forage_ripe.bmp", err);
        std::fprintf(f, "      --cam %.2f %.2f %.2f %.4f %.4f   %zu plants drawn\n", g_camera.x, g_camera.y, g_camera.z,
                     g_camera.yaw, g_camera.pitch, fo.drawn());
        fo.pick(plant.id, t0);
        if (ok) ok = g_renderer.capture(v, "build/forage_picked.bmp", err);
        check(ok, "build/forage_ripe.bmp and build/forage_picked.bmp " + err);
        fo.forget_picks();
    }
    if (g_surv_ok) {
        // The HUD over the world: two foods eaten, a few things carried.
        g_surv.new_game(16.5f);
        const int straw = g_items.find("strawberry"), mush = g_items.find("glow_mushroom");
        if (straw >= 0) { g_surv.give(straw, 7); g_surv.eat(straw); }
        if (mush >= 0) { g_surv.give(mush, 3); g_surv.eat(mush); }
        g_surv.use_slot(0);
        g_surv.spend(25.0f);
        g_surv.take_messages();
        hud_say("+3 Strawberries");
        hud_say("Ate strawberries");
        g_prompt = "[E] Pick strawberries";
        g_walk = true;
        // Crouch-walking, in the light where the camera is: the stealth meter.
        g_crouch = true;
        {
            engine::player::StealthInput si;
            si.body = true;
            si.crouching = true;
            si.speed = 1.4f;
            si.grounded = true;
            const float at[3] = {g_camera.x, g_camera.y, g_camera.z};
            si.lux = g_renderer.illuminance_at(at);
            g_stealth.update(1.0f / 60.0f, si);
            std::fprintf(f, "      stealth in the HUD still: %.0f dB, visibility %.2f, %.0f lux, light %.2f\n",
                         g_stealth.level_db(), g_stealth.visibility(), g_stealth.lux(), g_stealth.light());
        }
        g_display.forced = true;
        setup_ui(hwnd);
        std::string err;
        if (g_ui.ready()) {
            g_ui.run("");
            for (int k = 0; k < 4; ++k) g_ui.update(0.25f);
            g_renderer.set_capture_overlay(true);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            bool ok = g_renderer.capture(v, "build/survival_hud.bmp", err);
            g_ui.run("inventory.open()");
            for (int k = 0; k < 4; ++k) g_ui.update(0.25f);
            if (ok) ok = g_renderer.capture(v, "build/survival_inventory.bmp", err);
            check(ok, "build/survival_hud.bmp and build/survival_inventory.bmp " + err);
            g_renderer.flush();
            g_renderer.set_overlay(nullptr);
            g_ui.shutdown();
        } else {
            check(false, "the UI came up for the HUD stills (build/ui_log.txt)");
        }
    }
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILED" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

}  // namespace

// --sea-report: what the weather's sea actually produces, measured on the C++
// side of the SAME function the shader draws. The thing that matters is not
// that waves exist but that the wind maps onto a usable range of weather, and
// that depth tames them -- and the spectrum in weather.cpp is not evidence of
// either, only the numbers it produces are.
//
// The assertion worth making is the one you would never catch by looking: the
// MEAN surface height must stay at sea level whatever the weather. A Gerstner
// sum has zero mean by construction, so a non-zero mean here means an amplitude
// or a steepness term has acquired a bias -- the sea would silently rise or
// fall with the weather, flooding or draining coastlines, and no screenshot of
// a rough sea would look wrong.
namespace {
struct SeaStats { double hi, lo, mean, slope, miss, naive; };

SeaStats measure_sea(const WwSea& sea, float depth, bool invert) {
    const int N = 160;          // sample grid a side
    const float span = 420.0f;  // metres, several of the longest wavelength
    SeaStats r = {-1e30, 1e30, 0.0, 0.0, 0.0, 0.0};
    double sum = 0.0;
    int n = 0;
    // Two times, because a single snapshot of a travelling wave can miss
    // the crest entirely and report a calm sea.
    for (int ti = 0; ti < 2; ++ti) {
        const float t = ti == 0 ? 0.0f : 7.3f;
        for (int j = 0; j < N; ++j) {
            for (int i = 0; i < N; ++i) {
                const float x = -span * 0.5f + span * float(i) / float(N - 1);
                const float z = -span * 0.5f + span * float(j) / float(N - 1);
                ww_float3 nrm;
                const ww_float3 p = ww_surface(x, z, t, sea, depth, 1.0f, 0.0f, nrm);
                if (p.y < r.lo) r.lo = p.y;
                if (p.y > r.hi) r.hi = p.y;
                sum += p.y;
                ++n;
                // ny is cos of the angle from vertical; smaller means steeper.
                const double sl = nrm.y > 1e-6f ? (1.0 / nrm.y) : 1e6;
                if (sl > r.slope) r.slope = sl;
                // The waterline physics asks for: the surface ABOVE (x, z),
                // not the water that started there. Every fourth sample is
                // plenty to find the worst case.
                if (invert && (i & 3) == 0 && (j & 3) == 0) {
                    const ww_float2 rp = ww_rest_point(x, z, t, sea, depth, 0.0f);
                    ww_float3 n2;
                    const ww_float3 q = ww_surface(rp.x, rp.y, t, sea, depth, 1.0f, 0.0f, n2);
                    const double mx = double(q.x) - x, mz = double(q.z) - z;
                    const double miss = std::sqrt(mx * mx + mz * mz);
                    if (miss > r.miss) r.miss = miss;
                    const double naive = std::fabs(double(p.y) - double(q.y));
                    if (naive > r.naive) r.naive = naive;
                }
            }
        }
    }
    r.mean = n ? sum / n : 0.0;
    return r;
}
}  // namespace

static int run_sea_report(const char* path) {
    FILE* f = std::fopen(path, "w");
    if (!f) return 1;
    engine::Weather weather;
    std::string err;
    if (!weather.load("worldgen/data/archetypes.json", err)) {
        std::fprintf(f, "%s\n", err.c_str());
        std::fclose(f);
        return 1;
    }
    weather.set_seed(1);
    weather.set_heading(0.6f);

    std::fprintf(f, "The sea surface, measured from engine/render/water_wave.h -- the same\n");
    std::fprintf(f, "text the shader compiles -- raised by engine/render/weather.cpp.\n");
    std::fprintf(f, "Heights are crest to trough over a 420 m patch at two times.\n\n");

    bool ok = true;
    double worst_mean = 0.0;
    auto check_mean = [&](const SeaStats& st) {
        const double am = std::fabs(st.mean);
        if (am > worst_mean) worst_mean = am;
        if (am > 0.05) ok = false;
    };

    // 1. The wind sea alone, deep water, steady wind (the sea fully answered).
    std::fprintf(f, "1. wind sea alone (no swell), deep water:\n");
    std::fprintf(f, "%-7s %8s %8s %9s %9s %9s %9s %9s\n", "wind", "storm", "Hs-m", "crest-m",
                 "trough-m", "height-m", "max-slope", "mean-m");
    const float winds[] = {0.5f, 2.0f, 3.5f, 6.0f, 10.0f, 15.0f, 20.0f, 24.0f};
    double inv_miss = 0.0;
    for (float u : winds) {
        weather.set_wind(u);
        weather.set_swell(0.0f);
        const engine::WeatherState w = weather.at(1000.0);
        const WwSea sea = weather.sea(w);
        const SeaStats st = measure_sea(sea, 1e4f, true);
        check_mean(st);
        if (st.miss > inv_miss) inv_miss = st.miss;
        double m0 = 0.0;
        for (int i = 0; i < WW_WAVES; ++i) m0 += 0.5 * double(sea.amp[i]) * sea.amp[i];
        std::fprintf(f, "%-7.1f %8.2f %8.2f %9.2f %9.2f %9.2f %9.2f %9.4f   (naive waterline error %.3f m)\n",
                     u, w.storm, 4.0 * std::sqrt(m0), st.hi, st.lo, st.hi - st.lo, st.slope, st.mean, st.naive);
    }

    // 2. The swell alone.
    std::fprintf(f, "\n2. swell alone (a calm wind), deep water:\n");
    std::fprintf(f, "%-7s %9s %9s\n", "Hs-m", "height-m", "max-slope");
    const float swells[] = {0.25f, 1.0f, 2.5f};
    for (float hs : swells) {
        weather.set_wind(0.5f);
        weather.set_swell(hs);
        const SeaStats st = measure_sea(weather.sea(weather.at(1000.0)), 1e4f, false);
        check_mean(st);
        std::fprintf(f, "%-7.2f %9.2f %9.2f\n", hs, st.hi - st.lo, st.slope);
    }

    // 3. Depth, at a near gale with its swell: the waves die towards the
    // shore, the long ones first, and nothing stands much taller than the
    // water is deep. The cap is on the significant height (WW_BREAK_HS x
    // depth); the biggest single wave of a random sea runs ~1.6-1.9 times
    // that, so the check is the tallest wave in the patch against 1.1 x
    // depth -- a wave that size is breaking, which is the point.
    std::fprintf(f, "\n3. depth, at 15 m/s wind with a 2 m swell:\n");
    std::fprintf(f, "%-8s %9s %9s %10s\n", "depth-m", "height-m", "limit-m", "verdict");
    weather.set_wind(15.0f);
    weather.set_swell(2.0f);
    const WwSea gale = weather.sea(weather.at(1000.0));
    const float depths[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f, 32.0f, 64.0f, 1e4f};
    double prev = 0.0;
    bool grows = true, held = true;
    for (float d : depths) {
        const SeaStats st = measure_sea(gale, d, d < 100.0f);
        check_mean(st);
        if (st.miss > inv_miss) inv_miss = st.miss;
        const double h = st.hi - st.lo;
        const double limit = 1.1 * d;
        const bool deep = d > 1000.0f;
        const bool in = deep || h <= limit + 0.01;
        if (!in) held = false;
        if (h + 0.01 < prev) grows = false;
        prev = h;
        std::fprintf(f, "%-8.2f %9.2f %9.2f %10s\n", deep ? 9999.0f : d, h,
                     deep ? 0.0 : limit, deep ? "deep" : (in ? "ok" : "TOO TALL"));
    }
    std::fprintf(f, "waves grow with depth up to deep water: %s\n", grows ? "PASS" : "FAIL");
    std::fprintf(f, "no wave taller than its water can hold: %s\n", held ? "PASS" : "FAIL");
    if (!grows || !held) ok = false;

    // 3b. Whitecaps: the trains' folding measure (ww_surface_with's Jacobian,
    // 1 on still water, 0 where a crest folds) against the share of the sea
    // that is whitecap at each wind, Monahan's fit W = 3.84e-6 U^3.41. The
    // J at that quantile is the threshold water.hlsl's foam is fitted to.
    std::fprintf(f, "\n3b. whitecaps: the trains' Jacobian J at the Monahan coverage, deep water, steady wind:\n");
    std::fprintf(f, "%-7s %10s %8s %8s %8s %12s\n", "wind", "Monahan-%", "J 1%", "J 5%", "J 20%", "J@Monahan");
    const float cap_winds[] = {4.0f, 6.0f, 8.0f, 10.0f, 12.0f, 15.0f, 18.0f, 20.0f, 24.0f};
    for (float u : cap_winds) {
        weather.set_wind(u);
        weather.set_swell(0.0f);
        const WwSea sea = weather.sea(weather.at(1000.0));
        const ww_float3 loc = ww_local(sea, 1e4f, 1.0f, 0.0f);
        std::vector<float> js;
        js.reserve(160 * 160 * 2);
        for (int ti = 0; ti < 2; ++ti) {
            const float t = ti == 0 ? 0.0f : 7.3f;
            for (int j = 0; j < 160; ++j) {
                for (int i = 0; i < 160; ++i) {
                    const float x = -210.0f + 420.0f * float(i) / 159.0f;
                    const float z = -210.0f + 420.0f * float(j) / 159.0f;
                    ww_float3 nrm;
                    float jac = 1.0f;
                    ww_surface_with(x, z, t, sea, 1e4f, 1.0f, 0.0f, loc.x, loc.y, nrm, jac);
                    js.push_back(jac);
                }
            }
        }
        std::sort(js.begin(), js.end());
        auto q = [&](double share) { return js[size_t((share < 0.999 ? share : 0.999) * double(js.size() - 1))]; };
        const double w0 = 3.84e-6 * std::pow(double(u), 3.41), w = w0 < 0.3 ? w0 : 0.3;
        std::fprintf(f, "%-7.1f %10.2f %8.3f %8.3f %8.3f %12.3f\n", u, 100.0 * w, q(0.01), q(0.05), q(0.20), q(w));
    }

    // 4. The automatic weather over six hours of four seeds: how often each wind.
    std::fprintf(f, "\n4. automatic weather, seeds 1-4, six hours each sampled every 10 s:\n");
    weather.set_auto();
    int bins[6] = {0, 0, 0, 0, 0, 0};
    const char* names[6] = {"calm <2", "light 2-5", "moderate 5-8", "fresh 8-14", "strong 14-18", "gale 18+"};
    double worst_swell = 0.0;
    const int per_seed = 2160, samples = 4 * per_seed;
    for (int k = 0; k < samples; ++k) {
        if (k % per_seed == 0) weather.set_seed(uint32_t(1 + k / per_seed));
        const engine::WeatherState w = weather.at(double(k % per_seed) * 10.0);
        const float u = w.wind_speed;
        bins[u < 2 ? 0 : u < 5 ? 1 : u < 8 ? 2 : u < 14 ? 3 : u < 18 ? 4 : 5]++;
        if (w.swell_hs > worst_swell) worst_swell = w.swell_hs;
    }
    for (int b = 0; b < 6; ++b) std::fprintf(f, "  %-13s %5.1f%%\n", names[b], 100.0 * bins[b] / samples);
    std::fprintf(f, "  biggest swell %.2f m\n", worst_swell);

    std::fprintf(f, "\nmean surface height must stay at sea level: worst |mean| %.4f m -> %s\n",
                 worst_mean, worst_mean <= 0.05 ? "PASS" : "FAIL (the sea rises with the weather)");
    const bool inv_ok = inv_miss <= 0.001;
    std::fprintf(f, "waterline inversion (%d Newton steps) lands within 1 mm of the asked point: "
                    "worst %.6f m -> %s\n", WW_INVERT_STEPS, inv_miss, inv_ok ? "PASS" : "FAIL (raise WW_INVERT_STEPS)");
    if (!inv_ok) ok = false;
    std::fprintf(f, "\nmax-slope is 1/n.y, so 1.00 is flat and the Gerstner limit is\n");
    std::fprintf(f, "where crests come to a point. Steepness rises with the storm\n");
    std::fprintf(f, "on purpose -- sharpening crests is most of what makes a\n");
    std::fprintf(f, "storm read as one rather than as calm water scaled up.\n");
    std::fclose(f);
    return ok ? 0 : 1;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR cmdline, int show) {
    // --snapshot <dir> (F8 writes them): the snapshot's own flags -- camera,
    // time, weather, exposure, torch -- appended to this command line, so
    // every mode reads them as if typed, and anything typed first wins.
    static std::string full_cmdline;
    full_cmdline = cmdline ? cmdline : "";
    {
        const size_t at = full_cmdline.find("--snapshot ");
        if (at != std::string::npos) {
            size_t p = full_cmdline.find_first_not_of(" \t", at + 11);
            size_t e;
            if (p != std::string::npos && full_cmdline[p] == '"') {
                e = full_cmdline.find('"', p + 1);
                ++p;
            } else {
                e = full_cmdline.find_first_of(" \t", p);
            }
            g_snapshot_dir = full_cmdline.substr(p, e == std::string::npos ? std::string::npos : e - p);
            if (FILE* f = std::fopen((g_snapshot_dir + "/snapshot.txt").c_str(), "r")) {
                char line[2048];
                while (std::fgets(line, sizeof line, f)) {
                    if (std::strncmp(line, "args:", 5) != 0) continue;
                    std::string a = line + 5;
                    while (!a.empty() && (a.back() == '\n' || a.back() == '\r')) a.pop_back();
                    full_cmdline += " " + a;
                }
                std::fclose(f);
            }
        }
    }
    cmdline = &full_cmdline[0];
    // --sky-report (ADR-004 L2): the atmosphere model against published
    // clear-sky references. CPU only -- no device, no window, no world.
    if (std::string(cmdline ? cmdline : "").find("--sky-report") != std::string::npos) {
        std::string err;
        const bool ok = engine::write_sky_report("build/sky_report.txt", err);
        if (!ok) {
            if (FILE* ef = std::fopen("build/engine_error.txt", "w")) { std::fputs(err.c_str(), ef); std::fclose(ef); }
        }
        return ok ? 0 : 1;
    }
    // --shot <path> renders one frame at a fixed camera and writes it out
    // without showing the window, with residency filled first so the image is
    // the finished world rather than eight chunks of it.
    std::string shot_path;
    bool start_overlay = false, debug_layer = false;
    // The weather (weather.h) is automatic unless one of these fixes it:
    // --sea-state the storm dial 0..1, --wind a speed in m/s, --wind-dir a
    // heading in degrees (the way the air moves, from +x towards +z),
    // --swell a significant height in metres.
    float sea_state = -1.0f, wind_mps = -1.0f, wind_dir_deg = -1000.0f, swell_hs = -1.0f;
    float water_debug = 0.0f;
    bool  no_water = false;
    double flight_seconds = 0.0;
    double walk_seconds = 0.0;
    double swim_seconds = 0.0;
    double overhang_seconds = 0.0;
    double dig_seconds = 0.0;
    bool mode_dig_save = false, mode_dig_verify = false, mode_dig_stress = false;
    bool flight_vsync = false;
    double shot_altitude = 0.0;
    bool   sea_shot = false;
    bool   have_cam = false;
    bool   no_lod_hold = false;
    int    lod_fade = -1;
    float  cam_arg[5] = {0, 0, 0, 0, 0};
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t at = cl.find("--shot");
        if (at != std::string::npos) {
            size_t p = cl.find_first_not_of(" \t", at + 6);
            if (p != std::string::npos && cl[p] != '-') {
                size_t e = cl.find_first_of(" \t", p);
                shot_path = cl.substr(p, e == std::string::npos ? e : e - p);
            }
            if (shot_path.empty()) shot_path = "build/shot.bmp";
        }
        // 14 s against the natural roof, then 8 s against a cavity dug for
        // the purpose (phase B in the --overhang block).
        if (cl.find("--overhang") != std::string::npos) overhang_seconds = 22.0;
        if (cl.find("--dig-save") != std::string::npos) mode_dig_save = true;
        else if (cl.find("--dig-verify") != std::string::npos) mode_dig_verify = true;
        else if (cl.find("--dig-stress") != std::string::npos) mode_dig_stress = true;
        else {
            // --dig alone: --dig-row and --dig-settle contain it too.
            for (size_t at = cl.find("--dig"); at != std::string::npos; at = cl.find("--dig", at + 5)) {
                const char nx = at + 5 < cl.size() ? cl[at + 5] : ' ';
                if (nx == ' ' || nx == '\t' || nx == '"') { dig_seconds = 20.0; break; }
            }
        }
        const size_t wk = cl.find("--walk");
        if (wk != std::string::npos) {
            walk_seconds = 8.0;
            size_t p = cl.find_first_not_of(" \t", wk + 6);
            if (p != std::string::npos && cl[p] != '-') walk_seconds = std::atof(cl.c_str() + p);
            if (walk_seconds <= 0.0) walk_seconds = 8.0;
        }
        const size_t sw = cl.find("--swim");
        if (sw != std::string::npos) {
            swim_seconds = 40.0;
            size_t p = cl.find_first_not_of(" \t", sw + 6);
            if (p != std::string::npos && cl[p] != '-') swim_seconds = std::atof(cl.c_str() + p);
            if (swim_seconds <= 0.0) swim_seconds = 40.0;
        }
        const size_t fl = cl.find("--flight");
        if (fl != std::string::npos) {
            flight_seconds = 8.0;
            size_t p = cl.find_first_not_of(" \t", fl + 8);
            if (p != std::string::npos && cl[p] != '-') flight_seconds = std::atof(cl.c_str() + p);
            if (flight_seconds <= 0.0) flight_seconds = 8.0;
        }
        flight_vsync = cl.find("--vsync") != std::string::npos;

        // Sea state, 0 calm to 1 storm. Storms are a planned mechanic, so this
        // has to be drivable from outside the shader -- here, and on [ and ]
        // while the window is up.
        const size_t ss = cl.find("--sea-state");
        if (ss != std::string::npos) {
            size_t p = cl.find_first_not_of(" \t", ss + 11);
            if (p != std::string::npos) sea_state = float(std::atof(cl.c_str() + p));
        }
        auto flag_num = [&](const char* name, float& out) {
            const size_t at = cl.find(name);
            if (at == std::string::npos) return;
            const size_t q = cl.find_first_not_of(" \t", at + std::string(name).size());
            if (q != std::string::npos) out = float(std::atof(cl.c_str() + q));
        };
        flag_num("--wind-dir", wind_dir_deg);
        {
            // "--wind" alone, not the prefix of --wind-dir.
            size_t at = 0;
            while ((at = cl.find("--wind", at)) != std::string::npos) {
                if (cl.compare(at, 10, "--wind-dir") != 0) {
                    const size_t q = cl.find_first_not_of(" \t", at + 6);
                    if (q != std::string::npos) wind_mps = float(std::atof(cl.c_str() + q));
                    break;
                }
                at += 6;
            }
        }
        flag_num("--swell", swell_hs);
        no_water = cl.find("--no-water") != std::string::npos;
        const size_t wd = cl.find("--water-debug");
        if (wd != std::string::npos) {
            size_t p = cl.find_first_not_of(" \t", wd + 13);
            if (p != std::string::npos && cl[p] != '-') water_debug = float(std::atof(cl.c_str() + p));
            else water_debug = 1.0f;
        }
        // The shot camera stands on the ground, which is the right place to
        // judge the terrain underfoot and the wrong one to judge a 20 km
        // disc. --altitude lifts it so the clipmap's outer rings are in
        // frame: without something like this the only way to see whether the
        // world reads as an archipelago is the top-down contact sheet, which
        // is not what a player will ever look at.
        sea_shot = cl.find("--sea-shot") != std::string::npos;
        const size_t al = cl.find("--altitude");
        if (al != std::string::npos) {
            size_t p = cl.find_first_not_of(" 	", al + 10);
            if (p != std::string::npos && cl[p] != '-') shot_altitude = std::atof(cl.c_str() + p);
            if (shot_altitude <= 0.0) shot_altitude = 1200.0;
        }
        // --cam x y z yaw pitch: an exact vantage for --shot, so a picture
        // someone points at can be rebuilt and A/B'd rather than described.
        const size_t ca = cl.find("--cam");
        if (ca != std::string::npos) {
            float c[5] = {0, 0, 0, 0, 0};
            if (std::sscanf(cl.c_str() + ca + 5, "%f %f %f %f %f",
                            &c[0], &c[1], &c[2], &c[3], &c[4]) == 5) {
                have_cam = true;
                for (int k = 0; k < 5; ++k) cam_arg[k] = c[k];
            }
        }
        no_lod_hold = cl.find("--no-lod-hold") != std::string::npos;
        const size_t lf = cl.find("--lod-fade");
        if (lf != std::string::npos) lod_fade = std::atoi(cl.c_str() + lf + 10);
        if (cl.find("--no-overhang") != std::string::npos) {
            engine::WorldGpu::diag_no_overhang = true;
        }
        // --seed <n>: which world. 0, the default, is the one every measured
        // view in CLAUDE.md was taken on; the world viewer passes others.
        {
            const size_t sd = cl.find("--seed ");
            if (sd != std::string::npos)
                engine::WorldGpu::world_seed = std::strtoull(cl.c_str() + sd + 7, nullptr, 10);
        }
        start_overlay = cl.find("--wire") != std::string::npos;
        debug_layer = cl.find("--debuglayer") != std::string::npos;
    }

    // --check-dialect answers ADR-001's central question and nothing else:
    // does the real field function compile as HLSL? It needs no device, no
    // window and no world, so it runs before any of them exist.
    if (std::string(cmdline ? cmdline : "").find("--sea-report") != std::string::npos) {
        return run_sea_report("build/sea_report.txt");
    }

    if (std::string(cmdline ? cmdline : "").find("--no-shader-cache") != std::string::npos) {
        engine::shader_cache_enabled() = false;
    }

    if (std::string(cmdline ? cmdline : "").find("--check-dialect") != std::string::npos) {
        // Always a real compile: a cache hit would answer "did it compile
        // last time", which is not the question.
        engine::shader_cache_enabled() = false;
        engine::ComPtr<ID3DBlob> blob;
        std::string err;
        const bool ok = engine::compile_shader("engine/field/dialect_probe.hlsl",
                                               "cs_probe", "cs_5_1", blob, err);
        if (FILE* f = std::fopen("build/dialect_check.txt", "w")) {
            std::fprintf(f, "compiling worldgen/shaders/field.h as HLSL: %s\n",
                         ok ? "OK" : "FAILED");
            if (ok) {
                std::fprintf(f, "bytecode: %zu bytes\n",
                             size_t(blob->GetBufferSize()));
            } else {
                std::fprintf(f, "\n%s\n", err.c_str());
            }
            std::fclose(f);
        }
        return ok ? 0 : 1;
    }

    // --env-probe (ADR-008 phase 1) asks the same question of the particle
    // substrate that --check-dialect asks of the field: does
    // engine/particles/environment.h mean the same thing to both compilers?
    // It runs the shared functions on both sides over one table of cases and
    // compares with a tolerance. It makes its own bare device -- no window,
    // no world, no renderer -- so it runs before any of them exist.
    if (std::string(cmdline ? cmdline : "").find("--env-probe") != std::string::npos) {
        return engine::run_env_probe("build/env_probe.txt");
    }

    // --particle-test (ADR-008 phase 2) is the particle table's own rules,
    // on a table it writes itself so the shipping data cannot move it. No
    // device, no world: it is JSON and validation.
    if (std::string(cmdline ? cmdline : "").find("--particle-test") != std::string::npos) {
        return engine::run_particle_test("build/particle_test.txt");
    }

    {
        const std::string rs = cmdline ? cmdline : "";
        const size_t r = rs.find("--res ");
        int rw = 0, rh = 0;
        if (r != std::string::npos && std::sscanf(rs.c_str() + r + 6, "%d %d", &rw, &rh) == 2 && rw >= 64 && rh >= 64) {
            g_res_w = float(rw);
            g_res_h = float(rh);
        }
    }
    WNDCLASSA wc = {};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "biomes2_engine";
    RegisterClassA(&wc);

    // With --res the window is borderless: a framed window is shrunk to fit
    // the screen, and 2560 x 1440 on a 1440p screen came out 1421 tall.
    const bool res_given = cmdline && std::strstr(cmdline, "--res ") != nullptr;
    const DWORD wstyle = res_given ? WS_POPUP : WS_OVERLAPPEDWINDOW;
    RECT rc = {0, 0, LONG(g_res_w), LONG(g_res_h)};
    AdjustWindowRect(&rc, wstyle, FALSE);
    HWND hwnd = CreateWindowA("biomes2_engine", "biomes2 engine",
                              wstyle, res_given ? 0 : CW_USEDEFAULT, res_given ? 0 : CW_USEDEFAULT,
                              rc.right - rc.left, rc.bottom - rc.top,
                              nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    g_display.width = int(g_res_w);
    g_display.height = int(g_res_h);
    g_display.borderless = res_given;
    g_display.forced = res_given;

    // Every batch mode, not just --shot. The narrow version of this check
    // covered --shot only and --dig-save hung on a message box the very next
    // time a shader failed to compile -- ten minutes of nothing, with the real
    // error already written to build/engine_error.txt. A mode that was asked
    // to run without a human is headless whatever it is called.
    // The report modes too. --band-report was missing from this list, so a
    // shader that failed to compile put a modal box behind every window and
    // the run hung until it was killed -- the trap the comment above names,
    // found again by a [unroll] experiment that did not compile.
    const std::string hl = cmdline ? cmdline : "";
    const bool report_mode = hl.find("--band-report") != std::string::npos ||
                             hl.find("--probe-field") != std::string::npos ||
                             hl.find("--normal-check") != std::string::npos ||
                             hl.find("--blend-report") != std::string::npos;
    // --fell-chain holds --fell inside it, and find() does not care
    // (CLAUDE.md's --ground trap): name the longer one first and exclude it.
    const bool chain_mode = hl.find("--fell-chain") != std::string::npos;
    const bool fell_mode = !chain_mode && hl.find("--fell") != std::string::npos;
    const bool dig_tree_mode = hl.find("--dig-settle") != std::string::npos;
    const bool lights_mode = hl.find("--lights-report") != std::string::npos;
    const bool leak_mode = hl.find("--leak-test") != std::string::npos;
    const bool pit_mode = hl.find("--dig-water") != std::string::npos;
    const bool survival_mode = hl.find("--survival-test") != std::string::npos;
    const bool craft_mode = hl.find("--craft-test") != std::string::npos;
    const bool build_mode = hl.find("--build-test") != std::string::npos;
    const bool mob_mode = hl.find("--mob-test") != std::string::npos;
    const bool nav_mode = hl.find("--nav-report") != std::string::npos;
    const bool move_mode = hl.find("--move-test") != std::string::npos;
    const bool mimic_mode = hl.find("--mimic-test") != std::string::npos;
    const bool combat_mode = hl.find("--combat-test") != std::string::npos;
    const bool headless = report_mode || fell_mode || chain_mode || dig_tree_mode || lights_mode || leak_mode ||
                          pit_mode || survival_mode || mob_mode || nav_mode || move_mode || mimic_mode ||
                          combat_mode ||
                          !shot_path.empty() || flight_seconds > 0.0 ||
                          walk_seconds > 0.0 || swim_seconds > 0.0 ||
                          overhang_seconds > 0.0 ||
                          dig_seconds > 0.0 || mode_dig_save || mode_dig_verify ||
                          mode_dig_stress || sea_shot ||
                          std::string(cmdline ? cmdline : "").find("--tab-test") != std::string::npos ||
                          craft_mode || build_mode ||
                          std::string(cmdline ? cmdline : "").find("--pose-sheet") != std::string::npos;

    // --craft-test wants no device, no physics and no world: it is the item
    // table, the recipe table and the player's own rules. Out before any of
    // that is built, so it runs on a machine with no GPU at all.
    if (craft_mode) return run_craft_test();

    std::string error;
    if (!g_physics.init(error)) {
        if (FILE* ef = std::fopen("build/engine_error.txt", "w")) {
            std::fprintf(ef, "physics init failed:\n%s\n", error.c_str());
            std::fclose(ef);
        }
        if (!headless) {
            MessageBoxA(hwnd, error.c_str(), "Physics init failed", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
    {
        // --character male|female: which packed character (tools/models).
        const std::string cl = cmdline ? cmdline : "";
        const size_t ch = cl.find("--character ");
        if (ch != std::string::npos) {
            std::string name = cl.substr(ch + 12);
            name = name.substr(0, name.find(' '));
            for (char c : name)
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) name.clear();
            if (!name.empty()) g_renderer.set_character_pack("assets/models/packed/" + name + ".chr");
        }
    }
    const double init_t0 = engine::startup_now_ms();
    const bool init_ok = g_renderer.init(hwnd, error, debug_layer);
    // Dark vision's rays (the ground under the eye, whether a light is in
    // clear view of it): through the physics world -- terrain near the
    // player, edits included, trunks, rocks.
    g_renderer.set_ray_query([](const float from[3], const float dir[3], float len) {
        int prop = 0;
        return g_physics.probe_ray(from, dir, len, prop);
    });
    if (init_ok && g_renderer.character().ready()) {
        // The clips, retargeted onto this character; without them the
        // procedural gait.
        std::string aerr;
        const double ta = engine::startup_now_ms();
        const bool clips = g_anim_lib.load("assets/models/packed/ual.anim", g_renderer.character().model(), aerr);
        if (FILE* sf = std::fopen("build/startup.txt", "a")) {
            std::fprintf(sf, "%9.0f ms  animation clips -- %s\n", engine::startup_now_ms() - ta,
                         clips ? g_anim_lib.note.c_str() : aerr.c_str());
            std::fclose(sf);
        }
        g_anim.bind(&g_renderer.character().model(), clips ? &g_anim_lib : nullptr);
    }
    {
        // Where startup went. The 15-20 s before the first frame was always
        // described as "shader compilation plus the world build" and never
        // split; this splits it.
        const double init_ms = engine::startup_now_ms() - init_t0;
        if (FILE* sf = std::fopen("build/startup.txt", "w")) {
            double compile_ms = 0.0;
            const std::vector<std::pair<std::string, double> >& lg = engine::startup_log();
            for (size_t i = 0; i < lg.size(); ++i) {
                std::fprintf(sf, "%9.0f ms  %s\n", lg[i].second, lg[i].first.c_str());
                if (lg[i].first.compare(0, 8, "compile ") == 0) compile_ms += lg[i].second;
            }
            std::fprintf(sf, "renderer init: %.0f ms, of which shader compiles %.0f ms "
                             "(shader cache %s)\n",
                         init_ms, compile_ms, engine::shader_cache_enabled() ? "on" : "OFF");
            std::fclose(sf);
        }
    }
    if (!init_ok) {
        // To a file as well as a box: a headless run exits with a code and no
        // other trace of why, which is a long way to debug blind.
        if (FILE* ef = std::fopen("build/engine_error.txt", "w")) {
            std::fprintf(ef, "renderer init failed:\n%s\n", error.c_str());
            std::fclose(ef);
        }
        // Never a modal box in a headless run. A box nobody can see is not an
        // error report, it is a hang.
        if (!headless) {
            MessageBoxA(hwnd, error.c_str(), "Renderer init failed", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
    g_felling.init(&g_renderer, &g_physics);
    {
        const double ts = engine::startup_now_ms();
        const engine::WorldGpu& wg = g_renderer.world();
        g_spawn = worldgen::find_spawn(wg.world(), wg.params(), wg.table());
        {
            // The creatures (ADR-007): their table, against this world's biomes.
            std::string cerr;
            g_creatures_ok = g_creature_table.load("game/data/creatures.json", wg.table(), cerr);
            if (g_creatures_ok) {
                g_creatures.set_table(&g_creature_table);
                g_creatures.set_world(wg.field_id());
            }
            std::string nerr;
            g_nav_ok = g_nav.init(&wg.world(), &wg.params(), &wg.table(), g_creature_table.zones.size_m, 3, nerr);
            g_loco.set(&g_creature_table, g_nav_ok ? &g_nav : nullptr, &g_physics, wg.table().sea_level);
            if (g_creatures_ok) {
                std::string merr;
                g_minds_ok = g_minds.init(&g_creature_table, &g_creatures, &g_loco, g_nav_ok ? &g_nav : nullptr,
                                          &g_combat, merr);
                if (g_surv_ok) g_minds.light() = g_items.stealth.light;
                g_loco.skip_wander.assign(g_creature_table.kinds.size(), false);
                for (size_t k = 0; k < g_creature_table.kinds.size(); ++k) g_loco.skip_wander[k] = g_minds.scripted(int(k));
                if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                    std::fprintf(sf, "           creature scripts: %s\n", g_minds_ok ? "loaded" : merr.c_str());
                    std::fclose(sf);
                }
            }
            if (g_nav_ok) {
                g_nav.set_gather(gather_nav);
                g_nav.set_ready([] {
                    return (!g_renderer.trees_on() || g_renderer.tree_field().settled()) &&
                           g_renderer.rock_field().settled();
                });
            } else if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                std::fprintf(sf, "           navmesh NOT started: %s\n", nerr.c_str());
                std::fclose(sf);
            }
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                if (g_creatures_ok)
                    std::fprintf(sf, "           creatures: %zu kinds, %zu spawn rules (game/data/creatures.json)\n",
                                 g_creature_table.kinds.size(), g_creature_table.spawns.size());
                else
                    std::fprintf(sf, "           creatures NOT loaded: %s\n", cerr.c_str());
                std::fclose(sf);
            }
        }
        // The window opens over the start, 40 m up, looking along +z at it.
        g_camera.x = g_spawn.x;
        g_camera.z = g_spawn.z - 60.0f;
        g_camera.y = g_spawn.ground + 40.0f;
        if (FILE* sf = std::fopen("build/startup.txt", "a")) {
            std::fprintf(sf, "%9.0f ms  seed %llu: spawn at (%.0f, %.1f, %.0f), %.0f m from the centre, "
                             "calmest biome %d at weight %.2f%s\n",
                         engine::startup_now_ms() - ts,
                         static_cast<unsigned long long>(engine::WorldGpu::world_seed),
                         g_spawn.x, g_spawn.ground, g_spawn.z,
                         std::sqrt(g_spawn.x * g_spawn.x + g_spawn.z * g_spawn.z),
                         g_spawn.biome, g_spawn.weight,
                         g_spawn.strict ? "" : " (FALLBACK: no point passed every test)");
            // Layer 5b: how many level sites the seed has, and the nearest.
            const std::vector<worldgen::SeedWorld::FlatSite>& fl = wg.world().flats;
            size_t best = fl.size();
            float bd2 = 3.4e38f;
            for (size_t i = 0; i < fl.size(); ++i) {
                const float dx = fl[i].x - g_spawn.x, dz = fl[i].z - g_spawn.z;
                if (dx * dx + dz * dz < bd2) { bd2 = dx * dx + dz * dz; best = i; }
            }
            if (best < fl.size()) {
                std::fprintf(sf, "           flat sites: %zu; nearest to spawn at (%.0f, %.1f, %.0f), "
                                 "radius %.0f m, shoulder %.0f m, %.0f m away\n",
                             fl.size(), fl[best].x, fl[best].level, fl[best].z,
                             fl[best].radius, fl[best].shoulder, std::sqrt(bd2));
            } else {
                std::fprintf(sf, "           flat sites: none\n");
            }
            // Placed caves: the nearest few to spawn, each as a --cam that
            // stands 25 m behind its mouth looking in. Insert in the window
            // jumps from cave to cave.
            const std::vector<worldgen::SeedWorld::Cave>& cv = wg.world().caves;
            std::vector<std::pair<float, size_t> > cnear;
            for (size_t i = 0; i < cv.size(); ++i) {
                const float dx = cv[i].x - g_spawn.x, dz = cv[i].z - g_spawn.z;
                cnear.push_back(std::make_pair(dx * dx + dz * dz, i));
            }
            std::sort(cnear.begin(), cnear.end());
            std::fprintf(sf, "           caves: %zu (Insert jumps to the next, Shift+Insert back)\n", cv.size());
            for (size_t k = 0; k < cnear.size() && k < 8; ++k) {
                const worldgen::SeedWorld::Cave& c = cv[cnear[k].second];
                std::fprintf(sf, "             %-9s %5.0f m away  --cam %.1f %.1f %.1f %.2f -0.35\n",
                             wg.table()[size_t(c.biome)].name.c_str(), std::sqrt(cnear[k].first),
                             c.x - c.hx * 25.0f, c.y + 12.0f, c.z - c.hz * 25.0f, std::atan2(c.hx, c.hz));
            }
            std::fclose(sf);
        }
    }
    // The player's survival: the item table, and a fresh game (the window
    // loop sets its clock from --time before it starts it).
    {
        std::string err;
        g_surv_ok = g_items.load("game/data/items.json", err);
        std::string rerr;
        if (g_surv_ok) {
            g_surv.init(&g_items);
            // The recipes before the new game: new_game marks the start
            // items held, and what they unlock is known from second one.
            g_recipes_ok = g_recipes.load("game/data/recipes.json", g_items, rerr);
            if (g_recipes_ok) g_surv.set_recipes(&g_recipes);
            g_surv.new_game(14.0f);
            g_stealth.set_tuning(g_items.stealth);
        }
        // What a felled tree is worth and what it takes to break up, even
        // without survival: the defaults in LogTuning stand if it failed.
        if (g_surv_ok) g_felling.set_tuning(g_items.logs);
        // Items lying on the ground (ADR-009 decision 12b). The tint is
        // the item's own, so a bundle of wood is brown and the next
        // material is a colour rather than a mesh; the icon's biggest
        // shape would be a cleverer source and is not worth the guessing.
        // What can be built (ADR-009 phase 2). A table that will not load
        // is not fatal: the engine runs with no building and says so.
        {
            std::string perr;
            g_build_ok = g_pieces.load("game/data/pieces.json", perr);
            if (g_build_ok) g_build_ok = g_renderer.init_builds(&g_pieces, perr);
            if (g_build_ok) {
                g_structures.init(&g_pieces, &g_physics);
                g_placement.init(&g_pieces, &g_structures);
                g_placement.set_ground([](float x, float z, float from_y) {
                    return g_renderer.ground_below(x, z, from_y);
                });
                g_placement.set_station([](const std::string& name, const float at[3], int& level) {
                    const float me[3] = {g_walk ? g_feet[0] : g_camera.x,
                                         g_walk ? g_feet[1] : g_camera.y,
                                         g_walk ? g_feet[2] : g_camera.z};
                    return g_structures.station_for(name, me, at, level);
                });
                g_renderer.set_structures(&g_structures);
            }
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                if (g_build_ok)
                    std::fprintf(sf, "          pieces: %d in game/data/pieces.json\n", g_pieces.size());
                else
                    std::fprintf(sf, "          pieces NOT loaded (no building): %s\n", perr.c_str());
                std::fclose(sf);
            }
        }
        g_renderer.drops().set_physics(&g_physics);
        // Where a bundle comes to rest: the EDITED ground under it, so one
        // dropped over a dug pit lands on the pit's floor.
        g_renderer.drops().set_ground([](float x, float z, float from_y) {
            return g_renderer.ground_below(x, z, from_y);
        });
        if (g_surv_ok) {
            g_renderer.drops().set_tuning(g_items.drops);
            const float wood_rgb[3] = {0.42f, 0.29f, 0.17f};
            g_renderer.drops().set_tint(g_items.logs.wood_item, wood_rgb);
        }
        if (FILE* sf = std::fopen("build/startup.txt", "a")) {
            if (g_surv_ok) {
                std::fprintf(sf, "           items: %d in game/data/items.json, %d to start with, a day is %.0f min\n",
                             g_items.size(), int(g_items.start.size()), g_items.day_length_s / 60.0f);
                if (g_recipes_ok) {
                    int known = 0;
                    for (int i = 0; i < g_recipes.size(); ++i) known += g_surv.known(i) ? 1 : 0;
                    std::fprintf(sf, "         recipes: %d in game/data/recipes.json, %d known at the start\n",
                                 g_recipes.size(), known);
                } else {
                    std::fprintf(sf, "         recipes NOT loaded (no crafting): %s\n", rerr.c_str());
                }
            } else
                std::fprintf(sf, "           items NOT loaded (no HUD stats, no inventory): %s\n", err.c_str());
            std::fclose(sf);
        }
    }
    // A snapshot: its camera (the window opens there; --shot re-applies it),
    // its edits and felled trees, and -- in the window -- the character back
    // at its feet once the ground round them has streamed in.
    if (have_cam) {
        g_camera.x = cam_arg[0]; g_camera.y = cam_arg[1]; g_camera.z = cam_arg[2];
        g_camera.yaw = cam_arg[3]; g_camera.pitch = cam_arg[4];
    }
    if (!g_snapshot_dir.empty()) {
        std::string err;
        bool mismatch = false;
        g_renderer.load_edits((g_snapshot_dir + "/edits.bin").c_str(), err, mismatch);
        g_felling.load((g_snapshot_dir + "/trees.bin").c_str(), g_renderer.world().field_id(), err, mismatch);
        if (g_build_ok) {
            bool bmis = false;
            g_structures.load((g_snapshot_dir + "/structures.bin").c_str(), g_renderer.world().field_id(),
                              err, bmis);
            mismatch = mismatch || bmis;
        }
        const std::string cl = cmdline;
        const size_t sw = cl.find("--snap-walk ");
        if (sw != std::string::npos &&
            std::sscanf(cl.c_str() + sw + 12, "%f %f %f %f", &g_snap_feet[0], &g_snap_feet[1], &g_snap_feet[2],
                        &g_snap_cam_dist) == 4)
            g_snap_walk_frames = 90;
        if (mismatch) {
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                std::fprintf(sf, "           snapshot %s was made in ANOTHER world (seed or generator version)\n",
                             g_snapshot_dir.c_str());
                std::fclose(sf);
            }
        }
    }
    if (start_overlay) g_renderer.set_mode(engine::Mode::Wireframe);
    if (sea_state >= 0.0f) g_renderer.set_sea_state(sea_state);
    if (wind_mps >= 0.0f) g_renderer.weather().set_wind(wind_mps);
    if (wind_dir_deg > -999.0f) {
        float rad = wind_dir_deg * 0.017453293f;
        while (rad < 0.0f) rad += 6.2831853f;
        g_renderer.weather().set_heading(rad);
    }
    if (swell_hs >= 0.0f) g_renderer.weather().set_swell(swell_hs);
    g_renderer.set_water_debug(water_debug);
    if (no_water) g_renderer.set_water(false);
    if (cmdline && std::string(cmdline).find("--no-ssr") != std::string::npos) g_renderer.set_ssr(false);
    if (cmdline && std::string(cmdline).find("--no-wave-detail") != std::string::npos) g_renderer.set_wave_detail(false);
    if (cmdline && std::string(cmdline).find("--no-clouds") != std::string::npos) g_renderer.set_clouds(false);
    if (cmdline && std::string(cmdline).find("--no-rain") != std::string::npos) g_renderer.set_rain_on(false);
    if (cmdline && std::string(cmdline).find("--no-lightning") != std::string::npos) g_renderer.set_lightning(false);
    if (cmdline && std::string(cmdline).find("--no-height-fog") != std::string::npos) g_renderer.set_height_fog(false);
    if (cmdline) {
        const std::string c4 = cmdline;
        const size_t hk = c4.find("--height-fog ");
        if (hk != std::string::npos) {
            g_renderer.set_height_fog(true);
            g_renderer.set_height_fog_scale(float(std::atof(c4.c_str() + hk + 13)));
        }
    }
    if (cmdline) {
        const std::string c3 = cmdline;
        const size_t rn = c3.find("--rain ");
        if (rn != std::string::npos) g_renderer.set_rain(float(std::atof(c3.c_str() + rn + 7)));
        // --lightning <dist m> <bearing deg>: a ground strike for a still, the
        // bearing from the camera's forward, positive to the right.
        const size_t lt = c3.find("--lightning ");
        if (lt != std::string::npos) {
            float d = 2000.0f, b = 0.0f;
            int in_cloud = 0;
            std::sscanf(c3.c_str() + lt + 12, "%f %f %d", &d, &b, &in_cloud);
            g_renderer.lightning().force(d, b * 0.017453293f, in_cloud != 0);
        }
        const size_t wt = c3.find("--wet ");
        if (wt != std::string::npos) g_renderer.set_wet(float(std::atof(c3.c_str() + wt + 6)));
    }
    if (no_lod_hold) g_renderer.set_lod_hold(false);
    {
        const std::string c2 = cmdline ? cmdline : "";
        if (c2.find("--no-prioritise") != std::string::npos) g_renderer.set_prioritise(false);
        if (c2.find("--no-lod-align") != std::string::npos) g_renderer.set_lod_align(false);
        const size_t md = c2.find("--mesh-debug");
        if (md != std::string::npos) g_renderer.set_mesh_debug(float(std::atof(c2.c_str() + md + 12)));
        const size_t tx = c2.find("--texture");
        if (tx != std::string::npos) g_renderer.set_texture_mode(float(std::atof(c2.c_str() + tx + 9)));
        if (c2.find("--adaptive-budget") != std::string::npos) g_renderer.set_adaptive_budget(true);
        // Trees: --tree-distance <m> is the draw-distance slider's starting
        // value; --tree-debug 1 tints by level, 2/3/4 draw only LOD 0, LOD 1
        // or impostors; --no-trees for an A/B against bare ground.
        const size_t td = c2.find("--tree-distance");
        if (td != std::string::npos) {
            const float d = float(std::atof(c2.c_str() + td + 15));
            if (d > 10.0f) g_renderer.tree_settings().max_dist = d;
        }
        const size_t tg = c2.find("--tree-debug");
        if (tg != std::string::npos) g_renderer.tree_settings().debug = float(std::atof(c2.c_str() + tg + 12));
        if (c2.find("--no-trees") != std::string::npos) g_renderer.set_trees(false);
        if (c2.find("--no-tree-prepass") != std::string::npos) g_renderer.set_tree_prepass(false);
        if (c2.find("--no-terrain-prepass") != std::string::npos) g_renderer.set_terrain_prepass(false);
        if (c2.find("--no-shadows") != std::string::npos) g_renderer.set_shadows(false);
        if (c2.find("--no-foliage") != std::string::npos) g_renderer.set_foliage(false);
        if (c2.find("--no-taa") != std::string::npos) g_renderer.set_taa(false);
        if (c2.find("--no-ao") != std::string::npos) g_renderer.set_ao(false);
        if (c2.find("--no-contact") != std::string::npos) g_renderer.set_contact(false);
        if (c2.find("--no-post") != std::string::npos) {
            g_renderer.set_taa(false); g_renderer.set_ao(false); g_renderer.set_contact(false);
        }
        // --give <item> [count] (any number): put something in the bag, as
        // if it had been picked up -- so it teaches its recipes and raises
        // its toast, which is what makes it useful for a still of the
        // crafting panel. A testing flag; nothing in play uses it.
        for (size_t gp = c2.find("--give "); gp != std::string::npos; gp = c2.find("--give ", gp + 7)) {
            char id[96] = "";
            int n = 1;
            const int got = std::sscanf(c2.c_str() + gp + 7, "%95s %d", id, &n);
            if (got >= 1 && g_surv_ok) {
                const int it = g_items.find(id);
                if (it >= 0) g_surv.give(it, got >= 2 && n > 0 ? n : 1);
            }
        }
        // Local lights (ADR-004 L3): carry a torch; local shadows off for A/B.
        if (c2.find("--torch") != std::string::npos) g_renderer.set_carried_torch(true);
        if (c2.find("--no-light-shadows") != std::string::npos) g_renderer.set_light_shadows(false);
        // The mist (ADR-004 L4): off, or thicker or thinner than authored.
        if (c2.find("--no-fog") != std::string::npos) g_renderer.set_fog(false);
        if (c2.find("--no-canopy") != std::string::npos) g_renderer.set_canopy(false);
        if ((" " + c2 + " ").find(" --ssgi ") != std::string::npos) g_renderer.set_ssgi(true);
        if (c2.find("--no-ssgi") != std::string::npos) g_renderer.set_ssgi(false);
        if (c2.find("--no-hfgi") != std::string::npos) g_renderer.set_hfgi(false);
        if (c2.find("--no-near-field") != std::string::npos) g_renderer.set_near_field(false);
        if (c2.find("--no-drops") != std::string::npos) g_renderer.set_drops(false);
        // `--no-build` is a PREFIX of `--no-build-gi` and `find()` does
        // not care, so the longer name is tested first and the shorter
        // only matches when it ends the word (CLAUDE.md's --ground trap).
        if (c2.find("--no-build-gi") != std::string::npos) g_renderer.set_build_gi(false);
        // Infinite materials, for a still of the whole build menu or for
        // walking in and building without foraging first (survival.h).
        if (c2.find("--free-build") != std::string::npos) g_surv.set_free_materials(true);
        {
            const size_t be = c2.find("--build-enclosure ");
            if (be != std::string::npos) g_renderer.set_build_floor(float(std::atof(c2.c_str() + be + 18)));
            // How many stops under the open sky's own exposure the eye is
            // held indoors (DarkVision::indoor_stops); 0 is the A/B.
            const size_t is = c2.find("--indoor-stops ");
            if (is != std::string::npos)
                g_renderer.dark_vision().indoor_stops = float(std::atof(c2.c_str() + is + 15));
            // The light an emissive piece puts into its room, leaving the
            // piece itself glowing: the A/B for ADR-010 phase 6.
            if (c2.find("--no-build-emit") != std::string::npos) g_renderer.set_build_emit(0.0f);
            const size_t bm = c2.find("--build-emit ");
            if (bm != std::string::npos)
                g_renderer.set_build_emit(float(std::atof(c2.c_str() + bm + 13)));
            const size_t bd = c2.find("--build-dir ");
            if (bd != std::string::npos) g_renderer.set_build_dir(float(std::atof(c2.c_str() + bd + 12)));
            const size_t lf = c2.find("--local-fill ");
            if (lf != std::string::npos) g_renderer.set_local_fill(float(std::atof(c2.c_str() + lf + 13)));
            const size_t fr = c2.find("--fill-reach ");
            if (fr != std::string::npos)
                g_renderer.set_local_fill_reach(float(std::atof(c2.c_str() + fr + 13)));
            const size_t so = c2.find("--shadow-offset ");
            if (so != std::string::npos)
                g_renderer.set_shadow_normal_offset(float(std::atof(c2.c_str() + so + 16)));
            const size_t sb = c2.find("--shadow-bias ");
            if (sb != std::string::npos)
                g_renderer.set_shadow_bias(float(std::atof(c2.c_str() + sb + 14)));
        }
        for (size_t at = c2.find("--no-build"); at != std::string::npos; at = c2.find("--no-build", at + 10))
            if (at + 10 >= c2.size() || c2[at + 10] == ' ') { g_renderer.set_build_draw(false); break; }
        // --fire x y z (any number): a campfire there -- what a snapshot
        // writes for each one dropped with V.
        for (size_t fp = c2.find("--fire "); fp != std::string::npos; fp = c2.find("--fire ", fp + 7)) {
            engine::LocalLight l = engine::make_campfire();
            if (std::sscanf(c2.c_str() + fp + 7, "%f %f %f", &l.pos[0], &l.pos[1], &l.pos[2]) == 3)
                g_renderer.add_light(l);
        }
        // --fire-ground x z (any number): a campfire on the edited ground
        // under (x, z) -- the floor of a pit, for a test.
        for (size_t fp = c2.find("--fire-ground "); fp != std::string::npos; fp = c2.find("--fire-ground ", fp + 14)) {
            engine::LocalLight l = engine::make_campfire();
            if (std::sscanf(c2.c_str() + fp + 14, "%f %f", &l.pos[0], &l.pos[2]) == 2) {
                const float gen = g_renderer.world().height(l.pos[0], l.pos[2]);
                l.pos[1] = g_renderer.ground_below(l.pos[0], l.pos[2], gen + 1.0f, true) + 0.5f;
                g_renderer.add_light(l);
            }
        }
        // --nf-schedule <fine s> <coarse s> <light s>: the probes' memories.
        {
            const size_t ns = c2.find("--nf-schedule ");
            engine::NearField::Schedule& s = g_renderer.near_field_schedule();
            if (ns != std::string::npos)
                std::sscanf(c2.c_str() + ns + 14, "%f %f %f", &s.near_memory, &s.coarse_memory, &s.light_memory);
            // --sky-falloff <m>: how fast daylight dies down a cave (sky_access.h).
            const size_t sf = c2.find("--sky-falloff ");
            if (sf != std::string::npos) s.sky_falloff = float(std::atof(c2.c_str() + sf + 14));
        }
        // Dark vision for A/B: --ev-floor <open> <under> (EV100), the display
        // floor off, the player's brightness.
        {
            engine::Renderer::DarkVision& dv = g_renderer.dark_vision();
            const size_t ef = c2.find("--ev-floor ");
            if (ef != std::string::npos) std::sscanf(c2.c_str() + ef + 11, "%f %f", &dv.floor_open, &dv.floor_under);
            if (c2.find("--no-dark-display") != std::string::npos) dv.on = false;
            const size_t br = c2.find("--brightness ");
            if (br != std::string::npos) dv.brightness = float(std::atof(c2.c_str() + br + 13));
        }
        if (c2.find("--no-far-shadow") != std::string::npos) g_renderer.set_far_shadow(false);
        if (c2.find("--no-pom") != std::string::npos) g_renderer.set_pom(false);
        {
            // The scans' anisotropic filtering (1 trilinear, 2, 4, 8, 16).
            const size_t an = c2.find("--aniso ");
            if (an != std::string::npos) g_renderer.set_scan_aniso(float(std::atof(c2.c_str() + an + 8)));
            // Sun shadow resolution: 0 low, 1 medium, 2 high, 3 very high, 4 ultra.
            const size_t sq = c2.find("--shadow-quality ");
            if (sq != std::string::npos) g_renderer.set_shadow_quality(float(std::atof(c2.c_str() + sq + 17)));
        }
        if (c2.find("--no-rocks") != std::string::npos) g_renderer.set_rocks(false);
        if (c2.find("--no-mushrooms") != std::string::npos) g_renderer.set_mushrooms(false);
        if (c2.find("--no-forage") != std::string::npos) g_renderer.set_forage(false);
        // The ILLUMINATION a lighting particle kind casts (ADR-008
        // decision 7), without taking the particles themselves away: the
        // two are different things and a pixel count cannot tell them
        // apart unless they can be switched apart.
        if (c2.find("--no-particle-lights") != std::string::npos)
            g_renderer.set_particle_lights(false);
        // Layer C (ADR-008 decision 5): the ambient fields.
        if (c2.find("--no-ambient") != std::string::npos) g_renderer.set_ambient_field(false);
        // Bare ground (GroundLook): --no-ground-look is the scans as they
        // were; the others set one part. Not "--ground-...": --ground is
        // taken (the camera at eye height), and a find() for it matches.
        {
            engine::GroundLook& gl = g_renderer.ground_look();
            if (c2.find("--no-ground-look") != std::string::npos) {
                gl.variation = 0.0f;
                gl.fade[0] = 1e6f;
                gl.fade[1] = 2e6f;
                gl.hex = false;
                gl.far_detail = 0.0f;
            }
            if (c2.find("--no-hex") != std::string::npos) gl.hex = false;
            const size_t fd = c2.find("--far-detail ");
            if (fd != std::string::npos) gl.far_detail = float(std::atof(c2.c_str() + fd + 13));
            const size_t gv = c2.find("--macro-var ");
            if (gv != std::string::npos) gl.variation = float(std::atof(c2.c_str() + gv + 12));
            const size_t gf = c2.find("--detail-fade ");
            if (gf != std::string::npos) {
                char* e = nullptr;
                gl.fade[0] = std::strtof(c2.c_str() + gf + 14, &e);
                gl.fade[1] = std::strtof(e, nullptr);
            }
        }
        // Rock (RockLook): --no-rock-look is the rock scans as they were.
        {
            engine::RockLook& rl = g_renderer.rock_look();
            if (c2.find("--no-rock-look") != std::string::npos) {
                rl.hex = false;
                rl.far_share = 0.0f;
            }
            if (c2.find("--no-rock-hex") != std::string::npos) rl.hex = false;
            const size_t rf = c2.find("--rock-far ");
            if (rf != std::string::npos) rl.far_share = float(std::atof(c2.c_str() + rf + 11));
            const size_t rs = c2.find("--rock-scale ");
            if (rs != std::string::npos) rl.far_scale = float(std::atof(c2.c_str() + rs + 13));
            const size_t rt = c2.find("--rock-turn ");
            if (rt != std::string::npos) rl.hex_turn_deg = float(std::atof(c2.c_str() + rt + 12));
        }
        if (c2.find("--no-forest-shell") != std::string::npos) g_renderer.set_forest_shell(false);
        const size_t fdn = c2.find("--fog-density");
        if (fdn != std::string::npos) g_renderer.set_fog_density(float(std::atof(c2.c_str() + fdn + 13)));
        // Time of day (ADR-004 L2), hours: --time 6.5 is half past six.
        const size_t tod = c2.find("--time");
        if (tod != std::string::npos) g_renderer.set_time_of_day(float(std::atof(c2.c_str() + tod + 6)));
        // Exposure and tonemap (ADR-004 L1).
        const size_t evc = c2.find("--ev-comp");
        if (evc != std::string::npos) g_renderer.set_ev_comp(float(std::atof(c2.c_str() + evc + 9)));
        const size_t evf = c2.find("--ev100");
        if (evf != std::string::npos) g_renderer.set_ev100_fixed(float(std::atof(c2.c_str() + evf + 7)));
        const size_t tmo = c2.find("--tonemap");
        if (tmo != std::string::npos) g_renderer.set_tonemap(unsigned(std::atoi(c2.c_str() + tmo + 9)));
        const size_t asat = c2.find("--agx-sat");
        if (asat != std::string::npos) g_renderer.set_agx_saturation(float(std::atof(c2.c_str() + asat + 9)));
        const size_t apow = c2.find("--agx-power");
        if (apow != std::string::npos) g_renderer.set_agx_power(float(std::atof(c2.c_str() + apow + 11)));
        const size_t pdb = c2.find("--post-debug");
        if (pdb != std::string::npos) g_renderer.set_post_debug(float(std::atof(c2.c_str() + pdb + 12)));
        const size_t fd = c2.find("--foliage-debug");
        if (fd != std::string::npos) g_renderer.foliage_settings().debug = float(std::atof(c2.c_str() + fd + 15));
        {
            const size_t gw = c2.find("--grass-width ");
            if (gw != std::string::npos) g_renderer.foliage_settings().blade_width = float(std::atof(c2.c_str() + gw + 14));
            const size_t gt = c2.find("--grass-tuft ");
            if (gt != std::string::npos) g_renderer.foliage_settings().tuft = float(std::atof(c2.c_str() + gt + 13));
            const size_t gd = c2.find("--grass-density ");
            if (gd != std::string::npos) g_renderer.foliage_settings().max_blades = float(std::atof(c2.c_str() + gd + 16));
            // "--grass-dist" would also match inside "--grass-distance"; the
            // two full names diverge at the 10th character, so neither finds
            // the other.
            const size_t gr = c2.find("--grass-distance ");
            if (gr != std::string::npos) g_renderer.foliage_settings().set_range(float(std::atof(c2.c_str() + gr + 17)));
            // --grass-push <x> <z> <radius m> <strength>: one thing standing
            // in the grass, for a still. A trail is history and no stray
            // camera can show one, so the spike's curve is judged on a
            // capsule the command line places -- the same reason --dig-row
            // digs before it shoots.
            if (c2.find("--no-trample") != std::string::npos) {
                g_trample = false;
                g_renderer.foliage_settings().trample_m = 0.0f;
            }
            // --trample <x0> <z0> <x1> <z1> <radius m> <strength>: a path
            // held down for a still. Nothing walks during one.
            const size_t tp = c2.find("--trample ");
            if (tp != std::string::npos) {
                float v[6] = {0, 0, 0, 0, 0, 0};
                if (std::sscanf(c2.c_str() + tp + 10, "%f %f %f %f %f %f",
                                &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6)
                    g_renderer.trample().hold(v[0], v[1], v[2], v[3], v[4], v[5]);
            }
        }
        // Where LOD 0 hands over to LOD 1, in metres: 0 shows LOD 1 up close.
        const size_t tl = c2.find("--tree-lod0");
        if (tl != std::string::npos) g_renderer.tree_settings().lod0_dist = float(std::atof(c2.c_str() + tl + 11));
    }
    if (lod_fade >= 0) g_renderer.set_lod_fade_frames(lod_fade);
    g_physics.set_column_height([](float x, float z) {
        return g_renderer.world().height(x, z);
    });

    if (sea_shot) {
        // Waves are metres tall and the world is twenty kilometres wide,
        // so no camera that can judge the ARCHIPELAGO can also judge the
        // SURFACE. This finds the nearest coast to the origin, stands just
        // off it at eye height, and looks out to sea -- which is the only
        // vantage from which a 7 m storm swell is a swell rather than a
        // texture.
        const engine::WorldGpu& wg = g_renderer.world();
        const float sea = wg.params().sea_level;
        float best_x = 0.0f, best_z = 0.0f, best_d = 1e9f;
        bool found = false;
        for (int ring = 1; ring <= 400 && !found; ++ring) {
            const float rad = float(ring) * 20.0f;
            const int spokes = ring * 6;
            for (int sp = 0; sp < spokes; ++sp) {
                const float a = 6.2831853f * float(sp) / float(spokes);
                const float x = rad * std::cos(a), z = rad * std::sin(a);
                const float h = wg.height(x, z);
                // Four to twelve metres of water: deep enough to read as
                // sea, shallow enough that the shore is in the frame.
                const float depth = sea - h;
                if (depth < 4.0f || depth > 12.0f) continue;
                const float d = rad;
                if (d < best_d) { best_d = d; best_x = x; best_z = z; found = true; }
            }
            if (found) break;
        }
        if (!found) {
            const std::string where = shot_path.empty() ? std::string("build/sea_shot.txt")
                                                        : shot_path + ".txt";
            if (FILE* e = std::fopen(where.c_str(), "w")) {
                std::fprintf(e, "no water 4-12 m deep within 8 km of the origin,\n"
                                "so there was nothing to stand beside.\n");
                std::fclose(e);
            }
            g_renderer.shutdown();
            g_physics.shutdown();
            return 0;
        }
        // Face away from the land: out along the radius, which at a coast
        // found by walking outwards is seaward by construction.
        g_camera.x = best_x;
        g_camera.z = best_z;
        // Above the biggest sea this dial produces (7.5 m crest to
        // trough), or a storm shot is taken from underwater.
        g_camera.y = sea + 5.0f;
        g_camera.yaw = std::atan2(best_x, best_z);
        g_camera.pitch = -0.06f;
    }

    if (!shot_path.empty()) {
        // --sea-shot has already placed the camera on a coast; do not stamp
        // the fixed vantage over it.
        if (!sea_shot) {
            // The fixed vantage, relative to the start: 70 m behind it
            // and 22 m up, looking at it.
            g_camera.x = g_spawn.x + 10.0f; g_camera.z = g_spawn.z - 70.0f;
            g_camera.y = g_renderer.world().height(g_camera.x, g_camera.z) + 22.0f;
            g_camera.yaw = 0.15f; g_camera.pitch = -0.42f;
            if (shot_altitude > 0.0) {
                g_camera.y = float(shot_altitude);
                g_camera.pitch = -0.30f;
            }
        }
        if (have_cam) {
            g_camera.x = cam_arg[0]; g_camera.y = cam_arg[1]; g_camera.z = cam_arg[2];
            g_camera.yaw = cam_arg[3]; g_camera.pitch = cam_arg[4];
        }
        {
            const std::string cl = cmdline ? cmdline : "";
            // --ground: the camera's x and z, at eye height on the ground.
            if (cl.find("--ground") != std::string::npos)
                g_camera.y = g_renderer.world().height(g_camera.x, g_camera.z) + 1.7f;
            const size_t ln = cl.find("--lights ");
            if (ln != std::string::npos) scatter_lights(std::atoi(cl.c_str() + ln + 9));
        }
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);

        // --ui "<lua>": bring the UI up, run the code against it (say,
        // menu.open()) and draw it into the still -- the one way to check a
        // document without a person at the window. Without it a shot holds
        // no UI at all.
        {
            const std::string cl = cmdline ? cmdline : "";
            const size_t ui = cl.find("--ui ");
            if (ui != std::string::npos) {
                std::string code;
                size_t p = cl.find_first_not_of(" 	", ui + 5);
                if (p != std::string::npos && cl[p] == '"') {
                    const size_t e = cl.find('"', p + 1);
                    code = cl.substr(p + 1, e == std::string::npos ? std::string::npos : e - p - 1);
                } else if (p != std::string::npos) {
                    code = cl.substr(p, cl.find_first_of(" 	", p) - p);
                }
                g_display.forced = true;   // the still's size is the command line's
                setup_ui(hwnd);
                if (g_ui.ready()) {
                    g_ui.run(code);
                    for (int k = 0; k < 4; ++k) g_ui.update(0.25f);   // past the panel's refresh
                    g_renderer.set_capture_overlay(true);
                }
            }
        }

        // --particle-burst: throw a burst of wood chips in front of the
        // camera and let the still's own warm-up frames fly them.
        //
        // A still cannot show this for the reason --trample cannot show a
        // trail: the thing is MOTION, and nothing moves during a capture.
        // The trample map holds its path down every frame; particles cannot
        // -- re-emitting would stack sixteen bursts instead of flying one --
        // so the clock is what is held open instead. The sixteen frames TAA
        // needs to converge each step the simulation by the override below,
        // which is the only moving part of this.
        if (std::string(cmdline ? cmdline : "").find("--particle-burst") != std::string::npos) {
            g_particle_burst = true;
            // THE AMBIENT FIELD IS OFF FOR THIS, in every capture. Layer C
            // is drawn on the same two targets as the bursts and it MOVES
            // between captures (it runs off the weather's clock, which the
            // burst's frozen simulation does not stop), so its motes land
            // on the drift floor of every pair here: the chips' count went
            // 155 -> 500 the day pollen arrived, for nothing to do with
            // chips. This mode measures the ballistic layer; layer C has
            // `--ambient-test`.
            // 1/20 s a frame over sixteen frames is 0.8 s of flight: long
            // enough for a chip thrown at 2-4 m/s to arc and fall, and
            // tuned so the burst is still IN FRAME when the still is
            // taken. 1/12 was tried for on_hit's sake and the chips landed
            // out of view: the pixel count fell from 204 to 6.
            g_renderer.set_post_dt_override(1.0f / 20.0f);
            g_renderer.set_particle_readback(true);
            g_renderer.set_ambient_field(false);
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const float at[3] = {g_camera.x + fwd[0] * 2.5f, g_camera.y + fwd[1] * 2.5f,
                                 g_camera.z + fwd[2] * 2.5f};
            // Back towards the camera and up, as chips come off an axe.
            const float dir[3] = {-fwd[0] + up[0] * 1.2f, -fwd[1] + up[1] * 1.2f,
                                  -fwd[2] + up[2] * 1.2f};
            g_particle_emitted = g_renderer.emit_particles("wood_chip", at, dir);
            // ...and a spark burst beside it, so the ADDITIVE pass is
            // covered too. Sparks otherwise come only from spark_frame,
            // which a capture never runs -- they would be exactly as
            // unverifiable as the chips were before this mode existed.
            // Several bursts, and CLOSER THAN THE CHIPS, because this
            // burst is the additive pass's only subject and a spark is one
            // to two centimetres across: at the chips' 2.5 m that is a
            // two-pixel dot, and seventy of them come to fewer pixels than
            // two captures of a windy wood differ by on their own (113
            // against a drift floor of 68). At 1.1 m each is four times
            // the area and the margin is an order of magnitude. A fire
            // throws sparks continuously and you stand next to one, so
            // this is not a contrived distance.
            const float sat[3] = {g_camera.x + fwd[0] * 1.1f,
                                  g_camera.y + fwd[1] * 1.1f - 0.25f,
                                  g_camera.z + fwd[2] * 1.1f};
            const float sup[3] = {0.0f, 1.0f, 0.0f};
            for (int b = 0; b < 64; ++b) {
                const int n = g_renderer.emit_particles("spark", sat, sup);
                g_particle_emitted += n;
                g_particle_sparks += n;
            }
            // There WAS a dust burst in front of the camera here, to give
            // the `cloud` draw mode a subject of its own at a size the eye
            // could judge. The dust is gone (it never convinced anybody:
            // see felling.cpp) and the draw mode is in the engine with
            // nothing using it, so there is nothing to photograph. Put a
            // subject back here the day a kind draws as a cloud again --
            // a guard can only see what is in shot.

            // ...and bursts thrown at GROUND THAT IS ACTUALLY THERE, which
            // is what the first version of this got wrong. It threw a burst
            // straight down from the camera's own height and called the
            // chain unverified when nothing landed -- but the default
            // vantage stands 22 m over the spawn, so those chips were still
            // 16 m up when the still was taken. The window is 0.8 s by
            // construction (the burst must stay in frame), so a landing has
            // to be arranged in SPACE rather than waited for in time: find
            // the ground and throw from just above it.
            //
            // Nearest in-frame ground first, marched down the screen's
            // centre column from the bottom edge up -- looking down from a
            // height, the bottom of the frame is the near ground. The site
            // must also be inside the near field's 128 x 64 x 128 m volume,
            // since that is the only thing a particle collides against
            // (sample_env), so a hit further off would not land either.
            float land[3] = {0, 0, 0};
            bool landed = false, in_frame = false;
            // From low in the frame upward, so the NEAREST ground wins:
            // that is what keeps the dust big enough to see and inside the
            // near field's volume. Starting the scan higher was tried and
            // is worse -- at the spawn vantage it moved the site from 15 m
            // out to 26, where grass hides the puffs entirely.
            for (int s = 0; s < 7 && !landed; ++s) {
                const float ny = -0.92f + 0.13f * float(s);
                float d[3];
                for (int k = 0; k < 3; ++k)
                    d[k] = fwd[k] + up[k] * ny * v.tan_half_fov;
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                float hit[3], dist = 0.0f;
                if (g_renderer.aim_terrain(eye, d, 55.0f, hit, dist) && dist > 1.0f) {
                    for (int k = 0; k < 3; ++k) land[k] = hit[k];
                    landed = in_frame = true;
                }
            }
            // No ground in frame within the volume (a view out over the sea,
            // or straight at the sky): fall back to the ground under the
            // camera. The chain is then still exercised -- the readback is
            // what sees it -- but out of shot, and the report says so.
            if (!landed) {
                const float gy = g_renderer.ground_below(g_camera.x, g_camera.z, g_camera.y);
                if (gy < g_camera.y - 0.5f && gy > g_camera.y - 28.0f) {
                    land[0] = g_camera.x; land[1] = gy; land[2] = g_camera.z;
                    landed = true;
                }
            }
            if (landed) {
                // THREE bursts, ~25 chips, because on_hit is a 0.25 chance
                // a chip: one burst of eight leaves a one-in-twelve run
                // with no puff at all, which is a flaky assertion, and
                // twenty-five leaves one in a thousand. 0.9 m up is a fifth
                // of a second's fall, well inside the window.
                const float dat[3] = {land[0], land[1] + 0.9f, land[2]};
                const float ddir[3] = {0.0f, -1.0f, 0.0f};
                for (int b = 0; b < 3; ++b)
                    g_particle_emitted += g_renderer.emit_particles("wood_chip", dat, ddir);

                // ...AND A SHOWER OF SPARKS OVER THE SAME GROUND, which is
                // the group light's own subject (ADR-008 decision 7). A
                // guard can only see what is in shot, and the near-camera
                // spark burst above is 22 m in the air at the default
                // vantage: it lights nothing anyone can measure. These are
                // 0.6 m over real ground, so the pool of light they cast
                // IS the measurement -- the sparks themselves are drawn
                // identically with the light on or off, so what differs
                // between the two captures is only the illumination.
                const float lat[3] = {land[0], land[1] + 0.6f, land[2]};
                const float lup[3] = {0.0f, 1.0f, 0.0f};
                for (int b = 0; b < 40; ++b) {
                    const int n = g_renderer.emit_particles("spark", lat, lup, 0.35f);
                    g_particle_emitted += n;
                    g_particle_sparks += n;
                }
                for (int k = 0; k < 3; ++k) g_particle_lit[k] = lat[k];
                g_particle_lit_ok = in_frame;
            }
            g_particle_landed = landed;
            g_particle_in_frame = in_frame;
            for (int k = 0; k < 3; ++k) g_particle_land[k] = land[k];
            for (int k = 0; k < 3; ++k) g_particle_at[k] = at[k];
        }

        // --dig-row: before the still, one aimed dig of every size, left to
        // right across the view at 60% of its height (smallest on the left),
        // through the same Renderer::dig_aimed the right mouse uses.
        // <shot>.dig.txt says where each landed and what it wrote.
        if (std::string(cmdline ? cmdline : "").find("--dig-row") != std::string::npos) {
            const std::string dp = shot_path + ".dig.txt";
            FILE* df = std::fopen(dp.c_str(), "w");
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
            if (df) std::fprintf(df, "aimed digs from (%.2f, %.2f, %.2f) yaw %.3f pitch %.3f\n",
                                 eye[0], eye[1], eye[2], g_camera.yaw, g_camera.pitch);
            for (int i = 0; i < kDigSizes; ++i) {
                const float px = g_res_w * (0.08f + 0.84f * float(i) / float(kDigSizes - 1));
                const float py = g_res_h * 0.6f;
                const float nx = (px / g_res_w) * 2.0f - 1.0f, ny = 1.0f - (py / g_res_h) * 2.0f;
                float d[3];
                for (int k = 0; k < 3; ++k)
                    d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect + up[k] * ny * v.tan_half_fov;
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                const engine::Renderer::AimedDig r = g_renderer.dig_aimed(eye, d, kDigReach, kDigRadii[i]);
                // What the ray sees now: a dig must have moved the surface
                // back along it, by about the radius.
                float after[3], dist_after = -1.0f;
                g_renderer.aim_terrain(eye, d, kDigReach, after, dist_after);
                if (df) {
                    if (!r.hit) std::fprintf(df, "r %.2f m: pixel (%.0f, %.0f) no ground within %.0f m\n",
                                             kDigRadii[i], px, py, kDigReach);
                    else std::fprintf(df, "r %.2f m: pixel (%.0f, %.0f) hit at %.2f m (%.2f, %.2f, %.2f), "
                                          "centre (%.2f, %.2f, %.2f), %zu voxels, %.2f ms; "
                                          "the ray now meets ground at %.2f m (+%.2f)\n",
                                      kDigRadii[i], px, py, r.dist, r.hit_pos[0], r.hit_pos[1], r.hit_pos[2],
                                      r.centre[0], r.centre[1], r.centre[2], r.voxels, r.ms,
                                      dist_after, dist_after - r.dist);
                }
            }
            if (df) std::fclose(df);
        }

        // --dig-tunnel: a shaft 6 m down at the camera's x, z (2.5 m radius),
        // then a tunnel 22 m along the camera's heading from its floor (1.4 m
        // radius), and the camera moved into the shaft, at eye height off its
        // floor, looking down the tunnel. The scene for light under the
        // ground: sky down the shaft, dark along the tunnel. With --tunnel-up
        // it looks up the shaft instead.
        //
        // --tunnel-len <m> and --tunnel-r <m> its length (22) and radius
        // (1.4); --tunnel-ramp a ramp in from the surface instead of the
        // shaft (walking in from outside: the mouth's light is the open
        // horizon, not a well); --tunnel-inward looks further in, not back;
        // --tunnel-depth <m> how far under the ground its floor is (6).
        if (std::string(cmdline ? cmdline : "").find("--dig-tunnel") != std::string::npos) {
            const std::string tcl = cmdline;
            auto tnum = [&](const char* name, float def) {
                const size_t a = tcl.find(name);
                return a == std::string::npos ? def : float(std::atof(tcl.c_str() + a + std::strlen(name)));
            };
            const float len = tnum("--tunnel-len ", 22.0f), rad = tnum("--tunnel-r ", 1.4f);
            const bool ramp = tcl.find("--tunnel-ramp") != std::string::npos;
            const float x0 = g_camera.x, z0 = g_camera.z;
            const float h0 = g_renderer.world().height(x0, z0);
            const float fx = std::sin(g_camera.yaw), fz = std::cos(g_camera.yaw);
            const float floor_y = h0 - tnum("--tunnel-depth ", 6.0f);
            g_tunnel.dug = true;
            g_tunnel.x0 = x0; g_tunnel.z0 = z0; g_tunnel.fx = fx; g_tunnel.fz = fz;
            g_tunnel.floor_y = floor_y; g_tunnel.h0 = h0;
            if (ramp) {
                // 20 m down from the surface, its floor meeting the tunnel's.
                const float slope = (h0 - floor_y) / 20.0f;
                for (int k = -24; k <= 0; ++k)
                    g_renderer.dig(x0 + fx * float(k), floor_y + rad * 0.65f - slope * float(k), z0 + fz * float(k),
                                   rad, -4.0f, 1);
            } else {
                for (int k = 0; k <= 4; ++k) g_renderer.dig(x0, h0 - 1.5f * float(k), z0, 2.5f, -4.0f, 1);
            }
            for (int k = 0; k <= int(len); ++k)
                g_renderer.dig(x0 + fx * float(k), floor_y + rad * 0.65f, z0 + fz * float(k), rad, -4.0f, 1);
            g_camera.x = x0 - fx * 1.0f;
            g_camera.z = z0 - fz * 1.0f;
            g_camera.y = floor_y + 1.6f;
            g_camera.pitch = std::string(cmdline).find("--tunnel-up") != std::string::npos ? 1.2f : -0.05f;
            // --tunnel-in <m>: stand that far down the tunnel, looking back
            // at its mouth and the lit shaft.
            const size_t ti = std::string(cmdline).find("--tunnel-in ");
            if (ti != std::string::npos) {
                const float m = float(std::atof(cmdline + ti + 12));
                g_camera.x = x0 + fx * m;
                g_camera.z = z0 + fz * m;
                g_camera.y = floor_y + 1.4f;
                if (tcl.find("--tunnel-inward") == std::string::npos) g_camera.yaw += 3.14159265f;
                g_camera.pitch = 0.0f;
            }
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            if (FILE* tf = std::fopen((shot_path + ".tunnel.txt").c_str(), "w")) {
                std::fprintf(tf, "%s at (%.1f, %.1f, %.1f), 6 m deep; tunnel heading (%.2f, %.2f), %.0f m, radius %.1f m; "
                                 "camera (%.2f, %.2f, %.2f) yaw %.3f pitch %.3f\n",
                             ramp ? "ramp" : "shaft", x0, h0, z0, fx, fz, len, rad, g_camera.x, g_camera.y, g_camera.z,
                             g_camera.yaw, g_camera.pitch);
                std::fclose(tf);
            }
        }

        // --dig-burst <n>: a player hammering one spot with small digs --
        // n aimed digs at radii 0.5, 0.75, 1 and 1.5 m in turn, scattered
        // over +-90 px round 60% down the middle of the view by a fixed
        // sequence, so a still of what repeated small edits leave is
        // repeatable. Pair with --mesh-debug 1 to see the skirt curtain.
        {
            const std::string cl = cmdline ? cmdline : "";
            const size_t at = cl.find("--dig-burst ");
            if (at != std::string::npos) {
                const int n = std::atoi(cl.c_str() + at + 12);
                float fwd[3], right[3], up[3];
                g_camera.basis(fwd, right, up);
                const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                const float radii[4] = {0.5f, 0.75f, 1.0f, 1.5f};
                uint32_t h = 0x2545F491u;
                int hits = 0;
                for (int i = 0; i < n; ++i) {
                    h = h * 1664525u + 1013904223u;
                    const float jx = (float(h >> 8) / 16777216.0f - 0.5f) * 180.0f;
                    h = h * 1664525u + 1013904223u;
                    const float jy = (float(h >> 8) / 16777216.0f - 0.5f) * 180.0f;
                    const float px = 0.5f * g_res_w + jx, py = 0.6f * g_res_h + jy;
                    const float nx = (px / g_res_w) * 2.0f - 1.0f, ny = 1.0f - (py / g_res_h) * 2.0f;
                    float d[3];
                    for (int k = 0; k < 3; ++k)
                        d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect + up[k] * ny * v.tan_half_fov;
                    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    for (int k = 0; k < 3; ++k) d[k] /= dl;
                    if (g_renderer.dig_aimed(eye, d, kDigReach, radii[i & 3]).dug) ++hits;
                }
                if (FILE* bf = std::fopen((shot_path + ".dig.txt").c_str(), "a")) {
                    std::fprintf(bf, "burst: %d of %d small digs landed, %zu edited voxels in all\n", hits, n,
                                 g_renderer.edits().edited_voxels());
                    std::fclose(bf);
                }
            }
        }

        bool ok = g_renderer.capture(v, shot_path.c_str(), error);
        // --particle-burst's guard. Nothing else in the engine can see
        // whether a particle was drawn: every other check would stay green
        // with the draw deleted, which is exactly the silence this exists
        // to break.
        if (g_particle_burst) {
            int live = 0;
            float lo = 0.0f, hi = 0.0f, speed = 0.0f;
            const bool got = g_renderer.particle_stats(live, lo, hi, speed);
            const std::string pp = shot_path + ".particles.txt";
            FILE* pf2 = std::fopen(pp.c_str(), "w");
            int bad = 0;
            auto say = [&](bool good, const char* what) {
                if (!good) ++bad;
                if (pf2) std::fprintf(pf2, "  %-4s %s\n", good ? "ok" : "FAIL", what);
            };
            if (pf2) {
                std::fprintf(pf2, "--particle-burst: one burst of wood chips, flown by the\n"
                                  "still's own sixteen warm-up frames at 1/20 s each.\n\n");
                std::fprintf(pf2, "emitted %d at (%.2f, %.2f, %.2f)\n",
                             g_particle_emitted, g_particle_at[0], g_particle_at[1], g_particle_at[2]);
                if (got)
                    std::fprintf(pf2, "live %d, y %.2f to %.2f, mean speed %.2f m/s\n\n",
                                 live, lo, hi, speed);
                else
                    std::fprintf(pf2, "the pool could not be read back\n\n");
            }
            say(g_particle_emitted > 0, "the burst was emitted");
            say(got, "the pool read back");
            say(live > 0, "chips are alive after the flight");
            say(got && live > 0 && lo < g_particle_at[1],
                "at least one fell below where it was thrown");
            say(got && live > 0 && speed > 0.05f, "they are still moving");
            // on_hit (decision 3): a chip that lands throws a dust puff.
            // COUNTED BY KIND, not inferred from a total -- nothing else
            // spawns a dust puff during a capture, and `live - emitted`
            // also moves when a chip's life runs out or a burst is clipped
            // by a budget, so it answered a different question.
            //
            // It is an ASSERTION now, where it was a printed number: with
            // the landing bursts thrown from 0.9 m over real ground, chips
            // land by construction rather than by luck, and ~25 of them at
            // a 0.25 chance leave one run in a thousand with no puff. It
            // only stands down when there was no ground to throw at.
            // AT THE LANDING SITE, within a few metres of it. It was a
            // bare count once, with another burst of the same kind thrown
            // in front of the camera, so it said "yes" whether on_hit had
            // fired or not -- and it did go green with the collision never
            // recorded at all. Nothing else throws grit during a capture
            // (the boot does, and a shot has nobody walking), but the
            // place is the honest test and costs nothing to keep.
            const int puffs = g_renderer.particle_live_kind("grit", g_particle_land, 4.0f);
            if (pf2) {
                if (g_particle_landed)
                    std::fprintf(pf2, "landing bursts thrown at (%.2f, %.2f, %.2f), %s\n",
                                 g_particle_land[0], g_particle_land[1], g_particle_land[2],
                                 g_particle_in_frame ? "in frame" : "under the camera, OUT of frame");
                else
                    std::fprintf(pf2, "no ground within the near field's volume to land on\n");
                std::fprintf(pf2, "%d alive against %d emitted; sparks alive: %d of %d; "
                                  "grit alive: %d in all, %d at the landing site\n",
                             live, g_particle_emitted,
                             g_renderer.particle_live_kind("spark"), g_particle_sparks,
                             g_renderer.particle_live_kind("grit"), puffs);
            }
            if (g_particle_landed)
                say(puffs > 0, "a chip landed and on_hit threw grit");

            // THE PIXELS. Everything above would stay green with the draw
            // call deleted -- the particles would exist, move and fall,
            // unseen -- which is the regression this whole mode is for. So
            // the same scene is shot again with the layer off and the two
            // are compared. Both captures settle the same world from the
            // same state, so what differs is the chips.
            int moved = 0;
            {
                std::vector<unsigned char> a, b2;
                auto slurp = [](const char* path, std::vector<unsigned char>& out) {
                    FILE* f3 = std::fopen(path, "rb");
                    if (!f3) return false;
                    std::fseek(f3, 0, SEEK_END);
                    const long n = std::ftell(f3);
                    std::fseek(f3, 54, SEEK_SET);   // past the BMP header
                    if (n <= 54) { std::fclose(f3); return false; }
                    out.resize(size_t(n - 54));
                    const size_t got2 = std::fread(out.data(), 1, out.size(), f3);
                    std::fclose(f3);
                    return got2 == out.size();
                };
                // AT THREE THRESHOLDS, because the first version of this
                // counted at 8 levels and got 74,976 pixels -- 8% of the
                // frame for seven chips that should cover about a
                // thousand. That count was the two captures' temporal
                // passes drifting, not the chips, and it would have passed
                // with the draw deleted: a guard measuring the wrong thing
                // is worse than none. A lit, opaque chip against terrain
                // moves a pixel by tens of levels; drift does not.
                auto diff = [&](const char* label, const char* with_path, const char* off_path,
                                int& near_lvl, int& mid, int& far_lvl) {
                    near_lvl = mid = far_lvl = 0;
                    std::vector<unsigned char> b3;
                    if (!slurp(with_path, a) || !slurp(off_path, b3) ||
                        a.size() != b3.size())
                        return false;
                    for (size_t i = 0; i + 2 < a.size(); i += 3) {
                        const int d0 = int(a[i]) - b3[i], d1 = int(a[i + 1]) - b3[i + 1],
                                  d2 = int(a[i + 2]) - b3[i + 2];
                        const int e0 = d0 < 0 ? -d0 : d0, e1 = d1 < 0 ? -d1 : d1,
                                  e2 = d2 < 0 ? -d2 : d2;
                        const int m = e0 > e1 ? (e0 > e2 ? e0 : e2) : (e1 > e2 ? e1 : e2);
                        if (m > 8) ++near_lvl;
                        if (m > 32) ++mid;
                        if (m > 96) ++far_lvl;
                    }
                    if (pf2) {
                        std::fprintf(pf2, "\nagainst the same shot %s:\n", label);
                        std::fprintf(pf2, "  %7d pixels differ by more than 8 levels  (mostly drift)\n", near_lvl);
                        std::fprintf(pf2, "  %7d by more than 32\n", mid);
                        std::fprintf(pf2, "  %7d by more than 96 levels\n", far_lvl);
                    }
                    return true;
                };

                // THREE captures, each compared with its NEIGHBOUR, and
                // the order is the whole trick. Successive captures of
                // one scene drift -- exposure, TAA, the clouds' resolve
                // and the near field's lists all keep evolving -- and the
                // drift GROWS with how far apart two captures are: 6
                // pixels over 96 levels between adjacent ones here, 226
                // two apart, which is as much as the chips themselves are
                // worth. Comparing both the first shot measured the
                // additive pass against a floor bigger than its signal,
                // and the check passed with the additive draw deleted.
                //
                //   A  everything on          A vs C: the ADDITIVE pass
                //   C  the additive pass off  C vs B: the CUTOUT pass
                //   B  the layer off
                //
                // so each pair is adjacent and each floor is the small one.
                //
                // AND THE SIMULATION IS FROZEN for C and B. Each capture
                // runs sixteen frames at the override's 1/20 s, so it
                // flies the burst another 0.8 s: without this, C shows the
                // chips somewhere else rather than the same chips without
                // their sparks, and A vs C counted the chips' own movement
                // -- 204 pixels, exactly the chips' number, with no spark
                // among them. dt 0 holds every particle where A left it,
                // so what differs between the three is only what is DRAWN.
                g_renderer.set_post_dt_override(0.0f);
                // THE ADDITIVE PAIR IS SHOT AT NIGHT, and that is forced by
                // what a spark is, not by convenience. A spark reads as an
                // ember only while its own luminance is within a stop or two
                // of where the exposure clips; beside a campfire at night
                // that is tens of nits, and tens of nits against a daylit
                // scene of thousands is nothing AT ANY EXPOSURE -- the ratio
                // is what matters and exposure cannot change it. Real sparks
                // are invisible at noon too. So the guard asks the question
                // where the answer exists: both captures of this pair at
                // 23:00, which is still a controlled A/B.
                //
                // THREE night captures now, not two, because the LIGHT a
                // shower casts (decision 7) is a third thing the layer's
                // own pixels cannot tell from the other two: the sparks
                // are drawn identically whether or not they illuminate
                // anything. Still adjacent in pairs:
                //
                //   N1 everything on          N1 vs N2: the LIGHT
                //   N2 the group light off    N2 vs N3: the ADDITIVE pass
                //   N3 ...and the additive pass off too
                //
                // The spark pair is shot with the light off in BOTH, which
                // changes nothing about it: the additive draw does not read
                // a local light.
                const float was_hour = g_renderer.time_of_day();
                g_renderer.set_time_of_day(23.0f);
                const std::string night_path = shot_path + ".night.bmp";
                std::string e6;
                const bool ok4 = g_renderer.capture(v, night_path.c_str(), e6);
                g_renderer.set_particle_lights(false);
                const std::string nolight_path = shot_path + ".nolight.bmp";
                std::string e7;
                const bool ok5 = g_renderer.capture(v, nolight_path.c_str(), e7);
                g_renderer.set_particles_additive(false);
                const std::string noadd_path = shot_path + ".noadditive.bmp";
                std::string e5;
                const bool ok3 = g_renderer.capture(v, noadd_path.c_str(), e5);
                g_renderer.set_particles_additive(true);
                g_renderer.set_particle_lights(true);
                g_renderer.set_time_of_day(was_hour);

                g_renderer.set_particles(false);
                const std::string off_path = shot_path + ".noparticles.bmp";
                std::string e4;
                const bool ok2 = g_renderer.capture(v, off_path.c_str(), e4);
                g_renderer.set_particles(true);

                // The additive pass ON ITS OWN. Both passes draw into the
                // same two targets, so the layer's own count cannot tell
                // them apart: it read 204 with the additive pass drawing
                // nothing at all, which is how "sparks are authored,
                // simulated and invisible" survived six measurements that
                // each concluded something false about the pipeline.
                int an = 0, amid = 0, afar = 0;
                const bool read_add = ok3 && ok5 &&
                                      diff("at 23:00, with the ADDITIVE pass off (the sparks)",
                                           nolight_path.c_str(), noadd_path.c_str(),
                                           an, amid, afar);
                if (pf2)
                    std::fprintf(pf2, "  (%d sparks emitted)\n", g_particle_sparks);
                say(read_add, "the same scene shot again with the additive pass off");
                say(read_add && afar > 250, "the SPARKS are on the screen");

                // THE GROUP LIGHT (ADR-008 decision 7). Emissive and
                // illuminating are different things, and this pair is the
                // only place the difference shows: the sparks are drawn
                // the same in both captures, so every pixel that moves is
                // ground the shower lit.
                //
                // The UPPER bound matters as much as the lower one. A
                // light bright enough to shift auto-exposure would move
                // the WHOLE frame, which reads as an enormous count and
                // proves nothing about where the light went. A pool of
                // light is local; a metering shift is not.
                int ln = 0, lmid = 0, lfar = 0;
                const bool read_light = ok4 && ok5 &&
                                        diff("at 23:00, with the group light off (the LIGHT)",
                                             night_path.c_str(), nolight_path.c_str(),
                                             ln, lmid, lfar);
                const int frame_px = int(g_res_w) * int(g_res_h);
                if (pf2 && read_light)
                    std::fprintf(pf2, "  the lit pixels are %.1f%% of the frame"
                                      " (a metering shift would be most of it)\n",
                                 100.0 * double(lfar) / double(frame_px ? frame_px : 1));
                if (g_particle_lit_ok) {
                    say(read_light, "the same scene shot again with the group light off");
                    say(read_light && lfar > 200,
                        "the spark shower LIGHTS THE GROUND it is over");
                    say(read_light && lfar < frame_px / 2,
                        "...locally, and not by moving the whole frame's exposure");
                } else if (pf2) {
                    std::fprintf(pf2, "\nno ground in frame to light: the group light is"
                                      " unmeasured this run\n");
                }

                int near_lvl = 0, mid = 0;
                // The chips go back to being the SHOT against the layer
                // off, now that the additive pair has moved to its own
                // pair of night captures: those two are adjacent to each
                // other, and these two are adjacent to each other.
                const bool read_both = ok2 &&
                                       diff("with the layer off (the chips)",
                                            shot_path.c_str(), off_path.c_str(),
                                            near_lvl, mid, moved);
                say(read_both, "the same scene shot again with particles off");
                say(read_both && moved > 50, "the chips are ON THE SCREEN");
            }
            if (pf2) {
                std::fprintf(pf2, "\n%s\n", bad ? "FAILED" : "the draw has something to draw");
                std::fprintf(pf2, "\nThis is the one check in the engine that would go red if\n"
                                  "the particle draw were deleted: every other test passes\n"
                                  "with particles simulating unseen. What it does not judge is\n"
                                  "whether they look right -- that is still the eye's.\n");
                std::fclose(pf2);
            }
            g_particle_fail = bad;
        }
        // --ambient-test: layer C's own guard (ADR-008 phase 5).
        //
        // Two things have to be true of an ambient field and neither is
        // visible in one still. It must DRAW -- the whole layer could be
        // simulating nothing, as the ballistic one did for a day -- and it
        // must STAND IN THE WORLD while the camera moves. The second is
        // the failure that matters: a field spawned relative to the camera
        // looks almost right in a still and is obviously wrong the moment
        // anyone walks, because the motes travel with you.
        //
        // So: four captures. At the camera and a metre to its right, each
        // with the field and without it. Differencing a pair gives that
        // view's MOTE MASK; the two masks are then compared. A field that
        // rides along with the camera puts its motes at the same pixels
        // from both places and the masks overlap almost entirely; a field
        // standing in the world is seen past by a metre, and the near
        // motes -- which are the big, bright ones -- move most. The
        // mutation is in the tree: BIOMES_AMBIENT_FOLLOW=1.
        if (std::string(cmdline ? cmdline : "").find("--ambient-test") != std::string::npos) {
            const engine::AmbientField& af = g_renderer.ambient_field();
            const std::string ap = shot_path + ".ambient.txt";
            FILE* afp = std::fopen(ap.c_str(), "w");
            int bad = 0;
            auto say = [&](bool good, const char* what) {
                if (!good) ++bad;
                if (afp) std::fprintf(afp, "  %-4s %s\n", good ? "ok" : "FAIL", what);
            };
            auto slurp = [](const std::string& path, std::vector<unsigned char>& out) {
                FILE* f3 = std::fopen(path.c_str(), "rb");
                if (!f3) return false;
                std::fseek(f3, 0, SEEK_END);
                const long n = std::ftell(f3);
                std::fseek(f3, 54, SEEK_SET);
                if (n <= 54) { std::fclose(f3); return false; }
                out.resize(size_t(n - 54));
                const size_t got = std::fread(out.data(), 1, out.size(), f3);
                std::fclose(f3);
                return got == out.size();
            };
            if (afp) {
                std::fprintf(afp, "--ambient-test: layer C (ADR-008 phase 5), from (%.1f, %.1f, %.1f)\n\n",
                             g_camera.x, g_camera.y, g_camera.z);
                std::fprintf(afp, "%u motes drawn%s\n", af.live(),
                             std::getenv("BIOMES_AMBIENT_FOLLOW") ? "  (BIOMES_AMBIENT_FOLLOW: the mutant)" : "");
                for (size_t i = 0; i < af.states().size(); ++i)
                    std::fprintf(afp, "  %-12s density %.3f -> %u motes\n", af.states()[i].id.c_str(),
                                 af.states()[i].density, af.states()[i].live);
            }
            const std::string pa = shot_path + ".amb_a.bmp", pa0 = shot_path + ".amb_a_off.bmp";
            const std::string pb = shot_path + ".amb_b.bmp", pb0 = shot_path + ".amb_b_off.bmp";
            std::string ea;
            bool got = g_renderer.capture(v, pa.c_str(), ea);
            g_renderer.set_ambient_field(false);
            got = g_renderer.capture(v, pa0.c_str(), ea) && got;
            g_renderer.set_ambient_field(true);
            // A METRE TO THE RIGHT, and nothing else changed: same clock,
            // same weather, same look direction.
            float fwd[3], right[3], up2[3];
            g_camera.basis(fwd, right, up2);
            const float was[3] = {g_camera.x, g_camera.y, g_camera.z};
            g_camera.x += right[0]; g_camera.y += right[1]; g_camera.z += right[2];
            engine::ViewConstants v2 = {};
            fill_view(g_camera, g_res_w, g_res_h, v.time, v2);
            got = g_renderer.capture(v2, pb.c_str(), ea) && got;
            g_renderer.set_ambient_field(false);
            got = g_renderer.capture(v2, pb0.c_str(), ea) && got;
            g_renderer.set_ambient_field(true);
            g_camera.x = was[0]; g_camera.y = was[1]; g_camera.z = was[2];

            std::vector<unsigned char> A, A0, B, B0;
            const bool read = got && slurp(pa, A) && slurp(pa0, A0) && slurp(pb, B) && slurp(pb0, B0) &&
                              A.size() == A0.size() && B.size() == B0.size() && A.size() == B.size();
            // The two mote masks, and HOW WELL THEY LINE UP AT EACH SHIFT.
            //
            // The first version compared them at zero shift and asked for
            // little overlap. It did not work: 0.025 against the mutant's
            // 0.113, which is no separation worth a threshold -- a mote's
            // coverage is stochastic and its shading depends on where it
            // is, so even a field riding along with the camera does not
            // repaint the same pixels. What separates them is not HOW MUCH
            // the masks overlap but WHERE: a field that travels with the
            // camera lines up best at zero shift by construction, and a
            // field standing in the world lines up nowhere in particular,
            // because every mote moves by its own parallax. Measured:
            // 0.025 at zero against 0.057 sixteen pixels across for the
            // real one, 0.113 against 0.070 for the mutant.
            const int W = int(g_res_w), H = int(g_res_h);
            std::vector<unsigned char> ma;
            std::vector<int> b_pts;
            size_t na = 0, nb = 0;
            if (read && size_t(W) * size_t(H) * 3 == A.size()) {
                ma.assign(size_t(W) * size_t(H), 0);
                for (int i = 0; i < W * H; ++i) {
                    auto moved = [&](const std::vector<unsigned char>& x,
                                     const std::vector<unsigned char>& y) {
                        const size_t o = size_t(i) * 3;
                        const int d0 = std::abs(int(x[o]) - int(y[o]));
                        const int d1 = std::abs(int(x[o + 1]) - int(y[o + 1]));
                        const int d2 = std::abs(int(x[o + 2]) - int(y[o + 2]));
                        return (d0 > d1 ? (d0 > d2 ? d0 : d2) : (d1 > d2 ? d1 : d2)) > 24;
                    };
                    if (moved(A, A0)) { ma[size_t(i)] = 1; ++na; }
                    if (moved(B, B0)) { ++nb; b_pts.push_back(i); }
                }
            }
            const size_t least = na < nb ? na : nb;
            auto overlap_at = [&](int dx, int dy) {
                size_t n = 0;
                for (size_t q = 0; q < b_pts.size(); ++q) {
                    const int x = (b_pts[q] % W) + dx, y = (b_pts[q] / W) + dy;
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    n += ma[size_t(y) * size_t(W) + size_t(x)];
                }
                return least ? double(n) / double(least) : 1.0;
            };
            double o_zero = 1.0, o_best = 0.0;
            int bx = 0, by = 0;
            if (least) {
                o_zero = overlap_at(0, 0);
                for (int dy = -6; dy <= 6; ++dy)
                    for (int dx = -32; dx <= 32; ++dx) {
                        if (!dx && !dy) continue;
                        const double o = overlap_at(dx, dy);
                        if (o > o_best) { o_best = o; bx = dx; by = dy; }
                    }
            }
            if (afp) {
                std::fprintf(afp, "\nmote pixels: %zu from here, %zu from a metre right\n", na, nb);
                std::fprintf(afp, "the masks line up %.4f at no shift at all, and %.4f at their"
                                  " best shift (%d, %d)\n\n", o_zero, o_best, bx, by);
            }
            say(read, "four captures taken and read back");
            say(af.live() > 0, "the density field at this camera asks for motes");
            say(read && na > 150 && nb > 150, "motes are ON THE SCREEN from both places");
            say(read && o_zero < o_best,
                "...and they STAYED IN THE WORLD: the two views line up no better at zero shift "
                "than anywhere else, where a field riding the camera lines up there best");
            if (afp) {
                std::fprintf(afp, "\n%s\n", bad ? "FAILED" : "the field is drawn and world-locked");
                std::fprintf(afp, "\nWhat this cannot see: whether a mote is in the RIGHT place,\n"
                                  "only that it is not in the camera's. The closed form is in\n"
                                  "ambient.hlsl and BIOMES_AMBIENT_FOLLOW is its mutant.\n");
                std::fclose(afp);
            }
            g_particle_fail += bad;
        }
        // --dig-play <n>: after the still has settled, n frames of play (a
        // simulated 1/60 s each) with a small dig at the view's middle every
        // sixth, each frame timed on the wall clock with its dig: what digging
        // costs while the world runs -- the sky-access flood forgetting and
        // searching again (sky_access.h). <shot>.digplay.txt.
        {
            const std::string cl = cmdline ? cmdline : "";
            const size_t at = cl.find("--dig-play ");
            if (ok && at != std::string::npos) {
                const int n = std::atoi(cl.c_str() + at + 11);
                float fwd[3], right[3], up[3];
                g_camera.basis(fwd, right, up);
                const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                const engine::SkyAccess& sa = g_renderer.near_field().sky_access();
                const unsigned long long s0 = sa.searches(), c0 = sa.cells_searched(), r0 = sa.cells_reset();
                const double m0 = sa.ms();
                std::vector<double> ms;
                uint32_t h = 0x9E3779B9u;
                int hits = 0;
                float t = 0.0f;
                LARGE_INTEGER qf;
                QueryPerformanceFrequency(&qf);
                for (int i = 0; i < n; ++i) {
                    LARGE_INTEGER q0, q1;
                    QueryPerformanceCounter(&q0);
                    if (i % 6 == 0) {
                        h = h * 1664525u + 1013904223u;
                        const float jx = (float(h >> 8) / 16777216.0f - 0.5f) * 120.0f;
                        h = h * 1664525u + 1013904223u;
                        const float jy = (float(h >> 8) / 16777216.0f - 0.5f) * 120.0f;
                        const float nx = jx / (0.5f * g_res_w), ny = -jy / (0.5f * g_res_h);
                        float d[3];
                        for (int k = 0; k < 3; ++k)
                            d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect + up[k] * ny * v.tan_half_fov;
                        const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        for (int k = 0; k < 3; ++k) d[k] /= dl;
                        if (g_renderer.dig_aimed(eye, d, kDigReach, 1.0f).dug) ++hits;
                    }
                    t += 1.0f / 60.0f;
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    g_renderer.step_offscreen(v);
                    QueryPerformanceCounter(&q1);
                    ms.push_back(double(q1.QuadPart - q0.QuadPart) * 1000.0 / double(qf.QuadPart));
                }
                g_renderer.flush();
                std::vector<double> sorted = ms;
                std::sort(sorted.begin(), sorted.end());
                double sum = 0.0;
                for (double x : ms) sum += x;
                if (FILE* df = std::fopen((shot_path + ".digplay.txt").c_str(), "w")) {
                    std::fprintf(df, "dig play: %d frames, %d of %d digs landed\n", n, hits, (n + 5) / 6);
                    if (!sorted.empty())
                        std::fprintf(df, "frame (wall clock, dig included): mean %.2f ms, 99th %.2f ms, worst %.2f ms\n",
                                     sum / double(ms.size()), sorted[(sorted.size() * 99) / 100], sorted.back());
                    std::fprintf(df, "sky access over it: %llu searches, %llu cells searched, %llu cells forgotten, %.0f ms "
                                     "on its thread; %zu requests still queued at the end\n",
                                 sa.searches() - s0, sa.cells_searched() - c0, sa.cells_reset() - r0, sa.ms() - m0,
                                 sa.queued());
                    std::fclose(df);
                }
            }
        }
        // --adapt-test (with --dig-tunnel): the eye's adaptation, timed. From
        // 10 m outside the tunnel's entrance in daylight (3 s), down it and
        // 20 m in at walking pace, holding there for 75 s, then back out --
        // every frame a simulated 1/30 s, so the curve does not depend on how
        // fast this renders. build/adapt_test.txt: time, where, the meter's
        // target and the adapted EV100, every 0.1 s.
        if (ok && g_tunnel.dug && std::string(cmdline).find("--adapt-test") != std::string::npos) {
            const float step = 1.0f / 30.0f;
            g_renderer.set_post_dt_override(step);
            FILE* af = std::fopen("build/adapt_test.txt", "w");
            if (af) std::fprintf(af, "t_s  phase  metres_in  target_EV100  adapted_EV100  light_presence  p10_nits  p90_nits\n");
            const TestTunnel& tt = g_tunnel;
            // Where the camera is, metres along the tunnel's axis from its
            // entrance (negative: back up the ramp and out on the surface).
            auto place = [&](float m) {
                g_camera.x = tt.x0 + tt.fx * m;
                g_camera.z = tt.z0 + tt.fz * m;
                const float ground = g_renderer.world().height(g_camera.x, g_camera.z);
                const float in_tunnel = tt.floor_y + 1.4f;
                // On the ramp the floor rises 1/20 of the depth a metre.
                const float ramp = tt.floor_y + 1.4f + (tt.h0 - tt.floor_y) * (-m / 20.0f);
                g_camera.y = m >= 0.0f ? in_tunnel : (m > -20.0f ? ramp : ground + 1.6f);
                g_camera.yaw = std::atan2(tt.fx, tt.fz);
                g_camera.pitch = -0.05f;
            };
            float t = 0.0f;
            int frame = 0;
            auto run = [&](const char* phase, float seconds, float from, float to) {
                const int n = int(seconds / step + 0.5f);
                for (int i = 0; i < n; ++i) {
                    const float m = from + (to - from) * (float(i + 1) / float(n));
                    place(m);
                    t += step;
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    g_renderer.step_offscreen(v);
                    const float* ex = g_renderer.live_exposure();
                    if (af)
                        std::fprintf(af, "%6.2f  %-5s  %6.1f  %6.2f  %6.2f  %4.2f  %8.4f %8.4f\n", t, phase, m,
                                     ex[3] + 3.0f, ex[2], g_renderer.light_presence(), ex[4], ex[5]);
                    ++frame;
                }
            };
            run("out", 3.0f, -30.0f, -30.0f);     // on the surface, adapted to the day
            run("in", 6.0f, -30.0f, 20.0f);       // down the ramp and in, ~8 m/s
            run("hold", 75.0f, 20.0f, 20.0f);     // standing 20 m in
            run("back", 6.0f, 20.0f, -30.0f);     // out again
            run("out", 4.0f, -30.0f, -30.0f);
            if (af) std::fclose(af);
            g_renderer.set_post_dt_override(-1.0f);
        }

        // --mushroom-test: the cluster of glowing mushrooms nearest the
        // still's camera, seen from a metre over it (build/mushroom_before.bmp),
        // then picked one by one by aiming the camera's ray at each cap as E
        // would, and seen again (build/mushroom_after.bmp). The light that
        // cluster gave goes with them. build/mushroom_test.txt says what.
        {
            const std::string cl = cmdline ? cmdline : "";
            if (ok && cl.find("--mushroom-test") != std::string::npos) {
                engine::GlowMushrooms& gm = g_renderer.mushrooms();
                FILE* mf = std::fopen("build/mushroom_test.txt", "w");
                const float p[3] = {g_camera.x, g_camera.y, g_camera.z};
                float c[3];
                if (!gm.nearest(p, c)) {
                    if (mf) std::fprintf(mf, "no cluster populated near (%.1f, %.1f, %.1f)\n", p[0], p[1], p[2]);
                } else {
                    g_camera.x = c[0] - 0.9f; g_camera.y = c[1] + 1.0f; g_camera.z = c[2];
                    g_camera.yaw = 1.5708f; g_camera.pitch = -0.85f;   // +x, towards it
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    ok = g_renderer.capture(v, "build/mushroom_before.bmp", error);
                    std::vector<engine::LocalLight> lit;
                    gm.lights(v.cam_pos, lit);
                    std::vector<float> caps;
                    gm.targets_near(c, 1.5f, caps);
                    const size_t before = gm.picked();
                    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                    // A ray at nothing first: straight up, into the roof.
                    const float upd[3] = {0.0f, 1.0f, 0.0f};
                    const bool miss = g_renderer.pick_mushroom(eye, upd, eye, kPickReach);
                    int aimed = 0, got = 0;
                    for (size_t k = 0; k + 2 < caps.size(); k += 3) {
                        float d[3] = {caps[k] - eye[0], caps[k + 1] - eye[1], caps[k + 2] - eye[2]};
                        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                        for (int q = 0; q < 3; ++q) d[q] /= l;
                        ++aimed;
                        if (g_renderer.pick_mushroom(eye, d, eye, kPickReach)) ++got;
                    }
                    std::vector<engine::LocalLight> lit_after;
                    gm.lights(v.cam_pos, lit_after);
                    float lm0 = 0.0f, lm1 = 0.0f;
                    for (const engine::LocalLight& l : lit) lm0 += l.lumens;
                    for (const engine::LocalLight& l : lit_after) lm1 += l.lumens;
                    if (ok) ok = g_renderer.capture(v, "build/mushroom_after.bmp", error);
                    if (mf)
                        std::fprintf(mf, "cluster at (%.1f, %.1f, %.1f), camera (%.2f, %.2f, %.2f)\n"
                                         "a ray at the roof picked %s; aimed at %d caps within 1.5 m, picked %d "
                                         "(total picked %zu -> %zu)\n"
                                         "cluster lights within reach: %zu (%.1f lm) before, %zu (%.1f lm) after\n",
                                     c[0], c[1], c[2], eye[0], eye[1], eye[2], miss ? "ONE (wrong)" : "nothing",
                                     aimed, got, before, gm.picked(), lit.size(), lm0, lit_after.size(), lm1);
                }
                if (mf) std::fclose(mf);
            }
        }

        // --cave-walk <k>: the k-th placed cave nearest the still's camera,
        // walked into as play would -- never settled. From 50 m outside the
        // mouth, along the capsules' axis to the chamber's middle at 3 m/s,
        // every frame a simulated 1/30 s. build/cave_walk.txt logs where,
        // the meter's 10th/90th percentiles in nits and the adapted EV100
        // every frame; build/cavewalk_NN.bmp is a raw frame every 1.5 s.
        {
            const std::string cl = cmdline ? cmdline : "";
            const size_t cw = cl.find("--cave-walk ");
            const worldgen::SeedWorld& sw = g_renderer.world().world();
            if (ok && cw != std::string::npos && !sw.caves.empty()) {
                const int want = std::atoi(cl.c_str() + cw + 12);
                std::vector<std::pair<float, size_t> > order;
                for (size_t i = 0; i < sw.caves.size(); ++i) {
                    const float dx = sw.caves[i].x - g_camera.x, dz = sw.caves[i].z - g_camera.z;
                    order.push_back(std::make_pair(dx * dx + dz * dz, i));
                }
                std::sort(order.begin(), order.end());
                const worldgen::SeedWorld::Cave& c = sw.caves[order[size_t(want) % order.size()].second];
                // The path: outside, the mouth at eye height, then every
                // tunnel capsule's far end (the last three capsules are the
                // chamber's own), then the chamber's middle.
                std::vector<float> px, py, pz;
                auto add = [&](float x, float y, float z) { px.push_back(x); py.push_back(y); pz.push_back(z); };
                const float ox = c.x - c.hx * 50.0f, oz = c.z - c.hz * 50.0f;
                add(ox, g_renderer.world().height(ox, oz) + 1.6f, oz);
                add(c.x, c.y + 1.6f, c.z);
                for (int k = 1; k < c.seg_count - 3; ++k) {
                    const worldgen::SeedWorld::EntranceSeg& e = sw.entrances[size_t(c.seg_begin + k)];
                    add(e.bx, e.by, e.bz);
                }
                add(c.cx, c.floor_y + 1.6f, c.cz);
                const float step = 1.0f / 30.0f, speed = 3.0f;
                g_renderer.set_post_dt_override(step);
                g_renderer.set_capture_raw(true);
                FILE* wf = std::fopen("build/cave_walk.txt", "w");
                if (wf) std::fprintf(wf, "cave %s, mouth (%.1f, %.1f, %.1f), floor %.1f m down, %zu path points\n"
                                         "t_s  metres  x y z  target_EV100  adapted_EV100  p10_nits  p90_nits  frame\n",
                                     g_renderer.world().table()[size_t(c.biome)].name.c_str(), c.x, c.y, c.z,
                                     c.y - c.floor_y, px.size());
                float t = 0.0f, walked = 0.0f, next_shot = 0.0f;
                int shot = 0;
                for (size_t k = 0; k + 1 < px.size() && ok; ++k) {
                    const float dx = px[k + 1] - px[k], dy = py[k + 1] - py[k], dz = pz[k + 1] - pz[k];
                    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                    const int n = (std::max)(1, int(len / (speed * step) + 0.5f));
                    const float hl = std::sqrt(dx * dx + dz * dz);
                    for (int i = 0; i < n && ok; ++i) {
                        const float u = float(i + 1) / float(n);
                        g_camera.x = px[k] + dx * u; g_camera.y = py[k] + dy * u; g_camera.z = pz[k] + dz * u;
                        if (hl > 0.1f) g_camera.yaw = std::atan2(dx, dz);
                        g_camera.pitch = hl > 0.1f ? 0.6f * std::atan2(dy, hl) : 0.0f;
                        t += step;
                        walked += len / float(n);
                        fill_view(g_camera, g_res_w, g_res_h, t, v);
                        int saved = -1;
                        if (t >= next_shot) {
                            char p[64];
                            std::snprintf(p, sizeof p, "build/cavewalk_%02d.bmp", shot);
                            ok = g_renderer.capture(v, p, error);
                            saved = shot++;
                            next_shot += 1.5f;
                        } else {
                            g_renderer.step_offscreen(v);
                        }
                        const float* ex = g_renderer.live_exposure();
                        if (wf)
                            std::fprintf(wf, "%6.2f %6.1f  %.1f %.1f %.1f  %6.2f %6.2f  %9.5f %9.5f  %d\n", t, walked,
                                         g_camera.x, g_camera.y, g_camera.z, ex[3] + 3.0f, ex[2], ex[4], ex[5], saved);
                    }
                }
                if (wf) std::fclose(wf);
                g_renderer.set_capture_raw(false);
                g_renderer.set_post_dt_override(-1.0f);
            }
        }

        // --clock-jump <hours> [seconds] [ramp]: how fast the light under the
        // ground follows the clock. After the still, 2 s at its hour, then the
        // clock jumps to <hours> -- or with [ramp] seconds, runs there
        // evenly over them, as H does -- and holds for [seconds] (10) after
        // it. Every frame a
        // simulated 1/30 s, the camera still. build/time_jump.txt: time, hour,
        // the meter's target and adapted EV100, its 10th and 90th percentiles
        // in nits (exposure-independent), every frame.
        {
            const std::string cl = cmdline ? cmdline : "";
            const size_t tj = cl.find("--clock-jump ");
            if (ok && tj != std::string::npos) {
                float to = 23.0f, secs = 10.0f, ramp = 0.0f;
                std::sscanf(cl.c_str() + tj + 13, "%f %f %f", &to, &secs, &ramp);
                if (secs <= 0.0f || secs > 300.0f) secs = 10.0f;
                const float step = 1.0f / 30.0f;
                g_renderer.set_post_dt_override(step);
                FILE* jf = std::fopen("build/time_jump.txt", "w");
                if (jf) std::fprintf(jf, "t_s  hour  target_EV100  adapted_EV100  p10_nits  p90_nits\n");
                float t = 0.0f;
                auto run = [&](float seconds) {
                    const int n = int(seconds / step + 0.5f);
                    for (int i = 0; i < n; ++i) {
                        t += step;
                        fill_view(g_camera, g_res_w, g_res_h, t, v);
                        g_renderer.step_offscreen(v);
                        const float* ex = g_renderer.live_exposure();
                        if (jf)
                            std::fprintf(jf, "%6.3f  %5.2f  %6.2f  %6.2f  %9.5f %9.5f\n", t, g_renderer.time_of_day(),
                                         ex[3] + 3.0f, ex[2], ex[4], ex[5]);
                    }
                };
                run(2.0f);
                if (ramp > 0.0f) {
                    // Forward through midnight if need be, as the clock runs.
                    const float from = g_renderer.time_of_day();
                    const float span = std::fmod(to - from + 24.0f, 24.0f);
                    const int n = int(ramp / step + 0.5f);
                    for (int i = 0; i < n; ++i) {
                        g_renderer.set_time_of_day(from + span * float(i + 1) / float(n));
                        run(step);
                    }
                }
                g_renderer.set_time_of_day(to);
                run(secs);
                if (jf) std::fclose(jf);
                g_renderer.set_post_dt_override(-1.0f);
            }
        }

        // --write-snapshot: the still's scene as an F8 snapshot (the window's
        // key, headless), its folder named in build/last_snapshot.txt.
        if (ok && std::string(cmdline).find("--write-snapshot") != std::string::npos) {
            const std::string dir = write_snapshot(v);
            if (FILE* lf = std::fopen("build/last_snapshot.txt", "w")) {
                std::fprintf(lf, "%s\n", dir.c_str());
                std::fclose(lf);
            }
        }
        {
            // --shake <frames> [raw]: a still camera through a session's
            // worth of frames with the clock running, then `raw`
            // consecutive raw frames (8 by default), build/shake_000.bmp
            // onward, to measure whether the image moves while the camera
            // does not.
            // EIGHT CANNOT SEE A PERIOD, which is why the second number
            // exists (2026-12-03). A built scene's per-frame change turned
            // out to be a deterministic waveform rather than noise -- the
            // same shape at every loop gain, untouched by sixteen times
            // the probes' memory -- and eight samples cannot say what its
            // period is, which is the one thing that names the cadence
            // driving it.
            const std::string cl = cmdline ? cmdline : "";
            const size_t sk = cl.find("--shake ");
            if (ok && sk != std::string::npos) {
                const int n = std::atoi(cl.c_str() + sk + 8);
                int raw_n = 8;
                {
                    // The optional second number, on --shake's own argument
                    // and nothing else's: step past the first integer and
                    // read one more if it is there.
                    const char* q = cl.c_str() + sk + 8;
                    while (*q == ' ') ++q;
                    while (*q >= '0' && *q <= '9') ++q;
                    while (*q == ' ') ++q;
                    if (*q >= '0' && *q <= '9') raw_n = std::atoi(q);
                }
                raw_n = raw_n < 1 ? 1 : (raw_n > 256 ? 256 : raw_n);
                float t = 0.0f;
                // Per frame: what the streamer did with the camera still.
                FILE* sl = std::fopen("build/shake.txt", "w");
                if (sl) std::fprintf(sl, "frame meshed pending held fading_in resident free\n");
                auto log_frame = [&](int i) {
                    if (!sl) return;
                    const engine::FrameStats s = g_renderer.stats();
                    const engine::Streamer& sm = g_renderer.streamer();
                    std::fprintf(sl, "%d %u %zu %zu %zu %zu %zu\n", i, s.meshed_this_frame, s.pending,
                                 sm.held_count(), sm.fading_in_count(), s.resident, s.free_slots);
                };
                for (int i = 0; i < n; ++i) {
                    t += 1.0f / 60.0f;
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    g_renderer.step_offscreen(v);
                    log_frame(i);
                }
                g_renderer.set_capture_raw(true);
                for (int i = 0; i < raw_n && ok; ++i) {
                    t += 1.0f / 60.0f;
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    char p[64];
                    std::snprintf(p, sizeof p, "build/shake_%03d.bmp", i);
                    ok = g_renderer.capture(v, p, error);
                    log_frame(n + i);
                }
                g_renderer.set_capture_raw(false);
                if (sl) std::fclose(sl);
            }
        }
        {
            // --gpu-profile [frames]: where a still's GPU time goes, pass by
            // pass, and how much the tree pass overdraws. Writes
            // <shot>.gpu.txt and <shot>.overdraw.bmp. The camera stays still
            // and the clock runs, as in --shake.
            const std::string cl = cmdline ? cmdline : "";
            const size_t gp = cl.find("--gpu-profile");
            if (ok && gp != std::string::npos) {
                int n = 120;
                {
                    const size_t q = cl.find_first_not_of(" \t", gp + 13);
                    if (q != std::string::npos && cl[q] != '-') n = std::atoi(cl.c_str() + q);
                    if (n < 8) n = 120;
                }
                engine::GpuProfiler& prof = g_renderer.profiler();
                float t = 0.0f;
                auto run = [&](int frames) {
                    for (int i = 0; i < frames; ++i) {
                        t += 1.0f / 60.0f;
                        fill_view(g_camera, g_res_w, g_res_h, t, v);
                        g_renderer.step_offscreen(v);
                    }
                };
                run(30);   // settle the streamers, the history, the exposure
                // The frame as it runs: first and last marks only.
                g_renderer.set_profiling(true);
                prof.set_detail(false);
                prof.reset(2);
                LARGE_INTEGER w0, w1, wf;
                QueryPerformanceFrequency(&wf);
                QueryPerformanceCounter(&w0);
                run(n);
                g_renderer.flush();
                QueryPerformanceCounter(&w1);
                const double wall_ms = double(w1.QuadPart - w0.QuadPart) * 1000.0 / double(wf.QuadPart) / n;
                prof.harvest_all();
                const unsigned whole_frames = prof.frames();
                const double whole_ms = whole_frames ? prof.total_ms() / whole_frames : 0.0;
                // Pass by pass, serialised.
                prof.set_detail(true);
                prof.reset(2);
                const unsigned long long nf_probes0 = g_renderer.near_field().probes_traced();
                run(n);
                const double nf_probes_frame = double(g_renderer.near_field().probes_traced() - nf_probes0) / n;
                g_renderer.flush();
                prof.harvest_all();
                g_renderer.set_profiling(false);
                const unsigned pf = prof.frames() ? prof.frames() : 1u;
                const double W = g_res_w, H = g_res_h;
                const std::string gpath = shot_path + ".gpu.txt";
                FILE* gf = std::fopen(gpath.c_str(), "w");
                if (gf) {
                    std::fprintf(gf, "gpu profile: %.0f x %.0f, camera (%.1f, %.1f, %.1f) yaw %.2f pitch %.2f, %d frames each\n",
                                 W, H, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch, n);
                    std::fprintf(gf, "frame, as it runs (first to last mark, passes overlapping): %.3f ms over %u frames\n",
                                 whole_ms, whole_frames);
                    std::fprintf(gf, "frame, wall clock (CPU and GPU, a still's frame waits for the GPU): %.3f ms\n",
                                 wall_ms);
                    std::fprintf(gf, "frame, every pass serialised by a barrier:                  %.3f ms over %u frames\n\n",
                                 prof.total_ms() / pf, prof.frames());
                    std::fprintf(gf, "near field: %.0f probes listed by the CPU a frame%s; live, traced every frame: %u fine, %u coarse\n\n",
                                 nf_probes_frame, std::getenv("BIOMES_NF_PLAY") ? " (BIOMES_NF_PLAY: play's schedule)" : "",
                                 g_renderer.near_field().live_fine(), g_renderer.near_field().live_coarse());
                    {
                        const engine::SkyAccess& sa = g_renderer.near_field().sky_access();
                        std::fprintf(gf, "sky access: %zu bricks, %llu searches, %llu cells searched (%llu answered "
                                         "no sky), %llu evaluated, %.0f ms of CPU in all; the camera %d m from the "
                                         "sky by path (255 none), darkness %.3f; %d blocks not answered yet\n\n",
                                     sa.bricks(), sa.searches(), sa.cells_searched(), sa.cells_no_sky(),
                                     sa.cells_evaluated(), sa.ms(), g_renderer.near_field().camera_sky_dist(),
                                     g_renderer.near_field().camera_dark(), g_renderer.near_field().sky_unlabelled());
                        std::fprintf(gf, "sky access, camera cell: state %d, its column's sky floor %d\n\n",
                                     sa.dbg_cam_st_.load(), sa.dbg_cam_floor_.load());
                    }
                    std::fprintf(gf, "%-58s %9s %9s %7s\n", "pass (named by the mark that ends it)", "ms/frame", "max ms", "frames");
                    double sum = 0.0;
                    const std::vector<std::pair<std::string, engine::GpuProfiler::Segment> > segs = prof.ordered_segments();
                    for (size_t i = 0; i < segs.size(); ++i) {
                        const double ms = segs[i].second.ms / pf;
                        sum += ms;
                        std::fprintf(gf, "%-58s %9.3f %9.3f %7u\n", segs[i].first.c_str(), ms, segs[i].second.ms_max,
                                     segs[i].second.frames);
                    }
                    // Groups, for the headline.
                    double g_trees = 0.0, g_shadow_trees = 0.0, g_shadow_terrain = 0.0, g_foliage = 0.0, g_terrain = 0.0;
                    for (size_t i = 0; i < segs.size(); ++i) {
                        const std::string& nm = segs[i].first;
                        const double ms = segs[i].second.ms / pf;
                        if (nm.compare(0, 6, "trees ") == 0) g_trees += ms;
                        if (nm.compare(0, 8, "shadow c") == 0 && nm.find("trees") != std::string::npos) g_shadow_trees += ms;
                        if (nm.compare(0, 8, "shadow c") == 0 && nm.find("terrain") != std::string::npos) g_shadow_terrain += ms;
                        if (nm == "foliage") g_foliage += ms;
                        if (nm == "terrain") g_terrain += ms;
                    }
                    std::fprintf(gf, "\nsum of passes %.3f ms. Groups: trees (camera) %.3f ms; tree shadow casters %.3f ms; "
                                     "terrain + rocks shadow casters %.3f ms; foliage %.3f ms; terrain %.3f ms\n",
                                 sum, g_trees, g_shadow_trees, g_shadow_terrain, g_foliage, g_terrain);
                    std::fprintf(gf, "\npipeline statistics, per frame it ran (PS invocations: the overdraw PAID, after early depth)\n");
                    std::fprintf(gf, "%-28s %12s %12s %12s %14s %10s %7s\n", "draws", "VS inv", "prims in", "prims raster",
                                 "PS invocations", "per pixel", "frames");
                    const std::vector<std::pair<std::string, engine::GpuProfiler::Stat> > sts = prof.ordered_stats();
                    for (size_t i = 0; i < sts.size(); ++i) {
                        const engine::GpuProfiler::Stat& st2 = sts[i].second;
                        const double f = st2.frames ? double(st2.frames) : 1.0;
                        std::fprintf(gf, "%-28s %12.0f %12.0f %12.0f %14.0f %10.3f %7u\n", sts[i].first.c_str(), st2.vs / f,
                                     st2.ia_prims / f, st2.c_prims / f, st2.ps / f, st2.ps / f / (W * H), st2.frames);
                    }
                }
                // One frame through the counting shaders.
                std::vector<uint32_t> od;
                std::string oerr;
                if (g_renderer.tree_overdraw_begin(oerr)) {
                    run(1);
                    g_renderer.tree_overdraw_read(od, oerr);
                }
                const size_t px = size_t(W) * size_t(H);
                if (gf && od.size() == px * 2) {
                    double inv = 0, surv = 0, leaf = 0, imp = 0;
                    size_t touched = 0, covered = 0;
                    unsigned max_inv = 0, max_surv = 0;
                    size_t hist[7] = {0, 0, 0, 0, 0, 0, 0};   // survived: 1, 2, 3-4, 5-8, 9-16, 17-32, 33+
                    std::vector<unsigned char> bgr(px * 3, 0);
                    for (size_t i = 0; i < px; ++i) {
                        const unsigned a = od[i * 2] & 0xFFFFu, b = od[i * 2] >> 16;
                        const unsigned c = od[i * 2 + 1] & 0xFFFFu, d = od[i * 2 + 1] >> 16;
                        inv += a; surv += b; leaf += c; imp += d;
                        if (a) ++touched;
                        if (b) ++covered;
                        max_inv = (std::max)(max_inv, a);
                        max_surv = (std::max)(max_surv, b);
                        if (b) {
                            const int k = b <= 1 ? 0 : b <= 2 ? 1 : b <= 4 ? 2 : b <= 8 ? 3 : b <= 16 ? 4 : b <= 32 ? 5 : 6;
                            ++hist[k];
                        }
                        // Heat: the rasterised layers, black 0, blue 1, green 4,
                        // yellow 8, red 16, white 32+.
                        const float l = a == 0 ? 0.0f : std::log2(float(a)) / 5.0f;
                        float r = 0, g = 0, bl = 0;
                        if (a) {
                            if (l < 0.4f) { bl = 1.0f - l / 0.4f; g = l / 0.4f; }
                            else if (l < 0.6f) { g = 1.0f; r = (l - 0.4f) / 0.2f; }
                            else if (l < 0.8f) { r = 1.0f; g = 1.0f - (l - 0.6f) / 0.2f; }
                            else { r = 1.0f; g = bl = (std::min)(1.0f, (l - 0.8f) / 0.2f); }
                            r = 0.15f + 0.85f * r; g = 0.15f + 0.85f * g; bl = 0.15f + 0.85f * bl;
                        }
                        const size_t x = i % size_t(W), y = i / size_t(W);
                        const size_t o = ((size_t(H) - 1 - y) * size_t(W) + x) * 3;   // BMP rows run bottom-up
                        bgr[o + 0] = (unsigned char)(bl * 255.0f);
                        bgr[o + 1] = (unsigned char)(g * 255.0f);
                        bgr[o + 2] = (unsigned char)(r * 255.0f);
                    }
                    const double cov = covered ? double(covered) : 1.0;
                    std::fprintf(gf, "\ntree overdraw, camera pass, one frame (counting shaders: late depth, so every "
                                     "rasterised fragment runs)\n");
                    std::fprintf(gf, "  fragments rasterised %.0f (%.2f per screen pixel, %.2f per touched pixel, max %u); "
                                     "touched %.1f%% of the screen\n",
                                 inv, inv / double(px), touched ? inv / double(touched) : 0.0, max_inv,
                                 100.0 * double(touched) / double(px));
                    std::fprintf(gf, "  survived coverage + dither %.0f (%.1f%% of rasterised): leaf cards %.0f, impostors %.0f, "
                                     "bark %.0f\n", surv, inv > 0 ? 100.0 * surv / inv : 0.0, leaf, imp, surv - leaf - imp);
                    std::fprintf(gf, "  covered pixels %.1f%% of the screen; survivors per covered pixel %.2f (max %u) -- "
                                     "a depth prepass would shade ~1\n",
                                 100.0 * double(covered) / double(px), surv / cov, max_surv);
                    std::fprintf(gf, "  survivors per covered pixel: 1: %.1f%%, 2: %.1f%%, 3-4: %.1f%%, 5-8: %.1f%%, 9-16: %.1f%%, "
                                     "17-32: %.1f%%, 33+: %.1f%%\n",
                                 100.0 * hist[0] / cov, 100.0 * hist[1] / cov, 100.0 * hist[2] / cov, 100.0 * hist[3] / cov,
                                 100.0 * hist[4] / cov, 100.0 * hist[5] / cov, 100.0 * hist[6] / cov);
                    const std::string hp = shot_path + ".overdraw.bmp";
                    FILE* bf = std::fopen(hp.c_str(), "wb");
                    if (bf) {
                        const int w = int(W), h = int(H);
                        const int row = (w * 3 + 3) & ~3;
                        const unsigned size = 54u + unsigned(row) * unsigned(h);
                        unsigned char hd[54] = {'B', 'M'};
                        auto put32 = [&](int at, unsigned val) {
                            for (int k = 0; k < 4; ++k) hd[at + k] = (unsigned char)(val >> (8 * k));
                        };
                        put32(2, size); put32(10, 54); put32(14, 40); put32(18, unsigned(w)); put32(22, unsigned(h));
                        hd[26] = 1; hd[28] = 24;
                        std::fwrite(hd, 1, 54, bf);
                        const unsigned char pad[3] = {0, 0, 0};
                        for (int y = 0; y < h; ++y) {
                            std::fwrite(&bgr[size_t(y) * size_t(w) * 3], 1, size_t(w) * 3, bf);
                            std::fwrite(pad, 1, size_t(row - w * 3), bf);
                        }
                        std::fclose(bf);
                        std::fprintf(gf, "  heat map of rasterised layers: %s (black 0, blue 1, green 4, yellow 8, red 16, "
                                         "white 32+)\n", hp.c_str());
                    }
                } else if (gf) {
                    std::fprintf(gf, "\ntree overdraw: not measured (%s)\n", oerr.empty() ? "no trees" : oerr.c_str());
                }
                if (gf) std::fclose(gf);
            }
        }
        const engine::FrameStats st = g_renderer.stats();
        float mx = 0.0f, mn = 0.0f;
        unsigned checked = 0;
        g_renderer.check_against_field(mx, mn, checked);
        if (debug_layer) {
            g_renderer.drain_debug_messages("build/d3d12_validation.txt");
            g_renderer.dump_draw_args("build/draw_args.txt");
        }

        if (std::string(cmdline ? cmdline : "").find("--slot-report") != std::string::npos) {
            g_renderer.slot_report((shot_path + ".slots.txt").c_str());
        }

        // --pick px py [px py ...]: what is AT a pixel. Marches the CPU
        // field along that pixel's ray and reports the hit, how far the 3D
        // terms moved the surface off the 2.5D heightfield, and how sharp the
        // field is there. The dark patches went two rounds of confident wrong
        // explanations for want of exactly this: a world position.
        const std::string cls = cmdline ? cmdline : "";
        const size_t pk = cls.find("--pick");
        if (pk != std::string::npos) {
            const std::string pp = shot_path + ".pick.txt";
            FILE* pf = std::fopen(pp.c_str(), "w");
            const engine::WorldGpu& wg = g_renderer.world();
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const char* s = cls.c_str() + pk + 6;
            float px = 0.0f, py = 0.0f;
            int used = 0;
            while (pf && std::sscanf(s, "%f %f%n", &px, &py, &used) == 2) {
                s += used;
                const float nx = ((px + 0.5f) / g_res_w) * 2.0f - 1.0f;
                const float ny = 1.0f - ((py + 0.5f) / g_res_h) * 2.0f;
                float d[3];
                for (int k = 0; k < 3; ++k) {
                    d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect +
                           up[k] * ny * v.tan_half_fov;
                }
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                float t0 = 0.0f, t1 = -1.0f;
                for (float t = 0.0f; t < 12000.0f; t += (t < 200.0f ? 0.1f : 2.0f)) {
                    if (wg.density(g_camera.x + d[0] * t, g_camera.y + d[1] * t,
                                   g_camera.z + d[2] * t) > 0.0f) { t1 = t; break; }
                    t0 = t;
                }
                std::fprintf(pf, "pixel (%.0f, %.0f): ", px, py);
                if (t1 < 0.0f) { std::fprintf(pf, "no hit within 2 km\n"); continue; }
                for (int it = 0; it < 30; ++it) {
                    const float tm = 0.5f * (t0 + t1);
                    if (wg.density(g_camera.x + d[0] * tm, g_camera.y + d[1] * tm,
                                   g_camera.z + d[2] * tm) > 0.0f) t1 = tm; else t0 = tm;
                }
                const float hx = g_camera.x + d[0] * t1, hy = g_camera.y + d[1] * t1,
                            hz = g_camera.z + d[2] * t1;
                const float e = 0.05f;
                float g[3] = {
                    wg.density(hx + e, hy, hz) - wg.density(hx - e, hy, hz),
                    wg.density(hx, hy + e, hz) - wg.density(hx, hy - e, hz),
                    wg.density(hx, hy, hz + e) - wg.density(hx, hy, hz - e)};
                const float gl = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
                // Outward normal points toward air, which is -grad(density).
                const float n[3] = {-g[0] / gl, -g[1] / gl, -g[2] / gl};
                const float h = wg.height(hx, hz);
                // The 3D terms' contribution here: density minus the
                // heightfield's own (h - y). Near the surface that is the
                // overhang displacement; caves are masked off near grade.
                const float term = wg.density(hx, hy, hz) - (h - hy);
                // Crease sharpness: the largest second difference of that term
                // over a 0.5 m step, in metres. A smooth field gives a few
                // centimetres; a knife edge gives metres.
                float crease = 0.0f;
                const float st = 0.5f;
                const float c0 = term;
                for (int ax = 0; ax < 3; ++ax) {
                    float o[3] = {0, 0, 0};
                    o[ax] = st;
                    const float tp = wg.density(hx + o[0], hy + o[1], hz + o[2]) -
                                     (wg.height(hx + o[0], hz + o[2]) - (hy + o[1]));
                    const float tm2 = wg.density(hx - o[0], hy - o[1], hz - o[2]) -
                                      (wg.height(hx - o[0], hz - o[2]) - (hy - o[1]));
                    const float c = std::fabs(tp - 2.0f * c0 + tm2);
                    if (c > crease) crease = c;
                }
                // Which LOD ring owns the hit: the finest level whose 7x7
                // columns around the camera's chunk reach it.
                int lod = -1;
                for (int L = 0; L < engine::kLodCount; ++L) {
                    const float S = engine::lod_chunk_size(L);
                    const int cx = int(std::floor(g_camera.x / S)), cz = int(std::floor(g_camera.z / S));
                    const int hxk = int(std::floor(hx / S)), hzk = int(std::floor(hz / S));
                    if (std::abs(hxk - cx) <= engine::kRingHalf &&
                        std::abs(hzk - cz) <= engine::kRingHalf) { lod = L; break; }
                }
                const float S = lod >= 0 ? engine::lod_chunk_size(lod) : 0.0f;
                float edge = 0.0f;
                if (S > 0.0f) {
                    const float fx = hx / S - std::floor(hx / S), fz = hz / S - std::floor(hz / S);
                    const float ex = (fx < 1.0f - fx ? fx : 1.0f - fx) * S;
                    const float ez = (fz < 1.0f - fz ? fz : 1.0f - fz) * S;
                    edge = ex < ez ? ex : ez;
                }
                std::fprintf(pf, "hit (%.2f, %.2f, %.2f) at %.1f m\n", hx, hy, hz, t1);
                std::fprintf(pf, "  normal (%.2f, %.2f, %.2f) -- %s\n", n[0], n[1], n[2],
                             n[1] < 0.0f ? "FACES DOWN" : (n[1] < 0.3f ? "near vertical" : "faces up"));
                std::fprintf(pf, "  heightfield y %.2f, so the 3D terms moved the surface %+.2f m\n",
                             h, hy - h);
                std::fprintf(pf, "  3D term at the hit %+.2f m; crease (2nd diff over 0.5 m) %.3f m\n",
                             term, crease);
                std::fprintf(pf, "  ring LOD %d (voxel %.1f m), %.2f m from a chunk edge\n",
                             lod, lod >= 0 ? engine::lod_voxel(lod) : 0.0f, edge);
                // What is actually resident around the hit, per LOD: the hit's
                // column and its four neighbours, at the hit's y-level and one
                // either side. G = holds geometry, e = resident but meshed
                // empty, . = not resident.
                for (int L = 0; L < engine::kLodCount; ++L) {
                    const float S = engine::lod_chunk_size(L);
                    const int cx = int(std::floor(hx / S)), cy = int(std::floor(hy / S));
                    const int cz = int(std::floor(hz / S));
                    const int off[5][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                    bool any = false;
                    std::string row;
                    for (int c = 0; c < 5; ++c) {
                        row += c == 0 ? " here[" : (c == 1 ? " -x[" : c == 2 ? " +x[" : c == 3 ? " -z[" : " +z[");
                        for (int dy = -1; dy <= 1; ++dy) {
                            engine::ChunkKey k;
                            k.x = cx + off[c][0]; k.y = cy + dy; k.z = cz + off[c][1]; k.lod = L;
                            UINT sl = 0;
                            const bool res = g_renderer.streamer().slot_of(k, sl);
                            row += !res ? '.' : (sl == engine::kNoSlot ? 'e' : 'G');
                            if (res) any = true;
                        }
                        row += "]";
                    }
                    if (any) std::fprintf(pf, "    LOD %d chunk (%d,%d,%d), y-levels below/at/above:%s\n",
                                          L, cx, cy, cz, row.c_str());
                }

                // The region-cell blend either side of the hit, half a metre
                // each way along the surface normal's horizontal part. The
                // field blends biome properties over the 4 NEAREST cells only;
                // if a 5th would still have had weight, the blend jumps where
                // the 4th and 5th trade places -- a straight bisector.
                const worldgen::SeedWorld& sw = wg.world();
                const worldgen::WorldParams& wp = wg.params();
                const float hl = std::sqrt(n[0] * n[0] + n[2] * n[2]);
                {
                    // A STEP is a change that does not shrink with the
                    // distance: compare 2 mm across against 2 cm across.
                    const float ux = hl > 1e-4f ? n[0] / hl : 1.0f;
                    const float uz = hl > 1e-4f ? n[2] / hl : 0.0f;
                    float jh[2], jt[2];
                    const float arms[2] = {0.001f, 0.01f};
                    for (int a = 0; a < 2; ++a) {
                        const float r = arms[a];
                        const float ax = hx - ux * r, az = hz - uz * r;
                        const float bx = hx + ux * r, bz = hz + uz * r;
                        jh[a] = wg.height(bx, bz) - wg.height(ax, az);
                        jt[a] = (wg.density(bx, hy, bz) - (wg.height(bx, bz) - hy)) -
                                (wg.density(ax, hy, az) - (wg.height(ax, az) - hy));
                    }
                    std::fprintf(pf, "  across the line: heightfield %+.4f m over 2 mm, %+.4f m over"
                                     " 2 cm; 3D term %+.4f over 2 mm, %+.4f over 2 cm\n",
                                 jh[0], jh[1], jt[0], jt[1]);
                }
                for (int side = -1; side <= 1; side += 2) {
                    const float qx = hx + (hl > 1e-4f ? n[0] / hl : 1.0f) * 0.5f * float(side);
                    const float qz = hz + (hl > 1e-4f ? n[2] / hl : 0.0f) * 0.5f * float(side);
                    const float wx = qx + wp.warp_amp * ::fbm(qx * wp.warp_freq,
                                         qz * wp.warp_freq, 2, 2.0f, 0.5f, sw.s_wx);
                    const float wz = qz + wp.warp_amp * ::fbm(qx * wp.warp_freq,
                                         qz * wp.warp_freq, 2, 2.0f, 0.5f, sw.s_wz);
                    std::vector<std::pair<float, int> > all;
                    for (size_t c = 0; c < sw.pts.size(); ++c) {
                        const float ddx = sw.pts[c].first - wx, ddz = sw.pts[c].second - wz;
                        all.push_back(std::make_pair(std::sqrt(ddx * ddx + ddz * ddz), int(c)));
                    }
                    std::partial_sort(all.begin(), all.begin() + 6, all.end());
                    std::fprintf(pf, "  %s side: heightfield %.2f m, nearest cells (dist-d0 m, "
                                     "biome, overhang, weight):",
                                 side < 0 ? "-" : "+", wg.height(qx, qz));
                    for (int k = 0; k < 6; ++k) {
                        const int b = sw.biome[all[k].second];
                        const float t = 1.0f - (all[k].first - all[0].first) / wp.blend_width;
                        const float wt = t > 0.0f ? t * t : 0.0f;
                        std::fprintf(pf, " %s[%.0f b%d %.2f w%.3f]", k == 4 ? "| " : "",
                                     all[k].first - all[0].first, b,
                                     b >= 0 ? wg.table()[b].overhang_strength : -1.0f, wt);
                    }
                    std::fprintf(pf, "\n");
                }
            }
            if (pf) std::fclose(pf);
        }

        if (g_ui.ready()) {
            g_renderer.flush();
            g_renderer.set_overlay(nullptr);
            g_ui.shutdown();
        }
        g_renderer.shutdown();
        g_physics.shutdown();

        const std::string sp = shot_path + ".txt";
        if (FILE* f = std::fopen(sp.c_str(), "w")) {
            std::fprintf(f, "resident chunks %zu\npending %zu\nfree slots %zu\n",
                         st.resident, st.pending, st.free_slots);
            std::fprintf(f, "vertices %u\nindices %u\ntriangles %u\nslots overflowed %u\n",
                         st.vertices, st.indices, st.indices / 3, st.overflowed);
            write_rock_report(f, g_camera.x, g_camera.z, false);
            write_mushroom_report(f, g_camera.x, g_camera.y, g_camera.z);
            write_particle_light_report(f, g_camera.x, g_camera.y, g_camera.z);
            {
                // Layer C: what the density field came to HERE, which is
                // the whole of an ambient field's state (decision 5).
                const engine::AmbientField& af = g_renderer.ambient_field();
                if (af.any()) {
                    std::fprintf(f, "ambient fields: %u motes drawn\n", af.live());
                    for (size_t i = 0; i < af.states().size(); ++i)
                        std::fprintf(f, "  %-12s density %.3f -> %u motes\n",
                                     af.states()[i].id.c_str(), af.states()[i].density,
                                     af.states()[i].live);
                }
            }
            if (g_renderer.build_boxes_total() > 0) {
                // The building's own half of the lighting. The TOTAL matters
                // as much as the count: a piece past BG_BOXES is not in the
                // field at all, which reads as light through a wall standing
                // in front of you, and a silent cap in this layer has now
                // been wrong three times out of three (ADR-010 decision 12).
                const float ep[3] = {g_camera.x, g_camera.y, g_camera.z};
                float elux[3] = {0, 0, 0};
                g_renderer.build_emit_at(ep, elux);
                std::fprintf(f, "build GI: %zu boxes of %zu within %.0f m%s; enclosure at the eye "
                                "%.3f; %zu emitters, putting %.3g lux at the eye\n",
                             g_renderer.build_boxes(), g_renderer.build_boxes_total(),
                             double(engine::BuildField::kGather),
                             g_renderer.build_capped() ? " (CAPPED)" : "",
                             double(g_renderer.build_cam_enclosure()), g_renderer.build_emitters(),
                             double(elux[0] + elux[1] + elux[2]) / 3.0);
            }
            {
                // The cascades as configured, and what a texel of each
                // covers: the near one against the sun's own penumbra
                // (0.0093 x the caster's height) is what says whether more
                // resolution can still buy anything.
                static const char* kShadowQ[5] = {"low", "medium", "high", "very high", "ultra"};
                const int sq = int(g_renderer.shadow_quality() + 0.5f);
                std::fprintf(f, "shadows: %s, atlas %u^2 x %u (%.0f MB); cascade res/texel",
                             kShadowQ[sq < 0 ? 0 : (sq > 4 ? 4 : sq)], g_renderer.shadow_atlas_res(),
                             engine::Renderer::cascade_count(),
                             double(g_renderer.shadow_bytes()) / (1024.0 * 1024.0));
                for (UINT c = 0; c < engine::Renderer::cascade_count(); ++c)
                    std::fprintf(f, " %u/%.1fcm", g_renderer.cascade_res(c),
                                 100.0 * double(g_renderer.cascade_texel(c)));
                // Cascade 0's far edge is the level's too, and the texels
                // above cannot be read without it.
                std::fprintf(f, "; cascade 0 to %.0f m\n", double(g_renderer.cascade_split0()));
                const engine::Renderer::CrackCount& cc = g_renderer.last_cracks();
                std::fprintf(f, "cracks below the horizon: %zu undrawn (far depth, scene targets clear); "
                                "far depth alone %zu; of %zu pixels below it\n",
                             cc.undrawn, cc.by_depth, cc.below_horizon);
                if (!cc.where.empty()) {
                    std::fprintf(f, "undrawn pixels (x y):");
                    for (size_t q = 0; q < cc.where.size(); ++q)
                        std::fprintf(f, " %d %d", cc.where[q].first, cc.where[q].second);
                    std::fprintf(f, "\n");
                }
            }
            {
                // The atmosphere (ADR-004 L2): the hour, the light, and the
                // GPU's sky table against the CPU's march of it.
                const engine::SkyFrame& sf = g_renderer.sky_frame();
                const float kl = 0.2126f * sf.key_lux[0] + 0.7152f * sf.key_lux[1] + 0.0722f * sf.key_lux[2];
                const float sm = 3.14159265f * (0.2126f * sf.sky_mean[0] + 0.7152f * sf.sky_mean[1] + 0.0722f * sf.sky_mean[2]);
                std::fprintf(f, "sky: %02d:%02d, sun %.1f deg up; key light the %s, %.4g lux; sky on level ground %.4g lux\n",
                             int(sf.hours), int((sf.hours - float(int(sf.hours))) * 60.0f), sf.sun_elevation_deg,
                             sf.key_is_moon ? "moon" : "sun", kl, sm);
                {
                    // The weather (weather.h) and the sea under the camera.
                    const engine::WeatherState& w = g_renderer.weather_state();
                    const WwSea& sea = g_renderer.sea();
                    double m0 = 0.0;
                    for (int i = 0; i < WW_WAVES; ++i) m0 += 0.5 * double(sea.amp[i]) * sea.amp[i];
                    const float sl = g_renderer.world().params().sea_level;
                    const float depth = sl - g_renderer.world().height(g_camera.x, g_camera.z);
                    std::fprintf(f, "weather: %s, storm %.2f, wind %.1f m/s towards (%.2f, %.2f), gusts %.2f; "
                                    "sea developed for %.1f m/s, swell Hs %.2f m towards (%.2f, %.2f); "
                                    "deep-water Hs %.2f m; camera (%.1f, %.1f, %.1f) over %.1f m of water, significant height there %.2f m\n",
                                 g_renderer.weather().automatic() ? "automatic" : "fixed", w.storm, w.wind_speed,
                                 w.wind_dir[0], w.wind_dir[1], w.gust, w.sea_wind, w.swell_hs, w.swell_dir[0],
                                 w.swell_dir[1], 4.0 * std::sqrt(m0), g_camera.x, g_camera.y, g_camera.z, depth,
                                 depth > 0.0f ? ww_significant_height_lod(sea, depth, 0.0f) : 0.0f);
                    // ADR-006 stage 2: which side of the water the still was
                    // taken from decides everything in it.
                    if (g_renderer.camera_underwater())
                        std::fprintf(f, "underwater: the eye is %.2f m under the surface (post.hlsl cs_underwater)\n",
                                     g_renderer.camera_water_depth());
                    else
                        std::fprintf(f, "underwater: no\n");
                    {
                        const engine::Strike& st = g_renderer.strike();
                        if (st.active)
                            std::fprintf(f, "  lightning: %s strike %.0f m away at (%.0f, %.0f), %.0f ms in, %.3g cd now, "
                                            "channel %.2f; thunder %.1f s after the flash\n",
                                         st.ground ? "ground" : "in-cloud", st.distance, st.ground_pt[0], st.ground_pt[2],
                                         st.age * 1000.0f, st.candela, st.channel, st.distance / 343.0f);
                        else
                            std::fprintf(f, "  lightning: none this frame\n");
                    }
                    {
                        // The exploration fog's visibility (haze.hlsli), from
                        // its own layers alone (the froxel mist's patches add
                        // to it near the ground): the 2% contrast distance,
                        // 3.912 / sigma, along a level line at a few heights.
                        const float sl = g_renderer.world().params().sea_level;
                        auto vis = [&](float y) {
                            const float s = g_renderer.height_fog_sigma(y);
                            return s > 0.0f ? 3.912f / s : 0.0f;
                        };
                        if (!g_renderer.height_fog())
                            std::fprintf(f, "  height fog: off (--no-height-fog, or the tuning panel's Fog group)\n");
                        else
                        std::fprintf(f, "  height fog: valley %.2f, low sun x%.2f; level visibility at the eye (%.0f m) %.0f m, at 20 m "
                                        "%.0f m, at 300 m %.0f m, at 600 m %.0f m\n",
                                     g_renderer.height_fog_valley(), g_renderer.height_fog_low_sun(), g_camera.y - sl, vis(g_camera.y), vis(sl + 20.0f),
                                     vis(sl + 300.0f), vis(sl + 600.0f));
                    }
                    float wet_now = 0.0f, puddle_now = 0.0f;
                    g_renderer.wetness(wet_now, puddle_now);
                    std::fprintf(f, "  rain: %.2f (%s), cloud cover %.2f; ground wetness %.2f, puddles %.2f\n",
                                 g_renderer.rain_intensity(),
                                 !g_renderer.rain_on() ? "off" : "from the clouds unless --rain",
                                 g_renderer.cloud_layer().coverage(), wet_now, puddle_now);
                    {
                        const engine::OceanDetail& od = g_renderer.ocean();
                        std::fprintf(f, "  sea slope (mean square, both axes): Cox-Munk %.4f; trains %.4f, ripples %.4f "
                                        "(31 m tile %.4f, 7.7 m tile %.4f)%s\n",
                                     od_cox_munk(w.sea_wind > 1.0f ? w.sea_wind : 1.0f),
                                     od.gerstner_variance(), od.variance(0) + od.variance(1), od.variance(0), od.variance(1),
                                     g_renderer.wave_detail() ? "" : " -- ripples OFF");
                    }
                    // Along the view, flat: what the water ahead can carry.
                    const float fx = std::sin(g_camera.yaw), fz = std::cos(g_camera.yaw);
                    std::fprintf(f, "  ahead (depth m / Hs m):");
                    const float ahead[5] = {25.0f, 50.0f, 100.0f, 200.0f, 400.0f};
                    for (float a : ahead) {
                        const float px = g_camera.x + fx * a, pz = g_camera.z + fz * a;
                        const float d = sl - g_renderer.world().height(px, pz);
                        std::fprintf(f, " %.0f m: %.1f / %.2f;", a, d,
                                     d > 0.0f ? ww_significant_height_lod(sea, d, 0.0f) : 0.0f);
                    }
                    std::fprintf(f, "\n");
                }
                const engine::Renderer::PostTimes& pt = g_renderer.post_times();
                std::fprintf(f, "gpu: atmosphere %.3f ms, mist inject %.3f ms, mist integrate %.3f ms, "
                                "post chain in all %.3f ms (smoothed over the still's frames)\n",
                             pt.atmosphere, pt.mist_inject, pt.mist_integrate, pt.post_total);
                const engine::Renderer::CloudShadowReport& csr = g_renderer.last_cloud_shadow();
                if (csr.valid)
                    std::fprintf(f, "cloud shadow: %.1f%% of its 12 x 12 km sunlit (beam T > 0.5), mean T %.3f; "
                                    "percentiles 10/25/50/75/90: %.3f %.3f %.3f %.3f %.3f\n",
                                 csr.sunlit * 100.0f, csr.mean_t, csr.pct[0], csr.pct[1], csr.pct[2], csr.pct[3], csr.pct[4]);
                const engine::Renderer::SkyCheck& sk = g_renderer.last_sky_check();
                if (sk.valid)
                    std::fprintf(f, "sky table GPU vs CPU: %d texels, mean %.3f%%, worst %.3f%% at (%.0f, %.0f)\n",
                                 sk.texels, sk.mean_rel * 100.0f, sk.worst_rel * 100.0f, sk.worst_at[0], sk.worst_at[1]);
            }
            {
                // The exposure meter (ADR-004 L1): what it saw and what it
                // chose. The histogram is of log2 luminance in nits, every
                // second pixel each way, of what TAA produced.
                const engine::Renderer::ExposureReport& er = g_renderer.last_exposure();
                if (er.valid) {
                    std::fprintf(f, "exposure: EV100 %.2f (metered mean %.0f nits, this frame's target %.0f), "
                                    "x%.3g, compensation %+.1f stops, tonemap %s\n",
                                 er.ev100, std::exp2(er.adapted_log2), std::exp2(er.target_log2), er.exposure,
                                 g_renderer.ev_comp(),
                                 g_renderer.tonemap() == 1u ? "AgX" : g_renderer.tonemap() == 2u ? "ACES" : "raw");
                    std::fprintf(f, "dark vision: light presence %.2f (%.3g lux at the eye from visible local lights); "
                                    "the open sky's own exposure EV100 %.2f, the eye enclosed %.3f, so indoors it is "
                                    "held at EV100 %.2f (%.2g stops under)\n",
                                 g_renderer.light_presence(), g_renderer.light_lux_at_eye(),
                                 g_renderer.outdoor_ev100(), g_renderer.build_cam_enclosure(),
                                 g_renderer.outdoor_ev100() - g_renderer.dark_vision().indoor_stops,
                                 g_renderer.dark_vision().indoor_stops);
                    std::fprintf(f, "exposure: %.0f pixels metered; 10th percentile %.3g nits, 90th %.3g nits "
                                    "(%.1f stops apart)\n",
                                 er.metered, er.lo_nits, er.hi_nits,
                                 er.lo_nits > 0.0f ? std::log2(er.hi_nits / er.lo_nits) : 0.0f);
                    // One row per stop: the share of metered pixels, as a bar.
                    const float step = (er.log_max - er.log_min) / 255.0f;
                    double tot = 0.0;
                    for (size_t k = 0; k < er.bins.size(); ++k) tot += er.bins[k];
                    for (int stop = int(er.log_min); stop < int(er.log_max); ++stop) {
                        double c = 0.0;
                        for (size_t k = 0; k < er.bins.size(); ++k) {
                            const float l = er.log_min + float(k) * step;
                            if (l >= float(stop) - 0.5f * step && l < float(stop + 1) - 0.5f * step) c += er.bins[k];
                        }
                        if (c <= 0.0) continue;
                        const double share = tot > 0.0 ? c / tot : 0.0;
                        char bar[61];
                        const int nb = int(share * 120.0 + 0.5) > 60 ? 60 : int(share * 120.0 + 0.5);
                        for (int q = 0; q < nb; ++q) bar[q] = '#';
                        bar[nb] = 0;
                        std::fprintf(f, "  %7.1f-%-8.1f nits %5.1f%% %s\n", std::exp2(float(stop)),
                                     std::exp2(float(stop + 1)), share * 100.0, bar);
                    }
                }
            }
            {
                // What the ground cover drew in this still.
                uint32_t fc[5] = {0, 0, 0, 0, 0};
                std::string ferr;
                if (g_renderer.foliage_counts(fc, ferr)) {
                    std::fprintf(f, "foliage: %u near blades, %u far blades, %u clump cards, %u bushes, "
                                    "%u overflowed; %zu tiles resident\n",
                                 fc[0], fc[1], fc[2], fc[3], fc[4], g_renderer.foliage().tiles_resident());
                }
            }
            std::fprintf(f, "field residual at %u vertices of slot 0: max %.4f m, mean %.4f m\n",
                         checked, mx, mn);
            std::fclose(f);
        }
        if (!ok) {
            MessageBoxA(nullptr, error.c_str(), "Capture failed", MB_OK | MB_ICONERROR);
            return 1;
        }
        // --particle-burst is a guard, so it has to be able to fail the run.
        // A report nobody reads is not a check.
        return g_particle_fail;
    }

    if (std::string(cmdline ? cmdline : "").find("--normal-check") != std::string::npos) {
        g_renderer.normal_check("build/normal_check.txt");
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (std::string(cmdline ? cmdline : "").find("--blend-report") != std::string::npos) {
        // --blend-report: is the region-cell blend continuous? The field
        // blends biome properties over the 4 NEAREST cells, with a weight
        // that is non-zero out to blend_width. Where a 5th cell would still
        // have weight, the 4th and 5th trading places is a jump, on a
        // straight bisector. This walks random lines across the disc, finds
        // every place the nearest-4 set changes, and measures the step in the
        // heightfield and in the 3D term there -- a step being a change that
        // does not shrink with the distance it is measured over.
        const engine::WorldGpu& wg = g_renderer.world();
        const worldgen::SeedWorld& sw = wg.world();
        const worldgen::WorldParams& wp = wg.params();
        const float sea = wp.sea_level;

        struct Near { int id[5]; float d[5]; };
        auto nearest5 = [&](float x, float z, Near& o) {
            const float wx = x + wp.warp_amp * ::fbm(x * wp.warp_freq, z * wp.warp_freq,
                                                     2, 2.0f, 0.5f, sw.s_wx);
            const float wz = z + wp.warp_amp * ::fbm(x * wp.warp_freq, z * wp.warp_freq,
                                                     2, 2.0f, 0.5f, sw.s_wz);
            for (int k = 0; k < 5; ++k) { o.id[k] = -1; o.d[k] = 3e38f; }
            for (size_t c = 0; c < sw.pts.size(); ++c) {
                const float dx = sw.pts[c].first - wx, dz = sw.pts[c].second - wz;
                const float d = std::sqrt(dx * dx + dz * dz);
                if (d >= o.d[4]) continue;
                int k = 4;
                while (k > 0 && o.d[k - 1] > d) { o.d[k] = o.d[k - 1]; o.id[k] = o.id[k - 1]; --k; }
                o.d[k] = d; o.id[k] = int(c);
            }
        };
        auto set_key = [](const Near& n) {
            int s[4] = {n.id[0], n.id[1], n.id[2], n.id[3]};
            std::sort(s, s + 4);
            return (unsigned long long)(s[0] & 0xFFFF) | ((unsigned long long)(s[1] & 0xFFFF) << 16) |
                   ((unsigned long long)(s[2] & 0xFFFF) << 32) | ((unsigned long long)(s[3] & 0xFFFF) << 48);
        };
        auto term_at = [&](float x, float z) {
            const float h = wg.height(x, z);
            return wg.density(x, h, z);   // (h - y) is 0 at y = h
        };

        unsigned long long rng = 0x9E3779B97F4A7C15ull;
        auto rnd = [&]() {
            rng = rng * 6364136223846793005ull + 1442695040888963407ull;
            return float((rng >> 40) & 0xFFFFFF) / float(0x1000000);
        };

        int swaps = 0, weighted = 0, weighted_land = 0;
        std::vector<double> hsteps, tsteps;
        double hmax = 0.0, tmax = 0.0;
        float hmax_at[2] = {0, 0}, tmax_at[2] = {0, 0};
        const int kLines = 300;
        const float kLen = 3000.0f, kStep = 2.0f;
        for (int L = 0; L < kLines; ++L) {
            float sx, sz;
            do { sx = (rnd() * 2.0f - 1.0f) * wp.radius; sz = (rnd() * 2.0f - 1.0f) * wp.radius; }
            while (sx * sx + sz * sz > 0.8f * wp.radius * wp.radius);
            float dx, dz, dl;
            do { dx = rnd() * 2.0f - 1.0f; dz = rnd() * 2.0f - 1.0f; dl = std::sqrt(dx * dx + dz * dz); }
            while (dl > 1.0f || dl < 0.1f);
            dx /= dl; dz /= dl;
            Near prev; nearest5(sx, sz, prev);
            unsigned long long pk = set_key(prev);
            for (float s = kStep; s <= kLen; s += kStep) {
                Near cur; nearest5(sx + dx * s, sz + dz * s, cur);
                const unsigned long long ck = set_key(cur);
                if (ck != pk) {
                    ++swaps;
                    // Bisect to the crossing.
                    float a = s - kStep, b = s;
                    for (int it = 0; it < 30; ++it) {
                        const float m = 0.5f * (a + b);
                        Near q; nearest5(sx + dx * m, sz + dz * m, q);
                        if (set_key(q) == pk) a = m; else b = m;
                    }
                    const float cx = sx + dx * 0.5f * (a + b), cz = sz + dz * 0.5f * (a + b);
                    Near q; nearest5(cx, cz, q);
                    // Weight the 4th/5th carry at the crossing, where they tie.
                    const float t = 1.0f - (q.d[3] - q.d[0]) / wp.blend_width;
                    const bool both_land = sw.biome[q.id[3]] >= 0 || sw.biome[q.id[4]] >= 0;
                    if (t > 0.0f && both_land) {
                        ++weighted;
                        const float h = wg.height(cx, cz);
                        if (h > sea) ++weighted_land;
                        const float r1 = 0.001f, r2 = 0.01f;
                        const float h1 = wg.height(cx + dx * r1, cz + dz * r1) - wg.height(cx - dx * r1, cz - dz * r1);
                        const float h2 = wg.height(cx + dx * r2, cz + dz * r2) - wg.height(cx - dx * r2, cz - dz * r2);
                        const float t1 = term_at(cx + dx * r1, cz + dz * r1) - term_at(cx - dx * r1, cz - dz * r1);
                        const float t2 = term_at(cx + dx * r2, cz + dz * r2) - term_at(cx - dx * r2, cz - dz * r2);
                        // The part that does not scale with the arm is the step.
                        const double hs = std::fabs(double(h1) - double(h2) * 0.1) / 0.9;
                        const double ts = std::fabs(double(t1) - double(t2) * 0.1) / 0.9;
                        hsteps.push_back(hs); tsteps.push_back(ts);
                        if (hs > hmax) { hmax = hs; hmax_at[0] = cx; hmax_at[1] = cz; }
                        if (ts > tmax) { tmax = ts; tmax_at[0] = cx; tmax_at[1] = cz; }
                    }
                    pk = ck;
                }
            }
        }
        std::sort(hsteps.begin(), hsteps.end());
        std::sort(tsteps.begin(), tsteps.end());
        auto pct = [](const std::vector<double>& v, double p) {
            return v.empty() ? 0.0 : v[size_t(p * double(v.size() - 1))];
        };
        auto over = [](const std::vector<double>& v, double th) {
            int n = 0; for (size_t i = 0; i < v.size(); ++i) if (v[i] > th) ++n; return n;
        };
        if (FILE* f = std::fopen("build/blend_report.txt", "w")) {
            std::fprintf(f, "region-cell blend continuity, %d random lines of %.0f m, %zu cells, "
                            "blend_width %.0f m\n", kLines, kLen, sw.pts.size(), wp.blend_width);
            std::fprintf(f, "places the nearest-4 set changes: %d\n", swaps);
            std::fprintf(f, "  where the cell leaving or joining still had weight: %d (%d on land)\n",
                         weighted, weighted_land);
            std::fprintf(f, "\nheightfield step at those places (m):\n");
            std::fprintf(f, "  median %.4f, 90th %.4f, 99th %.4f, max %.4f at (%.0f, %.0f)\n",
                         pct(hsteps, 0.5), pct(hsteps, 0.9), pct(hsteps, 0.99), hmax,
                         hmax_at[0], hmax_at[1]);
            std::fprintf(f, "  over 0.05 m: %d, over 0.25 m (half a LOD 0 voxel): %d, over 1 m: %d\n",
                         over(hsteps, 0.05), over(hsteps, 0.25), over(hsteps, 1.0));
            std::fprintf(f, "\n3D term (overhang) step at those places (m):\n");
            std::fprintf(f, "  median %.4f, 90th %.4f, 99th %.4f, max %.4f at (%.0f, %.0f)\n",
                         pct(tsteps, 0.5), pct(tsteps, 0.9), pct(tsteps, 0.99), tmax,
                         tmax_at[0], tmax_at[1]);
            std::fprintf(f, "  over 0.05 m: %d, over 0.25 m: %d, over 1 m: %d\n",
                         over(tsteps, 0.05), over(tsteps, 0.25), over(tsteps, 1.0));
            // What the worst places look like: their six nearest cells, and
            // how many of the weighted ones are land. A step that survives
            // a continuous weight must come from the normalisation instead.
            const float* worst[2] = {hmax_at, tmax_at};
            const char*  name[2] = {"height", "3D term"};
            for (int wv = 0; wv < 2; ++wv) {
                Near q; nearest5(worst[wv][0], worst[wv][1], q);
                std::fprintf(f, "\nworst %s step at (%.0f, %.0f), heightfield %.1f m; nearest five"
                                " (dist-d0, biome):", name[wv], worst[wv][0], worst[wv][1],
                             wg.height(worst[wv][0], worst[wv][1]));
                for (int k = 0; k < 5; ++k) {
                    std::fprintf(f, " [%.0f b%d]", q.d[k] - q.d[0], sw.biome[q.id[k]]);
                }
                std::fprintf(f, "\n");
            }
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (std::string(cmdline ? cmdline : "").find("--band-report") != std::string::npos) {
        g_renderer.band_report("build/band_report.txt");
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (std::string(cmdline ? cmdline : "").find("--probe-field") != std::string::npos) {
        // A chunk straddling the surface at the spawn. It was the origin while
        // the centre floor guaranteed land there; since v18 the origin can be
        // sea (on seed 0 the default chunk came back all air).
        float origin[3] = {g_spawn.x - 8.0f, g_spawn.ground - 8.0f, g_spawn.z - 8.0f};
        // --probe-at x z: the chunk centred on the ground there instead.
        {
            const std::string pc = cmdline ? cmdline : "";
            const size_t pa = pc.find("--probe-at");
            float px = 0.0f, pz = 0.0f;
            if (pa != std::string::npos && std::sscanf(pc.c_str() + pa + 10, "%f %f", &px, &pz) == 2) {
                const float gy = g_renderer.world().height(px, pz);
                origin[0] = px - 8.0f; origin[1] = gy - 8.0f; origin[2] = pz - 8.0f;
            }
        }
        std::string e;
        g_renderer.probe_field(origin, 0.5f, "build/field_probe.txt", e);
        if (debug_layer) g_renderer.drain_debug_messages("build/d3d12_validation.txt");
        if (!e.empty()) {
            if (FILE* f = std::fopen("build/field_probe.txt", "a")) {
                std::fprintf(f, "error: %s\n", e.c_str());
                std::fclose(f);
            }
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    // Never honour SW_HIDE: every mode that genuinely wants no window has
    // already returned above this line, so there is no caller for whom hidden
    // is the right answer.
    //
    // This is NOT why a window takes a while to appear. Startup compiles the
    // field shaders (unless cached -- see shader_compile.h) and builds the
    // whole seed before the first frame: ~1 s warm, ~8 s cold, with
    // build/startup.txt saying where it went. During a cold start the process
    // burns a core with no window up and looks like a hang. It is not one.
    // No SetForegroundWindow: grabbing focus seconds after launch would
    // interrupt whatever the user moved on to.
    ShowWindow(hwnd, show == SW_HIDE ? SW_SHOWNORMAL : show);

    // The three holes both runs use. Fixed so the two processes agree
    // without passing anything but the measurement.
    const float kHoleX[3] = {0.0f, 11.0f, 0.0f};
    const float kHoleZ[3] = {0.0f, 0.0f, 11.0f};

    // Drop the character just above the real ground rather than at a literal
    // height. The literal was the trivial field's: against the generated world
    // it put the capsule 180 m in the air over one spot and inside a hill over
    // another, and every measurement downstream was then of a long fall.
    struct Spawn {
        static float above(float x, float z) {
            return g_renderer.world().height(x, z) + 2.0f;
        }
    };

    if (mode_dig_save || mode_dig_verify) {
        g_renderer.set_vsync(true);
        g_walk = true;
        g_physics.place_character(kHoleX[0], Spawn::above(kHoleX[0], kHoleZ[0]),
                                  kHoleZ[0]);
        g_physics.character_position(g_feet);

        bool  mismatch = false;
        std::string err;
        if (mode_dig_verify) {
            if (!g_renderer.load_edits("build/edits.bin", err, mismatch)) {
                MessageBoxA(nullptr, err.c_str(), "Load failed", MB_OK | MB_ICONERROR);
                return 1;
            }
        }

        LARGE_INTEGER sfreq, sstart, sprev;
        QueryPerformanceFrequency(&sfreq);
        QueryPerformanceCounter(&sstart);
        sprev = sstart;

        bool dug = false, saved = false;
        double settled = 0.0;
        const double run_for = 14.0;

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - sstart.QuadPart) / double(sfreq.QuadPart);
            const double dt = double(now.QuadPart - sprev.QuadPart) / double(sfreq.QuadPart);
            sprev = now;
            if (total >= run_for) break;

            sync_physics_terrain();

            if (mode_dig_save && !dug && total >= 4.0) {
                dug = true;
                for (int h = 0; h < 3; ++h) {
                    g_renderer.dig(kHoleX[h], g_feet[1] - 2.0f, kHoleZ[h], 3.5f, -4.0f, 1);
                }
            }
            if (mode_dig_save && dug && !saved && total >= 9.0) {
                saved = true;
                if (!g_renderer.save_edits("build/edits.bin", err)) {
                    MessageBoxA(nullptr, err.c_str(), "Save failed", MB_OK | MB_ICONERROR);
                    return 1;
                }
            }

            sync_sea(float(total));
            g_physics.update(float(dt), 0.0f, 0.0f, false);
            g_physics.character_position(g_feet);
            if (total > 12.0) settled = g_feet[1];

            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h2 = float(cr.bottom - cr.top);
            if (w < 1.0f || h2 < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h2, float(total), v);
            g_renderer.render(v);
        }

        const engine::FrameStats st = g_renderer.stats();
        if (mode_dig_save) {
            if (FILE* f = std::fopen("build/dig_save.txt", "w")) {
                std::fprintf(f, "%.6f\n", settled);
                std::fprintf(f, "three holes dug, saved to build/edits.bin\n");
                std::fprintf(f, "overlay: %zu bricks, %zu edited voxels\n",
                             st.edit_bricks, g_renderer.edits().edited_voxels());
                std::fclose(f);
            }
        } else {
            double expected = 0.0;
            if (FILE* f = std::fopen("build/dig_save.txt", "r")) {
                if (std::fscanf(f, "%lf", &expected) != 1) expected = 0.0;
                std::fclose(f);
            }
            if (FILE* f = std::fopen("build/dig_verify.txt", "w")) {
                std::fprintf(f, "a SEPARATE process: loaded build/edits.bin and measured\n\n");
                std::fprintf(f, "the save run came to rest at %.3f m\n", expected);
                std::fprintf(f, "this run came to rest at      %.3f m\n", settled);
                std::fprintf(f, "difference: %.4f m -- the edits %s\n",
                             settled - expected,
                             (settled - expected < 0.05 && settled - expected > -0.05)
                                 ? "SURVIVED the restart"
                                 : "did NOT survive the restart");
                std::fprintf(f, "\noverlay after loading: %zu bricks, %zu edited voxels\n",
                             st.edit_bricks, g_renderer.edits().edited_voxels());
                std::fprintf(f, "field id matched the save: %s\n", mismatch ? "NO" : "yes");
                std::fclose(f);
            }
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (mode_dig_stress) {
        // More bricks than the pool holds, then fly past them all.
        //
        // Spread in three dimensions at 9 m, which is just over a brick's 8 m,
        // so each hole lands in its own. A line of holes 3 m apart shares
        // bricks between neighbours and produced 364 of them from 240 holes --
        // nowhere near enough to make the pager evict anything.
        g_renderer.set_vsync(false);
        int kHoles = 0;
        for (int iy = 0; iy < 6; ++iy) {
            for (int iz = 0; iz < 13; ++iz) {
                for (int ix = 0; ix < 13; ++ix) {
                    const float x = float(ix) * 9.0f - 54.0f;
                    const float y = float(iy) * 9.0f - 10.0f;
                    const float z = float(iz) * 9.0f - 54.0f;
                    g_renderer.dig(x, y, z, 3.0f, -4.0f, 1);
                    ++kHoles;
                }
            }
        }

        LARGE_INTEGER tf, t0, tp;
        QueryPerformanceFrequency(&tf);
        QueryPerformanceCounter(&t0);
        tp = t0;
        g_camera.x = -140.0f; g_camera.y = 25.0f; g_camera.z = 0.0f;
        g_camera.yaw = 1.5708f; g_camera.pitch = -0.3f;

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - t0.QuadPart) / double(tf.QuadPart);
            const double dt = double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart);
            tp = now;
            if (total >= 16.0) break;
            // Orbit the dug region so chunks all round it are meshed and every
            // brick is asked for at some point.
            const float a = float(total) * 0.6f;
            g_camera.x = std::cos(a) * 95.0f;
            g_camera.z = std::sin(a) * 95.0f;
            g_camera.yaw = a + 3.14159f;

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h2 = float(cr.bottom - cr.top);
            if (w < 1.0f || h2 < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h2, float(total), v);
            g_renderer.render(v);
            (void)dt;
        }

        const engine::FrameStats st = g_renderer.stats();
        if (FILE* f = std::fopen("build/dig_stress.txt", "w")) {
            std::fprintf(f, "%d holes on a 9 m lattice, then orbited\n\n", kHoles);
            std::fprintf(f, "overlay: %zu bricks, %zu edited voxels, %.1f MB\n",
                         st.edit_bricks, g_renderer.edits().edited_voxels(),
                         double(st.edit_bytes) / (1024.0 * 1024.0));
            std::fprintf(f, "GPU pool: %zu of %u slots leased\n",
                         st.bricks_resident, engine::kMaxBricks);
            std::fprintf(f, "evictions: %llu\n", st.brick_evictions);
            std::fprintf(f, "bricks a frame could not page in at all: %llu\n",
                         st.brick_misses);
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (dig_seconds > 0.0) {
        g_renderer.set_vsync(true);
        g_walk = true;
        g_physics.place_character(0.0f, Spawn::above(0.0f, 0.0f), 0.0f);
        g_physics.character_position(g_feet);
        g_camera.yaw = 0.6f;
        g_camera.pitch = -0.35f;

        LARGE_INTEGER dfreq, dstart, dprev;
        QueryPerformanceFrequency(&dfreq);
        QueryPerformanceCounter(&dstart);
        dprev = dstart;

        double ground_before = 0.0, ground_after = 0.0, ground_returned = 0.0;
        unsigned long long frames = 0, dig_frame = 0, fall_frame = 0;
        bool dug = false, sent_away = false, brought_back = false, fell = false;
        bool unsupported = false;
        unsigned long long unsupported_frame = 0;
        float dig_at[3] = {0.0f, 0.0f, 0.0f};

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - dstart.QuadPart) / double(dfreq.QuadPart);
            const double dt = double(now.QuadPart - dprev.QuadPart) / double(dfreq.QuadPart);
            dprev = now;
            if (total >= dig_seconds) break;
            ++frames;

            sync_physics_terrain();

            if (!dug && total >= 4.0) {
                dug = true;
                dig_frame = frames;
                ground_before = g_feet[1];
                dig_at[0] = g_feet[0];
                dig_at[1] = g_feet[1] - 2.0f;
                dig_at[2] = g_feet[2];
                // Absolute density, strongly negative: this is air now,
                // whatever the field says here.
                g_renderer.dig(dig_at[0], dig_at[1], dig_at[2], 3.5f, -4.0f, 1);
            }
            // Two different things, and the first test conflated them. The
            // moment the ground stops supporting the character is when physics
            // has followed the edit. Falling a whole metre from rest under
            // gravity of 22 takes another 18 frames all by itself, which is
            // not latency, it is gravity.
            if (dug && !unsupported && total > 4.0 && !g_physics.character_grounded()) {
                unsupported = true;
                unsupported_frame = frames;
            }
            if (dug && !fell && total > 4.0 && g_feet[1] < ground_before - 1.0) {
                fell = true;
                fall_frame = frames;
            }
            if (dug && !sent_away && total >= 9.0) {
                sent_away = true;
                ground_after = g_feet[1];
                // Far enough that every chunk around the hole retires.
                g_physics.place_character(400.0f, Spawn::above(400.0f, 400.0f),
                                          400.0f);
            }
            if (sent_away && !brought_back && total >= 14.0) {
                brought_back = true;
                g_physics.place_character(dig_at[0], ground_before + 12.0f, dig_at[2]);
            }

            sync_sea(float(total));
            g_physics.update(float(dt), 0.0f, 0.0f, false);
            g_physics.character_position(g_feet);
            if (brought_back) ground_returned = g_feet[1];

            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, float(total), v);
            g_renderer.render(v);
        }

        const engine::FrameStats st = g_renderer.stats();
        if (FILE* f = std::fopen("build/dig.txt", "w")) {
            std::fprintf(f, "dig a hole, %.0f s\n\n", dig_seconds);
            std::fprintf(f, "ground under the character before digging: %.2f m\n",
                         ground_before);
            std::fprintf(f, "dug a sphere of radius 3.5 m centred 2 m below it\n");
            if (unsupported) {
                std::fprintf(f, "physics stopped supporting it %llu frames after the edit\n",
                             unsupported_frame - dig_frame);
            } else {
                std::fprintf(f, "physics NEVER stopped supporting it\n");
            }
            if (fell) {
                std::fprintf(f, "it had fallen a metre %llu frames after the edit\n",
                             fall_frame - dig_frame);
                std::fprintf(f, "  of which %llu are gravity, not latency\n",
                             fall_frame - (unsupported ? unsupported_frame : dig_frame));
            } else {
                std::fprintf(f, "the character NEVER fell -- physics did not follow\n");
            }
            std::fprintf(f, "where it came to rest: %.2f m (%.2f m lower)\n",
                         ground_after, ground_before - ground_after);
            std::fprintf(f, "\nsent 400 m away so every chunk around the hole retired,\n");
            std::fprintf(f, "then brought back and dropped in again:\n");
            std::fprintf(f, "  it came to rest at %.2f m\n", ground_returned);
            std::fprintf(f, "  the hole %s\n",
                         ground_returned < ground_before - 1.0
                             ? "SURVIVED the chunk being rebuilt"
                             : "was LOST when the chunk was rebuilt");
            std::fprintf(f, "\noverlay: %zu bricks, %zu bytes (%.1f KB)\n",
                         st.edit_bricks, st.edit_bytes, double(st.edit_bytes) / 1024.0);
            std::fprintf(f, "chunks thrown away by the edit: %zu\n",
                         st.chunks_invalidated);
            std::fprintf(f, "physics bodies: %zu\n", g_physics.body_count());
            std::fclose(f);
        }

        // Captured in MESH mode, not the raymarch. The raymarch evaluates the
        // analytic field, which has no hole in it -- the edit exists only in
        // the overlay and therefore only in the meshed geometry.
        {
            engine::Camera c;
            // Straight down from well above. An oblique camera near a
            // hole keeps ending up inside the hillside beside it.
            // 45 degrees from 30 m: steep enough to see into the pit, far
            // enough that a 7 m hole is a fifth of the frame.
            c.x = dig_at[0] + 21.0f;
            c.y = dig_at[1] + 21.0f;
            c.z = dig_at[2];
            c.yaw = -1.5708f;
            c.pitch = -0.785f;
            engine::ViewConstants cv = {};
            fill_view(c, g_res_w, g_res_h, 0.0f, cv);
            g_renderer.set_mode(engine::Mode::Mesh);
            std::string e3;
            g_renderer.capture(cv, "build/b6_dig.bmp", e3);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (overhang_seconds > 0.0) {
        // B5 ran this against the trivial field's floating sphere, whose
        // underside sat at a literal y = 13. The generated world has no such
        // landmark, so the test now goes looking for a real one: a column with
        // rock over air over rock, deep enough to stand in and solid enough
        // overhead to stop a jump. Without this the check would still pass and
        // mean nothing, because there would be nothing above the character at
        // all.
        float ov_x = 0.0f, ov_z = 0.0f;       // under the ceiling
        float ov_ground = 0.0f;               // the floor of the void
        float ov_under = 0.0f;                // the ceiling's underside
        float ov_gap = 0.0f;                  // how much headroom it leaves
        float ov_span = 0.0f;                 // how far it reaches in plan
        float ov_thick = 0.0f;                // how thick the slab is
        float ov_slope = 0.0f;                // underside rise per metre, worst way
        bool  ov_found = false;
        bool  ov_fallback = false;
        float best_fallback_span = -1.0f;
        float fb[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        {
            const engine::WorldGpu& wg = g_renderer.world();
            const float step = 0.25f;
            for (int ring = 1; ring <= 300 && !ov_found; ++ring) {
                const float rad = float(ring) * 6.0f;
                const int spokes = ring * 8;
                for (int sp = 0; sp < spokes && !ov_found; ++sp) {
                    // Rejection-free and good enough for a search: this is a
                    // test fixture, not the generator, so an angle is fine
                    // here where invariant 9 would forbid it upstream.
                    const float a = 6.2831853f * float(sp) / float(spokes);
                    const float x = rad * std::cos(a), z = rad * std::sin(a);
                    const float grade = wg.height(x, z);
                    // From well above the heightfield, because the layer-6
                    // overhang term puts rock up to its own scale ABOVE it,
                    // and that rock is the thing being looked for.
                    const float top = grade + 40.0f;

                    // Downward: the first rock, then the air under it, then
                    // the floor. The first rock must have real thickness, or a
                    // single noisy sample reads as a ceiling.
                    float roof_bottom = 0.0f, roof_top = 0.0f;
                    bool in_roof = false, have_roof = false;
                    for (float y = top; y > grade - 20.0f; y -= step) {
                        const bool rock = wg.density(x, y, z) > 0.0f;
                        if (rock && !in_roof) { in_roof = true; roof_top = y; }
                        if (!rock && in_roof) {
                            roof_bottom = y;
                            if (roof_top - roof_bottom >= 1.5f) have_roof = true;
                            break;
                        }
                    }
                    if (!have_roof) continue;

                    // The void below it, and the floor it stands on.
                    float floor_y = 0.0f;
                    bool have_floor = false;
                    for (float y = roof_bottom; y > roof_bottom - 60.0f; y -= step) {
                        if (wg.density(x, y, z) > 0.0f) {
                            floor_y = y;
                            have_floor = true;
                            break;
                        }
                    }
                    if (!have_floor) continue;
                    const float gap = roof_bottom - floor_y;
                    if (gap < 3.0f) continue;        // no room for the capsule
                    // Near grade, or it is a cave roof rather than an
                    // overhang. The first version of this search did not say
                    // so and found a ceiling 45 m underground, which the
                    // character could only reach by being placed inside it.
                    if (floor_y < grade - 10.0f) continue;
                    if (roof_top < grade) continue;  // the slab is above the surface

                    // How far the roof reaches in plan, at the height it
                    // would have to stop something. A slab that is thick but
                    // only as wide as the capsule does not stop a launch --
                    // the capsule rises beside it -- so the width is measured
                    // and printed rather than assumed, and the first version
                    // of this test reported "passed straight THROUGH" for a
                    // roof 1.5 m thick without saying how wide it was.
                    const float probe = roof_bottom + 0.5f;
                    float span = 0.0f;
                    for (float rr = 0.5f; rr <= 12.0f; rr += 0.5f) {
                        bool all_solid = true;
                        for (int d = 0; d < 4 && all_solid; ++d) {
                            const float ox = (d == 0 ? rr : d == 1 ? -rr : 0.0f);
                            const float oz = (d == 2 ? rr : d == 3 ? -rr : 0.0f);
                            if (wg.density(x + ox, probe, z + oz) <= 0.0f) all_solid = false;
                        }
                        if (!all_solid) break;
                        span = rr;
                    }
                    // A roof the capsule can rise beside is not a test of
                    // anything, so a wide one is preferred -- but a narrow one
                    // is kept as a fallback rather than reporting that the
                    // world has no overhangs at all, which would be the wrong
                    // conclusion from the wrong threshold.
                    //
                    // And how level the underside is. A capsule launched at an
                    // inclined roof slides along it -- collide-and-slide keeps
                    // the tangential part of the velocity -- and off the edge of
                    // a narrow one. The v9 world's first real ceiling was solid
                    // 1 m out and inclined; the capsule hit it, slid 2.5 m
                    // sideways in ten frames, cleared the edge and rose past,
                    // and the first version of this test called that "passed
                    // straight THROUGH". Physics was right; the fixture was not.
                    float slope = 0.0f;
                    {
                        const float off[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                        for (int d = 0; d < 4; ++d) {
                            const float qx = x + off[d][0], qz = z + off[d][1];
                            float under = roof_bottom;
                            bool got = false;
                            for (float y = roof_bottom + 3.0f; y > roof_bottom - 3.0f; y -= 0.05f) {
                                if (wg.density(qx, y, qz) > 0.0f && wg.density(qx, y - 0.05f, qz) <= 0.0f) {
                                    under = y; got = true; break;
                                }
                            }
                            const float dy = got ? std::fabs(under - roof_bottom) : 3.0f;
                            if (dy > slope) slope = dy;   // metres per metre
                        }
                    }
                    const bool good = span >= 3.0f && slope <= 0.4f;
                    if (!good) {
                        // Kept as a fallback: the widest roof seen, so a world
                        // without a good one still gets the best test it has,
                        // and the report says which it was.
                        if (span > best_fallback_span) {
                            best_fallback_span = span;
                            ov_fallback = true;
                            fb[0] = x; fb[1] = z; fb[2] = floor_y; fb[3] = roof_bottom;
                            fb[4] = gap; fb[5] = span; fb[6] = roof_top - roof_bottom; fb[7] = slope;
                        }
                        continue;
                    }
                    ov_span = span;
                    ov_thick = roof_top - roof_bottom;
                    ov_slope = slope;

                    ov_x = x; ov_z = z;
                    ov_ground = floor_y;
                    ov_under = roof_bottom;
                    ov_gap = gap;
                    ov_found = true;
                }
            }
        }
        bool ov_is_fallback = false;
        if (!ov_found && ov_fallback) {
            ov_found = true;
            ov_is_fallback = true;
            ov_x = fb[0]; ov_z = fb[1]; ov_ground = fb[2]; ov_under = fb[3];
            ov_gap = fb[4]; ov_span = fb[5]; ov_thick = fb[6]; ov_slope = fb[7];
        }
        if (!ov_found) {
            if (FILE* f = std::fopen("build/overhang.txt", "w")) {
                std::fprintf(f, "no overhang within 1800 m of the origin, so there\n"
                                "was nothing to test. That is a finding about the\n"
                                "world, not a pass.\n");
                std::fclose(f);
            }
            g_renderer.shutdown();
            g_physics.shutdown();
            return 0;
        }

        g_renderer.set_vsync(true);
        g_walk = true;
        // Approach from 24 m away along -z, on the surface, so the walk in is
        // over open ground.
        g_physics.place_character(ov_x, g_renderer.world().height(ov_x, ov_z - 24.0f) + 2.0f,
                                  ov_z - 24.0f);
        g_physics.character_position(g_feet);
        g_camera.yaw = 0.0f;
        g_camera.pitch = -0.05f;

        LARGE_INTEGER ofreq, ostart, oprev;
        QueryPerformanceFrequency(&ofreq);
        QueryPerformanceCounter(&ostart);
        oprev = ostart;

        double y_max = -1e9, y_under_max = -1e9, y_under_min = 1e9;
        unsigned long long under_frames = 0, climbed_frames = 0;
        bool shot_taken = false;
        // Phase two: once under the sphere, go straight up at it.
        bool launched = false;
        bool placed_under = false;
        double launch_peak = -1e9;
        // What physics holds above the capsule at the moment of launch, and
        // how the capsule's feet moved over the first frames after it.
        engine::PhysicsWorld::UpProbe launch_probe;
        int slab_shapes[4] = {-1, -1, -1, -1};     // LOD 0 chunks floor..slab top
        int slab_keys_y[4] = {0, 0, 0, 0};
        int slab_nkeys = 0;
        std::vector<float> after_launch;
        std::vector<float> after_side;
        bool crossed = false;
        float side_at_cross = 0.0f;

        // Phase B: a ceiling the world cannot fail to provide. A sphere of
        // air dug a few metres under flat ground is a dome over the capsule,
        // and a dome funnels any sideways slide back to its apex -- so if
        // collision works the capsule MUST stop, whatever the terrain grew.
        // Phase A depends on the world having a wide, level roof near spawn,
        // and the v9 world does not; this does not depend on anything.
        const float kCavR = 3.5f, kCavDepth = 7.0f;
        bool cav_dug = false, cav_placed = false, cav_launched = false, cav_site = false;
        float cav_x = 0.0f, cav_y = 0.0f, cav_z = 0.0f, cav_grade = 0.0f;
        double cav_head_peak = -1e9;
        engine::PhysicsWorld::UpProbe cav_probe;
        int cav_shape = -1;
        // How long an overhang chunk is a solid-filled heightfield: until its
        // mesh shape lands, which waits in a 2-a-frame queue.
        size_t peak_mesh_backlog = 0;
        double backlog_clear_at = -1.0;

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - ostart.QuadPart) / double(ofreq.QuadPart);
            const double dt = double(now.QuadPart - oprev.QuadPart) / double(ofreq.QuadPart);
            oprev = now;
            if (total >= overhang_seconds) break;

            sync_physics_terrain();
            // Stand still for the first two seconds: the mesh shape takes four
            // frames to arrive and the world has to stream in at all.
            float speed = total < 2.0 ? 0.0f : 4.0f;

            // Phase two, on a clock rather than on position. The capsule
            // slides laterally on slopes, so "near the centre" drifted it to
            // the rim of the sphere's footprint where the underside is high
            // or absent -- which is not a test of anything. Put it exactly
            // under the middle, let it settle, then fire.
            //
            // 45 m/s against gravity of 22 is about 46 m of rise, three times
            // the 14.6 m to the underside, so a short peak means something
            // stopped it rather than that it ran out of speed.
            if (total >= 9.0 && !placed_under) {
                placed_under = true;
                g_physics.place_character(ov_x, ov_ground + 1.0f, ov_z);
            }
            if (total >= 10.5 && !launched) {
                launched = true;
                const float head = g_feet[1] + g_physics.character_height();
                launch_probe = g_physics.probe_up(g_feet[0], head, g_feet[2], 60.0f);
                // Every LOD 0 chunk the column passes through from the floor to
                // the slab's top: which kind of body stands for each.
                const float S0 = engine::lod_chunk_size(0);
                const int kx = int(std::floor(ov_x / S0)), kz = int(std::floor(ov_z / S0));
                const int y0 = int(std::floor(ov_ground / S0));
                const int y1 = int(std::floor((ov_under + ov_thick) / S0));
                for (int ky = y0; ky <= y1 && slab_nkeys < 4; ++ky) {
                    engine::ChunkKey k; k.x = kx; k.y = ky; k.z = kz; k.lod = 0;
                    slab_keys_y[slab_nkeys] = ky;
                    slab_shapes[slab_nkeys++] = g_physics.chunk_shape(k);
                }
                g_physics.launch_character(45.0f);
            }
            if (placed_under) speed = 0.0f;

            if (total >= 14.0 && !cav_dug) {
                cav_dug = true;
                // Flat land near spawn, well above the sea.
                const engine::WorldGpu& wg = g_renderer.world();
                const float sea = wg.params().sea_level;
                for (int i = 0; i < 400 && !cav_site; ++i) {
                    const float cx = 40.0f + 8.0f * float(i % 20), cz = 40.0f + 8.0f * float(i / 20);
                    const float h = wg.height(cx, cz);
                    if (h < sea + 8.0f) continue;
                    float worst = 0.0f;
                    const float o[4][2] = {{4, 0}, {-4, 0}, {0, 4}, {0, -4}};
                    for (int d = 0; d < 4; ++d) {
                        const float dh = std::fabs(wg.height(cx + o[d][0], cz + o[d][1]) - h);
                        if (dh > worst) worst = dh;
                    }
                    if (worst > 1.5f) continue;
                    cav_site = true;
                    cav_x = cx; cav_z = cz; cav_grade = h;
                    cav_y = h - kCavDepth;
                }
                if (cav_site) {
                    g_renderer.dig(cav_x, cav_y, cav_z, kCavR, -4.0f, 1);
                    // Stand on the surface above it while it remeshes, so
                    // the chunks around it are the finest ones.
                    g_physics.place_character(cav_x, cav_grade + 1.0f, cav_z);
                }
            }
            if (total >= 17.0 && cav_site && !cav_placed) {
                cav_placed = true;
                // A metre up from the cavity's floor, where it is 4.9 m wide.
                g_physics.place_character(cav_x, cav_y - kCavR + 1.0f, cav_z);
            }
            if (total >= 17.5 && cav_placed && !cav_launched) {
                cav_launched = true;
                const float head = g_feet[1] + g_physics.character_height();
                cav_probe = g_physics.probe_up(g_feet[0], head, g_feet[2], 20.0f);
                const float S0 = engine::lod_chunk_size(0);
                engine::ChunkKey k;
                k.x = int(std::floor(cav_x / S0));
                k.y = int(std::floor((cav_y + kCavR) / S0));
                k.z = int(std::floor(cav_z / S0));
                k.lod = 0;
                cav_shape = g_physics.chunk_shape(k);
                g_physics.launch_character(45.0f);
            }
            if (total >= 14.0) speed = 0.0f;
            {
                const size_t bl = g_renderer.stats().mesh_backlog;
                if (bl > peak_mesh_backlog) peak_mesh_backlog = bl;
                if (bl == 0 && backlog_clear_at < 0.0 && total > 1.0) backlog_clear_at = total;
                if (bl > 0) backlog_clear_at = -1.0;
            }

            sync_sea(float(total));
            g_physics.update(float(dt), 0.0f, speed, false);
            g_physics.character_position(g_feet);
            if (launched && total < 14.0 && g_feet[1] > launch_peak) launch_peak = g_feet[1];
            if (cav_launched) {
                const double hd = double(g_feet[1]) + double(g_physics.character_height());
                if (hd > cav_head_peak) cav_head_peak = hd;
            }
            if (launched && total < 14.0 && !crossed &&
                g_feet[1] + g_physics.character_height() > ov_under + 0.5f) {
                crossed = true;
                const float cx = g_feet[0] - ov_x, cz = g_feet[2] - ov_z;
                side_at_cross = std::sqrt(cx * cx + cz * cz);
            }
            if (launched && total < 14.0 && after_launch.size() < 24) {
                after_launch.push_back(g_feet[1]);
                // How far it has moved sideways from where it was launched:
                // a capsule that slides along an inclined underside and off
                // its edge is not one that went through it.
                const float sx = g_feet[0] - ov_x, sz = g_feet[2] - ov_z;
                after_side.push_back(std::sqrt(sx * sx + sz * sz));
            }

            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, float(total), v);
            g_renderer.render(v);

            if (total > 2.0 && total < 14.0) {
                if (g_feet[1] > y_max) y_max = g_feet[1];
                // Inside the ceiling's footprint in plan: if the character
                // is here and below its underside, it is beneath the overhang.
                const float dx = g_feet[0] - ov_x, dz = g_feet[2] - ov_z;
                if (dx * dx + dz * dz < 100.0f) {
                    if (g_feet[1] > ov_under) {
                        ++climbed_frames;
                    } else {
                        ++under_frames;
                        if (g_feet[1] > y_under_max) y_under_max = g_feet[1];
                        if (g_feet[1] < y_under_min) y_under_min = g_feet[1];
                    }
                    if (!shot_taken && dx * dx + dz * dz < 9.0f) {
                        shot_taken = true;
                        engine::Camera c = g_camera;
                        // Beside and slightly below, looking up past the
                        // capsule at the sphere it is standing under.
                        // Far enough back that the capsule and the thing
                        // 14 m above it both fit one 60-degree frame: closer
                        // in, the sphere is out of shot above the character.
                        // Back along the path just walked: open ground, so
                        // nothing occludes the capsule, and far enough that
                        // the sphere 14 m above it is still in frame.
                        c.x = g_feet[0];
                        c.y = g_feet[1] + 2.5f;
                        c.z = g_feet[2] - 22.0f;
                        c.yaw = 0.0f;
                        c.pitch = 0.25f;
                        engine::ViewConstants cv = {};
                        fill_view(c, g_res_w, g_res_h, 0.0f, cv);
                        const engine::Mode was = g_renderer.mode();
                        g_renderer.set_mode(engine::Mode::Mesh);
                        std::string e2;
                        g_renderer.capture(cv, "build/b5_overhang.bmp", e2);
                        g_renderer.set_mode(was);
                    }
                }
            }
        }

        const engine::FrameStats st = g_renderer.stats();
        if (FILE* f = std::fopen("build/overhang.txt", "w")) {
            std::fprintf(f, "walking under the overhang, %.0f s\n", overhang_seconds);
            // A run where the window never got a size renders nothing and
            // classifies nothing, but the time-driven flags below still fire
            // -- so the report cheerfully concluded "it was STOPPED by the
            // overhang" off zero frames of simulation. A check that draws a
            // conclusion from no data is worse than no check, so say it here,
            // first, where it cannot be missed.
            if (st.chunks_classified == 0) {
                std::fprintf(f, "\n*** THIS RUN SIMULATED NOTHING. No chunk was ever\n");
                std::fprintf(f, "*** classified, so no geometry and no physics existed.\n");
                std::fprintf(f, "*** Every number below is void. Run it again.\n\n");
            }
            std::fprintf(f, "the ceiling found: over (%.1f, %.1f), underside at\n",
                         ov_x, ov_z);
            std::fprintf(f, "y = %.2f with a floor at y = %.2f, so %.2f m of headroom\n",
                         ov_under, ov_ground, ov_gap);
            std::fprintf(f, "the slab is %.2f m thick and stays solid %.1f m out in\n"
                            "every direction, against a capsule %.2f m across\n\n",
                         ov_thick, ov_span, g_physics.character_radius() * 2.0f);
            std::fprintf(f, "%s roof: underside rises at most %.2f m per metre (good: >= 3 m wide, <= 0.40)\n",
                         ov_is_fallback ? "FALLBACK (no wide, level roof found)" : "a wide, near-level",
                         ov_slope);
            std::fprintf(f, "frames inside the ceiling's footprint: %llu\n", under_frames);
            std::fprintf(f, "feet while under it: min %.2f m, max %.2f m\n",
                         under_frames ? y_under_min : 0.0,
                         under_frames ? y_under_max : 0.0);
            std::fprintf(f, "frames spent ABOVE the underside (climbed onto it): %llu\n",
                         climbed_frames);
            std::fprintf(f, "highest the feet ever reached: %.2f m\n", y_max);
            std::fprintf(f, "\nlaunched straight up at the underside: %s\n",
                         launched ? "yes" : "NO - never reached the centre");
            if (launched) {
                std::fprintf(f, "  the capsule's feet peaked at %.2f m\n", launch_peak);
                std::fprintf(f, "  its head therefore reached %.2f m\n",
                             launch_peak + double(g_physics.character_height()));
                if (ov_span < 1.0f) {
                    std::fprintf(f, "  the roof is only %.1f m wide, which a capsule"
                                    " %.2f m across can\n  rise beside, so what"
                                    " follows is not evidence about the ceiling\n",
                                 ov_span, g_physics.character_radius() * 2.0f);
                }
                // The verdict is about WHERE the head crossed the underside,
                // not only whether it got higher than it.
                const char* verdict =
                    !crossed ? "it was STOPPED by the overhang"
                    : side_at_cross >= ov_span
                        ? "it SLID OFF the roof's edge and rose past it -- not a collision failure"
                        : "it went THROUGH the overhang inside its footprint -- a COLLISION FAILURE";
                std::fprintf(f, "  the underside is at %.2f m; ", ov_under);
                if (crossed)
                    std::fprintf(f, "the head crossed it %.2f m sideways, against a roof %.1f m wide; ",
                                 side_at_cross, ov_span);
                std::fprintf(f, "so %s\n", verdict);
            }
            if (launched) {
                const char* kind[3] = {"NO BODY", "heightfield", "mesh shape"};
                std::fprintf(f, "  at the launch, a ray up from the head: front faces %s, any face %s",
                             launch_probe.hit_front ? "hit" : "missed",
                             launch_probe.hit_any ? "hit" : "missed");
                if (launch_probe.hit_any)
                    std::fprintf(f, " at %.2f m (a %s, LOD %d)", launch_probe.dist_any,
                                 launch_probe.is_mesh ? "mesh shape" : "heightfield",
                                 launch_probe.lod);
                std::fprintf(f, "\n  LOD 0 chunks in that column, floor to slab top:");
                for (int i = 0; i < slab_nkeys; ++i)
                    std::fprintf(f, " [y %d: %s]", slab_keys_y[i],
                                 slab_shapes[i] >= 0 ? kind[slab_shapes[i]] : "?");
                std::fprintf(f, "\n  feet over the first frames after launch (y m / metres sideways):");
                for (size_t i = 0; i < after_launch.size(); ++i)
                    std::fprintf(f, " %.2f/%.2f", after_launch[i], after_side[i]);
                std::fprintf(f, "\n");
            }
            // Phase B's verdict. The apex of the dome is the roof; a skin of
            // half a metre allows for Jolt's character padding and for the
            // mesh sitting off the field at the voxel.
            std::fprintf(f, "\nphase B, a cavity dug for the purpose (radius %.1f m, %.1f m under flat ground):\n",
                         kCavR, kCavDepth);
            if (!cav_site) {
                std::fprintf(f, "  NO SITE: no flat land above the sea near spawn, so nothing was dug\n");
            } else if (!cav_launched) {
                std::fprintf(f, "  NOT RUN: the run ended before the launch\n");
            } else {
                const double apex = double(cav_y) + double(kCavR);
                const char* kind[3] = {"NO BODY", "heightfield", "mesh shape"};
                std::fprintf(f, "  at (%.0f, %.0f): dome apex at %.2f m, %.2f m of rock above it\n",
                             cav_x, cav_z, apex, double(cav_grade) - apex);
                std::fprintf(f, "  the chunk holding the apex is a %s; a ray up from the head %s",
                             cav_shape >= 0 ? kind[cav_shape] : "?",
                             cav_probe.hit_any ? "hit" : "MISSED");
                if (cav_probe.hit_any) std::fprintf(f, " at %.2f m", cav_probe.dist_any);
                std::fprintf(f, "\n  launched at 45 m/s, the head peaked at %.2f m: %s\n", cav_head_peak,
                             cav_head_peak <= apex + 0.5 ? "STOPPED by the roof -- collision holds"
                                                         : "went THROUGH the roof -- a COLLISION FAILURE");
            }
            std::fprintf(f, "chunks classified: %llu, needing a mesh: %llu (%.1f%%)\n",
                         st.chunks_classified, st.chunks_needing_mesh,
                         st.chunks_classified ? 100.0 * double(st.chunks_needing_mesh) /
                                                     double(st.chunks_classified) : 0.0);
            std::fprintf(f, "mesh shapes delivered: %llu, still waiting: %zu\n",
                         st.mesh_shapes_delivered, st.mesh_backlog);
            std::fprintf(f, "mesh-shape backlog: peak %zu chunks, last cleared at %.1f s\n",
                         peak_mesh_backlog, backlog_clear_at);
            std::fprintf(f, "physics bodies: %zu total, %zu of them mesh shapes\n",
                         g_physics.body_count(), g_physics.mesh_body_count());
            std::fprintf(f, "mesh vertices checked against the field: %llu, worst %.4f m at a %.1f m voxel\n",
                         g_mesh_verts_checked, g_mesh_resid_max, g_mesh_resid_voxel);
            std::fprintf(f, "mesh shape vertices span y %.2f .. %.2f m\n",
                         g_mesh_y_lo, g_mesh_y_hi);
            std::fprintf(f, "biggest mesh patch: %zu vertices, %zu indices\n",
                         g_mesh_max_verts, g_mesh_max_idx);
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (leak_mode) {
        // --leak-test (ADR-004 L6): the failure every GI is judged by.
        // A sphere of air dug 10 m under flat ground -- sealed, its roof six
        // metres of rock -- and the camera in it: with no light inside, its
        // luminance must be ~0, and a torch must fill it. Measured as the
        // exposure meter's mean (nits, 10-90% band) after 240 frames, each
        // config against the same chamber.
        std::remove("build/leak_report.txt");
        FILE* f = std::fopen("build/leak_report.txt", "w");
        if (!f) return 1;
        const engine::WorldGpu& wg = g_renderer.world();
        const float sea = wg.params().sea_level;
        bool site = false;
        float cx = 0.0f, cz = 0.0f, grade = 0.0f;
        // From the spawn, as every other mode starts: from (40, 40), the
        // pre-v16 centre, v18's archipelago put the search in the sea on
        // every seed tried, and the test reported nothing.
        for (int i = 0; i < 400 && !site; ++i) {
            const float x = g_spawn.x + 8.0f * float(i % 20) - 76.0f, z = g_spawn.z + 8.0f * float(i / 20) - 76.0f;
            const float h = wg.height(x, z);
            if (h < sea + 12.0f) continue;
            float worst = 0.0f;
            const float o[4][2] = {{6, 0}, {-6, 0}, {0, 6}, {0, -6}};
            for (int d = 0; d < 4; ++d) worst = (std::max)(worst, std::fabs(wg.height(x + o[d][0], z + o[d][1]) - h));
            if (worst > 1.5f) continue;
            site = true;
            cx = x; cz = z; grade = h;
        }
        if (!site) {
            std::fprintf(f, "no flat site near spawn\n");
            std::fclose(f);
            g_renderer.shutdown();
            g_physics.shutdown();
            return 1;
        }
        const float kR = 4.0f, kDepth = 10.0f;
        const float cy = grade - kDepth;
        int leak_frames = 240;
        {
            const size_t k = hl.find("--leak-frames ");
            if (k != std::string::npos) leak_frames = std::atoi(hl.c_str() + k + 14);
        }
        g_renderer.dig(cx, cy, cz, kR, -4.0f, 1);
        std::fprintf(f, "leak test (ADR-004 L6): a sphere of air r %.1f m, centre %.1f m under flat ground at (%.0f, %.1f, %.0f); "
                        "roof %.1f m of rock\n",
                     kR, kDepth, cx, cy, cz, kDepth - kR);
        std::fprintf(f, "\n");
        // `hf`: the heightfield GI; without it the bare two-hemisphere
        // fallback is what leaked 566 nits. (DDGI's probe configurations went
        // with hardware RT: git tag rt-last.)
        struct Cfg { const char* name; bool inside, torch, fog, hf; };
        const Cfg cfgs[] = {
            {"sealed, heightfield GI", true, false, true, true},
            {"sealed, heightfield GI, no mist", true, false, false, true},
            {"sealed, bare fallback (--no-hfgi)", true, false, true, false},
            {"sealed, heightfield GI, torch", true, true, true, true},
            {"outside, standing on the ground above", false, false, true, true},
        };
        double dark = -1.0, dark_clear = -1.0, fallback = -1.0, torch = -1.0;
        // Settle inside first: the chamber is re-meshed over the first frames.
        {
            g_camera.x = cx; g_camera.y = cy; g_camera.z = cz;
            g_camera.yaw = 0.0f; g_camera.pitch = -0.35f;
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            g_renderer.capture(v, "build/leak.bmp", err);
            for (int i = 0; i < 300; ++i) g_renderer.step_offscreen(v);
        }
        for (const Cfg& c : cfgs) {
            g_renderer.set_carried_torch(c.torch);
            g_renderer.set_fog(c.fog);
            g_renderer.set_hfgi(c.hf);
            if (c.inside) {
                g_camera.x = cx; g_camera.y = cy; g_camera.z = cz;
                g_camera.yaw = 0.0f; g_camera.pitch = -0.35f;
            } else {
                g_camera.x = cx; g_camera.y = grade + 1.7f; g_camera.z = cz + 6.0f;
                g_camera.yaw = 0.0f; g_camera.pitch = -0.3f;
            }
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            g_renderer.capture(v, "build/leak.bmp", err);
            for (int i = 0; i < leak_frames; ++i) g_renderer.step_offscreen(v);
            char path[64];
            std::snprintf(path, sizeof path, "build/leak_%d.bmp", int(&c - cfgs));
            const bool ok = g_renderer.capture(v, path, err);
            const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
            // The meter's own target stops at EV100 -2 (0.03 nits), so read
            // its histogram instead: the mean of the 10-90% band, in log2,
            // the way the meter weighs it -- down to 0.001 nits.
            double nits = -1.0;
            if (ex.valid && !ex.bins.empty()) {
                double total = 0.0;
                for (unsigned b : ex.bins) total += b;
                const double step = (ex.log_max - ex.log_min) / double(ex.bins.size());
                double seen = 0.0, acc = 0.0, w = 0.0;
                for (size_t b = 0; b < ex.bins.size(); ++b) {
                    const double lo = seen / total, hi = (seen + ex.bins[b]) / total;
                    seen += ex.bins[b];
                    const double in = (std::min)(hi, 0.9) - (std::max)(lo, 0.1);
                    if (in <= 0.0) continue;
                    acc += in * (ex.log_min + (double(b) + 0.5) * step);
                    w += in;
                }
                if (w > 0.0) nits = std::exp2(acc / w);
            }
            std::fprintf(f, "  %-40s %s mean %.4g nits (EV100 %.2f) -> %s\n", c.name, ok ? "" : "CAPTURE FAILED", nits,
                         ex.ev100, path);
            if (c.inside && !c.torch && c.fog && c.hf) dark = nits;
            if (c.inside && !c.torch && !c.fog && c.hf) dark_clear = nits;
            if (c.inside && !c.torch && !c.hf) fallback = nits;
            if (c.inside && c.torch) torch = nits;
        }
        g_renderer.set_carried_torch(false);
        g_renderer.set_fog(true);
        g_renderer.set_hfgi(true);
        // A full moon puts ~0.01 nits on a meadow; sealed and unlit must be
        // well under that.
        std::fprintf(f, "\nverdict: sealed and unlit, the heightfield GI %.3g nits with mist, %.3g without (%s) -- under "
                        "0.01, a moonlit meadow; the bare fallback leaks %.4g; a carried torch %.3g\n",
                     dark, dark_clear, dark >= 0.0 && dark < 0.01 && dark_clear < 0.01 ? "PASS" : "LEAKS", fallback, torch);
        // --- A HUT ON THE SURFACE (ADR-009 decision 8, phase 3) ------------
        // The chamber above is the failure a GI is judged by; this is the
        // same question asked of the thing a PLAYER makes. A sealed hut
        // standing in full daylight must read as a dark room.
        //
        // WHAT IT NOW MEASURES IS A SCALAR, not a flood. Phase 3
        // voxelised the pieces into the near field's 1 m lattice and told
        // the sky-access flood about them, and the flood's distance to
        // the sky was half the verdict here. That is gone: a 1 m lattice
        // cannot represent a doorway (build_gi.h), so a building is
        // one enclosure scalar on the sky term, cast against the pieces'
        // own boxes. So the check is the RATIO -- a sealed hut must land
        // at the floor that scalar is allowed, which says the rays really
        // were all blocked rather than most of them.
        //
        // THE TEST CARRIES ITS OWN CONTROL: `--no-build-gi` leaves the
        // hut drawn, shadowing and collidable, and tells the lighting
        // nothing about it. So the comparison is of one scene with
        // itself, and the only thing that moves is what it was told.
        {
            const float hx = cx + 24.0f, hz = cz;
            const float hgy = wg.height(hx, hz);
            std::fprintf(f, "\na hut on the surface at (%.0f, %.1f, %.0f), 4 m across, two courses of "
                            "wall and a roof\n", hx, hgy, hz);
            const int t_floor = g_pieces.find("wood_floor_2x2");
            const int t_wall = g_pieces.find("wood_wall_2x2");
            const int t_roof = g_pieces.find("wood_roof_2x2");
            if (!g_build_ok || t_floor < 0 || t_wall < 0 || t_roof < 0) {
                std::fprintf(f, "  VOID: the piece table did not load\n");
            } else {
                auto yq = [](float deg, float q[4]) {
                    const float r = deg * 3.14159265f / 180.0f;
                    q[0] = 0.0f; q[1] = std::sin(r * 0.5f); q[2] = 0.0f; q[3] = std::cos(r * 0.5f);
                };
                uint32_t door[2] = {0, 0};
                float q0[4];
                yq(0.0f, q0);
                // ALL FOUR TILES AT ONE HEIGHT, and the walls on top of
                // them. Laid at each tile's own ground the deck steps by a
                // few centimetres over this site, which leaves a hairline
                // slot between a tile's top and the wall standing on it --
                // and a slot is a real opening: once the rays reached below
                // the horizon (build_gi.h) a "sealed" hut read 30% open
                // through it. The word is sealed or the test says nothing.
                for (int i = 0; i < 4; ++i) {
                    const float px = hx + ((i & 1) ? 1.0f : -1.0f), pz = hz + ((i & 2) ? 1.0f : -1.0f);
                    const float p[3] = {px, hgy, pz};
                    g_structures.place(t_floor, p, q0, 0.0);
                }
                const float top = hgy + 0.12f;
                for (int course = 0; course < 2; ++course)
                    for (int side = 0; side < 4; ++side)
                        for (int half = 0; half < 2; ++half) {
                            const float al = half ? 1.0f : -1.0f;
                            float p[3], q[4];
                            if (side == 0) { p[0] = hx + al; p[2] = hz - 2.0f; yq(0.0f, q); }
                            else if (side == 1) { p[0] = hx + al; p[2] = hz + 2.0f; yq(0.0f, q); }
                            else if (side == 2) { p[0] = hx - 2.0f; p[2] = hz + al; yq(90.0f, q); }
                            else { p[0] = hx + 2.0f; p[2] = hz + al; yq(90.0f, q); }
                            p[1] = top + 2.0f * float(course);
                            const uint32_t id = g_structures.place(t_wall, p, q, 0.0);
                            if (side == 0 && half == 0) door[course] = id;
                        }
                // A FLAT CEILING OF FLOOR PIECES, not a gabled roof. Two
                // 2x2 roof slopes over a square hut leave the two GABLE
                // ENDS open -- four square metres of sky each -- and the
                // first version of this measured 29.6 nits inside a "sealed"
                // hut that was open to the sky at both ends. The word is
                // sealed or the test says nothing.
                (void)t_roof;
                for (int i = 0; i < 4; ++i) {
                    const float p[3] = {hx + ((i & 1) ? 1.0f : -1.0f), top + 4.0f,
                                        hz + ((i & 2) ? 1.0f : -1.0f)};
                    g_structures.place(t_floor, p, q0, 0.0);
                }
                g_renderer.set_structures(&g_structures);
                build_world_changed();

                // Eye height inside, and the same spot as it was in the
                // open before the hut went up.
                int sky_dist = 0;
                auto measure = [&](const char* name, const char* path) {
                    g_camera.x = hx; g_camera.y = hgy + 1.5f; g_camera.z = hz;
                    g_camera.yaw = 0.0f; g_camera.pitch = -0.1f;
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    std::string err;
                    g_renderer.capture(v, path, err);
                    for (int i = 0; i < leak_frames; ++i) g_renderer.step_offscreen(v);
                    g_renderer.capture(v, path, err);
                    const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
                    double nits = -1.0;
                    if (ex.valid && !ex.bins.empty()) {
                        double total = 0.0;
                        for (unsigned b : ex.bins) total += b;
                        const double step = (ex.log_max - ex.log_min) / double(ex.bins.size());
                        double seen = 0.0, acc = 0.0, w = 0.0;
                        for (size_t b = 0; b < ex.bins.size(); ++b) {
                            const double lo2 = seen / total, hi2 = (seen + ex.bins[b]) / total;
                            seen += ex.bins[b];
                            const double in = (std::min)(hi2, 0.9) - (std::max)(lo2, 0.1);
                            if (in <= 0.0) continue;
                            acc += in * (ex.log_min + (double(b) + 0.5) * step);
                            w += in;
                        }
                        if (w > 0.0) nits = std::exp2(acc / w);
                    }
                    // The flood's distance to the sky is printed for what
                    // it still means -- the field's and the edits' own
                    // sealing -- and is no longer part of the verdict: a
                    // hut is not in the flood any more, so over open
                    // ground it reads 0 whether or not one is standing
                    // here.
                    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                    std::fprintf(f, "  %-44s mean %.4g nits (EV100 %.2f), %zu boxes, the enclosure at "
                                    "the eye %.3f, the camera %d m from the sky by path (darkness "
                                    "%.2f) -> %s\n",
                                 name, nits, ex.ev100, g_renderer.build_boxes(),
                                 g_renderer.build_enclosure_at(eye),
                                 g_renderer.near_field().camera_sky_dist(),
                                 g_renderer.near_field().camera_dark(), path);
                    sky_dist = g_renderer.near_field().camera_sky_dist();
                    return nits;
                };
                const double sealed_told = measure("sealed, the GI told", "build/leak_hut.bmp");
                const float eye0[3] = {hx, hgy + 1.5f, hz};
                const float sealed_enc = g_renderer.build_enclosure_at(eye0);
                // WHERE THE SCALAR ACTUALLY LANDS, over the surfaces a room
                // is made of and not only at the eye: the shader evaluates it
                // per pixel, and the mean of the picture is what the meter
                // reads. Printed before anything is measured, so a reading
                // that disagrees with the nits says which of the two is wrong.
                {
                    const char* nm[] = {"floor centre", "floor corner", "wall face",
                                        "ceiling under", "mid air"};
                    const float pt[5][3] = {{hx, hgy + 0.14f, hz},
                                            {hx + 1.8f, hgy + 0.14f, hz + 1.8f},
                                            {hx, hgy + 2.0f, hz + 1.88f},
                                            {hx, hgy + 4.0f, hz},
                                            {hx, hgy + 1.5f, hz}};
                    std::fprintf(f, "  the enclosure over the room:");
                    for (int k = 0; k < 5; ++k)
                        std::fprintf(f, " %s %.3f;", nm[k], g_renderer.build_enclosure_at(pt[k]));
                    std::fprintf(f, "\n");
                }
                const int d_sealed = sky_dist;
                g_renderer.set_build_gi(false);
                const double sealed_blind = measure("sealed, the GI NOT told (--no-build-gi)",
                                                    "build/leak_hut_blind.bmp");
                const int d_blind = sky_dist;
                g_renderer.set_build_gi(true);

                // --- A LAMP IN THE SEALED ROOM (ADR-010 decision 7, phase 6) ---
                //
                // The room above is as dark as a timber shell is allowed to
                // be. Put one emissive piece in it and it must light up --
                // through the probe volume, with no entry in the light list
                // and no shadow map -- and NOTHING OUTSIDE IT MAY CHANGE,
                // which is the half that says the rays are occluded properly
                // rather than the lamp simply being added everywhere. The hut
                // is still sealed here, and the lamp is taken away again
                // before the doorway is opened, so every measurement after
                // this one is what it always was.
                bool ok_emit = false;
                {
                    const int t_lamp = g_pieces.find("mushroom_lamp");
                    if (t_lamp < 0) {
                        std::fprintf(f, "  VOID: no emissive piece in the table\n");
                    } else {
                        // Against the inside of the +z wall, a metre up.
                        const float lp[3] = {hx, top + 0.5f, hz + 1.8f};
                        const uint32_t lamp = g_structures.place(t_lamp, lp, q0, 0.0);
                        g_renderer.set_structures(&g_structures);
                        build_world_changed();
                        const double lit_day = measure("sealed, with one mushroom lamp in it",
                                                       "build/leak_hut_lamp.bmp");
                        // AND AT NIGHT, WHICH IS WHAT A LAMP IS FOR. By day
                        // a sealed shed is already at its floor of the open
                        // sky -- 5% of a daylit world is a dim but usable
                        // room -- and a lamp that doubled THAT would be a
                        // floodlight. The night reading is the one the
                        // verdict rests on; the daylight one is printed
                        // because "it is worth little at noon" is the right
                        // answer and should be seen to be true.
                        const float hour = g_renderer.time_of_day();
                        g_renderer.set_time_of_day(23.0f);
                        const double lit = measure("the same, at 23:00",
                                                   "build/leak_hut_lamp_night.bmp");
                        // THE CONTROL IS THE LAMP ITSELF: --no-build-emit
                        // leaves the panel placed, drawn and GLOWING and
                        // tells the room nothing, so the only thing that
                        // moves between these two is the light it sheds.
                        const float gain = g_renderer.build_emit();
                        g_renderer.set_build_emit(0.0f);
                        const double lamp_dark =
                            measure("at 23:00, its light not told (--no-build-emit)",
                                    "build/leak_hut_lamp_off.bmp");
                        g_renderer.set_build_emit(gain);
                        g_renderer.set_time_of_day(hour);
                        // WHERE ITS LIGHT LANDS, exactly rather than through
                        // the lattice: out along the panel's own normal, and
                        // the same height two metres outside the wall it
                        // hangs on. Outside must be ZERO and not merely
                        // small -- every one of the thirty-two rays blocked,
                        // which is a statement a nit count cannot make.
                        //
                        // THE NEAR POINT IS WHAT IS ASSERTED, and the reason
                        // is that this is ONE estimate and not the volume's
                        // accumulated one: a square metre seen from two
                        // metres is a third of a ray in thirty-two, so a
                        // single turn finding none of it is the honest
                        // answer and not a fault. Half a metre out it is
                        // most of the cap and no turn can miss it.
                        const float lz[4] = {0.5f, 1.0f, 2.0f, 3.0f};
                        double lux[4] = {0, 0, 0, 0};
                        for (int k = 0; k < 4; ++k) {
                            const float at[3] = {hx, top + 1.0f, hz + 1.74f - lz[k]};
                            float v[3] = {0, 0, 0};
                            g_renderer.build_emit_at(at, v);
                            lux[k] = (v[0] + v[1] + v[2]) / 3.0;
                        }
                        const float c_out[3] = {hx, top + 1.0f, hz + 4.0f};
                        float lux_out[3] = {0, 0, 0};
                        g_renderer.build_emit_at(c_out, lux_out);
                        const double lo = (lux_out[0] + lux_out[1] + lux_out[2]) / 3.0;
                        ok_emit = g_renderer.build_emitters() == 1 && lux[0] > 20.0 && lo == 0.0 &&
                                  lit > lamp_dark * 1.5;
                        std::fprintf(f, "  the lamp: %zu emitter(s); out along its normal %.4g / "
                                        "%.4g / %.4g / %.4g lux at 0.5 / 1 / 2 / 3 m, and %.4g two "
                                        "metres outside its wall; the room at 23:00 %.3g nits "
                                        "against %.3g with its light not told (%.1fx), by day "
                                        "%.3g -- %s\n",
                                     g_renderer.build_emitters(), lux[0], lux[1], lux[2], lux[3],
                                     lo, lit, lamp_dark, lamp_dark > 0.0 ? lit / lamp_dark : 0.0,
                                     lit_day, ok_emit ? "PASS" : "FAIL");
                        // WHAT THE DIRECTION BUYS (ADR-010 decision 7).
                        // The payload is a mean radiance AND the mean
                        // direction the light came from, and the first
                        // version of it had only the radiance, on the
                        // argument that an emitter breaks a room's
                        // symmetry by POSITION where the sky can only be
                        // told apart by occlusion. This is what that
                        // argument was worth: both readings against the
                        // cosine-weighted answer -- the honest irradiance
                        // on a surface facing that way -- at the SAME
                        // point and off one ray set, so the only thing
                        // that differs is the payload.
                        {
                            const float fy = top + 0.12f, cy2 = top + 4.0f;
                            double sum_i = 0.0, sum_m = 0.0, sum_e = 0.0;
                            int np = 0;
                            auto one = [&](const float at[3], const float nn[3]) {
                                float iso[3], dirv[3], ex[3];
                                g_renderer.build_emit_at(at, iso);              // no direction
                                g_renderer.build_emit_at(at, dirv, nn);         // what ships
                                g_renderer.build_emit_at(at, ex, nn, true);     // cosine-weighted
                                const double a = (iso[0] + iso[1] + iso[2]) / 3.0;
                                const double b = (dirv[0] + dirv[1] + dirv[2]) / 3.0;
                                const double c = (ex[0] + ex[1] + ex[2]) / 3.0;
                                sum_i += std::fabs(a - c);
                                sum_m += std::fabs(b - c);
                                sum_e += c;
                                ++np;
                            };
                            for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                                for (float y = fy + 0.4f; y <= cy2 - 0.4f; y += 0.4f) {
                                    const float w0[3] = {hx + u, y, hz + 1.95f}, n0[3] = {0, 0, -1};
                                    const float w1[3] = {hx + u, y, hz - 1.95f}, n1[3] = {0, 0, 1};
                                    const float w2[3] = {hx - 1.95f, y, hz + u}, n2[3] = {1, 0, 0};
                                    const float w3[3] = {hx + 1.95f, y, hz + u}, n3[3] = {-1, 0, 0};
                                    one(w0, n0); one(w1, n1); one(w2, n2); one(w3, n3);
                                }
                            for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                                for (float w = -1.75f; w <= 1.76f; w += 0.5f) {
                                    const float fp[3] = {hx + u, fy + 0.05f, hz + w}, fn[3] = {0, 1, 0};
                                    const float cp3[3] = {hx + u, cy2 - 0.05f, hz + w}, cn[3] = {0, -1, 0};
                                    one(fp, fn); one(cp3, cn);
                                }
                            std::fprintf(f, "  what the DIRECTION buys, over %d points on the "
                                            "room's surfaces against the cosine-weighted answer "
                                            "(%.3g lux mean): a mean radiance alone is out by "
                                            "%.3g lux (%.0f%%), with the direction %.3g (%.0f%%)\n",
                                         np, np ? sum_e / double(np) : 0.0,
                                         np ? sum_i / double(np) : 0.0,
                                         sum_e > 0.0 ? 100.0 * sum_i / sum_e : 0.0,
                                         np ? sum_m / double(np) : 0.0,
                                         sum_e > 0.0 ? 100.0 * sum_m / sum_e : 0.0);
                        }
                        // WHAT THE EMISSIVE PASS COSTS, in the one room
                        // that has an emitter in it: the same frame with
                        // the lamp standing and with it taken away, both
                        // settled, offscreen. The pass is dispatched on
                        // there BEING an emitter and not on the gain, so
                        // --no-build-emit is not the control here -- the
                        // lamp going away is.
                        {
                            g_camera.x = hx; g_camera.y = hgy + 1.5f; g_camera.z = hz;
                            g_camera.yaw = 0.0f; g_camera.pitch = -0.1f;
                            engine::ViewConstants v = {};
                            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                            LARGE_INTEGER fq2;
                            QueryPerformanceFrequency(&fq2);
                            auto run2 = [&](int nf) {
                                for (int i = 0; i < 120; ++i) g_renderer.step_offscreen(v);
                                LARGE_INTEGER a2, b2;
                                QueryPerformanceCounter(&a2);
                                for (int i = 0; i < nf; ++i) g_renderer.step_offscreen(v);
                                QueryPerformanceCounter(&b2);
                                return double(b2.QuadPart - a2.QuadPart) * 1000.0 /
                                       double(fq2.QuadPart) / double(nf);
                            };
                            const double with_lamp = run2(240);
                            // The READ apart from the PASS: a gain of 0
                            // stops every lit shader fetching the two
                            // volumes and leaves the pass dispatched, so
                            // the three rows say which half costs what.
                            g_renderer.set_build_emit(0.0f);
                            const double pass_only = run2(240);
                            g_renderer.set_build_emit(gain);
                            g_structures.remove(lamp);
                            build_world_changed();
                            const double no_lamp = run2(240);
                            std::fprintf(f, "  what it costs at %.0f x %.0f, standing in the room: "
                                            "%.3f ms a frame with the lamp, %.3f with the pass "
                                            "running but nothing reading it, %.3f with the lamp "
                                            "taken away\n",
                                         g_res_w, g_res_h, with_lamp, pass_only, no_lamp);
                        }
                    }
                }

                for (int c = 0; c < 2; ++c)
                    if (door[c]) g_structures.remove(door[c]);
                build_world_changed();
                const double with_door = measure("a 2 x 4 m doorway opened", "build/leak_hut_door.bmp");
                // WHICH WAY THE OUTSIDE IS (ADR-010 decision 3), which is
                // the whole of phase 2 and the thing a player could not see:
                // one scalar served every surface in a room however it
                // faced, so a room read as a uniformly dim box instead of a
                // room lit from its door. The doorway is in the -z wall, so
                // the +z wall FACES it and the two x walls flank it. Each
                // probe is a hand's breadth off its wall at eye height with
                // that wall's own inward normal, and all four are evaluated
                // in one frame off one ray set, so the comparison between
                // them is exact whatever the single sample's own noise.
                bool ok_dir = false;
                {
                    // WHICH WAY THE OUTSIDE IS (ADR-010 decision 3), which
                    // is the whole of phase 2 and the thing a player could
                    // not see: one scalar served every surface in a room
                    // however it faced, so a room read as a uniformly dim
                    // box instead of a room lit from its door.
                    //
                    // ONE POINT, FOUR NORMALS, which is the only way to
                    // isolate it. The obvious test -- the wall facing the
                    // doorway against the walls flanking it -- measures
                    // something else: this hut's door is in the CORNER of
                    // its -z wall (side 0, half 0), so how much of the
                    // outside each wall sees is dominated by how far it is
                    // from the opening, and the two flanking walls came out
                    // 0.160 and 0.105 for that reason alone. At one point
                    // the share that gets out is one number and only the
                    // facing changes, so what is left is the direction.
                    const float c[3] = {hx, hgy + 1.5f, hz};
                    // The middle of the opening, from the room's middle.
                    float d[3] = {-1.0f, top + 2.0f - (hgy + 1.5f), -2.0f};
                    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    for (int k = 0; k < 3; ++k) d[k] /= dl;
                    // Across it, and level: the two ways of facing neither
                    // towards the doorway nor away from it.
                    float t[3] = {-d[2], 0.0f, d[0]};
                    const float tl = std::sqrt(t[0] * t[0] + t[2] * t[2]);
                    for (int k = 0; k < 3; ++k) t[k] /= tl;
                    const float nr[4][3] = {{d[0], d[1], d[2]}, {t[0], t[1], t[2]},
                                            {-t[0], -t[1], -t[2]}, {-d[0], -d[1], -d[2]}};
                    const char* nm[] = {"towards the doorway", "across it", "across it the other way",
                                        "away from it"};
                    float e[4];
                    std::fprintf(f, "  facing, from the middle of the room:");
                    for (int k = 0; k < 4; ++k) {
                        e[k] = g_renderer.build_enclosure_at(c, nr[k]);
                        std::fprintf(f, " %s %.3f;", nm[k], e[k]);
                    }
                    const float across = 0.5f * (e[1] + e[2]);
                    ok_dir = e[0] > across * 1.15f && across > e[3] * 1.05f;
                    std::fprintf(f, "\n  a surface facing the doorway sees %.2fx what one facing across "
                                    "it sees and %.2fx one facing away -- %s\n",
                                 double(e[0] / (across > 0.0f ? across : 1.0f)),
                                 double(e[0] / (e[3] > 0.0f ? e[3] : 1.0f)),
                                 ok_dir ? "PASS" : "FAIL");
                    // And where each WALL lands, which is the falloff from
                    // the opening rather than the facing: reported, not
                    // asserted, for the reason above.
                    const char* wn[] = {"+z (opposite)", "-x", "+x", "-z (the door's own)"};
                    const float wp[4][3] = {{hx, hgy + 1.5f, hz + 1.85f}, {hx - 1.85f, hgy + 1.5f, hz},
                                            {hx + 1.85f, hgy + 1.5f, hz}, {hx, hgy + 1.5f, hz - 1.85f}};
                    const float wnr[4][3] = {{0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f},
                                             {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
                    std::fprintf(f, "  and per wall:");
                    for (int k = 0; k < 4; ++k)
                        std::fprintf(f, " %s %.3f;", wn[k], g_renderer.build_enclosure_at(wp[k], wnr[k]));
                    std::fprintf(f, "\n");
                }
                
                // WHAT A LATTICE WOULD COST. NOTHING IN THE ENGINE SAMPLES
                // ONE TODAY -- ADR-010's volume and ADR-011's probes are both
                // deleted -- and this is kept because it is the EVIDENCE
                // docs/adr-012 rests on: a wall is 0.12 m, so any lattice
                // coarse enough to afford blurs the one thing it is meant to
                // resolve. Measuring it costs nothing and nobody can argue
                // with it later.
                //
                // The enclosure is a SMOOTH function, so the error of
                // sampling it on a grid is the blur, and it has two halves:
                // the trilinear sampling itself, and the NORMAL BIAS -- a
                // reader of such a volume must fetch a whole cell along the
                // normal to stay on its own side of a wall, which in a 4 m
                // room is a quarter of the way across it.
                //
                // Both are computed against the exact answer at the shaded
                // point, off ONE ray set in one frame, so nothing but the
                // lattice differs. The bias is one cell of the pitch, as
                // such a reader's would be.
                {
                    const float floor_y = top + 0.12f, ceil_y = top + 4.0f;
                    struct Face { float n[3]; };
                    double sum[4] = {0, 0, 0, 0}, worst[4] = {0, 0, 0, 0};
                    int ns = 0;
                    // The third row holds the PITCH at a metre and shrinks only the
                    // BIAS, which is what separates the two halves of the error.
                    const float pitches[3] = {1.0f, 0.5f, 1.0f};
                    const float biases[3] = {1.0f, 0.5f, 0.5f};
                    auto raw_lerp = [&](const float at[3], float h, float out[4]) {
                        // The volume's own convention: cell centres at
                        // (k + 0.5) h, trilinear between the eight round it.
                        const float g[3] = {at[0] / h - 0.5f, at[1] / h - 0.5f, at[2] / h - 0.5f};
                        int b0[3];
                        float fr[3];
                        for (int k = 0; k < 3; ++k) {
                            b0[k] = int(std::floor(g[k]));
                            fr[k] = g[k] - float(b0[k]);
                        }
                        for (int k = 0; k < 4; ++k) out[k] = 0.0f;
                        for (int c = 0; c < 8; ++c) {
                            const float w = ((c & 1) ? fr[0] : 1.0f - fr[0]) *
                                            ((c & 2) ? fr[1] : 1.0f - fr[1]) *
                                            ((c & 4) ? fr[2] : 1.0f - fr[2]);
                            if (w <= 0.0f) continue;
                            const float cp[3] = {(float(b0[0] + ((c & 1) ? 1 : 0)) + 0.5f) * h,
                                                 (float(b0[1] + ((c & 2) ? 1 : 0)) + 0.5f) * h,
                                                 (float(b0[2] + ((c & 4) ? 1 : 0)) + 0.5f) * h};
                            float v[4];
                            g_renderer.build_field_raw(cp, v);
                            for (int k = 0; k < 4; ++k) out[k] += w * v[k];
                        }
                    };
                    const float fl2 = g_renderer.build_floor(), dg = g_renderer.build_dir();
                    auto sample = [&](const float at[3], const float nn[3]) {
                        float ex[4];
                        g_renderer.build_field_raw(at, ex);
                        const double e0 = bg_enclosure_at(ex[0], ex[1], ex[2], ex[3], nn[0], nn[1],
                                                          nn[2], dg, fl2);
                        for (int k = 0; k < 3; ++k) {
                            const float h = pitches[k], bi = biases[k];
                            const float bp[3] = {at[0] + nn[0] * bi, at[1] + nn[1] * bi, at[2] + nn[2] * bi};
                            float sv[4];
                            raw_lerp(bp, h, sv);
                            const double s0 = bg_enclosure_at(sv[0], sv[1], sv[2], sv[3], nn[0],
                                                              nn[1], nn[2], dg, fl2);
                            const double d0 = std::fabs(s0 - e0);
                            sum[k] += d0;
                            if (d0 > worst[k]) worst[k] = d0;
                        }
                        sum[3] += e0;
                        ++ns;
                    };
                    for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                        for (float y = floor_y + 0.4f; y <= ceil_y - 0.4f; y += 0.4f) {
                            const float w0[3] = {hx + u, y, hz + 1.95f}, n0[3] = {0, 0, -1};
                            const float w1[3] = {hx + u, y, hz - 1.95f}, n1[3] = {0, 0, 1};
                            const float w2[3] = {hx - 1.95f, y, hz + u}, n2[3] = {1, 0, 0};
                            const float w3[3] = {hx + 1.95f, y, hz + u}, n3[3] = {-1, 0, 0};
                            sample(w0, n0); sample(w1, n1); sample(w2, n2); sample(w3, n3);
                        }
                    for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                        for (float w = -1.75f; w <= 1.76f; w += 0.5f) {
                            const float fp[3] = {hx + u, floor_y + 0.05f, hz + w}, fn[3] = {0, 1, 0};
                            const float cp2[3] = {hx + u, ceil_y - 0.05f, hz + w}, cn[3] = {0, -1, 0};
                            sample(fp, fn); sample(cp2, cn);
                        }
                    const double mean_e = ns ? sum[3] / double(ns) : 1.0;
                    const char* rn[3] = {"1.00 m pitch, 1.00 m bias",
                                         "0.50 m pitch, 0.50 m bias",
                                         "1.00 m pitch, 0.50 m bias (the bias alone)"};
                    std::fprintf(f, "  what a LATTICE WOULD COST (nothing samples one today), over "
                                    "%d points on the room's own "
                                    "surfaces (the enclosure averages %.3f there):\n", ns, mean_e);
                    for (int k = 0; k < 3; ++k)
                        std::fprintf(f, "    %-42s mean error %.4f (%.1f%% of it), worst %.4f\n",
                                     rn[k], ns ? sum[k] / double(ns) : 0.0,
                                     mean_e > 0.0 ? 100.0 * (sum[k] / double(ns)) / mean_e : 0.0,
                                     worst[k]);
                }
const float door_enc = g_renderer.build_enclosure_at(eye0);
                const int d_door = sky_dist;
                // A SEALED HUT MUST LAND AT THE FLOOR, which is the thing
                // a ratio can say and a nit count cannot: it means every
                // one of the enclosure's rays was blocked, not most of
                // them. Twice the floor is the bound -- the camera stands
                // a metre and a half up in a 4 m room, where a ray that
                // escapes would have to pass through a wall.
                // THE SLACK SITS BETWEEN THE RESIDUAL AND ONE RAY, and it
                // had to be said out loud the day the floor went to 0
                // (2026-12-03). It was 0.02, chosen when the floor
                // dominated the bound and the slack never decided
                // anything; at floor 0 the slack IS the bound, and the
                // geometry's own residual is 0.0190 (repeatable to a ten
                // thousandth over two runs) -- a thousandth under, so the
                // test would have been a coin toss rather than a check.
                // Two numbers bracket the honest value. The residual is
                // what a correctly sealed room reads, and what the
                // assertion MEANS is "not one ray got out": the probes
                // cast 32, so one ray is 1/32 of the hemisphere, 0.031,
                // and a room's brightness is near enough linear in the
                // open share for that to carry over to nits. 0.025 is
                // between them -- a third of headroom over a sealed room,
                // and a single escaping ray still fails. At the old
                // shipping floor it would be 0.125 against 0.12, which
                // decides nothing either way.
                const double fl = double(g_renderer.build_floor());
                const double keeps = sealed_blind > 0.0 ? sealed_told / sealed_blind : 1.0;
                const bool enclosed = keeps < 2.0 * fl + 0.025;
                // AND A DOORWAY MUST RAISE IT, which is the half the lattice
                // could never do gently: it went from sealed to open ground
                // over one metre of door width. The scalar itself is the
                // strong statement (it is what the shader puts on every
                // surface); the nits are the picture agreeing with it. A
                // 2 x 4 m opening is worth about 2.4x at the eye and 1.7x
                // in the metered room -- a 4 m room's own walls and ceiling
                // are most of what it can see either way.
                // AND THE DOORWAY'S OWN BOUND NEEDED AN ABSOLUTE TERM for
                // the same reason: at floor 0 a sealed room's scalar is
                // exactly 0, so "1.5x the sealed room" degenerates to
                // "greater than nothing" and asserts only that the ray set
                // is not identically blind. 0.02 of the open sky is the
                // floor under it -- a 2 x 4 m opening reads 0.094 at floor
                // 0 and 0.139 at 0.05, so it is headroom either way.
                const bool opened = door_enc > 1.5 * sealed_enc + 0.02 && with_door > sealed_told * 1.25;
                // WHAT IT COSTS, standing in the hut: the same frame with
                // the layer told and not told, offscreen (no present, no
                // vsync), after each has settled. The new work is all on
                // the CPU in `NearField::plan` -- `any_in_box` off the
                // build cell grid, then `solid_block` over the 512 points
                // of a block that holds something -- and the GPU's passes
                // and dispatches are the same either way.
                {
                    g_camera.x = hx; g_camera.y = hgy + 1.5f; g_camera.z = hz;
                    g_camera.yaw = 0.0f; g_camera.pitch = -0.1f;
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    LARGE_INTEGER fq;
                    QueryPerformanceFrequency(&fq);
                    auto run = [&](int n) {
                        for (int i = 0; i < 120; ++i) g_renderer.step_offscreen(v);
                        LARGE_INTEGER a, b;
                        QueryPerformanceCounter(&a);
                        for (int i = 0; i < n; ++i) g_renderer.step_offscreen(v);
                        QueryPerformanceCounter(&b);
                        return double(b.QuadPart - a.QuadPart) * 1000.0 / double(fq.QuadPart) / double(n);
                    };
                    const double told = run(240);
                    g_renderer.set_build_gi(false);
                    const double blind = run(240);
                    g_renderer.set_build_gi(true);
                    std::fprintf(f, "\n  cost at %.0f x %.0f, standing in it: %.3f ms a frame told, %.3f "
                                    "ms not told\n",
                                 g_res_w, g_res_h, told, blind);
                }
                std::fprintf(f, "\n  verdict: a sealed hut is %.3g nits against %.3g with the lighting not "
                                "told (%.1fx), and %.3g with a doorway in it (%.1fx the sealed room); it "
                                "keeps %.1f%% of the untold room against a floor of %.1f%% and the eye's own "
                                "enclosure goes %.3f -> %.3f; the flood "
                                "(the field's and the edits', not the hut's) puts the camera %d m / %d m "
                                "/ %d m from the sky -- %s\n",
                             sealed_told, sealed_blind,
                             sealed_told > 0.0 ? sealed_blind / sealed_told : 0.0, with_door,
                             sealed_told > 0.0 ? with_door / sealed_told : 0.0, 100.0 * keeps, 100.0 * fl,
                             sealed_enc, door_enc, d_sealed, d_blind, d_door,
                             (sealed_told > 0.0 && sealed_blind > sealed_told * 4.0 && enclosed &&
                              opened && ok_dir && ok_emit)
                                 ? "PASS"
                                 : "FAIL");

                // --- A HALL: THE SAME QUESTION AT A ROOM'S SCALE ----------
                //
                // THE HUT IS 4 m ACROSS AND METERED FROM ITS OWN MIDDLE, so
                // every surface it has ever measured is within three metres
                // of the camera. THAT IS WHY A GUARD MUST BE A SUBJECT AND
                // NOT A CASE: for three attempts the hut was the only room
                // anyone metered, and a 4 m box fits inside anything -- so
                // it could not see a camera-centred box's edge, a far wall,
                // or a gather cap, which were the three things that actually
                // broke. ADR-011 died of exactly this (it read 9.8x from
                // this hall's middle and 72.5x from one end, with the hut
                // reporting 145x), and the subject outlives the system that
                // needed it: whatever docs/adr-012 builds must answer for a
                // room a player would actually stand in.
                //
                // 12 x 12 m, two courses and a flat ceiling: 120 pieces,
                // which is UNDER BG_BOXES (128) ON PURPOSE. The gather's cap
                // is a SECOND way a far wall stops occluding anything, and
                // this subject has to isolate the first.
                {
                    const float Lx = cx, Lz = cz + 48.0f;
                    // The deck at the HIGHEST ground under its footprint, so
                    // no terrain stands through the floor and the room is
                    // sealed by its own pieces whatever the site does.
                    float lgy = wg.height(Lx, Lz);
                    for (int i = -6; i <= 6; i += 2)
                        for (int j = -6; j <= 6; j += 2)
                            lgy = (std::max)(lgy, wg.height(Lx + float(i), Lz + float(j)));
                    float q0h[4], q90h[4];
                    yq(0.0f, q0h);
                    yq(90.0f, q90h);
                    for (int i = 0; i < 6; ++i)
                        for (int j = 0; j < 6; ++j) {
                            const float p[3] = {Lx + 2.0f * float(i) - 5.0f, lgy,
                                                Lz + 2.0f * float(j) - 5.0f};
                            g_structures.place(t_floor, p, q0h, 0.0);
                        }
                    const float ltop = lgy + 0.12f;
                    for (int course = 0; course < 2; ++course)
                        for (int k = 0; k < 6; ++k) {
                            const float u = 2.0f * float(k) - 5.0f;
                            const float y = ltop + 2.0f * float(course);
                            const float a[3] = {Lx + u, y, Lz - 6.0f};
                            const float b[3] = {Lx + u, y, Lz + 6.0f};
                            const float c2[3] = {Lx - 6.0f, y, Lz + u};
                            const float d2[3] = {Lx + 6.0f, y, Lz + u};
                            g_structures.place(t_wall, a, q0h, 0.0);
                            g_structures.place(t_wall, b, q0h, 0.0);
                            g_structures.place(t_wall, c2, q90h, 0.0);
                            g_structures.place(t_wall, d2, q90h, 0.0);
                        }
                    for (int i = 0; i < 6; ++i)
                        for (int j = 0; j < 6; ++j) {
                            const float p[3] = {Lx + 2.0f * float(i) - 5.0f, ltop + 4.0f,
                                                Lz + 2.0f * float(j) - 5.0f};
                            g_structures.place(t_floor, p, q0h, 0.0);
                        }
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    // TREES AND GROUND COVER OFF, as --build-test's stills
                    // have them: this site is a wood, and two trunks through
                    // the room fill the frame with bark. They are in both
                    // halves of every ratio and so cannot bend one, but a
                    // guard's picture is evidence and bark is not the
                    // subject.
                    g_renderer.set_trees(false);
                    g_renderer.set_foliage(false);
                    std::fprintf(f, "\na sealed HALL on the surface at (%.0f, %.1f, %.0f), 12 m "
                                    "across, two courses of wall and a flat ceiling\n",
                                 Lx, lgy, Lz);
                    // From the MIDDLE and from one END, which is the whole
                    // measurement: the middle's walls are 6 m off and inside
                    // the cascade's box, the end's far wall is 11 m off and
                    // is not. Nothing else differs -- one room, one hour,
                    // one ray set.
                    auto look = [&](float z, const char* name, const char* path) {
                        g_camera.x = Lx; g_camera.y = ltop + 1.5f; g_camera.z = z;
                        g_camera.yaw = 0.0f; g_camera.pitch = -0.05f;   // yaw 0 faces +z
                        engine::ViewConstants v = {};
                        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                        std::string err;
                        g_renderer.capture(v, path, err);
                        for (int i = 0; i < leak_frames; ++i) g_renderer.step_offscreen(v);
                        g_renderer.capture(v, path, err);
                        const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
                        double nits = -1.0;
                        if (ex.valid && !ex.bins.empty()) {
                            double total = 0.0;
                            for (unsigned b : ex.bins) total += b;
                            const double step = (ex.log_max - ex.log_min) / double(ex.bins.size());
                            double seen = 0.0, acc = 0.0, w = 0.0;
                            for (size_t b = 0; b < ex.bins.size(); ++b) {
                                const double lo2 = seen / total, hi2 = (seen + ex.bins[b]) / total;
                                seen += ex.bins[b];
                                const double in = (std::min)(hi2, 0.9) - (std::max)(lo2, 0.1);
                                if (in <= 0.0) continue;
                                acc += in * (ex.log_min + (double(b) + 0.5) * step);
                                w += in;
                            }
                            if (w > 0.0) nits = std::exp2(acc / w);
                        }
                        std::fprintf(f, "  %-44s mean %.4g nits (EV100 %.2f), %zu of %zu boxes%s -> %s\n",
                                     name, nits, ex.ev100, g_renderer.build_boxes(),
                                     g_renderer.build_boxes_total(),
                                     g_renderer.build_capped() ? " CAPPED" : "", path);
                        return nits;
                    };
                    // EACH SPOT AGAINST ITS OWN CONTROL. The two cameras see
                    // different shares of floor, wall and ceiling and stand
                    // at different distances from the far one, so their nits
                    // are not comparable to each other -- only each to the
                    // same frame with the lighting not told. What IS
                    // comparable is the two RATIOS, and they are the finding.
                    const double mid_told = look(Lz, "from the middle, the GI told",
                                                 "build/leak_hall_mid.bmp");
                    const double end_told = look(Lz - 5.0f, "from one end, the GI told",
                                                 "build/leak_hall.bmp");
                    g_renderer.set_build_gi(false);
                    const double mid_blind = look(Lz, "from the middle, the GI NOT told",
                                                  "build/leak_hall_mid_blind.bmp");
                    const double end_blind = look(Lz - 5.0f, "from one end, the GI NOT told",
                                                  "build/leak_hall_blind.bmp");
                    g_renderer.set_build_gi(true);
                    const double r_mid = mid_told > 0.0 ? mid_blind / mid_told : 0.0;
                    const double r_end = end_told > 0.0 ? end_blind / end_told : 0.0;
                    // ONE ROOM MUST BE ONE ROOM. Walking to the end of it may
                    // not stop its far wall being a wall, so the two ratios
                    // have to be of a kind -- a quarter is generous and the
                    // measurement that opened this is 20x.
                    // THE BAR IS WHAT A ROOM NEEDS, not what the shadow
                    // cascades give for free. With no indoor GI at all this
                    // reads about 12x from the sun being blocked, which is
                    // why 8 was too low to mean anything: it passed on a
                    // building the lighting had never heard of. 40x is the
                    // acceptance test for docs/adr-012, and it is RED until
                    // that exists.
                    const bool ok_hall = r_end > 40.0 && r_end > r_mid * 0.25;
                    std::fprintf(f, "  verdict: the hall darkens %.1fx from its middle (every wall 6 m "
                                    "off) and %.1fx from one end (the far wall 11 m off), where the "
                                    "4 m hut gives "
                                    "%.1fx -- %s\n",
                                 r_mid, r_end,
                                 sealed_told > 0.0 ? sealed_blind / sealed_told : 0.0,
                                 ok_hall ? "PASS" : "FAIL");

                    // --- AND A SECOND STOREY ON IT: PAST THE CAP ----------
                    //
                    // The gather is the NEAREST BG_BOXES (128) pieces within
                    // kGather (20 m) OF THE CAMERA, and a piece past either
                    // is simply not there -- light straight through a wall
                    // that is still drawn and still collidable. The hall
                    // above is 120 pieces ON PURPOSE, so that it isolates
                    // the cascade; this is the other half. Two more courses
                    // and another ceiling is 84 pieces, which is what a
                    // SECOND STOREY costs, and nobody who builds a house
                    // stops at one. The room measured is the same ground
                    // floor from the same spot: the only thing that changes
                    // is how many pieces are standing near it.
                    for (int course = 2; course < 4; ++course)
                        for (int k = 0; k < 6; ++k) {
                            const float u = 2.0f * float(k) - 5.0f;
                            const float y = ltop + 2.0f * float(course);
                            const float a[3] = {Lx + u, y, Lz - 6.0f};
                            const float b[3] = {Lx + u, y, Lz + 6.0f};
                            const float c2[3] = {Lx - 6.0f, y, Lz + u};
                            const float d2[3] = {Lx + 6.0f, y, Lz + u};
                            g_structures.place(t_wall, a, q0h, 0.0);
                            g_structures.place(t_wall, b, q0h, 0.0);
                            g_structures.place(t_wall, c2, q90h, 0.0);
                            g_structures.place(t_wall, d2, q90h, 0.0);
                        }
                    for (int i = 0; i < 6; ++i)
                        for (int j = 0; j < 6; ++j) {
                            const float p[3] = {Lx + 2.0f * float(i) - 5.0f, ltop + 8.0f,
                                                Lz + 2.0f * float(j) - 5.0f};
                            g_structures.place(t_floor, p, q0h, 0.0);
                        }
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    const double two_told = look(Lz - 5.0f, "the same room, a storey added above it",
                                                 "build/leak_hall_two.bmp");
                    g_renderer.set_build_gi(false);
                    const double two_blind = look(Lz - 5.0f, "the same, the GI NOT told",
                                                  "build/leak_hall_two_blind.bmp");
                    g_renderer.set_build_gi(true);
                    const double r_two = two_told > 0.0 ? two_blind / two_told : 0.0;
                    // A ROOM MAY NOT GET BRIGHTER BECAUSE SOMETHING WAS
                    // BUILT ON TOP OF IT. Nothing about the ground floor
                    // changed; if its ratio falls, the gather dropped its
                    // own walls.
                    const bool ok_two = r_two > 40.0 && r_two > r_end * 0.6;
                    std::fprintf(f, "  verdict: with a storey on top the same room darkens %.1fx "
                                    "against %.1fx before it -- %s\n",
                                 r_two, r_end, ok_two ? "PASS" : "FAIL");
                    // WHAT A BUILDING OF THIS SIZE COSTS, which is the other
                    // half of any argument about the cap: every piece in the
                    // list is tested by every ray that looks for one.
                    {
                        g_camera.x = Lx; g_camera.y = ltop + 1.5f; g_camera.z = Lz - 5.0f;
                        g_camera.yaw = 0.0f; g_camera.pitch = -0.05f;
                        engine::ViewConstants v = {};
                        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                        LARGE_INTEGER fq3;
                        QueryPerformanceFrequency(&fq3);
                        auto run3 = [&](int nf) {
                            for (int i = 0; i < 120; ++i) g_renderer.step_offscreen(v);
                            LARGE_INTEGER a3, b3;
                            QueryPerformanceCounter(&a3);
                            for (int i = 0; i < nf; ++i) g_renderer.step_offscreen(v);
                            QueryPerformanceCounter(&b3);
                            return double(b3.QuadPart - a3.QuadPart) * 1000.0 / double(fq3.QuadPart) /
                                   double(nf);
                        };
                        const double t_told = run3(240);
                        g_renderer.set_build_gi(false);
                        const double t_blind = run3(240);
                        g_renderer.set_build_gi(true);
                        std::fprintf(f, "  cost at %.0f x %.0f in the two-storey hall (%zu of %zu "
                                        "boxes): %.3f ms a frame told, %.3f not told\n",
                                     g_res_w, g_res_h, g_renderer.build_boxes(),
                                     g_renderer.build_boxes_total(), t_told, t_blind);
                    }
                    g_renderer.set_trees(true);
                    g_renderer.set_foliage(true);
                }
            }
        }

        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (lights_mode) {
        // --lights-report (ADR-004 L3): local lights at night, at ground
        // level, measured -- the frame with none, with the torch, with 64
        // campfires with and without their shadows, and with 255 -- and what
        // the clusters and the shadow budget did.
        const std::string cl = cmdline ? cmdline : "";
        if (cl.find("--time") == std::string::npos) g_renderer.set_time_of_day(23.0f);
        g_renderer.set_vsync(false);
        const engine::WorldGpu& wg = g_renderer.world();
        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 1.7f;
        g_camera.yaw = 0.15f; g_camera.pitch = -0.12f;
        std::remove("build/lights_report.txt");
        // A running clock: flames flicker and the carried torch wanders, so
        // its shadow is redrawn every frame as it is in play. A frozen clock
        // cached it and reported its shadows as free.
        float clock = 0.0f;
        auto frame = [&]() -> bool {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) return false;
            clock += 1.0f / 60.0f;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, clock, v);
            g_renderer.render(v);
            return true;
        };
        for (int i = 0; i < 900; ++i) {
            if (!frame()) break;
            if (i > 60 && g_renderer.stats().pending == 0 && g_renderer.tree_field().settled()) break;
        }
        FILE* f = std::fopen("build/lights_report.txt", "w");
        if (!f) return 1;
        const engine::SkyFrame& sf = g_renderer.sky_frame();
        std::fprintf(f, "lights report (ADR-004 L3): %02d:%02d, key light the %s; camera at ground level, (0, %.1f, 0)\n\n",
                     int(sf.hours), int((sf.hours - float(int(sf.hours))) * 60.0f), sf.key_is_moon ? "moon" : "sun", g_camera.y);
        // `walk`: the camera walks at 3 m/s, so the carried torch moves every
        // frame and all six of its faces are redrawn every frame -- a torch
        // held still is redrawn only once it has wandered a centimetre.
        struct Config { const char* name; bool torch; int lights; bool shadows; bool walk; };
        const Config configs[] = {
            {"no local lights", false, 0, true, false},
            {"the torch, held still", true, 0, true, false},
            {"the torch, walking at 3 m/s", true, 0, true, true},
            {"torch + 64 campfires, no local shadows", true, 64, false, false},
            {"torch + 64 campfires", true, 64, true, false},
            {"torch + 255 campfires", true, 255, true, false},
        };
        const float home_x = g_camera.x;
        LARGE_INTEGER qf, q0, q1;
        QueryPerformanceFrequency(&qf);
        for (const Config& c : configs) {
            // Home first: the campfires are scattered round the camera, and a
            // walking config leaves it 20 m away.
            g_camera.x = home_x;
            g_camera.y = wg.height(g_camera.x, g_camera.z) + 1.7f;
            g_renderer.clear_lights();
            g_renderer.set_carried_torch(c.torch);
            g_renderer.set_light_shadows(c.shadows);
            scatter_lights(c.lights);
            for (int i = 0; i < 90; ++i) frame();
            std::vector<double> ms;
            unsigned faces = 0, draws = 0;
            for (int i = 0; i < 400; ++i) {
                if (c.walk) {
                    g_camera.x += 0.05f;
                    g_camera.y = wg.height(g_camera.x, g_camera.z) + 1.7f;
                }
                QueryPerformanceCounter(&q0);
                if (!frame()) break;
                QueryPerformanceCounter(&q1);
                ms.push_back(1000.0 * double(q1.QuadPart - q0.QuadPart) / double(qf.QuadPart));
                faces += g_renderer.light_stats().faces_drawn;
                draws += g_renderer.light_stats().chunk_draws;
            }
            std::sort(ms.begin(), ms.end());
            double mean = 0.0;
            for (double x : ms) mean += x;
            mean = ms.empty() ? 0.0 : mean / double(ms.size());
            const double p99 = ms.empty() ? 0.0 : ms[size_t(double(ms.size() - 1) * 0.99)];
            const engine::Renderer::LightStats& ls = g_renderer.light_stats();
            std::fprintf(f, "%-40s frame mean %.2f ms, 99th %.2f ms\n", c.name, mean, p99);
            std::fprintf(f, "    lights %u, with a shadow ready %u; shadow faces redrawn %.1f a frame (%.0f chunk draws)\n",
                         ls.lights, ls.shadowed, ms.empty() ? 0.0 : double(faces) / ms.size(),
                         ms.empty() ? 0.0 : double(draws) / ms.size());
            std::fprintf(f, "    clusters: %u of %u lit, %u lights listed in all (%.1f per lit cluster), most in one %u, overflowed %u\n",
                         ls.clusters_lit, engine::kClusterCount, ls.cluster_items,
                         ls.clusters_lit ? double(ls.cluster_items) / ls.clusters_lit : 0.0,
                         ls.max_in_cluster, ls.overflowed);
        }
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (combat_mode) {
        const int r = run_combat_test();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (mimic_mode) {
        const int r = run_mimic_test();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (move_mode) {
        const int r = run_move_test();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (nav_mode) {
        const int r = run_nav_report();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (mob_mode) {
        const int r = run_mob_test();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (survival_mode) {
        const int r = run_survival_test(hwnd);
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (build_mode) {
        // --build-test (ADR-009 phase 2): the construction layer at the
        // spawn. A workbench and a hut, the merged collision per cell, a
        // character walked into a wall, and the whole thing through a save.
        //
        // The workbench and the first wall go through THE WINDOW'S OWN
        // PATH -- the camera aimed as a player aims it, build_frame
        // solving the ghost, build_place paying for it -- because a test
        // that stands in for the caller tests everything except the
        // caller, and this layer has now been bitten by that twice. The
        // rest of the hut is placed through Structures directly: those
        // assertions are about the map, the cells and the collision, and
        // aiming a camera at twelve exact poses proves nothing more.
        const engine::WorldGpu& wg = g_renderer.world();
        g_renderer.set_vsync(true);
        g_walk = true;
        std::remove("build/build_test.txt");
        auto frame = [&](float tt) -> bool {
            sync_physics_terrain();
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) return false;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, tt, v);
            g_renderer.render(v);
            return true;
        };
        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.0f;
        for (int i = 0; i < 600 && !g_renderer.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
        for (int i = 0; i < 8; ++i) frame(0.0f);

        FILE* f = std::fopen("build/build_test.txt", "w");
        if (!f) return 1;
        int fails = 0;
        auto check = [&](bool ok, const std::string& what) {
            std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
            if (!ok) ++fails;
        };
        char buf[320];
        if (!g_build_ok) {
            std::fprintf(f, "VOID RUN: the piece table did not load\n");
            std::fclose(f);
            return 1;
        }
        std::fprintf(f, "build test at the spawn (%.1f, %.1f), %d piece types\n\n",
                     g_spawn.x, g_spawn.z, g_pieces.size());

        // Open ground a little way from the spawn, so the hut is not in a
        // tree. Flattest of a few tries.
        float site[3] = {g_spawn.x, 0.0f, g_spawn.z};
        {
            float best = 1e30f;
            for (int i = 0; i < 24; ++i) {
                const float ang = float(i) * 0.2618f;
                const float cx = g_spawn.x + std::cos(ang) * 9.0f, cz = g_spawn.z + std::sin(ang) * 9.0f;
                float lo = 1e30f, hi = -1e30f;
                for (int k = 0; k < 4; ++k) {
                    const float ox = (k & 1) ? 2.5f : -2.5f, oz = (k & 2) ? 2.5f : -2.5f;
                    const float y = wg.height(cx + ox, cz + oz);
                    lo = (std::min)(lo, y);
                    hi = (std::max)(hi, y);
                }
                if (hi - lo < best) { best = hi - lo; site[0] = cx; site[2] = cz; }
            }
            site[1] = wg.height(site[0], site[2]);
            std::fprintf(f, "site (%.1f, %.2f, %.1f), %.2f m of relief over 5 m\n\n", site[0], site[1],
                         site[2], best);
        }

        // Stand the player beside it and give them timber.
        g_physics.place_character(site[0] + 4.0f, site[1] + 1.0f, site[2] + 4.0f);
        for (int i = 0; i < 40; ++i) {
            g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            frame(0.0f);
        }
        const int wood = g_items.find("wood");
        if (g_surv_ok && wood >= 0) g_surv.give(wood, 200);
        build_refresh_menu();

        // --- 1. the workbench, through the window's own path --------------
        std::fprintf(f, "1. the workbench, through build_frame and build_place\n");
        {
            int bench = -1;
            for (size_t i = 0; i < g_build_menu.size(); ++i)
                if (g_recipes[g_build_menu[i]].piece == "workbench") bench = g_build_menu[i];
            check(bench >= 0, "the workbench is in the build menu");
            if (bench >= 0) {
                g_build_recipe = bench;
                // Equip the hammer: craft one if it is not in the bag.
                int slot = -1;
                const int hammer = g_items.find("hammer");
                if (g_surv_ok && hammer >= 0) {
                    if (g_surv.inventory().count_of(hammer) == 0) {
                        const int rh = g_recipes.find("hammer");
                        g_surv.craft(rh);
                    }
                    for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                        if (!g_surv.inventory().at(i).empty() &&
                            g_surv.inventory().at(i).item == hammer) slot = i;
                    if (slot >= 0) g_surv.use_slot(slot);
                }
                check(hammer_in_hand(), "the hammer is in hand");
                // Aim at the ground where the bench should go, from a
                // third-person eye behind the player.
                const bool was = g_captured;
                g_captured = true;
                float head[3];
                chop_origin(head);
                float dir[3] = {site[0] - head[0], site[1] + 0.2f - head[1], site[2] - head[2]};
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                g_camera.yaw = std::atan2(dir[0], dir[2]);
                g_camera.pitch = std::asin(dir[1]);
                g_camera.x = head[0] - dir[0] * g_cam_dist;
                g_camera.y = head[1] - dir[1] * g_cam_dist;
                g_camera.z = head[2] - dir[2] * g_cam_dist;
                const int had = g_surv_ok ? g_surv.inventory().count_of(wood) : 0;
                build_frame(0.0f);
                std::snprintf(buf, sizeof buf, "the ghost says it may go there%s%s",
                              g_ghost.ok ? "" : ": ", g_ghost.ok ? "" : g_ghost.why.c_str());
                check(g_ghost.ok, buf);
                build_place();
                const int now = g_surv_ok ? g_surv.inventory().count_of(wood) : 0;
                std::snprintf(buf, sizeof buf, "it cost 10 wood (%d -> %d) and %zu piece stands",
                              had, now, g_structures.pieces().size());
                check(g_structures.pieces().size() == 1 && had - now == 10, buf);
                g_captured = was;
            }
        }
        const uint32_t bench_id = g_structures.pieces().empty() ? 0 : g_structures.pieces()[0].id;
        float bench_at[3] = {site[0], site[1], site[2]};
        if (bench_id) for (int k = 0; k < 3; ++k) bench_at[k] = g_structures.pieces()[0].pos[k];

        // --- 2. the hut ----------------------------------------------------
        std::fprintf(f, "\n2. a 4 x 4 hut: floors, walls with a doorway, and a roof\n");
        const int t_floor = g_pieces.find("wood_floor_2x2");
        const int t_wall = g_pieces.find("wood_wall_2x2");
        const int t_roof = g_pieces.find("wood_roof_2x2");
        check(t_floor >= 0 && t_wall >= 0 && t_roof >= 0, "the hut's three piece types exist");
        const float hx = site[0] + 6.0f, hz = site[2];
        const float hy = wg.height(hx, hz);
        int placed = 0;
        auto yaw_q = [](float deg, float q[4]) {
            const float r = deg * 3.14159265f / 180.0f;
            q[0] = 0.0f; q[1] = std::sin(r * 0.5f); q[2] = 0.0f; q[3] = std::cos(r * 0.5f);
        };
        if (t_floor >= 0 && t_wall >= 0 && t_roof >= 0) {
            float q0[4];
            yaw_q(0.0f, q0);
            for (int i = 0; i < 4; ++i) {
                const float px = hx + ((i & 1) ? 1.0f : -1.0f), pz = hz + ((i & 2) ? 1.0f : -1.0f);
                const float p[3] = {px, wg.height(px, pz), pz};
                if (g_structures.place(t_floor, p, q0, 0.0)) ++placed;
            }
            // Eight walls round the edge, one left out for a doorway.
            const float top = hy + 0.12f;
            for (int side = 0; side < 4; ++side) {
                for (int half = 0; half < 2; ++half) {
                    if (side == 0 && half == 0) continue;     // the doorway
                    const float along = half ? 1.0f : -1.0f;
                    float p[3], q[4];
                    if (side == 0) { p[0] = hx + along; p[2] = hz - 2.0f; yaw_q(0.0f, q); }
                    else if (side == 1) { p[0] = hx + along; p[2] = hz + 2.0f; yaw_q(0.0f, q); }
                    else if (side == 2) { p[0] = hx - 2.0f; p[2] = hz + along; yaw_q(90.0f, q); }
                    else { p[0] = hx + 2.0f; p[2] = hz + along; yaw_q(90.0f, q); }
                    p[1] = top;
                    if (g_structures.place(t_wall, p, q, 0.0)) ++placed;
                }
            }
            // Two roof slopes meeting over the middle.
            for (int r = 0; r < 2; ++r) {
                float p[3], q[4];
                yaw_q(r ? 180.0f : 0.0f, q);
                p[0] = hx;
                p[1] = top + 2.0f;
                p[2] = hz + (r ? 1.0f : -1.0f);
                if (g_structures.place(t_roof, p, q, 0.0)) ++placed;
            }
        }
        // 4 floors + 7 walls (eight round the edge, one left out for the
        // doorway) + 2 roof slopes.
        std::snprintf(buf, sizeof buf, "13 pieces of hut went up (%d) and the bench makes %zu",
                      placed, g_structures.pieces().size());
        check(placed == 13 && g_structures.pieces().size() == size_t(placed) + 1, buf);

        // --- 3. one body per cell ------------------------------------------
        std::fprintf(f, "\n3. collision: ONE merged static mesh per 8 m build cell\n");
        const float at[3] = {hx, hy, hz};
        g_physics.place_character(hx + 5.0f, hy + 1.0f, hz);
        for (int i = 0; i < 20; ++i) {
            g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            g_structures.update(g_feet);
            frame(0.0f);
        }
        std::snprintf(buf, sizeof buf, "%zu cells hold pieces and there are %zu bodies -- one each",
                      g_structures.cells(), g_structures.bodies());
        check(g_structures.cells() > 0 && g_structures.bodies() == g_structures.cells(), buf);
        std::snprintf(buf, sizeof buf, "%zu pieces, %zu bodies: a wall is not a body per plank",
                      g_structures.pieces().size(), g_structures.bodies());
        check(g_structures.bodies() < g_structures.pieces().size(), buf);
        {
            // A ray at a wall must hit a prop, not the ground behind it.
            const float from[3] = {hx + 6.0f, hy + 1.0f, hz + 1.0f};
            const float dir[3] = {-1.0f, 0.0f, 0.0f};
            int prop = 0;
            const float d = g_physics.probe_ray(from, dir, 8.0f, prop);
            std::snprintf(buf, sizeof buf, "a ray at the east wall hits a prop %.2f m out (the wall is 4 m)", d);
            check(d > 0.0f && prop != 0 && d < 5.0f, buf);
        }

        // --- 4. walked into, not through ------------------------------------
        std::fprintf(f, "\n4. a character walked at the wall\n");
        {
            g_physics.place_character(hx + 5.0f, hy + 1.2f, hz + 1.0f);
            for (int i = 0; i < 30; ++i) {
                g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                frame(0.0f);
            }
            for (int i = 0; i < 180; ++i) {
                g_physics.update(1.0f / 60.0f, -5.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                g_structures.update(g_feet);
                frame(0.0f);
            }
            const bool inside = std::fabs(g_feet[0] - hx) < 1.9f && std::fabs(g_feet[2] - hz) < 1.9f;
            std::snprintf(buf, sizeof buf, "three seconds at a run left them at x %.2f (the wall is at %.2f): %s",
                          g_feet[0], hx + 2.0f, inside ? "INSIDE" : "outside");
            check(!inside, buf);
        }

        // --- 5. what the ghost refuses ---------------------------------------
        std::fprintf(f, "\n5. what placement refuses, and what it no longer does\n");
        {
            engine::build::Aim a;
            a.type = t_wall;
            a.station = "workbench";
            a.mode = engine::build::SnapMode::Free;
            a.has_ground = true;
            // A WALL THROUGH A WALL IS ALLOWED NOW, and that is the check
            // (ADR-009 decision 9c). A zero-thickness skeleton puts a
            // wall's foot at the UNDERSIDE of the floor it stands on and
            // a beam's underside on a post's top, so every ordinary join
            // interpenetrates by a piece thickness; the old refusal would
            // have forbidden all of them. Overlap is the trade the
            // lattice is bought with, so it is asserted rather than
            // merely allowed to happen.
            a.ground[0] = hx; a.ground[1] = hy + 0.12f; a.ground[2] = hz - 2.0f;
            for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
            a.eye[1] += 3.0f;
            a.dir[1] = -1.0f;
            engine::build::Ghost g1 = g_placement.solve(a);
            check(g1.ok, std::string("a wall THROUGH a wall is allowed: ") +
                             (g1.ok ? "yes" : std::string("REFUSED, ") + g1.why));
            // Floating in the air, touching nothing.
            a.ground[0] = hx + 20.0f; a.ground[1] = hy + 9.0f; a.ground[2] = hz + 20.0f;
            for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
            a.eye[1] += 3.0f;
            engine::build::Ghost g2 = g_placement.solve(a);
            check(!g2.ok, std::string("a wall in mid air: ") + (g2.ok ? "ALLOWED" : g2.why));
            // On the ground but far outside the workbench's 50 m.
            a.ground[0] = bench_at[0] + 120.0f; a.ground[2] = bench_at[2];
            a.ground[1] = wg.height(a.ground[0], a.ground[2]);
            for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
            a.eye[1] += 3.0f;
            engine::build::Ghost g3 = g_placement.solve(a);
            check(!g3.ok, std::string("120 m from the bench: ") + (g3.ok ? "ALLOWED" : g3.why));
        }

        // --- 6. snapping: a translation, and nothing else ---------------------
        std::fprintf(f, "\n6. snapping\n");
        {
            // THE SKELETON FIRST, because everything else rests on it: a
            // 1 m lattice on the plane through the model origin, points
            // every metre with both ends included, and a single point on
            // any axis under a metre through.
            struct Want { const char* id; int n; };
            const Want want[] = {
                {"wood_wall_2x2", 9},      // 3 across x 3 up, on one plane
                {"wood_panel_1x1", 4},     // 2 x 2: a 1 m edge is ONE span
                {"wood_panel_1x2", 6},     // 2 across x 3 up
                {"wood_wall_2x1", 6},
                {"wood_floor_2x2", 9},
                {"wood_floor_1x1", 4},
                {"wood_beam_2", 3},        // a line: both ends and the middle
                {"wood_post_2", 3},
                {"wood_roof_2x2", 9},      // in PLAN, lifted onto the plate
            };
            bool lattice_ok = true;
            std::string lat;
            for (size_t i = 0; i < sizeof want / sizeof want[0]; ++i) {
                const int ti = g_pieces.find(want[i].id);
                const int got = ti >= 0 ? int(g_pieces[ti].snaps.size()) : -1;
                char one[72];
                std::snprintf(one, sizeof one, "%s %d/%d  ", want[i].id, got, want[i].n);
                lat += one;
                if (got != want[i].n) lattice_ok = false;
            }
            check(lattice_ok, "the lattice is what the numbers say: " + lat);
            // A 1 m PIECE HAS NO MIDPOINT, which is the arithmetic that
            // keeps a panel out of the straddling slot: n = ROUND(extent)
            // spans, so a 1 m edge is one span and its only points are
            // its ends. Section 11 measures what that buys in play.
            {
                const int tp = g_pieces.find("wood_panel_1x1");
                bool mid = false;
                if (tp >= 0)
                    for (size_t i = 0; i < g_pieces[tp].snaps.size(); ++i)
                        if (std::fabs(g_pieces[tp].snaps[i].p[0]) < 1e-3f) mid = true;
                check(tp >= 0 && !mid,
                      "a 1 m panel has no point across its middle, so it cannot straddle");
            }
            // A ROOF'S POINTS ARE ON WHOLE METRES IN PLAN even though its
            // slope is 2.83 m long: that is what lands an eave corner on
            // the wall top under it.
            {
                const int tr = g_pieces.find("wood_roof_2x2");
                bool plan_ok = tr >= 0;
                if (tr >= 0)
                    for (size_t i = 0; i < g_pieces[tr].snaps.size(); ++i) {
                        const float* q = g_pieces[tr].snaps[i].p;
                        if (std::fabs(q[0] - std::floor(q[0] + 0.5f)) > 1e-3f ||
                            std::fabs(q[2] - std::floor(q[2] + 0.5f)) > 1e-3f)
                            plan_ok = false;
                    }
                check(plan_ok, "a roof's points are whole metres across and deep");
            }
        }
        {
            engine::build::Aim a;
            a.type = t_wall;
            a.station = "workbench";
            // Point at the top edge of the hut's east wall: a wall should
            // join it rather than land where the ray hit.
            a.ground[0] = hx + 2.0f; a.ground[1] = hy + 2.2f; a.ground[2] = hz + 1.0f;
            a.has_ground = true;
            for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
            a.eye[0] += 2.5f;
            a.eye[1] += 1.0f;
            a.dir[0] = -0.9f; a.dir[1] = -0.4f; a.dir[2] = 0.0f;
            const float dl = std::sqrt(a.dir[0] * a.dir[0] + a.dir[1] * a.dir[1] + a.dir[2] * a.dir[2]);
            for (int k = 0; k < 3; ++k) a.dir[k] /= dl;
            const engine::build::Ghost gs = g_placement.solve(a);
            std::snprintf(buf, sizeof buf, "a wall aimed at the hut's wall JOINED it (%s) at "
                                           "(%.2f, %.2f, %.2f), moving %.3f m to do it%s%s",
                          gs.snapped ? "yes" : "NO", gs.pos[0], gs.pos[1], gs.pos[2], gs.joint_d,
                          gs.ok ? "" : ", refused: ", gs.ok ? "" : gs.why.c_str());
            // THE BOUND IS THE HONEST ONE and it is not the snap radius.
            // A join is now measured from the CROSSHAIR as well as from the
            // ghost, so pointing at a join a piece-length from where the
            // piece lands is the whole point of it: the ghost may have to
            // travel the radius PLUS its own reach. (This aim is also a
            // case worth having -- the hut is roofed, so every join over
            // that wall is buried and the solver has to find a free one
            // further off.)
            check(gs.snapped &&
                      gs.joint_d <= engine::build::Placement::kSnapRadius + g_pieces[t_wall].radius,
                  buf);
            // THE TWO SKELETONS REALLY MEET. A snap is "move the ghost so
            // one of its points lands on one of theirs", so one of its
            // points must now BE one of theirs, to the millimetre. It is
            // definitional and it is the one thing a broken transform
            // would break silently.
            {
                float worst = 1e30f;
                const engine::build::PieceDef& gd = g_pieces[gs.type];
                for (size_t i = 0; i < gd.snaps.size(); ++i) {
                    float wp[3];
                    engine::build::piece_point(gs.pos, gs.rot, gd.snaps[i].p, wp);
                    float dd = 0.0f;
                    for (int k = 0; k < 3; ++k) dd += (wp[k] - gs.joint_p[k]) * (wp[k] - gs.joint_p[k]);
                    worst = (std::min)(worst, std::sqrt(dd));
                }
                std::snprintf(buf, sizeof buf,
                              "... and one of the ghost's own points sits ON the join, %.4f m off",
                              worst);
                check(worst < 1e-3f, buf);
            }
            // FREE JOINS NOTHING -- and, the point of the whole change,
            // THE SNAP DID NOT TURN THE PIECE: the pose is the same bit
            // for bit with snapping on and off. Everything the old solver
            // did to infer an orientation is gone, so if this ever fails
            // something has started guessing again.
            a.mode = engine::build::SnapMode::Free;
            const engine::build::Ghost gf = g_placement.solve(a);
            float dq = 0.0f;
            for (int k = 0; k < 4; ++k) dq += std::fabs(gs.rot[k] - gf.rot[k]);
            std::snprintf(buf, sizeof buf,
                          "free joins nothing (%s) and the snap left the pose alone (%.2e apart)",
                          gf.snapped ? "IT JOINED" : "ok", dq);
            check(!gf.snapped && dq < 1e-6f, buf);
            // THE WHEEL IS THE ONLY THING THAT TURNS IT, and it still
            // turns a piece that is joined to something.
            a.mode = engine::build::SnapMode::Snap;
            a.turn = 4;                      // 4 x 22.5 = 90 degrees
            const engine::build::Ghost gt = g_placement.solve(a);
            const float yaw0 = 2.0f * std::atan2(gs.rot[1], gs.rot[3]);
            const float yaw1 = 2.0f * std::atan2(gt.rot[1], gt.rot[3]);
            float dyaw = (yaw1 - yaw0) * 180.0f / 3.14159265f;
            while (dyaw < -180.0f) dyaw += 360.0f;
            while (dyaw > 180.0f) dyaw -= 360.0f;
            std::snprintf(buf, sizeof buf,
                          "four notches of the wheel turn a JOINED piece by %.1f degrees (%s)",
                          dyaw, gt.snapped ? "still joined" : "LOST THE JOIN");
            check(gt.snapped && std::fabs(std::fabs(dyaw) - 90.0f) < 0.5f, buf);
            a.turn = 0;
            // AND NOTHING IN RANGE DOES NOT JOIN. The snap radius is the
            // only tuning number snapping has; a test that never goes
            // past its edge is not testing it.
            a.ground[0] = hx + 40.0f; a.ground[2] = hz + 40.0f;
            a.ground[1] = wg.height(a.ground[0], a.ground[2]);
            for (int k = 0; k < 3; ++k) { a.eye[k] = a.ground[k]; a.hand[k] = a.ground[k]; }
            a.eye[1] += 3.0f;
            a.dir[0] = 0.0f; a.dir[1] = -1.0f; a.dir[2] = 0.0f;
            const engine::build::Ghost gn = g_placement.solve(a);
            check(!gn.snapped, "40 m from anything built, the ghost joins nothing");
        }

        // --- 6b. A DECK: 2 x 2 PIECES MADE CONTIGUOUS BY POINTING AT ONE ------
        // The failure that forced the join rule, and the one thing in
        // this file that has to keep working: "very difficult to
        // intuitively place/snap 2 x 2 pieces together".
        //
        // Point ANYWHERE on a 2 x 2 floor's own deck with a 2 x 2 floor
        // in hand. Under the first rule the ghost sat where the ray hit,
        // every pair it could take moved its centre onto a whole metre
        // of the target's, and the NEAREST such metre is 0 or +-1 -- a
        // whole or half burial, every time, from anywhere on the piece.
        // The tile beside it only won once the aim was half a metre PAST
        // the edge, which is off the piece and over nothing at all when
        // the deck is in the air. So the test aims at the DECK, which is
        // the gesture, and at three depths into it: near the rim, half
        // way, and a fifth of the way from the middle.
        std::fprintf(f, "\n6b. a 2x2 deck, extended by pointing at it\n");
        {
            const float dx = site[0] - 10.0f, dz = site[2] + 9.0f;
            const float dy = wg.height(dx, dz);
            const float dpos[3] = {dx, dy, dz};
            const float drot[4] = {0, 0, 0, 1};
            const uint32_t d0 = g_structures.place(t_floor, dpos, drot, g_surv.game_seconds());
            const engine::build::PieceDef& dd = g_pieces[t_floor];
            // SQUARE TO THE WORLD, because the facing carries over from
            // the last piece put down and the sections before this one
            // have turned the wheel. A ghost at 45 degrees joins a
            // square floor at exactly one point, by arithmetic, and the
            // run comes out at root-two offsets -- which is correct and
            // is not what this is measuring.
            g_placement.forget_facing();
            engine::build::Aim da;
            da.type = t_floor;
            da.station = "workbench";
            da.has_ground = true;
            // Standing over the deck, looking down at it: the eye above
            // and the hand at chest height, as a player's are.
            auto look_at = [&](const float gp[3]) {
                for (int k = 0; k < 3; ++k) { da.ground[k] = gp[k]; da.hand[k] = gp[k]; }
                da.hand[1] += 1.5f;
                for (int k = 0; k < 3; ++k) da.eye[k] = da.hand[k];
                da.eye[1] += 1.0f;
                da.dir[0] = 0.0f; da.dir[1] = -1.0f; da.dir[2] = 0.0f;
            };
            bool deck_ok = d0 != 0;
            float worst = 0.0f;
            int shares = 99;
            for (int c = 0; c < 4 && deck_ok; ++c) {
                // 0.9, 0.5 and 0.2 of the way out towards the +x rim,
                // then 0.9 of the way towards -z.
                const float ox = c < 3 ? (c == 0 ? 0.9f : c == 1 ? 0.5f : 0.2f) : 0.0f;
                const float oz = c < 3 ? 0.0f : -0.9f;
                const float on[3] = {dx + ox, dy + dd.thickness, dz + oz};
                look_at(on);
                const engine::build::Ghost dg = g_placement.solve(da);
                const float want[3] = {dx + (c < 3 ? 2.0f : 0.0f), dy,
                                       dz + (c < 3 ? 0.0f : -2.0f)};
                float off = 0.0f;
                for (int k = 0; k < 3; ++k)
                    off += (dg.pos[k] - want[k]) * (dg.pos[k] - want[k]);
                off = std::sqrt(off);
                if (off > worst) worst = off;
                if (dg.joint_share < shares) shares = dg.joint_share;
                std::fprintf(f, "   aiming %.1f m onto the deck: the next tile at "
                                "(%.2f, %.2f, %.2f), %.3f m from where it should be, "
                                "sharing %d points\n",
                             c < 3 ? ox : oz, dg.pos[0], dg.pos[1], dg.pos[2], off,
                             dg.joint_share);
                if (!dg.snapped || !dg.ok) deck_ok = false;
            }
            std::snprintf(buf, sizeof buf,
                          "four aims onto a 2x2 deck all give the tile beside it, worst %.3f m "
                          "out, sharing at least %d points (a whole edge is 3)", worst, shares);
            check(deck_ok && worst < 0.002f && shares == 3, buf);
            // AND THE OLD GESTURE STILL WORKS: point at the ground where
            // the tile goes and the nearest pair pulls it in, which is
            // what every other aim in this file does.
            if (d0) {
                const float beside[3] = {dx + 2.05f, dy + 0.03f, dz + 0.05f};
                look_at(beside);
                const engine::build::Ghost dg = g_placement.solve(da);
                const float want[3] = {dx + 2.0f, dy, dz};
                float off = 0.0f;
                for (int k = 0; k < 3; ++k)
                    off += (dg.pos[k] - want[k]) * (dg.pos[k] - want[k]);
                std::snprintf(buf, sizeof buf,
                              "pointing where the tile GOES still works: %.3f m out",
                              std::sqrt(off));
                check(dg.snapped && std::sqrt(off) < 0.002f, buf);
            }
            // A RUN OF THREE, each one placed and then pointed at, which
            // is how a deck is actually laid.
            if (d0) {
                float at2[3] = {dx, dy, dz};
                bool run_ok = true;
                float worst_gap = 0.0f;
                std::vector<uint32_t> laid;
                for (int c = 0; c < 2 && run_ok; ++c) {
                    const float on[3] = {at2[0] + 0.8f, at2[1] + dd.thickness, at2[2]};
                    look_at(on);
                    const engine::build::Ghost dg = g_placement.solve(da);
                    if (!dg.ok || !dg.snapped) { run_ok = false; break; }
                    if (std::fabs(dg.pos[0] - at2[0] - 2.0f) > worst_gap)
                        worst_gap = std::fabs(dg.pos[0] - at2[0] - 2.0f);
                    if (std::fabs(dg.pos[2] - at2[2]) > worst_gap)
                        worst_gap = std::fabs(dg.pos[2] - at2[2]);
                    laid.push_back(g_structures.place(dg.type, dg.pos, dg.rot,
                                                      g_surv.game_seconds(), dg.grounded));
                    for (int k = 0; k < 3; ++k) at2[k] = dg.pos[k];
                }
                std::snprintf(buf, sizeof buf,
                              "a deck laid tile by tile: 3 tiles in a row, worst %.3f m off "
                              "the module", worst_gap);
                check(run_ok && worst_gap < 0.002f, buf);
                for (uint32_t id : laid) g_structures.remove(id);
            }
            if (d0) g_structures.remove(d0);
        }

        // --- 6c. THIRD PERSON AIMS AT THE SAME THING AS FIRST PERSON ----------
        // The second thing the player found, and it is the one fault here
        // that no amount of solver work would have fixed: "I had to go
        // into 1st person view, the model was interfering with raycasting
        // to objects for snapping".
        //
        // It was not the model and it was not the raycast. `reach` is a
        // distance from the HAND and `Structures::aim` has always read it
        // that way, but the solver compared the hit's distance ALONG THE
        // RAY against it -- and in third person the camera is 4.5 m
        // behind the hand, so every piece more than half a metre in front
        // of the player failed `rdist < reach` and was thrown away. The
        // ghost then fell back to arm's length from the CAMERA, which is
        // the player's own feet. First person has eye == hand and none of
        // it happens, which is exactly what they saw.
        //
        // So the check is the INVARIANT, not the symptom: the same aim
        // from a third-person eye and a first-person one puts the piece
        // in the same place. It goes through build_frame, which is the
        // window's own path -- a test that called `solve` itself would
        // pass with build_aim_from's terrain ray still too short.
        std::fprintf(f, "\n6c. third person aims at what first person does\n");
        {
            float head[3];
            chop_origin(head);
            // A wall 3 m in front of the player, and the aim level at its
            // upper half so the terrain ray finds nothing: the piece ray
            // is the whole of the question.
            const float wx = head[0], wz = head[2] + 3.0f;
            const float wy = wg.height(wx, wz);
            const float wpos[3] = {wx, wy, wz};
            const float wrot[4] = {0, 0, 0, 1};
            const uint32_t wid = g_structures.place(t_wall, wpos, wrot, g_surv.game_seconds(), true);
            int wall_recipe = -1;
            for (size_t i = 0; i < g_build_menu.size(); ++i)
                if (g_recipes[g_build_menu[i]].piece == g_pieces[t_wall].id)
                    wall_recipe = g_build_menu[i];
            check(wid != 0 && wall_recipe >= 0, "a wall 3 m ahead, and a wall in the hammer's hand");
            if (wid && wall_recipe >= 0) {
                const int was_recipe = g_build_recipe;
                const bool was_cap = g_captured;
                const engine::Camera was_cam = g_camera;
                g_build_recipe = wall_recipe;
                g_captured = true;
                g_placement.forget_facing();
                float dir[3] = {wpos[0] - head[0], wpos[1] + 1.5f - head[1], wpos[2] - head[2]};
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                g_camera.yaw = std::atan2(dir[0], dir[2]);
                g_camera.pitch = std::asin(dir[1]);
                float where[2][3] = {};
                bool joined[2] = {false, false};
                float join_reach[2] = {0.0f, 0.0f};
                for (int c = 0; c < 2; ++c) {
                    const float back = c == 0 ? 4.5f : 0.0f;   // third person, then first
                    g_camera.x = head[0] - dir[0] * back;
                    g_camera.y = head[1] - dir[1] * back;
                    g_camera.z = head[2] - dir[2] * back;
                    build_frame(0.0f);
                    for (int k = 0; k < 3; ++k) where[c][k] = g_ghost.pos[k];
                    joined[c] = g_ghost.snapped && g_ghost.target == wid;
                    float jd = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        jd += (g_ghost.joint_p[k] - head[k]) * (g_ghost.joint_p[k] - head[k]);
                    join_reach[c] = std::sqrt(jd);
                    std::fprintf(f, "   the eye %.1f m behind the hand: the ghost at "
                                    "(%.2f, %.2f, %.2f), %s, the join %.2f m from the hand\n",
                                 back, where[c][0], where[c][1], where[c][2],
                                 joined[c] ? "joined the wall" : "JOINED NOTHING", join_reach[c]);
                }
                float apart = 0.0f;
                for (int k = 0; k < 3; ++k)
                    apart += (where[0][k] - where[1][k]) * (where[0][k] - where[1][k]);
                apart = std::sqrt(apart);
                std::snprintf(buf, sizeof buf,
                              "the same aim from both eyes puts it in the same place, %.4f m "
                              "apart, both joined (%s), the join within reach (%.2f m of %.1f)",
                              apart, joined[0] && joined[1] ? "yes" : "NO",
                              (std::max)(join_reach[0], join_reach[1]), kBuildReach);
                check(joined[0] && joined[1] && apart < 0.001f &&
                          (std::max)(join_reach[0], join_reach[1]) <= kBuildReach,
                      buf);
                g_build_recipe = was_recipe;
                g_captured = was_cap;
                g_camera = was_cam;
            }
            if (wid) g_structures.remove(wid);
            // AND THE TERRAIN RAY IS THE OTHER HALF OF THE SAME MISTAKE.
            // It was a flat reach + 4 m from the CAMERA, so in third
            // person the ground more than about four metres ahead of the
            // player was never found -- and the wheel takes the camera to
            // 18 m, where none of it was. Zoomed well out, pointing at
            // the ground at the player's feet put the ghost five metres
            // BEHIND them, which is `nothing_hit` doing what it is for
            // with nothing to work from.
            {
                float head2[3];
                chop_origin(head2);
                const float gx = head2[0], gz = head2[2] + 3.5f;
                const float gy = wg.height(gx, gz);
                float dir2[3] = {gx - head2[0], gy - head2[1], gz - head2[2]};
                const float dl2 = std::sqrt(dir2[0] * dir2[0] + dir2[1] * dir2[1] + dir2[2] * dir2[2]);
                for (int k = 0; k < 3; ++k) dir2[k] /= dl2;
                const int was_recipe = g_build_recipe;
                const bool was_cap = g_captured;
                const engine::Camera was_cam = g_camera;
                int wall_recipe2 = -1;
                for (size_t i = 0; i < g_build_menu.size(); ++i)
                    if (g_recipes[g_build_menu[i]].piece == g_pieces[t_wall].id)
                        wall_recipe2 = g_build_menu[i];
                if (wall_recipe2 >= 0) g_build_recipe = wall_recipe2;
                g_captured = true;
                g_camera.yaw = std::atan2(dir2[0], dir2[2]);
                g_camera.pitch = std::asin(dir2[1]);
                g_camera.x = head2[0] - dir2[0] * 10.0f;
                g_camera.y = head2[1] - dir2[1] * 10.0f;
                g_camera.z = head2[2] - dir2[2] * 10.0f;
                build_frame(0.0f);
                float off = 0.0f;
                const float want2[3] = {gx, gy, gz};
                for (int k = 0; k < 3; ++k)
                    off += (g_ghost.pos[k] - want2[k]) * (g_ghost.pos[k] - want2[k]);
                off = std::sqrt(off);
                std::snprintf(buf, sizeof buf,
                              "with the camera 10 m back, the ground 3.5 m ahead is still found: "
                              "the ghost %.2f m from it%s%s", off,
                              g_ghost.ok ? "" : ", refused: ", g_ghost.ok ? "" : g_ghost.why.c_str());
                check(off < 0.5f, buf);
                g_build_recipe = was_recipe;
                g_captured = was_cap;
                g_camera = was_cam;
            }
        }

        // --- 7. through a save -------------------------------------------------
        std::fprintf(f, "\n7. through a save\n");
        {
            std::string err;
            const bool saved = g_structures.save("build/build_test.bin", wg.field_id(), err);
            check(saved, "the structures save " + err);
            engine::build::Structures back;
            back.init(&g_pieces, nullptr);        // no physics: the poses are the point
            bool mis = false;
            const bool loaded = back.load("build/build_test.bin", wg.field_id(), err, mis);
            check(loaded && !mis, "... and load " + err);
            bool same = back.pieces().size() == g_structures.pieces().size();
            float worst = 0.0f;
            if (same) {
                for (size_t i = 0; i < back.pieces().size(); ++i) {
                    const engine::build::Placed& a2 = g_structures.pieces()[i];
                    const engine::build::Placed& b2 = back.pieces()[i];
                    if (a2.type != b2.type) { same = false; break; }
                    for (int k = 0; k < 3; ++k)
                        worst = (std::max)(worst, std::fabs(a2.pos[k] - b2.pos[k]));
                }
            }
            std::snprintf(buf, sizeof buf, "%zu pieces came back, worst %.4f m out", back.pieces().size(), worst);
            check(same && worst < 0.001f, buf);
            // Another world's save is refused.
            engine::build::Structures other;
            other.init(&g_pieces, nullptr);
            bool mis2 = false;
            const bool bad = other.load("build/build_test.bin", wg.field_id() ^ 0x5eedull, err, mis2);
            check(!bad && mis2, "another world's structures are refused");
        }

        // --- 8. the build menu, as the UI sees it --------------------------------
        // The hammer's menu and the inventory's crafting column are two
        // halves of one table, and the whole point is that they are
        // DISJOINT: a piece is placed and never made into the bag.
        std::fprintf(f, "\n8. the build menu (engine.recipes / engine.build_recipes)\n");
        {
            build_frame(0.0f);   // the window's own path: it is what sets the stations
            const std::vector<engine::ui::RecipeView> craftable = recipe_views(false);
            const std::vector<engine::ui::RecipeView> buildable = recipe_views(true);
            bool piece_in_craft = false;
            for (size_t i = 0; i < craftable.size(); ++i)
                if (craftable[i].builds) piece_in_craft = true;
            bool item_in_build = false;
            for (size_t i = 0; i < buildable.size(); ++i)
                if (!buildable[i].builds) item_in_build = true;
            check(!piece_in_craft, "no piece in the crafting column");
            check(!item_in_build, "no item in the build menu");
            std::snprintf(buf, sizeof buf, "%zu pieces in the menu, %zu things to craft",
                          buildable.size(), craftable.size());
            check(buildable.size() == g_build_menu.size() && !buildable.empty(), buf);

            int sel = 0;
            for (size_t i = 0; i < buildable.size(); ++i)
                if (buildable[i].selected) ++sel;
            check(sel == 1, "exactly one piece is in the hammer's hand");

            // THE LAMP IS BEHIND A MATERIAL, which is discovery doing its
            // job and is worth asserting because it looks like a missing
            // row until you know: `mushroom_lamp` costs three glowing
            // mushrooms, so it is not in the menu until one has been
            // held, and nothing in this test had been in a cave. One
            // mushroom in the bag and the row appears -- the chain from
            // ADR-010 phase 6's emissive piece back to the only thing in
            // the world that gives that material.
            {
                const int gm = g_items.find("glow_mushroom");
                bool had = false;
                for (size_t i = 0; i < buildable.size(); ++i)
                    if (buildable[i].id == "mushroom_lamp") had = true;
                if (gm >= 0) g_surv.give(gm, 1);
                const std::vector<engine::ui::RecipeView> after = recipe_views(true);
                bool now = false;
                for (size_t i = 0; i < after.size(); ++i)
                    if (after[i].id == "mushroom_lamp") now = true;
                std::snprintf(buf, sizeof buf,
                              "the mushroom lamp is unknown until a mushroom is held (%zu rows, "
                              "then %zu)",
                              buildable.size(), after.size());
                check(gm >= 0 && !had && now, buf);
            }

            // Standing at the bench, a wall may be built; the tile is
            // greyed by the same evaluator the click runs.
            const int r_wall = g_recipes.find("wood_wall_2x2");
            check(r_wall >= 0 && g_surv.can_build(r_wall) == engine::player::CraftResult::Ok,
                  "beside the bench, a 2x2 wall can be built");

            // A click in the menu: engine.build_select by id, and the
            // Shift + wheel quick-swap stepping from whatever that left.
            build_select("wood_wall_2x2");
            check(build_recipe_in_hand() == r_wall, "the menu put the 2x2 wall in hand");
            build_step(1);
            const int after = build_recipe_in_hand();
            build_step(-1);
            check(after != r_wall && build_recipe_in_hand() == r_wall,
                  "the wheel steps off it and back");

            // The selection is a RECIPE, not a place in the list: learning
            // something new must not silently change what is in hand.
            const size_t was = g_build_menu.size();
            build_refresh_menu();
            check(g_build_menu.size() == was && build_recipe_in_hand() == r_wall,
                  "... and a rebuilt menu still holds it");

            // ... and the wall actually goes up THROUGH THE WINDOW'S OWN
            // PATH. Section 1 only ever placed the bench this way, which
            // needs no station, and sections 2 and 6 go straight to
            // Structures::place -- so nothing had ever paid for a
            // station-gated piece, which is the one thing a wall is.
            {
                const bool was_cap = g_captured;
                g_captured = true;
                // Section 4 ran the character at the hut's wall and left
                // them there; stand them back by the bench, on the far
                // side from the hut, so the ray cannot find a hut piece.
                g_physics.place_character(site[0] - 5.0f, wg.height(site[0] - 5.0f, site[2] - 5.0f) + 1.0f,
                                          site[2] - 5.0f);
                for (int i = 0; i < 40; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    frame(0.0f);
                }
                const float target[3] = {site[0] - 2.5f, wg.height(site[0] - 2.5f, site[2] - 2.5f),
                                         site[2] - 2.5f};
                float head[3];
                chop_origin(head);
                float dir[3] = {target[0] - head[0], target[1] + 0.2f - head[1], target[2] - head[2]};
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                g_camera.yaw = std::atan2(dir[0], dir[2]);
                g_camera.pitch = std::asin(dir[1]);
                g_camera.x = head[0] - dir[0] * g_cam_dist;
                g_camera.y = head[1] - dir[1] * g_cam_dist;
                g_camera.z = head[2] - dir[2] * g_cam_dist;
                const size_t before = g_structures.pieces().size();
                const int had = g_surv.inventory().count_of(wood);
                build_frame(0.0f);
                // The WHEEL turns the ghost, 22.5 degrees a notch. Solved
                // directly rather than through build_frame, which reads
                // Alt off the keyboard for free placement and would
                // otherwise decide this test's mode for it.
                {
                    const int was_turn = g_build_turn;
                    engine::build::Aim ta;
                    ta.type = g_pieces.find(g_recipes[r_wall].piece);
                    ta.station = g_recipes[r_wall].station;
                    build_aim_from(ta);
                    ta.mode = engine::build::SnapMode::Free;
                    check(ta.turn == was_turn, "the wheel's count reaches the ghost's aim");
                    const engine::build::Ghost g0 = g_placement.solve(ta);
                    g_build_turn = (was_turn + 1) % 16;
                    build_aim_from(ta);
                    ta.mode = engine::build::SnapMode::Free;
                    const engine::build::Ghost g1 = g_placement.solve(ta);
                    float dot = 0.0f;
                    for (int k = 0; k < 4; ++k) dot += g0.rot[k] * g1.rot[k];
                    // cos(half of 22.5 degrees) is 0.98079: nearer 1 than
                    // that and it did not turn.
                    std::snprintf(buf, sizeof buf,
                                  "a wheel notch turns the ghost 22.5 degrees (q.q %.5f)", std::fabs(dot));
                    check(std::fabs(dot) < 0.9815f && std::fabs(dot) > 0.9801f, buf);
                    g_build_turn = was_turn;
                }
                std::snprintf(buf, sizeof buf, "the wall's ghost may go there%s%s",
                              g_ghost.ok ? "" : ": ", g_ghost.ok ? "" : g_ghost.why.c_str());
                check(g_ghost.ok, buf);
                build_place();
                const int now = g_surv.inventory().count_of(wood);
                std::snprintf(buf, sizeof buf,
                              "a station-gated wall went up through build_place: %zu -> %zu pieces, "
                              "4 wood (%d -> %d)",
                              before, g_structures.pieces().size(), had, now);
                check(g_structures.pieces().size() == before + 1 && had - now == 4, buf);
                // And back down again, refunded in full -- the middle
                // button's job.
                if (g_structures.pieces().size() == before + 1) {
                    const uint32_t put = g_build_placed;
                    build_remove();
                    const bool gone = g_structures.find(put) == nullptr;
                    std::snprintf(buf, sizeof buf,
                                  "... taken back: piece %u %s, %zu pieces, wood %d -> %d",
                                  put, gone ? "gone" : "STILL THERE", g_structures.pieces().size(),
                                  now, g_surv.inventory().count_of(wood));
                    check(gone && g_structures.pieces().size() == before &&
                              g_surv.inventory().count_of(wood) == had, buf);
                }
                g_captured = was_cap;
            }
        }

        // --- 9. a RUN of walls: the thing a builder does most -------------------
        // Aim a little further along a line each time and put a wall
        // down. What comes out says whether snapping gives straight lines
        // and flat planes, which is the whole job (ADR-009 decision 9).
        //
        // WHAT THIS ASSERTS CHANGED WITH DECISION 9c, and the change is
        // the point rather than a concession to it. The old solver placed
        // a piece in its TARGET'S frame and never consulted the ground,
        // so a run could not climb and this said "6 of 6 ON THE LEVEL" on
        // a slope that rises 1.36 m. A translation puts the ghost where
        // the player POINTS, and here the player points at rising ground
        // -- so the run steps UP, by a whole metre, once the ground gets
        // more than half a module ahead of it. That is the right answer
        // for someone walking a wall up a hill, and it is what "all
        // buildings share a common METRE level" buys: the run follows the
        // hill to the nearest module and can never land between two.
        //
        // So what is held here is collinear, square, and ON THE MODULE --
        // never at a height of its own -- with the climb tracking the
        // ground's to within half a module. A staircase of ARBITRARY
        // heights is still the failure this exists to catch; a staircase
        // of whole metres is a staircase.
        std::fprintf(f, "\n9. a run of six walls, and the facing that carries over\n");
        {
            const bool was_cap = g_captured;
            g_captured = true;
            build_select("wood_wall_2x2");
            g_build_turn = 0;
            // THE FIRST piece faces the player, and this asserts that, so
            // it has to start with no previous one -- section 8 put a
            // wall down and its facing now carries. Finding this is the
            // feature working: in play only the first piece of a session
            // has nothing to inherit from.
            g_placement.forget_facing();
            const float sx = site[0] - 10.0f, sz = site[2] - 2.0f;
            std::vector<float> ys, yaws, xs, zs;
            for (int i = 0; i < 6; ++i) {
                // ALONG THE WALL'S OWN WIDTH (world x at yaw 0), which
                // is what "a run of walls" means; stepping across it
                // instead lays six parallel panels that cannot join.
                const float tx = sx + float(i) * 2.0f, tz = sz;
                const float ty = wg.height(tx, tz);
                g_physics.place_character(tx, ty + 1.0f, tz - 3.0f);
                for (int k = 0; k < 30; ++k) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    frame(0.0f);
                }
                float head[3];
                chop_origin(head);
                float dir[3] = {tx - head[0], ty + 0.2f - head[1], tz - head[2]};
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                g_camera.yaw = std::atan2(dir[0], dir[2]);
                g_camera.pitch = std::asin(dir[1]);
                g_camera.x = head[0] - dir[0] * g_cam_dist;
                g_camera.y = head[1] - dir[1] * g_cam_dist;
                g_camera.z = head[2] - dir[2] * g_cam_dist;
                const size_t had = g_structures.pieces().size();
                build_frame(0.0f);
                const bool snapped = g_ghost.snapped;
                const std::string why = g_ghost.why;
                build_place();
                if (g_structures.pieces().size() == had) {
                    std::fprintf(f, "   wall %d: REFUSED (%s)\n", i, why.c_str());
                    continue;
                }
                const engine::build::Placed& q = g_structures.pieces().back();
                if (i == 0) {
                    // THE FIRST PIECE FACES THE PLAYER. Its own +z, turned
                    // by its pose, should point back down the view: before
                    // this the free branch knew only the player's wheel and
                    // every first wall came out facing world +x however you
                    // had walked up to the spot.
                    const float fwd_local[3] = {0.0f, 0.0f, 1.0f};
                    float face[3];
                    engine::build::piece_dir(q.rot, fwd_local, face);
                    const float d2 = -(face[0] * dir[0] + face[1] * dir[1] + face[2] * dir[2]);
                    std::snprintf(buf, sizeof buf,
                                  "the first wall faces the player who put it down (%.3f)", d2);
                    check(d2 > 0.9f, buf);
                }
                const float yaw = std::atan2(2.0f * (q.rot[3] * q.rot[1] + q.rot[0] * q.rot[2]),
                                             1.0f - 2.0f * (q.rot[1] * q.rot[1] + q.rot[0] * q.rot[0]));
                std::fprintf(f, "   wall %d: (%.3f, %.3f, %.3f) yaw %+7.2f deg  %s\n", i,
                             q.pos[0], q.pos[1], q.pos[2], yaw * 57.29578f,
                             snapped ? "snapped" : "free");
                xs.push_back(q.pos[0]); ys.push_back(q.pos[1]); zs.push_back(q.pos[2]);
                yaws.push_back(yaw * 57.29578f);
            }
            if (ys.size() >= 2) {
                float dx = 0.0f, dyaw = 0.0f, off_grid = 0.0f;
                int level = 0;
                for (size_t i = 1; i < ys.size(); ++i) {
                    dx = (std::max)(dx, std::fabs(zs[i] - zs[0]));
                    float a2 = std::fabs(yaws[i] - yaws[0]);
                    if (a2 > 180.0f) a2 = 360.0f - a2;
                    dyaw = (std::max)(dyaw, a2);
                    // Every wall must sit on the MODULE the run started
                    // on -- a whole number of METRES above or below it,
                    // which is the lattice's own step, never at a height
                    // of its own.
                    const float steps = ys[i] - ys[0];
                    off_grid = (std::max)(off_grid, std::fabs(steps - std::floor(steps + 0.5f)));
                    if (std::fabs(ys[i] - ys[0]) < 0.01f) ++level;
                }
                const float climb = ys.back() - ys[0];
                const float slope = wg.height(sx + 10.0f, sz) - wg.height(sx, sz);
                std::snprintf(buf, sizeof buf,
                              "%zu of 6 stand, collinear to %.3f m, square to %.2f deg, on the "
                              "module to %.3f m; %d on the level, and the run climbs %.2f m "
                              "where the ground climbs %.2f",
                              ys.size(), dx, dyaw, off_grid, level + 1, climb, slope);
                check(ys.size() == 6 && dx < 0.02f && dyaw < 1.0f && off_grid < 0.02f &&
                          std::fabs(climb - slope) < 0.5f, buf);
            } else {
                check(false, "a run of walls could not be built at all");
            }

            // THE FACING CARRIES OVER BETWEEN FREE PLACEMENTS. Two walls
            // far enough apart that neither is in the other's reach, put
            // down from two different directions: the second must come
            // out at the first's angle, not at the one the player
            // happens to be looking along. Every free placement used to
            // take the aim's own heading, so a run of free-standing
            // pieces had to be dialled back to true by hand each time --
            // "it is most common to keep building in a straight line,
            // and it gets annoying having to rotate constantly".
            {
                g_placement.forget_facing();
                const float spot[2][2] = {{site[0] - 12.0f, site[2] + 8.0f},
                                          {site[0] - 6.0f, site[2] + 14.0f}};
                // Walk up to each from a DIFFERENT side, so the heading
                // the aim would give is nowhere near the same.
                const float from[2][2] = {{0.0f, -3.2f}, {-3.2f, 0.0f}};
                float yaws[2] = {0.0f, 0.0f};
                uint32_t made[2] = {0, 0};
                for (int c = 0; c < 2; ++c) {
                    const float tx = spot[c][0], tz = spot[c][1];
                    const float ty = wg.height(tx, tz);
                    g_build_turn = c == 0 ? 2 : 0;    // 45 degrees on the first only
                    g_physics.place_character(tx + from[c][0], ty + 1.0f, tz + from[c][1]);
                    for (int k = 0; k < 30; ++k) {
                        g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                        g_physics.character_position(g_feet);
                        frame(0.0f);
                    }
                    float head[3];
                    chop_origin(head);
                    float dir[3] = {tx - head[0], ty + 0.2f - head[1], tz - head[2]};
                    const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    for (int k = 0; k < 3; ++k) dir[k] /= dl;
                    g_camera.yaw = std::atan2(dir[0], dir[2]);
                    g_camera.pitch = std::asin(dir[1]);
                    g_camera.x = head[0] - dir[0] * g_cam_dist;
                    g_camera.y = head[1] - dir[1] * g_cam_dist;
                    g_camera.z = head[2] - dir[2] * g_cam_dist;
                    const size_t had = g_structures.pieces().size();
                    build_frame(0.0f);
                    const bool snapped = g_ghost.snapped;
                    build_place();
                    if (g_structures.pieces().size() == had) continue;
                    const engine::build::Placed& q = g_structures.pieces().back();
                    made[c] = q.id;
                    yaws[c] = std::atan2(2.0f * (q.rot[3] * q.rot[1] + q.rot[0] * q.rot[2]),
                                         1.0f - 2.0f * (q.rot[1] * q.rot[1] + q.rot[0] * q.rot[0])) *
                              57.29578f;
                    std::fprintf(f, "   free wall %d at (%.1f, %.1f) approached from %s: yaw %+7.2f%s\n",
                                 c, tx, tz, c == 0 ? "the south" : "the west", yaws[c],
                                 snapped ? "  (SNAPPED, not free)" : "");
                }
                float d = std::fabs(yaws[1] - yaws[0]);
                if (d > 180.0f) d = 360.0f - d;
                std::snprintf(buf, sizeof buf,
                              "the second free wall kept the first's facing (%.2f deg apart)", d);
                check(made[0] && made[1] && d < 1.0f, buf);
                for (int c = 0; c < 2; ++c) if (made[c]) g_structures.remove(made[c]);
                g_build_turn = 0;
                g_placement.forget_facing();
            }
            g_captured = was_cap;
        }

        // --- 10. a wall on EACH of a floor's four edges -------------------------
        // The one a player found, and the reason it is still here. A wall
        // used to mate only with a floor's five DECK sockets, all of them
        // pointing straight up, so the "which normal does the aim agree
        // with" test scored them alike and the first always won: one edge
        // was reachable and no other, from anywhere, in any snap mode.
        // The sockets are gone and a floor is nine points on a 1 m
        // lattice, so the question is now simply whether the aim decides
        // WHERE -- which is the only thing it should ever have decided.
        std::fprintf(f, "\n10. a wall on each of a floor's four edges\n");
        {
            const float fx = site[0] - 4.0f, fz = site[2] + 7.0f;
            const float fy = wg.height(fx, fz);
            const float fpos[3] = {fx, fy, fz};
            const float frot[4] = {0, 0, 0, 1};
            const uint32_t fid = g_structures.place(t_floor, fpos, frot, g_surv.game_seconds());
            check(fid != 0, "a floor to stand walls on");
            if (fid) {
                const engine::build::PieceDef& fd = g_pieces[t_floor];
                // Four points on its deck, each well towards one rim.
                const float spot[4][3] = {{-fd.w * 0.45f, fd.thickness, 0.0f},
                                          {fd.w * 0.45f, fd.thickness, 0.0f},
                                          {0.0f, fd.thickness, -fd.h * 0.45f},
                                          {0.0f, fd.thickness, fd.h * 0.45f}};
                // A WALL IS PUT ON A RIM BY TURNING IT ALONG THAT RIM,
                // which is the wheel's job and no longer the solver's
                // (decision 9c). Unturned it runs along x, so it has a
                // join to make with the +-z rims and none with the +-x
                // ones: aimed at those it lands across the middle,
                // correctly -- three of its points on the floor's where
                // a wall hanging half off the +x rim has two. Turned a
                // quarter it runs along z and the +-x rims are its.
                // Nothing is carried over from the pieces already put
                // down, so the heading is the wheel's alone.
                g_placement.forget_facing();
                engine::build::Aim fa;
                fa.type = t_wall;
                fa.station = "workbench";
                fa.mode = engine::build::SnapMode::Snap;
                fa.has_ground = true;
                for (int k = 0; k < 3; ++k) fa.hand[k] = fpos[k];
                fa.hand[1] += 1.5f;
                for (int k = 0; k < 3; ++k) fa.eye[k] = fa.hand[k];
                fa.eye[1] += 10.0f;
                fa.dir[0] = 0.0f; fa.dir[1] = 1.0f; fa.dir[2] = 0.0f;   // at the sky: no ray hit
                float where[4][3] = {};
                int joined = 0;
                for (int e = 0; e < 4; ++e) {
                    fa.turn = e < 2 ? 4 : 0;   // 4 x 22.5 = a quarter turn
                    engine::build::piece_point(fpos, frot, spot[e], fa.ground);
                    const engine::build::Ghost fg = g_placement.solve(fa);
                    for (int k = 0; k < 3; ++k) where[e][k] = fg.pos[k];
                    if (fg.snapped && fg.target == fid) ++joined;
                    std::fprintf(f, "   aiming at its %s rim: wall at (%.2f, %.2f, %.2f) %s\n",
                                 e == 0 ? "-x" : e == 1 ? "+x" : e == 2 ? "-z" : "+z",
                                 fg.pos[0], fg.pos[1], fg.pos[2],
                                 fg.snapped ? "joined" : "FREE");
                }
                float nearest = 1e30f;
                for (int e = 0; e < 4; ++e)
                    for (int o = 0; o < e; ++o) {
                        float dd = 0.0f;
                        for (int k = 0; k < 3; ++k)
                            dd += (where[e][k] - where[o][k]) * (where[e][k] - where[o][k]);
                        nearest = (std::min)(nearest, std::sqrt(dd));
                    }
                // AND THEY LAND ON THE MODULE: each one a whole number of
                // metres from the floor's own origin in x and z, because
                // both lattices are whole metres and a snap only slides
                // one onto the other.
                bool on_module = true;
                for (int e = 0; e < 4; ++e)
                    for (int k = 0; k < 3; k += 2) {
                        const float o = where[e][k] - fpos[k];
                        if (std::fabs(o - std::floor(o + 0.5f)) > 0.002f) on_module = false;
                    }
                std::snprintf(buf, sizeof buf,
                              "four aims, four different places (%d joined, nearest two walls "
                              "%.2f m apart, all on the module: %s)", joined, nearest,
                              on_module ? "yes" : "NO");
                check(joined == 4 && nearest > 0.5f && on_module, buf);
                // ... and the MIDDLE is a fifth place: the floor's own
                // centre point, which is what puts an interior wall
                // across the room.
                {
                    fa.turn = 0;
                    const float mid[3] = {0.0f, fd.thickness, 0.0f};
                    engine::build::piece_point(fpos, frot, mid, fa.ground);
                    const engine::build::Ghost mg = g_placement.solve(fa);
                    float dd = 0.0f;
                    for (int k = 0; k < 3; k += 2)
                        dd += (mg.pos[k] - fpos[k]) * (mg.pos[k] - fpos[k]);
                    bool fresh = true;
                    for (int e = 0; e < 4; ++e) {
                        float ee = 0.0f;
                        for (int k = 0; k < 3; ++k)
                            ee += (mg.pos[k] - where[e][k]) * (mg.pos[k] - where[e][k]);
                        if (ee < 0.01f) fresh = false;
                    }
                    std::snprintf(buf, sizeof buf,
                                  "aiming at its middle: a wall across the room %.2f m from its "
                                  "centre, and not one of the four (%s)", std::sqrt(dd),
                                  fresh ? "yes" : "NO");
                    check(mg.snapped && fresh && std::sqrt(dd) < 0.3f, buf);
                }
                g_structures.remove(fid);
            }
        }

        // --- 11. a half-size piece lands on a QUADRANT, never astride ----------
        // The second thing a player found: a 1 m panel on a 2 m wall had
        // THREE slots -- flush, centred, flush -- and the middle one
        // straddles both halves of the wall, lines up with nothing, and
        // is the easiest of the three to point at. The lattice runs from
        // flush at the low end in whole modules of the GHOST now, so a
        // half-size piece has exactly the two slots that tile.
        std::fprintf(f, "\n11. a 1 m piece on a 2 m one: the slots it has\n");
        {
            const int t_panel = g_pieces.find("wood_panel_1x1");
            const int t_fl1 = g_pieces.find("wood_floor_1x1");
            // (target id, piece in hand, the socket's tangent in the
            // target's model frame, how far the sweep runs along it)
            struct Case { const char* what; int target; int hand; float dir[3]; float at[3]; };
            const engine::build::PieceDef& w2 = g_pieces[t_wall];
            const engine::build::PieceDef& f2 = g_pieces[t_floor];
            const float bx = site[0] + 6.0f, bz = site[2] + 7.0f;
            const float by = wg.height(bx, bz);
            const float wpos[3] = {bx, by, bz};
            const float fpos2[3] = {bx + 5.0f, wg.height(bx + 5.0f, bz), bz};
            const float ident[4] = {0, 0, 0, 1};
            const uint32_t wid = g_structures.place(t_wall, wpos, ident, g_surv.game_seconds());
            const uint32_t f2id = g_structures.place(t_floor, fpos2, ident, g_surv.game_seconds());
            check(wid != 0 && f2id != 0, "a 2x2 wall and a 2x2 floor to halve");
            const Case cases[2] = {
                // A panel along the 2 m wall's TOP edge: its foot on the
                // wall's head, sliding across the wall's own width.
                {"a 1x1 panel along a 2x2 wall's top", int(wid), t_panel,
                 {1.0f, 0.0f, 0.0f}, {0.0f, w2.h, 0.0f}},
                // A 1x1 floor along a 2x2 floor's +x rim, sliding in z.
                {"a 1x1 floor along a 2x2 floor's rim", int(f2id), t_fl1,
                 {0.0f, 0.0f, 1.0f}, {0.5f * f2.w, 0.0f, 0.0f}},
            };
            for (int c = 0; c < 2 && wid && f2id; ++c) {
                const Case& cs = cases[c];
                const engine::build::Placed* tq = g_structures.find(uint32_t(cs.target));
                engine::build::Aim qa;
                qa.type = cs.hand;
                qa.station = "workbench";
                qa.mode = engine::build::SnapMode::Snap;
                qa.has_ground = true;
                for (int k = 0; k < 3; ++k) qa.hand[k] = tq->pos[k];
                qa.hand[1] += 1.2f;
                for (int k = 0; k < 3; ++k) qa.eye[k] = qa.hand[k];
                qa.eye[1] += 10.0f;
                qa.dir[0] = 0.0f; qa.dir[1] = 1.0f; qa.dir[2] = 0.0f;   // at the sky: no ray hit
                // Sweep the aim from one end of that edge to the other.
                std::vector<float> slots;
                float astride = 0.0f;
                for (int k = 0; k <= 12; ++k) {
                    const float u = -0.95f + 1.90f * float(k) / 12.0f;
                    float local[3];
                    for (int m2 = 0; m2 < 3; ++m2) local[m2] = cs.at[m2] + cs.dir[m2] * u;
                    engine::build::piece_point(tq->pos, tq->rot, local, qa.ground);
                    const engine::build::Ghost gg = g_placement.solve(qa);
                    if (!gg.snapped) continue;
                    float along = 0.0f;
                    for (int m2 = 0; m2 < 3; ++m2)
                        along += (gg.pos[m2] - tq->pos[m2]) * cs.dir[m2];
                    astride = (std::max)(astride, 1.0f - (std::min)(1.0f, std::fabs(along) / 0.25f));
                    bool seen = false;
                    for (float s2 : slots) if (std::fabs(s2 - along) < 0.01f) seen = true;
                    if (!seen) slots.push_back(along);
                }
                std::sort(slots.begin(), slots.end());
                std::fprintf(f, "   %s: %zu slot(s) at", cs.what, slots.size());
                for (float s2 : slots) std::fprintf(f, " %+.3f", s2);
                std::fprintf(f, " m\n");
                // TWO slots, a whole module apart, and NEITHER astride the
                // middle. Before this the sweep gave three and the middle
                // one sat at 0.
                const bool pair = slots.size() == 2 &&
                                  std::fabs(std::fabs(slots[0]) - 0.5f) < 0.01f &&
                                  std::fabs(std::fabs(slots[1]) - 0.5f) < 0.01f &&
                                  std::fabs((slots[1] - slots[0]) - 1.0f) < 0.01f;
                std::snprintf(buf, sizeof buf,
                              "%s: two quadrants, a module apart, none astride the middle",
                              cs.what);
                check(pair && astride < 0.01f, buf);
            }
            if (wid) g_structures.remove(wid);
            if (f2id) g_structures.remove(f2id);
        }

        // --- 12. a POST stands and a BEAM lies ---------------------------------
        // "What is the difference between post and beam -- they seem
        // almost the same, and they both seemed vertical." They WERE both
        // vertical, for two reasons at once. A beam's ends are the only
        // sockets it had, they face ALONG it, and `End` mated with a
        // deck and with a post's head -- and the pose rule puts a ghost's
        // socket normal onto the target's, so a beam's own LENGTH was
        // turned onto a face pointing straight up. It has a Foot and a
        // Deck of its own now, and `End` mates with `End` and a Side.
        std::fprintf(f, "\n12. a post stands, a beam lies\n");
        {
            const int t_post = g_pieces.find("wood_post_2");
            const int t_beam = g_pieces.find("wood_beam_2");
            check(t_post >= 0 && t_beam >= 0, "a post and a beam are in the table");
            if (t_post >= 0 && t_beam >= 0) {
                const engine::build::PieceDef& pd = g_pieces[t_post];
                // The shapes themselves, before anything is placed: one is
                // tall, the other long, and the data no longer lies about
                // which (both used to ignore one of their three numbers).
                const engine::build::PieceDef& bd = g_pieces[t_beam];
                std::snprintf(buf, sizeof buf,
                              "the post is %.2f x %.2f x %.2f m and the beam %.2f x %.2f x %.2f",
                              pd.hi[0] - pd.lo[0], pd.hi[1] - pd.lo[1], pd.hi[2] - pd.lo[2],
                              bd.hi[0] - bd.lo[0], bd.hi[1] - bd.lo[1], bd.hi[2] - bd.lo[2]);
                check(pd.hi[1] - pd.lo[1] > 1.5f && pd.hi[0] - pd.lo[0] < 0.5f &&
                          bd.hi[0] - bd.lo[0] > 1.5f && bd.hi[1] - bd.lo[1] < 0.5f, buf);

                const float px = site[0] + 6.0f, pz = site[2] + 12.0f;
                const float py = wg.height(px, pz);
                const float ppos[3] = {px, py, pz};
                const float ident[4] = {0, 0, 0, 1};
                const uint32_t pid = g_structures.place(t_post, ppos, ident, g_surv.game_seconds());
                check(pid != 0, "a post standing on the ground");
                // A beam in hand, aimed at the post's HEAD and then at its
                // SIDE. Its own long axis is model x, so turning that by
                // the ghost's pose says which way the beam lies.
                const char* where[2] = {"on the post's head", "into the post's side"};
                const float aim_at[2][3] = {{0.0f, 2.0f, 0.0f}, {0.1f, 1.0f, 0.0f}};
                for (int c = 0; c < 2 && pid; ++c) {
                    engine::build::Aim ba;
                    ba.type = t_beam;
                    ba.station = "workbench";
                    ba.mode = engine::build::SnapMode::Snap;
                    ba.has_ground = true;
                    for (int k = 0; k < 3; ++k) ba.hand[k] = ppos[k];
                    ba.hand[1] += 1.4f;
                    for (int k = 0; k < 3; ++k) ba.eye[k] = ba.hand[k];
                    ba.eye[1] += 10.0f;
                    ba.dir[0] = 0.0f; ba.dir[1] = 1.0f; ba.dir[2] = 0.0f;
                    engine::build::piece_point(ppos, ident, aim_at[c], ba.ground);
                    const engine::build::Ghost bg = g_placement.solve(ba);
                    const float along_x[3] = {1.0f, 0.0f, 0.0f};
                    float axis[3];
                    engine::build::piece_dir(bg.rot, along_x, axis);
                    const float tiltdeg = std::asin((std::min)(1.0f, std::fabs(axis[1]))) * 57.29578f;
                    std::snprintf(buf, sizeof buf,
                                  "a beam %s lies flat: its length is %.1f deg off level%s",
                                  where[c], tiltdeg, bg.snapped ? "" : " (NOT SNAPPED)");
                    check(bg.snapped && tiltdeg < 5.0f, buf);
                }
                // And the post itself STANDS when it is put on a floor.
                {
                    const float fx = px + 4.0f, fz = pz;
                    const float fy = wg.height(fx, fz);
                    const float fp[3] = {fx, fy, fz};
                    const uint32_t fid2 =
                        g_structures.place(t_floor, fp, ident, g_surv.game_seconds());
                    engine::build::Aim pa;
                    pa.type = t_post;
                    pa.station = "workbench";
                    pa.mode = engine::build::SnapMode::Snap;
                    pa.has_ground = true;
                    for (int k = 0; k < 3; ++k) pa.hand[k] = fp[k];
                    pa.hand[1] += 1.4f;
                    for (int k = 0; k < 3; ++k) pa.eye[k] = pa.hand[k];
                    pa.eye[1] += 10.0f;
                    pa.dir[0] = 0.0f; pa.dir[1] = 1.0f; pa.dir[2] = 0.0f;
                    const float mid[3] = {0.0f, g_pieces[t_floor].thickness, 0.0f};
                    engine::build::piece_point(fp, ident, mid, pa.ground);
                    const engine::build::Ghost pg = g_placement.solve(pa);
                    const float up_local[3] = {0.0f, 1.0f, 0.0f};
                    float axis[3];
                    engine::build::piece_dir(pg.rot, up_local, axis);
                    const float offdeg =
                        std::acos((std::min)(1.0f, (std::max)(-1.0f, axis[1]))) * 57.29578f;
                    std::snprintf(buf, sizeof buf,
                                  "a post on a floor's deck stands up: %.1f deg off vertical%s",
                                  offdeg, pg.snapped ? "" : " (NOT SNAPPED)");
                    check(pg.snapped && offdeg < 5.0f, buf);
                    if (fid2) g_structures.remove(fid2);
                }
                if (pid) g_structures.remove(pid);
            }
        }

        // --- 13. the ghost is SOLID, not a screen door -------------------------
        // What the player reported: "a stand-in that fades in over time
        // -- the delay is annoying for waiting to see if you got the
        // placement correct". Nothing faded; the ghost was a flat colour
        // behind a 4x4 ordered dither fixed in SCREEN space, so as the
        // aim moved each pixel flipped between the ghost and the ground
        // behind it and only TAA's accumulation made it look like a
        // surface -- which takes frames, and never arrives while you are
        // still moving.
        //
        // The property that fixes it is COVERAGE, and it is measurable
        // in one still: with TAA OFF, is the ghost's own area painted
        // whole? A 45% screen door leaves no 2x2 block of its silhouette
        // fully its own -- the kernel keeps exactly two of any four --
        // so the share of FULL 2x2 blocks separates the two completely,
        // 0 against nearly all, with no threshold to tune.
        std::fprintf(f, "\n13. the ghost is solid, not a screen door\n");
        {
            const engine::build::Placed* tw = nullptr;
            for (const engine::build::Placed& p : g_structures.pieces())
                if (int(p.type) == t_wall) { tw = &p; break; }
            RECT cr0;
            GetClientRect(hwnd, &cr0);
            const float cw = float(cr0.right - cr0.left), ch = float(cr0.bottom - cr0.top);
            if (tw) {
                const float wh2 = g_pieces[t_wall].h;
                // THE SUBJECT IS THE GHOST AND NOTHING ELSE. It stands on
                // open ground a few metres clear of the hut, so nothing
                // joins it, no snap dots are drawn and nothing else
                // differs between the two captures: every changed pixel
                // is the ghost's own area, which is what the share is a
                // share of. (It used to be solved against the hut's wall,
                // where the answer moved the day the join rule did -- a
                // test of the ghost's PAINT should not be a test of where
                // the solver puts it.)
                const float out_local[3] = {0.0f, 0.0f, -2.6f};
                float stand[3];
                engine::build::piece_point(tw->pos, tw->rot, out_local, stand);
                stand[1] = wg.height(stand[0], stand[2]);
                const float back_local[3] = {0.0f, 0.0f, -6.0f};
                float from[3];
                engine::build::piece_point(tw->pos, tw->rot, back_local, from);
                from[1] = wg.height(from[0], from[2]) + 1.6f;
                const float look2[3] = {stand[0] - from[0],
                                        stand[1] + wh2 * 0.5f - from[1],
                                        stand[2] - from[2]};
                const float ll2 = std::sqrt(look2[0] * look2[0] + look2[1] * look2[1] +
                                            look2[2] * look2[2]);
                engine::build::Aim ga;
                ga.type = t_wall;
                ga.station = "workbench";
                ga.mode = engine::build::SnapMode::Snap;
                ga.has_ground = true;
                for (int k = 0; k < 3; ++k) {
                    ga.ground[k] = stand[k];
                    ga.hand[k] = from[k];
                    ga.eye[k] = from[k];
                    ga.dir[k] = look2[k] / ll2;
                }
                const engine::build::Ghost gg = g_placement.solve(ga);
                // Trees, grass and TAA off: the two captures must differ
                // ONLY by the ghost, and TAA is the very thing this is
                // measuring the absence of.
                const bool had_taa = g_renderer.taa();
                const bool had_tr = g_renderer.trees_on();
                const bool had_fo = g_renderer.foliage_on();
                g_renderer.set_taa(false);
                g_renderer.set_trees(false);
                g_renderer.set_foliage(false);
                engine::Camera gc = g_camera;
                gc.x = ga.eye[0]; gc.y = ga.eye[1]; gc.z = ga.eye[2];
                gc.yaw = std::atan2(ga.dir[0], ga.dir[2]);
                gc.pitch = std::asin((std::min)(1.0f, (std::max)(-1.0f, ga.dir[1])));
                engine::ViewConstants gv = {};
                fill_view(gc, cw, ch, 0.0f, gv);
                std::string ge;
                g_renderer.set_ghost(&gg);
                bool shot = g_renderer.capture(gv, "build/build_ghost_on.bmp", ge);
                g_renderer.set_ghost(nullptr);
                shot = g_renderer.capture(gv, "build/build_ghost_off.bmp", ge) && shot;
                g_renderer.set_taa(had_taa);
                g_renderer.set_trees(had_tr);
                g_renderer.set_foliage(had_fo);

                auto slurp = [](const char* p, std::vector<unsigned char>& out) {
                    FILE* b = std::fopen(p, "rb");
                    if (!b) return false;
                    std::fseek(b, 0, SEEK_END);
                    const long n = std::ftell(b);
                    std::fseek(b, 54, SEEK_SET);
                    if (n <= 54) { std::fclose(b); return false; }
                    out.resize(size_t(n - 54));
                    const size_t got = std::fread(out.data(), 1, out.size(), b);
                    std::fclose(b);
                    return got == out.size();
                };
                std::vector<unsigned char> ON, OFF;
                const int W = int(cw), H = int(ch);
                const bool read = shot && slurp("build/build_ghost_on.bmp", ON) &&
                                  slurp("build/build_ghost_off.bmp", OFF) &&
                                  ON.size() == OFF.size() &&
                                  size_t(W) * size_t(H) * 3 == ON.size();
                int changed = 0, full = 0, part = 0;
                if (read) {
                    std::vector<unsigned char> mask(size_t(W) * size_t(H), 0);
                    for (int i = 0; i < W * H; ++i) {
                        const size_t o = size_t(i) * 3;
                        int d = 0;
                        for (int k = 0; k < 3; ++k)
                            d = (std::max)(d, std::abs(int(ON[o + k]) - int(OFF[o + k])));
                        if (d > 16) { mask[size_t(i)] = 1; ++changed; }
                    }
                    for (int y = 0; y + 1 < H; y += 2)
                        for (int x = 0; x + 1 < W; x += 2) {
                            const int n = mask[size_t(y) * W + x] + mask[size_t(y) * W + x + 1] +
                                          mask[size_t(y + 1) * W + x] + mask[size_t(y + 1) * W + x + 1];
                            if (n == 4) ++full;
                            else if (n > 0) ++part;
                        }
                }
                const float share = (full + part) > 0 ? float(full) / float(full + part) : 0.0f;
                std::snprintf(buf, sizeof buf,
                              "with TAA off the ghost paints its whole area: %d pixels, %d of %d "
                              "2x2 blocks full (%.0f%%, a 45%% screen door gives 0)",
                              changed, full, full + part, share * 100.0f);
                // The bound on `changed` only says a ghost was drawn at
                // all, so that `share` is not a ratio of nothing. The
                // share itself is read against a screen door's ZERO and
                // not against 100: the silhouette's own rim is half a
                // block wide all the way round, and the ghost is
                // BLENDED, so where its wood happens to match the ground
                // behind it a pixel does not count as changed.
                check(read && changed > 15000 && share > 0.6f, buf);
            } else {
                check(false, "a wall to aim at");
            }
        }

        // --- 14. a doorway, and standing under a roof --------------------------
        // Both halves of what a player hit: "cannot enter a room with a
        // roof built -- maybe the roof has cube collision over the
        // extents of the entire object and not simply the shape of the
        // geometry -- but also when building a floor with two poles and
        // then two beams across, the player cannot enter the hole made."
        // Two causes, and the guess about the roof was right.
        std::fprintf(f, "\n14. a doorway, and standing under a roof\n");
        {
            std::snprintf(buf, sizeof buf,
                          "the player is %.2f m head to heel, which is the navmesh's own agent "
                          "(%.2f m)", g_physics.character_height(), engine::nav::Agent().height);
            check(std::fabs(g_physics.character_height() - engine::nav::Agent().height) < 0.01f, buf);

            const int t_post3 = g_pieces.find("wood_post_2");
            const int t_beam3 = g_pieces.find("wood_beam_2");
            const int t_roof3 = g_pieces.find("wood_roof_2x2");
            const float ident[4] = {0, 0, 0, 1};

            // A FLOOR, TWO POSTS AND A BEAM ACROSS THEM -- the frame the
            // report describes. The gap is 1.8 m wide and, standing on
            // the floor, 2.0 m under the beam; a 1.80 m player walks
            // through it and the 2.30 m one could not.
            if (t_post3 >= 0 && t_beam3 >= 0) {
                const float dx = site[0] + 14.0f, dz = site[2] + 4.0f;
                const float dy = wg.height(dx, dz);
                const float fp[3] = {dx, dy, dz};
                const float ft = g_pieces[t_floor].thickness;
                const uint32_t fid = g_structures.place(t_floor, fp, ident, g_surv.game_seconds());
                const float pl[3] = {dx - 1.0f, dy + ft, dz};
                const float pr[3] = {dx + 1.0f, dy + ft, dz};
                const uint32_t p1 = g_structures.place(t_post3, pl, ident, g_surv.game_seconds());
                const uint32_t p2 = g_structures.place(t_post3, pr, ident, g_surv.game_seconds());
                const float bp[3] = {dx, dy + ft + g_pieces[t_post3].h, dz};
                const uint32_t bm = g_structures.place(t_beam3, bp, ident, g_surv.game_seconds());
                check(fid && p1 && p2 && bm, "a floor, two posts 2 m apart and a beam across them");
                // Walk at it from -z, straight through the gap. update()
                // takes a WORLD velocity, not forward and strafe.
                g_physics.place_character(dx, dy + 1.0f, dz - 3.2f);
                for (int i = 0; i < 30; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_structures.update(g_feet);
                    frame(0.0f);
                }
                const float from = g_feet[2];
                for (int i = 0; i < 180; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 4.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_structures.update(g_feet);
                    frame(0.0f);
                }
                std::snprintf(buf, sizeof buf,
                              "three seconds at the doorway took them from z %.2f to %.2f "
                              "(the beam is at %.2f): %s", from, g_feet[2], dz,
                              g_feet[2] > dz + 0.6f ? "THROUGH" : "stopped");
                check(g_feet[2] > dz + 0.6f, buf);
                if (bm) g_structures.remove(bm);
                if (p1) g_structures.remove(p1);
                if (p2) g_structures.remove(p2);
                if (fid) g_structures.remove(fid);
            }

            // UNDER A ROOF. Its box is the whole 2 x 2 x 2 m of air it
            // leans over; its MESH is a plate 17 cm thick. Set so the
            // high end clears a standing player easily and the box does
            // not: with the box as the hull they are stopped a capsule's
            // radius short of the eave, with the mesh they walk in.
            if (t_roof3 >= 0) {
                const float rx = site[0] + 14.0f, rz = site[2] + 10.0f;
                const float ry = wg.height(rx, rz) + 1.4f;
                const float rp[3] = {rx, ry, rz};
                const uint32_t rid = g_structures.place(t_roof3, rp, ident, g_surv.game_seconds());
                check(rid != 0, "a roof, its eave 1.4 m up and its ridge 3.4 m");
                g_physics.place_character(rx, wg.height(rx, rz + 3.5f) + 1.0f, rz + 3.5f);
                for (int i = 0; i < 30; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_structures.update(g_feet);
                    frame(0.0f);
                }
                for (int i = 0; i < 180; ++i) {
                    g_physics.update(1.0f / 60.0f, 0.0f, -4.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_structures.update(g_feet);
                    frame(0.0f);
                }
                std::snprintf(buf, sizeof buf,
                              "three seconds under the roof left them at z %.2f (its high edge is "
                              "%.2f, its eave %.2f): %s", g_feet[2], rz + 1.0f, rz - 1.0f,
                              g_feet[2] < rz + 0.4f ? "UNDER IT" : "stopped outside");
                check(g_feet[2] < rz + 0.4f, buf);
                if (rid) g_structures.remove(rid);
            }
            g_placement.forget_facing();
        }

        // --- 15. four 1 m roofs ARE one 2 m roof -------------------------------
        // "Need 1 m 45 degree roofs to be snappable in their centre such
        // that they look identical to the 2 m version when snapped
        // together... we need all our pieces where possible to be
        // snappable such that all buildings share a common METRE level."
        // A 2 x 2 roof is two metres across AND two metres up the slope,
        // so it takes FOUR of the 1 m pieces, two side by side and two
        // stacked -- and stacking had no mate at all (`Eave` joined a
        // wall's head and a floor's rim, never a ridge), so the second
        // row went wherever the solver could satisfy something.
        std::fprintf(f, "\n15. four 1 m roofs are one 2 m roof\n");
        {
            const int t_r1 = g_pieces.find("wood_roof_1x1");
            const int t_r2 = g_pieces.find("wood_roof_2x2");
            const int t_r27 = g_pieces.find("wood_roof_2x2x1");
            check(t_r1 >= 0 && t_r2 >= 0 && t_r27 >= 0, "the three roofs are in the table");
            const float ident[4] = {0, 0, 0, 1};
            // The plate's four corners in the WORLD, for any roof: the
            // piece's own low and high edges, which is what "identical"
            // has to mean.
            auto plate_of = [&](int type, const float pos[3], const float rot[4], float out[4][3]) {
                const engine::build::PieceDef& pd = g_pieces[type];
                const float rise = pd.rise > 0.0f ? pd.rise : pd.h;
                const float c[4][3] = {{-0.5f * pd.w, 0.0f, -0.5f * pd.h},
                                       {0.5f * pd.w, 0.0f, -0.5f * pd.h},
                                       {0.5f * pd.w, rise, 0.5f * pd.h},
                                       {-0.5f * pd.w, rise, 0.5f * pd.h}};
                for (int i = 0; i < 4; ++i) engine::build::piece_point(pos, rot, c[i], out[i]);
            };

            if (t_r1 >= 0 && t_r2 >= 0) {
                const float bx = site[0] - 16.0f, bz = site[2] - 10.0f;
                const float by = wg.height(bx, bz) + 3.0f;
                // ONE 2 x 2, as the thing to match -- WORKED OUT, NOT
                // PLACED. A roof standing in the same space is the
                // nearest box to every aim point the four are built
                // from, so the solver targets IT and the test measures
                // nothing: the first version put the second row two
                // metres up instead of one, because it was snapping to
                // the thing it was supposed to be compared against.
                const float big[3] = {bx, by, bz};
                float want[4][3];
                plate_of(t_r2, big, ident, want);
                // FOUR 1 x 1s, every one of them PLACED BY THE SOLVER
                // from the one before it -- the first free at the 2 x 2's
                // low left corner, then along its eave, then up the slope
                // from each of those. Placing them by arithmetic would
                // prove the arithmetic and not the snapping.
                const float first[3] = {want[0][0] + 0.5f, want[0][1], want[0][2] + 0.5f};
                uint32_t made[4] = {0, 0, 0, 0};
                made[0] = g_structures.place(t_r1, first, ident, g_surv.game_seconds());
                engine::build::Aim ra;
                ra.type = t_r1;
                ra.station = "workbench";
                ra.mode = engine::build::SnapMode::Snap;
                ra.has_ground = true;
                ra.dir[0] = 0.0f; ra.dir[1] = 1.0f; ra.dir[2] = 0.0f;   // at the sky: no ray hit
                // AIM WHERE THE PIECE GOES, not at a socket on the
                // target. That is the whole difference the new snap
                // makes to how a thing is built: there is no edge to
                // nominate and no join to pick, so the player puts the
                // ghost roughly where they want the next plate and it
                // is pulled onto the lattice. Each aim below is one
                // module off the target in the target's own frame, and
                // then deliberately a sloppy 10-15 cm out, so the snap
                // has real work to do rather than being handed the
                // answer.
                //
                // (from, one module along in the target's frame)
                const int from_of[3] = {0, 0, 1};
                const float step_of[3][3] = {{1.0f, 0.0f, 0.0f},    // across, along the eave
                                             {0.0f, 1.0f, 1.0f},    // up the slope
                                             {0.0f, 1.0f, 1.0f}};
                const float slop[3][3] = {{0.15f, 0.10f, -0.20f},
                                          {0.10f, 0.10f, -0.15f},
                                          {-0.12f, 0.10f, -0.15f}};
                const char* what[3] = {"beside the first, along its eave",
                                       "up the slope from the first",
                                       "up the slope from the second"};
                for (int c = 0; c < 3 && made[c < 2 ? 0 : 1]; ++c) {
                    const engine::build::Placed* tq = g_structures.find(made[from_of[c]]);
                    if (!tq) break;
                    const engine::build::PieceDef& td = g_pieces[t_r1];
                    const float rise = td.rise > 0.0f ? td.rise : td.h;
                    const float spot[3] = {step_of[c][0] * td.w + slop[c][0],
                                           step_of[c][1] * rise + slop[c][1],
                                           step_of[c][2] * td.h + slop[c][2]};
                    engine::build::piece_point(tq->pos, tq->rot, spot, ra.ground);
                    for (int k = 0; k < 3; ++k) ra.hand[k] = ra.ground[k];
                    ra.hand[1] += 0.5f;
                    for (int k = 0; k < 3; ++k) ra.eye[k] = ra.hand[k];
                    ra.eye[1] += 10.0f;
                    const engine::build::Ghost rg = g_placement.solve(ra);
                    std::fprintf(f, "   roof %d %-34s %s at (%.3f, %.3f, %.3f)\n", c + 1, what[c],
                                 rg.snapped ? "snapped" : "FREE", rg.pos[0], rg.pos[1], rg.pos[2]);
                    if (!rg.snapped) continue;
                    made[c + 1] = g_structures.place(t_r1, rg.pos, rg.rot, g_surv.game_seconds());
                }
                int up = 0;
                for (int c = 0; c < 4; ++c) if (made[c]) ++up;
                // The four plates' own corners, against the 2 x 2's.
                float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                for (int c = 0; c < 4; ++c) {
                    if (!made[c]) continue;
                    const engine::build::Placed* q = g_structures.find(made[c]);
                    float pl[4][3];
                    plate_of(t_r1, q->pos, q->rot, pl);
                    for (int i = 0; i < 4; ++i)
                        for (int k = 0; k < 3; ++k) {
                            lo[k] = (std::min)(lo[k], pl[i][k]);
                            hi[k] = (std::max)(hi[k], pl[i][k]);
                        }
                }
                float wlo[3] = {1e30f, 1e30f, 1e30f}, whi[3] = {-1e30f, -1e30f, -1e30f};
                for (int i = 0; i < 4; ++i)
                    for (int k = 0; k < 3; ++k) {
                        wlo[k] = (std::min)(wlo[k], want[i][k]);
                        whi[k] = (std::max)(whi[k], want[i][k]);
                    }
                float off = 0.0f;
                for (int k = 0; k < 3; ++k) {
                    off = (std::max)(off, std::fabs(lo[k] - wlo[k]));
                    off = (std::max)(off, std::fabs(hi[k] - whi[k]));
                }
                std::fprintf(f, "   the four cover (%.3f %.3f %.3f)..(%.3f %.3f %.3f);"
                                " the 2x2 covers (%.3f %.3f %.3f)..(%.3f %.3f %.3f)\n",
                             lo[0], lo[1], lo[2], hi[0], hi[1], hi[2],
                             wlo[0], wlo[1], wlo[2], whi[0], whi[1], whi[2]);
                std::snprintf(buf, sizeof buf,
                              "%d of 4 went up, and their plates cover the 2x2's to %.0f mm",
                              up, off * 1000.0f);
                check(up == 4 && off < 0.002f, buf);
                for (int c = 0; c < 4; ++c) if (made[c]) g_structures.remove(made[c]);
            }

            // A GABLE IS THE WHEEL, not a key of its own. Two slopes
            // meeting at one ridge is the join a pose solver will never
            // choose -- it is the one plate turned half round, and the
            // rule that keeps a run facing one way prefers the pose that
            // is NOT turned -- which is the whole reason R existed. With
            // snapping reduced to a translation there is no pose to
            // prefer: turn the piece half round with the wheel and put
            // it where the second slope goes. Both halves below land on
            // the same ridge to the millimetre, and the only difference
            // between them is eight notches and where the player points.
            if (t_r1 >= 0) {
                const float cx2 = site[0] - 34.0f, cz2 = site[2] - 10.0f;
                const float cy2 = wg.height(cx2, cz2) + 3.0f;
                const float cp[3] = {cx2, cy2, cz2};
                const uint32_t c1 = g_structures.place(t_r1, cp, ident, g_surv.game_seconds());
                const engine::build::PieceDef& cd2 = g_pieces[t_r1];
                const float crise = cd2.rise > 0.0f ? cd2.rise : cd2.h;
                float base4[4][3];
                plate_of(t_r1, cp, ident, base4);
                g_placement.forget_facing();
                engine::build::Aim ca;
                ca.type = t_r1;
                ca.station = "workbench";
                ca.mode = engine::build::SnapMode::Snap;
                ca.has_ground = true;
                ca.dir[0] = 0.0f; ca.dir[1] = 1.0f; ca.dir[2] = 0.0f;
                // Carrying on: unturned, aimed at the ridge itself. The
                // gable: half round, aimed at the far side and lower,
                // which is where the second slope is going to lie.
                const float spot[2][3] = {{0.0f, crise, 0.5f * cd2.h},
                                          {0.0f, 0.3f, 0.5f * cd2.h + 0.6f * cd2.h}};
                const int turns[2] = {0, 8};
                float carry = 99.0f, gable = 99.0f;
                float moved[2] = {0.0f, 0.0f};
                for (int step2 = 0; step2 < 2 && c1; ++step2) {
                    ca.turn = turns[step2];
                    engine::build::piece_point(cp, ident, spot[step2], ca.ground);
                    for (int k = 0; k < 3; ++k) { ca.hand[k] = ca.ground[k]; ca.eye[k] = ca.ground[k]; }
                    ca.hand[1] += 0.5f;
                    ca.eye[1] += 10.0f;
                    const engine::build::Ghost cg = g_placement.solve(ca);
                    float pl[4][3];
                    plate_of(t_r1, cg.pos, cg.rot, pl);
                    // CARRYING ON is the ghost's LOW edge on the
                    // target's high one; a GABLE is its HIGH edge there,
                    // with the plate leaning the other way.
                    float lo = 0.0f, hi = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        lo = (std::max)(lo, std::fabs(pl[0][k] - base4[3][k]));
                        lo = (std::max)(lo, std::fabs(pl[1][k] - base4[2][k]));
                        hi = (std::max)(hi, std::fabs(pl[2][k] - base4[3][k]));
                        hi = (std::max)(hi, std::fabs(pl[3][k] - base4[2][k]));
                    }
                    moved[step2] = cg.joint_d;
                    if (step2) gable = hi; else carry = lo;
                    std::fprintf(f, "   at the ridge, %d notches: %s, %s, moving %.3f m\n",
                                 turns[step2], step2 ? "the GABLE" : "the slope CARRIES ON",
                                 cg.snapped ? "joined" : "FREE", cg.joint_d);
                }
                ca.turn = 0;
                std::snprintf(buf, sizeof buf,
                              "unturned the slope carries on (%.0f mm, from %.2f m away); half "
                              "round is a gable (%.0f mm, from %.2f m)", carry * 1000.0f, moved[0],
                              gable * 1000.0f, moved[1]);
                check(carry < 0.002f && gable < 0.002f, buf);
                if (c1) g_structures.remove(c1);
            }

            // A 1 m ROOF ALONG A 2 m ONE'S SIDE, which is where sliding
            // a smaller piece along a bigger one meets a SLOPING edge.
            // Two numbers were wrong and both only show when the sizes
            // differ (equal pieces have one slot and land on it either
            // way): the side's tangent ran horizontally, so a step along
            // it moved the ghost sideways at a constant height and took
            // it half a metre off the plate; and its span came from the
            // piece's BOX, whose extent along the slope is the plate's
            // length plus a share of the thickness -- 6 cm a step, and
            // it compounds.
            if (t_r1 >= 0 && t_r2 >= 0) {
                const float px = site[0] - 30.0f, pz = site[2] - 16.0f;
                const float py = wg.height(px, pz) + 3.0f;
                const float pp[3] = {px, py, pz};
                const uint32_t pid = g_structures.place(t_r2, pp, ident, g_surv.game_seconds());
                float big4[4][3];
                plate_of(t_r2, pp, ident, big4);
                // Its +x edge, as a line: corner 1 (low) to corner 2 (high).
                float ed[3];
                for (int k = 0; k < 3; ++k) ed[k] = big4[2][k] - big4[1][k];
                const float el = std::sqrt(ed[0] * ed[0] + ed[1] * ed[1] + ed[2] * ed[2]);
                for (int k = 0; k < 3; ++k) ed[k] /= el;
                auto off_line = [&](const float q[3]) {
                    float v[3];
                    for (int k = 0; k < 3; ++k) v[k] = q[k] - big4[1][k];
                    const float t3 = v[0] * ed[0] + v[1] * ed[1] + v[2] * ed[2];
                    float d = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        const float e2 = v[k] - ed[k] * t3;
                        d += e2 * e2;
                    }
                    return std::sqrt(d);
                };
                engine::build::Aim pa2;
                pa2.type = t_r1;
                pa2.station = "workbench";
                pa2.mode = engine::build::SnapMode::Snap;
                pa2.has_ground = true;
                pa2.dir[0] = 0.0f; pa2.dir[1] = 1.0f; pa2.dir[2] = 0.0f;
                const engine::build::PieceDef& bd2 = g_pieces[t_r2];
                const float brise = bd2.rise > 0.0f ? bd2.rise : bd2.h;
                float worst = 0.0f, apart = 0.0f;
                float seen[2][3] = {};
                for (int c = 0; c < 2; ++c) {
                    // Where a 1 m plate goes against the 2 m one's +x
                    // side: half its own width outboard, and one module
                    // up the slope for the second -- aimed a sloppy
                    // 10 cm off each time.
                    const engine::build::PieceDef& sd1 = g_pieces[t_r1];
                    const float srise = sd1.rise > 0.0f ? sd1.rise : sd1.h;
                    const float spot[3] = {0.5f * bd2.w + 0.5f * sd1.w + 0.10f,
                                           (c ? srise : 0.0f) + 0.08f,
                                           -0.5f * sd1.h + (c ? sd1.h : 0.0f) - 0.12f};
                    engine::build::piece_point(pp, ident, spot, pa2.ground);
                    for (int k = 0; k < 3; ++k) { pa2.hand[k] = pa2.ground[k]; pa2.eye[k] = pa2.ground[k]; }
                    pa2.hand[1] += 0.5f;
                    pa2.eye[1] += 10.0f;
                    const engine::build::Ghost pg = g_placement.solve(pa2);
                    float pl[4][3];
                    plate_of(t_r1, pg.pos, pg.rot, pl);
                    // Its -x edge is corners 0 (low) and 3 (high): both
                    // must lie ON the 2 x 2's +x edge.
                    worst = (std::max)(worst, (std::max)(off_line(pl[0]), off_line(pl[3])));
                    for (int k = 0; k < 3; ++k) seen[c][k] = pg.pos[k];
                    std::fprintf(f, "   a 1 m roof on the 2 m one's %s side: %s at (%.3f, %.3f, %.3f), "
                                    "%.0f mm off its edge\n", c ? "upper" : "lower",
                                 pg.snapped ? "snapped" : "FREE", pg.pos[0], pg.pos[1], pg.pos[2],
                                 (std::max)(off_line(pl[0]), off_line(pl[3])) * 1000.0f);
                }
                for (int k = 0; k < 3; ++k) {
                    const float dd = seen[1][k] - seen[0][k];
                    apart += dd * dd;
                }
                apart = std::sqrt(apart);
                // One module of the GHOST along the slope: sqrt(2) for a
                // 1 x 1 at 45 degrees, not 1 m and not 1.06.
                std::snprintf(buf, sizeof buf,
                              "the two slots are on the plate to %.0f mm and %.3f m apart "
                              "(one 1 m roof up the slope is %.3f m)",
                              worst * 1000.0f, apart, std::sqrt(2.0f));
                check(worst < 0.002f && std::fabs(apart - std::sqrt(2.0f)) < 0.002f, buf);
                if (pid) g_structures.remove(pid);
            }

            // A ROOF ON A WALL, AND THE GABLE THAT MAKES. A roof rests
            // on things by its FOOT, under the eave -- `Eave` used to do
            // that job too and could not, because its normal faces along
            // the slope and bringing that nose to nose with a head, which
            // faces UP, tipped the whole roof onto its back. Nobody had
            // ever snapped a roof to a wall, so it had never been seen.
            //
            // And two slopes, each on ITS OWN WALL of a two-metre room,
            // meet at the ridge by construction -- which is how a gable
            // is built here, since the pair language cannot say "nose to
            // nose at the ridge" (gaps.md, and piece_table.h's note).
            const int t_p12 = g_pieces.find("wood_panel_1x2");
            // A ONE-METRE wall, so the roof is the same width as what it
            // stands on and centres: a 1 m roof on a 2 m wall picks one
            // of its two quadrants, correctly, and the first version of
            // this check read that metre as a failure.
            if (t_r1 >= 0 && t_p12 >= 0) {
                const float gx = site[0] - 26.0f, gz = site[2] - 10.0f;
                const float gy = wg.height(gx, gz);
                const float half[4] = {0, 1, 0, 0};     // a half turn about y
                const float wa[3] = {gx, gy, gz - 1.0f};
                const float wb[3] = {gx, gy, gz + 1.0f};
                const uint32_t w1 = g_structures.place(t_p12, wa, ident, g_surv.game_seconds());
                const uint32_t w2 = g_structures.place(t_p12, wb, half, g_surv.game_seconds());
                const engine::build::PieceDef& wd2 = g_pieces[t_p12];
                engine::build::Aim ga;
                ga.type = t_r1;
                ga.station = "workbench";
                ga.mode = engine::build::SnapMode::Snap;
                ga.has_ground = true;
                ga.dir[0] = 0.0f; ga.dir[1] = 1.0f; ga.dir[2] = 0.0f;
                uint32_t rr[2] = {0, 0};
                float tipped = 0.0f;
                for (int c = 0; c < 2 && w1 && w2; ++c) {
                    // THE SECOND SLOPE IS TURNED HALF ROUND, by the
                    // wheel: the two walls face each other, so the two
                    // roofs must too, and nothing but the player's own
                    // turn can say so now.
                    ga.turn = c ? 8 : 0;
                    const engine::build::Placed* tq = g_structures.find(c ? w2 : w1);
                    const float spot[3] = {0.0f, wd2.h, 0.0f};    // the middle of its head
                    engine::build::piece_point(tq->pos, tq->rot, spot, ga.ground);
                    for (int k = 0; k < 3; ++k) { ga.hand[k] = ga.ground[k]; ga.eye[k] = ga.ground[k]; }
                    ga.hand[1] += 0.5f;
                    ga.eye[1] += 10.0f;
                    const engine::build::Ghost gg2 = g_placement.solve(ga);
                    const float up_l[3] = {0.0f, 1.0f, 0.0f};
                    float up_w[3];
                    engine::build::piece_dir(gg2.rot, up_l, up_w);
                    tipped = (std::max)(tipped, 1.0f - up_w[1]);
                    std::fprintf(f, "   a roof on wall %d: %s, its own up is (%.2f, %.2f, %.2f)\n",
                                 c, gg2.snapped ? "snapped" : "FREE", up_w[0], up_w[1], up_w[2]);
                    if (gg2.snapped) rr[c] = g_structures.place(t_r1, gg2.pos, gg2.rot,
                                                                g_surv.game_seconds());
                }
                float ridge_gap = 99.0f;
                if (rr[0] && rr[1]) {
                    float p0[4][3], p1[4][3];
                    const engine::build::Placed* q0 = g_structures.find(rr[0]);
                    const engine::build::Placed* q1 = g_structures.find(rr[1]);
                    plate_of(t_r1, q0->pos, q0->rot, p0);
                    plate_of(t_r1, q1->pos, q1->rot, p1);
                    float a2 = 0.0f, b2 = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        a2 = (std::max)(a2, std::fabs(p0[2][k] - p1[3][k]));
                        b2 = (std::max)(b2, std::fabs(p0[3][k] - p1[2][k]));
                    }
                    ridge_gap = (std::max)(a2, b2);
                }
                std::snprintf(buf, sizeof buf,
                              "a roof stands upright on a wall's head (%.1f deg off) and two of them, "
                              "one per wall, meet at the ridge to %.0f mm",
                              std::acos((std::min)(1.0f, 1.0f - tipped)) * 57.29578f,
                              ridge_gap * 1000.0f);
                check(tipped < 0.01f && ridge_gap < 0.002f, buf);
                for (int c = 0; c < 2; ++c) if (rr[c]) g_structures.remove(rr[c]);
                if (w1) g_structures.remove(w1);
                if (w2) g_structures.remove(w2);
            }


            // THE PITCH IS A PARAMETER. Two shallow roofs side by side
            // meet exactly, and their plate is 26.6 degrees, not 45.
            if (t_r27 >= 0) {
                const float sx = site[0] - 16.0f, sz = site[2] - 16.0f;
                const float sy = wg.height(sx, sz) + 3.0f;
                const float sp[3] = {sx, sy, sz};
                const uint32_t s1 = g_structures.place(t_r27, sp, ident, g_surv.game_seconds());
                const engine::build::PieceDef& sd = g_pieces[t_r27];
                const float pitch = std::atan2(sd.rise, sd.h) * 57.29578f;
                engine::build::Aim sa;
                sa.type = t_r27;
                sa.station = "workbench";
                sa.mode = engine::build::SnapMode::Snap;
                sa.has_ground = true;
                sa.dir[0] = 0.0f; sa.dir[1] = 1.0f; sa.dir[2] = 0.0f;
                // One whole module across, aimed a sloppy 10 cm off.
                const float spot[3] = {sd.w + 0.10f, 0.08f, -0.12f};
                engine::build::piece_point(sp, ident, spot, sa.ground);
                for (int k = 0; k < 3; ++k) { sa.hand[k] = sa.ground[k]; sa.eye[k] = sa.ground[k]; }
                sa.hand[1] += 0.5f;
                sa.eye[1] += 10.0f;
                const engine::build::Ghost sg = g_placement.solve(sa);
                uint32_t s2 = 0;
                float seam = 99.0f;
                if (sg.snapped) {
                    s2 = g_structures.place(t_r27, sg.pos, sg.rot, g_surv.game_seconds());
                    float a4[4][3], b4[4][3];
                    plate_of(t_r27, sp, ident, a4);
                    plate_of(t_r27, sg.pos, sg.rot, b4);
                    // The first's +x edge is corners 1 and 2; the second's
                    // -x edge is corners 0 and 3. They must be the same line.
                    float d1 = 0.0f, d2 = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        d1 = (std::max)(d1, std::fabs(a4[1][k] - b4[0][k]));
                        d2 = (std::max)(d2, std::fabs(a4[2][k] - b4[3][k]));
                    }
                    seam = (std::max)(d1, d2);
                }
                std::snprintf(buf, sizeof buf,
                              "a %.1f degree roof: two side by side share their edge to %.0f mm",
                              pitch, seam * 1000.0f);
                check(sg.snapped && seam < 0.002f && pitch > 26.0f && pitch < 27.0f, buf);
                if (s2) g_structures.remove(s2);
                if (s1) g_structures.remove(s1);
            }
            g_placement.forget_facing();
        }

        // --- 16. a floor can rest on things ------------------------------------
        // "I can't attach a floor to the top of a roof piece -- is this
        // by design or an oversight?" An oversight, and a wider one
        // than it looks: a floor had NO socket on its underside at all,
        // so it could rest on nothing -- not a wall's head, not a beam,
        // not a post -- and the only join it had was rim to rim, which
        // lays floors side by side on one level. There was no second
        // storey either; nobody had tried.
        std::fprintf(f, "\n16. a floor can rest on things\n");
        {
            const int t_f1 = g_pieces.find("wood_floor_1x1");
            const int t_p12b = g_pieces.find("wood_panel_1x2");
            const int t_beam4 = g_pieces.find("wood_beam_2");
            const int t_r1b = g_pieces.find("wood_roof_1x1");
            const float ident[4] = {0, 0, 0, 1};
            // (what to stand it on, where its own top is, what to call it)
            struct Case { int type; const char* what; float top_local[3]; bool level_top; };
            // The beam is aimed at half a module off its line, because
            // a 1 m floor's points are its four CORNERS and it has no
            // middle to offer: it lands with a corner on the beam, not
            // astride it, and aiming at the beam's own centre asks it to
            // reach half its diagonal.
            const Case cases[3] = {
                {t_p12b, "a wall's head", {0.0f, 2.0f, 0.0f}, true},
                {t_beam4, "a beam's line", {0.5f, 0.2f, 0.5f}, true},
                {t_r1b, "a roof's ridge", {0.0f, 1.0f, 0.5f}, false},
            };
            for (int c = 0; c < 3; ++c) {
                if (t_f1 < 0 || cases[c].type < 0) { check(false, "the pieces are in the table"); continue; }
                const float ox = site[0] - 20.0f + float(c) * 6.0f, oz = site[2] - 22.0f;
                const float oy = wg.height(ox, oz);
                const float op[3] = {ox, oy, oz};
                const uint32_t sid = g_structures.place(cases[c].type, op, ident,
                                                        g_surv.game_seconds());
                engine::build::Aim fa2;
                fa2.type = t_f1;
                fa2.station = "workbench";
                fa2.mode = engine::build::SnapMode::Snap;
                fa2.has_ground = true;
                fa2.dir[0] = 0.0f; fa2.dir[1] = 1.0f; fa2.dir[2] = 0.0f;
                engine::build::piece_point(op, ident, cases[c].top_local, fa2.ground);
                for (int k = 0; k < 3; ++k) { fa2.hand[k] = fa2.ground[k]; fa2.eye[k] = fa2.ground[k]; }
                fa2.hand[1] += 0.5f;
                fa2.eye[1] += 10.0f;
                const engine::build::Ghost fg2 = g_placement.solve(fa2);
                // LEVEL, and its underside where the thing's top is.
                const float up_l[3] = {0.0f, 1.0f, 0.0f};
                float up_w[3];
                engine::build::piece_dir(fg2.rot, up_l, up_w);
                const float tilt = std::acos((std::min)(1.0f, (std::max)(-1.0f, up_w[1]))) * 57.29578f;
                // THE FLOOR'S OWN PLANE LANDS ON THE JOIN, which is what
                // resting on something means now: the slab has no build
                // thickness, so its mid-thickness plane is the thing
                // being joined and its visible underside is half a slab
                // below that. The gap is reported because it is what the
                // eye sees, and it is NOT what is asserted -- asserting
                // it would be asserting that pieces do not interpenetrate,
                // which is the rule this layer gave up on purpose.
                const float plane = fg2.pos[1] + 0.5f * g_pieces[t_f1].thickness;
                const float dp = plane - fg2.joint_p[1];
                const float gap = fg2.pos[1] - (op[1] + cases[c].top_local[1]);
                std::snprintf(buf, sizeof buf,
                              "a floor on %s: %s, %.1f deg off level, its own plane %.0f mm from "
                              "the join (its underside sits %.0f mm into the top)",
                              cases[c].what, fg2.snapped ? "snapped" : "FREE", tilt,
                              dp * 1000.0f, -gap * 1000.0f);
                check(fg2.snapped && tilt < 0.5f && std::fabs(dp) < 0.002f, buf);
                if (sid) g_structures.remove(sid);
            }
            g_placement.forget_facing();

            // THE GRAPH A STRUCTURAL RULE WILL READ, which is recorded
            // from the first commit so that adding the rule is not a
            // save migration (ADR-009 decision 11) -- and a third of
            // which was a constant. `grounded` was hard-coded false
            // with a comment saying the caller would set it, and no
            // caller could; the only setter was the save's own loader,
            // so every structure ever written recorded every piece as
            // ungrounded. That is worse than missing: the saves would
            // have been WRONG when the rule finally read them.
            //
            // This asserts the graph and nothing about integrity: one
            // piece on the ground, one on top of it, their contacts,
            // and both through a save.
            if (t_p12b >= 0) {
                const float gx2 = site[0] - 20.0f, gz2 = site[2] - 28.0f;
                const float gy2 = wg.height(gx2, gz2);
                const float lo_p[3] = {gx2, gy2, gz2};
                const float ident2[4] = {0, 0, 0, 1};
                const uint32_t low = g_structures.place(t_p12b, lo_p, ident2,
                                                        g_surv.game_seconds(), true);
                const float hi_p[3] = {gx2, gy2 + g_pieces[t_p12b].h, gz2};
                const uint32_t high = g_structures.place(t_p12b, hi_p, ident2,
                                                         g_surv.game_seconds(), false);
                const engine::build::Placed* a3 = g_structures.find(low);
                const engine::build::Placed* b3 = g_structures.find(high);
                bool joined = false;
                if (b3) for (uint32_t c : b3->contacts) if (c == low) joined = true;
                std::snprintf(buf, sizeof buf,
                              "the graph: the lower piece is grounded (%d) and the upper is not "
                              "(%d), and the upper records the lower as a contact (%d)",
                              a3 && a3->grounded, b3 && !b3->grounded, int(joined));
                check(a3 && a3->grounded && b3 && !b3->grounded && joined, buf);
                std::string ge2;
                const bool wrote = g_structures.save("build/build_graph.bin", wg.field_id(), ge2);
                engine::build::Structures back2;
                back2.init(&g_pieces, nullptr);
                bool mis2 = false;
                const bool read2 = wrote && back2.load("build/build_graph.bin", wg.field_id(),
                                                       ge2, mis2);
                // Against the LIVE set, not a number: the save holds
                // every piece the earlier sections left standing, so a
                // count of its own proves nothing.
                int kept = 0, want = 0;
                for (const engine::build::Placed& q : g_structures.pieces()) if (q.grounded) ++want;
                if (read2) for (const engine::build::Placed& q : back2.pieces()) if (q.grounded) ++kept;
                std::snprintf(buf, sizeof buf,
                              "... and it survives a save: %d of %zu come back grounded, against "
                              "%d of %zu live", kept, read2 ? back2.pieces().size() : size_t(0),
                              want, g_structures.pieces().size());
                check(read2 && want > 0 && kept == want &&
                          back2.pieces().size() == g_structures.pieces().size(), buf);
                if (high) g_structures.remove(high);
                if (low) g_structures.remove(low);
            }
        }

        // --- 17. no cap truncates the lattice ----------------------------------
        // The join list and its cap are gone with the solver that built
        // them, but the lesson they taught is not: this layer has two
        // fixed-size arrays left and BOTH TRUNCATE IN SILENCE. The
        // solver transforms at most `kMaxPts` of a ghost's points, so a
        // piece over that would be snappable by only part of itself; the
        // ghost shows at most `kMaxMarks` dots, so past that the player
        // stops being shown joins that still work.
        //
        // Counted out of the TABLE rather than asserted at one site,
        // because what goes over a cap next is the next row anyone adds
        // to pieces.json -- the floor's underside is what went over the
        // old one, the day it was added, at a site no test aimed at.
        std::fprintf(f, "\n17. no cap truncates the lattice\n");
        {
            int worst = 0;
            std::string ww;
            for (int t = 0; t < g_pieces.size(); ++t) {
                const int n = int(g_pieces[t].snaps.size());
                if (n > worst) { worst = n; ww = g_pieces[t].id; }
            }
            std::snprintf(buf, sizeof buf,
                          "the fullest skeleton is %d points (%s), against the solver's %d",
                          worst, ww.c_str(), 256);
            check(worst <= 256, buf);
            // How many points a ghost can be shown at once: every piece
            // within the mark radius of it contributes its whole
            // skeleton, and the pieces that crowd together most are the
            // 1 m ones, which is four points each.
            std::snprintf(buf, sizeof buf,
                          "the ghost draws at most %d of them, which is %d of the fullest pieces",
                          engine::build::Ghost::kMaxMarks,
                          worst > 0 ? engine::build::Ghost::kMaxMarks / worst : 0);
            check(engine::build::Ghost::kMaxMarks >= 4 * worst, buf);
        }

        // --- 18. voxelisation: what the rest of the engine is told -------------
        // ADR-009 decision 8. `solid_cell` was DECLARED, IMPLEMENTED AND
        // CALLED BY NOTHING for the whole of phase 2, which in this layer
        // has meant wrong three times out of three (the roof's sockets,
        // the floor's underside, the join cap). It is the one thing every
        // phase 3 consumer rests on, so it is measured before any of them
        // is wired to it.
        //
        // The lattice is the CONSUMERS': the near field's fill and the
        // sky-access flood both evaluate the field AT integer metres, so
        // a point stands for the cell CENTRED on it.
        //
        // EVERY SUBJECT HERE IS ITS OWN, a few hundred metres from the
        // hut and ON THE LATTICE. The first version measured the hut that
        // sections 2-17 had been building against, and its nine interior
        // points all came out solid -- correctly: by section 18 a dozen
        // test walls from the snapping sections are standing in it.
        std::fprintf(f, "\n18. voxelisation for the near field, the flood and the navmesh\n");
        {
            const int t_panel = g_pieces.find("wood_panel_1x1");
            const int t_beam = g_pieces.find("wood_beam_2");
            check(t_panel >= 0 && t_beam >= 0, "the 1 m panel and the 2 m beam exist");
            const float ox = std::floor(hx) + 200.0f, oz = std::floor(hz) + 200.0f;
            const float oy = std::floor(hy);
            if (t_panel >= 0 && t_beam >= 0) {
                // (a) THE NAMED TRAP: a 12 cm panel, square on and turned.
                // A centre-inside-the-hull test marks nothing at all here
                // -- the panel is thinner than the lattice and the points
                // fall either side of it.
                for (int turn = 0; turn < 2; ++turn) {
                    float q[4];
                    yaw_q(turn ? 45.0f : 0.0f, q);
                    const float p[3] = {ox + 0.5f, oy, oz + 0.5f};
                    const uint32_t id = g_structures.place(t_panel, p, q, 0.0);
                    int n = 0;
                    for (int z = -3; z <= 3; ++z)
                        for (int x = -3; x <= 3; ++x)
                            if (g_structures.solid_cell(int(ox) + x, int(oy), int(oz) + z)) ++n;
                    std::snprintf(buf, sizeof buf,
                                  "a 12 cm panel turned %2d deg voxelises as %d solid cells, not 0",
                                  turn ? 45 : 0, n);
                    check(n > 0, buf);
                    g_structures.remove(id);
                }

                // (b) THE ORIENTED BOX, not the world bound of it. The
                // shipped rule bounded the turned box on the WORLD axes
                // and inflated those, which is the same thing for an
                // axis-aligned piece and nothing like it for a turned
                // one. A 2 m beam at 45 degrees bounds a SQUARE in plan,
                // so the marked region comes out as wide as it is long;
                // the oriented box marks a BAR. That is the difference,
                // said as a number: how far the solid cells reach along
                // the beam against how far across it.
                {
                    float q[4];
                    yaw_q(45.0f, q);
                    const float p[3] = {ox, oy, oz};
                    const uint32_t id = g_structures.place(t_beam, p, q, 0.0);
                    float a[3], b[3];
                    const float la[3] = {-1.0f, 0.0f, 0.0f}, lb[3] = {1.0f, 0.0f, 0.0f};
                    engine::build::piece_point(p, q, la, a);
                    engine::build::piece_point(p, q, lb, b);
                    float ux = b[0] - a[0], uz = b[2] - a[2];
                    const float ul = std::sqrt(ux * ux + uz * uz);
                    ux /= ul; uz /= ul;
                    float along = 0.0f, across = 0.0f;
                    int n = 0;
                    for (int z = -3; z <= 3; ++z)
                        for (int x = -3; x <= 3; ++x) {
                            if (!g_structures.solid_cell(int(ox) + x, int(oy), int(oz) + z)) continue;
                            ++n;
                            const float dx = float(int(ox) + x) - p[0], dz = float(int(oz) + z) - p[2];
                            along = (std::max)(along, std::fabs(dx * ux + dz * uz));
                            across = (std::max)(across, std::fabs(dx * uz - dz * ux));
                        }
                    std::snprintf(buf, sizeof buf,
                                  "a 2 m beam at 45 deg: %d solid cells, reaching %.2f m along it and "
                                  "%.2f m across -- a bar, not a square",
                                  n, along, across);
                    // The beam is +-1 m along and, inflated, +-0.5 m
                    // across; a lattice point's own cell adds half a metre
                    // either way. So along reaches ~1.5 and across ~1.0,
                    // and the world bound would make both ~1.06.
                    check(n > 0 && along >= 1.4f && across <= 1.05f, buf);
                    g_structures.remove(id);
                }

                // (c) A HUT ON THE LATTICE: its walls solid and its inside
                // AIR. That is the shape every consumer needs -- a wall
                // the navmesh can stamp and a room the near field can
                // leave dark -- and it is what the inflation has to not
                // destroy: a wall inflated to exactly a cell shares its
                // faces with the cells either side, so the overlap test
                // is strict or a 4 m hut loses two of its three columns
                // of interior air.
                std::vector<uint32_t> hut;
                if (t_floor >= 0 && t_wall >= 0 && t_roof >= 0) {
                    float q0[4];
                    yaw_q(0.0f, q0);
                    for (int i = 0; i < 4; ++i) {
                        const float p[3] = {ox + ((i & 1) ? 1.0f : -1.0f), oy,
                                            oz + ((i & 2) ? 1.0f : -1.0f)};
                        hut.push_back(g_structures.place(t_floor, p, q0, 0.0));
                    }
                    for (int side = 0; side < 4; ++side)
                        for (int half = 0; half < 2; ++half) {
                            if (side == 0 && half == 0) continue;     // the doorway
                            const float al = half ? 1.0f : -1.0f;
                            float p[3], q[4];
                            if (side == 0) { p[0] = ox + al; p[2] = oz - 2.0f; yaw_q(0.0f, q); }
                            else if (side == 1) { p[0] = ox + al; p[2] = oz + 2.0f; yaw_q(0.0f, q); }
                            else if (side == 2) { p[0] = ox - 2.0f; p[2] = oz + al; yaw_q(90.0f, q); }
                            else { p[0] = ox + 2.0f; p[2] = oz + al; yaw_q(90.0f, q); }
                            p[1] = oy + 0.12f;
                            hut.push_back(g_structures.place(t_wall, p, q, 0.0));
                        }
                    for (int r = 0; r < 2; ++r) {
                        float p[3], q[4];
                        yaw_q(r ? 180.0f : 0.0f, q);
                        p[0] = ox;
                        p[1] = oy + 2.12f;
                        p[2] = oz + (r ? 1.0f : -1.0f);
                        hut.push_back(g_structures.place(t_roof, p, q, 0.0));
                    }
                }
                const int fy = int(oy) + 1;      // a metre over the floor
                {
                    int wall = 0, inside = 0;
                    const int wo[4][2] = {{0, -2}, {0, 2}, {-2, 0}, {2, 0}};
                    for (int d = 0; d < 4; ++d)
                        if (g_structures.solid_cell(int(ox) + wo[d][0], fy, int(oz) + wo[d][1])) ++wall;
                    for (int z = -1; z <= 1; ++z)
                        for (int x = -1; x <= 1; ++x)
                            if (!g_structures.solid_cell(int(ox) + x, fy, int(oz) + z)) ++inside;
                    std::snprintf(buf, sizeof buf,
                                  "a 4 m hut, a metre over its floor: %d of its 4 wall lines solid, %d "
                                  "of its 9 inside points air",
                                  wall, inside);
                    check(wall == 4 && inside == 9, buf);
                }

                // (d) THE SAME ANSWER IN A BLOCK as one cell at a time.
                // The near field's fill asks 512 points of every 8 m block
                // it scrolls in, and a batch that disagreed with the
                // single would be a bug invisible from either side.
                {
                    const int v0[3] = {int(ox) - 4, int(oy) - 1, int(oz) - 4};
                    const int n[3] = {8, 8, 8};
                    std::vector<uint8_t> mask(512, 0);
                    g_structures.solid_block(v0, n, mask.data());
                    int solid = 0, differ = 0;
                    for (int z = 0; z < 8; ++z)
                        for (int y = 0; y < 8; ++y)
                            for (int x = 0; x < 8; ++x) {
                                const uint8_t m = mask[size_t((z * 8 + y) * 8 + x)];
                                if (m) ++solid;
                                if ((m != 0) !=
                                    g_structures.solid_cell(v0[0] + x, v0[1] + y, v0[2] + z))
                                    ++differ;
                            }
                    std::snprintf(buf, sizeof buf,
                                  "an 8 m block of it: %d of 512 points solid, %d disagree with the "
                                  "single-cell answer",
                                  solid, differ);
                    check(differ == 0 && solid > 0, buf);
                }

                // (e) THE COLUMN TOPS the flood's `open_above` needs: air
                // over the terrain is open sky BY CONSTRUCTION, and a roof
                // is what makes that false.
                {
                    std::vector<float> tops(64, 0.0f);
                    const int x0 = int(std::floor(ox / 8.0f)) * 8, z0 = int(std::floor(oz / 8.0f)) * 8;
                    g_structures.column_tops(x0, z0, 8, tops.data());
                    float best = -1e30f;
                    int covered = 0;
                    for (float v : tops)
                        if (v > -1e29f) { ++covered; best = (std::max)(best, v); }
                    // The hut's own middle column: under the ridge, so its
                    // top is the roof and not the floor. (The block need
                    // not hold the whole hut -- a 4 m hut straddles the 8 m
                    // grid as often as not -- so the count is a reading and
                    // the middle column is the check.)
                    const float mid = tops[size_t(int(oz) - z0) * 8 + size_t(int(ox) - x0)];
                    std::snprintf(buf, sizeof buf,
                                  "%d of that block's 64 columns have something built over them; its "
                                  "middle column's top is %.2f m, the ridge is at %.2f",
                                  covered, mid, oy + 4.12f);
                    check(covered > 0 && mid > oy + 3.5f && best > oy + 3.5f, buf);
                }

                // (f) THE HULLS the navmesh rasterises: the drawn mesh, in
                // the world. A box stamped as a solid prism would fill the
                // air under a roof, so the worker gets triangles.
                {
                    const float lo[3] = {ox - 4.0f, oy - 1.0f, oz - 4.0f};
                    const float hi[3] = {ox + 4.0f, oy + 7.0f, oz + 4.0f};
                    std::vector<float> hv;
                    std::vector<int> ht;
                    g_structures.hull_triangles(lo, hi, hv, ht);
                    bool near_it = !hv.empty();
                    for (size_t i = 0; i + 2 < hv.size(); i += 3)
                        if (hv[i] < lo[0] - 8.0f || hv[i] > hi[0] + 8.0f) near_it = false;
                    std::snprintf(buf, sizeof buf,
                                  "it hands the navmesh %zu vertices and %zu triangles, all of them "
                                  "near it",
                                  hv.size() / 3, ht.size() / 3);
                    check(!ht.empty() && ht.size() % 3 == 0 && near_it, buf);
                }

                // (g) THE CELL GRID IS WHAT MAKES IT AFFORDABLE. The fill
                // asks for blocks nowhere near a building far more often
                // than near one, so the empty answer must not walk the
                // piece list.
                {
                    const float nlo[3] = {ox + 400.0f, oy, oz + 400.0f};
                    const float nhi[3] = {ox + 408.0f, oy + 8.0f, oz + 408.0f};
                    const float flo[3] = {ox - 4.0f, oy - 1.0f, oz - 4.0f};
                    const float fhi[3] = {ox + 4.0f, oy + 7.0f, oz + 4.0f};
                    check(g_structures.any_in_box(flo, fhi), "any_in_box finds the hut");
                    check(!g_structures.any_in_box(nlo, nhi), "any_in_box says no 400 m away");
                    const int v0[3] = {int(ox) + 400, int(oy), int(oz) + 400};
                    const int n[3] = {8, 8, 8};
                    std::vector<uint8_t> mask(512, 1);
                    LARGE_INTEGER fq, q0, q1;
                    QueryPerformanceFrequency(&fq);
                    QueryPerformanceCounter(&q0);
                    for (int i = 0; i < 1000; ++i) g_structures.solid_block(v0, n, mask.data());
                    QueryPerformanceCounter(&q1);
                    const double us = double(q1.QuadPart - q0.QuadPart) * 1e6 / double(fq.QuadPart) / 1000.0;
                    int any = 0;
                    for (uint8_t m : mask) any += m;
                    std::snprintf(buf, sizeof buf,
                                  "an empty 8 m block (512 points) costs %.2f us over %zu pieces and "
                                  "answers 0 solid",
                                  us, g_structures.pieces().size());
                    check(any == 0 && us < 20.0, buf);
                }
                for (uint32_t id : hut)
                    if (id) g_structures.remove(id);
            }
        }

        // --- 19. no grass through a floor --------------------------------------
        // The last of phase 3's consumers (ADR-009 decision 8), and the
        // cheapest: the foliage bake already has a `bare` mask that the
        // player's edits and the forage plants write into, and a
        // building is the third thing standing on the ground.
        //
        // MEASURED THROUGH THE REAL PATH, not through the helper that
        // fills the mask: `foliage_counts` reads back what `cs_emit`
        // actually put in the near blade list this frame, so the bake,
        // the mask, the emit and the invalidation are all in it. A
        // camera low over a patch of meadow, with the floor there and
        // with it taken away.
        std::fprintf(f, "\n19. no grass grows up through a floor\n");
        {
            // Open meadow well clear of the hut and of every test piece.
            const float gx = site[0] - 40.0f, gz = site[2] - 40.0f;
            const float gy = wg.height(gx, gz);
            const bool had_grass = g_renderer.foliage_on();
            const bool had_trees2 = g_renderer.trees_on();
            g_renderer.set_foliage(true);
            g_renderer.set_trees(false);
            engine::Camera gc = g_camera;
            gc.x = gx; gc.y = gy + 2.2f; gc.z = gz - 3.0f;
            gc.yaw = 0.0f; gc.pitch = -0.55f;
            auto blades = [&]() {
                RECT cr;
                GetClientRect(hwnd, &cr);
                const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
                engine::ViewConstants v = {};
                fill_view(gc, w, h, 0.0f, v);
                for (int i = 0; i < 40; ++i) g_renderer.render(v);
                uint32_t fc[5] = {0, 0, 0, 0, 0};
                std::string ferr;
                return g_renderer.foliage_counts(fc, ferr) ? fc[0] : 0u;
            };
            const uint32_t bare_ground = blades();
            // A 4 x 4 deck of floors on the ground there.
            std::vector<uint32_t> deck;
            if (t_floor >= 0) {
                float q0[4];
                yaw_q(0.0f, q0);
                for (int i = 0; i < 4; ++i) {
                    const float px = gx + ((i & 1) ? 1.0f : -1.0f), pz = gz + ((i & 2) ? 1.0f : -1.0f);
                    const float p[3] = {px, wg.height(px, pz), pz};
                    deck.push_back(g_structures.place(t_floor, p, q0, 0.0));
                }
            }
            build_world_changed();
            const uint32_t with_floor = blades();
            // And a roof FOUR METRES UP over the same ground, which is
            // not a reason for a meadow to stop: a deck on posts is
            // ground a player still walks on.
            for (uint32_t id : deck)
                if (id) g_structures.remove(id);
            deck.clear();
            if (t_floor >= 0) {
                float q0[4];
                yaw_q(0.0f, q0);
                for (int i = 0; i < 4; ++i) {
                    const float p[3] = {gx + ((i & 1) ? 1.0f : -1.0f), gy + 4.0f,
                                        gz + ((i & 2) ? 1.0f : -1.0f)};
                    deck.push_back(g_structures.place(t_floor, p, q0, 0.0));
                }
            }
            build_world_changed();
            const uint32_t overhead = blades();
            for (uint32_t id : deck)
                if (id) g_structures.remove(id);
            build_world_changed();
            blades();
            std::snprintf(buf, sizeof buf,
                          "a 4 m deck of floors on open meadow at (%.0f, %.0f): %u near blades in view "
                          "become %u",
                          gx, gz, bare_ground, with_floor);
            check(bare_ground > 200 && with_floor < bare_ground, buf);
            std::snprintf(buf, sizeof buf,
                          "and the same deck FOUR METRES UP leaves %u -- a roof is not a reason for a "
                          "meadow to stop",
                          overhead);
            check(overhead > with_floor && overhead >= bare_ground * 9 / 10, buf);
            g_renderer.set_foliage(had_grass);
            g_renderer.set_trees(had_trees2);
        }

        // --- 20. stills ----------------------------------------------------------
        {
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            // The spawn is a BIRCH WOOD and the hut is four metres across:
            // from anywhere far enough back to see it whole, it is behind
            // three trunks. The trees come off for the stills -- they are
            // a diagnostic of the structure, not of the view.
            const bool had_trees = g_renderer.trees_on();
            g_renderer.set_trees(false);
            for (int i = 0; i < 4; ++i) frame(0.0f);
            engine::Camera c = g_camera;
            c.x = hx + 8.0f; c.y = hy + 5.5f; c.z = hz + 8.0f;
            c.yaw = std::atan2(hx - c.x, hz - c.z);
            c.pitch = -0.38f;
            engine::ViewConstants v = {};
            fill_view(c, w, h, 0.0f, v);
            std::string err;
            g_renderer.capture(v, "build/build_hut.bmp", err);
            // From inside, looking out of the doorway.
            c.x = hx + 1.0f; c.y = hy + 1.5f; c.z = hz + 1.2f;
            c.yaw = std::atan2(0.0f - 1.0f, -2.0f - 1.2f);
            c.pitch = -0.08f;
            fill_view(c, w, h, 0.0f, v);
            g_renderer.capture(v, "build/build_inside.bmp", err);

            // THE TWO FACES OF A WALL, and a post with a beam across two
            // of them. A wall in a ring has whichever face the ring gave
            // it, so the hut's own stills cannot answer "which side am I
            // looking at"; this is one wall at a KNOWN pose, shot from
            // each side, with the frame beside it so a post and a beam
            // can be told apart in the same picture.
            {
                const float cx = hx - 14.0f, cz = hz + 10.0f;
                const float cy = wg.height(cx, cz);
                const float ident[4] = {0, 0, 0, 1};
                const float wp[3] = {cx, cy, cz};
                uint32_t sw = g_structures.place(t_wall, wp, ident, g_surv.game_seconds());
                const int t_post2 = g_pieces.find("wood_post_2");
                const int t_beam2 = g_pieces.find("wood_beam_2");
                uint32_t sp[2] = {0, 0}, sb = 0;
                if (t_post2 >= 0 && t_beam2 >= 0) {
                    float top = 0.0f;
                    for (int k = 0; k < 2; ++k) {
                        const float ox = cx + 3.0f + float(k) * 2.0f;
                        top = (std::max)(top, wg.height(ox, cz));
                    }
                    for (int k = 0; k < 2; ++k) {
                        const float pp[3] = {cx + 3.0f + float(k) * 2.0f, top, cz};
                        sp[k] = g_structures.place(t_post2, pp, ident, g_surv.game_seconds());
                    }
                    const float bp[3] = {cx + 4.0f, top + g_pieces[t_post2].h, cz};
                    sb = g_structures.place(t_beam2, bp, ident, g_surv.game_seconds());
                }
                const bool had_fol2 = g_renderer.foliage_on();
                g_renderer.set_foliage(false);
                for (int fr = 0; fr < 4; ++fr) frame(0.0f);
                // +z is the wall's OUTSIDE: clapboard, lapped. -z is the
                // inside: sheathing with the studs standing on it.
                //
                // THE WALL TURNS, THE CAMERA DOES NOT. Walking round to
                // the other side puts that face in its own shade -- a
                // plate has one face in the sun at any hour, and the
                // first pair of these came out as a black rectangle,
                // which says nothing about either pattern. Turned, both
                // stills have the same light, the same camera and the
                // same wall, and differ only in the face they show.
                uint32_t shown = sw;
                for (int side = 0; side < 2; ++side) {
                    if (side && shown) {
                        g_structures.remove(shown);
                        const float back[4] = {0, 1, 0, 0};     // half a turn about y
                        shown = g_structures.place(t_wall, wp, back, g_surv.game_seconds());
                        for (int fr = 0; fr < 2; ++fr) frame(0.0f);
                    }
                    engine::Camera fc = g_camera;
                    fc.x = cx + 2.0f; fc.y = cy + 1.6f; fc.z = cz + 5.0f;
                    fc.yaw = std::atan2(cx + 2.0f - fc.x, cz - fc.z);
                    fc.pitch = -0.10f;
                    engine::ViewConstants fv = {};
                    fill_view(fc, w, h, 0.0f, fv);
                    g_renderer.capture(fv, side ? "build/build_face_in.bmp"
                                                : "build/build_face_out.bmp", err);
                }
                sw = shown;
                g_renderer.set_foliage(had_fol2);
                if (sw) g_structures.remove(sw);
                for (int k = 0; k < 2; ++k) if (sp[k]) g_structures.remove(sp[k]);
                if (sb) g_structures.remove(sb);
            }

            // THE GHOST AND THE LATTICE. The whole reason for drawing
            // the snap points is that nobody can otherwise see what
            // there is to join to, so the test that proves the snap
            // also has to leave a picture of it: a wall in hand aimed
            // at the hut's, the point taken lit and the others faint.
            {
                const engine::build::Placed* tw = nullptr;
                for (const engine::build::Placed& p : g_structures.pieces())
                    if (int(p.type) == t_wall) { tw = &p; break; }
                if (tw) {
                    const float wh = g_pieces[t_wall].h;
                    // Stand outside that wall, level with its upper half.
                    const float out_local[3] = {0.0f, wh * 0.6f, -1.0f};
                    float stand[3];
                    engine::build::piece_point(tw->pos, tw->rot, out_local, stand);
                    const float look[3] = {tw->pos[0] - stand[0], tw->pos[1] + wh * 0.75f - stand[1],
                                           tw->pos[2] - stand[2]};
                    const float ll = std::sqrt(look[0] * look[0] + look[1] * look[1] +
                                               look[2] * look[2]);
                    engine::build::Aim ja;
                    ja.type = t_wall;
                    ja.station = "workbench";
                    ja.mode = engine::build::SnapMode::Snap;
                    for (int k = 0; k < 3; ++k) {
                        ja.hand[k] = stand[k];
                        ja.eye[k] = stand[k] - look[k] / ll * 2.2f;
                        ja.dir[k] = look[k] / ll;
                    }
                    const engine::build::Ghost jg = g_placement.solve(ja);
                    g_renderer.set_ghost(&jg);
                    // Framed on the JOINT, not on the aim: the aim stands
                    // where a player stands and this still is about a
                    // 4 cm bar. The grass comes off with the trees, or
                    // the meadow is most of the picture.
                    const bool had_fol = g_renderer.foliage_on();
                    g_renderer.set_foliage(false);
                    for (int fr = 0; fr < 3; ++fr) frame(0.0f);
                    engine::Camera jc = g_camera;
                    const float eye2[3] = {jg.joint_p[0] - ja.dir[0] * 3.2f + 0.8f,
                                           jg.joint_p[1] + 1.1f,
                                           jg.joint_p[2] - ja.dir[2] * 3.2f + 0.8f};
                    float la[3] = {jg.joint_p[0] - eye2[0], jg.joint_p[1] - eye2[1],
                                   jg.joint_p[2] - eye2[2]};
                    const float lal = std::sqrt(la[0] * la[0] + la[1] * la[1] + la[2] * la[2]);
                    for (int k = 0; k < 3; ++k) la[k] /= lal;
                    jc.x = eye2[0]; jc.y = eye2[1]; jc.z = eye2[2];
                    jc.yaw = std::atan2(la[0], la[2]);
                    jc.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, la[1])));
                    fill_view(jc, w, h, 0.0f, v);
                    g_renderer.capture(v, "build/build_joint.bmp", err);
                    g_renderer.set_ghost(nullptr);
                    g_renderer.set_foliage(had_fol);
                    std::snprintf(buf, sizeof buf,
                                  "the lattice is drawn: %d points in reach, the one taken at "
                                  "(%.2f, %.2f, %.2f)", jg.marks, jg.joint_p[0], jg.joint_p[1],
                                  jg.joint_p[2]);
                    check(jg.snapped && jg.marks >= 2, buf);
                }
            }
            g_renderer.set_trees(had_trees);
            std::fprintf(f, "\n20. stills\n"
                            "build/build_hut.bmp from outside and build/build_inside.bmp from\n"
                            "within, both with the trees off: the spawn is a wood and a 4 m hut\n"
                            "is behind three trunks from anywhere far enough back to see it.\n"
                            "build/build_joint.bmp is the ghost and the LATTICE -- every\n"
                            "snap point in reach as a faint cube, the one taken lit amber.\n");
        }

        // --- 21. tight builds: where no probe can stand ------------------------
        // A 4 m room with a doorway is the KINDEST thing this system can be
        // asked, and sections 2-20 build nothing else. The near field's
        // lattice is 1 m and its probes are 2 m apart, while a piece is
        // placed on a 1 m module -- so the shapes that can starve a probe
        // are the ones at the build system's own minimum feature, and none
        // of them is a room. Four subjects, each on its own patch of open
        // meadow, each shot with the ground beside it for comparison:
        //
        //   corridor  two walls ONE MODULE apart, open to the sky
        //   crawl     a deck one metre over the ground, three sides closed
        //   lattice   posts and beams -- thin pieces, air everywhere, no room
        //   closet    a SEALED 1 m cube, shot from inside and from outside
        //
        // Shoot them with --post-debug 7 --ev100 10 to read the ambient
        // target alone: a dead-black patch there is the reader being told
        // its ambient is zero, and a bright closet INTERIOR is the opposite
        // failure -- open-air light inside a sealed box.
        std::fprintf(f, "\n21. tight builds -- the near field where no probe fits\n");
        {
            const bool had_trees3 = g_renderer.trees_on();
            const bool had_fol3 = g_renderer.foliage_on();
            g_renderer.set_trees(false);
            g_renderer.set_foliage(false);
            RECT cr3;
            GetClientRect(hwnd, &cr3);
            const float vw = float(cr3.right - cr3.left), vh = float(cr3.bottom - cr3.top);
            std::string err3;
            const int t_panel3 = g_pieces.find("wood_panel_1x1");
            const int t_post3 = g_pieces.find("wood_post_2");
            const int t_beam3 = g_pieces.find("wood_beam_2");
            std::vector<uint32_t> built;
            auto settle3 = [&]() {
                build_world_changed();
                for (int i = 0; i < 24; ++i) frame(0.0f);
            };
            auto clear3 = [&]() {
                for (uint32_t id : built) if (id) g_structures.remove(id);
                built.clear();
                settle3();
            };
            // Returns what the capture's own readback counted: pixels with
            // something drawn in them whose AMBIENT target is exactly zero.
            // In NITS, off the HDR target, so neither the exposure nor the
            // tonemap can hide it -- and a share of the frame rather than a
            // picture to squint at.
            auto shoot3 = [&](float px, float py, float pz, float yaw, float pitch, const char* path) {
                engine::Camera c3 = g_camera;
                c3.x = px; c3.y = py; c3.z = pz; c3.yaw = yaw; c3.pitch = pitch;
                engine::ViewConstants v3 = {};
                fill_view(c3, vw, vh, 0.0f, v3);
                g_renderer.capture(v3, path, err3);
                return g_renderer.last_cracks().dark_ambient;
            };
            auto put = [&](int type, float x, float y, float z, float deg) {
                if (type < 0) return;
                float q3[4];
                yaw_q(deg, q3);
                const float p3[3] = {x, y, z};
                built.push_back(g_structures.place(type, p3, q3, g_surv.game_seconds()));
            };
            // Integer coordinates, so the pieces land on the 1 m module and
            // the probe lattice meets them in the phase that starves it.
            const float bx = std::floor(site[0]) - 60.0f, bz = std::floor(site[2]) - 60.0f;

            // 21a. a corridor ONE MODULE wide, open to the sky.
            {
                const float cx = bx, cz = bz;
                const float gy = wg.height(cx, cz);
                const size_t a0 = shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f,
                                         "build/nf_corridor_before.bmp");
                for (int k = -1; k <= 1; ++k) {
                    put(t_wall, cx - 0.5f, wg.height(cx - 0.5f, cz + 2.0f * float(k)), cz + 2.0f * float(k), 90.0f);
                    put(t_wall, cx + 0.5f, wg.height(cx + 0.5f, cz + 2.0f * float(k)), cz + 2.0f * float(k), 90.0f);
                }
                settle3();
                const size_t a1 = shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f, "build/nf_corridor.bmp");
                std::snprintf(buf, sizeof buf,
                              "21a a corridor ONE MODULE wide at (%.0f, %.0f): pixels with no ambient "
                              "at all %zu -> %zu (build/nf_corridor.bmp)",
                              cx, cz, a0, a1);
                check(a1 == 0, buf);
                clear3();
            }

            // 21b. a crawlspace: a deck one metre up, three sides closed.
            {
                const float cx = bx + 20.0f, cz = bz;
                const float gy = wg.height(cx, cz);
                const size_t b0 = shoot3(cx, gy + 0.45f, cz + 1.5f, 3.14159265f, 0.0f,
                                         "build/nf_crawl_before.bmp");
                for (int i = 0; i < 4; ++i)
                    put(t_floor, cx + ((i & 1) ? 1.0f : -1.0f), gy + 1.0f, cz + ((i & 2) ? 1.0f : -1.0f), 0.0f);
                for (int k = -1; k <= 1; ++k) {
                    put(t_panel3, cx - 2.0f, gy, cz + float(k), 90.0f);
                    put(t_panel3, cx + 2.0f, gy, cz + float(k), 90.0f);
                    put(t_panel3, cx + float(k), gy, cz - 2.0f, 0.0f);
                }
                settle3();
                const size_t b1 = shoot3(cx, gy + 0.45f, cz + 1.5f, 3.14159265f, 0.0f,
                                         "build/nf_crawl.bmp");
                std::snprintf(buf, sizeof buf,
                              "21b a deck ONE MODULE over the ground at (%.0f, %.0f), three sides "
                              "closed: pixels with no ambient at all %zu -> %zu (build/nf_crawl.bmp)",
                              cx, cz, b0, b1);
                check(b1 == 0, buf);
                clear3();
            }

            // 21c. posts and beams: thin pieces, air everywhere, no room.
            {
                const float cx = bx + 40.0f, cz = bz;
                const float gy = wg.height(cx, cz);
                const size_t c0 = shoot3(cx, gy + 1.6f, cz - 5.0f, 0.0f, -0.05f,
                                         "build/nf_lattice_before.bmp");
                const float ph = (t_post3 >= 0) ? g_pieces[t_post3].h : 2.0f;
                for (int i = -1; i <= 1; ++i)
                    for (int k = -1; k <= 1; ++k)
                        put(t_post3, cx + 2.0f * float(i), wg.height(cx + 2.0f * float(i), cz + 2.0f * float(k)),
                            cz + 2.0f * float(k), 0.0f);
                for (int k = -1; k <= 1; ++k) {
                    put(t_beam3, cx, gy + ph, cz + 2.0f * float(k), 0.0f);
                    put(t_beam3, cx + 2.0f * float(k), gy + ph, cz, 90.0f);
                }
                settle3();
                const size_t c1 = shoot3(cx, gy + 1.6f, cz - 5.0f, 0.0f, -0.05f, "build/nf_lattice.bmp");
                std::snprintf(buf, sizeof buf,
                              "21c posts and beams at (%.0f, %.0f), thin pieces and air everywhere: "
                              "pixels with no ambient at all %zu -> %zu (build/nf_lattice.bmp)",
                              cx, cz, c0, c1);
                check(c1 == 0, buf);
                clear3();
            }

            // 21d. a SEALED 1 m cube, in the air so the ground is out of it.
            // Shot from inside and from outside: the same panels under the
            // same sky, so the two faces are directly comparable and a lit
            // interior is a leak rather than a lighting choice.
            {
                const float cx = bx + 60.0f, cz = bz;
                const float cy = wg.height(cx, cz) + 3.5f;
                const float ft = (t_floor >= 0) ? g_pieces[t_floor].thickness : 0.12f;
                // The cavity is cy .. cy + 1: the panels stand in it, the
                // lower floor's TOP is its base and the upper floor's foot
                // is its ceiling. The floors are 2 x 2 and overhang it.
                put(t_floor, cx, cy - ft, cz, 0.0f);
                put(t_floor, cx, cy + 1.0f, cz, 0.0f);
                put(t_panel3, cx - 0.5f, cy, cz, 90.0f);
                put(t_panel3, cx + 0.5f, cy, cz, 90.0f);
                put(t_panel3, cx, cy, cz - 0.5f, 0.0f);
                put(t_panel3, cx, cy, cz + 0.5f, 0.0f);
                settle3();
                const size_t d0 = shoot3(cx, cy + 0.5f, cz, 0.0f, 0.0f, "build/nf_closet_in.bmp");
                shoot3(cx, cy + 0.5f, cz + 4.0f, 3.14159265f, 0.0f, "build/nf_closet_out.bmp");
                // THE ONE THAT IS NOT FIXED, and it is recorded rather than
                // asserted because it cannot be fixed at this resolution: a
                // SEALED one-metre cavity and an OPEN one are the same object
                // on a 1 m lattice, so the reader falls through to the open
                // air's rule and the inside of a sealed box is lit as though
                // the box were not there. Measured identical to --no-build-gi
                // to two decimals. A player cannot get inside a 1 m cube, so
                // nothing shows it yet; a 2 m sealed room is where it would.
                std::snprintf(buf, sizeof buf,
                              "21d a SEALED 1 m cube at (%.0f, %.1f, %.0f): %zu pixels with no ambient "
                              "inside it -- it is lit as open air, which needs a finer probe lattice, "
                              "not a better fallback (build/nf_closet_in.bmp)",
                              cx, cy, cz, d0);
                std::fprintf(f, "NOTE  %s\n", buf);
                clear3();
            }

            // 21e. TWO WALLS CROSSED ON PURPOSE. ADR-009 allows it -- "a
            // wall driven THROUGH a wall is asserted to be ALLOWED", since
            // a zero-thickness skeleton makes every ordinary join
            // interpenetrate -- and players decorate with it, so a sample
            // point inside TWO pieces is a thing that happens rather than a
            // corner case. The escape that steps a point out of a piece
            // holding it left after the FIRST one, so the escaped point
            // could land inside the second: every ray then hits, the point
            // reads SEALED, and a cell that reads sealed drags the surface
            // above it dark through the trilinear fetch -- the exact
            // failure the escape exists to prevent, at every deliberate
            // intersection.
            //
            // ASSERTED ON THE SCALAR, NOT ON dark_ambient, and the reason
            // is worth keeping: the enclosure has a FLOOR (a sealed room
            // keeps 5% of the open sky, deliberately -- a timber shell is
            // boards with gaps between them), so a point that reads sealed
            // is dark and is never EXACTLY zero. The pixel counter that
            // caught 21a-c cannot fire here however broken the escape is.
            // It is shot and counted anyway, because a worse variant would
            // reach zero, but the measurement is the CPU's own exact
            // answer at the crossing: the same arithmetic, no lattice and
            // no camera, so nothing about the grid's phase can hide it.
            {
                const float cx = bx + 80.0f, cz = bz;
                const float gy = wg.height(cx, cz);
                // Three heights up the crossing column, which is the
                // 0.12 x 0.12 m of plan where both walls hold the point.
                auto worst_at = [&]() {
                    float w = 2.0f;
                    for (int k = 0; k < 3; ++k) {
                        const float pp[3] = {cx, gy + 0.6f + 0.4f * float(k), cz};
                        w = (std::min)(w, g_renderer.build_enclosure_at(pp));
                    }
                    return w;
                };
                // ONE WALL ALONE FIRST, for scale: the same points and the
                // same rays with one fewer thing in the way, so the crossed
                // reading is read against a wall rather than against 1.
                put(t_wall, cx, gy, cz, 0.0f);
                settle3();
                shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f, "build/nf_cross_one.bmp");
                const float one_wall = worst_at();
                const size_t boxes_one = g_renderer.build_boxes();
                // ... and the second straight through it.
                put(t_wall, cx, gy, cz, 90.0f);
                settle3();
                const size_t e1 = shoot3(cx, gy + 1.0f, cz - 4.0f, 0.0f, 0.0f, "build/nf_cross.bmp");
                const float crossed = worst_at();
                const size_t boxes_two = g_renderer.build_boxes();
                std::snprintf(buf, sizeof buf,
                              "21e two walls CROSSED at (%.0f, %.0f): a point inside BOTH reads %.3f "
                              "of the outside open, against %.3f with one wall there and %.3f for a "
                              "sealed room -- %zu boxes gathered (build/nf_cross.bmp)",
                              cx, cz, crossed, one_wall, g_renderer.build_floor(), boxes_two);
                check(boxes_one >= 1 && boxes_two >= 2 && crossed > 0.15f, buf);
                std::snprintf(buf, sizeof buf,
                              "21e ... and pixels with no ambient at all %zu (the enclosure's floor "
                              "means this cannot fire on the escape alone; see the comment)",
                              e1);
                check(e1 == 0, buf);
                clear3();
            }
            g_renderer.set_trees(had_trees3);
            g_renderer.set_foliage(had_fol3);
            std::fprintf(f, "     Shoot any of them with --post-debug 7 --ev100 10 to see the\n"
                            "     ambient target alone, which is where a hole reads as a hole.\n");
        }

        // 22. IS A PIECE STILL A BOX? (ADR-010 decision 1.) The lighting
        // traces the pieces' own oriented shapes and not their meshes, and
        // that is exact only while every row in the table IS the shape it
        // reports. It is today -- a wall, a floor, a post, a beam and a
        // bench are boxes, and a roof is a plate, which phase 0 gave it --
        // so tracing triangles instead would cost rays for an identical
        // picture. The day a row has a HOLE in it (a window, an arch, a
        // door frame) or stops being convex (a chair), that stops being
        // true and the rest of decision 1 has to be built. This is the
        // line, asserted rather than assumed, so nobody has to remember.
        //
        // VOLUME is what catches a hole, and containment cannot: a wall
        // with a window has every vertex where it always was. The mesh's
        // own volume comes from the divergence theorem over its triangles
        // (every piece's mesh is closed), and the GI box's is 8 h0 h1 h2.
        // They agree EXACTLY for a roof, which is worth knowing: a shear
        // preserves volume, so the sheared plate the mesh draws and the
        // pitched box the light traces enclose the same wood.
        //
        // Containment is the other half -- a shape that sticks OUT of its
        // box -- and its tolerance is one plate thickness, because a
        // roof's mesh is sheared where its box is rotated and the two
        // differ by a sliver about t sin(pitch) deep at each end.
        {
            std::fprintf(f, "\n22. is a piece still a box? (the line decision 1 waits on)\n");
            double worst_vol = 0.0, worst_out = 0.0;
            std::string vn = "-", on = "-";
            for (int i = 0; i < g_pieces.size(); ++i) {
                const engine::build::PieceDef& d = g_pieces[i];
                if (d.verts.empty() || d.idx.size() < 3) continue;
                double mv = 0.0;
                for (size_t t = 0; t + 2 < d.idx.size(); t += 3) {
                    const float* a0 = d.verts[d.idx[t]].pos;
                    const float* b0 = d.verts[d.idx[t + 1]].pos;
                    const float* c0 = d.verts[d.idx[t + 2]].pos;
                    mv += (double(a0[0]) * (double(b0[1]) * c0[2] - double(b0[2]) * c0[1]) -
                           double(a0[1]) * (double(b0[0]) * c0[2] - double(b0[2]) * c0[0]) +
                           double(a0[2]) * (double(b0[0]) * c0[1] - double(b0[1]) * c0[0])) / 6.0;
                }
                mv = std::fabs(mv);
                const double bv = 8.0 * double(d.gi_h[0]) * double(d.gi_h[1]) * double(d.gi_h[2]);
                const double rel = mv > 1e-9 ? std::fabs(bv - mv) / mv : 0.0;
                if (rel > worst_vol) { worst_vol = rel; vn = d.id; }
                double out = 0.0;
                for (const engine::build::PieceDef::Vertex& v : d.verts) {
                    const float dx = v.pos[0] - d.gi_c[0], dy = v.pos[1] - d.gi_c[1],
                                dz = v.pos[2] - d.gi_c[2];
                    float oy = dy, oz = dz;
                    bg_pitch_in(dy, dz, d.gi_cp, d.gi_sp, oy, oz);
                    const double ex = (std::max)(0.0, std::fabs(double(dx)) - d.gi_h[0]);
                    const double ey = (std::max)(0.0, std::fabs(double(oy)) - d.gi_h[1]);
                    const double ez = (std::max)(0.0, std::fabs(double(oz)) - d.gi_h[2]);
                    const double e = (std::max)(ex, (std::max)(ey, ez));
                    if (e > out) out = e;
                }
                if (out > worst_out) { worst_out = out; on = d.id; }
            }
            std::snprintf(buf, sizeof buf,
                          "every row's GI shape still encloses the same wood its mesh does: worst "
                          "volume %.3f%% off (%s), worst vertex %.3f m outside its box (%s)",
                          100.0 * worst_vol, vn.c_str(), worst_out, on.c_str());
            check(worst_vol < 0.01 && worst_out < 0.13, buf);
        }

        // 22b. AND WHAT THE GRASS IS TOLD, which is the other consumer
        // still reading a box (ADR-010 decision 1). `column_span` marked
        // every column inside the piece's WORLD-AXIS box, inflated to
        // kVoxelInflate for a lattice it is not feeding -- so a 2 m wall
        // at 45 degrees bared a square as wide as the wall is long, with
        // half a metre of meadow cleared either side of a 12 cm panel.
        //
        // The assertion is geometric and needs no before: a wall is thin,
        // so every column it bares must HUG ITS LINE. The bound is the
        // piece's own half thickness plus half a column's diagonal, which
        // is the furthest a square that really overlaps it can have its
        // centre. BIOMES_GRASS_BOX=1 restores the box and turns it red.
        {
            const int tw = g_pieces.find("wood_wall_2x2");
            const float wx = 753.0f, wz = -340.0f;
            const float wy = g_renderer.world().height(wx, wz);
            const float a = 0.25f * 3.14159265f;   // 45 degrees
            const float q[4] = {0.0f, std::sin(0.5f * a), 0.0f, std::cos(0.5f * a)};
            const float pw[3] = {wx, wy, wz};
            const uint32_t wid = tw >= 0 ? g_structures.place(tw, pw, q, 0.0) : 0u;
            const int N = 24;
            std::vector<float> clo(size_t(N) * N), chi(size_t(N) * N);
            const float gx = wx - 6.0f, gz = wz - 6.0f;
            g_structures.column_span(gx, gz, 0.5f, N, clo.data(), chi.data());
            int bared = 0;
            float worst = 0.0f;
            // THE WALL'S OWN LENGTH AXIS, ASKED FOR rather than re-derived
            // from the yaw: a quaternion about +y maps the piece's x to
            // (cos, 0, -sin) in this right-handed frame, and writing
            // (cos, sin) here read a column at the far END of the wall as
            // a metre off its SIDE -- the test failing for its own reason,
            // which is the one way a guard lies in both directions at once.
            engine::build::Structures::Box wb[1];
            const size_t wn = g_structures.boxes_near(pw, 2.0f, 1, wb);
            const float ux = wn ? wb[0].cs : 1.0f, uz = wn ? wb[0].sn : 0.0f;
            for (int i = 0; i < N * N; ++i) {
                if (clo[size_t(i)] > 1.0e29f) continue;
                ++bared;
                const float px = gx + (float(i % N) + 0.5f) * 0.5f - wx;
                const float pz = gz + (float(i / N) + 0.5f) * 0.5f - wz;
                const float perp = std::fabs(-px * uz + pz * ux);
                if (perp > worst) worst = perp;
            }
            const float bound = 0.5f * g_pieces[tw >= 0 ? tw : 0].thickness + 0.5f * 0.5f * 1.4143f;
            std::snprintf(buf, sizeof buf,
                          "22b a 2 m wall at 45 degrees bares %d columns, the furthest %.2f m off its "
                          "line (a column that really overlaps it cannot exceed %.2f)",
                          bared, double(worst), double(bound));
            check(tw >= 0 && bared > 0 && worst <= bound + 0.001f, buf);
            if (wid) g_structures.remove(wid);
        }

        // 23. WOULD TRACING THE REAL GEOMETRY ANSWER DIFFERENTLY? This is
        // what ADR-010's phase 5 exists to find out, and it is measurable
        // without building any of it: the same thirty-two rays, from the
        // same points, cast against the pieces' own oriented SHAPES and
        // against their drawn TRIANGLES, two independent answers to one
        // question (the --particle-test section D pattern).
        //
        // Section 22 says every row still encloses the same wood its mesh
        // does; this says the LIGHT cannot tell them apart either, which is
        // the thing that actually matters. A roof is the only piece where
        // the two shapes differ at all -- its mesh is SHEARED where its box
        // is rotated -- so one of each kind is put down, each at its own
        // yaw, and a grid of points all round them is traced both ways.
        //
        // A point INSIDE a piece is skipped: the box tracer steps it out to
        // the nearest face and the triangle tracer does not, so comparing
        // those two is comparing different questions.
        {
            std::fprintf(f, "\n23. would tracing the real geometry answer differently?\n");
            const float sx = 773.0f, sz = -340.0f;
            const float sy = g_renderer.world().height(sx, sz);
            const char* kinds[5] = {"wood_wall_2x2", "wood_floor_2x2", "wood_roof_2x2",
                                    "wood_post_2", "wood_beam_2"};
            std::vector<uint32_t> put;
            for (int k = 0; k < 5; ++k) {
                const int t = g_pieces.find(kinds[k]);
                if (t < 0) continue;
                const float ang = 0.3f * float(k);   // a different yaw each
                const float q[4] = {0.0f, std::sin(0.5f * ang), 0.0f, std::cos(0.5f * ang)};
                const float pp[3] = {sx + 5.0f * float(k), sy + 1.0f, sz};
                put.push_back(g_structures.place(t, pp, q, 0.0));
            }
            const float mid[3] = {sx + 10.0f, sy + 1.0f, sz};
            engine::build::Structures::Box bx[BG_BOXES];
            const size_t nb = g_structures.boxes_near(mid, 40.0f, size_t(BG_BOXES), bx);
            std::vector<float> hv;
            std::vector<int> ht;
            const float glo[3] = {sx - 6.0f, sy - 6.0f, sz - 6.0f};
            const float ghi[3] = {sx + 26.0f, sy + 8.0f, sz + 6.0f};
            g_structures.hull_triangles(glo, ghi, hv, ht);
            // Moller-Trumbore, the nearest hit only being wanted as a yes.
            auto hits = [&](const float o[3], const float d[3]) {
                for (size_t t = 0; t + 2 < ht.size(); t += 3) {
                    const float* a = &hv[size_t(ht[t]) * 3];
                    const float* b = &hv[size_t(ht[t + 1]) * 3];
                    const float* c = &hv[size_t(ht[t + 2]) * 3];
                    const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                    const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                    const float pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2],
                                         d[0] * e2[1] - d[1] * e2[0]};
                    const float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
                    if (std::fabs(det) < 1e-9f) continue;
                    const float inv = 1.0f / det;
                    const float tv[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
                    const float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
                    if (u < 0.0f || u > 1.0f) continue;
                    const float qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2],
                                         tv[0] * e1[1] - tv[1] * e1[0]};
                    const float v = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv;
                    if (v < 0.0f || u + v > 1.0f) continue;
                    const float hit = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv;
                    if (hit > kBgSelf && hit < kBgReach) return true;
                }
                return false;
            };
            double sum = 0.0, worstd = 0.0;
            int n = 0, inside = 0;
            for (float gx = sx - 3.0f; gx <= sx + 23.1f; gx += 1.0f)
                for (float gy = sy - 1.0f; gy <= sy + 4.1f; gy += 1.0f)
                    for (float gz = sz - 3.0f; gz <= sz + 3.1f; gz += 1.0f) {
                        const float pt[3] = {gx, gy, gz};
                        bool in = false;
                        for (size_t e = 0; e < nb && !in; ++e) {
                            const float dw[3] = {pt[0] - bx[e].c[0], pt[1] - bx[e].c[1],
                                                 pt[2] - bx[e].c[2]};
                            const float yx = dw[0] * bx[e].cs + dw[2] * bx[e].sn;
                            const float yz = -dw[0] * bx[e].sn + dw[2] * bx[e].cs;
                            float oy = dw[1], oz = yz;
                            bg_pitch_in(dw[1], yz, bx[e].cp, bx[e].sn_p, oy, oz);
                            float ex2 = 0.0f, ey2 = 0.0f, ez2 = 0.0f;
                            bg_box_escape(yx, oy, oz, bx[e].h[0], bx[e].h[1], bx[e].h[2], ex2, ey2, ez2);
                            if (ex2 != 0.0f || ey2 != 0.0f || ez2 != 0.0f) in = true;
                        }
                        if (in) { ++inside; continue; }
                        unsigned mask = 0u;
                        for (size_t e = 0; e < nb && mask != kBgAll; ++e)
                            mask = bg_box_rays(mask, pt[0] - bx[e].c[0], pt[1] - bx[e].c[1],
                                               pt[2] - bx[e].c[2], bx[e].cs, bx[e].sn, bx[e].cp,
                                               bx[e].sn_p, bx[e].h[0], bx[e].h[1], bx[e].h[2],
                                               1.0f, 0.0f);
                        unsigned tmask = 0u;
                        for (int r = 0; r < BG_RAYS; ++r) {
                            const float dir[3] = {kBgRay[3 * r], kBgRay[3 * r + 1], kBgRay[3 * r + 2]};
                            if (hits(pt, dir)) tmask |= 1u << r;
                        }
                        const double d0 = std::fabs(double(bg_open(mask)) - double(bg_open(tmask)));
                        sum += d0;
                        if (d0 > worstd) worstd = d0;
                        ++n;
                    }
            for (uint32_t id : put) g_structures.remove(id);
            std::snprintf(buf, sizeof buf,
                          "the pieces' shapes and their %zu drawn triangles agree over %d points "
                          "(%d inside a piece, skipped): mean %.4f of the share open, worst %.4f "
                          "-- one ray in thirty-two is %.4f",
                          ht.size() / 3, n, inside, n ? sum / double(n) : 0.0, worstd,
                          1.0 / double(BG_RAYS));
            check(n > 0 && (n ? sum / double(n) : 1.0) < 0.01 && worstd <= 2.01 / double(BG_RAYS), buf);
        }

        // 24. THE OCCLUDER TAG (ADR-011 phase 0, decisions 1 and 2). It is
        // DERIVED -- the largest of the GI box's three faces against the
        // fine cascade's pitch -- and READ BY NOTHING, so nothing here can
        // move a pixel. The point of deriving it a phase early is to find
        // the disagreements while that is still true, and there is one.
        //
        // The calibration cases are not in pieces.json and should not be
        // (a chair is authored art, ADR-011 decision 4), so they are a
        // table the test writes itself, which is also what keeps retuning
        // the shipping rows from moving anything here.
        {
            std::fprintf(f, "\n24. the occluder tag, derived and read by nothing\n");
            const char* tp = "build/build_test_pieces.json";
            if (FILE* tf = std::fopen(tp, "w")) {
                std::fprintf(tf,
                    "{\"pieces\": [\n"
                    // A table top: 1 m^2 of blocking cross-section, and the
                    // one case decision 1 is calibrated below -- 0.75 m up,
                    // past the contact shadow's 0.5 m march and marginal for
                    // a half-resolution GTAO radius, so below a table only
                    // the probes can do it.
                    "  {\"id\": \"t_table\", \"shape\": {\"kind\": \"floor\", \"w\": 1.0, \"h\": 1.0, \"thickness\": 0.05}},\n"
                    // A chair: 0.25 m^2, its seat 0.45 m up and inside
                    // contact-shadow range.
                    "  {\"id\": \"t_chair\", \"shape\": {\"kind\": \"floor\", \"w\": 0.5, \"h\": 0.5, \"thickness\": 0.05}},\n"
                    "  {\"id\": \"t_vase\",  \"shape\": {\"kind\": \"post\", \"w\": 0.15, \"h\": 0.3, \"thickness\": 0.15}},\n"
                    // A glazed window: big enough to occlude, and declared
                    // not to.
                    "  {\"id\": \"t_window\", \"shape\": {\"kind\": \"wall\", \"w\": 1.0, \"h\": 1.0, \"thickness\": 0.12},\n"
                    "   \"occludes_light\": false},\n"
                    // The override, both ways: a chair in a doorway, and a
                    // wall-sized thing told to stay out of the field.
                    "  {\"id\": \"t_forced\", \"shape\": {\"kind\": \"floor\", \"w\": 0.5, \"h\": 0.5, \"thickness\": 0.05},\n"
                    "   \"occludes\": true},\n"
                    "  {\"id\": \"t_denied\", \"shape\": {\"kind\": \"wall\", \"w\": 2.0, \"h\": 2.0, \"thickness\": 0.12},\n"
                    "   \"occludes\": false}\n"
                    "]}\n");
                std::fclose(tf);
            }
            engine::build::PieceTable tt;
            std::string terr;
            const bool tok = tt.load(tp, terr);
            check(tok, tok ? "24 the calibration table loads" : "24 " + terr);
            if (tok) {
                auto row = [&](const char* id) -> const engine::build::PieceDef& {
                    return tt[tt.find(id) >= 0 ? tt.find(id) : 0];
                };
                const engine::build::PieceDef& tb = row("t_table");
                const engine::build::PieceDef& ch = row("t_chair");
                const engine::build::PieceDef& va = row("t_vase");
                const engine::build::PieceDef& wi = row("t_window");
                const engine::build::PieceDef& fo = row("t_forced");
                const engine::build::PieceDef& de = row("t_denied");
                std::snprintf(buf, sizeof buf,
                              "24a a table occludes (%.2f m2) and a chair does not (%.2f), nor a "
                              "vase (%.3f); the line is %.2f m2, %d cells of the %.2f m pitch",
                              double(tb.gi_section), double(ch.gi_section), double(va.gi_section),
                              double(engine::build::kGiOccludeArea), engine::build::kGiOccludeCells,
                              double(engine::build::kGiPitch));
                check(tb.occludes && !ch.occludes && !va.occludes, buf);
                std::snprintf(buf, sizeof buf,
                              "24b a glazed window is big enough to occlude (%.2f m2, occludes %d) "
                              "and is declared not to: occludes_light %d, so the GI skips it",
                              double(wi.gi_section), wi.occludes ? 1 : 0, wi.occludes_light ? 1 : 0);
                check(wi.occludes && !wi.occludes_light && !wi.gi_occluder(), buf);
                std::snprintf(buf, sizeof buf,
                              "24c the override both ways: a chair-sized piece forced in (%.2f m2, "
                              "occludes %d) and a wall-sized one kept out (%.2f, %d), both marked set",
                              double(fo.gi_section), fo.occludes ? 1 : 0,
                              double(de.gi_section), de.occludes ? 1 : 0);
                check(fo.occludes && fo.occludes_set && !de.occludes && de.occludes_set &&
                      tb.occludes_light && !tb.occludes_set, buf);
            }

            // EVERY SHIPPING ROW, PRINTED. The assertion is on the kinds
            // that make a room: if the rule ever stopped tagging a wall, a
            // floor or a roof, a sealed hut would quietly open.
            std::fprintf(f, "  the shipping table:\n");
            int enclosing = 0, enclosing_out = 0, out = 0;
            std::string outs;
            for (int i = 0; i < g_pieces.size(); ++i) {
                const engine::build::PieceDef& d = g_pieces[i];
                const bool room = d.kind == engine::build::PieceKind::Wall ||
                                  d.kind == engine::build::PieceKind::Floor ||
                                  d.kind == engine::build::PieceKind::Roof45;
                if (room) ++enclosing;
                if (!d.occludes) {
                    ++out;
                    if (room) ++enclosing_out;
                    if (!outs.empty()) outs += ", ";
                    outs += d.id;
                }
                std::fprintf(f, "    %-20s %7.3f m2  %s%s%s\n", d.id.c_str(), double(d.gi_section),
                             d.occludes ? "occludes" : "NOT an occluder",
                             d.occludes_set ? " (the row says so)" : "",
                             d.occludes_light ? "" : ", and passes light");
            }
            std::snprintf(buf, sizeof buf,
                          "24d every wall, floor and roof occludes (%d of %d rows; %d row%s left out "
                          "of the field: %s)",
                          enclosing - enclosing_out, enclosing, out, out == 1 ? "" : "s",
                          out ? outs.c_str() : "none");
            check(enclosing_out == 0, buf);
        }



        std::fprintf(f, "\n%d failure%s\n", fails, fails == 1 ? "" : "s");
        std::fprintf(f, "%s\n", fails ? "FAIL" : "PASS");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return fails;
    }

    if (dig_tree_mode) {
        // --dig-settle: a tree, then a boulder, dug out from under. Picks a fellable tree near
        // spawn, carves a 3 m sphere a metre under its base, then with the
        // clock running:
        //   1. watches it drop -- straight down, under gravity, to the new
        //      ground under its trunk (Renderer::ground_below), upright;
        //   2. probes its trunk collider half a metre over the NEW base,
        //      where the old capsule (built at the old base) would be absent;
        //   3. stands beside it at the bottom of the hole and chops it down.
        // A still of it in the hole first: build/dig_tree.bmp. Then a boulder
        // near spawn: a hole under its whole footprint, the drop, and a ray
        // down its axis that must hit its collider at its NEW top
        // (build/dig_rock.bmp).
        const engine::WorldGpu& wg = g_renderer.world();
        g_renderer.set_vsync(true);
        g_walk = true;
        std::remove("build/dig_settle.txt");
        LARGE_INTEGER tf, tp;
        QueryPerformanceFrequency(&tf);
        auto frame = [&](float tt) -> bool {
            sync_physics_terrain();
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) return false;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, tt, v);
            g_renderer.render(v);
            return true;
        };
        auto standing_y = [&](uint32_t id, float& y) -> bool {
            const std::vector<worldgen::TreeInstance>& st = g_renderer.tree_field().standing();
            for (size_t i = 0; i < st.size(); ++i) if (st[i].id == id) { y = st[i].y; return true; }
            return false;
        };
        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.0f;
        for (int i = 0; i < 600 && !g_renderer.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
        for (int i = 0; i < 5; ++i) frame(0.0f);

        FILE* f = std::fopen("build/dig_settle.txt", "w");
        if (!f) return 1;
        const std::vector<worldgen::TreeInstance> st = g_renderer.tree_field().standing();
        const worldgen::TreeInstance* pick = nullptr;
        float best = 1e30f;
        for (size_t i = 0; i < st.size(); ++i) {
            float b[3], ht, tr;
            int hits;
            if (!g_felling.tree_info(st[i].id, b, ht, tr, hits) || tr < 0.12f || ht < 8.0f) continue;
            const float dx = st[i].x - g_spawn.x, dz = st[i].z - g_spawn.z;
            if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; pick = &st[i]; }
        }
        if (!pick) {
            std::fprintf(f, "VOID RUN: no fellable tree near spawn (%zu standing)\n", st.size());
            std::fclose(f);
            return 1;
        }
        const worldgen::TreeInstance tree = *pick;
        float b0[3], height, trunk_r;
        int need = 0;
        g_felling.tree_info(tree.id, b0, height, trunk_r, need);
        std::fprintf(f, "tree %08x, %.1f m tall, trunk radius %.2f m, base (%.2f, %.2f, %.2f)\n",
                     tree.id, height, trunk_r, tree.x, tree.y, tree.z);

        const float y0 = tree.y;
        g_renderer.dig(tree.x, y0 - 1.0f, tree.z, 3.0f, -4.0f, 1);
        // How long the hole takes to reach the screen: frames until every
        // chunk the dig threw away has its remesh drawn (Streamer's edit
        // swap: no cross-fade; it was the remesh plus 16 faded frames).
        int swap_frames = -1;
        {
            const size_t dug = g_renderer.stats().chunks_invalidated;
            for (int i = 1; i <= 60; ++i) {
                frame(0.0f);
                if (g_renderer.streamer().edit_swaps_pending() == 0) { swap_frames = i; break; }
            }
            std::fprintf(f, "remesh: %zu chunks thrown away, all redrawn after %d frame(s), "
                            "swapped without a fade\n", dug, swap_frames);
        }
        const float expect = g_renderer.ground_below(tree.x, tree.z, y0);
        std::fprintf(f, "dug a 3 m sphere 1 m under the base; ground under the trunk now %.2f (%.2f m down)\n",
                     expect, y0 - expect);

        // 1. The drop, on the real clock.
        float t = 0.0f, y_prev = y0, y = y0, max_step = 0.0f, landed_at = -1.0f;
        bool rose = false;
        QueryPerformanceCounter(&tp);
        unsigned long long frames = 0;
        while (t < 4.0f) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            float dt = float(double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart));
            tp = now;
            if (dt > 0.1f) dt = 0.1f;
            t += dt;
            g_felling.update(tree.x + 6.0f, tree.z);
            frame(t);
            ++frames;
            if (!standing_y(tree.id, y)) break;
            if (y > y_prev + 1e-4f) rose = true;
            if (y_prev - y > max_step) max_step = y_prev - y;
            if (landed_at < 0.0f && std::fabs(y - expect) < 0.01f) landed_at = t;
            y_prev = y;
        }
        const float fall = y0 - expect;
        std::fprintf(f, "drop: %.2f m in %.2f s over %llu frames (free fall from rest: %.2f s); "
                        "now at %.3f, %.3f off the ground; largest step %.2f m; moved up: %s\n",
                     y0 - y, landed_at, frames, std::sqrt(2.0f * fall / 9.81f), y, y - expect, max_step,
                     rose ? "YES" : "no");

        // The still, from the rim, looking down at the base.
        {
            engine::Camera c = g_camera;
            c.x = tree.x + 7.0f; c.z = tree.z - 7.0f;
            c.y = wg.height(c.x, c.z) + 5.0f;
            const float dx = tree.x - c.x, dz = tree.z - c.z, dy = (y + 1.5f) - c.y;
            c.yaw = std::atan2(dx, dz);
            c.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            engine::ViewConstants cv = {};
            fill_view(c, g_res_w, g_res_h, t, cv);
            std::string e3;
            g_renderer.capture(cv, "build/dig_tree.bmp", e3);
        }

        // 2. The trunk collider at the new base.
        for (int i = 0; i < 3; ++i) { g_felling.update(tree.x + 1.0f, tree.z); frame(t); }
        int prop = 0;
        const float from[3] = {tree.x + 1.5f, y + 0.5f, tree.z};
        const float dir[3] = {-1.0f, 0.0f, 0.0f};
        const float hit = g_physics.probe_ray(from, dir, 3.0f, prop);
        std::fprintf(f, "collider: a ray 0.5 m over the new base hits %s at %.2f m (bark at %.2f)\n",
                     hit < 0.0f ? "NOTHING" : (prop ? "a prop" : "terrain"), hit, 1.5f - trunk_r);

        // 3. Chop it from the bottom of the hole.
        const float eye[3] = {tree.x + trunk_r + 1.0f, y + kEyeAboveFeet, tree.z};
        int swings = 0, r = 0;
        while (swings < 40 && r != engine::TreeFelling::kChopFelled) {
            r = g_felling.chop(eye, dir, t, g_felling.tuning().chop_damage);
            ++swings;
            t += 0.2f;
            frame(t);
            if (r == engine::TreeFelling::kChopNothing) break;
        }
        float lp[3] = {0, 0, 0}, lr[4];
        bool active = false;
        const bool have_log = g_felling.log_pose(tree.id, lp, lr, active);
        std::fprintf(f, "chop: %s after %d swings (needs %d); log starts at y %.2f (new base %.2f)\n",
                     r == engine::TreeFelling::kChopFelled ? "FELLED"
                         : (r == engine::TreeFelling::kChopNothing ? "NOTHING IN REACH" : "still standing"),
                     swings, need, have_log ? lp[1] : 0.0f, y);

        const bool tree_pass = landed_at >= 0.0f && landed_at < 3.0f && !rose && std::fabs(y - expect) < 0.02f &&
                               fall > 1.0f && hit >= 0.0f && prop && r == engine::TreeFelling::kChopFelled;
        std::fprintf(f, "tree: %s\n\n", tree_pass ? "pass" : "FAIL");

        // A boulder: the nearest to spawn over 1.5 m across, clear of the tree.
        bool rock_pass = false;
        {
            for (int i = 0; i < 600 && !g_renderer.rock_field().settled(); ++i) { frame(t); Sleep(5); }
            const worldgen::RockInstance* bp = nullptr;
            float bd = 1e30f;
            for (const worldgen::RockInstance& rk : g_renderer.rock_field().rocks()) {
                if (rk.kind != 0 || rk.size < 1.5f) continue;
                const float tx = rk.x - tree.x, tz = rk.z - tree.z;
                if (tx * tx + tz * tz < 15.0f * 15.0f) continue;
                const float dx = rk.x - g_spawn.x, dz = rk.z - g_spawn.z;
                if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; bp = &rk; }
            }
            if (!bp) {
                std::fprintf(f, "rock: VOID, no boulder over 1.5 m resident near spawn\n");
            } else {
                const worldgen::RockInstance rock = *bp;
                const engine::RockModel& rm = g_renderer.rocks().model(engine::rock_model(rock.kind, rock.variant));
                std::fprintf(f, "boulder %08x, %.2f m across, origin y %.2f, ground %.2f, %.0f m from spawn\n",
                             rock.id, rock.size, rock.y, rock.ground, std::sqrt(bd));
                const float R = 0.6f * rock.size + 1.5f;
                g_renderer.dig(rock.x, rock.ground - 0.5f, rock.z, R, -4.0f, 1);
                auto rock_y = [&](float& ry) -> bool {
                    for (const worldgen::RockInstance& rk : g_renderer.rock_field().rocks())
                        if (rk.id == rock.id) { ry = rk.y; return true; }
                    return false;
                };
                float ry = rock.y, rprev = rock.y, rlanded = -1.0f, last_move = 0.0f;
                bool rrose = false;
                const float t_start = t;
                QueryPerformanceCounter(&tp);
                while (t - t_start < 4.0f) {
                    LARGE_INTEGER now;
                    QueryPerformanceCounter(&now);
                    float dt = float(double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart));
                    tp = now;
                    if (dt > 0.1f) dt = 0.1f;
                    t += dt;
                    g_felling.update(rock.x, rock.z);
                    frame(t);
                    if (!rock_y(ry)) break;
                    if (ry > rprev + 1e-4f) rrose = true;
                    if (ry < rprev - 1e-4f) last_move = t - t_start;
                    rprev = ry;
                }
                rlanded = last_move;
                const float rdrop = rock.y - ry;
                std::fprintf(f, "dug a %.1f m sphere 0.5 m under its middle: dropped %.2f m, still after %.2f s "
                                "(free fall: %.2f s); moved up: %s\n",
                             R, rdrop, rlanded, std::sqrt(2.0f * (rdrop > 0.0f ? rdrop : 0.0f) / 9.81f),
                             rrose ? "YES" : "no");
                {
                    engine::Camera c = g_camera;
                    c.x = rock.x + 3.0f + 0.5f * rock.size; c.z = rock.z - 3.0f - 0.5f * rock.size;
                    c.y = wg.height(c.x, c.z) + 6.0f + rock.size;
                    const float dx = rock.x - c.x, dz = rock.z - c.z, dy = ry - c.y;
                    c.yaw = std::atan2(dx, dz);
                    c.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
                    engine::ViewConstants cv = {};
                    fill_view(c, g_res_w, g_res_h, t, cv);
                    std::string e3;
                    g_renderer.capture(cv, "build/dig_rock.bmp", e3);
                }
                for (int i = 0; i < 3; ++i) { g_felling.update(rock.x, rock.z); frame(t); }
                const float top = ry + rm.height * rock.size;
                const float rf[3] = {rock.x, top + 30.0f, rock.z};
                const float down[3] = {0.0f, -1.0f, 0.0f};
                int rprop = 0;
                const float rh = g_physics.probe_ray(rf, down, 80.0f, rprop);
                const float hy = rh < 0.0f ? 0.0f : rf[1] - rh;
                std::fprintf(f, "collider: a ray down its axis hits %s at y %.2f; its new top %.2f\n",
                             rh < 0.0f ? "NOTHING" : (rprop ? "a prop" : "terrain"), hy, top);
                rock_pass = rdrop > 0.5f && !rrose && rlanded < 3.0f && rh >= 0.0f && rprop &&
                            std::fabs(hy - top) < 0.5f + 0.15f * rock.size;
                std::fprintf(f, "rock: %s\n", rock_pass ? "pass" : "FAIL");
            }
        }
        const bool pass = tree_pass && rock_pass;
        std::fprintf(f, "\n%s\n", pass ? "PASS" : "FAIL");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return pass ? 0 : 1;
    }

    if (chain_mode) {
        // --fell-chain: one tree dropped onto another. A falling trunk
        // carries real energy -- half its mass at the speed of the point
        // that lands -- and the tree it hits takes that as chopping damage
        // (items.json logs.impact_per_chop). Enough of it and the second
        // tree goes down too, away from the blow, with momentum of its own.
        const engine::WorldGpu& wg = g_renderer.world();
        g_renderer.set_vsync(true);
        g_walk = false;
        std::remove("build/fell_chain.txt");

        auto frame = [&](float tt) -> bool {
            sync_physics_terrain();
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) return false;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, tt, v);
            g_renderer.render(v);
            return true;
        };

        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 25.0f;
        g_camera.pitch = -0.35f;
        for (int i = 0; i < 900 && !g_renderer.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
        for (int i = 0; i < 5; ++i) { g_felling.update(g_camera.x, g_camera.z, 0.0f); frame(0.0f); }

        FILE* f = std::fopen("build/fell_chain.txt", "w");
        if (!f) return 1;

        // The pair: the thickest trunk within 120 m of spawn that has a
        // neighbour inside its own reach, and of those neighbours the one it
        // is most likely to take with it -- the thinnest, nearest the tip.
        const std::vector<worldgen::TreeInstance> st = g_renderer.tree_field().standing();
        const worldgen::TreeInstance* fa = nullptr;
        const worldgen::TreeInstance* fb = nullptr;
        float best = -1.0f;
        for (size_t i = 0; i < st.size(); ++i) {
            float ba[3], ha = 0.0f, ra = 0.0f;
            int na = 0;
            if (!g_felling.tree_info(st[i].id, ba, ha, ra, na)) continue;
            const float dsp = (st[i].x - g_spawn.x) * (st[i].x - g_spawn.x) +
                              (st[i].z - g_spawn.z) * (st[i].z - g_spawn.z);
            if (dsp > 120.0f * 120.0f || ra < 0.18f) continue;
            for (size_t j = 0; j < st.size(); ++j) {
                if (j == i) continue;
                float bb[3], hb = 0.0f, rb = 0.0f;
                int nb = 0;
                if (!g_felling.tree_info(st[j].id, bb, hb, rb, nb)) continue;
                const float ex = st[j].x - st[i].x, ez = st[j].z - st[i].z;
                const float d = std::sqrt(ex * ex + ez * ez);
                // Inside the falling tree's reach, and not so close that it
                // is struck before the trunk has picked up any speed.
                if (d < 0.35f * ha || d > 0.80f * ha) continue;
                // ... and nothing else standing in the way: a third trunk in
                // the corridor takes the blow first, which is correct and
                // useless as a test. The corridor is as wide as a CROWN,
                // not as a trunk -- a crown is three metres of branches
                // either side of the axis, and at six metres the faller was
                // swiping big neighbours just outside the corridor, hanging
                // up on them and never reaching what it was felled at.
                bool clear = true;
                for (size_t k = 0; k < st.size() && clear; ++k) {
                    if (k == i || k == j) continue;
                    const float wx = st[k].x - st[i].x, wz = st[k].z - st[i].z;
                    const float along = (wx * ex + wz * ez) / (d * d);
                    if (along <= 0.02f || along >= 0.98f) continue;
                    const float px = wx - ex * along, pz = wz - ez * along;
                    if (px * px + pz * pz < 10.0f * 10.0f) clear = false;
                }
                if (!clear) continue;
                // Big faller, thin victim, struck well out along the trunk.
                const float score = (ra * ra * ha) / (rb * rb * hb) * (d / ha);
                if (score <= best) continue;
                best = score;
                fa = &st[i];
                fb = &st[j];
            }
        }
        if (!fa || !fb) {
            std::fprintf(f, "VOID RUN: no pair of trees within reach of each other near spawn (%zu standing)\n",
                         st.size());
            std::fclose(f);
            g_renderer.shutdown();
            g_physics.shutdown();
            return 1;
        }
        const worldgen::TreeInstance A = *fa, B = *fb;
        float ab[3], ah = 0.0f, ar = 0.0f, bb[3], bh = 0.0f, br = 0.0f;
        int an = 0, bn = 0;
        g_felling.tree_info(A.id, ab, ah, ar, an);
        g_felling.tree_info(B.id, bb, bh, br, bn);
        const float ex = B.x - A.x, ez = B.z - A.z;
        const float gap = std::sqrt(ex * ex + ez * ez);
        float taken = 0.0f, bhealth = 0.0f;
        g_felling.tree_damage(B.id, taken, bhealth);
        std::fprintf(f, "faller  %08x: %.1f m tall, trunk radius %.2f m, at (%.1f, %.1f, %.1f)\n",
                     A.id, ah, ar, ab[0], ab[1], ab[2]);
        std::fprintf(f, "struck  %08x: %.1f m tall, trunk radius %.2f m, %.1f m away (%.0f%% of the\n"
                        "        faller's height); it has %.0f health, %d chops\n",
                     B.id, bh, br, gap, 100.0f * gap / ah, bhealth, bn);

        // Stand the camera off to one side, square to the fall.
        {
            // Where the woodcutter would be standing: beside the butt,
            // looking the way it is going. From outside, a wood this dense
            // shows nothing but its own canopy, and from inside it the
            // first shot was taken out of the middle of a crown.
            const float px = -ez / gap, pz = ex / gap;
            g_camera.x = A.x + px * 7.0f - ex / gap * 3.0f;
            g_camera.z = A.z + pz * 7.0f - ez / gap * 3.0f;
            g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.2f;
            const float look[3] = {A.x + ex * 0.45f, A.y + 2.0f, A.z + ez * 0.45f};
            g_camera.yaw = std::atan2(look[0] - g_camera.x, look[2] - g_camera.z);
            g_camera.pitch = 0.06f;
        }
        for (int i = 0; i < 30; ++i) { g_felling.update(A.x, A.z, 0.0f); frame(0.0f); }

        const float dir[3] = {ex / gap, 0.0f, ez / gap};
        g_felling.clear_impacts();
        const bool dropped = g_felling.fell_toward(A.id, dir);
        std::fprintf(f, "\nthe faller is cut and goes straight at it: %s\n", dropped ? "yes" : "FAILED");

        // Watch for ten seconds.
        std::fprintf(f, "\nblows -- who landed on whom, and what it cost them:\n");
        int blows = 0, chained = 0, log_blows = 0, log_breaks = 0;
        float first_fell = -1.0f;
        int weakened = 0, saved_chops = 0, saved_was = 0, saved_now = 0;
        std::unordered_map<uint64_t, float> first_blow;
        bool b_felled = false, hit = false;
        float hit_speed = 0.0f, hit_energy = 0.0f, hit_damage = 0.0f;
        bool shot = false;
        float tsim = 0.0f;
        const float step = 1.0f / 60.0f;
        for (int i = 0; i < 600; ++i) {
            tsim += step;
            sync_sea(tsim);
            g_physics.update(step, 0.0f, 0.0f, false, 0.0f);
            g_felling.update(A.x, A.z, step);
            // The list is NOT cleared each frame: felling keeps one entry
            // per pair and adds to it as the blow bears down, so the
            // totals are only right once the fall is over. All this
            // frame does is note when each pair was first struck.
            for (const engine::TreeFelling::Impact& im : g_felling.impacts()) {
                const uint64_t key = (uint64_t(im.faller) << 32) ^ im.struck;
                if (first_blow.find(key) == first_blow.end()) first_blow[key] = tsim;
                if (im.felled && first_fell < 0.0f) first_fell = tsim;
            }
            chained = 0;
            for (const engine::TreeFelling::Impact& im : g_felling.impacts())
                if (im.felled) ++chained;
            if (chained > 0 && !shot && tsim > 1.2f) {
                shot = true;
                RECT cr;
                GetClientRect(hwnd, &cr);
                engine::ViewConstants v = {};
                fill_view(g_camera, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
                std::string cerr;
                g_renderer.capture(v, "build/fell_chain.bmp", cerr);
            }
            frame(tsim);
        }
        if (!shot) {
            RECT cr;
            GetClientRect(hwnd, &cr);
            engine::ViewConstants v = {};
            fill_view(g_camera, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
            std::string cerr;
            g_renderer.capture(v, "build/fell_chain.bmp", cerr);
        }

        bool a_standing = false, b_standing = false;
        {
            const std::vector<worldgen::TreeInstance>& now = g_renderer.tree_field().standing();
            for (size_t i = 0; i < now.size(); ++i) {
                if (now[i].id == A.id) a_standing = true;
                if (now[i].id == B.id) b_standing = true;
            }
        }
        for (const engine::TreeFelling::Impact& im : g_felling.impacts()) {
            char what[64];
            if (im.piece)
                std::snprintf(what, sizeof what, "the %s of %08x",
                              im.stage == 0 ? "log" : "half-log", unsigned(im.struck));
            else
                std::snprintf(what, sizeof what, "%08x", unsigned(im.struck));
            const uint64_t key = (uint64_t(im.faller) << 32) ^ im.struck;
            if (blows < 10)
                std::fprintf(f, "   %5.2f s: %08x bears down on %s, hardest %.1f m/s"
                                " on %.0f kg = %.0f J; %.0f health in all%s\n",
                             first_blow.count(key) ? first_blow[key] : 0.0f, im.faller, what,
                             im.speed, im.mass, im.energy, im.damage,
                             im.felled ? " -- DOWN IT GOES"
                                       : (im.broke ? " -- IT BREAKS" : ""));
            ++blows;
            if (im.piece) { ++log_blows; if (im.broke) ++log_breaks; continue; }
            if (im.energy > hit_energy) { hit_speed = im.speed; hit_energy = im.energy; }
            hit_damage += im.damage;
            if (!im.felled) {
                // It held. What the blow is worth to the woodcutter is
                // the swings it saved: a tree that took a glancing hit
                // from its neighbour is standing, and weaker.
                float taken = 0.0f, full = 0.0f;
                if (g_felling.tree_damage(unsigned(im.struck), taken, full) && taken > 0.0f) {
                    ++weakened;
                    const float chop = g_felling.tuning().chop_damage;
                    const int was = int(std::ceil(full / chop));
                    const int now = int(std::ceil((full - taken) / chop));
                    if (was - now > saved_chops) { saved_chops = was - now; saved_was = was; saved_now = now; }
                }
            }
            if (im.struck != uint64_t(B.id)) continue;
            hit = true;
            if (im.felled) b_felled = true;
        }
        std::fprintf(f, "\n%d blows in all, %.0f health between them; the heaviest at %.1f m/s\n"
                        "        carried %.0f J, which is %.1f chops of the axe's %.0f\n",
                     blows, hit_damage, hit_speed, hit_energy,
                     hit_energy / g_felling.tuning().impact_per_chop,
                     g_felling.tuning().chop_damage);
        std::fprintf(f, "%d of them brought a tree down (the first at %.2f s); trees down in all: %zu\n",
                     chained, first_fell, 
                     g_felling.felled());
        std::fprintf(f, "blows that landed on a log already down: %d, of which %d broke it\n",
                     log_blows, log_breaks);
        std::fprintf(f, "%d took a blow and held; the worst off needs %d chops now where it"
                        " needed %d\n", weakened, saved_now, saved_was);
        std::fprintf(f, "the tree it was aimed at (%08x, %.0f health): %s\n", B.id, bhealth,
                     b_felled ? "brought down by the blow"
                              : (b_standing ? "still standing -- the faller met another first" : "gone"));
        std::fprintf(f, "pieces %zu, debris %zu; faller standing: %s\n",
                     g_felling.pieces(), g_felling.debris(), a_standing ? "YES -- FAIL" : "no");
        // WHICH tree a falling one meets is the world's business -- a crown
        // is six metres across and takes whatever is in the way. What this
        // asserts is the mechanism: a blow landed, it was worth real damage,
        // and enough of it brought a second tree down.
        // The mechanism, not the body count: a blow landed and was worth
        // real damage; a big enough one brought a tree down and a smaller
        // one only weakened what it hit; and a log already on the ground
        // was broken up by a tree coming down on it.
        const bool pass = dropped && !a_standing && blows > 0 && hit_energy > 0.0f &&
                          chained > 0 && weakened > 0 && saved_chops > 0 && log_breaks > 0;
        (void)hit;
        std::fprintf(f, "\n%s\n", pass ? "PASS" : "FAIL");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return pass ? 0 : 1;
    }

    if (fell_mode) {
        // --fell: the whole life of one tree, measured. Picks a real tree
        // near spawn, stands the character 1.6 m off its trunk, and:
        //   1. walks INTO the trunk for 1.5 s -- the capsule must stop at
        //      the bark, which is the trunk collider working;
        //   2. swings at it until it falls, counting swings;
        //   3. watches the log for 12 s: how far it tipped, whether it came
        //      to rest, and whether any part of it sank into the ground.
        // --fell-save then writes the felled tree out; --fell-verify, in a
        // SEPARATE process, loads it and checks the log is where it rested,
        // the tree no longer stands, and the stump does.
        const std::string cl = cmdline ? cmdline : "";
        const bool do_save = cl.find("--fell-save") != std::string::npos;
        const bool do_verify = cl.find("--fell-verify") != std::string::npos;
        const engine::WorldGpu& wg = g_renderer.world();
        g_renderer.set_vsync(true);
        g_walk = true;
        std::remove("build/fell.txt");

        // WHAT THE GAME'S OWN EMITTERS THREW. --particle-burst calls
        // `emit_particles` itself, so it proves the pool, the simulation and
        // the draw, and says nothing at all about whether CHOPPING throws
        // chips or a falling tree raises dust -- and when both stopped, every
        // test in the engine stayed green. This mode already drives the real
        // `land_swing` and the real felling, so it is the one place those
        // callers are exercised; it only had to be asked.
        g_renderer.set_particle_readback(true);
        int max_chips = 0, max_grit = 0, max_turf = 0;

        LARGE_INTEGER tf, t0, tp;
        QueryPerformanceFrequency(&tf);
        // Every frame hands its terrain to physics -- the gotcha CLAUDE.md
        // names, met again: the first version's settle frames rendered
        // without syncing, threw away every chunk that landed, and the
        // character fell through the world beneath the trunk it was meant to
        // walk into. Its contact list was empty, ground included.
        auto frame = [&](float tt) -> bool {
            sync_physics_terrain();
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) return false;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, tt, v);
            g_renderer.render(v);
            const int nc = g_renderer.particle_live_kind("wood_chip");
            const int nd = g_renderer.particle_live_kind("grit");
            const int ncl = g_renderer.particle_live_kind("grass_blade");
            if (nc > max_chips) max_chips = nc;
            if (nd > max_grit) max_grit = nd;
            if (ncl > max_turf) max_turf = ncl;
            return true;
        };

        // Let the tree field fill round spawn before choosing.
        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.0f;
        for (int i = 0; i < 600 && !g_renderer.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
        for (int i = 0; i < 5; ++i) frame(0.0f);

        FILE* f = std::fopen("build/fell.txt", "w");
        if (!f) return 1;
        int verdict_fail = 0;

        if (do_verify) {
            std::string err;
            bool mismatch = false;
            float want[7] = {0, 0, 0, 0, 0, 0, 1};
            uint32_t want_id = 0;
            if (FILE* pf = std::fopen("build/fell_pose.txt", "r")) {
                std::fscanf(pf, "%u %f %f %f %f %f %f %f", &want_id, &want[0], &want[1], &want[2],
                            &want[3], &want[4], &want[5], &want[6]);
                std::fclose(pf);
            }
            const bool ok = g_felling.load("build/trees.bin", wg.field_id(), err, mismatch);
            for (int i = 0; i < 5; ++i) { g_felling.update(g_camera.x, g_camera.z); frame(0.0f); }
            float pos[3], rot[4];
            bool active = false;
            const bool have = g_felling.log_pose(want_id, pos, rot, active);
            bool standing = false;
            const std::vector<worldgen::TreeInstance>& st = g_renderer.tree_field().standing();
            for (size_t i = 0; i < st.size(); ++i) if (st[i].id == want_id) standing = true;
            const float dx = pos[0] - want[0], dy = pos[1] - want[1], dz = pos[2] - want[2];
            const float dpos = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float qd = std::fabs(rot[0] * want[3] + rot[1] * want[4] + rot[2] * want[5] + rot[3] * want[6]);
            std::fprintf(f, "a SEPARATE process: loaded build/trees.bin (%s)\n", ok ? "ok" : err.c_str());
            std::fprintf(f, "tree %08x: log %s, %.4f m from where it rested, rotation agreement %.5f\n",
                         want_id, have ? "present" : "MISSING", dpos, qd);
            std::fprintf(f, "the tree is standing again: %s\n", standing ? "YES -- FAIL" : "no");
            std::fprintf(f, "felled trees loaded: %zu\n", g_felling.felled());
            const bool pass = ok && have && !standing && dpos < 0.01f && qd > 0.9999f;
            std::fprintf(f, "\n%s\n", pass ? "SURVIVED the restart" : "FAILED");
            std::fclose(f);
            g_renderer.shutdown();
            g_physics.shutdown();
            return pass ? 0 : 1;
        }

        // A tree: nearest to spawn with a trunk worth felling and a clear
        // place to stand beside it.
        const std::vector<worldgen::TreeInstance> st = g_renderer.tree_field().standing();
        const worldgen::TreeInstance* pick = nullptr;
        float stand_x = 0.0f, stand_z = 0.0f, best = 1e30f;
        for (size_t i = 0; i < st.size(); ++i) {
            float base[3], height, tr;
            int hits;
            if (!g_felling.tree_info(st[i].id, base, height, tr, hits)) continue;
            if (tr < 0.12f || height < 8.0f) continue;
            const float d = st[i].x * st[i].x + st[i].z * st[i].z;
            if (d >= best) continue;
            for (int k = 0; k < 8; ++k) {
                const float a = 0.785398f * k;
                const float sx = st[i].x + std::cos(a) * (tr + 1.6f), sz = st[i].z + std::sin(a) * (tr + 1.6f);
                bool clear = std::fabs(wg.height(sx, sz) - st[i].y) < 0.8f;
                for (size_t j = 0; j < st.size() && clear; ++j) {
                    if (j == i) continue;
                    const float ex = st[j].x - sx, ez = st[j].z - sz;
                    if (ex * ex + ez * ez < 2.5f * 2.5f) clear = false;
                }
                if (!clear) continue;
                best = d; pick = &st[i]; stand_x = sx; stand_z = sz;
                break;
            }
        }
        if (!pick) {
            std::fprintf(f, "VOID RUN: no fellable tree with room to stand near spawn (%zu standing)\n", st.size());
            std::fclose(f);
            return 1;
        }
        const worldgen::TreeInstance tree = *pick;
        float base[3], height, trunk_r;
        int need = 0;
        g_felling.tree_info(tree.id, base, height, trunk_r, need);
        std::fprintf(f, "tree %08x, species %u, %.1f m tall, trunk radius %.2f m, at (%.1f, %.1f, %.1f)\n",
                     tree.id, unsigned(tree.species), height, trunk_r, base[0], base[1], base[2]);

        g_physics.place_character(stand_x, wg.height(stand_x, stand_z) + 0.3f, stand_z);
        g_physics.character_position(g_feet);
        // Face the trunk.
        g_camera.yaw = std::atan2(tree.x - stand_x, tree.z - stand_z);
        g_camera.pitch = -0.1f;

        // What physics has between the character and the trunk, before any
        // walking: a ray from the standing point at knee and chest height.
        for (int i = 0; i < 3; ++i) { g_felling.update(g_feet[0], g_feet[2]); frame(0.0f); }
        for (int k = 0; k < 2; ++k) {
            const float hy = k == 0 ? 0.5f : 1.3f;
            const float from[3] = {stand_x, wg.height(stand_x, stand_z) + hy, stand_z};
            float d[3] = {tree.x - from[0], 0.0f, tree.z - from[2]};
            const float dl = std::sqrt(d[0] * d[0] + d[2] * d[2]);
            d[0] /= dl; d[2] /= dl;
            int prop = 0;
            const float hit = g_physics.probe_ray(from, d, 4.0f, prop);
            std::fprintf(f, "probe at %.1f m: %s at %.2f m (trunk axis %.2f m away, bark at %.2f)\n", hy,
                         hit < 0.0f ? "NOTHING" : (prop ? "a prop" : "terrain"), hit, dl, dl - trunk_r);
        }

        QueryPerformanceCounter(&t0);
        tp = t0;
        float min_axis = 1e9f;
        int max_prop_contacts = 0, max_contacts = 0;
        unsigned long long grounded_frames = 0;
        bool grounded_at_walk = false;
        int swings = 0;
        bool felled = false;
        double felled_at = -1.0;
        float max_tilt = 0.0f, mid_sink = 0.0f, butt_drift = 0.0f;
        double t10 = -1.0, t45 = -1.0, t80 = -1.0;
        bool rested = false;
        double rested_at = -1.0;
        unsigned long long frames = 0;
        size_t colliders_seen = 0;
        bool crown_shot = false;
        bool crown_cam_ok = false, dust_shot = false;
        int  dust_shot_cloud = -1, dust_shot_puff = -1;
        int  dust_shot_near = -1;
        engine::Camera crown_cam = {};
        double crown_cam_at = 0.0;
        double shed_at = -1.0;      // when the crown came off, after the cut
        float  shed_tilt = 0.0f;    // ... and how far over the trunk was
        double next_swing = 4.5;
        for (;;) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - t0.QuadPart) / double(tf.QuadPart);
            double dt = double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart);
            tp = now;
            if (dt > 0.1) dt = 0.1;
            // Sixteen seconds, not twelve: a log now keeps its crown until it
            // has stopped, then drops the bole and settles again, which took
            // 9.1 s on the test tree against 3.2 before.
            if (total >= 26.0 || (felled && total - felled_at > 16.0)) break;

            g_felling.update(g_feet[0], g_feet[2], float(dt));
            if (g_felling.colliders() > colliders_seen) colliders_seen = g_felling.colliders();
            float vx = 0.0f, vz = 0.0f;
            if (total >= 2.45 && total < 2.5) grounded_at_walk = g_physics.character_grounded();
            if (total >= 2.5 && total < 4.0) {
                // Into the trunk at walking pace.
                const float ex = tree.x - g_feet[0], ez = tree.z - g_feet[2];
                const float el = std::sqrt(ex * ex + ez * ez);
                if (el > 1e-3f) { vx = ex / el * 3.0f; vz = ez / el * 3.0f; }
            }
            sync_sea(float(total));
            g_physics.update(float(dt), vx, vz, false, 0.0f);
            if (g_physics.character_grounded()) ++grounded_frames;
            g_physics.character_position(g_feet);
            if (total >= 2.5 && total < 4.0) {
                const float ex = tree.x - g_feet[0], ez = tree.z - g_feet[2];
                const float ax = std::sqrt(ex * ex + ez * ez);
                if (ax < min_axis) min_axis = ax;
                int ct = 0, cp = 0;
                g_physics.character_contacts(ct, cp);
                if (cp > max_prop_contacts) max_prop_contacts = cp;
                if (ct > max_contacts) max_contacts = ct;
            }
            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];

            if (!felled && total >= next_swing && swings < 40) {
                next_swing = total + 0.2;
                const float eye[3] = {g_feet[0], g_feet[1] + kEyeAboveFeet, g_feet[2]};
                float d[3] = {tree.x - eye[0], tree.y + 1.0f - eye[1], tree.z - eye[2]};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                engine::TreeFelling::Blow b;
                // THROUGH THE PLAYER'S OWN SWING, not straight into
                // TreeFelling: `land_swing` is where the axe's chips are
                // thrown, and calling past it left that emitter with no
                // test at all. The camera is aimed as a player aims it,
                // which is what land_swing chops along.
                g_camera.yaw = std::atan2(d[0], d[2]);
                g_camera.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, d[1])));
                const int r = land_swing(float(total), &b);
                if (r > 0 && b.tree == tree.id) ++swings;
                if (r == engine::TreeFelling::kChopFelled && b.tree == tree.id) {
                    felled = true;
                    felled_at = total;
                }
            }
            if (felled) {
                float pos[3], rot[4];
                bool active = true;
                if (g_felling.log_pose(tree.id, pos, rot, active)) {
                    // The log's own up axis, and how far it is from vertical.
                    const float up_y = 1.0f - 2.0f * (rot[0] * rot[0] + rot[2] * rot[2]);
                    const float tilt = std::acos(std::fmax(-1.0f, std::fmin(1.0f, up_y))) * 57.29578f;
                    if (tilt > max_tilt) max_tilt = tilt;
                    // Where the BUTT is. `pos` is the model's origin, which
                    // is the foot of the trunk, so its drift from the stump
                    // is exactly how far the bottom has jumped out. A free
                    // body turns about its centre of mass halfway up and
                    // takes the butt with it; hinged, this stays at zero
                    // until the trunk slips off.
                    const float bx = pos[0] - tree.x, bz = pos[2] - tree.z;
                    const float drift = std::sqrt(bx * bx + bz * bz);
                    if (tilt < 20.0f && drift > butt_drift) butt_drift = drift;
                    // The crown comes off against the first thing it meets,
                    // so the clumps appearing IS that moment.
                    if (shed_at < 0.0 && g_felling.debris() > 0) {
                        shed_at = total - felled_at;
                        shed_tilt = tilt;
                    }
                    if (tilt >= 10.0f && t10 < 0.0) t10 = total - felled_at;
                    if (tilt >= 45.0f && t45 < 0.0) t45 = total - felled_at;
                    if (tilt >= 80.0f && t80 < 0.0) t80 = total - felled_at;
                    // Midpoint of the trunk, against the ground under it.
                    const float ux = 2.0f * (rot[0] * rot[1] - rot[3] * rot[2]);
                    const float uz = 2.0f * (rot[1] * rot[2] + rot[3] * rot[0]);
                    const float half = 0.35f * height;
                    const float mx = pos[0] + ux * half, my = pos[1] + up_y * half, mz = pos[2] + uz * half;
                    const float sink = wg.height(mx, mz) - (my + trunk_r * 0.0f);
                    if (total - felled_at > 3.0 && sink > mid_sink) mid_sink = sink;
                    if (!active && !rested) { rested = true; rested_at = total - felled_at; }
                }
            }
            if (frame(float(total))) ++frames;
            // The crown coming apart, the moment it does: the trunk still
            // on its way over and the clumps of branches and leaves thrown
            // along with it. Shot on the clumps appearing rather than on a
            // timer, so the still is always of the thing itself.
            if (felled && !crown_shot && (shed_at >= 0.0 || total - felled_at > 6.0)) {
                crown_shot = true;
                float lp[3], lr[4];
                bool la = false;
                if (g_felling.log_pose(tree.id, lp, lr, la)) {
                    // Aimed at the middle of the tree's own height, where the
                    // crown is coming apart, from far enough back to hold it.
                    const float look[3] = {lp[0], lp[1] + 0.35f * height, lp[2]};
                    engine::Camera c = g_camera;
                    c.x = look[0] - 9.0f; c.z = look[2] - 9.0f;
                    c.y = wg.height(c.x, c.z) + 3.0f;
                    c.yaw = std::atan2(look[0] - c.x, look[2] - c.z);
                    c.pitch = std::atan2(look[1] - c.y, 12.7f);
                    RECT cr2;
                    GetClientRect(hwnd, &cr2);
                    engine::ViewConstants v2 = {};
                    fill_view(c, float(cr2.right - cr2.left), float(cr2.bottom - cr2.top), float(total), v2);
                    std::string cerr;
                    // FREEZE THE SIMULATION FOR THE SHUTTER. A capture
                    // renders sixteen warm-up frames for TAA, and those
                    // frames advance the particles like any others -- so a
                    // still of a landing photographed a cloud that had
                    // aged most of a life while the shutter was open, and
                    // a cloud mote's coverage thins to nothing as it ages.
                    // Dust was invisible in every --fell still for that
                    // reason alone, with the motes alive, in frame and in
                    // front of the camera the whole time. (--particle-burst
                    // sets this the other way for the same reason: it WANTS
                    // its burst flown, so it hands the still a dt.)
                    g_renderer.set_post_dt_override(0.0f);
                    g_renderer.capture(v2, "build/fell_crown.bmp", cerr);
                    g_renderer.set_post_dt_override(-1.0f);
                    crown_cam = c;
                    crown_cam_at = total;
                    crown_cam_ok = true;
                }
            }
            // ...AND THE SAME VIEW A MOMENT LATER, which is the only way to
            // see what the landing threw. fell_crown.bmp is shot on the frame
            // the crown sheds -- the frame the tree first MEETS the ground --
            // and the dust of that contact is raised later in the same frame,
            // after the capture, so the pair's first half can never hold any.
            // A guard can only see what is in shot (--particle-burst's own
            // lesson), and a count read back from the pool says a puff exists
            // somewhere, never that anyone could have seen it. Same camera,
            // same tree, 0.4 s apart: whatever differs between the two IS
            // the dust, the turf and the soil.
            if (crown_cam_ok && !dust_shot && total - crown_cam_at > 0.4) {
                dust_shot = true;
                RECT cr3;
                GetClientRect(hwnd, &cr3);
                engine::ViewConstants v3 = {};
                fill_view(crown_cam, float(cr3.right - cr3.left), float(cr3.bottom - cr3.top),
                          float(total), v3);
                std::string derr;
                const float dc[3] = {crown_cam.x, crown_cam.y, crown_cam.z};
                dust_shot_near = g_renderer.particle_live_kind("grass_blade", dc, 30.0f);
                dust_shot_cloud = g_renderer.particle_live_kind("grass_blade");
                dust_shot_puff = g_renderer.particle_live_kind("grit");
                g_renderer.set_post_dt_override(0.0f);
                g_renderer.capture(v3, "build/fell_land.bmp", derr);
                g_renderer.set_post_dt_override(-1.0f);
            }
        }

        float pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
        bool active = true;
        g_felling.log_pose(tree.id, pos, rot, active);
        bool standing = false;
        {
            const std::vector<worldgen::TreeInstance>& s2 = g_renderer.tree_field().standing();
            for (size_t i = 0; i < s2.size(); ++i) if (s2[i].id == tree.id) standing = true;
        }
        const float stop_at = min_axis;
        const float bark = trunk_r * 0.9f + 0.35f;
        const bool blocked = stop_at > bark - 0.08f;
        if (frames == 0) std::fprintf(f, "VOID RUN: no frames rendered.\n");
        std::fprintf(f, "\n1. walking into the trunk: closest approach of the feet to its axis %.2f m,\n"
                        "   bark plus capsule %.2f m: %s  (%zu trunk colliders round the player)\n",
                     stop_at, bark, blocked ? "BLOCKED -- collision holds" : "WALKED THROUGH", colliders_seen);
        std::fprintf(f, "   character contacts while walking: up to %d, of them props %d; standing when\n"
                        "   the walk began: %s; frames on the ground %llu\n",
                     max_contacts, max_prop_contacts, grounded_at_walk ? "yes" : "NO -- a void walk",
                     grounded_frames);
        std::fprintf(f, "2. swings to fell: %d of %d needed: %s\n", swings, need, felled ? "felled" : "NOT FELLED");
        std::fprintf(f, "   particles the game's own emitters threw: %d wood chips at the bite,\n"
                        "   %d of grit where a chip landed (the on_hit chain), and %d blades of\n"
                        "   turf torn up where the tree came down. The DUST a landing used to\n"
                        "   raise is gone: see felling.cpp -- hard alpha cannot draw a cloud\n"
                        "   anyone believes, so it waits for soft alpha\n",
                     max_chips, max_grit, max_turf);
        std::fprintf(f, "3. the log: tipped to %.0f degrees, %s, deepest a trunk midpoint went below the\n"
                        "   ground %.2f m (negative: it lies on it)\n",
                     max_tilt, rested ? "came to rest" : "STILL MOVING after 16 s", mid_sink);
        if (rested) std::fprintf(f, "   rested %.1f s after the last swing\n", rested_at);
        std::fprintf(f, "   it pivots on its stump: the butt drifted %.3f m while under 20 degrees;\n"
                        "   reached 10 degrees at %.1f s, 45 at %.1f s, 80 at %.1f s\n",
                     butt_drift, t10, t45, t80);
        if (shed_at >= 0.0)
            std::fprintf(f, "   the crown broke off at %.1f s, %.0f degrees over --"
                            " the first thing it met\n", shed_at, shed_tilt);
        else
            std::fprintf(f, "   the crown NEVER came off\n");
        std::fprintf(f, "   in the landing still: %d blades of turf (%d within 30 m of that\n"
                        "   camera) and %d of grit alive\n",
                     dust_shot_cloud, dust_shot_near, dust_shot_puff);
        std::fprintf(f, "   build/fell_crown.bmp and fell_land.bmp are one camera 0.4 s apart,\n"
                        "   the contact and what it threw: only the second can hold any of it\n");
        std::fprintf(f, "   still standing in the tree field: %s\n", standing ? "YES -- FAIL" : "no");
        std::fprintf(f, "frames %llu, felled trees %zu, physics props %zu\n", frames, g_felling.felled(),
                     g_physics.prop_count());
        {
            float lin = 0.0f, ang = 0.0f;
            g_felling.piece_motion(tree.id, lin, ang);
            std::fprintf(f, "   the log is going %.3f m/s and turning %.3f rad/s; "
                            "%zu pieces, %zu debris\n",
                         lin, ang, g_felling.pieces(), g_felling.debris());
            const engine::TreeFelling::DebrisStats& ds = g_felling.debris_stats();
            std::fprintf(f, "   the crown: %d clumps stopped, %.1f m from where they came off "
                            "on average\n              (worst %.1f m), after %.1f s\n",
                         ds.stopped, ds.mean_travel(), ds.travel_max, ds.mean_stop_s());
        }
        // The crown must come off ON THE WAY DOWN, not at the shed_after_s
        // timer: that is the difference between a tree landing on its
        // branches and a log lying still that remembers to drop them.
        // ...AND THE EMITTERS THE GAME OWNS FIRED. Asserted, not printed:
        // these are what a player actually sees of the whole layer, and
        // they went silent with every other check in the engine green --
        // because the only thing that drew particles was a test that
        // emitted them itself.
        std::fprintf(f, "   (asserted: the axe throws chips, and a tree coming down raises dust)\n");
        const bool fall_pass = grounded_at_walk && blocked && felled && max_tilt > 60.0f && rested &&
                               mid_sink < 0.6f && !standing && max_chips > 0 && max_grit > 0 && max_turf > 0 &&
                               shed_at >= 0.0 && shed_at < double(g_items.logs.shed_after_s);
        if (!fall_pass) verdict_fail = 1;

        if (do_save) {
            std::string err;
            const bool ok = g_felling.save("build/trees.bin", wg.field_id(), err);
            if (FILE* pf = std::fopen("build/fell_pose.txt", "w")) {
                std::fprintf(pf, "%u %.6f %.6f %.6f %.7f %.7f %.7f %.7f\n", tree.id, pos[0], pos[1], pos[2],
                             rot[0], rot[1], rot[2], rot[3]);
                std::fclose(pf);
            }
            std::fprintf(f, "saved to build/trees.bin: %s\n", ok ? "ok" : err.c_str());
        }

        // 4-8. What a felled tree is worth. The log can be shoved (barely),
        // chopped through into two halves, and a half chopped through into
        // rounds that E picks up -- and a round, being a fraction of the
        // weight, shifts where the whole log would not. The save above holds
        // the WHOLE log, so --fell-verify still finds it where it rested.
        int split_swings = 0, billet_swings = 0, billets_made = 0, wood_made = 0, wood_taken = 0;
        bool split_ok = false, billet_ok = false, pick_ok = false, push_ok = false;
        float log_moved = 0.0f, log_spent = 0.0f, log_mass = 0.0f, log_len = 0.0f;
        float round_moved = 0.0f, round_mass = 0.0f, round_len = 0.0f;
        int log_bumps = 0, round_bumps = 0, log_lean = 0;
        float log_lean_moved = 0.0f, round_walk = 0.0f, round_jog = 0.0f, round_sprint = 0.0f;
        {
            float tsim = 20.0f;
            // One simulated frame: physics, the felling layer and a draw, at
            // a fixed step, so the run does not depend on the frame rate.
            auto step = [&](float dt_s, float vx, float vz) {
                tsim += dt_s;
                sync_physics_terrain();
                sync_sea(tsim);
                push_frame(dt_s);
                g_physics.update(dt_s, vx, vz, false, 0.0f);
                g_physics.character_position(g_feet);
                // The player is a thing a log can hit, through all of the
                // shoving: walking into firewood hands the log momentum
                // (physics_world.h's bumps), and it must not hand the
                // player any back. Phase 9 reports what it cost them.
                g_felling.set_player(g_feet, 2.0f * g_physics.character_half_extent(),
                                     g_physics.character_radius());
                g_felling.update(g_feet[0], g_feet[2], dt_s);
                // The wood a billeted log leaves on the ground, and the
                // bundles' own frame: the window loop's own call, so this
                // test exercises the caller and not just the layer.
                drops_frame(dt_s);
                frame(tsim);
            };
            auto settle = [&](float seconds) {
                for (float e = 0.0f; e < seconds; e += 1.0f / 60.0f) step(1.0f / 60.0f, 0.0f, 0.0f);
            };
            // Stand beside a piece of this tree and look at its middle. Its
            // capsule comes from shapes(), which is what the navmesh reads.
            auto look_at = [&](int which, float eye[3], float dir[3]) -> bool {
                std::vector<engine::TreeFelling::Shape> sh;
                g_felling.shapes(sh);
                int seen = 0;
                for (size_t i = 0; i < sh.size(); ++i) {
                    if (!sh[i].capsule) continue;
                    if (seen++ != which) continue;
                    float mid[3];
                    for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sh[i].a[k] + sh[i].b[k]);
                    eye[0] = mid[0] + 1.6f;
                    eye[2] = mid[2];
                    eye[1] = mid[1] + 1.2f;
                    for (int k = 0; k < 3; ++k) dir[k] = mid[k] - eye[k];
                    const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    if (dl < 1e-3f) return false;
                    for (int k = 0; k < 3; ++k) dir[k] /= dl;
                    return true;
                }
                return false;
            };
            // The longest or the shortest piece lying about: before the log
            // is cut up that is the log, afterwards a half and a round.
            float piece_r = 0.2f;
            auto find_piece = [&](bool longest, uint64_t& key, float mid[3], float dir[3],
                                  float& len) -> bool {
                std::vector<engine::TreeFelling::Shape> sh;
                g_felling.shapes(sh);
                bool got = false;
                float best = longest ? -1.0f : 1e9f;
                for (size_t i = 0; i < sh.size(); ++i) {
                    if (!sh[i].capsule) continue;
                    float d[3];
                    for (int k = 0; k < 3; ++k) d[k] = sh[i].b[k] - sh[i].a[k];
                    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    if (longest ? (l <= best) : (l >= best)) continue;
                    best = l;
                    key = sh[i].id;
                    len = l;
                    piece_r = sh[i].r;
                    for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sh[i].a[k] + sh[i].b[k]);
                    // Square to its length, on the horizontal: straight at
                    // its side is the only direction that could roll it.
                    const float hl = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                    if (hl > 1e-3f) { dir[0] = -d[2] / hl; dir[1] = 0.0f; dir[2] = d[0] / hl; }
                    else { dir[0] = 1.0f; dir[1] = 0.0f; dir[2] = 0.0f; }
                    got = true;
                }
                return got;
            };
            auto piece_mid = [&](uint64_t key, float mid[3]) -> bool {
                std::vector<engine::TreeFelling::Shape> sh;
                g_felling.shapes(sh);
                for (size_t i = 0; i < sh.size(); ++i) {
                    if (!sh[i].capsule || sh[i].id != key) continue;
                    for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sh[i].a[k] + sh[i].b[k]);
                    return true;
                }
                return false;
            };
            // Walk into a piece for `seconds` and see what gives. The
            // survival layer is switched on for this -- the window loop is
            // what normally runs it -- so the heave's cost can be measured.
            // Walking INTO a piece, n times, backing off between: the
            // deterministic half of shoving, because every run starts from
            // the same stand-off at the same gait and the ground only gets
            // to decide how far the piece then slides. (Leaning on one for
            // three seconds and seeing whether the terrain helped never
            // was: it passed three runs in five.)
            auto bump_run = [&](bool longest, float gait, int times, float& moved, int& landed,
                                float& mass, float& len, float& speed) -> bool {
                uint64_t key = 0;
                float mid[3], dir[3], first[3];
                if (!find_piece(longest, key, mid, dir, len)) return false;
                if (!piece_mid(key, first)) return false;
                landed = 0;
                mass = 0.0f;
                speed = 0.0f;
                for (int i = 0; i < times; ++i) {
                    if (!find_piece(longest, key, mid, dir, len)) break;
                    // Back off far enough to be up to speed on arrival.
                    const float reach = piece_r + 0.45f + 0.35f * gait;
                    const float stand[3] = {mid[0] - dir[0] * reach, 0.0f, mid[2] - dir[2] * reach};
                    g_physics.place_character(stand[0], wg.height(stand[0], stand[2]) + 0.4f, stand[2]);
                    settle(0.35f);
                    for (float e = 0.0f; e < 1.0f; e += 1.0f / 60.0f) {
                        step(1.0f / 60.0f, dir[0] * gait, dir[2] * gait);
                        bool got = false;
                        for (const engine::PhysicsWorld::Bump& b : g_physics.bumps()) {
                            ++landed;
                            mass = b.mass;
                            speed = b.speed;
                            got = true;
                        }
                        // Stop pushing the moment it connects. Holding
                        // forward into a log a third of a metre across
                        // CLIMBS it -- Jolt's step-up is 0.4 m and
                        // clambering is allowed -- which is a different
                        // mechanic and was swallowing the jog's knock
                        // entirely now that the subject is a 3.4 m half
                        // rather than a short round.
                        if (got) break;
                    }
                    settle(0.6f);           // let it slide to a stop
                }
                float after[3];
                if (!piece_mid(key, after)) return false;
                const float dx = after[0] - first[0], dz = after[2] - first[2];
                moved = std::sqrt(dx * dx + dz * dz);
                return true;
            };
            // ... and the sustained heave, which is a different regime and
            // still earns its stamina against anything too big to clamber.
            auto lean_on = [&](bool longest, float seconds, float& moved, float& spent,
                               int& leaning) -> bool {
                uint64_t key = 0;
                float mid[3], dir[3], len = 0.0f;
                if (!find_piece(longest, key, mid, dir, len)) return false;
                const float reach = piece_r + 0.60f;
                const float stand[3] = {mid[0] - dir[0] * reach, 0.0f, mid[2] - dir[2] * reach};
                g_physics.place_character(stand[0], wg.height(stand[0], stand[2]) + 0.4f, stand[2]);
                const bool was_running = g_surv_run;
                g_surv_run = true;
                settle(0.5f);
                float before[3];
                if (!piece_mid(key, before)) { g_surv_run = was_running; return false; }
                g_surv.new_game(14.0f);            // a full bar to measure against
                const float stam0 = g_surv.stamina();
                leaning = 0;
                for (float e = 0.0f; e < seconds; e += 1.0f / 60.0f) {
                    step(1.0f / 60.0f, dir[0] * 2.0f, dir[2] * 2.0f);
                    if (g_physics.push().on) ++leaning;
                }
                float after[3];
                const bool ok = piece_mid(key, after);
                if (ok) {
                    const float dx = after[0] - before[0], dz = after[2] - before[2];
                    moved = std::sqrt(dx * dx + dz * dz);
                }
                spent = stam0 - g_surv.stamina();
                g_surv_run = was_running;
                return ok;
            };

            // 4. The whole bole: jogged into six times, then leaned on.
            // Three hundred kilos takes a knock and barely notices, and
            // leaning on it costs stamina and gets nowhere.
            float log_speed = 0.0f;
            const bool got_log = bump_run(true, 5.0f, 6, log_moved, log_bumps, log_mass, log_len,
                                          log_speed);
            const bool leaned = lean_on(true, 2.0f, log_lean_moved, log_spent, log_lean);
            std::fprintf(f, "4. the whole bole, %.1f m and %.0f kg: jogged into %d times at %.1f m/s\n"
                            "   it went %.2f m in all (%.0f N s a knock); leaned on for 2 s it went\n"
                            "   %.2f m for %.0f stamina, %d frames of contact (heave %.0f N)\n",
                         log_len, log_mass, log_bumps, log_speed, log_moved,
                         70.0f * log_speed * g_items.tuning.bump_transfer,
                         log_lean_moved, log_spent, log_lean, g_items.tuning.heave_newtons);

            const float axe = g_felling.tuning().chop_damage;
            engine::TreeFelling::Blow b;
            float eye[3], dir[3];
            // 5. The whole log, chopped through.
            for (int i = 0; i < 40 && !split_ok; ++i) {
                if (!look_at(0, eye, dir)) break;
                const int r = g_felling.chop(eye, dir, tsim, axe, &b);
                if (r == engine::TreeFelling::kChopNothing) break;
                ++split_swings;
                if (r == engine::TreeFelling::kChopSplit) split_ok = true;
                settle(0.25f);
            }
            settle(1.5f);
            const size_t after_split = g_felling.pieces();
            std::fprintf(f, "5. the log, chopped through: %d swings, %zu pieces (two halves wanted): %s\n",
                         split_swings, after_split, split_ok && after_split == 2 ? "SPLIT" : "FAILED");
            split_ok = split_ok && after_split == 2;

            // 6. One half, chopped through: rounds of firewood.
            for (int i = 0; i < 40 && !billet_ok; ++i) {
                if (!look_at(0, eye, dir)) break;
                const int r = g_felling.chop(eye, dir, tsim, axe, &b);
                if (r == engine::TreeFelling::kChopNothing) break;
                ++billet_swings;
                if (r == engine::TreeFelling::kChopBilleted) { billet_ok = true; wood_made = b.wood; }
                settle(0.25f);
            }
            settle(1.5f);
            // The rounds themselves are gone by now: a billeted log leaves
            // BUNDLES OF WOOD, not rounds (ADR-009 decision 12b), and the
            // rounds fade out over kBilletFade. So what is counted is what
            // is lying on the ground, which is also what the player sees.
            billets_made = int(g_renderer.drops().drops().size());
            // A bundle is a STATIC prop, not scenery and not a loose body:
            // a ray straight down onto it must hit a prop, the way the
            // rocks' probe does in --walk. Without this nothing would
            // notice if the collider stopped being made.
            bool bundle_solid = false;
            float bundle_hit = -1.0f;
            if (!g_renderer.drops().drops().empty()) {
                const engine::Drops::Drop& b0 = g_renderer.drops().drops()[0];
                const float from[3] = {b0.pos[0], b0.pos[1] + 1.0f, b0.pos[2]};
                const float down[3] = {0.0f, -1.0f, 0.0f};
                int prop = 0;
                bundle_hit = g_physics.probe_ray(from, down, 1.6f, prop);
                bundle_solid = bundle_hit > 0.0f && prop != 0 && bundle_hit < 1.0f;
            }
            std::fprintf(f, "6. a half, chopped through: %d swings, %d bundles of wood worth %d wood "
                            "(%zu trunk pieces left, the other half): %s\n"
                            "   a ray down onto a bundle hits a static prop %.2f m down "
                            "(it is %.2f m over the ground): %s\n",
                         billet_swings, billets_made, wood_made, g_felling.pieces(),
                         billet_ok ? "FIREWOOD" : "FAILED",
                         bundle_hit, 1.0f, bundle_solid ? "solid" : "NOT SOLID");
            billet_ok = billet_ok && billets_made >= 2 && wood_made >= 1 && g_felling.pieces() == 1 &&
                        bundle_solid;

            // 7. E on a bundle: it goes, and the wood is in the inventory.
            // Aimed as the player aims it -- the camera stood off the
            // bundle and Drops::aim run from the eye -- not take() called
            // behind the aim, which would prove the layer and not the
            // reach.
            int bundles_before = 0;
            {
                const int item = g_items.find(g_felling.tuning().wood_item);
                const int had = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
                bundles_before = int(g_renderer.drops().drops().size());
                // Through PICK_UP, the window's own E, with the camera
                // aimed as a player aims it -- not Drops::aim called
                // behind it. The layer already has a test; what has never
                // had one is the caller, and that is exactly how the
                // particles went silent with every check green.
                std::string prompt_seen;
                const bool was_captured = g_captured;
                g_captured = true;                     // update_prompt only runs captured
                for (int w = 0; w < 8 && wood_taken == 0; ++w) {
                    if (w >= int(g_renderer.drops().drops().size())) break;
                    const float tgt[3] = {g_renderer.drops().drops()[size_t(w)].pos[0],
                                          g_renderer.drops().drops()[size_t(w)].pos[1],
                                          g_renderer.drops().drops()[size_t(w)].pos[2]};
                    // WALK UP TO IT. The reach is measured from the
                    // player's head (chop_origin), not from the camera,
                    // which in third person is four metres further back --
                    // so moving only the camera proves nothing and was the
                    // first thing this check caught.
                    const float stand[3] = {tgt[0] + 0.95f, 0.0f, tgt[2] + 0.95f};
                    g_physics.place_character(stand[0], wg.height(stand[0], stand[2]) + 0.5f, stand[2]);
                    settle(0.5f);
                    float head[3];
                    chop_origin(head);
                    for (int k = 0; k < 3; ++k) dir[k] = tgt[k] - head[k];
                    const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    for (int k = 0; k < 3; ++k) dir[k] /= dl;
                    g_camera.yaw = std::atan2(dir[0], dir[2]);
                    g_camera.pitch = std::asin(dir[1]);
                    // THIRD PERSON, which is how the game opens: the eye
                    // is g_cam_dist BEHIND the player, so a bundle at
                    // their feet is five metres along the camera's ray
                    // while being one from their hand. Putting the camera
                    // at the head instead is first person, and a check
                    // written that way passed while the thing could not
                    // be picked up in play at all.
                    g_camera.x = head[0] - dir[0] * g_cam_dist;
                    g_camera.y = head[1] - dir[1] * g_cam_dist;
                    g_camera.z = head[2] - dir[2] * g_cam_dist;
                    const int before_pick = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
                    update_prompt();
                    if (prompt_seen.empty()) prompt_seen = g_prompt;
                    pick_up();
                    const int after_pick = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
                    wood_taken = after_pick - before_pick;
                }
                g_captured = was_captured;
                settle(0.5f);
                const int now = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
                const int left = int(g_renderer.drops().drops().size());
                pick_ok = wood_taken > 0 && (!g_surv_ok || now - had == wood_taken) &&
                          left == bundles_before - 1;
                // ... and the bundles through a save: they are world state
                // now, like the edits and the felled trees, and nothing
                // else would notice if the format drifted.
                engine::Drops dcheck;
                std::string derr;
                bool dmis = false;
                const bool saved = g_renderer.drops().save("build/fell_drops.bin", wg.field_id(), derr);
                const bool rt = saved &&
                                dcheck.load("build/fell_drops.bin", wg.field_id(), derr, dmis) &&
                                dcheck.drops().size() == g_renderer.drops().drops().size() &&
                                !dcheck.drops().empty() &&
                                dcheck.drops()[0].count == g_renderer.drops().drops()[0].count;
                // The prompt is what a player sees before they press E, so
                // it is asserted too: a bundle you cannot aim at, with a
                // silent crosshair, is the failure this phase exists for.
                const bool prompted = prompt_seen.find("[E]") != std::string::npos &&
                                      prompt_seen.find("ood") != std::string::npos;
                // ... and it was a THIRD-PERSON eye. Asserted, because the
                // bug this phase exists for only happens when the camera
                // is behind the player, and a check that quietly became
                // first person would go green with the game broken.
                const bool third = g_cam_dist > 1.0f;
                pick_ok = pick_ok && rt && prompted && third;
                std::fprintf(f, "7. E on a bundle, through the window's own pick_up, from a\n"
                                "   third-person eye %.1f m behind the player: the crosshair said\n"
                                "   \"%s\"; +%d %s in the inventory (%d -> %d),\n"
                                "   %d bundles left of %d, %zu back through a save: %s\n",
                             g_cam_dist, prompt_seen.c_str(),
                             wood_taken, item >= 0 ? g_items[item].name.c_str() : "wood", had, now,
                             left, bundles_before, dcheck.drops().size(),
                             pick_ok ? "picked up" : "FAILED");
            }

            // 8. A PIECE of the log, walked into at each of the three
            // gaits -- the remaining half, since the rounds are wood on
            // the ground now (ADR-009 decision 12b) and a bundle is not a
            // body to shove. The
            // distance goes as the SQUARE of the approach speed, because
            // the impulse is linear in it and the slide that follows is
            // v^2 / 2a -- so a walk barely marks it and a sprint sends it.
            float sp_w = 0.0f, sp_j = 0.0f, sp_s = 0.0f;
            int bw = 0, bj = 0, bs = 0;
            const bool got_w = bump_run(false, 1.4f, 2, round_walk, bw, round_mass, round_len, sp_w);
            const bool got_j = bump_run(false, 5.0f, 2, round_jog, bj, round_mass, round_len, sp_j);
            const bool got_s = bump_run(false, 8.0f, 2, round_sprint, bs, round_mass, round_len, sp_s);
            const bool got_round = got_w && got_j && got_s;
            round_bumps = bw + bj + bs;
            round_moved = round_walk + round_jog + round_sprint;
            std::fprintf(f, "8. a piece, %.1f m and %.0f kg, walked into twice at each gait:\n"
                            "   walk %.2f m (%d knocks), jog %.2f m (%d), sprint %.2f m (%d)\n",
                         round_len, round_mass, round_walk, bw, round_jog, bj, round_sprint, bs);
            // What the arithmetic says each knock should be worth: the
            // impulse over the mass, then stopped by the prism's rolling
            // threshold (tan(pi/8) g) or by sliding friction (mu g).
            {
                const float m = round_mass > 1.0f ? round_mass : 1.0f;
                const float roll_a = 0.414f * 9.81f, slide_a = 0.7f * 9.81f;
                for (int k = 0; k < 3; ++k) {
                    const float v = k == 0 ? 1.4f : (k == 1 ? 5.0f : 8.0f);
                    const float dv = 70.0f * v * g_items.tuning.bump_transfer / m;
                    std::fprintf(f, "   %-6s a knock is %5.0f N s -> %.2f m/s -> %.2f m rolling, "
                                    "%.2f m sliding\n",
                                 k == 0 ? "walk" : (k == 1 ? "jog" : "sprint"),
                                 70.0f * v * g_items.tuning.bump_transfer, dv,
                                 dv * dv / (2.0f * roll_a), dv * dv / (2.0f * slide_a));
                }
            }
            // What is asserted: that every walk-in lands a knock, that the
            // knocks move the round and that they scale with the approach
            // -- and that the same six knocks barely trouble a bole three
            // times its weight. How far a piece then slides is the
            // ground's business, so the margins are wide on purpose.
            // Per KNOCK, not per attempt: a sprint sends the round metres
            // away and the next run-up can slide past its end, so one of
            // the two is allowed to miss.
            const bool landed = log_bumps >= 5 && bw >= 2 && bj >= 2 && bs >= 1;
            const float per_w = bw ? round_walk / float(bw) : 0.0f;
            const float per_j = bj ? round_jog / float(bj) : 0.0f;
            const float per_s = bs ? round_sprint / float(bs) : 0.0f;
            const bool scales = per_s > per_j && per_j > per_w;
            // PER KNOCK, not per attempt. Phase 4 lands six on the bole and
            // this lands two on a piece, so the totals answer different
            // questions -- they only agreed while this phase bumped a
            // 111 kg round, and a half is 191 kg. What is meant is that the
            // lighter piece shifts where the whole log hardly does.
            const float per_log = log_bumps ? log_moved / float(log_bumps) : 0.0f;
            const bool gradient = per_j > per_log * 1.5f;
            // The sustained heave is NOT asserted here: this tree's bole is
            // 0.33 m across, so the player climbs it rather than leaning on
            // it, which is now allowed. It still earns its stamina against
            // something too tall to clamber -- a big oak's bole is 0.7 m --
            // and the line above reports what little it got here.
            push_ok = got_log && got_round && leaned && landed && scales && gradient &&
                      round_moved > 0.3f;
            std::fprintf(f, "   per knock: walk %.2f m, jog %.2f m, sprint %.2f m "
                            "(the whole bole: %.2f m)\n"
                            "   every walk-in landed a knock %s, they scale with the gait %s, and\n"
                            "   a jog shifts this piece far more than the whole bole %s: %s\n",
                         per_w, per_j, per_s, per_log,
                         landed ? "yes" : "NO", scales ? "yes" : "NO", gradient ? "yes" : "NO",
                         push_ok ? "yes" : "FAILED");

            // The firewood, from where the player stood to pick it up.
            if (look_at(0, eye, dir)) {
                engine::Camera c = g_camera;
                c.x = eye[0] + 2.0f; c.y = eye[1] + 1.0f; c.z = eye[2] + 2.0f;
                c.yaw = std::atan2(eye[0] - c.x, eye[2] - c.z);
                c.pitch = -0.45f;
                RECT cr;
                GetClientRect(hwnd, &cr);
                engine::ViewConstants v = {};
                fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
                std::string err;
                g_renderer.capture(v, "build/fell_wood.bmp", err);
            }
            // ... and ONE BUNDLE, close enough to judge. The wide shot has
            // it four pixels across, which is no way to look at the thing
            // a player walks up to.
            if (!g_renderer.drops().drops().empty()) {
                const engine::Drops::Drop& b = g_renderer.drops().drops()[0];
                engine::Camera c = g_camera;
                c.x = b.pos[0] + 1.45f; c.y = b.pos[1] + 0.95f; c.z = b.pos[2] + 1.45f;
                c.yaw = std::atan2(b.pos[0] - c.x, b.pos[2] - c.z);
                c.pitch = -0.52f;
                RECT cr;
                GetClientRect(hwnd, &cr);
                engine::ViewConstants v = {};
                fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
                std::string err;
                g_renderer.capture(v, "build/fell_bundle.bmp", err);
                std::fprintf(f, "   build/fell_bundle.bmp is one bundle up close (%d wood)\n", b.count);
            }
        }
        if (!(split_ok && billet_ok && pick_ok && push_ok)) verdict_fail = 1;

        // 9. STANDING IN THE WAY. A tree that comes down on the woodcutter
        //    hits them with the blow it would have dealt a sapling -- the
        //    mass its body met at the point that touched, the closing speed
        //    there, impact_per_chop joules to a chop (felling.h) -- and the
        //    axe's currency is the player's, so a crown is worth several
        //    times a fresh one's health. Dying to the first tree you fell
        //    is a rite of passage.
        bool crush_ok = false;
        float t9 = 30.0f;   // phases 4-8 kept their own clock inside their block
        {
            // Another tree near the first, big enough to matter, with a
            // direction it can go in where there is room to stand at the
            // reach of its crown and the ground is not a cliff.
            const std::vector<worldgen::TreeInstance> now = g_renderer.tree_field().standing();
            const worldgen::TreeInstance* vic = nullptr;
            float vh = 0.0f, vr = 0.0f, vbase[3] = {0, 0, 0}, vdir[3] = {1, 0, 0};
            float stand[3] = {0, 0, 0}, nearest = 1e30f;
            for (size_t i = 0; i < now.size(); ++i) {
                float b2[3], h2 = 0.0f, r2 = 0.0f;
                int n2 = 0;
                if (!g_felling.tree_info(now[i].id, b2, h2, r2, n2)) continue;
                if (h2 < 10.0f || r2 < 0.15f) continue;
                const float dx = now[i].x - tree.x, dz = now[i].z - tree.z;
                const float d2 = dx * dx + dz * dz;
                if (d2 > 60.0f * 60.0f || d2 >= nearest) continue;
                for (int k = 0; k < 16; ++k) {
                    const float ang = 0.3926991f * float(k);
                    const float ux = std::cos(ang), uz = std::sin(ang);
                    // Under the crown, well out along the trunk, where the
                    // blow is worth something.
                    const float sx = now[i].x + ux * 0.62f * h2, sz = now[i].z + uz * 0.62f * h2;
                    const float g = wg.height(sx, sz);
                    if (std::fabs(g - b2[1]) > 2.0f) continue;
                    bool clear = true;
                    for (size_t j = 0; j < now.size() && clear; ++j) {
                        if (j == i) continue;
                        const float ex = now[j].x - sx, ez = now[j].z - sz;
                        if (ex * ex + ez * ez < 3.0f * 3.0f) clear = false;
                    }
                    if (!clear) continue;
                    nearest = d2;
                    vic = &now[i];
                    vh = h2; vr = r2;
                    for (int c = 0; c < 3; ++c) vbase[c] = b2[c];
                    vdir[0] = ux; vdir[1] = 0.0f; vdir[2] = uz;
                    stand[0] = sx; stand[1] = g; stand[2] = sz;
                    break;
                }
            }
            if (!vic) {
                std::fprintf(f, "9. standing in the way: NO SECOND TREE with room to stand under it\n");
            } else {
                const float ph = 2.0f * g_physics.character_half_extent();
                const float pr = g_physics.character_radius();
                // Everything in the list so far came from phases 4-8, where
                // the player spent twenty seconds walking into logs and
                // shoving them about. None of it should have hurt: a log
                // the player pushes is going AWAY from them.
                float shove_dmg = 0.0f;
                for (size_t i = 0; i < g_felling.player_hits().size(); ++i)
                    shove_dmg += g_felling.player_hits()[i].damage;
                g_felling.clear_player_hits();
                g_physics.place_character(stand[0], stand[1] + 0.05f, stand[2]);
                g_physics.character_position(g_feet);
                const bool dropped = g_felling.fell_toward(vic->id, vdir);
                float worst = 0.0f, worst_mass = 0.0f, worst_speed = 0.0f, total = 0.0f;
                int blows = 0;
                bool shot9 = false;
                for (float e = 0.0f; e < 6.0f; e += 1.0f / 60.0f) {
                    t9 += 1.0f / 60.0f;
                    sync_physics_terrain();
                    sync_sea(t9);
                    // Held where they stand -- a test of the blow, not of
                    // whether the capsule is shoved out of the way.
                    g_physics.place_character(stand[0], stand[1] + 0.05f, stand[2]);
                    g_physics.update(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                    g_physics.character_position(g_feet);
                    g_felling.set_player(g_feet, ph, pr);
                    g_felling.update(g_feet[0], g_feet[2], 1.0f / 60.0f);
                    // Never drained, so felling keeps adding to one entry
                    // per log: the totals are read once it is over.
                    blows = int(g_felling.player_hits().size());
                    if (blows > 0 && !shot9) {
                        // The moment it reaches them, from the side.
                        shot9 = true;
                        engine::Camera c = g_camera;
                        c.x = stand[0] - vdir[2] * 9.0f;
                        c.z = stand[2] + vdir[0] * 9.0f;
                        c.y = wg.height(c.x, c.z) + 2.6f;
                        c.yaw = std::atan2(stand[0] - c.x, stand[2] - c.z);
                        c.pitch = -0.05f;
                        RECT cr;
                        GetClientRect(hwnd, &cr);
                        engine::ViewConstants v = {};
                        fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), t9, v);
                        std::string err;
                        g_renderer.capture(v, "build/fell_crush.bmp", err);
                    }
                    frame(t9);
                }
                const std::vector<engine::TreeFelling::PlayerHit>& hs = g_felling.player_hits();
                for (size_t i = 0; i < hs.size(); ++i) {
                    total += hs[i].damage;
                    if (hs[i].energy <= worst) continue;
                    worst = hs[i].energy;
                    worst_mass = hs[i].mass;
                    worst_speed = hs[i].speed;
                }
                const float base_hp = g_items.tuning.base_health;
                crush_ok = blows > 0 && total > 0.0f && shove_dmg <= 0.0f;
                std::fprintf(f, "9. standing in the way: a %.1f m tree (%08x) felled onto the player\n"
                                "   %.1f m out along it, %s\n",
                             vh, vic->id, 0.62f * vh, dropped ? "cut" : "NOT CUT");
                std::fprintf(f, "   %d log%s hit them: hardest %.1f m/s on %.0f kg = %.0f J; %.0f damage in all,\n"
                                "   against a fresh player's %.0f health -- %s\n",
                             blows, blows == 1 ? "" : "s", worst_speed, worst_mass, worst, total, base_hp,
                             total >= base_hp ? "IT KILLS THEM" : "they live");
                std::fprintf(f, "   the twenty seconds of shoving logs about before this cost them\n"
                                "   %.0f damage (0 wanted: a log the player pushes goes AWAY from them)\n"
                                "   build/fell_crush.bmp\n", shove_dmg);
            }
        }
        if (!crush_ok) verdict_fail = 1;

        // A picture of it: from 10 m back, looking at the log's middle.
        {
            const float ux = 2.0f * (rot[0] * rot[1] - rot[3] * rot[2]);
            const float uz = 2.0f * (rot[1] * rot[2] + rot[3] * rot[0]);
            const float mx = pos[0] + ux * 0.4f * height, mz = pos[2] + uz * 0.4f * height;
            engine::Camera c = g_camera;
            c.x = mx - 9.0f; c.z = mz - 9.0f;
            c.y = wg.height(c.x, c.z) + 3.5f;
            c.yaw = std::atan2(mx - c.x, mz - c.z);
            c.pitch = -0.22f;
            RECT cr;
            GetClientRect(hwnd, &cr);
            engine::ViewConstants v = {};
            fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), 20.0f, v);
            std::string err;
            g_renderer.capture(v, "build/fell.bmp", err);
        }
        std::fprintf(f, "\n%s\n", verdict_fail ? "FAIL" : "PASS");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return verdict_fail;
    }

    if (std::string(cmdline ? cmdline : "").find("--tab-test") != std::string::npos) {
        // --tab-test: what pressing Tab does in the window. Fly for 4 s with
        // the window loop's physics step running as it does in fly mode,
        // then drop the character in where the camera is -- exactly the Tab
        // handler -- and let it stand for 6 s. A character that ends up
        // under the ground fell through it.
        // Uncapped, so the fly phase's frame time says what the per-frame
        // terrain sync costs while flying.
        g_renderer.set_vsync(false);
        g_walk = false;
        const engine::WorldGpu& wg = g_renderer.world();
        double fly_ms_sum = 0.0;
        unsigned long long fly_frames = 0;
        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 40.0f;
        g_camera.yaw = 1.0f; g_camera.pitch = -0.3f;

        LARGE_INTEGER tf, t0, tp;
        QueryPerformanceFrequency(&tf);
        QueryPerformanceCounter(&t0);
        tp = t0;
        bool dropped = false;
        float drop_y = 0.0f, ground_at_drop = 0.0f;
        size_t bodies_at_drop = 0;
        float feet_min = 1e9f;
        unsigned long long frames = 0, grounded_frames = 0;
        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - t0.QuadPart) / double(tf.QuadPart);
            double dt = double(now.QuadPart - tp.QuadPart) / double(tf.QuadPart);
            tp = now;
            if (dt > 0.1) dt = 0.1;
            if (total >= 10.0) break;

            if (!dropped && total >= 4.0) {
                // The Tab handler, verbatim.
                g_walk = true;
                g_physics.place_character(g_camera.x, g_camera.y, g_camera.z);
                dropped = true;
                drop_y = g_camera.y;
                ground_at_drop = wg.height(g_camera.x, g_camera.z);
                bodies_at_drop = g_physics.body_count();
            }
            if (!g_walk) {
                // Flying: forward at 30 m/s, as a person would before landing.
                g_camera.x += std::sin(g_camera.yaw) * 30.0f * float(dt);
                g_camera.z += std::cos(g_camera.yaw) * 30.0f * float(dt);
                step_window_physics(float(dt), float(total), 0.0f, 0.0f, false, 0.0f);
                if (total > 1.0) { fly_ms_sum += dt * 1000.0; ++fly_frames; }
            } else {
                step_window_physics(float(dt), float(total), 0.0f, 0.0f, false, 0.0f);
                g_camera.x = g_feet[0];
                g_camera.y = g_feet[1] + kEyeAboveFeet;
                g_camera.z = g_feet[2];
                if (g_feet[1] < feet_min) feet_min = g_feet[1];
                if (g_physics.character_grounded()) ++grounded_frames;
            }
            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, float(total), v);
            g_renderer.render(v);
            ++frames;
        }
        const float ground_end = wg.height(g_feet[0], g_feet[2]);
        const bool fell = g_feet[1] < ground_end - 2.0f;
        if (FILE* f = std::fopen("build/tab_test.txt", "w")) {
            if (frames == 0) std::fprintf(f, "VOID RUN: no frames rendered.\n\n");
            std::fprintf(f, "fly 4 s at 30 m/s, press Tab, stand 6 s\n");
            std::fprintf(f, "frames %llu; flying, uncapped: mean %.2f ms over %llu frames\n",
                         frames, fly_frames ? fly_ms_sum / double(fly_frames) : 0.0, fly_frames);
            std::fprintf(f, "dropped from y %.2f over ground %.2f, with %zu terrain bodies in physics\n",
                         drop_y, ground_at_drop, bodies_at_drop);
            std::fprintf(f, "feet at the end %.2f, ground there %.2f, lowest feet %.2f\n",
                         g_feet[1], ground_end, feet_min);
            std::fprintf(f, "frames standing on something: %llu\n", grounded_frames);
            std::fprintf(f, "fell through the world: %s\n", fell ? "YES" : "no");
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return fell ? 1 : 0;
    }

    if (pit_mode) {
        // --dig-water: water is a half-space -- every bit of air under sea
        // level is water -- and this is its look and its check, on dug
        // ground. From the coast nearest spawn:
        //   a pit dug into the beach, undercut on its inland side, opened to
        //   the sea by a channel through the beach (the coast's look:
        //   build/dig_water.bmp, dig_water_top.bmp);
        //   inland, a pit dug 2.5 m under sea level, walled off from the sea:
        //   it must be water to physics, calm (still at sea level), and an eye
        //   in it must be under water;
        //   beside it a pit dug to 0.4 m OVER sea level: dry, and no shore's
        //   wet band on its floor (build/dig_water_inland.bmp shows both).
        // BIOMES_PIT_DREDGE=1 also dredges a strip across the shoreline;
        // BIOMES_PIT_UNDERCUT=<m> sets the undercut's centre under sea level;
        // BIOMES_PIT_PICK="px py ..." names what the coast's still shows at a
        // pixel, through the EDITED density (--pick reads the generated field).
        const engine::WorldGpu& wg = g_renderer.world();
        const float sea = wg.params().sea_level;
        g_renderer.set_vsync(true);
        g_walk = true;
        std::remove("build/dig_water.txt");
        FILE* f = std::fopen("build/dig_water.txt", "w");
        if (!f) return 1;
        // The coast: along a spoke from spawn, land 20 m in, inland ground at
        // least 2 m over sea level from 34 to 62 m in (the inland pits), and
        // 20 m of sea out from the shore.
        float best_rc = 1e9f, dx = 0.0f, dz = 1.0f;
        for (int sp = 0; sp < 72; ++sp) {
            const float a = 6.2831853f * float(sp) / 72.0f;
            const float ux = std::sin(a), uz = std::cos(a);
            auto at = [&](float r) { return wg.height(g_spawn.x + ux * r, g_spawn.z + uz * r); };
            float rc = -1.0f;
            for (float r = 10.0f; r < 4000.0f && r < best_rc; r += 2.0f)
                if (at(r) < sea) { rc = r; break; }
            if (rc < 70.0f || at(rc - 20.0f) < sea + 0.5f) continue;
            bool ok = true;
            for (float s = 3.0f; s <= 20.0f && ok; s += 1.0f) ok = at(rc + s) < sea - 0.3f;
            for (float s = -62.0f; s <= -34.0f && ok; s += 2.0f) ok = at(rc + s) > sea + 2.0f;
            if (!ok) continue;
            best_rc = rc; dx = ux; dz = uz;
        }
        if (best_rc >= 1e9f) {
            std::fprintf(f, "VOID RUN: no coast within 4 km of spawn with land 2 m high 34-62 m inland\n");
            std::fclose(f);
            g_renderer.shutdown();
            g_physics.shutdown();
            return 1;
        }
        auto pt = [&](float s, float side, float out[2]) {
            out[0] = g_spawn.x + dx * (best_rc + s) - dz * side;
            out[1] = g_spawn.z + dz * (best_rc + s) + dx * side;
        };
        auto hgt = [&](float s, float side) { float p[2]; pt(s, side, p); return wg.height(p[0], p[1]); };
        auto dig_at = [&](float s, float side, float y, float r) {
            float p[2];
            pt(s, side, p);
            g_renderer.dig(p[0], y, p[1], r, -4.0f, 1);
        };
        float t = 0.0f;
        const float kDt = 1.0f / 60.0f;
        int drawn = 0;
        auto frame = [&]() {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            sync_physics_terrain();
            sync_sea(t);
            g_physics.update(kDt, 0.0f, 0.0f, false);
            g_physics.character_position(g_feet);
            g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + kEyeAboveFeet; g_camera.z = g_feet[2];
            t += kDt;
            RECT cr;
            GetClientRect(hwnd, &cr);
            if (cr.right - cr.left < 1 || cr.bottom - cr.top < 1) return;
            engine::ViewConstants v = {};
            fill_view(g_camera, float(cr.right - cr.left), float(cr.bottom - cr.top), t, v);
            g_renderer.render(v);
            ++drawn;
        };
        {
            float p[2];
            pt(-12.0f, 12.0f, p);
            g_physics.place_character(p[0], Spawn::above(p[0], p[1]), p[1]);
            for (int i = 0; i < 120; ++i) frame();
        }
        // The coastal pit: 4 m spheres from 16 m inland to 4 m, three rows,
        // centres half a metre over sea level, so their tops break through
        // the beach; an undercut under its inland side; a channel out through
        // the beach into the sea.
        for (float s = -16.0f; s <= -4.0f; s += 2.0f)
            for (float side = -3.0f; side <= 3.0f; side += 3.0f) dig_at(s, side, sea + 0.5f, 4.0f);
        if (std::getenv("BIOMES_PIT_DREDGE"))
            for (float s = -4.0f; s <= 14.0f; s += 2.0f)
                for (float side = -8.0f; side <= 8.0f; side += 2.0f) dig_at(s, side, sea - 0.5f, 2.5f);
        float under_c = 2.5f;   // its ceiling tangent to the water: the waterline's worst case
        if (const char* e = std::getenv("BIOMES_PIT_UNDERCUT")) under_c = float(std::atof(e));
        for (float s = -16.0f; s <= -6.0f; s += 2.0f) dig_at(s, -7.0f, sea - under_c, 2.5f);
        for (float s = -4.0f; s <= 6.0f; s += 1.0f) dig_at(s, 0.0f, sea - 1.5f, 2.0f);
        // The inland pits, 3 m spheres stacked from the floor up through the
        // ground so they are open to the sky: the wet one's floor 2.5 m under
        // sea level at 42 m in, the dry one's 0.4 m over it at 54 m in.
        const float kPR = 3.0f, kWetS = -42.0f, kDryS = -54.0f;
        const float wet_floor = sea - 2.5f, dry_floor = sea + 0.4f;
        auto pit = [&](float s0, float floor_y) {
            for (float s = s0 - 1.5f; s <= s0 + 1.5f; s += 1.5f)
                for (float side = -1.5f; side <= 1.5f; side += 1.5f)
                    for (float y = floor_y + kPR; y <= hgt(s, side) + kPR; y += 1.5f) dig_at(s, side, y, kPR);
        };
        pit(kWetS, wet_floor);
        pit(kDryS, dry_floor);
        // Stand at the rim while the meshes settle.
        {
            float p[2];
            pt(-10.0f, 9.0f, p);
            g_physics.place_character(p[0], Spawn::above(p[0], p[1]) + 1.0f, p[1]);
            for (int i = 0; i < 180; ++i) frame();
        }
        std::fprintf(f, "dig water: coast %.0f m from spawn (%.1f, %.1f) along (%.3f, %.3f); sea level %.2f\n",
                     best_rc, g_spawn.x, g_spawn.z, dx, dz, sea);
        std::fprintf(f, "inland pits: generated ground %.2f m (wet, floor %.2f) and %.2f m (dry, floor %.2f) over sea level\n\n",
                     hgt(kWetS, 0.0f) - sea, wet_floor - sea, hgt(kDryS, 0.0f) - sea, dry_floor - sea);

        // The character placed and stood for 1.5 s: what physics calls it, and
        // how far its water's surface strays from sea level (dug water is still).
        struct Stand { int dry = 0, wet = 0, frames = 0; float stray = 0.0f; };
        auto stand = [&](float s, float side, float y) {
            float p[2];
            pt(s, side, p);
            Stand st;
            g_physics.place_character(p[0], y, p[1]);
            for (int i = 0; i < 90; ++i) {
                frame();
                if (i < 15) continue;
                ++st.frames;
                if (g_physics.medium() == engine::Medium::Dry) ++st.dry; else ++st.wet;
                if (g_physics.sea_present())
                    st.stray = (std::max)(st.stray, std::fabs(g_physics.water_surface() - sea));
            }
            return st;
        };
        bool pass_wet = false, pass_dry = false, pass_chan = false, pass_eye = false;
        {
            const Stand st = stand(kWetS, 0.0f, wet_floor + 0.3f);
            std::fprintf(f, "inland pit 2.5 m under sea level: dry %d, in the water %d of %d; its surface strays %.3f m "
                            "from sea level\n", st.dry, st.wet, st.frames, st.stray);
            pass_wet = st.frames > 0 && st.wet == st.frames && st.stray < 0.02f;
        }
        {
            const Stand st = stand(kDryS, 0.0f, dry_floor + 0.3f);
            std::fprintf(f, "inland pit 0.4 m over sea level: dry %d, in the water %d of %d\n", st.dry, st.wet, st.frames);
            pass_dry = st.frames > 0 && st.dry == st.frames;
        }
        {
            const Stand st = stand(-2.0f, 0.0f, sea - 3.2f);
            std::fprintf(f, "the coastal channel 2 m inland: dry %d, in the water %d of %d; its surface strays %.3f m "
                            "from sea level\n", st.dry, st.wet, st.frames, st.stray);
            pass_chan = st.frames > 0 && st.wet == st.frames && st.stray < 0.02f;
        }
        // The eye a metre under sea level in the inland pit: drawn as under
        // water, and a still looking up at the surface from below.
        {
            float p[2];
            pt(kWetS, 0.0f, p);
            engine::Camera c = g_camera;
            c.x = p[0]; c.z = p[1]; c.y = sea - 1.0f;
            c.yaw = std::atan2(dx, dz);
            c.pitch = 0.5f;
            int under = 0;
            for (int i = 0; i < 8; ++i) {
                sync_sea(t);
                engine::ViewConstants cv = {};
                fill_view(c, g_res_w, g_res_h, t, cv);
                g_renderer.render(cv);
                t += kDt;
                if (g_renderer.camera_underwater()) ++under;
            }
            pass_eye = under == 8;
            std::fprintf(f, "an eye 1 m under sea level in the inland pit: drawn as under water %d of 8 frames, "
                            "%.2f m under the surface\n", under, g_renderer.camera_water_depth());
            engine::ViewConstants cv = {};
            fill_view(c, g_res_w, g_res_h, t, cv);
            std::string e3;
            g_renderer.capture(cv, "build/dig_water_under.bmp", e3);
            std::fprintf(f, "  still: build/dig_water_under.bmp -- --cam %.2f %.2f %.2f %.4f %.2f\n", c.x, c.y, c.z,
                         c.yaw, c.pitch);
        }

        std::string e3;
        engine::ViewConstants cv = {};
        engine::Camera c = g_camera;
        // The inland pits from straight above, clear of the crowns: water
        // standing in the one, a dry floor with no wet band in the other.
        {
            float c0[2];
            pt(0.5f * (kWetS + kDryS), 0.0f, c0);
            c.x = c0[0]; c.z = c0[1];
            c.y = (std::max)(hgt(kWetS, 0.0f), hgt(kDryS, 0.0f)) + 30.0f;
            c.yaw = std::atan2(dx, dz);
            c.pitch = -1.5f;
            const bool trees = g_renderer.trees_on();
            g_renderer.set_trees(false);   // a wood stands over them on the default seed
            fill_view(c, g_res_w, g_res_h, t, cv);
            g_renderer.capture(cv, "build/dig_water_inland.bmp", e3);
            g_renderer.set_trees(trees);
            std::fprintf(f, "\nstill: build/dig_water_inland.bmp (no trees; the wet pit at the top) -- --cam %.2f %.2f "
                            "%.2f %.4f %.2f\n", c.x, c.y, c.z, c.yaw, c.pitch);
            // And inside each, 2 m over its water or its floor, looking down
            // past the far wall's foot.
            const float ss[2] = {kWetS, kDryS};
            const float ys[2] = {sea + 2.0f, dry_floor + 2.0f};
            const char* names[2] = {"build/dig_water_wet.bmp", "build/dig_water_dry.bmp"};
            for (int k = 0; k < 2; ++k) {
                pt(ss[k] - 1.5f, 0.0f, c0);
                c.x = c0[0]; c.z = c0[1]; c.y = ys[k];
                c.pitch = -0.75f;
                fill_view(c, g_res_w, g_res_h, t, cv);
                g_renderer.capture(cv, names[k], e3);
                std::fprintf(f, "still: %s -- --cam %.2f %.2f %.2f %.4f %.2f\n", names[k], c.x, c.y, c.z, c.yaw,
                             c.pitch);
            }
        }
        // The coastal pit and its channel.
        {
            float c0[2], aim[2];
            pt(4.0f, 14.0f, c0);
            pt(-10.0f, -2.0f, aim);
            c.x = c0[0]; c.z = c0[1]; c.y = sea + 12.0f;
            c.yaw = std::atan2(aim[0] - c.x, aim[1] - c.z);
            c.pitch = -0.55f;
            fill_view(c, g_res_w, g_res_h, t, cv);
            g_renderer.capture(cv, "build/dig_water.bmp", e3);
            std::fprintf(f, "still: build/dig_water.bmp -- --cam %.2f %.2f %.2f %.4f %.2f\n", c.x, c.y, c.z, c.yaw,
                         c.pitch);
        }
        // Along the channel from the sea, 3 m up; and an untouched stretch of
        // the same beach at a grazing angle, where a flat sheet at sea level
        // meets ground at sea level (z-fighting would show here).
        {
            float c0[2], aim[2];
            pt(8.0f, 0.0f, c0);
            c.x = c0[0]; c.z = c0[1]; c.y = sea + 3.0f;
            c.yaw = std::atan2(-dx, -dz);
            c.pitch = -0.35f;
            fill_view(c, g_res_w, g_res_h, t, cv);
            g_renderer.capture(cv, "build/dig_water_channel.bmp", e3);
            std::fprintf(f, "still: build/dig_water_channel.bmp -- --cam %.2f %.2f %.2f %.4f %.2f\n", c.x, c.y, c.z,
                         c.yaw, c.pitch);
            pt(2.0f, 22.0f, c0);
            pt(0.0f, 60.0f, aim);
            c.x = c0[0]; c.z = c0[1]; c.y = sea + 1.6f;
            c.yaw = std::atan2(aim[0] - c.x, aim[1] - c.z);
            c.pitch = -0.12f;
            fill_view(c, g_res_w, g_res_h, t, cv);
            g_renderer.capture(cv, "build/dig_water_beach.bmp", e3);
            std::fprintf(f, "still: build/dig_water_beach.bmp -- --cam %.2f %.2f %.2f %.4f %.2f\n", c.x, c.y, c.z,
                         c.yaw, c.pitch);
        }
        if (const char* pk = std::getenv("BIOMES_PIT_PICK")) {
            float fwd[3], right[3], up[3];
            c.basis(fwd, right, up);
            const char* s2 = pk;
            float px = 0.0f, py = 0.0f;
            int used = 0;
            while (std::sscanf(s2, "%f %f%n", &px, &py, &used) == 2) {
                s2 += used;
                const float nx = ((px + 0.5f) / g_res_w) * 2.0f - 1.0f;
                const float ny = 1.0f - ((py + 0.5f) / g_res_h) * 2.0f;
                float d[3];
                for (int k = 0; k < 3; ++k)
                    d[k] = fwd[k] + right[k] * nx * cv.tan_half_fov * cv.aspect + up[k] * ny * cv.tan_half_fov;
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                float t0 = 0.0f, t1 = -1.0f;
                for (float tt = 0.0f; tt < 200.0f; tt += 0.05f) {
                    if (g_renderer.edited_density(c.x + d[0] * tt, c.y + d[1] * tt, c.z + d[2] * tt) > 0.0f) {
                        t1 = tt;
                        break;
                    }
                    t0 = tt;
                }
                if (t1 < 0.0f) { std::fprintf(f, "pick (%.0f, %.0f): no hit\n", px, py); continue; }
                for (int it = 0; it < 30; ++it) {
                    const float tm = 0.5f * (t0 + t1);
                    if (g_renderer.edited_density(c.x + d[0] * tm, c.y + d[1] * tm, c.z + d[2] * tm) > 0.0f) t1 = tm;
                    else t0 = tm;
                }
                const float hx = c.x + d[0] * t1, hy = c.y + d[1] * t1, hz = c.z + d[2] * t1;
                const float S = engine::lod_chunk_size(0);
                const float fx = hx / S - std::floor(hx / S), fz = hz / S - std::floor(hz / S);
                const float fy = hy / S - std::floor(hy / S);
                std::fprintf(f, "pick (%.0f, %.0f): hit (%.2f, %.2f, %.2f) at %.1f m, %.2f m over sea level; "
                             "in its LOD 0 chunk x %.2f y %.2f z %.2f m (of %.0f); generated height %.2f\n",
                             px, py, hx, hy, hz, t1, hy - sea, fx * S, fy * S, fz * S, S, wg.height(hx, hz));
            }
        }
        {
            float top[2];
            pt(-10.0f, -2.0f, top);
            c.x = top[0]; c.z = top[1]; c.y = sea + 22.0f; c.pitch = -1.5f;
            fill_view(c, g_res_w, g_res_h, t, cv);
            g_renderer.capture(cv, "build/dig_water_top.bmp", e3);
        }
        const engine::FrameStats st = g_renderer.stats();
        if (drawn == 0 || st.chunks_classified == 0)
            std::fprintf(f, "\nVOID RUN: %d frames drawn, %llu chunks classified\n", drawn, st.chunks_classified);
        std::fprintf(f, "\ninland pit under sea level is water, still: %s\ninland pit over sea level is dry: %s\n"
                        "coastal channel is water, still: %s\nan eye in the inland pit is under water: %s\n",
                     pass_wet ? "PASS" : "FAIL", pass_dry ? "PASS" : "FAIL", pass_chan ? "PASS" : "FAIL",
                     pass_eye ? "PASS" : "FAIL");
        const bool pass = pass_wet && pass_dry && pass_chan && pass_eye && drawn > 0;
        std::fprintf(f, "%s\n", pass ? "PASS" : "FAIL");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return pass ? 0 : 1;
    }

    if (swim_seconds > 0.0) {
        // --swim: walk off a beach, swim out, turn round, swim back and walk
        // out. The thing being measured is the bug this replaces -- a
        // character walking along the seabed in water over its head -- so the
        // headline number is frames spent standing in deep water, and it is
        // only worth anything beside the count of deep-water frames it is out
        // of.
        const engine::WorldGpu& wg = g_renderer.world();
        const float sea = wg.params().sea_level;
        g_renderer.update_weather(0.0);
        const float state = g_renderer.sea_state();
        // The weather's sea. Under --sea-state the dial is fixed and the sea
        // with it (only the swell's heading wanders, slowly).
        const WwSea& wsea = g_renderer.sea();
        auto surf_at = [&](float x, float z, float t) {
            return ww_water_at(x, z, t, wsea, g_renderer.swash(), sea - wg.height(x, z));
        };
        // "Deep" is deep enough that no trough at this sea state can put the
        // floating feet on the bottom: float depth, plus the full amplitude
        // the trough can fall, plus a metre. Below this, touching the seabed
        // while swimming is legitimate and is not counted.
        const float deep = engine::PhysicsWorld::kFloatDepth +
                           ww_total_amplitude(wsea) + 1.0f;

        // A beach: the nearest coast to SPAWN along any of 72 spokes where
        // the land side is low enough to walk down (under 6 m, 20 m in) and
        // the sea side stays sea and gets deep within 40 m. From the origin
        // until v19: v18's archipelago put the origin in the sea, and every
        // run since found no beach and swam nothing.
        const float ox = g_spawn.x, oz = g_spawn.z;
        auto hgt = [&](float dx, float dz, float r) { return wg.height(ox + dx * r, oz + dz * r); };
        float best_rc = 1e9f, dir_x = 0.0f, dir_z = 1.0f;
        for (int sp = 0; sp < 72; ++sp) {
            const float a = 6.2831853f * float(sp) / 72.0f;
            const float dx = std::sin(a), dz = std::cos(a);
            float rc = -1.0f;
            for (float r = 20.0f; r < 6000.0f && r < best_rc; r += 5.0f) {
                if (hgt(dx, dz, r) < sea) { rc = r; break; }
            }
            if (rc < 0.0f) continue;
            const float land = hgt(dx, dz, rc - 20.0f);
            if (land < sea || land > sea + 6.0f) continue;
            bool open = true;
            for (float r = rc; r <= rc + 70.0f; r += 5.0f) {
                if (hgt(dx, dz, r) >= sea) { open = false; break; }
            }
            if (!open) continue;
            if (sea - hgt(dx, dz, rc + 40.0f) < deep) continue;
            best_rc = rc; dir_x = dx; dir_z = dz;
        }

        FILE* f = std::fopen("build/swim.txt", "w");
        if (best_rc >= 1e9f) {
            if (f) {
                std::fprintf(f, "no beach found within 6 km of spawn that is walkable on\n"
                                "the land side and deeper than %.2f m 40 m out. Nothing was swum.\n",
                             deep);
                std::fclose(f);
            }
            g_renderer.shutdown();
            g_physics.shutdown();
            return 1;
        }

        g_renderer.set_vsync(true);
        g_walk = true;
        const float sx = ox + dir_x * (best_rc - 20.0f), sz = oz + dir_z * (best_rc - 20.0f);
        g_physics.place_character(sx, Spawn::above(sx, sz), sz);
        g_physics.character_position(g_feet);
        const float yaw_out = std::atan2(dir_x, dir_z);
        g_camera.pitch = -0.05f;

        LARGE_INTEGER wfreq, wstart, wprev;
        QueryPerformanceFrequency(&wfreq);
        QueryPerformanceCounter(&wstart);
        wprev = wstart;

        unsigned long long frames = 0, judged = 0;
        unsigned long long n_dry = 0, n_wade = 0, n_swim = 0;
        unsigned long long deep_frames = 0, deep_standing = 0, deep_clear = 0;
        unsigned long long eye_under = 0, fully_under = 0;
        double eye_min = 1e9, eye_max = -1e9, eye_sum = 0.0;
        double flt_min = 1e9, flt_max = -1e9, flt_sum = 0.0;
        double out_max = -1e9, swum = 0.0, deepest_column = 0.0;
        bool shot_taken = false;
        bool returned = false;
        double shot_eye_local = 0.0, shot_eye_sea = 0.0;
        double clamp_lost = 0.0, worst_dt = 0.0;
        engine::Camera shot_cam = g_camera;
        float shot_time = 0.0f;

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - wstart.QuadPart) / double(wfreq.QuadPart);
            const double dt = double(now.QuadPart - wprev.QuadPart) / double(wfreq.QuadPart);
            wprev = now;
            if (total >= swim_seconds) break;
            // PhysicsWorld::update clamps a step to 50 ms, so a slow frame
            // loses simulated time and the character covers less ground than
            // the clock says. One calm run came back short of the beach on
            // 1522 frames where every other run took ~2390; without this
            // number that read as a swimming failure.
            if (dt > 0.05) clamp_lost += dt - 0.05;
            if (dt > worst_dt) worst_dt = dt;

            // Out for the first half, back for the second. Standing still for
            // the first 1.5 s while residency fills, so the walk starts on
            // ground rather than mid-fall.
            const bool back = total >= swim_seconds * 0.5;
            g_camera.yaw = back ? yaw_out + 3.14159265f : yaw_out;
            const float sy = std::sin(g_camera.yaw), cy = std::cos(g_camera.yaw);
            const float spd = total < 1.5 ? 0.0f : 6.0f;
            sync_physics_terrain();
            sync_sea(float(total));
            const float px = g_feet[0], pz = g_feet[2];
            g_physics.update(float(dt), sy * spd, cy * spd, false);
            g_physics.character_position(g_feet);
            // The character swims too (it is drawn only in the second still).
            update_character(float(dt), float(total), sy * spd, cy * spd);

            g_camera.x = g_feet[0];
            g_camera.y = g_feet[1] + kEyeAboveFeet;
            g_camera.z = g_feet[2];

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, float(total), v);
            g_renderer.render(v);
            ++frames;
            if (total < 1.5) continue;
            ++judged;

            const engine::Medium md = g_physics.medium();
            if (md == engine::Medium::Dry) ++n_dry;
            else if (md == engine::Medium::Wading) ++n_wade;
            else ++n_swim;
            if (md == engine::Medium::Swimming) {
                swum += std::sqrt((g_feet[0] - px) * (g_feet[0] - px) +
                                  (g_feet[2] - pz) * (g_feet[2] - pz));
            }

            const double along = double(g_feet[0] - ox) * dir_x + double(g_feet[2] - oz) * dir_z;
            if (along - best_rc > out_max) out_max = along - best_rc;

            const float column = sea - wg.height(g_feet[0], g_feet[2]);
            if (column > deepest_column) deepest_column = column;
            if (column > deep) {
                ++deep_frames;
                // The old behaviour, exactly: standing on the bottom in water
                // over your head. Measured as Jolt's ground contact, not as
                // the medium label -- the first version of this counted
                // "not labelled swimming", and a storm reported 53 failures
                // that were all a swimmer thrown clear of a trough with
                // nothing underneath it at all.
                if (g_physics.character_grounded()) ++deep_standing;
                if (md == engine::Medium::Dry) ++deep_clear;
            }

            if (md == engine::Medium::Swimming && g_physics.sea_present()) {
                const double wy = g_physics.water_surface();
                // Eye against the surface ABOVE the eye, recomputed here
                // rather than reusing the feet's: the same column, but a
                // check that read physics' own number back would be a check
                // of nothing.
                const double eye_y = double(g_feet[1]) + kEyeAboveFeet;
                const double surf = double(sea) +
                    surf_at(g_feet[0], g_feet[2], float(total));
                const double clear = eye_y - surf;
                if (clear < eye_min) eye_min = clear;
                if (clear > eye_max) eye_max = clear;
                eye_sum += clear;
                if (clear < 0.0) ++eye_under;
                // How far under the feet float, against the same surface
                // physics used at the start of the step.
                const double fl = wy - double(g_feet[1]);
                if (fl < flt_min) flt_min = fl;
                if (fl > flt_max) flt_max = fl;
                flt_sum += fl;
                if (g_physics.submersion() >= g_physics.character_height() - 1e-3f)
                    ++fully_under;
            }

            // A first-person frame after the turn, looking back at the beach:
            // the waterline at eye level, which is the thing a screenshot
            // can judge and a number cannot. Taken when the eye is clear of
            // the water -- and, in a sea big enough to have them, in a TROUGH,
            // below still sea level, which is the vantage the water grid
            // could not draw from. The first version shot at the turn
            // whatever was happening, and twice photographed a camera 7 cm
            // under the surface that the report then had to explain.
            const double eye_local = double(g_camera.y) - (double(sea) +
                surf_at(g_camera.x, g_camera.z, float(total)));
            const bool trough_sea = ww_total_amplitude(wsea) > 1.5f;
            const bool vantage = md == engine::Medium::Swimming && eye_local > 0.2 &&
                                 (!trough_sea || double(g_camera.y) < double(sea) - 1.0);
            if (back && !shot_taken && (vantage || total >= swim_seconds * 0.8)) {
                shot_taken = true;
                engine::ViewConstants cv = {};
                fill_view(g_camera, g_res_w, g_res_h, float(total), cv);
                g_renderer.set_mode(engine::Mode::Mesh);
                std::string err;
                g_renderer.capture(cv, "build/swim.bmp", err);
                shot_eye_local = double(g_camera.y) - (double(sea) +
                    surf_at(g_camera.x, g_camera.z, float(total)));
                shot_eye_sea = double(g_camera.y) - double(sea);
                // And the same moment in third person: the swimmer, through
                // the window's camera, 4.5 m back and a little above.
                {
                    const engine::Camera keep = g_camera;
                    g_walk = true;
                    g_cam_dist = g_cam_dist_now = 4.5f;
                    g_camera.pitch = -0.3f;
                    place_walk_camera(0.0f);
                    publish_character();
                    engine::ViewConstants tv = {};
                    fill_view(g_camera, g_res_w, g_res_h, float(total), tv);
                    g_renderer.capture(tv, "build/swim_char.bmp", err);
                    g_renderer.character().set_pose(g_bones, false);
                    g_camera = keep;
                }
                shot_cam = g_camera;
                shot_time = float(total);
            }
        }
        returned = g_physics.medium() == engine::Medium::Dry && g_physics.character_grounded();

        const engine::FrameStats st = g_renderer.stats();
        if (f) {
            // An engine run that never got a window size renders nothing and
            // judges nothing, and its verdicts below would still print.
            if (judged == 0 || st.chunks_classified == 0) {
                std::fprintf(f, "VOID RUN: %llu frames judged, %llu chunks classified."
                                " Nothing below means anything.\n\n",
                             judged, st.chunks_classified);
            }
            std::fprintf(f, "swim off a beach and back, %.1f s, sea state %.2f\n",
                         swim_seconds, state);
            std::fprintf(f, "beach: coast %.0f m from spawn along (%.3f, %.3f), "
                            "start 20 m inland\n", best_rc, dir_x, dir_z);
            std::fprintf(f, "frames %llu, judged %llu (after 1.5 s of streaming)\n",
                         frames, judged);
            std::fprintf(f, "worst frame %.0f ms; simulated time lost to the 50 ms step "
                            "clamp: %.1f s of %.1f\n",
                         worst_dt * 1000.0, clamp_lost, swim_seconds);
            std::fprintf(f, "  dry %llu, wading %llu, swimming %llu\n", n_dry, n_wade, n_swim);
            std::fprintf(f, "furthest out: %.1f m past the coast, deepest column %.1f m\n",
                         out_max, deepest_column);
            std::fprintf(f, "distance swum: %.1f m\n", swum);
            std::fprintf(f, "\n'deep' is a column over %.2f m: float depth %.2f + the sea's "
                            "full amplitude %.2f + 1 m\n",
                         deep, engine::PhysicsWorld::kFloatDepth, ww_total_amplitude(wsea));
            std::fprintf(f, "frames in deep water: %llu\n", deep_frames);
            std::fprintf(f, "  of which standing on the seabed: %llu -> %s\n",
                         deep_standing,
                         deep_frames == 0 ? "NOT TESTED (never reached deep water)"
                                          : (deep_standing == 0 ? "PASS" : "FAIL"));
            std::fprintf(f, "  of which clear of the water entirely (a trough fell away): %llu\n",
                         deep_clear);
            if (n_swim) {
                std::fprintf(f, "\nwhile swimming, against the surface from water_wave.h:\n");
                std::fprintf(f, "  feet below the surface: min %.3f m, mean %.3f m, max %.3f m "
                                "(buoyancy balances at %.2f m)\n",
                             flt_min, flt_sum / double(n_swim), flt_max,
                             engine::PhysicsWorld::kFloatDepth);
                std::fprintf(f, "  eye above the surface:  min %.3f m, mean %.3f m, max %.3f m\n",
                             eye_min, eye_sum / double(n_swim), eye_max);
                std::fprintf(f, "  frames with the eye under: %llu of %llu (%.1f%%)\n",
                             eye_under, n_swim, 100.0 * double(eye_under) / double(n_swim));
                std::fprintf(f, "  frames fully submerged: %llu\n", fully_under);
            }
            std::fprintf(f, "\nback on dry ground at the end: %s%s\n", returned ? "yes" : "NO",
                         !returned && clamp_lost > 2.0
                             ? " -- but the step clamp ate enough time to explain it"
                             : "");
            std::fprintf(f, "chunks classified %llu, physics bodies %zu\n",
                         st.chunks_classified, g_physics.body_count());
            // Which side of the water the eye was on when the picture was
            // taken: a picture of the sea is unreadable without it.
            std::fprintf(f, "shot at the turn: build/swim.bmp, eye %+.2f m from the water above"
                            " it, %+.2f m from still sea level\n",
                         shot_eye_local, shot_eye_sea);
            std::fprintf(f, "  rebuild it: --shot <path> --cam %.2f %.2f %.2f %.4f %.4f"
                            " (water time was %.2f s)\n",
                         shot_cam.x, shot_cam.y, shot_cam.z, shot_cam.yaw, shot_cam.pitch,
                         shot_time);
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (std::string(cmdline ? cmdline : "").find("--pose-sheet") != std::string::npos) {
        // --pose-sheet: the character in fixed poses from fixed cameras, to
        // judge the procedural animation without playing. Stands it at spawn,
        // lets the world and the capsule settle, then for each pose drives
        // the animator to it and writes build/pose_<name>.bmp, and a line
        // per pose to build/pose_sheet.txt.
        g_walk = true;
        g_cam_dist = g_cam_dist_now = 4.5f;
        const float sx = g_spawn.x, sz = g_spawn.z;
        g_physics.place_character(sx, Spawn::above(sx, sz), sz);
        g_physics.character_position(g_feet);
        for (int i = 0; i < 240; ++i) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
            step_window_physics(1.0f / 60.0f, float(i) / 60.0f, 0.0f, 0.0f, false, 0.0f);
            g_camera.x = g_feet[0] - 4.0f; g_camera.y = g_feet[1] + 1.6f; g_camera.z = g_feet[2];
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, float(i) / 60.0f, v);
            g_renderer.render(v);
        }
        // speed: m/s; air / swim: the medium; action: seconds into the axe's
        // swing, -1 none.
        struct Pose { const char* name; float speed; bool air, swim, torch; float action; float phase;
                      float cam_yaw; float cam_pitch; float dist; float pivot; bool crouch; };
        // Camera yaw: the character faces +z (yaw 0); -pi/2 looks along -x,
        // which is from the character's left side; pi looks back at its front.
        const float side = -1.5707963f, front = 3.1415927f, behind = 0.35f;
        const Pose poses[] = {
            {"idle_front", 0.0f, false, false, false, -1.0f, 0.0f, front, -0.05f, 3.2f, 1.0f},
            {"idle_side", 0.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 1.0f},
            {"walk_0", 1.4f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 1.0f},
            {"walk_50", 1.4f, false, false, false, -1.0f, 0.5f, side, -0.05f, 3.2f, 1.0f},
            {"jog_0", 5.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
            {"jog_25", 5.0f, false, false, false, -1.0f, 0.25f, side, -0.05f, 3.4f, 1.0f},
            {"sprint_0", 8.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
            {"sprint_25", 8.0f, false, false, false, -1.0f, 0.25f, side, -0.05f, 3.4f, 1.0f},
            {"jog_front", 5.0f, false, false, false, -1.0f, 0.1f, front, -0.05f, 3.4f, 1.0f},
            {"jump", 0.0f, true, false, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
            {"swim_idle", 0.0f, false, true, false, -1.0f, 0.0f, side, -0.05f, 3.4f, 1.0f},
            {"swim_fwd", 2.0f, false, true, false, -1.0f, 0.3f, side, 0.1f, 3.4f, 1.0f},
            {"torch_idle", 0.0f, false, false, true, -1.0f, 0.0f, front, -0.05f, 3.2f, 1.0f},
            {"torch_jog", 5.0f, false, false, true, -1.0f, 0.3f, side, -0.05f, 3.4f, 1.0f},
            {"chop", 0.0f, false, false, false, 0.55f, 0.0f, front, -0.05f, 3.2f, 1.0f},
            {"third_person", 5.0f, false, false, false, -1.0f, 0.6f, behind, -0.2f, 4.5f, kCamPivot},
            {"crouch_idle", 0.0f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 0.8f, true},
            {"crouch_walk", 1.4f, false, false, false, -1.0f, 0.0f, side, -0.05f, 3.2f, 0.8f, true},
            {"crouch_front", 1.4f, false, false, false, -1.0f, 0.0f, front, -0.05f, 3.2f, 0.8f, true},
        };
        FILE* rf = std::fopen("build/pose_sheet.txt", "w");
        if (rf) std::fprintf(rf, "%s\n%s\nfeet at (%.2f, %.2f, %.2f)\n", g_renderer.character().note().c_str(),
                             g_anim.clips() ? g_anim_lib.note.c_str() : "no clips: the procedural gait",
                             g_feet[0], g_feet[1], g_feet[2]);
        for (const Pose& p : poses) {
            engine::LocomotionInput in;
            in.dt = 0.05f;
            in.speed = p.speed;
            in.grounded = !p.air && !p.swim;
            in.swimming = p.swim;
            in.torch = p.torch;
            in.crouch = p.crouch;
            for (int i = 0; i < 60; ++i) {
                in.time = float(i) * in.dt;
                g_anim.set_phase(p.phase);
                g_anim.update(in);
            }
            g_anim.set_phase(p.phase);
            g_anim.set_action_time(p.action);
            in.dt = 0.0f;
            g_anim.update(in);
            g_char_yaw = 0.0f;
            publish_character();
            engine::Camera c = g_camera;
            c.yaw = p.cam_yaw;
            c.pitch = p.cam_pitch;
            float f[3], r[3], u[3];
            c.basis(f, r, u);
            c.x = g_feet[0] - f[0] * p.dist;
            c.y = g_feet[1] + p.pivot - f[1] * p.dist;
            c.z = g_feet[2] - f[2] * p.dist;
            engine::ViewConstants v = {};
            fill_view(c, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            const std::string path = std::string("build/pose_") + p.name + ".bmp";
            g_renderer.capture(v, path.c_str(), err);
            if (rf) std::fprintf(rf, "%-13s speed %.1f %s phase %.2f: run %.2f air %.2f drop %.3f m%s%s\n", p.name,
                                 p.speed, p.swim ? "swim  " : (p.air ? "air   " : "ground"), g_anim.phase(), g_anim.run_blend(),
                                 g_anim.air_blend(), g_anim.foot_drop(), err.empty() ? "" : " -- ", err.c_str());
        }
        if (rf) std::fclose(rf);
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (walk_seconds > 0.0) {
        // --uncapped measures frame cost at ground level, where the grass is:
        // a flight passes too high for blades to be emitted at all.
        int max_steps = 0;   // grit thrown by the boot, below
        // ...which only a readback can count: without it particle_live_kind
        // returns -1 and the check reads as "never fired" whatever happened.
        g_renderer.set_particle_readback(true);
        const bool walk_uncapped = std::string(cmdline ? cmdline : "").find("--uncapped") != std::string::npos;
        g_renderer.set_vsync(!walk_uncapped);
        std::vector<double> walk_ms;
        g_walk = true;
        g_physics.place_character(g_spawn.x, Spawn::above(g_spawn.x, g_spawn.z), g_spawn.z);
        g_physics.character_position(g_feet);
        g_camera.pitch = -0.2f;
        // --cam-dist <m>: the third-person camera's distance; 0 is the old
        // first-person eye, with no character drawn.
        {
            const std::string wcl = cmdline ? cmdline : "";
            const size_t cd = wcl.find("--cam-dist");
            if (cd != std::string::npos) g_cam_dist = float(std::atof(wcl.c_str() + cd + 10));
            g_cam_dist_now = g_cam_dist;
        }
        g_char_yaw = 0.0f;
        g_have_prev_feet = false;

        LARGE_INTEGER wfreq, wstart, wprev;
        QueryPerformanceFrequency(&wfreq);
        QueryPerformanceCounter(&wstart);
        wprev = wstart;

        unsigned long long frames = 0, airborne = 0, waiting = 0, settled_frames = 0;
        double resid_sum = 0.0, resid_max = 0.0;
        double sink_max = 0.0, hover_max = 0.0, excess_sum = 0.0, excess_max = 0.0;
        unsigned long long steep_frames = 0;
        unsigned long long wet_wading = 0, wet_swimming = 0;
        unsigned long long lod_frames[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        double lod_resid[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        double lod_max[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        double worst_step = 0.0, travelled = 0.0;
        float  last_feet = 0.0f;
        bool   have_last = false;

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - wstart.QuadPart) / double(wfreq.QuadPart);
            const double dt = double(now.QuadPart - wprev.QuadPart) / double(wfreq.QuadPart);
            walk_ms.push_back(dt * 1000.0);
            wprev = now;
            if (total >= walk_seconds) break;

            g_camera.yaw = float(total) * 0.20f;
            const float sy = std::sin(g_camera.yaw), cy = std::cos(g_camera.yaw);
            const float sp = 6.0f;
            sync_physics_terrain();
            const float px = g_feet[0], pz = g_feet[2];
            sync_sea(float(total));
            g_physics.update(float(dt), sy * sp, cy * sp, false);
            g_physics.character_position(g_feet);
            travelled += std::sqrt((g_feet[0] - px) * (g_feet[0] - px) +
                                   (g_feet[2] - pz) * (g_feet[2] - pz));
            // The player as the window has it: the character posed from what
            // physics did, the third-person camera behind it.
            update_character(float(dt), float(total), sy * sp, cy * sp);
            place_walk_camera(float(dt));
            publish_character();

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) continue;
            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, float(total), v);
            g_renderer.render(v);
            {
                const int nst = g_renderer.particle_live_kind("grit");
                if (nst > max_steps) max_steps = nst;
            }

            ++frames;
            // Jolt distinguishes standing from merely touching something, and
            // the difference is what a slope too steep to stand on looks like.
            // Jolt separates three states, and they mean different things:
            // nothing under us at all, standing, and touching a slope too
            // steep to stand on. The terrain reaches about 52 degrees and the
            // character's limit is 50, so the third is expected, not a fault.
            if (!g_physics.character_supported()) ++airborne;
            else if (!g_physics.character_grounded()) ++steep_frames;
            // The walk never set out to reach the sea. If it does, its
            // ground numbers stop being about ground, so say so.
            if (g_physics.medium() == engine::Medium::Wading) ++wet_wading;
            else if (g_physics.medium() == engine::Medium::Swimming) ++wet_swimming;

            // Give the world a second to stream in and the capsule a moment to
            // land before judging it.
            if (total > 1.5 && g_physics.character_grounded()) {
                ++settled_frames;
                const float fy = g_feet[1];
                const float d = g_renderer.world().density(g_feet[0], fy, g_feet[2]);
                // density > 0 is rock, so a positive reading means the feet
                // are INSIDE the ground. That is the direction that would be
                // a bug; the other is the capsule sitting on its own radius.
                if (d > 0.0f && double(d) > sink_max) sink_max = double(d);
                const double hover = d < 0.0f ? -double(d) : 0.0;
                if (hover > hover_max) hover_max = hover;

                // What the capsule's radius alone accounts for on this slope.
                const float e = 0.25f;
                const engine::WorldGpu& wg = g_renderer.world();
                const float gx = (wg.height(g_feet[0] + e, g_feet[2]) -
                                  wg.height(g_feet[0] - e, g_feet[2])) / (2.0f * e);
                const float gz = (wg.height(g_feet[0], g_feet[2] + e) -
                                  wg.height(g_feet[0], g_feet[2] - e)) / (2.0f * e);
                const double grad = std::sqrt(double(gx) * gx + double(gz) * gz);
                const double expected = g_physics.character_radius() * (std::sqrt(1.0 + grad * grad) - 1.0);
                const double excess = hover - expected;
                const double aex = excess < 0.0 ? -excess : excess;
                excess_sum += aex;
                if (aex > excess_max) excess_max = aex;

                const double a = d < 0.0f ? -double(d) : double(d);
                resid_sum += a;
                if (a > resid_max) resid_max = a;
                // Which chunk is actually holding it up. Once several LOD
                // levels have bodies overlapping, the position alone cannot
                // say, and the residual is meaningless without it.
                const int gl = g_physics.character_ground_lod();
                if (gl >= 0 && gl < 8) {
                    ++lod_frames[gl];
                    lod_resid[gl] += a;
                    if (a > lod_max[gl]) lod_max[gl] = a;
                }
                if (have_last) {
                    const double step = std::fabs(double(fy) - double(last_feet));
                    if (step > worst_step) worst_step = step;
                }
                last_feet = fy;
                have_last = true;
            }
        }

        const engine::FrameStats st = g_renderer.stats();
        if (FILE* f = std::fopen("build/walk.txt", "w")) {
            std::fprintf(f, "capsule walk over the generated world, %.1f s\n", walk_seconds);
            if (walk_ms.size() > 60) {
                std::vector<double> sm(walk_ms.begin() + 60, walk_ms.end());
                std::sort(sm.begin(), sm.end());
                double sum = 0.0;
                for (size_t q = 0; q < sm.size(); ++q) sum += sm[q];
                std::fprintf(f, "frame time (%s, after the first 60): mean %.2f ms, 99th %.2f ms\n",
                             walk_uncapped ? "uncapped" : "vsync", sum / sm.size(),
                             sm[size_t(sm.size() * 0.99)]);
            }
            write_rock_report(f, g_feet[0], g_feet[2], true);
            {
                const engine::NearField& nf = g_renderer.near_field();
                std::fprintf(f, "near field: %s; %llu plans, %llu of them filled blocks (%llu blocks), %llu probes traced\n",
                             g_renderer.near_field_on() ? (nf.ready() ? "on, ready" : "on, NOT ready") : "off",
                             nf.plans(), nf.fill_frames(), nf.blocks_filled(), nf.probes_traced());
            }
            std::fprintf(f, "lightning: %u strikes (%u to the ground), %llu frames lit, seed %u, clock %.1f s at the end\n",
                         g_renderer.strikes_seen(), g_renderer.ground_strikes_seen(), g_renderer.flash_frames(),
                         g_renderer.lightning().seed(), double(g_renderer.weather_time()));
            std::fprintf(f, "frames %llu, travelled %.0f m\n", frames, travelled);
            // THE GRIT OFF THE BOOT (particles.json's `grit`, which a chip
            // landing throws too). Counted
            // here and nowhere else because this mode walks through
            // update_character and publish_character, which is the window's
            // own path: a mode that called the emitter itself would prove
            // the layer and not the caller, and that is exactly how the
            // game's emitters went silent with every check in the engine
            // green.
            std::fprintf(f, "footsteps: %d of `grit` alive at the most, %s\n",
                         max_steps, max_steps > 0 ? "thrown" : "NONE -- the emitter never fired");
            std::fprintf(f, "character: %s; camera %.1f m behind (wanted %.1f)%s; speed %.2f m/s, gait phase %.2f, "
                            "run %.2f, planted-foot drop %.3f m\n",
                         (g_renderer.character().note() + "; " +
                          (g_anim.clips() ? g_anim_lib.note : std::string("procedural gait"))).c_str(),
                         g_cam_dist_now, g_cam_dist,
                         first_person() ? ", first person" : "", g_char_speed, g_anim.phase(), g_anim.run_blend(),
                         g_anim.foot_drop());
            std::fprintf(f, "canopy map: %s, %llu builds, %u trees in the last\n",
                         g_renderer.canopy() ? "on" : "off", g_renderer.canopy_builds(), g_renderer.canopy_trees());
            // Jolt cannot tell "in the air" from "that chunk has not arrived":
            // in both cases nothing is underneath. One number, not two labels
            // for the same count.
            std::fprintf(f, "frames with nothing underneath: %llu\n", airborne);
            (void)waiting;
            std::fprintf(f, "settled frames judged: %llu\n", settled_frames);
            std::fprintf(f, "feet vs the field: max %.4f m, mean %.4f m\n",
                         resid_max, settled_frames ? resid_sum / double(settled_frames) : 0.0);
            std::fprintf(f, "  of which sinking INTO the ground: max %.4f m\n", sink_max);
            std::fprintf(f, "  hovering above it: max %.4f m\n", hover_max);
            std::fprintf(f, "  beyond what the capsule radius explains on that slope:"
                            " max %.4f m, mean %.4f m\n",
                         excess_max, settled_frames ? excess_sum / double(settled_frames) : 0.0);
            std::fprintf(f, "frames on a slope too steep to stand on: %llu\n", steep_frames);
            std::fprintf(f, "frames in the sea: wading %llu, swimming %llu\n",
                         wet_wading, wet_swimming);
            std::fprintf(f, "worst single-frame vertical step: %.4f m\n", worst_step);
            std::fprintf(f, "static bodies in the physics world: %zu\n",
                         g_physics.body_count());
            std::fprintf(f, "chunks classified: %llu, needing a mesh shape: %llu (%.1f%%)\n",
                         st.chunks_classified, st.chunks_needing_mesh,
                         st.chunks_classified
                             ? 100.0 * double(st.chunks_needing_mesh) /
                                   double(st.chunks_classified)
                             : 0.0);
            for (int L = 0; L < 8; ++L) {
                if (!lod_frames[L]) continue;
                std::fprintf(f, "  standing on LOD %d: %llu frames, residual max %.4f mean %.4f\n",
                             L, lod_frames[L], lod_max[L],
                             lod_resid[L] / double(lod_frames[L]));
            }
            std::fprintf(f, "height readback latency: %u frames\n",
                         st.readback_latency_frames);
            std::fclose(f);
        }

        // Where the walk ended up, through the third-person camera as it was
        // on the last frame: the character mid-stride, and the ground.
        {
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            g_renderer.set_mode(engine::Mode::Mesh);
            std::string err;
            g_renderer.capture(v, "build/b4_walk.bmp", err);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    if (flight_seconds > 0.0) {
        // A long straight run with a slow turn, so chunks enter and leave
        // residency the whole way rather than the camera orbiting inside an
        // already-loaded set.
        // Capped is the exit criterion -- does it HOLD the target -- and
        // uncapped is the headroom behind it. They stress different things:
        // at 60 Hz the camera covers a metre a frame and streaming has real
        // work to do, while uncapped it covers a fraction of a millimetre.
        g_renderer.set_vsync(flight_vsync);
        g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
        g_camera.y = g_spawn.ground + 10.0f;
        // --flight-from x y z: start somewhere else -- rough ground is where
        // the slot pool ran dry, and the origin is gentle.
        {
            const std::string fc = cmdline ? cmdline : "";
            const size_t ff = fc.find("--flight-from");
            float fx, fy, fz;
            if (ff != std::string::npos &&
                std::sscanf(fc.c_str() + ff + 13, "%f %f %f", &fx, &fy, &fz) == 3) {
                g_camera.x = fx; g_camera.y = fy; g_camera.z = fz;
            }
        }
        g_camera.pitch = -0.22f;
        g_camera.speed = 60.0f;
        const std::string fcl = cmdline ? cmdline : "";
        float flight_speed = 60.0f;
        {
            const size_t fs = fcl.find("--flight-speed");
            if (fs != std::string::npos) flight_speed = float(std::atof(fcl.c_str() + fs + 14));
            if (flight_speed <= 0.0f) flight_speed = 60.0f;
        }
        // --settle: hover until nothing is queued before the clock starts.
        // Without it the flight begins in an empty world and spends its whole
        // length on the initial load -- a 1200-chunk backlog that never
        // drains at 60 m/s -- and every "hole" past LOD 2 is that load, not a
        // LOD transition.
        double settle_s = 0.0;
        size_t settle_left = 0;
        if (fcl.find("--settle") != std::string::npos) {
            LARGE_INTEGER sf, s0, s1;
            QueryPerformanceFrequency(&sf);
            QueryPerformanceCounter(&s0);
            for (;;) {
                MSG m = {};
                while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&m);
                    DispatchMessageA(&m);
                }
                RECT cr;
                GetClientRect(hwnd, &cr);
                const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
                QueryPerformanceCounter(&s1);
                settle_s = double(s1.QuadPart - s0.QuadPart) / double(sf.QuadPart);
                if (w < 1.0f || h < 1.0f) { if (settle_s > 30.0) break; continue; }
                engine::ViewConstants v = {};
                fill_view(g_camera, w, h, 0.0f, v);
                g_renderer.render(v);
                const engine::FrameStats ss = g_renderer.stats();
                settle_left = ss.pending;
                if ((ss.pending == 0 && g_renderer.streamer().held_count() == 0) ||
                    settle_s > 30.0) break;
            }
        }

        LARGE_INTEGER ffreq, fstart, fprev;
        QueryPerformanceFrequency(&ffreq);
        QueryPerformanceCounter(&fstart);
        fprev = fstart;

        // --holes: count, every frame, surface chunks queued with nothing drawn
        // over them -- the LOD pop. Off by default because the count costs a
        // height query per queued chunk, which would be charged to the fps.
        const bool measure_holes = std::string(cmdline ? cmdline : "").find("--holes") != std::string::npos;
        g_renderer.set_measure_holes(measure_holes);
        unsigned long long hole_frames[engine::kLodCount] = {0, 0, 0, 0, 0, 0, 0, 0};
        unsigned long long hole_chunks[engine::kLodCount] = {0, 0, 0, 0, 0, 0, 0, 0};
        unsigned long long inner_hole_frames = 0, judged_frames = 0;
        size_t worst_inner = 0, peak_held = 0;
        unsigned long long deficit_sum[engine::kLodCount] = {0, 0, 0, 0, 0, 0, 0, 0};
        unsigned long long budget_sum = 0, budget_n = 0;
        UINT budget_peak = 0;
        std::vector<double> frame_ms;
        frame_ms.reserve(20000);
        size_t max_pending = 0;
        unsigned long long meshed_total = 0;
        double mesh_ms_sum = 0.0;
        int mesh_ms_n = 0;

        for (;;) {
            MSG m = {};
            while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageA(&m);
            }

            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const double total = double(now.QuadPart - fstart.QuadPart) / double(ffreq.QuadPart);
            const double dt = double(now.QuadPart - fprev.QuadPart) / double(ffreq.QuadPart);
            fprev = now;
            if (total >= flight_seconds) break;

            // Constant forward motion with a gentle yaw.
            g_camera.yaw = float(total) * 0.25f;
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const float step = flight_speed * float(dt < 0.1 ? dt : 0.1);
            g_camera.x += fwd[0] * step;
            g_camera.z += fwd[2] * step;

            RECT cr;
            GetClientRect(hwnd, &cr);
            const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
            if (w < 1.0f || h < 1.0f) continue;

            engine::ViewConstants v = {};
            fill_view(g_camera, w, h, float(total), v);
            g_renderer.render(v);

            const engine::FrameStats st = g_renderer.stats();
            if (st.pending > max_pending) max_pending = st.pending;
            meshed_total += st.meshed_this_frame;
            if (st.mesh_ms > 0.0) { mesh_ms_sum += st.mesh_ms; ++mesh_ms_n; }
            // The first frames include pipeline warm-up and an empty world.
            if (total > 0.5) frame_ms.push_back(dt * 1000.0);
            // After the first two seconds, which are the world loading from
            // nothing and would count every chunk as a hole.
            if (measure_holes && total > 2.0) {
                ++judged_frames;
                const size_t* hb = g_renderer.streamer().holes_by_lod();
                size_t inner = 0;
                for (int L = 0; L < engine::kLodCount; ++L) {
                    if (hb[L]) { ++hole_frames[L]; hole_chunks[L] += hb[L]; }
                    if (L < engine::kLodCount - 1) inner += hb[L];
                }
                if (inner) ++inner_hole_frames;
                if (inner > worst_inner) worst_inner = inner;
                const size_t* db = g_renderer.streamer().deficit_by_lod();
                for (int L = 0; L < engine::kLodCount; ++L) deficit_sum[L] += db[L];
            }
            if (g_renderer.streamer().held_count() > peak_held)
                peak_held = g_renderer.streamer().held_count();
            {
                const engine::FrameStats bs = g_renderer.stats();
                budget_sum += bs.mesh_budget;
                if (bs.mesh_budget > budget_peak) budget_peak = bs.mesh_budget;
                ++budget_n;
            }
        }

        const engine::FrameStats st = g_renderer.stats();
        std::sort(frame_ms.begin(), frame_ms.end());
        FILE* f = std::fopen("build/flight.txt", "w");
        if (f && !frame_ms.empty()) {
            double sum = 0.0;
            for (size_t i = 0; i < frame_ms.size(); ++i) sum += frame_ms[i];
            const double mean = sum / double(frame_ms.size());
            const double p50 = frame_ms[frame_ms.size() / 2];
            const double p99 = frame_ms[(frame_ms.size() * 99) / 100];
            const double worst = frame_ms.back();
            std::fprintf(f, "flight over the generated world, %.1f s, vsync %s\n",
                         flight_seconds, flight_vsync ? "ON (60 Hz cap)" : "off");
            std::fprintf(f, "frames %zu\n", frame_ms.size());
            std::fprintf(f, "mean %.2f ms (%.0f fps)\n", mean, 1000.0 / mean);
            std::fprintf(f, "median %.2f ms, 99th %.2f ms, worst %.2f ms\n", p50, p99, worst);
            std::fprintf(f, "chunks meshed over the flight: %llu, %.1f per frame\n",
                         meshed_total, double(meshed_total) / double(frame_ms.size()));
            std::fprintf(f, "mean meshing time per frame: %.3f ms\n",
                         mesh_ms_n ? mesh_ms_sum / mesh_ms_n : 0.0);
            std::fprintf(f, "worst backlog: %zu chunks waiting\n", max_pending);
            std::fprintf(f, "of those resident, holding no slot because they"
                            " meshed to nothing: %zu\n", st.empty_resident);
            std::fprintf(f, "at the end: %zu chunks resident, %u triangles, %zu slots free\n",
                         st.resident, st.indices / 3, st.free_slots);
            std::fprintf(f, "slots overflowed: %u\n", st.overflowed);
            std::fprintf(f, "speed %.0f m/s; settled first: %s\n", flight_speed,
                         fcl.find("--settle") == std::string::npos ? "no"
                         : (settle_left == 0 ? "yes" : "NO, gave up with chunks still queued"));
            if (fcl.find("--settle") != std::string::npos)
                std::fprintf(f, "  settling took %.1f s, %zu still queued\n", settle_s, settle_left);
            std::fprintf(f, "mesh budget per frame: mean %.1f, peak %u (floor %u, ceiling %u, GPU target %.1f ms)\n",
                         budget_n ? double(budget_sum) / double(budget_n) : 0.0, budget_peak,
                         engine::kMeshBudgetPerFrame, engine::kMeshBudgetMax, engine::kMeshTargetMs);
            std::fprintf(f, "frames with work queued and no free slot: %llu\n",
                         g_renderer.streamer().starved_frames());
            std::fprintf(f, "LOD hold: %s; peak chunks held %zu, retired early for want of a"
                            " slot %llu\n",
                         no_lod_hold ? "OFF (old behaviour)" : "on",
                         peak_held, g_renderer.streamer().forced_retires());
            if (measure_holes) {
                std::fprintf(f, "holes (a queued surface chunk with nothing drawn over it), "
                                "%llu frames judged after 2 s:\n", judged_frames);
                std::fprintf(f, "  frames with a hole inside the view (LOD 0-%d): %llu (%.1f%%),"
                                " worst frame %zu chunks\n",
                             engine::kLodCount - 2, inner_hole_frames,
                             judged_frames ? 100.0 * double(inner_hole_frames) / double(judged_frames) : 0.0,
                             worst_inner);
                for (int L = 0; L < engine::kLodCount; ++L) {
                    std::fprintf(f, "  LOD %d: %llu frames, %llu chunk-frames%s\n", L,
                                 hole_frames[L], hole_chunks[L],
                                 L == engine::kLodCount - 1 ? "  (the horizon growing, not a hole in it)" : "");
                }
                // How late the detail is. Latency: frames from a surface chunk
                // first being wanted to it starting to show. Deficit: surface
                // chunks wanted and not yet shown, averaged per frame.
                std::fprintf(f, "detail latency, surface chunks (frames; x16.7 ms at 60 Hz) and mean deficit per frame:\n");
                std::fprintf(f, "  %-5s %6s %7s %6s %6s %9s\n", "LOD", "n", "median", "p90", "max", "deficit");
                for (int L = 0; L < engine::kLodCount; ++L) {
                    std::vector<int> lv = g_renderer.streamer().latency_frames(L);
                    std::sort(lv.begin(), lv.end());
                    const int med = lv.empty() ? 0 : lv[lv.size() / 2];
                    const int p90 = lv.empty() ? 0 : lv[(lv.size() * 9) / 10];
                    const int mx = lv.empty() ? 0 : lv.back();
                    std::fprintf(f, "  %-5d %6zu %7d %6d %6d %9.2f\n", L, lv.size(), med, p90, mx,
                                 judged_frames ? double(deficit_sum[L]) / double(judged_frames) : 0.0);
                }
            }
            // An overflow is dropped geometry -- a hole. The peaks say how
            // much a chunk actually wanted, so the slot can be sized from a
            // measurement instead of doubled on a guess.
            std::fprintf(f, "worst chunk wanted %u vertices (cap %u) and %u indices (cap %u)\n",
                         st.peak_slot_vertices, engine::kSlotVertices,
                         st.peak_slot_indices, engine::kSlotIndices);
            std::fprintf(f, "height patches read back: %llu, latency %u frames\n",
                         st.patches_total, st.readback_latency_frames);
            std::fprintf(f, "height residual over %llu samples: max %.4f m at a %.1f m voxel, mean %.4f m\n",
                         st.height_samples_checked, st.height_residual_max,
                         st.height_residual_voxel, st.height_residual_mean);
            std::fprintf(f, "uncapped presentation: %s\n",
                         g_renderer.tearing_available()
                             ? "yes, tearing allowed"
                             : "NO - these times are capped at the refresh rate");
            std::fclose(f);
        }
        g_renderer.shutdown();
        g_physics.shutdown();
        return 0;
    }

    LARGE_INTEGER freq, start;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    double last = 0.0, fps_accum = 0.0, worst_frame_ms = 0.0;
    int    fps_frames = 0;
    float  t = 0.0f;

    // The game: its clock from --time (or the default), and a window that
    // opens over the start walks there once the ground has streamed in
    // (unless a --cam or a snapshot put the camera somewhere on purpose).
    if (g_surv_ok) {
        g_surv_run = true;
        g_surv.set_game_seconds(double(g_renderer.time_of_day()) * 3600.0);
        g_renderer.set_game_time(g_surv.game_seconds());
        if (!have_cam && g_snapshot_dir.empty() && g_snap_walk_frames < 0) {
            g_snap_feet[0] = g_spawn.x;
            g_snap_feet[1] = g_spawn.ground + 0.5f;
            g_snap_feet[2] = g_spawn.z;
            g_snap_cam_dist = -1.0f;
            g_snap_walk_frames = 90;
        }
    }
    setup_ui(hwnd);

    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
            continue;
        }

        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double elapsed = static_cast<double>(now.QuadPart - start.QuadPart) /
                               static_cast<double>(freq.QuadPart);
        double dt = elapsed - last;
        last = elapsed;
        if (dt > 0.1) dt = 0.1;   // a breakpoint must not teleport the camera
        // The UI runs on the wall clock; the game's clock stops while paused.
        const double wall_dt = dt;
        if (g_paused) dt = 0.0;
        t += static_cast<float>(dt);

        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = static_cast<float>(cr.right - cr.left);
        const float h = static_cast<float>(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) continue;

        bool walk_moving = false, walk_sprinting = false;
        if (g_paused) {
            // Still hand physics what streamed in: the events are this
            // frame's only (see step_window_physics).
            sync_physics_terrain();
        } else if (g_walk) {
            // The capsule moves; the camera rides it at eye height. Streaming
            // follows the camera, so this is also what keeps chunks loading
            // around the character rather than around a detached viewpoint.
            float mx = 0.0f, mz = 0.0f;
            if (g_captured && GetForegroundWindow() == hwnd) {
                if (GetAsyncKeyState('W') & 0x8000) mz += 1.0f;
                if (GetAsyncKeyState('S') & 0x8000) mz -= 1.0f;
                if (GetAsyncKeyState('D') & 0x8000) mx += 1.0f;
                if (GetAsyncKeyState('A') & 0x8000) mx -= 1.0f;
            }
            // Strafe along Camera::basis's right vector, (-cos yaw, 0, sin yaw),
            // which is what the view matrix puts on screen right. This used
            // (+cos, -sin) -- screen LEFT -- so A and D were swapped in walk
            // mode while fly mode, which uses basis(), had them right.
            const float sy = std::sin(g_camera.yaw), cy = std::cos(g_camera.yaw);
            // A jog; Shift sprints, Caps Lock (toggled) walks. A diagonal is
            // no faster than straight ahead.
            float sp = kJogSpeed;
            if (GetKeyState(VK_CAPITAL) & 1) sp = kWalkSpeed;
            // A sprint needs stamina (engine/player/survival.h); with none
            // left it is a jog until some has come back.
            const bool moving = mx != 0.0f || mz != 0.0f;
            const bool swimming = g_physics.medium() == engine::Medium::Swimming;
            const bool sprinting = (GetAsyncKeyState(VK_SHIFT) & 0x8000) && moving && !swimming &&
                                   (!g_surv_run || g_surv.can_sprint());
            // Swimming and sprinting stand the player up; crouched is slow.
            if (swimming || sprinting) g_crouch = false;
            if (g_crouch) sp = g_stealth.tuning().crouch_speed;
            if (sprinting) sp = kSprintSpeed;
            walk_moving = moving;
            walk_sprinting = sprinting;
            const float ml = std::sqrt(mx * mx + mz * mz);
            if (ml > 1.0f) { mx /= ml; mz /= ml; }
            const float vx = (sy * mz - cy * mx) * sp;
            const float vz = (cy * mz + sy * mx) * sp;
            const bool space = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0 && g_captured;
            // A jump from the ground costs stamina, paid on the press; in the
            // water Space swims up and the swim's drain pays for it.
            bool jump = space;
            if (space && !g_jump_was_down && !swimming && g_physics.character_supported() &&
                (!g_surv_run || g_surv.stamina() * 2.0f >= g_surv.tuning().jump_cost)) {
                g_ev_jumped = true;    // a jump is heard (stealth), and stands the player up
                g_crouch = false;
            }
            if (g_surv_run && !swimming) {
                if (space && !g_jump_was_down && g_physics.character_supported()) {
                    if (g_surv.spend(g_surv.tuning().jump_cost)) g_jump_window = 0.25f;
                }
                jump = g_jump_window > 0.0f;
                g_jump_window -= float(dt);
            }
            g_jump_was_down = space;
            // Ctrl dives. Space is both jump and swim-up, so the way out of
            // the water is the key you would already be pressing.
            const float swim = (GetAsyncKeyState(VK_CONTROL) & 0x8000) ? -1.0f : 0.0f;
            step_window_physics(float(dt), t, vx, vz, jump, swim);
            update_character(float(dt), t, vx, vz);
        } else {
            step_window_physics(float(dt), t, 0.0f, 0.0f, false, 0.0f);
        }

        if (g_captured && GetForegroundWindow() == hwnd) {
            // Delta from the client centre, then recentre. Simpler than raw
            // input and good enough for a debug flycam.
            POINT c = {static_cast<LONG>(w) / 2, static_cast<LONG>(h) / 2};
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            const float dx = static_cast<float>(p.x - c.x);
            const float dy = static_cast<float>(p.y - c.y);
            if (dx != 0.0f || dy != 0.0f) {
                // Minus dx: increasing yaw turns forward toward +x, and the
                // view's right vector at yaw 0 is -x (Camera::basis), so +yaw
                // turns LEFT on screen. Mouse right must decrease it.
                g_camera.look(-dx * 0.0030f, -dy * 0.0030f);
                POINT back = c;
                ClientToScreen(hwnd, &back);
                SetCursorPos(back.x, back.y);
            }
            if (!g_walk) g_camera.update(static_cast<float>(dt));
        }
        survival_frame(float(dt), walk_moving, walk_sprinting);

        // The camera follows the character after the mouse has turned it, so
        // the orbit never lags the look by a frame.
        if (g_walk && !g_paused) place_walk_camera(float(dt));
        publish_character();

        // Trees: colliders round the player, pieces posed by physics, crowns
        // shed and their debris aged out; then any swing, save or load the
        // window asked for this frame.
        g_felling.update(g_walk ? g_feet[0] : g_camera.x, g_walk ? g_feet[2] : g_camera.z, float(dt));
        drops_frame(float(dt));
        build_frame(float(dt));
        for (const engine::TreeFelling::Impact& im : g_felling.impacts())
            if (im.felled) hud_say("Timber! -- it took another down with it");
        g_felling.clear_impacts();
        // A swing in flight: the blow lands at the clip's impact, and
        // nothing else may be swung until it has recovered. A click inside
        // one is KEPT if the swing is near its end (the player's
        // swing_buffer_s) and swung the moment it frees up -- chopping is
        // click after click, and a dropped one reads as a dead button.
        if (g_swing.update(float(dt))) land_swing(t);
        if (g_want_chop && g_swing.busy()) {
            g_swing.buffer(g_surv_run ? g_surv.tuning().swing_buffer_s : 0.3f);
            g_want_chop = false;
        }
        if (g_swing.take_buffered()) g_want_chop = true;
        if (g_want_chop && g_surv_run) {
            // The axe or a club: a weapon fights but fells nothing (that
            // part is land_swing's). A torch, a hammer or empty hands do
            // not swing at all.
            if (!engine::player::swings(g_surv.hand())) {
                g_want_chop = false;
                hud_say("Equip the axe or a club to swing (1-8)");
            } else if (g_walk && !g_surv.spend(g_surv.tuning().axe_cost)) {
                g_want_chop = false;
                hud_say("Too tired to swing");
            }
        }
        if (g_want_chop) {
            g_want_chop = false;
            // The swing starts: the character turns to where the camera
            // looks and its upper body plays the tool's clip over whatever
            // the legs are doing. What it hits is settled at the impact.
            const engine::player::ToolStats tool = hand_tool();
            g_swing.begin(tool);
            if (g_walk) {
                g_char_yaw = g_camera.yaw;
                g_anim.trigger_action(tool.anim.c_str(), tool.anim_s);
            }
        }
        if (g_want_pick) {
            g_want_pick = false;
            if (g_surv_ok) {
                pick_up();
            } else {
                float fwd[3], right[3], up[3];
                g_camera.basis(fwd, right, up);
                const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                float hand[3];
                chop_origin(hand);
                if (g_renderer.pick_mushroom(eye, fwd, hand, kPickReach))
                    std::snprintf(g_tree_msg, sizeof g_tree_msg, "picked a glowing mushroom (%zu)",
                                  g_renderer.mushrooms().picked());
                else
                    std::snprintf(g_tree_msg, sizeof g_tree_msg, "nothing to pick up in reach");
            }
        }
        update_prompt();
        if (g_dig_held && g_captured && !g_paused) {
            g_dig_timer += float(dt);
            if (g_dig_timer >= kDigRepeat) { g_dig_timer = 0.0f; g_want_dig = true; }
        }
        if (g_want_dig && g_surv_run && g_walk && !g_surv.spend(g_surv.tuning().dig_cost)) {
            g_want_dig = false;
            hud_say("Too tired to dig");
        }
        if (g_want_build) {
            g_want_build = false;
            build_place();
        }
        if (g_want_unbuild) {
            g_want_unbuild = false;
            build_remove();
        }
        if (g_want_dig) {
            g_want_dig = false;
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
            const engine::Renderer::AimedDig d =
                g_renderer.dig_aimed(eye, fwd, kDigReach, kDigRadii[g_dig_size], g_dig_fill);
            if (d.hit && g_walk) g_ev_dug = true;
            if (d.dug && g_nav_ok) nav_invalidate_around(d.centre, kDigRadii[g_dig_size] + engine::kEditBand + 0.5f);
            if (!d.hit) std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s: no ground within %.0f m",
                                      g_dig_fill ? "fill" : "dig", kDigReach);
            else std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s r %.2f m at %.1f m, %zu voxels, %.1f ms",
                               g_dig_fill ? "filled" : "dug",
                               kDigRadii[g_dig_size], d.dist, d.voxels, d.ms);
        }
        stealth_frame(float(dt));
        nav_frame();
        creatures_frame(float(dt), g_paused, w / h);
        if (g_snap_walk_frames >= 0 && --g_snap_walk_frames < 0) {
            g_walk = true;
            g_physics.place_character(g_snap_feet[0], g_snap_feet[1] + 0.2f, g_snap_feet[2]);
            g_char_yaw = g_camera.yaw;
            g_have_prev_feet = false;
            if (g_snap_cam_dist >= 0.0f) g_cam_dist = g_snap_cam_dist;
        }
        if (g_want_snapshot) {
            g_want_snapshot = false;
            engine::ViewConstants sv = {};
            fill_view(g_camera, w, h, t, sv);
            const std::string dir = write_snapshot(sv);
            std::snprintf(g_tree_msg, sizeof g_tree_msg, dir.empty() ? "snapshot FAILED" : "snapshot %s",
                          dir.c_str());
        }
        if (g_want_save || g_want_load) {
            std::string err;
            bool ok = true, mismatch = false;
            if (g_want_save) {
                ok = g_renderer.save_edits("build/edits.bin", err) &&
                     g_felling.save("build/trees.bin", g_renderer.world().field_id(), err) &&
                     g_renderer.forage().save("build/forage.bin", g_renderer.world().field_id(), err) &&
                     g_renderer.drops().save("build/drops.bin", g_renderer.world().field_id(), err) &&
                     (!g_build_ok || g_structures.save("build/structures.bin",
                                                       g_renderer.world().field_id(), err)) &&
                     (!g_surv_ok || g_surv.save("build/player.txt", err)) &&
                     (!g_creatures_ok || g_creatures.save("build/mobs.bin", err));
                hud_say(ok ? "Saved" : "Save FAILED: " + err);
            } else {
                ok = g_renderer.load_edits("build/edits.bin", err, mismatch);
                const bool ok2 = g_felling.load("build/trees.bin", g_renderer.world().field_id(), err, mismatch);
                const bool ok3 = g_renderer.forage().load("build/forage.bin", g_renderer.world().field_id(), err);
                bool dmis = false;
                const bool ok3b = g_renderer.drops().load("build/drops.bin", g_renderer.world().field_id(),
                                                          err, dmis);
                mismatch = mismatch || dmis;
                bool bmis = false;
                const bool ok3c = g_build_ok &&
                                  g_structures.load("build/structures.bin",
                                                    g_renderer.world().field_id(), err, bmis);
                mismatch = mismatch || bmis;
                const bool ok4 = g_surv_ok && g_surv.load("build/player.txt", err);
                if (ok4) { g_surv.reset_fall(); g_jump_window = 0.0f; }
                const bool ok5 = g_creatures_ok && g_creatures.load("build/mobs.bin", err);
                if (ok5) { g_mob_anim.clear(); g_loco.clear(); g_minds.clear(); g_combat.clear(); }
                if (g_nav_ok) g_nav.invalidate_all();
                hud_say((ok || ok2 || ok3 || ok3b || ok3c || ok4 || ok5) ? "Loaded" : "Nothing to load");
            }
            g_want_save = g_want_load = false;
        }

        g_ui.update(float(wall_dt));

        engine::ViewConstants view = {};
        fill_view(g_camera, w, h, t, view);
        g_renderer.render(view);

        if (g_want_shot) {
            g_want_shot = false;
            std::string err;
            g_renderer.capture(view, "build/shot.bmp", err);
        }

        if (g_time_lapse && !g_surv_run) g_renderer.set_time_of_day(g_renderer.time_of_day() + float(dt) * 0.1f);
        const double frame_ms = wall_dt * 1000.0;
        if (frame_ms > worst_frame_ms) worst_frame_ms = frame_ms;
        fps_accum += wall_dt;
        ++fps_frames;
        if (fps_accum >= 0.5) {
            const engine::FrameStats st = g_renderer.stats();
            char title[512];
            const float tod = g_renderer.time_of_day();
            std::snprintf(title, sizeof(title),
                          "biomes2 engine - %02d:%02d%s [PgUp/PgDn H] - wind %.1f m/s, sea Hs %.1f m%s [[ ] \\ ;] - %s [M] %s [T] - trees %.0f m [-=] - dig r %.2f m [RMB , .] %s - %.0f fps (worst %.1f ms) - "
                          "%zu chunks, %u tris - %u meshed/frame in %.3f ms - "
                          "%zu pending, %zu slots free%s%s",
                          int(tod), int((tod - float(int(tod))) * 60.0f), g_time_lapse ? " running" : "",
                          g_renderer.weather_state().wind_speed, ww_significant_height(g_renderer.sea()),
                          g_renderer.weather().automatic() ? "" : " fixed",
                          g_renderer.mode() == engine::Mode::Mesh ? "shaded" : "wireframe",
                          g_renderer.texture_mode() < 0.5f ? "flat"
                          : g_renderer.texture_mode() < 1.5f ? "detail"
                          : g_renderer.texture_mode() < 2.5f ? "grid" : "detail+grid",
                          g_renderer.tree_settings().max_dist, kDigRadii[g_dig_size], g_tree_msg,
                          fps_frames / fps_accum, worst_frame_ms,
                          st.resident, st.indices / 3,
                          st.meshed_this_frame, st.mesh_ms,
                          st.pending, st.free_slots,
                          st.overflowed ? " - SLOT OVERFLOW" : "",
                          !g_walk ? ""
                          : g_physics.medium() == engine::Medium::Swimming ? " - swimming"
                          : g_physics.medium() == engine::Medium::Wading   ? " - wading"
                                                                           : "");
            SetWindowTextA(hwnd, title);
            fps_accum = 0.0;
            fps_frames = 0;
            worst_frame_ms = 0.0;
        }
    }

    g_renderer.flush();
    g_renderer.set_overlay(nullptr);
    g_ui.shutdown();
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

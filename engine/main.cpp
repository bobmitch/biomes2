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
//   F2          the frame profile: where the CPU and the GPU spend a frame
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
//   F5          recompile every shader from disk
//   F12         re-read game/data/*.json and game/scripts/*.lua, only what
//               has changed (ADR-015 phase 0); build/reload.txt says what
// ---------------------------------------------------------------------------
#include "engine/render/renderer.h"
#include "engine/player/player.h"
#include "engine/render/cpu_profile.h"
#include "engine/render/water_wave.h"
#include "engine/world/weather.h"
#include "engine/render/wind.h"
#include "engine/render/shader_compile.h"
#include "engine/render/sky.h"
#include "engine/camera.h"
#include "engine/character/quadruped.h"
#include "engine/character/satyr.h"
#include "engine/character/garment.h"
#include "engine/character/bird.h"
#include "engine/character/held_item.h"
#include "engine/guide/guide.h"
#include "engine/character/ragdoll.h"
#include "engine/particles/env_probe.h"
#include "engine/particles/particle_test.h"
#include "engine/particles/smoke.h"
#include "engine/physics/physics_world.h"
#include "engine/trees/felling.h"
#include "engine/rocks/mining.h"
#include "engine/ui/ornaments.h"
#include "engine/ui/own_addresses.h"
#include "engine/ui/splash.h"
#include "engine/ui/ui.h"
#include "engine/reload.h"
#include "engine/test_list.h"
#include "engine/player/icons.h"
#include "engine/build/thatch.h"
#include "engine/build/piece_table.h"
#include "engine/build/placement.h"
#include "engine/build/structures.h"
#include "engine/build/prefabs.h"
#include "engine/build/build_bvh.h"
#include "engine/build/cover.h"
#include "engine/build/raft.h"
#include "engine/build/bow_spray.h"
#include "engine/player/survival.h"
#include "engine/player/swing.h"
#include "engine/player/swing_volume.h"
#include "engine/player/throwing.h"
#include "engine/mobs/combat.h"
#include "engine/mobs/creatures.h"
#include "engine/mobs/locomotion.h"
#include "engine/mobs/minds.h"
#include "engine/nav/nav_world.h"
#include "engine/server/company.h"
#include "engine/server/dedicated.h"
#include "engine/server/deeds.h"
#include "engine/server/keep.h"
#include "engine/server/feed.h"
#include "engine/server/helm.h"
#include "engine/server/logs.h"
#include "engine/server/link.h"
#include "engine/server/story.h"
#include "engine/server/mirror.h"
#include "engine/server/simulation.h"
#include "engine/server/ground_world.h"
#include "engine/server/party.h"
#include "engine/server/onlook.h"
#include "engine/server/picture.h"
#include "engine/server/watch.h"
#include "engine/progress/dialogue.h"
#include "engine/progress/progression.h"
#include "engine/progress/site_meanings.h"
#include "engine/progress/world_state.h"
#include "engine/save/saves.h"
#include "engine/map/map_paint.h"
#include "engine/map/map_renderer.h"
#include "engine/map/map_view.h"
#include "engine/map/explored.h"
#include "engine/audio/audio.h"
#include "engine/audio/audio_table.h"
#include "engine/map/map_tuning.h"
#include "worldgen/generator_version.h"
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include "DetourNavMesh.h"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <filesystem>
#include <string>
#include <set>
#include <vector>

namespace {

// The world, and what draws it: g_world outlives g_renderer, which reads it.
engine::GameWorld g_world;
engine::Renderer  g_renderer;
engine::Camera    g_camera;
engine::PhysicsWorld g_physics;
// THE PLAYER AT THIS MACHINE (engine/player/player.h, docs/adr-036). What is a
// person's is one struct, so there can be several; the names g_feet, g_surv,
// g_swing and the rest are this one's members. Code that has to be right for
// somebody else takes a Player and uses none of them. The camera, the keys, the
// HUD and the sound are the machine's, and are not in it.
using engine::player::Afflicted;
using engine::player::DodgeRun;
using engine::player::Talk;
using engine::player::ThrowArm;
engine::player::Player g_me;
// Everyone in the world, g_me among them, by `id`.
std::vector<engine::player::Player*> g_players(1, &g_me);
engine::player::Player* player_of(int id) {
    for (engine::player::Player* p : g_players)
        if (p->id == id) return p;
    return nullptr;
}
// What the capsule of somebody at another machine is; this one's is physics'.
float body_height_of(const engine::player::Player& p);
void chop_origin(float eye[3]);
void tell(engine::player::Player& p, const std::string& m);
extern engine::server::Simulation g_sim;      // everything stepped sixty times a second (below)
extern engine::TreeFelling& g_felling;
// WHAT A PLAYER DOES TO THE WORLD LEAVES HERE AS A MESSAGE (engine/server/link.h,
// docs/adr-036 phase 3) and is done, or refused, by g_server.
namespace sv = engine::server;
extern sv::Host g_server;
extern sv::Story g_story;                     // what lies between the script and a friend's character
extern sv::Link g_link;
extern sv::Shows g_shows;                     // what this player does, seen and heard
extern sv::Onlook g_onlook;                   // ... and what everybody else does (server/onlook.h)
extern sv::Feed g_feed;                       // what the others are told of the world
void mirror_frame(float dt);
// WHICH WORLD IS DRAWN (docs/adr-036 phase 3): the host's own, or with --draw-mirror a
// player's copy of it, made of nothing but what it was told, as a friend's machine will.
// Whatever draws asks these. What DOES something to the world is the host's as ever.
bool drawing_copy();
engine::GameWorld& drawn_world();
const engine::build::Structures& drawn_builds();
const engine::TreeFelling& drawn_felling();
const engine::Drops& drawn_drops();
const std::vector<engine::mobs::Mob>& drawn_mobs();
const engine::mobs::Mob* drawn_mob(uint32_t id);
const engine::mobs::Sufferings& drawn_suffering();
const std::vector<sv::Person>& drawn_people();   // everybody there is to see, this machine's own among them or not
void people_on_decks(float dt);                  // ... put where the vessels they are on are now
void  tree_struck_here(uint32_t tree, float t);   // a guest's own blow on one: it shakes at once
float drawn_time(float t);                    // the frame's clock as that world has it: wind, waves
void copy_wood();                             // its felled wood, handed to the renderer
uint32_t copy_guess(const sv::Request& q);    // this player's own dig, seen at once (0: not guessed)
void copy_answered(uint32_t guess, bool dug);
bool copy_wanted();
void want_copy(bool on);
bool copy_caught_up();                        // it has all the host has said, and is what is drawn
void copy_host_frame(float t);                // the host's world kept going while nobody looks at it
void copy_settle();                           // for a still: everything told, drawn and at its place
void copy_close();
void copy_told_anew();                        // another world has been loaded
// Another machine (engine/server/company.inl, docs/adr-036 phase 4). A GUEST is in somebody
// else's world: nothing here steps it, and what is in it is told of.
bool g_guest = false;
bool in_company();                           // somebody else is in it, or this one is somebody else
bool world_stopped();                        // the menu stops it only when nobody else is
bool asks_for_himself(const engine::player::Player& p);
bool far_ground_at(float x, float z);
bool not_in_company(const char* what);
bool abed();                                 // lying in a bed, in company: nothing else is done there
void night_told(int abed, int wanted, bool passing);
void point_out(float x, float z);            // the map's ping, for everybody else
void guest_frame(float dt);
// A guest's part in the story (company.inl): what his own machine asks of the host's script.
void story_got(int item, int count);
void story_visited(const std::string& visit);
void story_heard(const Talk& t, bool out);
void story_talk(uint32_t creature, uint64_t serial);
void story_site(uint32_t site, int item, const std::string& laid);
void bolt_falls(float x, float z);           // for everybody
void company_script(float wall);             // --script: a test's hand on the keys (join_test.inl)
bool company_scripted();
extern bool g_script_eagle;                  // ... in which he comes only when he is wanted
bool world_held();                           // a test's: nothing in it is stepped, so two copies can be compared
bool hosting_wanted();
void want_hosting(bool on);
extern std::string g_host_at, g_join_at;
std::string as_flag(const std::string& words);
std::string from_flag(const std::string& flag);
void script_relaunch(const std::string& flags);   // join_test.inl
std::string join_call(const std::string& address, const std::string& character, const std::string& password = std::string());
std::string join_state();
void join_stop();
void join_enter();
engine::ui::CompanyView company_view();
void guest_saves();                          // the host has saved, and so does he
void company_saved();                        // ... which he says here
void company_rewound();
// What the player has broken out of the ore nodes (engine/rocks/mining.h),
// saved with the world as mined.bin.
engine::Mining       g_mining;
uint64_t g_ore_strikes = 0, g_ore_chunks = 0;   // this session, for the tests
// Where the player starts: worldgen::find_spawn, the most central point well
// inside the calmest biome. Every mode that starts "at spawn" starts here.
worldgen::SpawnPoint g_spawn;
bool& g_walk = g_me.on_foot;
bool  g_want_chop = false;
// THROWING what is in the hand (docs/adr-027): the aim -- held on the right
// button -- and a click to let go. The rest is throw_frame's.
engine::player::ThrowAim& g_throw = g_me.aim;
bool  g_want_throw = false;
bool  g_want_quick = false;     // a left click with no aim: the item's quick throw
float& g_throw_wait = g_me.throw_wait;      // seconds before the next throw (its recover_s)
bool  g_want_pick = false;   // E: pick up what the crosshair is on (a glowing mushroom)
bool  g_want_save = false, g_want_load = false;
// F8: a snapshot -- everything needed to stand exactly here again
// (write_snapshot; --snapshot <dir> reads it back).
bool  g_want_snapshot = false;
std::string g_snapshot_dir;          // --snapshot: the folder being reproduced
int   g_snap_walk_frames = -1;       // frames until the snapshot's character is placed
float g_snap_feet[3] = {0, 0, 0};
// THE LOADING SCREEN (loading_frame): up from the first frame a player is
// waiting to be put down until the world has streamed in round them and they
// stand in it; then it fades with the controls already theirs.
struct LoadingState {
    enum Phase { None, World, Landing, Fading };
    Phase phase = None;
    float t = 0.0f;         // wall seconds into the phase
    int steady = 0;         // frames running the phase's own test has held
    float dark = 0.0f;      // 0..1, what the screen shows
} g_loading;
// The window has no frame of ours to show -- none presented yet, or the
// renderer already gone and another process starting: wnd_proc paints the
// loading screen itself (engine/ui/splash.h). Set in play alone.
bool g_splash = false;
// The world is still coming in: the game stands still.
bool loading_world() { return g_snap_walk_frames >= 0 || g_loading.phase == LoadingState::World; }
// Nothing the player presses reaches the game.
bool loading_blocks() { return loading_world() || g_loading.phase == LoadingState::Landing; }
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
// Walk this far from a station you are using and you have left it.
const float kStationLeaveM = 4.0f;
const float kDigRepeat = 0.2f;
int   g_dig_size = 0;
bool  g_want_dig = false, g_dig_held = false;
// F11: Zeus' bolt where the crosshair meets the ground (ADR-015's breach, a debug key for now).
bool  g_want_breach = false;
// F12: re-read game/data/*.json and game/scripts/*.lua (ADR-015 phase 0).
// The key only raises the flag; the frame loop does the work, because a
// reload waits for the GPU and rebuilds buffers, neither of which belongs
// inside a window message.
bool  g_want_reload = false;
// Which half of the jackhammer is held down: left carves, right fills
// (ADR-009 decision 13). Recorded at the press, so a held button repeats
// the same verb.
bool  g_dig_fill = false;
float g_dig_timer = 0.0f;
// The capsule's feet, read back from Jolt each frame. Kept here so the camera
// and the raymarch's capsule agree with what physics actually did, rather than
// with what was asked for.
float (&g_feet)[3] = g_me.feet;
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
engine::MoveTable g_moves;       // game/data/moves.json (docs/adr-030)
engine::AnimLibrary g_anim_lib;   // the Universal Animation Library, retargeted
// ADR-025: what the player holds, drawn in the hand -- the model the renderer
// draws through the grip socket's record (-1: none built), and a flag that
// holds something whatever is equipped (--pose-sheet --pose-held).
// One model per item with a `held` block (items.json), by item index, -1
// for none; rebuilt with the items on F12. g_held_force_item holds an item
// whatever is equipped (--pose-held). Both functions are defined after the
// survival layer, below.
std::vector<int> g_held_models;
// ... and, per item, where a TORCH's flame is on its mesh (x, y, z in the
// socket's frame, and 1 for a torch head, 0 for anything else).
std::vector<float> g_held_flame;
// The same meshes for a thing THROWN (docs/adr-027), by item index: a model
// whose one joint is the thing's own pose, its origin the middle of the mesh
// -- which is `mid` (three floats an item) in the socket's frame.
std::vector<int>   g_thrown_models;
std::vector<float> g_thrown_mid;
void build_thrown_models();
int  g_held_force_item = -1;
// ADR-025 phase 3: where the drawn torch's flame is this frame (the top of
// its glowing head, a little over it), when one is drawn in the hand. The
// carried light sits there, and the flame and spark emitters treat it as one
// more fire (carried_fire).
bool  g_torch_head_ok = false;
float g_torch_head[3] = {0, 0, 0};
const float kTorchFlameAbove = 0.15f;   // the light over the head top, m: the flames are thrown 0.15 m under it (flame_frame), so they start AT the top
// The light carried in the hand as a fire: the renderer's torch, at the drawn
// head. False when nothing is carried or no torch is drawn (first person).
bool carried_fire(engine::LocalLight& out);
int  held_item_now();   // the item in the right hand, -1 for empty hands
// How the arm carries the item in hand (its held.hold_anim, null for none).
const char* held_hold_anim(float& weight);
bool held_in_hand();
void build_held_models();
// On foot: a jog by default, Shift sprints, Caps Lock (toggled) walks --
// each near the speed its clip covers (5.4, 8.3 and 1.0 m/s), so the
// stride a clip shows is the stride physics moves.
const float kJogSpeed = 5.0f, kSprintSpeed = 8.0f, kWalkSpeed = 1.4f;
// ... less what the load worn and the tool in hand take off a run (docs/adr-033);
// a walk keeps its own.
float jog_speed();
float sprint_speed();
float g_cam_dist = 4.5f;        // wanted, metres; 0 is first person
float g_cam_dist_now = 4.5f;    // after collision, eased back out
float& g_char_yaw = g_me.yaw;        // the character's facing, Camera's convention
float& g_char_speed = g_me.speed;      // horizontal, m/s, from what physics did
bool& g_crouch = g_me.crouch;         // crouched (Left Ctrl toggles, on land; ADR-007)
float g_prev_feet[3] = {0.0f, 0.0f, 0.0f};
bool  g_have_prev_feet = false;
std::vector<float> g_bones;
const float kCamDistMin = 1.2f, kCamDistMax = 18.0f;
const float kFirstPersonBelow = 0.9f;   // zooming in past this goes to the eye
const float kCamPivot = 1.55f;          // over the feet: the shoulders
// CROUCHED, the pivot and the eye come down with the body
// (PhysicsWorld::kCrouchHeight, 1.20 m against 1.70), eased rather than
// snapped: 0 standing, 1 crouched.
const float kCrouchCamDrop = 0.50f;
float g_aim_cam = 0.0f;        // 0 behind the player, 1 over the shoulder, aiming a throw
float g_crouch_cam = 0.0f;

bool first_person() { return g_cam_dist < kFirstPersonBelow; }

// THE RAFTS (docs/adr-023-raft.md): what has been launched, and the one the
// player sits in. Declared up here because the character's animation and
// the camera have to know whether it is seated; everything else about them
// is with the building code below.
engine::build::Rafts g_rafts;
const engine::build::Raft* raft_aboard() {
    return g_rafts.aboard() ? g_rafts.find(g_rafts.aboard()) : nullptr;
}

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

// The move the player is making this frame and how far through it (after the
// swing and the throw, below), how much of the body's way was the move's own,
// and whether it holds the facing to the look.
const engine::Move* move_now(float& u);
bool  move_faces();
// WHAT SOMEBODY IS AT, one thing at a time, out of all that a Player holds of it, and the
// move that is, for anybody: `shield` the one on their arm, -1 none. What is sent of a
// person is the first, so what others see is made by the second as their own machine makes it.
void what_at(const engine::player::Player& p, sv::Act& act, float& t, int& with);
int  held_tool(const engine::player::Player& p);      // the tool in their hand, -1 none
const engine::Move* move_of(sv::Act act, float t, int with, int shield, float& u);
// A committed swing (docs/adr-031): the body is its own until it is through.
// swing_yaw and swing_pitch are where it was aimed, or the look with none.
bool  swing_locked();
bool  swing_holds_feet();
// THE BOW (docs/adr-037 part 3): the left button draws, letting go looses.
engine::player::BowDraw& g_archer = g_me.bow;
int  bow_in_hand();        // the item, or -1
void place_bow(bool show);
// THE GUARD (docs/adr-037): the right button holds up what is in the hand, if it
// is a weapon and not one that is thrown.
engine::player::Guard& g_guard = g_me.guard;
const engine::player::ToolStats* guard_tool(const engine::player::Player& p);
// The shield worn, on the arm and whole: -1 with none, or with both hands on what
// they hold, when it is on the back.
int shield_on_arm(const engine::player::Player& p);
// What somebody would hold up, if anything: the shield, else the weapon.
bool guard_with(const engine::player::Player& p, engine::player::GuardStats& g);
using Met = engine::mobs::Combat::Met;   // what a blow found
void guard_shows(const engine::player::Player& p, Met met);
Met meet_guard(engine::player::Player& p, engine::mobs::Combat::Blow& b);
uint64_t g_blocks = 0, g_parries = 0;    // this session, for the tests
// THE DODGE (docs/adr-032): crouch at a jog or a sprint rolls the way the
// player is going. Once begun it is as committed as a swing.
engine::player::DodgeRun& g_dodge = g_me.dodge;
// POISE (docs/adr-033): what blows have worn off the player's, and the stagger
// when it is gone. Nothing the player asks for is done in one.
engine::Poise& g_poise = g_me.poise;
bool& g_stagger_strike = g_me.stagger_strike;   // a swing asked for as it ends
bool  body_locked();          // a swing's, a dodge's or a stagger's
bool  feet_held();            // ... and the walk with it
bool  dodge_safe(const engine::player::Player& p);   // no blow finds them
const char* dodge_clip(float& t);
float swing_yaw();
float swing_pitch();
float& g_lunge_speed = g_me.lunge_speed;       // m/s a thrust added to the walk this frame

// After physics has moved the capsule: the character's speed, facing and
// pose. (vx, vz) is the velocity asked for, which decides the facing.
void lying(engine::LocomotionInput& in);
void update_character(float dt, float t, float vx, float vz) {
    if (!g_anim.ready()) return;
    float speed = 0.0f;
    if (g_have_prev_feet && dt > 1e-5f) {
        const float dx = g_feet[0] - g_prev_feet[0], dz = g_feet[2] - g_prev_feet[2];
        speed = std::sqrt(dx * dx + dz * dz) / dt;
        if (speed > 30.0f) speed = 0.0f;   // a teleport, not a stride
        // A thrust's step is the move's, not a stride of the walk.
        speed = (std::max)(0.0f, speed - g_lunge_speed);
    }
    const float vy = (g_have_prev_feet && dt > 1e-5f) ? (g_feet[1] - g_prev_feet[1]) / dt : 0.0f;
    for (int k = 0; k < 3; ++k) g_prev_feet[k] = g_feet[k];
    g_have_prev_feet = true;
    g_char_speed += (speed - g_char_speed) * (1.0f - std::exp(-12.0f * dt));
    // SEATED ON A RAFT: crouched at the tiller, still, facing the bow --
    // the raft's way is not a stride.
    const engine::build::Raft* raft = raft_aboard();
    if (raft) {
        g_char_speed = 0.0f;
        g_char_yaw = raft->yaw;
    }
    if (raft || abed()) {
    } else if (g_poise.staggered()) {     // it faces as it did when it was struck
    } else if (g_dodge.on) {
        g_char_yaw = g_dodge.yaw;
    } else if (swing_locked()) {
        g_char_yaw = swing_yaw();      // where it was aimed, wherever the camera has gone
    } else if (first_person() || g_throw.aiming() || g_guard.up || g_archer.on || move_faces()) {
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
    in.crouch = g_crouch || raft != nullptr;
    in.held = held_in_hand();
    in.hold_anim = held_hold_anim(in.hold_weight);
    if (raft) { in.grounded = true; in.swimming = false; in.vertical = 0.0f; }
    if (abed()) lying(in);
    in.move = move_now(in.move_u);
    in.bow = bow_in_hand() >= 0;
    in.bow_up = g_archer.on || g_archer.recovering();
    in.shield_up = g_guard.up && shield_on_arm(g_me) >= 0;
    if (g_dodge.on) {
        in.body_clip = dodge_clip(in.body_t);
        in.crouch = false;
        in.grounded = true;      // off a ledge it finishes the roll
    }
    in.aim_pitch = swing_pitch();
    {
        const int it = held_item_now();
        in.held_mid = it >= 0 && size_t(it) * 3 + 1 < g_thrown_mid.size() ? g_thrown_mid[size_t(it) * 3 + 1] : 0.0f;
    }
    g_anim.update(in);
}

// How wide the player lays the ground cover over, and how far -- a tip
// displacement as a fraction of a blade's height, where ~1 is lying over.
// Both were tuned on stills by the analytic spike this replaced.
const float kPushRadius = 0.5f;
const float kPushStrength = 1.4f;
// Crouched: a third of the lean over a narrower disc -- the blades part
// round the body and stay standing (stealth's grass cover is about them).
const float kCrouchPushRadius = 0.35f;
const float kCrouchPushStrength = 0.45f;
bool g_trample = true;           // --no-trample, for A/B
// THE GORE SLIDER (docs/adr-018 decision 6; Graphics, saved; --gore <k>):
// 0 a body fades away whole, 1 the default burst, up to 6 ludicrous. It
// multiplies every count and the chunks' size; the body's own mass scales
// it first. `kGoreScale` is what the slider's 1 MEANS against the burst the
// numbers in creatures.json were tuned to: the default was doubled for fun
// (2026-12-13), and doing it here keeps a saved slider meaning the same
// "x the default" it always did.
const float kGoreScale = 2.0f;
const float kGoreSliderMax = 6.0f;   // 12x the tuned burst, 4x the old top of the range
float g_gore = 1.0f;
// --translucent-test (docs/adr-013 phase 1): the guard that the TRANSLUCENT
// pass draws at all, draws SOFTLY rather than as a cut-out, is cut by the
// depth it tests against, and applies its OWN haze at the element's own
// distance. Nothing else in the engine can see any of those.
// --no-smoke: the A/B for ADR-014 phase 1. The fires keep their flames and
// their sparks; only the plume goes.
bool  g_smoke = true;
bool  g_trans_test = false;
float g_trans_near[3] = {0, 0, 0}, g_trans_far[3] = {0, 0, 0};
float g_trans_ground[3] = {0, 0, 0}, g_trans_buried[3] = {0, 0, 0};
int   g_trans_emit_near = 0, g_trans_emit_far = 0;
int   g_trans_emit_ground = 0, g_trans_emit_buried = 0;
bool  g_trans_ground_ok = false;
// BIOMES_TRANS_BURIED_UP=1: the depth test's MUTANT. It puts the buried
// subject the same distance ABOVE the ground instead of below, where it
// must be drawn -- so the check that says "an element behind the ground is
// not drawn" can be watched going red. Without it the check is only ever
// seen passing, and a check that has never failed has never been tested;
// this one spent two sessions reporting the drift in its own box.
bool  g_trans_buried_up = std::getenv("BIOMES_TRANS_BURIED_UP") != nullptr;
// ...and how far down, and how big. Both are env vars because the right
// answer is a SWEEP: the box has to land where the frame is quiet AND
// clear of three other subjects, and neither is predictable from the
// camera -- the first three attempts at it were arithmetic on a
// projection nothing printed.
float g_trans_buried_m =
    std::getenv("BIOMES_TRANS_BURIED_M") ? float(std::atof(std::getenv("BIOMES_TRANS_BURIED_M"))) : 24.0f;
float g_trans_buried_scale =
    std::getenv("BIOMES_TRANS_BURIED_SCALE") ? float(std::atof(std::getenv("BIOMES_TRANS_BURIED_SCALE"))) : 1.0f;
float g_trans_near_d = 0.0f, g_trans_far_d = 0.0f, g_trans_far_size = 1.1f;
// Phase 2's sorting pair: one ray, two depths, overlapping on screen.
const float kTransPairNear = 5.0f, kTransPairFar = 13.0f;
// The sort's cap, mirrored for the guard (engine/particles/particle_sort.h).
const int kTransSortNCheck = 2048;
float g_trans_pair_near[3] = {0, 0, 0}, g_trans_pair_far[3] = {0, 0, 0};
// --particle-burst (ADR-008 phase 2): the guard that the particle layer
// has something to draw. Nothing else in the engine can see it.
bool  g_particle_burst = false;
// Where the lighting burst was thrown, and whether there was ground to
// throw it over: the group light's subject (ADR-008 decision 7).
float g_particle_lit[3] = {0.0f, 0.0f, 0.0f};
bool  g_particle_lit_ok = false;
int   g_particle_emitted = 0;
int   g_particle_fail = 0;
// --emitter-cycle (with --shot): put an emissive piece into whatever
// build is loaded, settle the surface cache, take it away again,
// settle, and assert the room is back where it started. A COLD START
// CANNOT SEE A FAILURE HERE -- the atlas is filled and every piece
// traced, so a save renders right while the session that did the
// removal does not, which is exactly how one was reported.
bool  g_emitter_cycle = false;
// Where to put it: the camera's own reach by default, or --emitter-at,
// which is how the ring the invalidation dirties gets tested at all --
// the interesting pieces are the ones FURTHEST from the lamp.
float g_emitter_at[3] = {0.0f, 0.0f, 0.0f};
bool  g_emitter_at_set = false;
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
void corpses_frame(float dt);
void corpses_pay_all();
double wall_s();

// Sparks off the campfires (ADR-008 phase 3). A fire is a steady source
// rather than an event, so this is the one emitter on a clock: a small
// burst every `every` seconds from each fire near the camera, rising on
// its own buoyancy and blown with the wind like everything else.
//
// Only fires in reach: a spark is centimetres across and the per-kind
// budget is a thousand, so spending it on fires over the horizon would
// starve the one the player is standing at -- the trample map's rule
// about whose trail matters, in a different coat.
bool carried_fire(engine::LocalLight& out) {
    if (!g_renderer.carried_torch() || !g_torch_head_ok) return false;
    out = engine::make_torch();
    // An id of its own for the emitters' hashes; the renderer's own torch is
    // light 0, but nothing here is the renderer's light list.
    out.id = 0x70C4u;
    for (int k = 0; k < 3; ++k) out.pos[k] = g_torch_head[k];
    return true;
}

void spark_frame(float dt) {
    static float acc = 0.0f;
    static unsigned tick = 0;
    const float every = 0.11f;
    acc += dt;
    if (acc < every) return;
    acc = 0.0f;
    ++tick;
    const float reach2 = 45.0f * 45.0f;
    std::vector<engine::LocalLight> burning = g_renderer.lights();
    {
        engine::LocalLight t;
        if (carried_fire(t)) burning.push_back(t);
    }
    for (const engine::LocalLight& l : burning) {
        // A FLAME, not every light. `flicker` is already the engine's own
        // word for it (0 steady, 1 a flame), so the cave mushrooms -- which
        // are local lights too, 4 lumens of steady blue -- do not throw
        // orange sparks, which they would have the moment anyone walked
        // into a cave.
        // ANY flicker at all is a flame. The threshold used to be 0.5,
        // which is slack and not a rule: everything that must stay dark
        // sets flicker EXACTLY zero (the cave mushrooms, the particle
        // groups' own lights), and the one thing between was a candle
        // authored at 0.45 for a gentle guttering -- which silently put
        // its flame out. A number that decides a yes/no should be read
        // as the yes/no it is.
        if (l.flicker <= 0.0f) continue;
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
        // Off the top of the flame, which is taller as the fire is wider: a
        // campfire's 0.22 m over its light, a torch's 8 cm (it was 0.22 for
        // every fire, so a carried torch's sparks would have started in the
        // air a hand's breadth over its flame).
        const float at[3] = {l.pos[0], l.pos[1] + 0.44f * radius, l.pos[2]};
        const float up[3] = {0.0f, 1.0f, 0.0f};
        for (int b = 0; b < bursts; ++b) g_renderer.emit_particles("spark", at, up, radius);
    }
}

// FLAMES off the same fires (particles.json's `flame`): what a fire looks
// like, where spark_frame is what it throws. A continuous emitter, so it
// runs every frame rather than on the sparks' 0.11 s clock -- a lick of
// flame lives half a second, and a batch born together every tenth of a
// second reads as a pulse.
//
// ONE RULE FOR EVERY FIRE, from the lumens the light already carries, as
// the sparks take theirs: a campfire's 1500 is the reference, its flame
// half a metre across; a torch's 200 is a flame a third of the size at a
// third of the rate. A CANDLE is under that and gets the `wick_flame` row
// instead -- the same look at a wick's size with a motion of its own, since
// blobs that small rising at a campfire's speed would be a fountain, not a
// wick. Its "drawn emissive" was the whole 18 cm stick glowing in the lamp
// panel's cap pattern, which read as a white block and never as a flame.
//
// Emitted from BELOW the light, among the fuel: the light sits where the
// flame is brightest, which is half way up it.
void flame_frame(float dt) {
    if (dt <= 0.0f) return;
    // Every fire's flame is FLAME CARDS now (docs/adr-025, "The flame"),
    // drawn by the renderer: a column of buoyant blobs read as separate
    // drops, worst of all in a wind. These particles are the A/B
    // (--no-flame-cards) and nothing else.
    if (g_renderer.flame_cards_on()) return;
    static unsigned tick = 0;
    ++tick;
    const float reach2 = 60.0f * 60.0f;
    const float kRef = 1500.0f;      // a campfire: the size every number is relative to
    const float kRate = 130.0f;      // ...and the blobs a second it throws
    const float kMinLumens = 100.0f; // a torch and up
    // A WICK: blobs a second for a candle's 13 lm, and the reach -- a flame
    // a few centimetres high is under a pixel well before sixty metres.
    const float kWickRef = 13.0f;
    const float kWickRate = 80.0f;
    const float wick_reach2 = 30.0f * 30.0f;
    int fires = 0, wicks = 0;
    std::vector<engine::LocalLight> burning = g_renderer.lights();
    {
        engine::LocalLight t;
        if (carried_fire(t)) burning.push_back(t);   // the torch in the hand (ADR-025)
    }
    for (const engine::LocalLight& l : burning) {
        if (l.flicker <= 0.0f) continue;
        const float dx = l.pos[0] - g_camera.x, dy = l.pos[1] - g_camera.y,
                    dz = l.pos[2] - g_camera.z;
        if (l.lumens < kMinLumens) {
            if (dx * dx + dy * dy + dz * dz > wick_reach2) continue;
            // The candles share the request queue with every fire, so the
            // nearest few dozen are the ones with flames.
            if (++wicks > 32) continue;
            const float s = std::sqrt(l.lumens / kWickRef);
            const float scale = (std::min)(2.0f, (std::max)(0.6f, s));
            const float want = kWickRate * dt;
            int n = int(want);
            const unsigned h = (l.id * 2654435761u) ^ (tick * 40503u);
            if (float((h >> 8) & 0xffffu) * (1.0f / 65536.0f) < want - float(n)) ++n;
            if (n <= 0) continue;
            // From under the light, which is the flame's bright middle: the
            // wick's tip, where the flame stands, is the wax's top, and
            // pieces.json puts a candle's light 3 cm over it. Slow rise and
            // short lives (the row) keep a dozen blobs overlapping in one
            // teardrop: at a terminal rise of a quarter metre a second they
            // came apart into a stack of separate drops.
            const float at[3] = {l.pos[0], l.pos[1] - 0.03f * scale, l.pos[2]};
            const float up[3] = {0.0f, 1.0f, 0.0f};
            g_renderer.emit_particles("wick_flame", at, up, 0.003f * scale, scale, n);
            continue;
        }
        if (dx * dx + dy * dy + dz * dz > reach2) continue;
        // A burst per fire per frame takes a request slot each, and the
        // queue is shared with every chip and drop of blood: the nearest
        // few dozen fires are all anyone can see the flames of anyway.
        if (++fires > 48) break;
        const float s = std::sqrt(l.lumens / kRef);
        const float scale = (std::min)(1.3f, (std::max)(0.3f, s));
        const float want = kRate * scale * dt;
        int n = int(want);
        const unsigned h = (l.id * 2654435761u) ^ (tick * 40503u);
        if (float((h >> 8) & 0xffffu) * (1.0f / 65536.0f) < want - float(n)) ++n;
        if (n <= 0) continue;
        const float at[3] = {l.pos[0], l.pos[1] - 0.42f * scale, l.pos[2]};
        const float up[3] = {0.0f, 1.0f, 0.0f};
        // The bed is narrower than the stones round it: the flames come
        // off the middle of the fire, the sparks off all of it.
        g_renderer.emit_particles("flame", at, up, 0.24f * scale, scale, n);
    }
}

// WHAT EACH FIRE ACTUALLY THREW, for --smoke-test alone (null otherwise,
// so this costs a null check a fire a frame). The LIVE count is a sample
// of a random rate and a ratio of two small samples cannot be asserted on:
// at eight seconds two IDENTICAL campfires came out at 15 and 25 elements,
// which is a 1.7x spread on a law whose whole claim is a 2.74x. Cumulative
// emission over a longer run is the same law with a fraction of the noise.
std::map<unsigned, int>* g_smoke_tally = nullptr;
// Smoke's elements and its three rules, on the CPU (docs/adr-014
// decision 1). Configured once the particle table has loaded.
engine::SmokeField g_smoke_field;
bool g_smoke_escape = true;   // --no-smoke-escape: phase 2's A/B and its MUTANT

// SMOKE off a fire (docs/adr-014 phase 1; particles.json's `smoke`, drawn by
// ADR-013's translucent layer). The first thing in the game to use that
// layer -- until now its only rows were ones the guard threw.
//
// The same shape as flame_frame above and for the same reason: the rate and
// the size come from the LIGHT'S OWN LUMENS, so a campfire plumes and a
// torch wisps with one law and nothing to keep in step by hand. The gate is
// `flicker > 0`, the engine's word for a flame, which is what keeps the cave
// mushrooms (steady blue, 4 lumens) from smoking -- and it is `> 0` rather
// than a threshold because of the recorded trap: the sparks' gate was
// `flicker < 0.5`, which silently put out a candle authored at 0.45.
//
// LARGE AND FEW (ADR-014 decision 1): a couple of elements a second over an
// eight-second life is twenty-odd per fire. That is the decision everything
// else in ADR-013 rests on -- the one-workgroup sort, the O(n^2) shadow, a
// volumetric bake per element.
// THE WORLD, AS THE THREE RULES SEE IT (docs/adr-014 decision 2 and 3).
// Three callbacks and nothing else, so `SmokeField` knows nothing about
// the renderer, the near field or worldgen -- the line TreeFelling keeps
// against engine/build, kept here for the same reason: phase 3 adds the
// pieces by widening `solid`, and the rules do not change.
// Set once the construction layer is up (below, where g_structures is):
// smoke_env is declared above those globals and must not reach forward
// into them.
std::function<bool(const float[3], const float[3])> g_piece_blocked;

engine::SmokeField::Env smoke_env() {
    engine::SmokeField::Env env;
    env.no_sky = engine::SkyAccess::kNoSky;
    env.sky = [](float x, float y, float z) {
        return g_renderer.near_field().sky_dist_at(x, y, z);
    };
    // The EDITED field: a tunnel the player dug is as real a ceiling as
    // a cave's, and the flood labels the edits too.
    env.solid = [](float x, float y, float z) {
        return g_world.edited_density(x, y, z) > 0.0f;   // POSITIVE is rock
    };
    env.wind = [](float x, float y, float z, float out[3]) {
        const engine::WeatherState& w = g_world.weather_state();
        const float g = wind_gust_at(x, z, w.wind_dir[0], w.wind_dir[1], w.gust,
                                     w.drift[0], w.drift[1],
                                     float(g_world.weather_time()));
        // ...AND SHELTERED BY WHAT IS OVER IT, which `pt_wind` does with
        // `pt_cover` and this has to do for itself. Without it the open
        // sky's wind blows down a tunnel: drag pulls every element
        // towards a 7.6 m/s airstream while the escape rule's own
        // terminal speed is kEscape / drag, about 2.9, so the plume is
        // held against the wall and travels a METRE in thirty seconds.
        // The flood's own label is the shelter: air with open sky above
        // it reads 0, and nothing under rock does.
        const unsigned char sky = g_renderer.near_field().sky_dist_at(x, y, z);
        const float shelter = sky == 0 ? 1.0f : 0.0f;
        const float s = w.wind_speed * g * shelter;
        out[0] = w.wind_dir[0] * s; out[1] = 0.0f; out[2] = w.wind_dir[1] * s;
    };
    // WHAT THE PLAYER HAS BUILT (phase 3): the BVH every other ray in
    // this engine already goes through. Null where nothing is built, so
    // the shipping world pays one null check an element.
    env.piece_blocked = g_piece_blocked;
    if (!g_smoke_escape) {
        // The MUTANT: no gradient and no room to find a way out of.
        env.sky = nullptr;
        env.piece_blocked = nullptr;
    }
    return env;
}

// SMOKE OFF A BODY ON FIRE: a small dark puff now and then from the tip of
// each of its flames (body_flames put them there), so it leaves the whole body
// and trails behind one that runs.
std::vector<engine::Renderer::BodyFlame> g_body_flames;
uint64_t g_body_puffs = 0;          // this session (the tests)
void body_smoke_frame(float dt) {
    static unsigned tick = 0;
    ++tick;
    const float kEach = 4.0f;       // a second, off each tongue
    for (const engine::Renderer::BodyFlame& b : g_body_flames) {
        unsigned h = (b.key * 2246822519u) ^ (tick * 2654435761u);
        h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13;
        if (float(h & 0xffffu) * (1.0f / 65536.0f) >= kEach * dt) continue;
        const float at[3] = {b.at[0], b.at[1] + 0.8f * b.height, b.at[2]}, up[3] = {0.0f, 1.0f, 0.0f};
        g_renderer.emit_particles("body_smoke", at, up, 0.05f, (std::min)(2.5f, (std::max)(0.6f, b.height / 0.45f)), 1);
        ++g_body_puffs;
    }
}

void smoke_frame(float dt) {
    if (dt <= 0.0f || !g_smoke) return;
    body_smoke_frame(dt);
    // Configured on the first tick, once the particle table is up. The
    // kind and colour WORDS come from Particles, which packs them the way
    // cs_spawn does, so a CPU-filled record cannot land in the wrong draw
    // pass.
    if (!g_smoke_field.ready()) {
        const int sk = g_renderer.particle_kind_index("smoke");
        if (sk < 0) return;
        unsigned kw = 0, cw = 0;
        g_renderer.particles().packed_words(sk, kw, cw);
        g_smoke_field.configure(sk, g_renderer.particles().table().kinds[size_t(sk)], kw, cw);
    }
    static unsigned tick = 0;
    ++tick;
    // Further than the flames reach: a plume is tens of metres tall and is
    // the thing you see across a valley long before the fire under it.
    const float reach2 = 140.0f * 140.0f;
    const float kRef = 1500.0f;        // a campfire, as everywhere else
    // ELEMENTS A SECOND at a campfire's size. It was 2.4, and a player
    // watching a plume said it read as blobs "being emitted one at a
    // time" -- which at 2.4 a second against a six-to-eleven-second life
    // is literally what it was: twenty elements, far enough apart in time
    // to be counted. 4.2 is about thirty-five live, which is a column
    // rather than a string of beads, and still LARGE AND FEW by ADR-014
    // decision 1 -- the sort's cap is 2,048 and the cross-element shadow
    // is 35 x 35 pair tests.
    const float kRate = 4.2f;
    const float kMinLumens = 100.0f;   // a torch and up, as the flames
    int fires = 0;
    for (const engine::LocalLight& l : g_renderer.lights()) {
        if (l.flicker <= 0.0f || l.lumens < kMinLumens || l.body) continue;   // a body's is its own, above
        const float dx = l.pos[0] - g_camera.x, dy = l.pos[1] - g_camera.y,
                    dz = l.pos[2] - g_camera.z;
        if (dx * dx + dy * dy + dz * dz > reach2) continue;
        if (++fires > 24) break;   // the queue is shared; see flame_frame
        const float s = std::sqrt(l.lumens / kRef);
        const float scale = (std::min)(1.4f, (std::max)(0.35f, s));
        const float want = kRate * scale * dt;
        int n = int(want);
        // The fractional part, rolled per fire per tick, so a rate under
        // one a frame is still honoured on average rather than truncated.
        const unsigned h = (l.id * 2246822519u) ^ (tick * 83492791u);
        if (float((h >> 8) & 0xffffu) * (1.0f / 65536.0f) < want - float(n)) ++n;
        if (n <= 0) continue;
        // ABOVE the flames, which are thrown below the light: smoke leaves
        // where the flame ends, not where it starts.
        const float at[3] = {l.pos[0], l.pos[1] + 0.55f * scale, l.pos[2]};
        // THE CPU OWNS THESE (docs/adr-014 decision 1), so the burst goes
        // to the SmokeField and not through the GPU's spawn queue. A fire
        // does not move, so the air round it is asked to be labelled once
        // and kept -- decision 3's own words -- and a dig invalidates it
        // like everything else.
        g_smoke_field.emit(at, 0.20f * scale, scale, n, l.id * 2654435761u + tick);
        g_renderer.near_field().request_blocks_near(at, 24.0f);
        if (g_smoke_tally) (*g_smoke_tally)[l.id] += n;
    }
    // ...and then they THINK, and the finished records go over to be
    // drawn. One handover a frame, whatever was emitted.
    g_smoke_field.step(dt, smoke_env());
    g_renderer.particles().write_cpu_slice(g_smoke_field.kind(),
                                           g_smoke_field.elements().data(),
                                           int(g_smoke_field.size()));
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
// Defined with the sound helpers further down (docs/adr-020-audio.md):
// the one way the game makes a noise, and a step heard.
bool sound(const char* id, const float* pos, float gain = 1.0f, float pitch = 1.0f);
void footstep_shows(const float back[3]);
void ear_position(float out[3]);
int sound_occlusion(const float ear[3], const float src[3]);

void footstep_frame() {
    static int   half = -1;       // which foot the animator had down
    static float walked = 0.0f;   // ...or how far since the last step, with none
    if (!g_walk || g_dodge.on || g_poise.staggered() || !g_physics.character_supported() ||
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
    // ...and HEARD (docs/adr-020-audio.md): on wood where a built piece is
    // underfoot, else on the ground, as loud as the gait the stealth model
    // gives this pace -- one number for the ear and for the satyr.
    footstep_shows(dir);
}

void dress_player();   // what they wear, drawn: with the held models below

// Hand the renderer this frame's pose (or nothing), and the torch's hand.
// The map's explored mask (ADR-016 phase 2), defined with the rest of the
// map further down: publish_character reveals from it, the character's save
// carries it.
void explore_frame();
bool explored_save(const std::string& character_path, std::string& err);
void explored_load(const std::string& character_path);

void place_shield(bool show);
void publish_character() {
    // What is standing in the ground cover, pressed into the trample map
    // (trample.h): the player, the creatures near them, and every felled log
    // and stump. In that order, because the map takes 64 capsules a frame
    // and the player's own trail is the one nobody will forgive missing.
    if (g_trample) stamp_trample();
    // ...and the map round them, revealed as they go (ADR-016 phase 2).
    explore_frame();
    // ...and the grit off the boot, from the same two positions.
    footstep_frame();
    g_last_feet[0] = g_feet[0];
    g_last_feet[1] = g_feet[2];
    g_have_last_feet = true;
    const bool show = g_walk && g_anim.ready() && !first_person();
    if (show) g_anim.skin(g_feet, g_char_yaw, g_bones);
    g_renderer.character().set_pose(g_bones, show);
    dress_player();
    // What the hand holds (ADR-025), placed by the grip socket the animator
    // worked out from this character's own fist. Phase 1 draws one test haft
    // for every item in hand.
    {
        float socket[12];
        const int item = show ? held_item_now() : -1;
        const int model = item >= 0 && size_t(item) < g_held_models.size() ? g_held_models[size_t(item)] : -1;
        const bool held = model >= 0 && g_anim.held_matrix(g_feet, g_char_yaw, socket);
        g_renderer.character().set_held(held ? model : -1, held ? socket : nullptr);
        place_shield(show);
        place_bow(show);
        // A TORCH's flame is at its own drawn head (phase 3), and a little
        // over it: a light sits where a flame is brightest, half way up it.
        g_torch_head_ok = false;
        if (held && size_t(item) * 4 + 3 < g_held_flame.size() && g_held_flame[size_t(item) * 4 + 3] > 0.5f) {
            const float* fp = &g_held_flame[size_t(item) * 4];
            for (int k = 0; k < 3; ++k)
                g_torch_head[k] = socket[k * 4 + 0] * fp[0] + socket[k * 4 + 1] * fp[1] + socket[k * 4 + 2] * fp[2] +
                                  socket[k * 4 + 3];
            g_torch_head[1] += kTorchFlameAbove;
            g_torch_head_ok = true;
        }
    }
    static int hand = -2;
    if (hand == -2) hand = g_anim.ready() ? g_renderer.character().model().find("hand_r") : -1;
    float p[3];
    if (g_torch_head_ok) {
        g_renderer.set_torch_anchor(g_torch_head);
    } else if (show && g_anim.joint_world(hand, g_feet, g_char_yaw, p)) {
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
    {
        const float want = g_physics.character_crouched() && !g_dodge.on ? 1.0f : 0.0f;
        g_crouch_cam = dt > 0.0f ? g_crouch_cam + (want - g_crouch_cam) * (1.0f - std::exp(-10.0f * dt))
                                 : want;
    }
    const float stance_drop = kCrouchCamDrop * g_crouch_cam;
    if (first_person()) {
        g_camera.x = g_feet[0];
        g_camera.y = g_feet[1] + kEyeAboveFeet - stance_drop;
        g_camera.z = g_feet[2];
        g_cam_dist_now = 0.0f;
        g_renderer.set_dof_ignore(0.0f);
        return;
    }
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    float pivot[3] = {g_feet[0], g_feet[1] + kCamPivot - stance_drop, g_feet[2]};
    const float back[3] = {-fwd[0], -fwd[1], -fwd[2]};
    const float margin = 0.3f;
    float allowed = g_cam_dist;
    int prop = 0;
    // AIMING A THROW (docs/adr-027) the camera eases out over the right
    // shoulder: from straight behind, the arc runs up the middle of the
    // player's own back and cannot be read. Never into a wall beside them.
    {
        const float want = g_throw.aiming() || g_archer.on ? 1.0f : 0.0f;
        g_aim_cam += (want - g_aim_cam) * (dt > 0.0f ? 1.0f - std::exp(-12.0f * dt) : 0.0f);
        if (g_aim_cam > 0.002f) {
            float out = 0.95f * g_aim_cam;
            const float wall = g_physics.probe_ray(pivot, right, out + margin, prop);
            if (wall >= 0.0f) out = (std::max)(0.0f, (std::min)(out, wall - margin));
            for (int k = 0; k < 3; ++k) pivot[k] += right[k] * out;
            pivot[1] += 0.2f * g_aim_cam;
        }
    }
    const float hit = g_physics.probe_ray(pivot, back, g_cam_dist + margin, prop);
    if (hit >= 0.0f) allowed = (std::max)(0.0f, hit - margin);
    // The heightfield too: physics holds only what has streamed near the
    // player, and the ray can slip between two chunks' shapes.
    const engine::SeedGround& wg = g_world.ground();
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
    // The depth of field's autofocus looks past the player's own body: the
    // camera looks at the pivot, so the head is in the middle of the view.
    g_renderer.set_dof_ignore(g_cam_dist_now + 0.8f);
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
    // The nearest standing trees, for framing a tree still with a --cam:
    // --pick marches the terrain and never hits a trunk.
    {
        std::vector<std::pair<float, const worldgen::TreeInstance*> > close;
        for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) {
            const float dx = t.x - x, dz = t.z - z;
            close.push_back(std::make_pair(dx * dx + dz * dz, &t));
        }
        const size_t k = (std::min)(close.size(), size_t(6));
        std::partial_sort(close.begin(), close.begin() + k, close.end(),
                          [](const std::pair<float, const worldgen::TreeInstance*>& a,
                             const std::pair<float, const worldgen::TreeInstance*>& b) { return a.first < b.first; });
        const std::vector<worldgen::TreeSpecies>& sp = g_world.ground().table().trees.species;
        const std::vector<worldgen::TreeInstance>& st = g_world.tree_field().standing();
        const std::vector<float>& sl = g_world.tree_field().standing_slope();
        auto slope_of = [&](const worldgen::TreeInstance* t) {
            const size_t i = size_t(t - st.data());
            return i < st.size() && 2 * i + 1 < sl.size() ? std::sqrt(sl[2 * i] * sl[2 * i] + sl[2 * i + 1] * sl[2 * i + 1])
                                                          : 0.0f;
        };
        for (size_t i = 0; i < k; ++i) {
            const worldgen::TreeInstance& t = *close[i].second;
            std::fprintf(f, "  tree %s (variant %u): (%.1f, %.1f, %.1f) %.1f m tall, %.0f m away, ground slope %.2f\n",
                         t.species < sp.size() ? sp[t.species].name.c_str() : "?", unsigned(t.variant % 4u),
                         t.x, t.y, t.z, t.height, std::sqrt(close[i].first), slope_of(&t));
        }
        // And the tallest-and-steepest within 300 m: the subject for a look at
        // the root flare bent onto a hillside (trees.hlsl's flare_bend).
        const worldgen::TreeInstance* best = nullptr;
        float best_s = 0.0f, best_score = 0.0f;
        for (size_t i = 0; i < close.size(); ++i) {
            if (close[i].first > 300.0f * 300.0f || close[i].second->height < 10.0f) continue;
            // Scored by how far the flare reaches down the slope: slope x size
            // x the species' roots (a birch has almost none, a beech the most).
            const float s = slope_of(close[i].second);
            const float score = s * close[i].second->height * g_renderer.trees().look(close[i].second->species).roots;
            if (score > best_score) { best_score = score; best_s = s; best = close[i].second; }
        }
        if (best) {
            const size_t bi = size_t(best - st.data());
            std::fprintf(f, "  steepest big rooted tree: %s (%.1f, %.1f, %.1f) %.1f m tall, ground slope %.2f (dh/dx %.2f, dh/dz %.2f)\n",
                         best->species < sp.size() ? sp[best->species].name.c_str() : "?",
                         best->x, best->y, best->z, best->height, best_s, sl[2 * bi], sl[2 * bi + 1]);
        }
    }
    const std::vector<worldgen::RockInstance>& rs = g_world.rock_field().rocks();
    const worldgen::RockTable& rt = g_world.ground().table().rocks;
    const size_t nk = rt.kinds.size();
    std::vector<size_t> per(nk, 0);
    double big = 0.0;
    for (const worldgen::RockInstance& r : rs) {
        if (r.kind < nk) ++per[r.kind];
        big = (std::max)(big, double(r.size));
    }
    std::string counts;
    for (size_t k = 0; k < nk; ++k) {
        if (!per[k]) continue;
        char one[80];
        std::snprintf(one, sizeof(one), "%s%zu %s", counts.empty() ? "" : ", ", per[k], rt.kinds[k].name.c_str());
        counts += one;
    }
    std::fprintf(f, "rocks: %zu resident (%s; largest %.1f m), %zu drawn, %zu triangles, %zu colliders\n",
                 rs.size(), counts.empty() ? "none" : counts.c_str(), big, g_renderer.rocks().drawn(),
                 g_renderer.rocks().triangles(), g_renderer.rocks().colliders());
    // The nearest of every kind that is resident at all: with nine ore kinds
    // beside the two plain ones, "the nearest outcrop" is no longer the
    // interesting line -- which ORE is within walking distance is.
    for (size_t kind = 0; kind < nk; ++kind) {
        const bool boulder = g_renderer.rocks().kind_is_boulder(int(kind));
        const worldgen::RockInstance* best = nullptr;
        const worldgen::RockInstance* lg = nullptr;
        float bd = 1e30f;
        for (const worldgen::RockInstance& r : rs) {
            if (size_t(r.kind) != kind) continue;
            if (!lg || r.size > lg->size) lg = &r;
            if (boulder && r.size < 2.0f) continue;
            const float dx = r.x - x, dz = r.z - z;
            if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; best = &r; }
        }
        if (lg) std::fprintf(f, "  largest %s: (%.1f, %.1f, %.1f) %.1f m across\n",
                             rt.kinds[kind].name.c_str(), lg->x, lg->y, lg->z, lg->size);
        if (!best) continue;
        std::fprintf(f, "  nearest %s%s: (%.1f, %.1f, %.1f) %.1f m across, %.0f m away\n",
                     rt.kinds[kind].name.c_str(), boulder ? " >2 m" : "",
                     best->x, best->y, best->z, best->size, std::sqrt(bd));
        if (!probe) continue;
        g_renderer.rocks().sync_colliders(&g_physics, rs, g_world.rock_field().version() + 1000u + kind,
                                          best->x, best->z);
        const engine::RockModel& rm = g_renderer.rocks().model(engine::rock_model(g_renderer.rocks().kind_family(best->kind), best->variant));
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
    // SMOKE (docs/adr-014 phase 1), beside the lights because it comes off
    // the same ones. A still runs no emitters unless --burn asks, so a zero
    // here with fires in frame means --burn was not given -- which is worth
    // printing rather than leaving someone to wonder why a campfire in shot
    // has no plume.
    {
        int fires = 0;
        for (const engine::LocalLight& l : g_renderer.lights())
            if (l.flicker > 0.0f && l.lumens >= 100.0f) ++fires;
        std::fprintf(f, "smoke: %d live off %d flame%s%s; %d fire%s lighting the plumes "
                        "(ADR-013 decision 5)%s\n",
                     int(g_smoke_field.size()), fires, fires == 1 ? "" : "s",
                     g_smoke ? "" : " (SUPPRESSED, --no-smoke)",
                     g_renderer.translucent_emitters(),
                     g_renderer.translucent_emitters() == 1 ? "" : "s",
                     g_renderer.translucent_emitters() ? "" : " -- lit by the KEY light alone");
        std::fprintf(f, "smoke rules: %d of %d steering down the gradient, %d sealed under "
                        "a ceiling with nowhere to go%s\n",
                     g_smoke_field.blocked(), int(g_smoke_field.size()), g_smoke_field.sealed(),
                     g_smoke_escape ? "" : " (MUTANT: --no-smoke-escape, the gradient ignored)");
    }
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
            const float d = g_world.ground().density(e.verts[k * 3 + 0], vy,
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
    s.level = g_world.ground().params().sea_level;
    // The weather at this frame's clock, so the sea is the one about to be
    // drawn even before record_scene asks for it.
    if (drawing_copy() && !g_guest) g_world.update_weather(t);
    t = drawn_time(t);
    g_renderer.update_weather(t);
    s.state = g_world.sea_state();
    s.sea = g_world.sea();
    s.swash = g_world.swash();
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
void lunge_frame(float dt, float& vx, float& vz);
void commit_frame(float dt, float& vx, float& vz, bool& jump);
void drops_catch();
void thrown_step(float dt);

// Where everybody is standing, for a tree to come down ON. Only on foot: a flying
// camera is not a body and cannot be hit.
void felling_players() {
    std::vector<engine::TreeFelling::Body> under;
    for (const engine::player::Player* p : g_players) {
        if (!p->on_foot) continue;
        engine::TreeFelling::Body b;
        b.player = p->id;
        for (int k = 0; k < 3; ++k) b.feet[k] = p->feet[k];
        b.height = p == &g_me ? 2.0f * g_physics.character_half_extent() : body_height_of(*p);
        b.radius = g_physics.character_radius();
        under.push_back(b);
    }
    g_felling.set_players(under);
}

// WHAT FALLS, ROLLS AND FLOATS, sixty steps a second whatever the frame rate
// (docs/adr-036 phase 3): the bodies, felling and the drops in the simulation, and
// after each step what this machine makes of it -- what it caught, what a thing it
// threw has met. The player has moved already, by the frame (fixed_step.h).
// BIOMES_BODIES_BY_FRAME=1 is the A/B: one step a frame, as long as the frame.
engine::server::FixedStep g_body_steps;
// WHOSE A FELLED LOG IS TO MOVE (docs/adr-036 phase 5, server/logs.h): the host's end of
// it, and a guest's.
sv::LentLogs g_lent;
sv::OwnLogs  g_own_logs;
void logs_frame(float dt);
void bodies_frame(float dt) {
    logs_frame(dt);
    static const bool by_frame = std::getenv("BIOMES_BODIES_BY_FRAME") != nullptr;
    const int n = by_frame ? (dt > 0.0f ? 1 : 0) : g_body_steps.take(dt);
    const float h = by_frame ? dt : float(engine::server::kStep);
    // The water each step floats on is the water of its own moment.
    const float now = g_physics.sea().time, end = by_frame ? now : now + float(g_body_steps.ahead());
    for (int s = 0; s < n; ++s) {
        g_physics.set_sea_time(end - float(n - 1 - s) * h);
        if (g_guest) { g_sim.step_own_bodies(h, float(n - s) * h); g_own_logs.step(h); }
        else g_sim.step_bodies(h, float(n - s) * h);
        drops_catch();
        if (!g_guest) thrown_step(h);
    }
    g_physics.set_sea_time(now);
    g_physics.set_between(by_frame ? 1.0f : g_body_steps.between());
    mirror_frame(dt);
}

// What felling draws, as the bodies' last two steps have it.
void felling_draw() {
    if (drawing_copy()) { copy_wood(); return; }
    static std::vector<engine::TreeGpuInstance> list;
    g_felling.draw_list(list);
    g_renderer.set_tree_extras(list);
}
// A frame of what stands to be walked into round (x, z) -- this machine's player,
// or its camera -- and round everybody else, and of felling's picture.
void felling_frame(float x, float z) {
    g_renderer.rocks().sync_colliders(&g_physics, g_world.rock_field().rocks(), g_world.rock_field().version(), x, z);
    engine::GameWorld::People others;
    for (const engine::player::Player* p : g_players)
        if (p != &g_me && p->on_foot) others.push_back({{p->feet[0], p->feet[2]}});
    g_world.keep_round(others);
    others.push_back({{x, z}});
    g_felling.stream(others);
    felling_draw();
}

void step_window_physics(float dt, float t, float vx, float vz, bool jump, float swim) {
    sync_physics_terrain();
    sync_sea(t);
    if (!g_walk) {       // flying: nobody to move, but the world goes on
        felling_players();
        bodies_frame(dt);
        return;
    }
    push_frame(dt);
    // THE STANCE IS PHYSICS'S TO GRANT: crouching always works, standing up
    // only where the whole body fits, so under a beam the player stays down
    // whatever the key says -- and the slow walk and the crouch's animation
    // follow what physics says, not what was asked.
    // A roll is as low as a crouch; where there is no room to rise after it the
    // player is left crouching.
    if (g_dodge.on) { g_physics.set_character_crouched(true); g_crouch = false; }
    else g_crouch = g_physics.set_character_crouched(g_crouch);
    commit_frame(dt, vx, vz, jump);
    lunge_frame(dt, vx, vz);
    g_physics.step_player(dt, vx, vz, jump, swim);
    g_physics.character_position(g_feet);
    felling_players();
    bodies_frame(dt);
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
// Time of day running on its own (H): an hour every ten seconds.
bool g_time_lapse = false;

// The pointer is wherever a menu or another window left it, not the player's
// look: the next frame puts it back to the middle and turns nothing.
bool g_look_stale = true;

void set_capture(HWND hwnd, bool on) {
    if (on == g_captured) return;
    g_captured = on;
    g_look_stale = true;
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
    if (g_guest) return;
    const worldgen::SeedWorld& w = g_world.ground().world();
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
        g_physics.place_character(x, g_world.ground().height(x, z) + 1.0f, z);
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
                  g_cave_at + 1, int(w.caves.size()), g_world.ground().table()[size_t(c.biome)].name.c_str(),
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

// SMOKE AGAINST WHAT IS BUILT (docs/adr-014 phase 3). Defined here
// rather than in `smoke_env` because that sits above these globals;
// null while nothing is built, so the shipping world pays one null
// check an element and the BVH is never asked.
struct SmokePieceHook {
    SmokePieceHook() {
        g_piece_blocked = [](const float a[3], const float b[3]) {
            if (!g_build_ok || g_structures.pieces().empty()) return false;
            float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float L = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (L < 1e-5f) return false;
            for (int k = 0; k < 3; ++k) d[k] /= L;
            return g_structures.gi_bvh().occluded(a, d, L);
        };
    }
} g_smoke_piece_hook;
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
const float kBuildReach = 5.0f;
bool g_want_build = false, g_want_unbuild = false;
engine::player::Survival& g_surv = g_me.surv;
// The WORLD'S clock, one however many are in it.
engine::progress::WorldClock g_clock;
// A fresh GAME: a new character, at this hour of day 1.
void new_game(float hour) {
    g_surv.new_character();
    g_clock.set(double(hour) * 3600.0);
}
bool  g_surv_ok = false;        // game/data/items.json loaded

// --- Skills (docs/adr-019-skills.md) ------------------------------------
// game/data/skills.json. The CHARACTER holds the levels (Survival::skills);
// this is the table. Off, every effect is neutral and nothing trains.
engine::player::SkillTable g_skills;
bool  g_skills_ok = false;

// An action's skill's effect, neutral without skills.
float action_effect(const engine::player::Player& p, engine::player::Action a, engine::player::Effect e) {
    if (!g_surv_ok || !g_skills_ok) return engine::player::effect_neutral(e);
    return p.surv.skills().effect(p.surv.skill_for(a), e);
}
float action_effect(engine::player::Action a, engine::player::Effect e) { return action_effect(g_me, a, e); }
// A skill NAMED BY AN ITEM (a tool's skill or use_skill): its effect.
float named_skill_effect(const std::string& id, engine::player::Effect e) {
    if (!g_surv_ok || !g_skills_ok || id.empty()) return engine::player::effect_neutral(e);
    return g_surv.skills().effect(g_surv.skill_id(id), e);
}
void train_action(engine::player::Player& p, engine::player::Action a, float xp) {
    if (g_surv_ok && g_skills_ok) p.surv.train(p.surv.skill_for(a), xp);
}
void train_action(engine::player::Action a, float xp) { train_action(g_me, a, xp); }
void train_named(const std::string& id, float xp) {
    if (g_surv_ok && g_skills_ok && !id.empty()) g_surv.train(g_surv.skill_id(id), xp);
}
// Picking something up -- by E, caught or by reach -- trains pick-up reach.
void train_pickup(engine::player::Player& p) {
    // Every way into the bag -- E, a catch, the reach -- comes through here,
    // so it is where a pick-up is heard.
    if (&p == &g_me) sound("pickup", nullptr);
    if (g_skills_ok) train_action(p, engine::player::Action::Pickup, g_skills.xp_pickup);
}
void train_pickup() { train_pickup(g_me); }
// The swing count and the last swing's crit (for the reports and tests),
// and the roll: a hash of the count, 0..1.
uint64_t g_swing_count = 0;
bool g_last_crit = false;
int  g_last_hits = 0;
float swing_roll(uint64_t n) {
    uint64_t z = n + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return float(z >> 40) / float(1ull << 24);
}
// A CLEAN BITE: the chop skill's own critical, on wood alone. Its roll is not the
// weapon's, or one swing would be both or neither.
bool g_last_clean = false;
bool clean_bite(uint64_t n) {
    return swing_roll(n ^ 0xC1EA4B17Eull) < action_effect(engine::player::Action::Chop, engine::player::Effect::CritChance);
}
// The panel's rows (engine.skills()): each skill's level and progress, its
// effects in words at the value it has now, and the next perk ahead.
std::vector<engine::ui::SkillView> skill_views() {
    using engine::player::Effect;
    std::vector<engine::ui::SkillView> out;
    if (!g_surv_ok || !g_skills_ok) return out;
    const engine::player::Skills& sk = g_surv.skills();
    char buf[96];
    for (int i = 0; i < g_skills.size(); ++i) {
        const engine::player::SkillDef& d = g_skills[i];
        engine::ui::SkillView v;
        v.id = d.id;
        v.name = d.name;
        v.group = d.group;
        v.description = d.description;
        v.level = sk.level(i);
        v.progress = sk.progress(i);
        v.need = sk.need(i);
        v.value = sk.value(i);
        v.hidden = d.hidden_at_zero && v.level == 0 && v.progress <= 0.0f;
        const bool crit_on = sk.effect(i, Effect::CritChance) > 0.0f;
        for (const engine::player::EffectDef& e : d.effects) {
            const float x = sk.effect(i, e.effect);
            buf[0] = 0;
            switch (e.effect) {
            case Effect::StaminaMult: std::snprintf(buf, sizeof buf, "Stamina cost %+.0f%%", (x - 1.0f) * 100.0f); break;
            case Effect::DamageMult: std::snprintf(buf, sizeof buf, "Damage %+.0f%%", (x - 1.0f) * 100.0f); break;
            case Effect::NoiseDb: std::snprintf(buf, sizeof buf, "Noise %+.1f dB crouched", x); break;
            case Effect::VisibilityMult: std::snprintf(buf, sizeof buf, "Seen %+.0f%% crouched", (x - 1.0f) * 100.0f); break;
            case Effect::RadiusM: std::snprintf(buf, sizeof buf, "Reach %.1f m", x); break;
            case Effect::CritChance:       // by the perk's own name: a weapon's critical hits, an axe's clean bite
                if (crit_on) std::snprintf(buf, sizeof buf, "%s %.0f%%", e.name.empty() ? "Critical hits" : e.name.c_str(), x * 100.0f);
                buf[0] = char(std::toupper((unsigned char)buf[0]));
                break;
            case Effect::CarryMult: if (x != 1.0f) std::snprintf(buf, sizeof buf, "Slowed by what you carry %+.0f%%", (x - 1.0f) * 100.0f); break;
            case Effect::CritMult: if (crit_on) std::snprintf(buf, sizeof buf, "x%.1f damage when it lands", x); break;
            default: break;
            }
            if (buf[0]) v.benefits.push_back(buf);
            if (e.from > v.value && (v.next_perk.empty() || int(e.from) < v.next_perk_at) && !e.name.empty()) {
                v.next_perk = e.name;
                v.next_perk_at = int(std::ceil(e.from));
            }
        }
        out.push_back(v);
    }
    return out;
}
// A jump's stamina, through the jumping skill.
float jump_cost() {
    return g_surv.tuning().jump_cost * action_effect(engine::player::Action::Jump, engine::player::Effect::StaminaMult);
}
// What a swing of this tool costs: the reference cost times its TYPE's and
// its USE's stamina effects (the fist has a type and no use).
float swing_stamina_mult(const engine::player::ToolStats& t) {
    return named_skill_effect(t.skill, engine::player::Effect::StaminaMult) *
           named_skill_effect(t.use_skill, engine::player::Effect::StaminaMult);
}
// Every tool's skill and use, and the fist's, named in skills.json --
// the creature drops' rule: a word the other table has not got refuses.
std::string skills_unknown(const engine::player::SkillTable& sk, const engine::player::ItemTable& items) {
    auto bad = [&](const std::string& who, const std::string& id) -> std::string {
        return id.empty() || sk.find(id) >= 0 ? std::string() : who + " names skill '" + id + "', which skills.json has not got";
    };
    std::string b = bad("player.fist", items.tuning.fist.skill);
    if (!b.empty()) return b;
    for (int i = 0; i < items.size(); ++i) {
        if (!(b = bad(items[i].id, items[i].tool.skill)).empty()) return b;
        if (!(b = bad(items[i].id, items[i].tool.use_skill)).empty()) return b;
        if (!(b = bad(items[i].id, items[i].thrown.use_skill)).empty()) return b;
    }
    return std::string();
}
bool  g_recipes_ok = false;     // game/data/recipes.json too: crafting is on
bool  g_surv_run = false;       // the window loop is running it
std::vector<std::string> g_hud_msgs;   // the HUD's message line, drained by the script
std::string g_prompt;           // what E would do now
// --- Progression and the save split (ADR-015 phase 5) ---------------------------
// What has happened in THIS world (decision 8), saved with the world; what a
// site means (game/data/sites.json); the sites layer 11 placed, as the
// script sees them; and the script itself (game/scripts/progression.lua).
engine::progress::WorldState   g_world_state;
engine::progress::SiteMeanings g_site_meanings;
std::vector<engine::progress::SiteInfo> g_site_info;
engine::progress::Progression  g_progress;
bool g_sites_ok = false, g_progress_ok = false;
std::string g_site_err, g_progress_err;
// Decision 10: who is playing and in which world. The character goes with a
// person; the world defaults to one folder per seed, so running --seed 1
// after --seed 0 is a different world and F9 there carries the character
// across. --char-name / --world-name to pick others.
std::string g_char_name = "player";
std::string g_world_name;               // "seed<N>" unless named
bool load_site_meanings(engine::progress::SiteMeanings& into, std::string& err);
bool load_dialogue(engine::progress::DialogueTable& into, std::string& err);
engine::progress::Verbs progression_verbs();
bool  g_jump_was_down = false;
float g_jump_window = 0.0f;     // seconds a paid-for jump stays asked for
bool  g_torch_in_hand = false;  // the equipped torch, as last handed to the renderer
// The player as creatures hear and see them (engine/player/stealth.h,
// docs/adr-007-*): crouch (Left Ctrl toggles, on land), and this frame's
// noisy events, gathered where they happen and handed over once a frame.
engine::player::Stealth& g_stealth = g_me.stealth;
bool  g_ev_jumped = false, g_ev_swung = false, g_ev_punched = false, g_ev_dug = false;
bool& g_stealth_air = g_me.stealth_air;    // airborne last frame (a landing ends it)
float& g_stealth_peak = g_me.stealth_peak;    // the feet's highest point since leaving the ground

// --- Sound (engine/audio, docs/adr-020-audio.md) -------------------------------
// The EVENT TABLE (game/data/audio.json) loads in every mode, because the
// stealth model's spike levels come from it; the DEVICE opens only in the
// window (`--no-audio` keeps it shut). `sound()` is the one way anything in
// the game makes a noise: it counts every post per event whether or not a
// device is open, so a headless test can assert that the CALLER asked --
// the lesson of the particle emitters, which went quiet with every check
// green because the checks called the layer themselves.
engine::audio::AudioTable g_audio_table;
bool g_audio_table_ok = false;
std::string g_audio_table_err;
engine::audio::Audio g_audio;
std::vector<uint32_t> g_sound_posts;   // per event, since the table loaded

double sound_clock() {
    static LARGE_INTEGER f = {}, t0 = {};
    if (!f.QuadPart) { QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0); }
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    return double(n.QuadPart - t0.QuadPart) / double(f.QuadPart);
}

// Plays event `id` at `pos` (nullptr: at the listener). True if a voice
// started; the post is counted either way.
bool sound(const char* id, const float* pos, float gain, float pitch) {
    if (!g_audio_table_ok) return false;
    const int e = g_audio_table.find(id);
    if (e < 0) return false;
    if (g_sound_posts.size() != size_t(g_audio_table.size())) g_sound_posts.assign(size_t(g_audio_table.size()), 0);
    ++g_sound_posts[size_t(e)];
    if (!g_audio.running()) return false;
    // Behind something? (phase 3) Only a placed world sound, and only when
    // something will hear it: two rays at most.
    int occl = 0;
    const engine::audio::EventDef& d = g_audio_table[e];
    if (pos && d.spatial && d.bus == engine::audio::Bus::World) {
        float ear[3];
        ear_position(ear);
        occl = sound_occlusion(ear, pos);
    }
    return g_audio.play(e, pos, sound_clock(), gain, pitch, occl);
}
uint32_t sound_posts(const char* id) {
    const int e = g_audio_table_ok ? g_audio_table.find(id) : -1;
    return e >= 0 && size_t(e) < g_sound_posts.size() ? g_sound_posts[size_t(e)] : 0;
}
void sound_posts_reset() { g_sound_posts.assign(size_t(g_audio_table.size()), 0); }

// THE ENVIRONMENT (docs/adr-020-audio.md decision 5): what the synthesised
// beds are told, from numbers the world already has. One function, used by
// the window every frame and by the reports, so a headless check reads what
// the player would hear.
//   wind    the weather's mean speed times the GUST FIELD at the ear -- the
//           field the grass bends in, so a gust crossing a meadow is heard
//           as it is seen;
//   rain, drip   the renderer's own precipitation and the crowns' wetness;
//   open    how much of the outside reaches the ear: the heightfield GI's
//           geometric open sky (caves, pits) times what a building leaves;
//   roof    something BUILT over the ear, which turns the rain to drumming;
//   canopy  trees within 18 m (leaves in the wind, drips after the rain);
//   surf    the breaking sea: how near the shore is (rings of the GENERATED
//           height round the ear, so a pit dug below sea level is no beach)
//           and how big the sea is; the swell's period paces the breakers.
// Under water every bed goes quiet; phase 3 gives the sea its own voice.
struct AmbienceProbe {
    engine::audio::AmbienceInput in;
    float shore_m = -1.0f;      // to the nearest sea, -1 none within reach
    float sea_hs = 0.0f;
    int trees = 0;
    int fires = 0;
    float fire_pos[engine::audio::Audio::kFires][3] = {};
    float fire_lm[engine::audio::Audio::kFires] = {};
};
AmbienceProbe g_amb;
uint32_t g_thunder_posted = 0;   // rolls asked for, device or not (the reports)

// WHERE THE PLAYER HEARS FROM: the character's head on foot -- the
// third-person camera is metres behind and above the body, and a fire the
// character stands beside must be beside the EAR -- and the camera itself
// when flying, where there is no body. The listener still FACES the
// camera's way, so left and right stay the screen's.
void ear_position(float out[3]) {
    if (g_walk) {
        out[0] = g_feet[0];
        out[1] = g_feet[1] + kEyeAboveFeet - kCrouchCamDrop * g_crouch_cam;
        out[2] = g_feet[2];
    } else {
        out[0] = g_camera.x; out[1] = g_camera.y; out[2] = g_camera.z;
    }
}

// THE SPACE ROUND THE EAR (docs/adr-020-audio.md decision 6), from the
// geometry the game already has: the physics world's STATIC bodies --
// terrain chunks round the player, trunks, rocks and everything built -- and
// the generated ground past them.

// Is the straight line from `a` to `b` stopped by something solid? Not the
// last half metre (the source sits ON its surface: a chop on bark, a step on
// the ground). Past 30 m physics may have no shape for the ground there,
// so the generated height is marched too: a hill between is a hill.
bool sound_line_blocked(const float a[3], const float b[3]) {
    const float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d < 0.8f) return false;
    const float dir[3] = {dx / d, dy / d, dz / d};
    float n[3];
    if (g_physics.static_ray(a, dir, d - 0.5f, n) >= 0.0f) return true;
    if (d > 30.0f) {
        const engine::SeedGround& wg = g_world.ground();
        for (int k = 1; k < 16; ++k) {
            const float t = float(k) / 16.0f;
            const float x = a[0] + dx * t, y = a[1] + dy * t, z = a[2] + dz * t;
            if (y < wg.height(x, z) - 0.75f) return true;
        }
    }
    return false;
}

// 0 clear, 1 partly (the direct line is stopped but a line over the top,
// a metre higher at the ear and 1.6 m at the source, is not: a low wall, a
// trunk, a boulder), 2 fully (both: a hill, a closed room).
int sound_occlusion(const float ear[3], const float src[3]) {
    if (!sound_line_blocked(ear, src)) return 0;
    const float a2[3] = {ear[0], ear[1] + 1.0f, ear[2]}, b2[3] = {src[0], src[1] + 1.6f, src[2]};
    return sound_line_blocked(a2, b2) ? 2 : 1;
}

// Under water: the HEAD below the sea (every bit of air below sea level is
// water, CLAUDE.md's half-space; a little margin for the waves), or the
// camera when flying.
bool ear_underwater() {
    if (g_walk) {
        float ear[3];
        ear_position(ear);
        return ear[1] < -0.15f;
    }
    return g_renderer.camera_underwater();
}

// The ROOM: sixteen rays out from the ear, from just below level to nearly
// straight up (the ground under an open field is not a room), against the
// static bodies, out to 40 m. How many come back is how ENCLOSED the ear
// is, and how far they went how BIG the space is: a hut returns all of them
// at two metres, a cave most at ten or twenty, a meadow a few off trunks.
// That is the reverb, and it needs no notion of "indoors".
struct RoomProbe {
    float enclosure = 0.0f;     // share of rays that hit
    float mean_m = 0.0f;        // their mean length
    bool under = false;
    engine::audio::Audio::Environment env;
};
RoomProbe room_probe() {
    RoomProbe r;
    float ear[3];
    ear_position(ear);
    const int kRays = 16;
    int hits = 0;
    float sum = 0.0f;
    for (int i = 0; i < kRays; ++i) {
        const float sy = -0.1f + 1.05f * (float(i) + 0.5f) / float(kRays);   // sin of the elevation
        const float cy = std::sqrt((std::max)(0.0f, 1.0f - sy * sy));
        const float az = float(i) * 2.3999632f;                              // the golden angle
        const float dir[3] = {cy * std::cos(az), sy, cy * std::sin(az)};
        float n[3];
        const float h = g_physics.static_ray(ear, dir, 40.0f, n);
        if (h >= 0.0f) { ++hits; sum += h; }
    }
    r.enclosure = float(hits) / float(kRays);
    r.mean_m = hits ? sum / float(hits) : 40.0f;
    r.under = ear_underwater();
    const float size = (std::max)(0.0f, (std::min)(1.0f, (r.mean_m - 1.5f) / 20.0f));
    r.env.cutoff_hz = r.under ? 450.0f : 20000.0f;
    r.env.wet = r.under ? 0.0f : 0.55f * std::pow(r.enclosure, 2.2f);
    r.env.room = 0.45f + 0.5f * size;
    r.env.damp = 0.65f - 0.4f * size;
    return r;
}
RoomProbe g_room;

AmbienceProbe ambience_probe(bool slow) {
    AmbienceProbe a = g_amb;
    float ear[3];
    ear_position(ear);
    const engine::WeatherState& ws = g_world.weather_state();
    const float gust = ::wind_gust_at(ear[0], ear[2], ws.wind_dir[0], ws.wind_dir[1], ws.gust, ws.drift[0],
                                            ws.drift[1], float(g_world.weather_time()));
    engine::audio::AmbienceInput& in = a.in;
    in.wind = ws.wind_speed * gust;
    in.gust = ws.gust;
    in.rain = g_renderer.rain_on() ? g_renderer.rain_intensity() : 0.0f;
    in.drip = g_renderer.drips();
    in.open = g_renderer.ear_openness();
    in.roof = 0.0f;
    if (g_build_ok) {
        float lo = 1e30f, hi = -1e30f;
        g_structures.column_span(ear[0] - 0.5f, ear[2] - 0.5f, 1.0f, 1, &lo, &hi);
        if (hi > ear[1] + 0.2f && hi < ear[1] + 10.0f) in.roof = 1.0f;
    }
    if (slow) {
        const engine::SeedGround& wg = g_world.ground();
        // The nearest sea: rings out to 160 m, sixteen bearings each.
        a.shore_m = -1.0f;
        if (wg.height(ear[0], ear[2]) < 0.0f) a.shore_m = 0.0f;
        const float radii[] = {6.0f, 12.0f, 24.0f, 40.0f, 64.0f, 100.0f, 160.0f};
        for (float rr : radii) {
            if (a.shore_m >= 0.0f) break;
            for (int k = 0; k < 16; ++k) {
                const float th = float(k) * 0.3926991f;
                if (wg.height(ear[0] + rr * std::cos(th), ear[2] + rr * std::sin(th)) < 0.0f) { a.shore_m = rr; break; }
            }
        }
        // Trees round the ear.
        a.trees = 0;
        for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) {
            const float dx = t.x - ear[0], dz = t.z - ear[2];
            if (dx * dx + dz * dz < 18.0f * 18.0f) ++a.trees;
        }
    }
    in.canopy = (std::min)(1.0f, float(a.trees) / 12.0f);
    // The sea's size: the swell and the wind sea (about 0.02 U^2 of
    // significant height, as --sea-report tabulates it), together.
    const float windsea = (std::min)(4.0f, 0.02f * ws.sea_wind * ws.sea_wind);
    a.sea_hs = std::sqrt(ws.swell_hs * ws.swell_hs + windsea * windsea);
    in.swell_s = (std::min)(13.0f, 5.0f + 1.6f * a.sea_hs);
    in.surf = a.shore_m < 0.0f ? 0.0f
                               : (0.35f + 0.3f * (std::min)(a.sea_hs, 3.0f)) /
                                     (1.0f + std::pow(a.shore_m / 30.0f, 1.5f));
    in.under = ear_underwater() ? 1.0f : 0.0f;
    if (in.under > 0.0f) { in.wind = in.rain = in.surf = 0.0f; in.drip = 0.0f; }
    // Fires: every flame within 30 m, nearest first.
    std::vector<std::pair<float, const engine::LocalLight*> > flames;
    for (const engine::LocalLight& l : g_renderer.lights()) {
        if (l.flicker <= 0.0f) continue;   // a flame, by the engine's own word (spark_frame)
        const float dx = l.pos[0] - ear[0], dy = l.pos[1] - ear[1], dz = l.pos[2] - ear[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < 30.0f * 30.0f) flames.push_back(std::make_pair(d2, &l));
    }
    std::sort(flames.begin(), flames.end(), [](const std::pair<float, const engine::LocalLight*>& x,
                                           const std::pair<float, const engine::LocalLight*>& y) { return x.first < y.first; });
    a.fires = (std::min)(int(flames.size()), engine::audio::Audio::kFires);
    for (int i = 0; i < a.fires; ++i) {
        for (int k = 0; k < 3; ++k) a.fire_pos[i][k] = flames[size_t(i)].second->pos[k];
        a.fire_lm[i] = flames[size_t(i)].second->lumens;
    }
    return a;
}

// A strike heard: once per strike, as it begins, delayed by its distance
// over the speed of sound.
void thunder_frame() {
    static uint32_t last_id = 0xFFFFFFFFu;
    static bool was = false;
    const engine::Strike& st = g_renderer.strike();
    if (st.active && (!was || st.id != last_id)) {
        ++g_thunder_posted;
        g_audio.thunder(st.distance, st.distance / engine::audio::kSpeedOfSound);
    }
    was = st.active;
    last_id = st.id;
}

// The ear is at the character's head (ear_position), facing the view's own
// forward, so left and right are the screen's. Paused, the world ducks.
void audio_frame() {
    if (!g_audio.running()) return;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    float at[3];
    ear_position(at);
    g_audio.set_listener(at, fwd);
    g_audio.set_ducked(g_paused);
    // The slow half (the shore's rings, the trees) twice a second.
    static double slow_t = -1.0;
    const double now = sound_clock();
    const bool slow = now - slow_t > 0.5;
    if (slow) slow_t = now;
    g_amb = ambience_probe(slow);
    g_audio.set_ambience(g_amb.in);
    // Each fire muffled by what stands between it and the ear.
    float muffle[engine::audio::Audio::kFires] = {};
    for (int i = 0; i < g_amb.fires; ++i) muffle[i] = 0.5f * float(sound_occlusion(at, g_amb.fire_pos[i]));
    g_audio.set_fires(g_amb.fire_pos, g_amb.fire_lm, g_amb.fires, muffle);
    // The room four times a second (sixteen rays).
    static double room_t = -1.0;
    if (now - room_t > 0.25) {
        room_t = now;
        g_room = room_probe();
        g_audio.set_environment(g_room.env);
    }
    thunder_frame();
}

// A step SEEN AND HEARD (footstep_frame decides when): on wood where a built piece
// is underfoot, else on the ground, as loud as the gait the stealth model
// gives this pace -- one number for the ear and for the satyr.
void footstep_shows(const float back[3]) {
    float lo = 1e30f, hi = -1e30f;
    if (g_build_ok) g_structures.column_span(g_feet[0] - 0.25f, g_feet[2] - 0.25f, 0.5f, 1, &lo, &hi);
    const bool on_wood = hi > -1e29f && std::fabs(g_feet[1] - hi) < 0.35f;
    g_shows.step(g_feet, back, g_stealth.gait_db() > 0.0f ? g_stealth.gait_db() : 50.0f, on_wood);
}

// THE ONE TABLE: what creatures hear of a jump, a landing, a swing, a punch
// and a dig is the `db` of the event the player hears. items.json's stealth
// block keeps the gait levels and the visibility, which are not events.
engine::player::StealthTuning stealth_tuning(const engine::player::StealthTuning& from_items) {
    engine::player::StealthTuning s = from_items;
    if (g_audio_table_ok) engine::audio::apply_to_stealth(g_audio_table, s);
    return s;
}
bool load_audio_table(engine::audio::AudioTable& into, std::string& err) {
    return into.load("game/data/audio.json", "assets/audio", err);
}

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
// ... for whichever player it is for.
void tell(engine::player::Player& p, const std::string& m) {
    if (&p == &g_me) { hud_say(m); return; }
    p.said.push_back(m);
    if (p.said.size() > 32) p.said.erase(p.said.begin());
}
float body_height_of(const engine::player::Player& p) {
    return &p == &g_me ? g_physics.character_body_height() : p.crouch ? 1.2f : 1.7f;
}

// --- Asking the host -----------------------------------------------------------
// The window waits for its answers as anybody would. A headless mode has nobody to
// wait: with --net-rough on, everything it asks still goes through the bytes and
// the bad line, but the line's own clock is run on until it is answered.
bool  g_link_live = false;
extern int g_friends_want;               // people nobody plays (engine/server/friends.inl)
float g_frame_t = 0.0f;           // the frame's clock, which a struck tree shakes by
// A request by `p`, the hand it is done with put in.
sv::Request asking(sv::Ask a, uint64_t target, const engine::player::Player& p = g_me) {
    sv::Request q;
    q.ask = a;
    q.target = target;
    if (&p == &g_me) chop_origin(q.from);
    else { for (int k = 0; k < 3; ++k) q.from[k] = p.feet[k]; q.from[1] += kEyeAboveFeet; }
    return q;
}
void link_wait() { if (!g_link.direct() && !g_link_live) g_link.settle(); }
void ask(const sv::Request& q, const sv::Link::Then& then, const engine::player::Player& p = g_me) {
    const uint32_t guess = &p == &g_me ? copy_guess(q) : 0;
    // What is this player's own doing is nobody else's, as the world is told of it.
    const bool own = g_guest && &p == &g_me;
    if (own) g_onlook.mine(q);
    if (!guess && !own) g_link.ask(p.id, q, then);
    else g_link.ask(p.id, q, [guess, own, q, then](const sv::Answer& a) {
        copy_answered(guess, a.ok);
        if (own) g_onlook.mine(q, a);
        if (then) then(a);
    });
    link_wait();
}
// What an answer brought, into their bag. What there is no room for goes down, at
// `beside` or where they stand: how many that was.
int pocket(engine::player::Player& p, const std::vector<sv::Stack>& gives, const float* beside = nullptr) {
    sv::Request down = asking(sv::Ask::SetDown, 0, p);
    int over = 0;
    for (const sv::Stack& s : gives) {
        if (!g_surv_ok || !g_items.valid(s.item)) continue;
        const int left = p.surv.give(s.item, s.count, s.wear);
        if (left > 0) down.stacks.push_back({s.item, left, s.wear});
        over += left;
    }
    if (over <= 0) return 0;
    for (int k = 0; k < 3; ++k) down.point[k] = beside ? beside[k] : p.feet[k] + (k == 1 ? 0.5f : 0.0f);
    ask(down, nullptr, p);
    return over;
}

void drain_survival_messages() {
    for (const std::string& m : g_surv.take_messages()) hud_say(m);
    if (g_surv.take_broke()) sound("item_break", nullptr);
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
float& g_heave = g_me.heave;        // 0 a nudge .. 1 a full heave
float g_heave_mass = 0.0f;   // what it was last leaning on, kg, for a report
// A log you can just about roll: the weight heave_cost is quoted at.
const float kHeaveRefMass = 400.0f;

// Before the bodies' steps: what the player here has walked into, and what is led where
// somebody else has it.
void logs_frame(float dt) {
    if (dt <= 0.0f) return;
    if (g_guest) { g_own_logs.frame(dt, g_walk && !(g_surv_run && g_surv.dead()) ? g_feet : nullptr); return; }
    if (!in_company() && g_lent.lent() == 0) return;
    if (g_walk) g_lent.here(dt);
    g_lent.step(dt, g_feed.time());
}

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
    if (body_locked()) return;      // committed: what is in the hand stays there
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
        if (!v.can_make) v.blocked = g_surv.craft_why(i, c);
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
    if (g_guest) { hud_say("A guest keeps to the ground"); return; }     // no friend flies: it would not be believed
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
// THE TOUCH CATCH (ADR-018 decision 3): loot still in the air that hits
// the player goes into the bag. On foot only, and not past the bag's room
// -- a drop the player cannot hold bounces off them like anything else.
// Its own function so --combat-test drives what the window drives.
bool bare_handed();
bool equip_from_bag(int item, engine::player::Player& p = g_me);
uint64_t g_caught = 0;   // drops caught by touch this session (the reports)

// THE PULL: everything picked up off the ground FLIES to the player, through
// anything, and goes into the bag as it reaches the middle of them. The bag is
// asked twice: as it sets off, with what is already on its way counted in, so
// two things never set off for one place; and as it arrives, since a craft or a
// berry can have filled it meanwhile -- then it falls beside them, a body again.
void pull_target(const engine::player::Player& p, float t[3]) {
    if (p.on_foot || &p != &g_me) {
        t[0] = p.feet[0]; t[1] = p.feet[1] + 0.55f * body_height_of(p); t[2] = p.feet[2];
    } else {
        t[0] = g_camera.x; t[1] = g_camera.y - 0.5f; t[2] = g_camera.z;
    }
}
int room_past_pulls(int item, const engine::player::Player& p = g_me) {
    engine::player::Inventory bag = p.surv.inventory();
    std::vector<uint32_t> asked;            // on its way into the bag, and maybe out of the world
    g_link.waiting(p.id, [&](const sv::Request& q) {
        if (q.ask != sv::Ask::Take && q.ask != sv::Ask::PickUp) return;
        if (q.item >= 0 && q.count > 0) bag.add(q.item, q.count);
        asked.push_back(uint32_t(q.target));
    });
    for (const engine::Drops::Drop& d : g_world.drops().drops()) {
        if (!d.pulled || d.puller != p.id) continue;
        const int it = g_items.find(d.item);
        if (it >= 0 && std::find(asked.begin(), asked.end(), d.id) == asked.end()) bag.add(it, d.count);
    }
    return bag.room_for(item);
}
void not_picked(const sv::Answer& a);
// Has it set off, `want` of it (0: all).
void pull_drop(uint32_t id, int want, engine::Drops::PullBy by, const engine::player::Player& p = g_me) {
    if (g_link.waiting(p.id, sv::Ask::PickUp, id)) return;
    sv::Request q = asking(sv::Ask::PickUp, id, p);
    q.count = want;
    q.by = uint8_t(by);
    pull_target(p, q.point);
    for (const engine::Drops::Drop& d : g_world.drops().drops()) {
        if (d.id != id) continue;
        q.item = g_items.find(d.item);
        if (want <= 0) q.count = d.count;
    }
    // Only for a key pressed: what reach and touch pull is asked again and again.
    if (by == engine::Drops::PullBy::Key && &p == &g_me) ask(q, [](const sv::Answer& a) { if (!a.ok) not_picked(a); }, p);
    else ask(q, nullptr, p);
}
// The capsule a drop is measured from.
void body_line(const engine::player::Player& p, float a[3], float b[3], float& r) {
    r = g_physics.character_radius();
    const float h = body_height_of(p);
    for (int k = 0; k < 3; ++k) a[k] = b[k] = p.feet[k];
    a[1] += r;
    b[1] += (std::max)(h - r, r);
}
// What each player could take, given out: a thing two of them could goes to the
// NEARER, if it fits in their bag.
struct Within { engine::player::Player* p; std::vector<engine::Drops::Catch> got; };
void share_out(const std::vector<Within>& all, engine::Drops::PullBy by) {
    auto off = [](const engine::player::Player& p, uint32_t id) {
        float t[3];
        pull_target(p, t);
        for (const engine::Drops::Drop& d : g_world.drops().drops())
            if (d.id == id)
                return (d.pos[0] - t[0]) * (d.pos[0] - t[0]) + (d.pos[1] - t[1]) * (d.pos[1] - t[1]) + (d.pos[2] - t[2]) * (d.pos[2] - t[2]);
        return 1e30f;
    };
    for (const Within& w : all)
        for (const engine::Drops::Catch& c : w.got) {
            const int item = g_items.find(c.item);
            if (item < 0 || room_past_pulls(item, *w.p) < c.count) continue;
            bool theirs = true;
            for (const Within& o : all)
                if (o.p != w.p)
                    for (const engine::Drops::Catch& k : o.got)
                        if (k.id == c.id && room_past_pulls(item, *o.p) >= c.count && off(*o.p, c.id) < off(*w.p, c.id)) theirs = false;
            if (theirs) pull_drop(c.id, 0, by, *w.p);
        }
}
void drops_catch() {
    if (!g_surv_ok || !g_world.drops().ready()) return;
    std::vector<Within> all;
    for (engine::player::Player* p : g_players) {
        if (!p->on_foot || asks_for_himself(*p)) continue;
        float a[3], b[3], r;
        body_line(*p, a, b, r);
        all.push_back({p, {}});
        g_world.drops().catches(a, b, r, all.back().got);
    }
    share_out(all, engine::Drops::PullBy::Catch);
}

void drops_pulls(float dt);
void hand_light_sync();
// Everything on its way, all the way there: for a test that presses E and does
// not run frames of its own. Seconds it took.
float finish_pulls() {
    float s = 0.0f;
    for (; g_world.drops().pulling() > 0 && s < 2.0f; s += 1.0f / 60.0f) drops_pulls(1.0f / 60.0f);
    return s;
}

// PICK-UP REACH (docs/adr-019-skills.md decision 7): every drop lying
// within the skill's radius of the player's body goes into the bag, with no
// key -- loot, felled wood, a struck sapling's branches, refunds: anything
// an action left on the ground. Forage is another layer and is never swept,
// and Drops::within leaves out graves, gibs and what is fading. A stack
// goes in whole or not at all (the catch's rule), so a full bag leaves the
// ground as it was. On foot only, and the radius is the gap between the
// body's SURFACE and the drop's: a wood bundle is solid, so from the
// capsule's axis it was never within 0.5 m, and walking into one took
// nothing. At level 0 a hand's breadth; at 100, five metres of it.
uint64_t g_reached = 0;   // drops swept up by reach this session (the reports)

// THE PICK-UP CUE (docs/adr-019-skills.md): motes of pale light rising off
// every drop pick-up reach would take, so a thing lost in the grass or
// down a hole can still be found -- particles.json's `pickup_glint`, which
// is scaled to the eye like a flame and so reads by day and by night
// without lighting anything. The nearest kCueMax within kCueReach of the
// CAMERA (it is a thing to be seen), at kCueRate motes a second each, the
// fraction hashed per drop and frame as the flames do theirs, so nothing
// is stored. Not for a grave, which is a headstone and has its own prompt.
bool  g_pickup_cue = true;              // --no-pickup-cue
float g_cue_rate = 3.0f;                // motes a second a drop
const float kCueReach = 40.0f;
const size_t kCueMax = 48;
uint64_t g_cue_emitted = 0;             // the reports
void drops_cue_frame(float dt) {
    if (!g_pickup_cue || dt <= 0.0f || !drawn_drops().ready()) return;
    static unsigned tick = 0;
    ++tick;
    static std::vector<engine::Drops::Cue> cues;
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    drawn_drops().cues(eye, kCueReach, kCueMax, cues);
    const float want = g_cue_rate * dt;
    const float up[3] = {0.0f, 1.0f, 0.0f};
    for (const engine::Drops::Cue& c : cues) {
        int n = int(want);
        // A real MIX of the drop and the frame (swing_roll's splitmix). The
        // flames' `(id * K) ^ (tick * 40503)` moves the bits it reads by
        // about 158 in 65536 a frame, so over a second the "random" share
        // sweeps a seventh of its range -- fine for a fire wanting two
        // blobs a frame, and SILENT for seconds at a cue's 5% a frame.
        if (swing_roll((uint64_t(c.id) << 32) ^ uint64_t(tick)) < want - float(n)) ++n;
        if (n <= 0) continue;
        g_cue_emitted += unsigned(g_renderer.emit_particles("pickup_glint", c.pos, up, c.radius, 1.0f, n));
    }
}
void drops_reach() {
    if (!g_surv_ok || !g_skills_ok || !g_world.drops().ready()) return;
    std::vector<Within> all;
    for (engine::player::Player* p : g_players) {
        if (!p->on_foot || p->surv.dead() || asks_for_himself(*p)) continue;
        const float radius = action_effect(*p, engine::player::Action::Pickup, engine::player::Effect::RadiusM);
        if (radius <= 0.0f) continue;
        float a[3], b[3], r;
        body_line(*p, a, b, r);
        all.push_back({p, {}});
        g_world.drops().within(a, b, r, radius, all.back().got);
    }
    share_out(all, engine::Drops::PullBy::Reach);
}

// A frame of everything on its way.
void drops_pulls(float dt) {
    if (!g_surv_ok || g_guest) return;                   // the host carries them
    std::vector<engine::Drops::Target> to(g_players.size());
    for (size_t i = 0; i < to.size(); ++i) { to[i].player = g_players[i]->id; pull_target(*g_players[i], to[i].at); }
    g_server.carry(dt, to, [](int player, const sv::Event& e) { g_link.tell(player, e); });
    link_wait();
}
// ... and one that has reached them, as their own machine hears of it: it asks for
// what the bag has room for, and has it when the host says so.
void drop_arrived(int player, const sv::Event& e) {
    using By = engine::Drops::PullBy;
    engine::player::Player* p = player_of(player);
    if (!p || !g_surv_ok || !g_items.valid(e.item)) return;
    engine::player::Inventory bag = p->surv.inventory();
    g_link.waiting(player, [&](const sv::Request& w) { if (w.ask == sv::Ask::Take && w.item >= 0 && w.count > 0) bag.add(w.item, w.count); });
    sv::Request q = asking(sv::Ask::Take, e.drop, *p);
    q.count = (std::min)(bag.room_for(e.item), e.count);
    q.item = e.item;
    if (q.count < e.count) tell(*p, "Your inventory is full");
    ask(q, [player](const sv::Answer& a) {
        engine::player::Player* who = player_of(player);
        if (!who || !a.ok || a.gives.empty()) return;
        const int item = a.gives[0].item, n = a.gives[0].count;
        const By by = By(a.by);
        pocket(*who, a.gives);
        const std::string what = (n > 1 ? std::to_string(n) + " " : std::string()) + g_items[item].name;
        if (by == By::Key) tell(*who, "+" + std::to_string(n) + " " + g_items[item].name);
        else tell(*who, (by == By::Catch ? "Caught: " : "Picked up: ") + what);
        if (who == &g_me && by == By::Catch) ++g_caught;
        if (who == &g_me && by == By::Reach) ++g_reached;
        if (by == By::Thrown) { if (who == &g_me) sound("pickup", nullptr); }   // not a gathering: throwing and fetching trains nothing
        else train_pickup(*who);
        // What they threw goes back into the hand it left, if that is empty.
        if (a.held && g_items[item].kind == engine::player::ItemKind::Tool && who->surv.hand() == engine::player::ToolUse::None) {
            equip_from_bag(item, *who);
            if (who == &g_me) hand_light_sync();       // a torch: its light in the hand the frame it stops being its own
        }
    }, *p);
}

// What floats (ADR-026 phase 0): the item table's buoyancy block, as
// physics takes it. BIOMES_NO_BUOYANCY=1 is the A/B -- every body falls
// through the sea as it did before.
void push_buoyancy() {
    engine::PhysicsWorld::Buoyancy b;
    b.water_kg_m3 = g_items.buoyancy.water_kg_m3;
    b.linear_drag = g_items.buoyancy.linear_drag;
    b.angular_drag = g_items.buoyancy.angular_drag;
    const char* off = std::getenv("BIOMES_NO_BUOYANCY");
    b.on = !(off && off[0] == '1');
    g_physics.set_buoyancy(b);
}

// Going in and coming out of the water, from physics (ADR-026 phase 0).
// Nothing is thrown or heard yet -- the splash, its rings and its sound are
// phases 1 and 2 -- but the events are drained every frame so they cannot
// pile up, and counted so a report can say what went in.
struct WaterTally { uint64_t enter = 0, leave = 0, props = 0, ragdolls = 0, characters = 0; };
WaterTally g_water_tally;
std::vector<engine::PhysicsWorld::WaterEvent> g_water_events;   // this frame's, for anyone who wants them

// WHAT PRESSES ON THE WATER this frame (ADR-026 phase 1): every raft's hull,
// everything physics has in the water, and a body that has just gone in
// fast. The wakes' solver does the rest -- a pressure that MOVES leaves a
// Kelvin wake behind it without anyone drawing one. Nearest the camera
// first, since the solver takes Wakes::kMaxSources and the window is 128 m.
std::vector<engine::PhysicsWorld::WaterBody> g_water_bodies;
std::vector<engine::Wakes::Source> g_wake_sources;   // this frame's, for the reports
std::vector<engine::Wakes::Source> g_extra_wake_sources;   // a test's own (a hull driven past)
std::vector<engine::Wakes::Source> g_once_wake_sources;    // pressed this frame only (a landing on a raft)
bool g_wake_physics = true;   // the wakes float things (phase 4); --no-wake-physics
bool g_wake_self = true;      // false: float on the own dent too (--float-test's mutant)
double g_wake_clock = 0.0;   // the strokes' clock: real seconds of water frames
bool   g_stroke_now = false;  // a stroke falls this frame (water_frame)
struct SplashTally { uint64_t bursts = 0, plops = 0, strokes = 0, bow = 0, slam_cards = 0, slam_drops = 0; };
SplashTally g_splash_tally;   // what splash_frame threw, for the reports

// THE WATER A BOW THROWS (engine/build/bow_spray.h): when it drives into a
// wave, where and how hard. Its spray is bow_frame's, its white water
// wake_sources_frame's.
engine::build::BowSpray g_bow;
bool  wake_wave_at(float x, float z, uint64_t self, float& h, float& dx, float& dz);
float raft_water_y(float x, float z);
float g_bow_gain = 1.0f;     // the tuning panel's "Bow spray"; --no-bow-spray 0

void bow_step(float dt) {
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    // The sea she runs into, her own wake left out of it: her bow wave
    // standing at her stem is not a wave she has met.
    g_bow.step(g_rafts, [](float x, float z) {
        float h = 0.0f, dx, dz;
        wake_wave_at(x, z, engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveRaft, 0xFFFFFFFFu), h, dx, dz);
        return raft_water_y(x, z) - h;
    }, eye, 160.0f, dt);
}

void wake_sources_frame(float dt) {
    const engine::Wakes::Tuning& T = g_renderer.wakes().tuning();
    g_wake_sources.clear();
    if (!T.on || !g_renderer.water()) {
        g_renderer.set_wake_sources(g_wake_sources);
        return;
    }
    using Src = engine::Wakes::Source;
    // A STROKE: every stroke_s, one pulse at each character moving through
    // the water -- the rings round a swimmer, which at a swimmer's size are
    // what reads, more than the small wake its body leaves.
    const bool stroke = g_stroke_now;
    // Turbulence a source stirs in, per second: a footprint `half` long at
    // `speed` spends 2 half / speed on a texel, so this leaves `stir` x
    // `share` behind it whatever its speed over 2 m/s, and less slower.
    auto stir_rate = [&](float speed, float half, float share) {
        return engine::Wakes::stir_rate(T, speed, half, share);
    };
    auto heading = [](Src& s, const float v[3]) {
        const float l = std::sqrt(v[0] * v[0] + v[2] * v[2]);
        if (l > 0.05f) { s.heading[0] = v[0] / l; s.heading[1] = v[2] / l; }
    };
    // A raft's hull: an ellipse the hull's length by its beam, pressing its
    // draft's worth of head.
    for (const engine::build::Raft& r : g_rafts.list()) {
        const engine::build::VesselDef& V = g_rafts.def(r).vessel;
        const float head = (V.wake_pressure >= 0.0f ? V.wake_pressure : T.hull_pressure) * V.draft_m;
        const float sp = std::sqrt(r.vel[0] * r.vel[0] + r.vel[1] * r.vel[1]);
        // A SHIP presses as her waterline does: a CHAIN of sources down her
        // length, each as wide as she is at the water there and pressing as
        // she is deep there, overlapping so the middle is even -- a long
        // body with a fine entrance and run. One ellipse the size of her box
        // pressed hardest in the middle and nowhere at her ends, so it made
        // transverse waves alone and piled them up astern of her: a wall of
        // water under her tail and no bow wave to speak of. Her run (the
        // aftmost source) stirs the white water; the middle one lays her
        // track for the far wake.
        if (V.form == engine::build::VesselForm::Holkas) {
            const engine::build::PieceDef& pd = g_rafts.def(r);
            const engine::build::HolkasLines H(pd.w, pd.h);
            const int N = 6;
            const float z0 = 0.86f * H.z_stern, z1 = 0.88f * H.z_bow;
            const float gap = (z1 - z0) / float(N - 1);
            for (int i = 0; i < N; ++i) {
                const float z = z0 + gap * float(i);
                const float s = H.s_of(z);
                const float twl = H.keel(s) / (H.keel(s) + H.sheer(s));
                const float m[3] = {0.0f, 0.0f, z};
                float w[3];
                g_rafts.to_world(r, m, w);
                Src src;
                src.x = w[0];
                src.z = w[2];
                src.heading[0] = std::sin(r.yaw);
                src.heading[1] = std::cos(r.yaw);
                src.along = gap;
                src.across = (std::max)(0.2f, H.half_breadth(s) * H.shape(s, twl));
                src.pressure_m = head * H.keel(s) / H.draft;
                src.owner = engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveRaft, r.id);
                src.hull = i == N / 2;
                if (i == 0) src.stir = stir_rate(sp, src.along, V.wake_stir);
                g_wake_sources.push_back(src);
            }
            continue;
        }
        float lo[3], hi[3];
        g_rafts.hull_box(r, lo, hi);
        const float mid[3] = {0.5f * (lo[0] + hi[0]), 0.0f, 0.5f * (lo[2] + hi[2])};
        float w[3];
        g_rafts.to_world(r, mid, w);
        Src s;
        s.x = w[0];
        s.z = w[2];
        s.heading[0] = std::sin(r.yaw);
        s.heading[1] = std::cos(r.yaw);
        s.along = 0.5f * (hi[2] - lo[2]);
        s.across = 0.5f * (hi[0] - lo[0]);
        s.pressure_m = head;
        s.owner = engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveRaft, r.id);
        s.hull = true;   // it lays a track: its wake goes on past the window (phase 5)
        s.stir = stir_rate(sp, s.along, V.wake_stir);
        g_wake_sources.push_back(s);
    }
    // WHERE HER BOW SLAMS the water it throws comes down white either side of
    // her: stirred in along the stretch, a little out from the skin, for as
    // long as it is thrown.
    if (g_bow_gain > 0.0f) {
        for (const engine::build::BowJet& j : g_bow.jets()) {
            if (j.strength <= 0.05f) continue;
            const float off = 0.35f + 0.13f * j.speed;
            Src s;
            s.x = j.at[0] + j.out[0] * off;
            s.z = j.at[2] + j.out[2] * off;
            const float l = std::sqrt(j.along[0] * j.along[0] + j.along[2] * j.along[2]);
            if (l > 1e-3f) { s.heading[0] = j.along[0] / l; s.heading[1] = j.along[2] / l; }
            s.along = (std::max)(0.55f, l);
            s.across = 0.35f + 0.10f * j.speed;
            s.stir = 3.0f * (std::min)(1.0f, j.strength) * g_bow_gain;
            g_wake_sources.push_back(s);
        }
    }
    // A body's pressure EASES towards its target over `kPressTau` (phase 4):
    // physics now floats bodies on the field, and a pressure that followed the
    // body's draft frame by frame changed its dent faster than the waves can
    // answer -- own_dent takes back the STEADY dent at once, the field holds
    // it only once the waves have settled -- so every bob was pumped, and a
    // log heaved half a metre on its own in calm water. Eased, a bob is far
    // too quick to move it.
    static std::unordered_map<uint64_t, float> eased;
    static std::unordered_map<uint64_t, uint32_t> eased_seen;
    static uint32_t eased_tick = 0;
    ++eased_tick;
    const float ease = 1.0f - std::exp(-dt / 1.5f);
    auto press = [&](uint64_t key, float target) {
        float& p = eased[key];
        p += (target - p) * ease;
        eased_seen[key] = eased_tick;
        return p;
    };
    for (const engine::PhysicsWorld::WaterBody& b : g_water_bodies) {
        Src s;
        s.x = b.pos[0];
        s.z = b.pos[2];
        s.owner = b.key;
        if (b.character) {
            // A swimmer or a wader: the body's width, pressing a fixed head
            // (a floating character is 1.3 m under; its weight is not what
            // shows -- its wake and its strokes are).
            s.along = s.across = 0.45f;
            heading(s, b.vel);
            s.pressure_m = press(b.key, T.character_pressure_m * (b.depth > 0.25f ? 1.0f : 0.0f));
            const float sp = std::sqrt(b.vel[0] * b.vel[0] + b.vel[2] * b.vel[2]);
            if (stroke && sp > 0.3f) s.impulse_m = T.stroke_impulse_m * (std::min)(1.0f, sp / 1.5f);
            s.stir = stir_rate(sp, s.along, 0.5f);
        } else {
            s.along = (std::max)(b.half[0], 0.15f);
            s.across = (std::max)(b.half[1], 0.15f);
            // By WEIGHT, not by draft: the dent that holds a floating body's
            // own volume of water over its footprint (the (1 - q)^2 ellipse
            // holds pi a c / 3), times the data's share. Not by the draft,
            // which moves with every bob.
            const float vol = (std::max)(b.mass, 0.0f) / 1000.0f;
            const float foot = 3.14159265f * (std::max)(s.along, 0.5f) * (std::max)(s.across, 0.5f) / 3.0f;
            s.pressure_m = press(b.key, (std::min)(T.body_pressure * vol / foot, T.body_pressure_max_m));
            const float sp = std::sqrt(b.vel[0] * b.vel[0] + b.vel[2] * b.vel[2]);
            s.stir = stir_rate(sp, (std::max)(s.along, s.across), 0.5f);
        }
        g_wake_sources.push_back(s);
    }
    // Going in fast: a crater's worth of height taken out at once, which
    // spreads as rings -- the long waves first, as dispersion has it.
    for (const engine::PhysicsWorld::WaterEvent& e : g_water_events) {
        if (!e.enter) continue;
        const float vy = e.vel[1] < 0.0f ? -e.vel[1] : 0.0f;
        const float m = (std::max)(e.mass, 0.1f);
        Src s;
        s.x = e.pos[0];
        s.z = e.pos[2];
        const float r = e.kind == engine::PhysicsWorld::WaterEvent::Player ||
                                e.kind == engine::PhysicsWorld::WaterEvent::Walker
                            ? 0.6f
                            : (std::min)(1.5f, (std::max)(0.3f, 0.25f * std::cbrt(m / 50.0f)));
        s.along = s.across = r;
        s.impulse_m = (std::min)(T.entry_impulse * vy * std::sqrt(m / 80.0f), T.entry_impulse_max_m);
        s.stir_now = T.splash_stir * (std::min)(1.0f, vy / 6.0f);
        if (s.impulse_m > 0.005f) g_wake_sources.push_back(s);
    }
    for (std::unordered_map<uint64_t, uint32_t>::iterator e = eased_seen.begin(); e != eased_seen.end();) {
        if (e->second != eased_tick) { eased.erase(e->first); e = eased_seen.erase(e); }
        else ++e;
    }
    g_wake_sources.insert(g_wake_sources.end(), g_extra_wake_sources.begin(), g_extra_wake_sources.end());
    g_wake_sources.insert(g_wake_sources.end(), g_once_wake_sources.begin(), g_once_wake_sources.end());
    g_once_wake_sources.clear();
    const float cx = g_camera.x, cz = g_camera.z;
    std::stable_sort(g_wake_sources.begin(), g_wake_sources.end(), [&](const Src& a, const Src& b) {
        return (a.x - cx) * (a.x - cx) + (a.z - cz) * (a.z - cz) < (b.x - cx) * (b.x - cx) + (b.z - cz) * (b.z - cz);
    });
    g_renderer.set_wake_sources(g_wake_sources);
}

// SPLASHES (ADR-026 phase 2): what goes into the water throws it up. A body
// going in -- off physics' water events -- by its speed down and its mass: a
// big one a burst of drops and mist, a small one (a pebble, a gib) a few
// drops. (No sound yet: synthesised splashes were built and taken out --
// they sounded artificial -- and recorded ones are for later.) A swimmer on each stroke, and a
// raft under way off both sides of its bow. Particles that fall back through
// the sea end there (particles.hlsl), so they rain back into it.

// THE BOW'S SPRAY, off g_bow's jets: a sheet of torn water leaves the skin
// along each stretch as fast and as thick as the impact there asks
// (`bow_sheet`), breaking down to mist the wind takes (`bow_mist`) with drops
// flung ahead of both (`bow_drop`). A rate per second, not a burst: the water
// climbs the hull for a third of a second or so and is thrown all that while,
// from stem to shoulder as the wave runs down her. Beside it the little her
// stem turns just by going.
void bow_frame(float dt) {
    if (g_bow_gain <= 0.0f || dt <= 0.0f) return;
    static uint32_t roll = 0x2545F491u;
    // A rate made a count: the fraction left over is a chance.
    auto count = [&](float want) {
        roll ^= roll << 13; roll ^= roll >> 17; roll ^= roll << 5;
        const float f = std::floor(want);
        return int(f) + (float(roll >> 8) / 16777216.0f < want - f ? 1 : 0);
    };
    for (const engine::build::BowJet& j : g_bow.jets()) {
        engine::Particles::Jet e;
        for (int k = 0; k < 3; ++k) {
            e.pos[k] = j.at[k];
            e.dir[k] = j.dir[k];
            e.span[k] = j.along[k];
            e.carry[k] = j.carry[k];
        }
        e.radius = 0.05f;
        const float m = j.len / 0.6f;   // a stretch of her bow, against the one these rates are for
        if (j.strength > 0.0f) {
            const float s = j.strength;
            const float rate = m * g_bow_gain * std::pow(s, 0.8f);
            e.speed = j.speed;
            e.size = 0.70f + 0.55f * s;
            // Off the skin by a share of a card, or half of each would open
            // inside her planking.
            for (int k = 0; k < 3; ++k) e.pos[k] = j.at[k] + j.out[k] * 0.22f * e.size;
            e.life = 0.80f + 0.30f * s;
            e.count = count(120.0f * rate * dt);
            g_splash_tally.slam_cards += uint64_t(g_renderer.emit_jet("bow_sheet", e));
            e.speed = 0.85f * j.speed;
            e.count = count(20.0f * rate * dt);
            g_splash_tally.slam_cards += uint64_t(g_renderer.emit_jet("bow_mist", e));
            e.speed = 1.12f * j.speed;
            e.size = 1.0f;
            e.life = 1.0f;
            e.count = count(900.0f * rate * dt);
            g_splash_tally.slam_drops += uint64_t(g_renderer.emit_jet("bow_drop", e));
        }
        if (j.cut > 0.2f) {
            e.speed = 0.8f + 0.9f * j.cut;
            e.size = 0.30f + 0.06f * j.cut;
            e.life = 0.55f;
            e.count = count(4.5f * m * j.cut * j.cut * g_bow_gain * dt);
            g_renderer.emit_jet("bow_sheet", e);
            e.size = 0.7f;
            e.life = 0.6f;
            e.count = count(60.0f * m * j.cut * g_bow_gain * dt);
            if (g_renderer.emit_jet("bow_drop", e) > 0) ++g_splash_tally.bow;
        }
    }
}

void splash_frame(float dt) {
    if (!g_renderer.water()) return;
    const float sea = g_world.ground().params().sea_level;
    const float up[3] = {0.0f, 1.0f, 0.0f};
    for (const engine::PhysicsWorld::WaterEvent& e : g_water_events) {
        if (!e.enter) continue;
        const float vy = e.vel[1] < 0.0f ? -e.vel[1] : 0.0f;
        const float vh = std::sqrt(e.vel[0] * e.vel[0] + e.vel[2] * e.vel[2]);
        if (vy < 0.8f && vh < 1.5f) continue;   // eased in, not thrown
        const float m = (std::max)(e.mass, 0.05f);
        const float at[3] = {e.pos[0], sea + 0.05f, e.pos[2]};
        const float hit = (std::min)(1.0f, (vy + 0.3f * vh) / 6.0f);
        if (m < 3.0f) {
            g_renderer.emit_particles("splash", at, up, 0.08f, 0.6f, 3 + int(8.0f * hit));
            ++g_splash_tally.plops;
            continue;
        }
        // How big: speed and, gently, mass (a sheep and a log at one speed
        // are not one splash, nor ten).
        const float s = (std::min)(1.6f, hit * std::sqrt((std::min)(m, 400.0f) / 80.0f));
        const float r = (std::min)(1.5f, (std::max)(0.3f, 0.25f * std::cbrt(m / 50.0f)));
        g_renderer.emit_particles("splash", at, up, r, 0.8f + 0.5f * s, 15 + int(90.0f * s));
        g_renderer.emit_particles("spray", at, up, r * 1.3f, 1.0f, 25 + int(140.0f * s));
        ++g_splash_tally.bursts;
    }
    // Swimmers' strokes: a little thrown up with each one.
    if (g_stroke_now) {
        for (const engine::PhysicsWorld::WaterBody& b : g_water_bodies) {
            if (!b.character || b.depth < 0.3f) continue;
            const float sp = std::sqrt(b.vel[0] * b.vel[0] + b.vel[2] * b.vel[2]);
            if (sp < 0.3f) continue;
            const float at[3] = {b.pos[0], sea + 0.05f, b.pos[2]};
            const float k = (std::min)(1.0f, sp / 1.5f);
            g_renderer.emit_particles("splash", at, up, 0.35f, 0.6f, 4 + int(6.0f * k));
            g_renderer.emit_particles("spray", at, up, 0.4f, 0.8f, 6 + int(10.0f * k));
            ++g_splash_tally.strokes;
        }
    }
    bow_frame(dt);
}

void water_frame(float dt) {
    // The fine wakes' window round the player (ADR-026 phase 3), on foot or
    // swimming; round the camera when flying.
    if (g_walk) g_renderer.set_wake_focus(g_feet[0], g_feet[2]);
    {
        // The strokes' clock (wakes and splashes alike).
        const engine::Wakes::Tuning& T = g_renderer.wakes().tuning();
        const double prev = g_wake_clock;
        g_wake_clock += double(dt > 0.0f ? dt : 0.0f);
        g_stroke_now = std::floor(g_wake_clock / T.stroke_s) != std::floor(prev / T.stroke_s);
    }
    g_physics.take_water_events(g_water_events);
    g_physics.water_bodies(g_water_bodies);
    // Physics' copy of the waves (phase 4) only while something floats on
    // them: it costs 0.1 ms of CPU a frame (2 MB). The first frames of a body
    // in the water ride the sea alone, as the field has no copy yet.
    g_renderer.wakes().set_physics(g_wake_physics && (!g_water_bodies.empty() || !g_rafts.list().empty()));
    for (const engine::PhysicsWorld::WaterEvent& e : g_water_events) {
        if (e.enter) ++g_water_tally.enter; else ++g_water_tally.leave;
        if (e.kind == engine::PhysicsWorld::WaterEvent::Prop) ++g_water_tally.props;
        else if (e.kind == engine::PhysicsWorld::WaterEvent::RagdollPart) ++g_water_tally.ragdolls;
        else ++g_water_tally.characters;
    }
    bow_step(dt);
    wake_sources_frame(dt);
    splash_frame(dt);
}

void drops_frame(float dt) {
    water_frame(dt);
    drops_pulls(dt);
    drops_reach();
    drops_cue_frame(dt);
    // ... and the bodies beside them (ADR-018): what a death leaves is one
    // frame's business, so every caller that ages the drops ages these.
    corpses_frame(dt);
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
    a.has_ground = g_world.aim_terrain(eye, fwd, back + kBuildReach + 1.0f, hit, dist);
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
    g_renderer.set_structures(&drawn_builds());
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
        for (engine::player::Player* p : g_players)
            if (p != &g_me) {
                g_structures.stations_near(p->feet, st);
                p->surv.set_stations(st);
            }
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

uint32_t g_raft_launched = 0;      // the last vessel this player did

// Left click with the hammer: pay for it and put it there.
void build_place() {
    const int r = build_recipe_in_hand();
    if (r < 0) { hud_say("Nothing to build yet"); return; }
    if (!g_ghost.ok) {
        hud_say(g_ghost.why.empty() ? std::string("Cannot build there") : g_ghost.why);
        return;
    }
    // A RAFT IS LAUNCHED, not placed (ADR-023), but it is asked for alike.
    const bool vessel = g_pieces[g_ghost.type].is_vessel();
    engine::player::Survival::Holding cost;
    const engine::player::CraftResult c = g_surv.hold_for_build(r, cost);
    if (c != engine::player::CraftResult::Ok) {
        hud_say(engine::player::Survival::craft_message(c));
        return;
    }
    // What it costs stays in the bag, spoken for, until the host has put it there.
    sv::Request q = asking(sv::Ask::Place, 0);
    q.type = g_ghost.type;
    for (int k = 0; k < 3; ++k) q.point[k] = g_ghost.pos[k];
    q.turn[0] = g_ghost.rot[1];
    q.turn[1] = g_ghost.rot[3];
    bool twice = false;            // a second click before the first is answered
    g_link.waiting(g_me.id, [&](const sv::Request& w) {
        twice = twice || (w.ask == sv::Ask::Place && w.type == q.type && std::fabs(w.point[0] - q.point[0]) < 0.05f &&
                          std::fabs(w.point[1] - q.point[1]) < 0.05f && std::fabs(w.point[2] - q.point[2]) < 0.05f);
    });
    if (twice) { g_surv.settle(cost, false); return; }
    if (vessel) {
        g_build_turn = 0;
        g_shows.placed(g_ghost.pos);
        ask(q, [cost, q](const sv::Answer& a) {
            g_surv.settle(cost, a.ok);
            const std::string name = lower_case(g_pieces[q.type].name);
            if (!a.ok) { hud_say("Cannot launch it there"); return; }
            g_raft_launched = uint32_t(a.target);
            g_surv.journal().add(g_clock.seconds(), engine::player::JournalCat::Build, "Launched a " + name + ".", std::string(), true);
            hud_say("Launched the " + name);
        });
        return;
    }
    // THE FACING CARRIES OVER to the next piece, and the wheel is FOLDED
    // INTO IT and reset: the pose just placed already holds the turn, so
    // leaving the dial where it was would apply it twice and every piece
    // in a run would come out a notch further round.
    g_placement.keep_facing(g_ghost.rot);
    g_build_turn = 0;
    g_shows.placed(g_ghost.pos);
    ask(q, [cost, q](const sv::Answer& a) {
        g_surv.settle(cost, a.ok);
        if (!a.ok) { hud_say("Cannot build there"); return; }
        g_build_placed = uint32_t(a.target);
        const engine::build::PieceDef& pd = g_pieces[q.type];
        if (pd.station.is) {
            g_surv.journal().add(g_clock.seconds(), engine::player::JournalCat::Build,
                                 "Raised a " + lower_case(pd.name) + ".", std::string(), true);
        }
        hud_say("Built " + lower_case(pd.name));
    });
}

int returned_count(const engine::player::RecipeDef& r, size_t c, float fuel_left);
void cook_spill_at(uint32_t id);   // with the cooking station's E, below
float fire_fuel_left(uint32_t id);

bool raft_remove();   // the raft's glue, below

// Right click with the hammer: take it back, in full.
void build_remove() {
    if (raft_remove()) return;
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
    // The world's (ADR-022): a hut the world put up is not yours to take down.
    if (g_structures.world_owned(id)) {
        hud_say("That is not yours to take down");
        return;
    }
    if (g_link.waiting(g_me.id, sv::Ask::TakeDown, id)) return;
    const engine::build::Placed* q = g_structures.find(id);
    const std::string name = q ? g_pieces[q->type].name : std::string("piece");
    if (q) g_shows.taken_down(q->pos);
    ask(asking(sv::Ask::TakeDown, id), [name](const sv::Answer& a) {
        if (!a.ok) { hud_say(a.why == sv::Why::NotYours ? "That is not yours to take down" : "Nothing of yours in reach"); return; }
        if (!g_surv.free_materials()) pocket(g_me, a.gives);
        hud_say("Took back the " + lower_case(name));
    });
}

// --- The raft (docs/adr-023-raft.md) ------------------------------------
// A piece TYPE for the menu, the recipe, the ghost and the draw; a VESSEL
// (engine/build/raft.h) once it is on the water. This is the glue: the
// world it floats in, boarding and stepping off through E, the ladder and
// the tiller, the passenger held at the seat, the hull taking blows.
uint64_t g_raft_rams = 0;          // the reports: times it rammed the land
float    g_raft_rammed = 0.0f;     // ... and what that cost it
uint64_t g_raft_struck = 0;        // creature blows it took
uint64_t g_raft_sunk = 0;
bool     g_raft_key_w = false, g_raft_key_s = false;   // the ladder steps on the press
float    g_raft_wish[2] = {0.0f, 0.0f};    // the walk the player asks for this frame (m/s)
uint64_t g_raft_shoves = 0;                // frames a raft was shoved (reports)
uint64_t g_raft_carried = 0;               // frames a raft carried someone standing on it
uint64_t g_raft_landings = 0;              // landings on a deck that kicked the raft (reports)
float g_raft_landing_j = 0.0f;             // ... the last one's impulse, N s
// Who stands on a deck weighs this (the bump's own 70 kg, PhysicsWorld).
const float kDeckKg = 70.0f;
// THE HULL'S COLLIDER: a kinematic box per raft, by raft id, moved to its
// pose every frame -- what the player walks into, stands on and shoves. A
// SHIP's is several (its floor, decks, bulwarks, cargo and mast:
// PieceDef::vessel_boxes); the first is its first box.
sv::Hulls g_hulls;
std::unordered_map<uint32_t, std::vector<uint32_t> >& g_raft_body = g_hulls.bodies;
// Which vessel a body belongs to, 0 for none.
uint32_t raft_of_body(uint32_t body) { return g_hulls.vessel_of(body); }

float raft_sea_level() { return g_world.ground().params().sea_level; }

// WHAT THE WAKES ADD over a point (ADR-026 phase 4): the coarse window's
// field two frames old (Wakes::sample) less the dent `self` pressed into it
// (Wakes::own_dent) -- nothing floats on its own dent. A `self` whose id is
// all ones means every owner of its kind (a raft's hull points do not say
// which raft; no two rafts' hulls overlap).
bool wake_wave_at(float x, float z, uint64_t self, float& h, float& dx, float& dz) {
    h = dx = dz = 0.0f;
    if (!g_wake_physics) return false;
    const engine::Wakes& W = g_renderer.wakes();
    if (!W.sample(x, z, h, dx, dz)) return false;
    if (!g_wake_self) return true;
    float ox, oz;
    h -= W.own_dent(x, z, self, (self & 0xFFFFFFFFull) == 0xFFFFFFFFull, ox, oz);
    dx -= ox;
    dz -= oz;
    return true;
}

// The water over a point, as the swimmer floats on it -- the same sea, the
// same clock (physics was handed both this frame by sync_sea) and the same
// rule: the generated column's depth weights the waves, so dug water is calm.
float raft_water_y(float x, float z) {
    if (!g_physics.sea().on) return raft_sea_level();
    float wh = 0.0f, wx, wz;
    wake_wave_at(x, z, engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveRaft, 0xFFFFFFFFu), wh, wx, wz);
    return sv::sea_under(g_world, g_physics, x, z) + wh;
}

void rafts_setup() {
    g_rafts.init(&g_pieces);
    g_rafts.set_me(g_me.id, g_guest);
    g_rafts.set_wake([](float x, float z) {
        float h = 0.0f, dx, dz;
        wake_wave_at(x, z, engine::PhysicsWorld::wave_key(engine::PhysicsWorld::kWaveRaft, 0xFFFFFFFFu), h, dx, dz);
        return h;
    });
    g_placement.set_sea_level(raft_sea_level());
    sv::vessel_world(g_rafts, g_world, g_physics, raft_water_y);
}

// The recipe that makes a raft of this type, for the hammer's refund.
int raft_recipe(int type) {
    if (!g_recipes_ok || !g_pieces.valid(type)) return -1;
    const std::string& id = g_pieces[type].id;
    for (int i = 0; i < g_recipes.size(); ++i)
        if (g_recipes[i].builds() && g_recipes[i].piece == id) return i;
    return -1;
}

// The raft E would board: the one the crosshair is on within the hand's
// reach of its hull, or failing that the one the body is right beside (a
// swimmer at its side, looking anywhere).
uint32_t aim_raft() {
    if (!g_walk || !g_rafts.ready() || g_rafts.aboard()) return 0;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    float back = 0.0f;
    for (int k = 0; k < 3; ++k) back += (hand[k] - eye[k]) * (hand[k] - eye[k]);
    back = std::sqrt(back);
    float t = 0.0f;
    const uint32_t id = g_rafts.ray(eye, fwd, back + 6.0f, t);
    if (id) {
        const engine::build::Raft* r = g_rafts.find(id);
        const float hit[3] = {eye[0] + fwd[0] * t, eye[1] + fwd[1] * t, eye[2] + fwd[2] * t};
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k) d2 += (hit[k] - hand[k]) * (hit[k] - hand[k]);
        if (r && std::sqrt(d2) <= g_rafts.def(*r).vessel.board_m) return id;
    }
    const float body[3] = {g_feet[0], g_feet[1] + 0.8f, g_feet[2]};
    for (const engine::build::Raft& r : g_rafts.list())
        if (!r.sinking && g_rafts.hull_distance(r, body) < 1.0f) return r.id;
    return 0;
}

void raft_hold_passenger() {
    const engine::build::Raft* r = raft_aboard();
    if (!r) {
        if (g_physics.character_held() && !abed()) g_physics.set_character_held(false);
        return;
    }
    float seat[3];
    g_rafts.seat(*r, seat);
    g_physics.set_character_held(true, seat);
    for (int k = 0; k < 3; ++k) g_feet[k] = seat[k];
}

// --- with others (docs/adr-036 phase 5) -----------------------------------------------
// The tiller is asked of the host and given back to it. While this machine's player has it
// she is moved HERE, as on one's own, and the host is told where she goes (`Voice::vessel`);
// every other vessel is where it is told she is (`vessels_follow`).
sv::Helm g_helm;
double host_moment();
bool vessel_told(uint32_t id, sv::Tracks::Seen& at);

// Off the tiller, whatever for.
void raft_let_go() {
    const engine::build::Raft* r = raft_aboard();
    if (r && g_guest && !r->sinking) {
        const uint32_t id = r->id;
        sv::Request q = asking(sv::Ask::Helm, id);
        sv::Helm::word(*r, q);
        g_helm.left(id);
        ask(q, [id](const sv::Answer&) { g_helm.heard(id, host_moment()); });
    }
    g_rafts.leave();
}
// UP ONTO HER DECK out of the water or off the shore, with somebody else at the tiller:
// beside them on a ship, whose sides are too high to swim onto, and amidships on a raft.
bool raft_climb(uint32_t id) {
    const engine::build::Raft* r = g_rafts.find(id);
    if (!r || r->sinking || g_me.deck == id) return false;
    float lo[3], hi[3];
    g_rafts.hull_box(*r, lo, hi);
    const engine::build::PieceDef& d = g_rafts.def(*r);
    const float* seat = d.vessel.seat;
    const bool ship = !d.vessel_boxes.empty();
    const float spots[4][3] = {{0.75f, seat[1] + 0.1f, seat[2] + 0.3f}, {-0.75f, seat[1] + 0.1f, seat[2] + 0.3f}, {0.0f, hi[1] + 0.06f, 0.3f * hi[2]}, {0.0f, hi[1] + 0.06f, 0.75f * hi[2]}};
    for (int i = ship ? 0 : 2; i < (ship ? 2 : 4); ++i) {
        float p[3];
        g_rafts.to_world(*r, spots[i], p);
        bool taken = false;
        for (const sv::Person& o : drawn_people()) taken = taken || (o.id != g_me.id && std::hypot(o.at[0] - p[0], o.at[2] - p[2]) < 0.5f && std::fabs(o.at[1] - p[1]) < 1.5f);
        if (taken) continue;
        g_physics.place_character(p[0], p[1], p[2]);
        for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
        g_have_prev_feet = false;
        g_me.deck = id;                  // hers from now, before there is a plank under them
        sound("footstep_wood", g_feet);
        return true;
    }
    hud_say("There is no room aboard");
    return true;
}
void raft_board(uint32_t id);
// E at one: nobody else may have it, and the host says so.
void raft_take_helm(uint32_t id) {
    if (g_link.waiting(g_me.id, sv::Ask::Helm, id)) return;
    sv::Request q = asking(sv::Ask::Helm, id);
    q.count = 1;
    ask(q, [id](const sv::Answer& a) {
        if (!a.ok) { hud_say(a.why == sv::Why::Taken ? "Somebody has the tiller" : "It is out of reach"); return; }
        // Gone in the meantime, or its player dead or off elsewhere: it is given straight back.
        const engine::build::Raft* r = g_rafts.find(id);
        const bool can = r && !r->sinking && g_walk && !(g_surv_run && g_surv.dead()) && !abed() && !g_rafts.aboard();
        if (r) raft_board(id);
        if (r && !can) { raft_let_go(); g_physics.set_character_held(false); }
    });
}

void raft_board(uint32_t id) {
    g_helm.took(id);
    g_rafts.board(id);
    g_crouch = false;
    raft_hold_passenger();
    const engine::build::Raft* r = raft_aboard();
    if (r) g_physics.place_character(g_feet[0], g_feet[1], g_feet[2]);
    {
        std::string what = r ? g_rafts.def(*r).name : std::string("raft");
        for (char& ch : what) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        hud_say("Aboard the " + what + " -- [W/S] sail   [A/D] tiller   [E] step off");
    }
    sound("footstep_wood", g_feet);
}

// Where a body goes into the water off a raft: abeam, at the water's
// SURFACE, so physics drops it from there -- never under the surface, which
// in the shallows a raft runs aground in is inside the seabed. Starboard,
// port, astern, ahead: the first with room for a body.
void raft_over_side(const engine::build::Raft& r, float p[3]) {
    const float cy = std::cos(r.yaw), sy = std::sin(r.yaw);
    const engine::build::PieceDef& d = g_rafts.def(r);
    const float ax = 0.5f * d.w + 0.9f, az = 0.5f * d.h + 0.9f;
    const float offs[4][2] = {{ax, 0.0f}, {-ax, 0.0f}, {0.0f, -az}, {0.0f, az}};
    for (int i = 0; i < 4; ++i) {
        const float x = r.pos[0] + offs[i][0] * cy + offs[i][1] * sy;
        const float z = r.pos[2] - offs[i][0] * sy + offs[i][1] * cy;
        const float water = raft_water_y(x, z);
        const float gy = g_world.ground_below(x, z, water + 2.0f);
        const float y = (std::max)(water, gy) + 0.05f;
        if (g_world.edited_density(x, y + 0.3f, z) > 0.0f || g_world.edited_density(x, y + 1.3f, z) > 0.0f) continue;
        p[0] = x; p[1] = y; p[2] = z;
        return;
    }
    // Nowhere abeam: on the deck, which is never inside anything.
    float lo[3], hi[3];
    g_rafts.hull_box(r, lo, hi);
    const float top[3] = {0.0f, hi[1] + 0.05f, 0.0f};
    g_rafts.to_world(r, top, p);
}

// Off the raft: onto the nearest dry ground in reach of the hull, else into
// the water at its side. True if it was dry ground. Either way the body is
// put down at or over the surface it lands on and physics drops it.
bool raft_leave() {
    const engine::build::Raft* r = raft_aboard();
    if (!r) return false;
    float p[3];
    const bool dry = g_rafts.step_off_point(*r, p);
    if (dry) p[1] = (std::max)(p[1], raft_water_y(p[0], p[2])) + 0.1f;
    else raft_over_side(*r, p);
    raft_let_go();
    g_physics.set_character_held(false);
    g_physics.place_character(p[0], p[1], p[2]);
    for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
    hud_say(dry ? "You step ashore" : "You slip over the side");
    return dry;
}

// SPACE: stop piloting and stand up ON the raft -- on its deck, where its
// kinematic hull holds the body.
void raft_stand() {
    const engine::build::Raft* r = raft_aboard();
    if (!r) return;
    float lo[3], hi[3];
    g_rafts.hull_box(*r, lo, hi);
    const engine::build::VesselDef& V = g_rafts.def(*r).vessel;
    // A ship's seat is on its stern deck: stand up where you sat.
    const bool ship = !g_rafts.def(*r).vessel_boxes.empty();
    const float at[3] = {V.seat[0], ship ? V.seat[1] + 0.08f : hi[1] + 0.06f, V.seat[2]};
    float p[3];
    g_rafts.to_world(*r, at, p);
    raft_let_go();
    g_physics.set_character_held(false);
    g_physics.place_character(p[0], p[1], p[2]);
    for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
    hud_say(ship ? "You stand up on deck -- [E] to take the tiller" : "You stand up on the raft -- [E] to take the tiller");
}

// The tiller (A / D, held) and the ladder (W / S, on the press).
const char* raft_ladder_name(int l) {
    static const char* const n[] = {"paddling back", "stopped", "paddling", "reefed sail", "half sail", "full sail"};
    return n[l + 1];
}
void raft_controls(bool keys) {
    if (!raft_aboard()) return;
    const bool w = keys && (GetAsyncKeyState('W') & 0x8000) != 0;
    const bool s = keys && (GetAsyncKeyState('S') & 0x8000) != 0;
    const bool a = keys && (GetAsyncKeyState('A') & 0x8000) != 0;
    const bool d = keys && (GetAsyncKeyState('D') & 0x8000) != 0;
    if (w && !g_raft_key_w) { g_rafts.step_ladder(+1); hud_say(raft_ladder_name(raft_aboard()->ladder)); }
    if (s && !g_raft_key_s) { g_rafts.step_ladder(-1); hud_say(raft_ladder_name(raft_aboard()->ladder)); }
    g_raft_key_w = w;
    g_raft_key_s = s;
    g_rafts.steer((d ? 1.0f : 0.0f) - (a ? 1.0f : 0.0f));
}

void raft_splinters(const float at[3]) { g_shows.splinters(at); }
// A blow on a raft (a creature's, decision 12).
void raft_take_blow(uint32_t id, float dmg) {
    const engine::build::Raft* r = g_rafts.find(id);
    if (!r) return;
    ++g_raft_struck;
    const float at[3] = {r->pos[0], r->pos[1] + 0.1f, r->pos[2]};
    raft_splinters(at);
    g_rafts.damage(id, dmg);
}

void raft_tack_frame(float dt);   // with the wind panel's view, below

// THE HULL'S COLLIDER, kept on the raft: made when one appears, moved to
// its pose (with the move's velocity, so what stands on it rides), taken
// away when it sinks or is gone.
void raft_bodies(float dt) { g_hulls.follow(g_rafts, g_physics, dt); }

// A SHOVE: the player walking or swimming into a raft they are not aboard
// and not standing on. The hull's box stops the body; what moves the raft is
// the walk they ask for, along the line to it, at the vessel's push_n.
void raft_shove(float dt) {
    static float since = 1.0f;         // ... he last asked it of the host
    since += dt;
    if (!g_walk || g_rafts.aboard() || g_physics.character_held()) return;
    const float wl = std::sqrt(g_raft_wish[0] * g_raft_wish[0] + g_raft_wish[1] * g_raft_wish[1]);
    if (wl < 0.1f) return;
    const float wd[2] = {g_raft_wish[0] / wl, g_raft_wish[1] / wl};
    const float rad = g_physics.character_radius();
    const uint32_t on = raft_of_body(g_physics.character_ground_body());
    for (const engine::build::Raft& r : g_rafts.list()) {
        if (r.sinking || (r.helm != 0 && r.helm != g_me.id)) continue;   // steered, she is not to be shoved
        // Standing on it -- or anywhere in a ship, among its colliders -- is
        // not shoving it.
        if (on == r.id) continue;
        float lo[3], hi[3];
        g_rafts.hull_box(r, lo, hi);
        const float top = r.pos[1] + hi[1];
        if (g_feet[1] > top - 0.12f) continue;
        if (!g_rafts.def(r).vessel_boxes.empty()) {
            const float in[3] = {g_feet[0], g_feet[1] + 0.3f, g_feet[2]};
            if (g_rafts.hull_distance(r, in) <= 0.0f && g_feet[1] > r.pos[1]) continue;
        }
        // Touching it: the body's side within a hand of the hull, at the
        // height of the hull.
        bool touching = false;
        for (float h = 0.15f; h <= 1.2f; h += 0.35f) {
            const float p[3] = {g_feet[0], g_feet[1] + h, g_feet[2]};
            if (g_rafts.hull_distance(r, p) < rad + 0.15f) touching = true;
        }
        if (!touching) continue;
        const float tx = r.pos[0] - g_feet[0], tz = r.pos[2] - g_feet[2];
        const float tl = (std::max)(0.01f, std::sqrt(tx * tx + tz * tz));
        const float into = (wd[0] * tx + wd[1] * tz) / tl;
        if (into < 0.3f) continue;
        const float n = g_rafts.def(r).vessel.push_n * into;
        const float f[2] = {wd[0] * n, wd[1] * n};
        ++g_raft_shoves;
        if (!g_guest) { g_rafts.push(r.id, f); continue; }
        if (since < 0.1f) continue;
        since = 0.0f;
        sv::Request q = asking(sv::Ask::Shove, r.id);
        q.dir[0] = wd[0];
        q.dir[1] = 0.0f;
        q.dir[2] = wd[1];
        q.damage = n;
        ask(q, nullptr);
    }
}

// Every vessel that is not this machine's to move, where it is said to be.
void vessels_follow(float dt) {
    g_helm.follow(g_rafts, g_me.id, vessel_told, dt);
    if (!g_guest) return;
    if (g_helm.lost(g_rafts, g_me.id)) {
        const uint32_t id = g_rafts.aboard();
        g_rafts.leave();
        g_rafts.thrown().push_back(id);
    }
    // What has hurt one is seen by its splinters; what he did himself, he has seen.
    static std::unordered_map<uint32_t, float> was;
    for (const engine::build::Raft& v : g_rafts.list()) {
        const auto it = was.find(v.id);
        if (it != was.end() && v.health < it->second - 0.5f && !(v.id == g_rafts.aboard() && v.ram_cd > 0.0f)) {
            const float p[3] = {v.pos[0], v.pos[1] + 0.1f, v.pos[2]};
            raft_splinters(p);
        }
        was[v.id] = v.health;
    }
}

// Which vessel this player is on, and where on her: she carries them while they stand on
// her or sit at her tiller, and still while they jump, until they are out over her side.
uint32_t raft_underfoot() {
    if (!g_walk) return 0;
    if (g_rafts.aboard()) return g_rafts.aboard();
    if (g_physics.character_held()) return 0;
    if (const uint32_t id = raft_of_body(g_physics.character_ground_body())) return g_rafts.find(id) ? id : 0;
    const engine::build::Raft* r = g_me.deck ? g_rafts.find(g_me.deck) : nullptr;
    if (!r || r->sinking || g_physics.character_supported() || g_physics.medium() == engine::Medium::Swimming) return 0;
    float m[3];
    g_rafts.to_local(*r, g_feet, m);
    return g_rafts.over_deck(*r, m, 0.3f, 3.0f) ? r->id : 0;
}
void raft_deck_note() {
    const engine::build::Raft* r = g_rafts.find(raft_underfoot());
    g_me.deck = r ? r->id : 0;
    if (!r) return;
    g_rafts.to_local(*r, g_feet, g_me.deck_at);
    g_me.deck_yaw = g_char_yaw - r->yaw;
}
// ... and the friends on one weigh on her too, as they are seen to stand.
void raft_friends_weigh() {
    for (const sv::Person& p : drawn_people()) if (p.on != 0 && p.id != g_me.id) g_rafts.load(p.on, p.at, kDeckKg);
}

// A frame of every raft: the step, what it rammed, who was thrown off, what
// went under; the passenger to the seat; the draw.
void raft_frame(float dt) {
    if (!g_rafts.ready()) return;
    if (dt > 0.0f) vessels_follow(dt);
    // The speed map's range of wind is the weather's own.
    engine::build::Rafts::set_wind_range(g_world.weather().settings().wind_min, g_world.weather().settings().wind_max);
    {
        const engine::SeaParams& sp = g_physics.sea();
        g_rafts.set_dry_level(raft_sea_level() + (sp.on ? sp.swash.runup : 0.0f));
    }
    raft_shove(dt);
    // STANDING ON ONE: the raft under the feet (its box is the character's
    // ground body) carries them -- its move and its turn this frame, about
    // its own middle -- where Jolt's character, put on a kinematic box,
    // stays where it stood while the deck slides away under it.
    uint32_t under = 0;
    float was_pos[3] = {0, 0, 0}, was_yaw = 0.0f;
    float was_local[3] = {0, 0, 0};
    // The feet's fall, frame to frame: what a landing brings down on a deck.
    static float s_feet_y = 0.0f, s_feet_vy = 0.0f;
    static uint32_t s_under = 0;
    bool aloft = false;                // in a jump off her deck, which she still carries on with her
    if (g_walk && !g_physics.character_held()) {
        under = raft_underfoot();
        aloft = under != 0 && raft_of_body(g_physics.character_ground_body()) != under;
        if (const engine::build::Raft* r = under ? g_rafts.find(under) : nullptr) {
            for (int k = 0; k < 3; ++k) was_pos[k] = r->pos[k];
            was_yaw = r->yaw;
            // The feet in the vessel's own frame, pitch and roll included:
            // a ship ten metres long pitching five degrees lifts its bow
            // half a metre, and a heave alone would leave the feet behind.
            float q[4];
            g_rafts.rotation(*r, q);
            const float qi[4] = {-q[0], -q[1], -q[2], q[3]};
            const float rel[3] = {g_feet[0] - r->pos[0], g_feet[1] - r->pos[1], g_feet[2] - r->pos[2]};
            const float tq[3] = {2.0f * (qi[1] * rel[2] - qi[2] * rel[1]), 2.0f * (qi[2] * rel[0] - qi[0] * rel[2]),
                                 2.0f * (qi[0] * rel[1] - qi[1] * rel[0])};
            was_local[0] = rel[0] + qi[3] * tq[0] + (qi[1] * tq[2] - qi[2] * tq[1]);
            was_local[1] = rel[1] + qi[3] * tq[1] + (qi[2] * tq[0] - qi[0] * tq[2]);
            was_local[2] = rel[2] + qi[3] * tq[2] + (qi[0] * tq[1] - qi[1] * tq[0]);
        } else {
            under = 0;
        }
    }
    if (under) {
        // STANDING ON IT, it floats lower and leans to the feet; LANDING ON
        // IT -- the feet were falling and the deck is new under them -- the
        // fall's momentum goes into the hull, which heaves and rocks, and the
        // water under it is pressed down at once (a ring of ripples).
        if (!aloft) g_rafts.load(under, g_feet, kDeckKg);
        if (!aloft && s_under != under && s_feet_vy < -1.0f) {
            const float J = kDeckKg * -s_feet_vy;
            g_rafts.kick(under, g_feet, J);
            ++g_raft_landings;
            g_raft_landing_j = J;
            if (const engine::build::Raft* r = g_rafts.find(under)) {
                const engine::build::PieceDef& pd = g_rafts.def(*r);
                // The hull pushes J / (rho A w) of water down on average over
                // its waterplane in the first heave (w its heave frequency);
                // the source's (1 - q)^2 footprint peaks at three times its
                // mean.
                const float A = pd.w * pd.h;
                const float w = 6.2831853f * pd.vessel.heave_hz;
                engine::Wakes::Source s;
                s.x = r->pos[0];
                s.z = r->pos[2];
                s.along = 0.5f * pd.h;
                s.across = 0.5f * pd.w;
                s.heading[0] = std::sin(r->yaw);
                s.heading[1] = std::cos(r->yaw);
                s.impulse_m = (std::min)(0.2f, 3.0f * J / (1000.0f * A * w));
                g_once_wake_sources.push_back(s);
            }
        }
    }
    // ... and the pilot at the seat trims it too (by the stern).
    if (g_rafts.aboard() && g_physics.character_held()) g_rafts.load(g_rafts.aboard(), g_feet, kDeckKg);
    raft_friends_weigh();
    g_rafts.step(dt);
    if (const engine::build::Raft* r = under ? g_rafts.find(under) : nullptr) {
        const float dyaw = r->yaw - was_yaw;
        const float rx = g_feet[0] - was_pos[0], rz = g_feet[2] - was_pos[2];
        // +yaw turns the deck the way (sin, cos) turns: x' = x cos + z sin.
        const float c = std::cos(dyaw), s2 = std::sin(dyaw);
        const float nx = rx * c + rz * s2, nz = -rx * s2 + rz * c;
        float d[3] = {r->pos[0] + nx - g_feet[0], r->pos[1] - was_pos[1], r->pos[2] + nz - g_feet[2]};
        // A SHIP carries the feet with its whole pose: the same point of its
        // deck, wherever its pitch and roll have taken it.
        if (!g_rafts.def(*r).vessel_boxes.empty()) {
            float now[3];
            g_rafts.to_world(*r, was_local, now);
            for (int k = 0; k < 3; ++k) d[k] = now[k] - g_feet[k];
        }
        if (aloft) d[1] = 0.0f;
        g_physics.carry_character(d);
        // Her way is no stride of theirs.
        for (int k = 0; k < 3; ++k) { g_feet[k] += d[k]; g_prev_feet[k] += d[k]; }
        g_char_yaw += dyaw;
        ++g_raft_carried;
    }
    if (dt > 1e-4f) s_feet_vy = (g_feet[1] - s_feet_y) / dt;
    s_feet_y = g_feet[1];
    s_under = aloft ? 0 : under;
    for (const engine::build::Rafts::Ram& rm : g_rafts.rams()) {
        ++g_raft_rams;
        g_raft_rammed += rm.damage;
        raft_splinters(rm.at);
        const engine::build::Raft* r = g_rafts.find(rm.id);
        auto strikes = [](const std::string& name, float left, float whole) {
            char b[120];
            std::snprintf(b, sizeof b, "The %s strikes the shore (%.0f/%.0f)", lower_case(name).c_str(), double(left), double(whole));
            hud_say(b);
        };
        if (!r || rm.id != g_rafts.aboard()) continue;
        const std::string name = g_rafts.def(*r).name;
        if (!g_guest) { strikes(name, r->health, g_rafts.def(*r).health); continue; }
        // It is his to have seen, and the host's to say what it did to her.
        sv::Request q = asking(sv::Ask::Ram, rm.id);
        for (int k = 0; k < 3; ++k) q.point[k] = rm.at[k];
        q.damage = rm.speed;
        ask(q, [strikes, name](const sv::Answer& a) { if (a.ok) strikes(name, a.left, a.whole); });
    }
    g_rafts.rams().clear();
    for (uint32_t id : g_rafts.thrown()) {
        // THROWN OFF (decision 11): into the water at its side, with
        // everything they carry -- a raft has no hold.
        g_physics.set_character_held(false);
        if (const engine::build::Raft* r = g_rafts.find(id)) {
            float p[3];
            raft_over_side(*r, p);
            g_physics.place_character(p[0], p[1], p[2]);
            for (int k = 0; k < 3; ++k) g_feet[k] = p[k];
        }
        const engine::build::Raft* r = g_rafts.find(id);
        if (r && !r->sinking) { hud_say("You have lost the tiller"); continue; }
        hud_say("The " + (r ? lower_case(g_rafts.def(*r).name) : std::string("raft")) + " breaks up under you");
        sound("log_land", g_feet);
    }
    g_rafts.thrown().clear();
    for (const engine::build::Rafts::Sunk& k : g_rafts.sunk()) {
        ++g_raft_sunk;
        (void)k;
    }
    g_rafts.sunk().clear();
    raft_hold_passenger();
    raft_bodies(dt);
    raft_deck_note();
    // THE SEA STAYS OUT OF A SHIP: every planked hull near the camera, its
    // pose and its lines, for the water shader (Renderer::HullMask).
    {
        std::vector<engine::Renderer::HullMask> masks;
        for (const engine::build::Raft& r : g_rafts.list()) {
            const engine::build::PieceDef& d = g_rafts.def(r);
            if (d.vessel.form != engine::build::VesselForm::Holkas) continue;
            const engine::build::HolkasLines H(d.w, d.h);
            engine::Renderer::HullMask m;
            for (int k = 0; k < 3; ++k) m.pos[k] = r.pos[k];
            g_rafts.rotation(r, m.q);
            m.beam = H.B;
            m.draft = H.draft;
            m.freeboard = H.freeboard;
            m.z_stern = H.z_stern;
            m.z_bow = H.z_bow;
            masks.push_back(m);
        }
        const float cx = g_camera.x, cz = g_camera.z;
        std::sort(masks.begin(), masks.end(), [&](const engine::Renderer::HullMask& a, const engine::Renderer::HullMask& b) {
            return (a.pos[0] - cx) * (a.pos[0] - cx) + (a.pos[2] - cz) * (a.pos[2] - cz) <
                   (b.pos[0] - cx) * (b.pos[0] - cx) + (b.pos[2] - cz) * (b.pos[2] - cz);
        });
        g_renderer.set_hull_masks(masks);
    }
    raft_tack_frame(dt);
    std::vector<engine::build::BuildExtra> ex;
    for (const engine::build::Raft& r : g_rafts.list()) {
        // The hull, and the rig turned about the mast by the brace.
        engine::build::BuildExtra x;
        x.type = g_rafts.hull_type(r);
        for (int k = 0; k < 3; ++k) x.pos[k] = r.pos[k];
        g_rafts.rotation(r, x.rot);
        ex.push_back(x);
        engine::build::BuildExtra rig;
        rig.type = g_rafts.rig_type(r);
        g_rafts.rig_pose(r, rig.pos, rig.rot);
        if (rig.type >= 0) ex.push_back(rig);
    }
    g_renderer.builds().set_extras(ex);
}

// THE WIND PANEL'S VIEW (engine.raft(), game/scripts/map.lua): the wind at
// the raft, the point of sail and the tack, and a few seconds of "going
// about" or "gybing" after the wind crosses the bow or the stern.
int   g_raft_tack = 0;            // +1 starboard tack, -1 port, 0 not yet seen
float g_raft_turn_t = 0.0f;       // seconds the turning label has left
std::string g_raft_turning;

const char* beaufort_name(float ms) {
    static const float lim[] = {0.5f, 1.6f, 3.4f, 5.5f, 8.0f, 10.8f, 13.9f, 17.2f, 20.8f, 24.5f};
    static const char* const name[] = {"calm", "light air", "light breeze", "gentle breeze", "moderate breeze",
                                       "fresh breeze", "strong breeze", "near gale", "gale", "strong gale", "storm"};
    int i = 0;
    while (i < 10 && ms >= lim[i]) ++i;
    return name[i];
}

engine::ui::RaftView raft_view() {
    engine::ui::RaftView v;
    const engine::build::Raft* r = raft_aboard();
    if (!r) return v;
    const engine::build::VesselDef& V = g_rafts.def(*r).vessel;
    v.aboard = true;
    // The wind at the raft as it sails (the step's own), or the weather's
    // mean before the first step.
    float w[2] = {r->wind[0], r->wind[1]};
    if (w[0] == 0.0f && w[1] == 0.0f) {
        const engine::WeatherState& ws = g_world.weather_state();
        w[0] = ws.wind_dir[0] * ws.wind_speed;
        w[1] = ws.wind_dir[1] * ws.wind_speed;
    }
    v.wind_speed = std::sqrt(w[0] * w[0] + w[1] * w[1]);
    if (v.wind_speed > 1e-4f) { v.wind_x = w[0] / v.wind_speed; v.wind_z = w[1] / v.wind_speed; }
    v.beaufort = beaufort_name(v.wind_speed);
    v.head_x = std::sin(r->yaw);
    v.head_z = std::cos(r->yaw);
    v.speed = r->vel[0] * v.head_x + r->vel[1] * v.head_z;
    // Where the wind comes FROM, against the bow: 0 dead ahead, 180 astern.
    const float from_dot = -(v.wind_x * v.head_x + v.wind_z * v.head_z);
    v.off_wind_deg = std::acos((std::max)(-1.0f, (std::min)(1.0f, from_dot))) * 57.29578f;
    const float a = v.off_wind_deg;
    // IN IRONS is the no-go zone of the speed map, off the TRUE wind, since
    // that is what drives her: judged by the apparent wind, a ship making
    // 5.8 m/s in light air was "in irons" on every heading.
    v.point = a < V.no_go_deg ? "in irons" : a < 75.0f ? "close-hauled" : a < 110.0f ? "beam reach"
            : a < 155.0f ? "broad reach" : "running";
    v.relation = a < 75.0f ? "against the wind" : a < 110.0f ? "across the wind" : "with the wind";
    // The side the wind comes over. STARBOARD is the raft's right as the
    // view has it, which is its model's -x (Camera::basis: right is
    // (-cos yaw, 0, sin yaw)), not +x.
    const float side = -(v.wind_x * -std::cos(r->yaw) + v.wind_z * std::sin(r->yaw));
    v.tack = v.wind_speed < 0.5f ? "" : side >= 0.0f ? "starboard" : "port";
    v.turning = g_raft_turn_t > 0.0f ? g_raft_turning : std::string();
    v.sail_share = V.sail_levels[r->sail()];
    // THE GAUGE: angles off the bow, starboard positive. Starboard is the
    // view's right, model -x: (-cos yaw, sin yaw).
    {
        const float sb[2] = {-std::cos(r->yaw), std::sin(r->yaw)};
        auto off_bow = [&](float x, float z) {
            return std::atan2(x * sb[0] + z * sb[1], x * v.head_x + z * v.head_z) * 57.29578f;
        };
        v.from_deg = off_bow(-v.wind_x, -v.wind_z);
        v.north_deg = off_bow(0.0f, -1.0f);
        v.polar_full = v.sail_share <= 0.0f;
        const float share = v.polar_full ? V.sail_levels[3] : v.sail_share;
        v.polar.resize(37);
        for (int k = 0; k <= 36; ++k) {
            // In degrees where the sail draws: through radians and back, the
            // no-go zone's own edge can round to inside it.
            const float deg = float(k) * 5.0f;
            const float sp = deg >= V.no_go_deg ? engine::build::Rafts::sail_target(V, v.wind_speed, deg, share)
                                                : engine::build::Rafts::steady_speed(V, v.wind_speed, deg * 0.01745329f, share);
            v.polar[size_t(k)] = sp;
            v.polar_best = (std::max)(v.polar_best, sp);
            if (deg >= V.no_go_deg && (v.polar_worst <= 0.0f || sp < v.polar_worst)) v.polar_worst = sp;
        }
        v.dead_deg = V.no_go_deg;
        const float here = engine::build::Rafts::sail_target(V, v.wind_speed, a, share);
        v.best_share = v.polar_best > 0.0f ? (std::min)(1.0f, here / v.polar_best) : 0.0f;
        v.drive = v.best_share;
    }
    {
        const engine::build::PieceDef& d = g_rafts.def(*r);
        v.name = d.name;
        v.icon = V.gauge_icon;
        v.length = d.h;
        v.beam = d.w;
        v.mast = V.mast_z / (std::max)(0.1f, d.h);
        v.brace_deg = r->brace * 57.29578f;
    }
    v.ladder = r->ladder;
    v.sail = raft_ladder_name(r->ladder);
    v.hull = r->health;
    v.hull_max = g_rafts.def(*r).health;
    return v;
}

// The tack, watched: when the side the wind comes over flips, the bow (going
// about) or the stern (gybing) has crossed the wind.
void raft_tack_frame(float dt) {
    if (g_raft_turn_t > 0.0f) g_raft_turn_t -= dt;
    const engine::ui::RaftView v = raft_view();
    if (!v.aboard || v.tack.empty()) { g_raft_tack = 0; return; }
    const int now = v.tack == "starboard" ? 1 : -1;
    if (g_raft_tack != 0 && now != g_raft_tack) {
        g_raft_turning = v.off_wind_deg < 90.0f ? "going about" : "gybing";
        g_raft_turn_t = 4.0f;
    }
    g_raft_tack = now;
}

// What E says aboard, and near one.
std::string raft_prompt() {
    if (const engine::build::Raft* r = raft_aboard()) {
        const float sp = std::sqrt(r->vel[0] * r->vel[0] + r->vel[1] * r->vel[1]);
        const float ws = std::sqrt(r->wind[0] * r->wind[0] + r->wind[1] * r->wind[1]);
        char b[200];
        std::snprintf(b, sizeof b, "%s: %s, %.1f m/s, wind %.1f m/s, hull %.0f/%.0f   "
                      "[W/S] sail   [A/D] tiller   [E] step off   [Space] stand up",
                      g_rafts.def(*r).name.c_str(), raft_ladder_name(r->ladder), double(sp), double(ws), double(r->health),
                      double(g_rafts.def(*r).health));
        return b;
    }
    if (const uint32_t id = aim_raft()) {
        const engine::build::Raft* r = g_rafts.find(id);
        char b[160];
        if (r->helm != 0 && r->helm != g_me.id) return g_me.deck == id ? std::string() : "[E] Climb aboard -- " + g_rafts.def(*r).name;
        std::snprintf(b, sizeof b, "[E] Take the tiller -- %s   (hull %.0f/%.0f)", g_rafts.def(*r).name.c_str(), double(r->health),
                      double(g_rafts.def(*r).health));
        return b;
    }
    return std::string();
}

// The hammer's middle click at a raft: taken back for its full cost, like
// any piece -- but not from under someone.
bool raft_remove() {
    if (!g_rafts.ready()) return false;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    float back = 0.0f;
    for (int k = 0; k < 3; ++k) back += (hand[k] - eye[k]) * (hand[k] - eye[k]);
    float t = 0.0f;
    const uint32_t id = g_rafts.ray(eye, fwd, std::sqrt(back) + kBuildReach, t);
    if (!id) return false;
    if (g_rafts.aboard() == id) { hud_say("Step off it first"); return true; }
    if (g_link.waiting(g_me.id, sv::Ask::Haul, id)) return true;
    const engine::build::Raft* r = g_rafts.find(id);
    const std::string name = lower_case(g_rafts.def(*r).name);
    const float at[3] = {r->pos[0], r->pos[1], r->pos[2]};
    ask(asking(sv::Ask::Haul, id), [name, at](const sv::Answer& a) {
        if (!a.ok) { hud_say(a.why == sv::Why::Taken ? "Somebody is on it" : "It is out of reach"); return; }
        if (!g_surv.free_materials()) pocket(g_me, a.gives);
        g_shows.taken_down(at);
        hud_say("Took back the " + name);
    });
    return true;
}

// --- Sites that mean something (ADR-015 phase 5) --------------------------------
// Where the player is, for the world's own questions ("who is within 40 m of
// the boss"): the body on foot, the camera otherwise.
void player_at(float p[3]) {
    if (g_walk) { p[0] = g_feet[0]; p[1] = g_feet[1]; p[2] = g_feet[2]; }
    else { p[0] = g_camera.x; p[1] = g_camera.y; p[2] = g_camera.z; }
}

// The site the player stands at whose sites.json row has an `interact` verb:
// within its reach of the middle (the kind's own radius unless the row says),
// in plan, nearest first. Null if none. A site is tens of metres across and
// the crosshair has nothing to aim at, so standing IN it is the test.
const engine::progress::SiteInfo* site_in_reach(const engine::progress::SiteMeaning** out) {
    if (!g_sites_ok) return nullptr;
    float me[3];
    player_at(me);
    const engine::progress::SiteInfo* best = nullptr;
    float bd = 1e30f;
    for (const engine::progress::SiteInfo& si : g_site_info) {
        const engine::progress::SiteMeaning* m = g_site_meanings.of(si.kind);
        if (!m || m->verb == engine::progress::SiteVerb::None) continue;
        const float reach = m->reach_m > 0.0f ? m->reach_m : si.radius;
        const float dx = me[0] - si.x, dz = me[2] - si.z, d2 = dx * dx + dz * dz;
        if (d2 > reach * reach || d2 >= bd) continue;
        bd = d2;
        best = &si;
        if (out) *out = m;
    }
    return best;
}

// The first item the row accepts that the bag holds, or -1.
int offering_in_bag(const engine::progress::SiteMeaning& m) {
    if (!g_surv_ok) return -1;
    for (const std::string& id : m.accepts) {
        const int it = g_items.find(id);
        if (it >= 0 && g_surv.inventory().count_of(it) > 0) return it;
    }
    return -1;
}

std::string offering_names(const engine::progress::SiteMeaning& m) {
    std::string out;
    for (size_t i = 0; i < m.accepts.size(); ++i) {
        const int it = g_items.find(m.accepts[i]);
        if (i) out += i + 1 == m.accepts.size() ? " or " : ", ";
        out += lower_case(it >= 0 ? g_items[it].name : m.accepts[i]);
    }
    return out;
}

// What E would say at a site, or "" if the player is at none.
std::string site_prompt() {
    const engine::progress::SiteMeaning* m = nullptr;
    const engine::progress::SiteInfo* si = site_in_reach(&m);
    if (!si) return std::string();
    if (m->verb == engine::progress::SiteVerb::Read) return "[E] " + m->prompt + " -- " + m->name;
    const int it = offering_in_bag(*m);
    if (it < 0) return m->name + " -- it wants a " + offering_names(*m);
    return "[E] " + m->prompt + " (" + lower_case(g_items[it].name) + ") -- " + m->name;
}

// E at a site: an offering (one accepted item out of the bag, then the
// script's on_offering_placed) or a reading (on_tablet_read). True if the
// player was at one, whatever came of it.
bool interact_site() {
    const engine::progress::SiteMeaning* m = nullptr;
    const engine::progress::SiteInfo* si = site_in_reach(&m);
    if (!si) return false;
    if (g_guest && m->verb == engine::progress::SiteVerb::Read) { story_site(si->id, -1, ""); return true; }
    if (!g_progress_ok && !g_guest) {
        // Nothing would answer: the item stays in the bag.
        hud_say("Nothing here answers (game/scripts/progression.lua did not load)");
        return true;
    }
    if (m->verb == engine::progress::SiteVerb::Read) {
        g_progress.tablet_read(*si, g_me.id);
        return true;
    }
    const int it = offering_in_bag(*m);
    if (it < 0) {
        hud_say("The " + lower_case(m->name) + " wants a " + offering_names(*m));
        return true;
    }
    if (g_guest) { story_site(si->id, it, "You lay a " + lower_case(g_items[it].name) + " at the " + lower_case(m->name)); return true; }
    if (g_surv.inventory().remove(it, 1) != 1) return true;
    hud_say("You lay a " + lower_case(g_items[it].name) + " at the " + lower_case(m->name));
    g_progress.offering_placed(*si, g_items[it].id, g_me.id);
    return true;
}

// A FIRE under the crosshair (a fuelled piece, pieces.json `fuel`): its id
// and its row, or false. E there feeds it its fuel item, one at a time.
bool aim_fire(uint32_t& id, const engine::build::PieceDef** def) {
    if (!g_build_ok) return false;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    float dist = 0.0f;
    if (!g_structures.aim(eye, fwd, hand, kPickReach + 0.5f, id, dist)) return false;
    const engine::build::Placed* q = g_structures.find(id);
    if (!q || int(q->type) >= g_pieces.size()) return false;
    const engine::build::PieceDef& d = g_pieces[int(q->type)];
    if (!d.fuelled()) return false;
    if (def) *def = &d;
    return true;
}

// UNDER COVER (engine/build/cover.h): a roof and walls, or rock. One rule for
// the workbench and for a fire in the rain, remembered per piece.
const engine::build::Cover& cover_of(const engine::build::Placed& q) { return g_sim.cover_of(q); }

// What a piece still wants to be under cover, or "" when it is.
std::string cover_wants(const engine::build::Placed& q) { return sv::cover_wants(g_sim, g_pieces, q); }

// What a station still wants before it can be used, or "" when it is ready.
std::string station_wants(uint32_t id, const engine::build::PieceDef& d) {
    const engine::build::Placed* q = g_structures.find(id);
    return q && d.station.needs_cover ? cover_wants(*q) : std::string();
}

// Is this fire out in the rain?
bool fire_in_rain(const engine::build::Placed& q) {
    return !q.world && g_world.rain_falling() > engine::server::kRainMin && !cover_of(q).ok();
}

void build_lights_frame();
// THE FIRES THAT ARE BUILT: burning down, cooking, going out in the rain, sixty
// steps a second in the simulation; then their lights, which are this machine's.
engine::server::FixedStep g_fire_steps;
void fires_frame(float dt) {
    if (!g_build_ok) return;
    for (int n = g_guest || world_held() ? 0 : g_fire_steps.take(dt); n > 0; --n) g_sim.step_fires(float(engine::server::kStep));
    build_lights_frame();
}

// For the tests: a 4 x 4 m room of 2 m walls round `foot`, `sides` of its four
// (+x, -x, +z, -z in turn) and a flat ceiling if `roof`. The pieces' ids.
std::vector<uint32_t> test_shelter(const float foot[3], int sides, bool roof) {
    std::vector<uint32_t> ids;
    const int wall = g_pieces.find("wood_wall_2x2"), deck = g_pieces.find("wood_floor_2x2");
    if (wall < 0 || deck < 0) return ids;
    const float flat[4] = {0, 0, 0, 1}, turned[4] = {0, 0.70710678f, 0, 0.70710678f};
    for (int k = 0; k < sides; ++k)
        for (int h = -1; h <= 1; h += 2) {
            const float off = (k & 1) ? -2.0f : 2.0f;
            const float at[3] = {foot[0] + (k < 2 ? off : float(h)), foot[1], foot[2] + (k < 2 ? float(h) : off)};
            ids.push_back(g_structures.place(wall, at, k < 2 ? turned : flat, 0.0, true));
        }
    for (int k = 0; roof && k < 4; ++k) {
        const float at[3] = {foot[0] + ((k & 1) ? 1.0f : -1.0f), foot[1] + 2.0f, foot[2] + ((k & 2) ? 1.0f : -1.0f)};
        ids.push_back(g_structures.place(deck, at, flat, 0.0, false));
    }
    return ids;
}

void test_unshelter(std::vector<uint32_t>& ids) {
    for (uint32_t id : ids) g_structures.remove(id);
    ids.clear();
}

// What a fire says: how much is left and what E would do.
std::string fire_prompt(uint32_t id, const engine::build::PieceDef& d) {
    const float left = g_structures.fuel_left(id, g_world.game_time());
    const int item = g_items.find(d.fuel_item);
    const std::string fuel = lower_case(item >= 0 ? g_items[item].name : d.fuel_item);
    const engine::build::Placed* q = g_structures.find(id);
    const bool doused = q && q->doused, burning = left > 0.0f && !doused;
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s -- %s, %.1f of %d %s left", d.name.c_str(),
                  burning ? "burning" : (doused ? "put out by the rain" : "out"), double(left), d.fuel_max,
                  fuel.c_str());
    std::string s = buf;
    if (q && fire_in_rain(*q)) {
        if (!burning) return s + " -- it will not light in the rain without a roof and walls";
        s += ", the rain is putting it out";
    }
    if (doused) return "[E] Light it again   " + s;
    if (left > float(d.fuel_max) - 1.0f + 1e-4f) return s + " (full)";
    if (!g_surv_ok || item < 0 || g_surv.inventory().count_of(item) <= 0) return s + " -- you have no " + fuel;
    return "[E] Add " + fuel + "   " + s;
}

// A SPIT under the crosshair (a piece with a `cook` block, ADR-017
// decision 6): its id and row, or false.
bool aim_cook(uint32_t& id, const engine::build::PieceDef** def) {
    if (!g_build_ok) return false;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    float dist = 0.0f;
    if (!g_structures.aim(eye, fwd, hand, kPickReach + 0.5f, id, dist)) return false;
    const engine::build::Placed* q = g_structures.find(id);
    if (!q || int(q->type) >= g_pieces.size()) return false;
    const engine::build::PieceDef& d = g_pieces[int(q->type)];
    if (!d.cooks()) return false;
    if (def) *def = &d;
    return true;
}

// A STATION under the crosshair (a piece with a `station` block: the
// workbench, the tanning rack): its id and row, or false. E there USES it --
// the inventory opens on what is made at it (Survival::set_at_station).
bool aim_station(uint32_t& id, const engine::build::PieceDef** def) {
    if (!g_build_ok) return false;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    float dist = 0.0f;
    if (!g_structures.aim(eye, fwd, hand, kPickReach + 0.5f, id, dist)) return false;
    const engine::build::Placed* q = g_structures.find(id);
    if (!q || int(q->type) >= g_pieces.size()) return false;
    const engine::build::PieceDef& d = g_pieces[int(q->type)];
    if (d.station.name.empty()) return false;
    if (def) *def = &d;
    return true;
}

// The station being used: its piece's name for the panel's title, and the
// piece, so walking away from it leaves it (station_frame).
std::string& g_station_name = g_me.station_name;
uint32_t& g_station_piece = g_me.station_piece;

void leave_station(engine::player::Player& p) {
    if (g_surv_ok) p.surv.set_at_station("");
    p.station_name.clear();
    p.station_piece = 0;
}
void leave_station() { leave_station(g_me); }

// E on a station: use it, and open the inventory on its crafting.
void use_station(uint32_t id, const engine::build::PieceDef& d) {
    if (!g_surv_ok) return;
    const std::string wants = station_wants(id, d);
    if (!wants.empty()) { hud_say("The " + lower_case(d.name) + " " + wants); return; }
    g_surv.set_at_station(d.station.name);
    g_station_name = d.name;
    g_station_piece = id;
    if (g_ui.ready()) g_ui.run("inventory.open_station()");
}

// Leave the station once it is gone or the player has walked off it: the
// crafting panel is the station's, so it closes with it.
void station_frame() {
    if (!g_surv_ok) return;
    for (engine::player::Player* p : g_players) {
        if (p->surv.at_station().empty()) continue;
        const engine::build::Placed* q = g_build_ok ? g_structures.find(p->station_piece) : nullptr;
        const float dx = q ? q->pos[0] - p->feet[0] : 1e9f, dz = q ? q->pos[2] - p->feet[2] : 1e9f;
        // Or once its cover has come down round it.
        const std::string wants = q ? station_wants(q->id, g_pieces[int(q->type)]) : std::string();
        if (!wants.empty()) tell(*p, "The " + lower_case(p->station_name) + " " + wants);
        if (!q || !wants.empty() || !p->on_foot || dx * dx + dz * dz > kStationLeaveM * kStationLeaveM) {
            leave_station(*p);
            if (p == &g_me && g_ui.ready()) g_ui.run("inventory.close()");
        }
    }
}

// The first raw food in the bag that this spit cooks: its rule, or -1.
int cook_raw_in_bag(const engine::build::PieceDef& d) {
    if (!g_surv_ok) return -1;
    for (size_t r = 0; r < d.cook.size(); ++r) {
        const int item = g_items.find(d.cook[r].raw);
        if (item >= 0 && g_surv.inventory().count_of(item) > 0) return int(r);
    }
    return -1;
}

std::string item_name(const std::string& id) {
    const int i = g_items.find(id);
    return lower_case(i >= 0 ? g_items[i].name : id);
}

// What a spit says, and what E would do: take what is done first (a roast
// left on burns), else put on what is in the bag, else how it stands.
std::string cook_prompt(uint32_t id, const engine::build::PieceDef& d) {
    const engine::build::Placed* q = g_structures.find(id);
    if (!q) return "";
    int on = 0, ready = -1, burnt = 0;
    for (int k = 0; k < engine::build::Placed::kCookSlots; ++k) {
        const int st = g_structures.cook_stage(*q, k);
        if (st < 0) continue;
        ++on;
        if (st == 1 && ready < 0) ready = k;
        if (st == 2) ++burnt;
    }
    const bool lit = g_structures.cook_fire(*q);
    std::string state = d.name;
    if (on == 0) state += lit ? " -- over the fire, empty" : " -- no fire under it";
    else state += " -- " + std::to_string(on) + " on" + (lit ? "" : ", NO FIRE under it");
    if (ready >= 0) {
        const int r = q->cook_rule[ready];
        return "[E] Take " + item_name(d.cook[size_t(r)].cooked) + "   " + state;
    }
    if (burnt > 0) return "[E] Take burnt meat   " + state;
    const int rule = cook_raw_in_bag(d);
    if (rule >= 0 && on < d.cook_slots)
        return "[E] Put " + item_name(d.cook[size_t(rule)].raw) + " on   " + state;
    if (on >= d.cook_slots) return state + " (full)";
    if (on > 0) return state + ", cooking";
    return state + " -- you have nothing it cooks";
}

// E on a spit: take one thing that is done, else put one raw thing on.
// True if it did something (or said why not).
bool cook_use(uint32_t id, const engine::build::PieceDef& d) {
    const engine::build::Placed* q = g_structures.find(id);
    if (!q || g_link.waiting(g_me.id, sv::Ask::CookTake, id) || g_link.waiting(g_me.id, sv::Ask::CookPut, id)) return true;
    bool done = false;
    for (int k = 0; k < engine::build::Placed::kCookSlots; ++k) done = done || g_structures.cook_stage(*q, k) >= 1;
    if (done) {
        const std::array<float, 3> at = {{q->pos[0], q->pos[1], q->pos[2]}};
        ask(asking(sv::Ask::CookTake, id), [at](const sv::Answer& a) {
            if (!a.ok || a.gives.empty()) return;
            // No room: it goes down beside the spit rather than vanishing.
            const int left = pocket(g_me, a.gives, at.data());
            hud_say("+1 " + g_items[a.gives[0].item].name + (left > 0 ? " (inventory full: set down)" : ""));
        });
        return true;
    }
    const std::string spit = lower_case(d.name);
    const int rule = cook_raw_in_bag(d);
    if (rule < 0) { hud_say("You have nothing the " + spit + " cooks"); return true; }
    const std::string raw = d.cook[size_t(rule)].raw;
    sv::Request put = asking(sv::Ask::CookPut, id);
    put.item = g_items.find(raw);
    engine::player::Survival::Holding meat;
    if (!g_surv.hold(put.item, 1, meat)) return true;
    ask(put, [meat, raw, spit](const sv::Answer& a) {
        g_surv.settle(meat, a.ok);
        if (!a.ok) { hud_say("The " + spit + " is full"); return; }
        hud_say("You put " + item_name(raw) + " on the " + spit + (a.lit ? "" : " -- it needs a lit fire under it"));
    });
    return true;
}

void cook_spill_at(uint32_t id) { g_sim.spill(id); }

// ADR-017 decision 6: a spit's foods name items, and the tables load
// apart. "" when every one is known.
std::string piece_cook_unknown(const engine::build::PieceTable& t, const engine::player::ItemTable& items) { return sv::foods_unknown(t, items); }

void take_grave(uint32_t id);
bool aim_bed(uint32_t& id);
bool bed_is_mine(uint32_t id);
bool try_sleep(uint32_t bed);
std::string sleep_refusal(uint32_t bed);
std::string abed_prompt();
// Talking (ADR-022), defined with the creatures below.
bool talk_open();
void talk_next();
bool guide_can_listen();
void guide_listen_now();
bool aim_npc(uint32_t& id);
void talk_to(uint32_t id);
std::string npc_name(uint32_t id);

bool bare_handed();
// The slot each thing was last thrown from, by item id: its hotkey, which the
// next one takes over and which it comes back to (docs/adr-027).
std::unordered_map<std::string, int>& g_thrown_from = g_me.thrown_from;
// Puts one of this item into the hand, MOVED into the slot it was last thrown
// from if that is empty: equipped where it lay in the bag, the hotbar had
// nothing to mark and the hotkey was left empty. One lying in the bag proper
// goes before one with a hotkey of its own. False if there is none.
bool equip_from_bag(int item, engine::player::Player& p) {
    const int slots = engine::player::Inventory::kSlots, hotkeys = 8;
    int at = -1;
    for (int k = 0; k < slots && at < 0; ++k) {
        const int i = (k + hotkeys) % slots;
        const engine::player::Slot& s = p.surv.inventory().at(i);
        if (!s.empty() && s.item == item && !p.surv.broken(s.item, s.wear)) at = i;
    }
    if (at < 0) return false;
    const auto from = p.thrown_from.find(g_items[item].id);
    if (from != p.thrown_from.end() && from->second != at && p.surv.inventory().at(from->second).empty() &&
        p.surv.move_slot(at, from->second))
        at = from->second;
    if (p.surv.equipped() != at) p.surv.use_slot(at);
    return true;
}

// What E was refused: the host found it gone, or taken by somebody quicker. Alone it
// does not happen, what is aimed at being what is there.
void not_picked(const sv::Answer& a) {
    hud_say(a.why == sv::Why::NotThere || a.why == sv::Why::NotReady || a.why == sv::Why::NotYours ? "It is already gone" : "You could not pick that up");
}
// What E took off a plant, or of a log.
void picked_some(const sv::Answer& a) {
    if (!a.ok) { not_picked(a); return; }
    if (a.gives.empty()) return;
    const int left = pocket(g_me, a.gives);
    hud_say("+" + std::to_string(a.gives[0].count - left) + " " + g_items[a.gives[0].item].name + (left > 0 ? " (inventory full: the rest set down)" : ""));
    train_pickup();
}

// E: a bundle of wood under the crosshair, else a round of firewood, else
// a fire to feed, else the ripe forage plant there, else a glowing mushroom.
void pick_up() {
    // A conversation open: E is the next line, and nothing else.
    if (talk_open()) { talk_next(); return; }
    if (guide_can_listen()) { guide_listen_now(); return; }
    {
        uint32_t npc = 0;
        if (aim_npc(npc)) { talk_to(npc); return; }
    }
    // THE RAFT (ADR-023): aboard, E steps off; beside one, E boards it.
    if (raft_aboard()) { raft_leave(); return; }
    if (const uint32_t raft = aim_raft()) {
        const int whose = g_rafts.find(raft)->helm;
        if (whose == 0 || whose == g_me.id) { raft_take_helm(raft); return; }
        if (raft_climb(raft)) return;
    }
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    engine::Drops::Pick dp;
    if (g_world.drops().aim(eye, fwd, hand, kPickReach, 0.0f, dp)) {
        if (dp.grave) {
            if (g_surv_ok) take_grave(dp.id);
            return;
        }
        const int item = g_items.find(dp.item);
        if (item < 0) { hud_say("items.json does not list " + dp.item); return; }
        // g_surv_ok, not g_surv_run, as the forage and mushroom branches
        // below: a headless mode with the item table loaded can pick a
        // bundle up, which is what lets --fell drive THIS function rather
        // than stand in for it.
        const int room = g_surv_ok ? room_past_pulls(item) : 0;
        if (room <= 0) { hud_say("Your inventory is full"); return; }
        pull_drop(dp.id, room, engine::Drops::PullBy::Key);   // in the bag when it gets there (drops_pulls)
        return;
    }
    engine::TreeFelling::Pick wp;
    if (g_felling.aim_wood(hand, fwd, kPickReach, wp)) {
        const int item = g_items.find(g_felling.tuning().wood_item);
        if (item < 0) { hud_say("items.json does not list " + g_felling.tuning().wood_item); return; }
        if (g_surv_run && g_surv.inventory().room_for(item) <= 0) { hud_say("Your inventory is full"); return; }
        if (g_link.waiting(g_me.id, sv::Ask::TakeRound, wp.key)) return;
        ask(asking(sv::Ask::TakeRound, wp.key), picked_some);
        return;
    }
    {
        uint32_t spit = 0;
        const engine::build::PieceDef* sdef = nullptr;
        if (aim_cook(spit, &sdef) && cook_use(spit, *sdef)) return;
    }
    {
        uint32_t st = 0;
        const engine::build::PieceDef* stdef = nullptr;
        if (aim_station(st, &stdef)) {
            use_station(st, *stdef);
            return;
        }
    }
    {
        uint32_t bed = 0;
        if (aim_bed(bed) && g_surv_ok) {
            const engine::build::Placed* q = g_structures.find(bed);
            if (bed_is_mine(bed)) try_sleep(bed);   // says why when it cannot
            else if (q) {
                g_surv.set_bed(g_world.ground().field_id(), q->pos);
                hud_say("This bed is yours now: you will wake here");
            }
            return;
        }
    }
    uint32_t fire = 0;
    const engine::build::PieceDef* fdef = nullptr;
    if (aim_fire(fire, &fdef)) {
        if (g_link.waiting(g_me.id, sv::Ask::Fire, fire)) return;
        const std::string name = lower_case(fdef->name), fuel_id = fdef->fuel_item;
        const int item = g_items.find(fuel_id);
        // One piece of its fuel, spoken for: rain may have put it out with its own
        // wood still in it, and then none is wanted.
        engine::player::Survival::Holding log;
        sv::Request q = asking(sv::Ask::Fire, fire);
        q.count = g_surv_ok && g_surv.hold(item, 1, log) ? 1 : 0;
        ask(q, [=](const sv::Answer& a) {
            g_surv.settle(log, a.ok && a.result != sv::kFireRelit);
            if (a.why == sv::Why::Rain) hud_say("It will not light in the rain without a roof and walls");
            else if (a.why == sv::Why::NoFuel) hud_say("You have no " + lower_case(item >= 0 ? g_items[item].name : fuel_id) + " to add");
            else if (a.why == sv::Why::Full) hud_say("The " + name + " is full");
            else if (a.ok) hud_say(a.result == sv::kFireFed ? "-1 " + g_items[item].name + " (" + name + ")" : "The " + name + " catches again");
        });
        return;
    }
    engine::Forage::Hit fh;
    if (g_world.aim_forage(eye, fwd, hand, kPickReach, fh)) {
        const engine::Forage::Species& sp = g_world.forage().species(fh.species);
        const int item = g_items.find(sp.item);
        if (item < 0) { hud_say(sp.name + " gives " + sp.item + ", which items.json does not list"); return; }
        if (g_surv.inventory().room_for(item) <= 0) { hud_say("Your inventory is full"); return; }
        if (g_link.waiting(g_me.id, sv::Ask::PickPlant, fh.id)) return;
        ask(asking(sv::Ask::PickPlant, fh.id), picked_some);
        return;
    }
    // A site that means something (sites.json): after anything the
    // crosshair is on, since a site is the ground under the player.
    if (interact_site()) return;
    const int item = g_items.find(g_renderer.mushrooms().config().item);
    if (item >= 0 && g_surv.inventory().room_for(item) <= 0) { hud_say("Your inventory is full"); return; }
    if (g_renderer.pick_mushroom(eye, fwd, hand, kPickReach)) {
        if (item >= 0) {
            g_surv.give(item, 1);
            hud_say("+1 " + g_items[item].name);
            train_pickup();
        } else {
            hud_say("picked a glowing mushroom");
        }
    } else {
        hud_say("Nothing to pick up in reach");
    }
}

// Defined with the swing, below.
engine::player::ToolStats hand_tool();
bool bare_handed();

// What E would pick, for the HUD's prompt. Cheap when nothing is near:
// Forage::aim looks at the plants within reach before any ray is marched.
void update_prompt() {
    g_prompt.clear();
    if (!g_captured || g_paused) return;
    // Aboard a raft the prompt is the raft's: the sail, the way on her,
    // the wind and the hull.
    if (raft_aboard()) { g_prompt = raft_prompt(); return; }
    if (abed()) { g_prompt = abed_prompt(); return; }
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
    // Aiming a throw (docs/adr-027): the strength, and the two ways out of it.
    if (g_throw.aiming()) {
        g_prompt = "[click] throw   [wheel] strength " + std::to_string(int(g_throw.charge() * 100.0f + 0.5f)) +
                   "%   release [right] to cancel";
        return;
    }
    // The dialogue panel says how to go on; the prompt line stays quiet.
    if (talk_open()) return;
    if (guide_can_listen()) {
        g_prompt = "[E] Listen to Aetos Dios";
        return;
    }
    {
        uint32_t npc = 0;
        if (aim_npc(npc)) {
            g_prompt = "[E] Talk to " + npc_name(npc);
            return;
        }
    }
    {
        const std::string rp = raft_prompt();
        if (!rp.empty()) { g_prompt = rp; return; }
    }
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    engine::Drops::Pick dp;
    if (g_world.drops().aim(eye, fwd, hand, kPickReach, 0.0f, dp)) {
        if (dp.grave) {
            g_prompt = "[E] Take back your things   (" +
                       (dp.owner.empty() ? std::string("a grave") : dp.owner + "'s grave") + ", " +
                       std::to_string(dp.count) + " things)";
            return;
        }
        const int item = g_items.find(dp.item);
        g_prompt = dp.held   ? "[E] Pick up the " + (item >= 0 ? lower_case(g_items[item].name) : dp.item)
                 : dp.branch ? std::string("[E] Pick up a branch")
                             : "[E] Pick up " + std::to_string(dp.count) + " " +
                                   (item >= 0 ? lower_case(g_items[item].name) : dp.item);
        return;
    }
    engine::TreeFelling::Pick wp;
    if (g_felling.aim_wood(hand, fwd, kPickReach, wp)) {
        g_prompt = "[E] Pick up wood";
        return;
    }
    {
        uint32_t bed = 0;
        if (aim_bed(bed)) {
            if (!bed_is_mine(bed)) g_prompt = "[E] Make this your bed";
            else {
                std::string why = g_surv_ok ? sleep_refusal(bed) : std::string("You wake here");
                if (!why.empty()) why[0] = char(std::tolower(static_cast<unsigned char>(why[0])));
                g_prompt = why.empty() ? std::string("[E] Sleep until morning   (your bed)")
                                       : "Your bed -- " + why;
            }
            return;
        }
    }
    {
        uint32_t fire = 0;
        const engine::build::PieceDef* fdef = nullptr;
        if (aim_fire(fire, &fdef)) {
            g_prompt = fire_prompt(fire, *fdef);
            return;
        }
        uint32_t spit = 0;
        const engine::build::PieceDef* sdef = nullptr;
        if (aim_cook(spit, &sdef)) {
            g_prompt = cook_prompt(spit, *sdef);
            return;
        }
        uint32_t st = 0;
        const engine::build::PieceDef* stdef = nullptr;
        if (aim_station(st, &stdef)) {
            const std::string wants = station_wants(st, *stdef);
            g_prompt = wants.empty() ? "[E] Use the " + lower_case(stdef->name) : stdef->name + " -- " + wants;
            return;
        }
    }
    // A sapling says NOTHING: that it gives wood is found by hitting it.
    engine::Forage::Hit fh;
    if (g_world.aim_forage(eye, fwd, hand, kPickReach, fh)) {
        const engine::Forage::Species& sp = g_world.forage().species(fh.species);
        const int item = g_items.find(sp.item);
        g_prompt = "[E] Pick " + (sp.form == engine::Forage::Form::Branch  ? std::string("up a fallen branch")
                                  : sp.form == engine::Forage::Form::Stone ? std::string("up a stone")
                                                                           : lower_case(item >= 0 ? g_items[item].name : sp.name));
        return;
    }
    g_prompt = site_prompt();
}

// The sward under the feet, into a stealth input: the one place the window
// and the tests ask it, so a test asks what the game asks.
void stealth_grass(engine::player::StealthInput& in, const float feet[3]) {
    g_renderer.grass_at(feet[0], feet[2], feet[1], in.grass_m, in.grass_density);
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
        in.punched = g_ev_punched;
        in.dug = g_ev_dug;
        // A landing: the drop from the highest point since the feet left.
        const bool air = !in.grounded && !in.swimming && !in.wading;
        if (air) {
            if (!g_stealth_air || g_feet[1] > g_stealth_peak) g_stealth_peak = g_feet[1];
        } else if (g_stealth_air) {
            in.landed_m = (std::max)(0.0f, g_stealth_peak - g_feet[1]);
            // A step down is a footstep; a drop is a landing, harder the
            // further it was.
            if (in.landed_m > 0.4f) g_shows.landed(g_feet, in.landed_m);
        }
        g_stealth_air = air;
        const float chest[3] = {g_feet[0], g_feet[1] + 1.2f, g_feet[2]};
        in.lux = g_renderer.illuminance_at(chest);
        stealth_grass(in, g_feet);
        // A trained sneak (ADR-019): quieter and harder to see, crouched.
        in.sneak_db = action_effect(engine::player::Action::Sneak, engine::player::Effect::NoiseDb);
        in.sneak_vis = action_effect(engine::player::Action::Sneak, engine::player::Effect::VisibilityMult);
        in.wear_db = g_surv_ok ? g_surv.worn_noise() : 0.0f;
    }
    g_ev_jumped = g_ev_swung = g_ev_punched = g_ev_dug = false;
    g_stealth.update(dt, in);
}

// --- Creatures (engine/mobs, ADR-007) -----------------------------------------
// The table (game/data/creatures.json), the zones and their creatures, and an
// animator per drawn creature (presentation: not saved, made on first sight).
//
// THE SIMULATION (engine/server, docs/adr-036 phase 3) has the creatures and all
// they live by, and steps them sixty times a second whatever the frame rate; the
// windowless server runs the same one. These are names for what is in it.
engine::server::Simulation  g_sim;
sv::Host g_server;
sv::Link g_link;
sv::Story g_story;
sv::Feed g_feed;
engine::server::FixedStep   g_steps;         // how far it is stepped, against the frame
engine::TreeFelling&         g_felling = g_sim.felling;
engine::mobs::CreatureTable& g_creature_table = g_sim.table;
engine::mobs::Creatures&     g_creatures = g_sim.creatures;
bool& g_creatures_ok = g_sim.creatures_ok;
std::unordered_map<uint32_t, engine::CharacterAnimator> g_mob_anim;
// ADR-017 decision 5: four-legged bodies. Per kind its model (the renderer's
// index; 0 the player's pack, -1 not drawn), the CPU copy its animators
// point at, and its rig; per live quadruped its animator.
std::vector<int> g_kind_model;
std::vector<int> g_kind_groom;   // its strand hair (HairSystem's index), -1 none
std::vector<int> g_kind_pelt;    // ... and its pelt's
std::unordered_map<uint32_t, float> g_mob_move_u;   // --creature's pose 3: a move held for a still
engine::AnimLibrary g_man_lib;   // the clips on the male pack, when the player is not him
std::vector<std::unique_ptr<engine::CharacterModel> > g_kind_quad;   // a quadruped's, or a satyr's
std::vector<engine::QuadRig> g_kind_rig;
std::unordered_map<uint32_t, engine::QuadAnimator> g_mob_quad;
// What has been thrown, and what becomes of it (server/keep.h; thrown_step).
sv::Files world_files();
void night_goes();
sv::Thrown g_thrown = [] {
    sv::Thrown t;
    t.items = &g_items;
    t.world = &g_world;
    t.physics = &g_physics;
    t.sim = &g_sim;
    t.pose = [](uint32_t id) -> const engine::QuadAnimator* { const auto q = g_mob_quad.find(id); return q == g_mob_quad.end() ? nullptr : &q->second; };
    return t;
}();
// A BODY (docs/adr-018 decision 5): a RAGDOLL, posed from the animator's
// last frame and skinned rigidly from its parts (engine/character/
// ragdoll.h), for every kind -- the quadrupeds and the humanoids. It falls,
// comes to rest, lies there, then sinks and goes. A quadruped whose ragdoll
// could not be made plays the old roll-over clip instead (`anim`).
struct Corpse {
    engine::QuadAnimator anim;            // the fallback: rolled on its side
    float pos[3] = {0, 0, 0};
    float yaw = 0.0f, t = 0.0f;
    int model = -1;
    float saddle[3] = {1, 1, 1};          // the tint record (a quadruped's saddle, a humanoid's tint)
    int kind = -1;
    uint32_t rag = 0;                     // the physics ragdoll, 0 for none (or gone)
    const engine::RagdollDef* def = nullptr;
    std::vector<float> keep;              // per joint, P_p(death)^-1 S_j(death)
    std::vector<float> skin;              // the last frame's skin matrices
    float mass = 0.0f;
    float still_t = 0.0f;                 // under kCorpseStillSpeed this long
    float rest_t = -1.0f;                 // when it came to rest, -1 not yet
    float sink_t = -1.0f;                 // seconds into sinking, -1 not yet
    float rest_drop = 0.0f;               // how far it moved from where it died (a report)
    // At the moment it came to rest (the reports): its root part's place,
    // and the lowest any part's centre stood over the ground under it.
    float rest_root[3] = {0, 0, 0};
    float rest_low = 0.0f;
    float top_speed = 0.0f;               // the fastest part this frame
    int   top_part = -1;
    float centre[3] = {0, 0, 0};          // its root part now: where it presses the grass
    uint32_t id = 0;                      // the creature it was (its rolls)
    float fade = 0.0f;                    // Gore 0: the share of it already gone
    // ITS LOOT IS OWED UNTIL IT BURSTS, by the simulation (Simulation::die): this
    // is only whose, so that every way a body can leave says it is time.
    uint64_t serial = 0;
    bool told = false;                    // this machine's body of a creature of the host's (copy_deaths)
    bool said = false;                    // when it bursts has been said (Simulation::bursts)
};
// What the last burst did, and how many there have been (the reports).
struct BurstReport {
    int kind = -1;
    float mass = 0.0f, radius = 0.0f, centre[3] = {0, 0, 0};
    int chunks = 0, blood = 0, bits = 0, mist = 0, bodies_shoved = 0, drops_thrown = 0, splats = 0;
    float knock = 0.0f;
};
BurstReport g_last_burst;
float g_swell_peak = 1.0f;   // the most any torso has swollen (the reports)
int g_trample_gore = 0;      // discs of blood and chunks pressed into the grass this frame
int g_trample_gore_splats = 0;   // ... of which splats (each presses once, as it lands)
int g_trample_gore_trail = 0;    // ... of which chunks moving along the ground (their path)
uint64_t g_bursts = 0, g_corpse_fades = 0;
std::vector<Corpse> g_corpses;

// --- Aetos Dios, the eagle (ADR-022 phase 3): his body, built from
// game/data/guide.json's numbers at startup, and the guide bodies drawn this
// frame -- each an animator and where it is. Phase 4's visits fill the list;
// a still fills it with --guide-pose.
engine::BirdBody g_guide_body;
float g_guide_scale = 1.45f;
std::unique_ptr<engine::CharacterModel> g_guide_model;
engine::BirdRig g_guide_rig;
int g_guide_model_index = -1;
std::string g_guide_err;
struct GuideBody {
    engine::BirdAnimator anim;
    float pos[3] = {0, 0, 0};          // the feet's point
    float yaw = 0, pitch = 0, roll = 0;
};
std::vector<GuideBody> g_guide_bodies;
std::vector<engine::RagdollDef> g_kind_ragdef;   // per kind; a humanoid's is g_human_ragdef
engine::RagdollDef g_human_ragdef;
// The last blow each creature took, for the impulse that throws its body
// when it dies of it: where, which way, and when (wall_s()).
struct LastBlow { float point[3]; float dir[3]; double at; };
std::unordered_map<uint32_t, LastBlow> g_last_blow;
std::unordered_map<uint32_t, double> g_creature_hurt_at;   // id -> wall_s() it was last struck
// A still's creatures have no physics body to say how fast they go:
// --shot ... --creature's speed, by id.
std::unordered_map<uint32_t, float> g_anim_speed_override;
const float kCorpseLife = 12.0f, kCorpseSink = 2.0f;
// A ragdoll at rest: every part under kCorpseStillSpeed for kCorpseStillFor,
// or Jolt asleep, or kCorpseMaxFall seconds whatever it is doing. It then
// swells and bursts (creatures.json `gore`), or fades with the Gore slider
// at 0. At most kMaxRagdolls at once; a new death past that starts the
// oldest sinking.
const float kCorpseStillSpeed = 0.1f, kCorpseStillFor = 0.5f, kCorpseMaxFall = 10.0f;
const float kCorpseStiffen = 1.5f;   // seconds after death the joints stiffen (rigor)
const size_t kMaxRagdolls = 8;
// The killing blow's throw: the body's mass times this much speed, along
// the blow and up, at the part nearest where it landed.
const float kBlowThrow = 2.2f, kBlowLift = 0.9f;
engine::mobs::Locomotion&   g_loco = g_sim.loco;   // paths, bodies near the player, the mesh beyond
bool& g_mob_wander = g_sim.wander;           // the stand-in behaviour for kinds with no script
engine::mobs::Minds& g_minds = g_sim.minds;  // perception and the Lua behaviours
bool& g_minds_ok = g_sim.minds_ok;
engine::mobs::Combat& g_combat = g_sim.combat;   // blows: windups, what lands, what the axe hits
engine::player::Swing& g_swing = g_me.swing; // the player's own: it lands at the clip's impact
float g_hurt = 0.0f;                         // the screen's red, 1 at a blow, fading over kHurtFade
const float kHurtFade = 0.8f;                // seconds
uint32_t& g_killed = g_sim.tally.killed;     // creatures killed this session (the reports)

// --- Talking (docs/adr-022-guide-and-hermit.md, phase 1) -----------------------
// game/data/dialogue.json, and the one conversation open now. What is said is
// data; WHICH conversation and what comes of it are progression.lua's: E
// beside an npc raises on_npc_talk, the script calls dialogue.start, and only
// a conversation heard to its last line raises on_dialogue_done. Walking
// off (dialogue.json's leave_m from the speaker) abandons it, and raises
// nothing. Not saved: a conversation is a moment.
engine::progress::DialogueTable g_dialogue;
bool g_dialogue_ok = false;
std::string g_dialogue_err;
engine::player::Talk& g_talk = g_me.talk;
uint64_t g_talks_heard = 0, g_talks_abandoned = 0;   // this session, for the tests

bool talk_open() { return g_talk.open; }

// The line showing, copied into the journal so a missed one can be read again.
void talk_note_line(engine::player::Player& p) {
    const engine::progress::Conversation* c = g_dialogue.find(p.talk.id);
    if (!c || !g_surv_ok || p.talk.line >= int(c->lines.size())) return;
    p.surv.journal().add(g_clock.seconds(), engine::player::JournalCat::Dialogue,
                         c->speaker + ": " + c->lines[size_t(p.talk.line)], std::string(), false);
}

bool talk_start(int player, const std::string& id, uint32_t creature, const float at[3], std::string& why) {
    engine::player::Player* p = player_of(player);
    if (!p) { why = "no such player"; return false; }
    if (!g_dialogue_ok) { why = "dialogue.json did not load: " + g_dialogue_err; return false; }
    if (!g_dialogue.find(id)) { why = "dialogue.json has no conversation '" + id + "'"; return false; }
    Talk& t = p->talk;
    t = Talk();
    t.open = true;
    t.id = id;
    t.player = player;
    t.creature = creature;
    for (int k = 0; k < 3; ++k) t.at[k] = at[k];
    if (creature && g_creatures_ok)
        if (const engine::mobs::Mob* m = g_creatures.find_live(creature))
            for (int k = 0; k < 3; ++k) t.at[k] = m->pos[k];
    talk_note_line(*p);
    return true;
}

void guide_heard();
// Heard to the end, or left. Only a conversation HEARD tells the script.
void talk_close(engine::player::Player& p, bool heard) {
    if (!p.talk.open) return;
    const Talk t = p.talk;
    p.talk = Talk();
    if (g_guest && !t.guide) story_heard(t, heard);
    if (!heard) { ++g_talks_abandoned; return; }
    ++g_talks_heard;
    if (t.guide) guide_heard();
    if (g_progress_ok) g_progress.dialogue_done(t.id, t.player, t.creature, t.at);
}
void talk_close(bool heard) { talk_close(g_me, heard); }

// The next line, or the end of it.
void talk_next(engine::player::Player& p) {
    if (!p.talk.open) return;
    const engine::progress::Conversation* c = g_dialogue.find(p.talk.id);
    if (!c) { talk_close(p, false); return; }   // reloaded away under it
    if (p.talk.line + 1 >= int(c->lines.size())) { talk_close(p, true); return; }
    ++p.talk.line;
    talk_note_line(p);
}
void talk_next() { talk_next(g_me); }

// Walked away from, the speaker gone, or dead: over, and not heard.
void talk_frame() {
    for (engine::player::Player* p : g_players) {
        Talk& t = p->talk;
        if (!t.open) continue;
        if (t.creature) {
            const engine::mobs::Mob* m = g_creatures_ok ? g_creatures.find_live(t.creature) : nullptr;
            if (!m) { talk_close(*p, false); continue; }
            for (int k = 0; k < 3; ++k) t.at[k] = m->pos[k];
        }
        float at[3] = {p->feet[0], p->feet[1], p->feet[2]};
        if (p == &g_me) player_at(at);
        const float dx = at[0] - t.at[0], dz = at[2] - t.at[2], r = (std::max)(g_dialogue.leave_m(), t.leave);
        if (dx * dx + dz * dz > r * r || (g_surv_ok && p->surv.dead())) talk_close(*p, false);
    }
}

// The npc E would talk to: a creature whose row is `npc`, within talk_m of
// the player in plan and within 70 degrees of where they look, nearest first.
bool aim_npc(uint32_t& id) {
    if (!g_creatures_ok) return false;
    float me[3], fwd[3], right[3], up[3];
    player_at(me);
    g_camera.basis(fwd, right, up);
    const float fl = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
    const float r = g_dialogue_ok ? g_dialogue.talk_m() : 3.0f;
    float best = 1e30f;
    bool found = false;
    for (const engine::mobs::Mob& m : g_creatures.live()) {
        if (m.kind < 0 || size_t(m.kind) >= g_creature_table.kinds.size()) continue;
        if (!g_creature_table.kinds[size_t(m.kind)].npc) continue;
        const float dx = m.pos[0] - me[0], dz = m.pos[2] - me[2], d2 = dx * dx + dz * dz;
        if (d2 > r * r || d2 >= best) continue;
        if (std::fabs(m.pos[1] - me[1]) > 2.5f) continue;
        const float d = std::sqrt(d2);
        if (d > 0.5f && fl > 1e-4f && (dx * fwd[0] + dz * fwd[2]) / (d * fl) < 0.34f) continue;
        best = d2;
        id = m.id;
        found = true;
    }
    return found;
}

// The name this character has LEARNED for a kind (player state `name.<kind>`,
// which progression.lua sets when he gives it), or "".
std::string npc_known_as(const std::string& kind) {
    if (!g_surv_ok) return std::string();
    const engine::progress::WorldState::Value* v = g_surv.player_state(g_world.ground().field_id()).get("name." + kind);
    return v ? v->str : std::string();
}

std::string npc_name(uint32_t id) {
    const engine::mobs::Mob* m = g_creatures_ok ? g_creatures.find_live(id) : nullptr;
    if (!m) return std::string();
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m->kind)];
    const std::string known = npc_known_as(K.id);
    return known.empty() ? "the " + lower_case(K.name) : known;
}

// --- Aetos Dios's visits (ADR-022 phase 4, engine/guide/guide.h) -------------
// guide.json's visits and flight, the visits themselves, and the one body he
// is drawn as (g_guide_bodies, which publish_creatures draws).
engine::guide::GuideTable g_guide_table;
bool g_guide_ok = false;
std::string g_guide_table_err;
engine::guide::Guide g_guide;
engine::BirdAnimator g_guide_live;     // his animator while a visit is under way
bool g_guide_drawn = false;            // g_guide_bodies holds the visit's body

// E beside him, perched: his visit's conversation, spoken where he stands,
// and walking off it is judged from there (he lands up to land_max away,
// past dialogue.json's leave_m).
bool guide_listen() {
    if (!g_guide.can_listen(g_feet) || talk_open()) return false;
    std::string why;
    if (!talk_start(g_guide.player(), g_guide.conversation(), 0, g_guide.pos(), why)) {
        hud_say("Aetos Dios says nothing (" + why + ")");
        return true;
    }
    g_talk.guide = true;
    g_talk.leave = g_guide_table.flight().land_max + g_dialogue.leave_m();
    return true;
}

// E beside an npc: the script decides what is said (on_npc_talk).
void talk_to(uint32_t id) {
    const engine::mobs::Mob* m = g_creatures_ok ? g_creatures.find_live(id) : nullptr;
    if (!m) return;
    if (g_guest) { story_talk(id, m->serial); return; }
    if (!g_progress_ok) {
        hud_say("They have nothing to say (game/scripts/progression.lua did not load)");
        return;
    }
    const float at[3] = {m->pos[0], m->pos[1], m->pos[2]};
    g_progress.npc_talk(g_creature_table.kinds[size_t(m->kind)].id, id, g_me.id, at);
}

// --- The navmesh (engine/nav, ADR-007 decision 4) ------------------------------
// Tiles within kNavRadius of the player, built from the field on workers.
engine::nav::NavWorld& g_nav = g_sim.nav;
bool& g_nav_ok = g_sim.nav_ok;
using engine::server::kNavRadius;
std::vector<engine::nav::Obstacle> g_nav_extra;     // obstacles a test lays (--nav-report)

// Trunks and rocks as the navmesh and felling want them, off the models that are drawn.
void fill_prop_shapes() {
    engine::PropShapes& ps = g_sim.props;
    ps = engine::PropShapes();
    const engine::TreeRenderer& tr = g_renderer.trees();
    if (tr.ready()) {
        ps.variants = int(engine::kTreeVariants);
        for (size_t s = 0; s < g_world.ground().table().trees.species.size(); ++s) {
            ps.species.push_back({tr.look(uint32_t(s)).nominal_height, tr.look(uint32_t(s)).roots, tr.look(uint32_t(s)).hardness});
            for (uint32_t v = 0; v < engine::kTreeVariants; ++v)
                ps.trees.push_back(engine::tree_shape(tr.model(uint32_t(s), v)));
        }
    }
    const engine::RockRenderer& rr = g_renderer.rocks();
    for (size_t k = 0; k < g_world.ground().table().rocks.kinds.size(); ++k) ps.rock_family.push_back(rr.kind_family(int(k)));
    for (const engine::RockModel& m : rr.meshes().models) ps.rocks.push_back({m.height, m.radius});
    g_sim.props.rock_looks = g_renderer.rocks().looks();
}

void copy_builds_changed();
size_t build_world_changed() {
    static std::vector<float> boxes;
    g_structures.take_changed(boxes);
    const size_t n = boxes.size() / 6;
    for (size_t i = 0; i + 5 < boxes.size(); i += 6) {
        const float lo[3] = {boxes[i], boxes[i + 1], boxes[i + 2]};
        const float hi[3] = {boxes[i + 3], boxes[i + 4], boxes[i + 5]};
        if (!drawing_copy()) g_renderer.build_changed(lo, hi);
        if (g_nav_ok) g_nav.invalidate_box(lo, hi);
        if (g_guest) g_renderer.build_changed(lo, hi);
    }
    boxes.clear();
    copy_builds_changed();
    // AND THE GI TREE, ONCE. Every box the lighting casts against lives in
    // one BVH (engine/build/build_bvh.h) and a placement rebuilds the whole
    // of it -- so the rebuild belongs HERE, where the change list is
    // drained, rather than at the first query that happens to notice: a
    // load places ten thousand pieces and wants one rebuild, not ten
    // thousand, and the cost should land somewhere a profile can see it.
    if (n > 0) g_structures.rebuild_gi_bvh();
    return n;
}

void nav_invalidate_around(const float c[3], float r) {
    const float lo[3] = {c[0] - r, c[1] - r, c[2] - r}, hi[3] = {c[0] + r, c[1] + r, c[2] + r};
    g_nav.invalidate_box(lo, hi);
}

// A frame of the navmesh, round everybody.
void nav_frame() {
    if (!g_nav_ok || g_guest) return;
    std::vector<std::array<float, 2> > at(1, std::array<float, 2>{{g_walk ? g_feet[0] : g_camera.x, g_walk ? g_feet[2] : g_camera.z}});
    for (const engine::player::Player* p : g_players)
        if (p != &g_me && p->on_foot) at.push_back({{p->feet[0], p->feet[2]}});
    g_sim.stream_nav(at);
}

// The world as a creature finds it is the simulation's to say.
float biome_weight_at(float x, float z, int b) { return g_sim.biome_weight(x, z, b); }
float creature_slope(float x, float z) { return g_sim.slope(x, z); }
bool trees_within(float x, float z, float r) { return g_sim.trees_within(x, z, r); }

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

// The same of a player elsewhere, whose camera this machine has not got.
bool other_could_see(const engine::player::Player& p, const float head[3]) { return g_sim.could_see(p.feet, p.yaw, head); }
engine::mobs::SpawnEnv creature_env(const engine::Camera& cam, float aspect) {
    engine::mobs::SpawnEnv env;
    env.ground = [](float x, float z, float& y) { return g_sim.ground(x, z, y); };
    env.biome_weight = biome_weight_at;
    env.visible = [cam, aspect](const float feet[3], const float head[3]) {
        // Past this nobody makes out a creature appearing; and a friend's country,
        // kilometres off with no ground here to hide it, would all be "in view".
        if (std::hypot(head[0] - cam.x, head[2] - cam.z) < engine::server::kMakeOut && player_could_see(cam, aspect, feet, head)) return true;
        for (const engine::player::Player* p : g_players)
            if (p != &g_me && p->on_foot && other_could_see(*p, head)) return true;
        return false;
    };
    env.slope = creature_slope;
    env.trees_within = trees_within;
    env.build_within = [](float x, float z, float r) { return g_build_ok && g_sim.build_within(x, z, r); };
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
    // CROUCHED, they ease through it rather than tread it down: a narrower,
    // gentler push, so a player hiding in the grass (stealth.h's cover) is
    // not drawn standing in a clearing of their own making.
    if (g_walk) {
        const float x0 = g_have_last_feet ? g_last_feet[0] : g_feet[0];
        const float z0 = g_have_last_feet ? g_last_feet[1] : g_feet[2];
        tm.add(x0, z0, g_feet[0], g_feet[2], g_crouch ? kCrouchPushRadius : kPushRadius,
               g_crouch ? kCrouchPushStrength : kPushStrength);
    }

    // Other people, as themselves.
    {
        static std::map<int, std::pair<float, float> > last;
        std::map<int, std::pair<float, float> > now;
        for (const sv::Person& p : drawn_people()) {
            if (p.id == g_me.id) continue;
            const auto it = last.find(p.id);
            const bool on = it != last.end() && std::hypot(p.at[0] - it->second.first, p.at[2] - it->second.second) < 3.0f;
            tm.add(on ? it->second.first : p.at[0], on ? it->second.second : p.at[2], p.at[0], p.at[2], p.crouched ? kCrouchPushRadius : kPushRadius,
                   p.crouched ? kCrouchPushStrength : kPushStrength);
            now[p.id] = std::make_pair(p.at[0], p.at[2]);
        }
        last.swap(now);
    }

    // Creatures, nearest first, as far out as blades draw -- past that the
    // clump cards carry the ground and a trail is under a pixel. Their width
    // is the body capsule combat and the navmesh use, so a large one lays a
    // wider path than a small one without a number of its own.
    if (g_creatures_ok) {
        static std::unordered_map<uint32_t, std::pair<float, float> > last;
        std::unordered_map<uint32_t, std::pair<float, float> > now;
        const std::vector<engine::mobs::Mob>& live = drawn_mobs();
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
        drawn_felling().shapes(sh);
        for (const engine::TreeFelling::Shape& f : sh) {
            if (g_walk) {
                const float dx = f.a[0] - g_feet[0], dz = f.a[2] - g_feet[2];
                if (dx * dx + dz * dz > 70.0f * 70.0f) continue;
            }
            tm.add(f.a[0], f.a[2], f.b[0], f.b[2], f.r, engine::TrampleMap::kMaxLean);
        }
    }

    // Bodies lying in it (ADR-018), as a log lies: the grass under one is
    // flat while it is there. Before the loot, since a body is bigger.
    for (const Corpse& c : g_corpses) {
        if (c.sink_t > 0.0f) continue;
        if (g_walk) {
            const float dx = c.centre[0] - g_feet[0], dz = c.centre[2] - g_feet[2];
            if (dx * dx + dz * dz > 60.0f * 60.0f) continue;
        }
        tm.add(c.centre[0], c.centre[2], c.centre[0], c.centre[2], 0.9f, engine::TrampleMap::kMaxLean);
    }

    // Loot lying in the grass (ADR-018), nearest first and last in the
    // budget: a joint of meat is 15 cm tall in a meadow 60 cm deep and
    // vanished into it the moment it came to rest. Pressed like a log, so
    // the grass round one lies flat while it is there and stands again
    // once it is picked up -- found by the clearing it makes, as a forage
    // plant is. Wider than the drop itself, or the blades at its edge lean
    // over it.
    if (drawn_drops().ready()) {
        const std::vector<engine::Drops::Drop>& dl = drawn_drops().drops();
        const float* from = g_walk ? g_feet : nullptr;
        static std::vector<std::pair<float, size_t> > close_by;
        close_by.clear();
        for (size_t i = 0; i < dl.size(); ++i) {
            const engine::Drops::Drop& d = dl[i];
            if (d.going || d.gib || d.pulled || d.shape == engine::Drops::Shape::Bundle) continue;   // a heap of logs shows
            const bool grave = d.shape == engine::Drops::Shape::Grave;
            float d2 = 0.0f;
            if (from) {
                const float dx = d.pos[0] - from[0], dz = d.pos[2] - from[2];
                d2 = dx * dx + dz * dz;
                if (d2 > (grave ? 90.0f * 90.0f : 40.0f * 40.0f)) continue;
            }
            // A grave first, and from further off: it is everything the
            // player owned, and the clearing round it is how it is found.
            if (grave) d2 = -1.0f;
            close_by.push_back(std::make_pair(d2, i));
        }
        std::sort(close_by.begin(), close_by.end());
        for (size_t k = 0; k < close_by.size() && k < 16; ++k) {
            const engine::Drops::Drop& d = dl[close_by[k].second];
            // 0.7 m: the sward is 60 cm tall and a blade rooted just
            // outside a tighter disc leans its tip straight over the drop.
            const float r = d.shape == engine::Drops::Shape::Branch ? 0.3f
                          : d.shape == engine::Drops::Shape::Grave  ? 1.6f
                                                                    : 0.7f;
            // NOTHING IN THE AIR PRESSES IT: thrown, a thing leaves a mark where
            // physics has it on the ground, and a narrow trail where it slides.
            // Every one of these was pressing every frame of its flight, so a
            // throw mowed a path under its arc.
            if (d.flying) {
                if (d.grounded)
                    tm.add(d.prev[0], d.prev[2], d.pos[0], d.pos[2], (std::min)(r, 0.3f), engine::TrampleMap::kMaxLean);
                continue;
            }
            // Stuck in something: only if that is the ground, and there.
            if (d.stuck) {
                if (d.tip[1] < g_world.ground_below(d.tip[0], d.tip[2], d.tip[1] + 0.5f) + 0.2f)
                    tm.add(d.tip[0], d.tip[2], d.tip[0], d.tip[2], 0.3f, engine::TrampleMap::kMaxLean);
                continue;
            }
            tm.add(d.pos[0], d.pos[2], d.pos[0], d.pos[2], r, engine::TrampleMap::kMaxLean);
        }
    }

    // A BURST'S BLOOD AND CHUNKS (ADR-018), last of all: a splat lies on the
    // ground under 60 cm of sward and a chunk is 7-17 cm, so without this a
    // burst in a meadow showed nothing but the odd blade. Nearest first, a
    // disc wider than the thing by the reach of a blade leaning in over it,
    // and any disc another chosen one already holds is skipped -- the pool
    // under a body is a dozen splats on top of each other.
    // A SPLAT PRESSES ONCE, as it lands (`Splat::pressed`), and the map's slow
    // fade (18 s) stands the grass back up over the splat's own ~20 s life.
    // Re-pressed every frame it held the sward rigid under the blood for as
    // long as it lay there, and its stamps raced the chunks' for the same
    // texels after every fade pass. A CHUNK PAINTS ITS PATH: a swept capsule
    // from last frame's place to this one while it is moving AND touching
    // something (`free_t`), so it lays a trail as it tumbles and skids through
    // the sward, and nothing at all once it has come to rest or is in the air.
    // Pressed while it lay there, it held a patch rigid for its whole life.
    g_trample_gore = 0;
    g_trample_gore_splats = 0;
    g_trample_gore_trail = 0;
    // A blade leans in from this far outside what it would hide: the loot's
    // own 0.7 m disc is 0.55 m past a 0.3 m drop, and the tallest blades
    // are 1.2 m since every blade took its own height.
    const float kGoreGrassReach = 0.55f;
    {
        // splat: its index, or -1 for a chunk; (x0, z0) where a chunk was last
        // frame, so its stamp is the path between (a splat's is a point).
        struct Disc { float d2, x, z, r, s; int splat; float x0, z0; };
        static std::vector<Disc> cand;
        cand.clear();
        const float* from = g_walk ? g_feet : nullptr;
        auto near_enough = [&](float x, float z, float& d2) {
            d2 = 0.0f;
            if (!from) return true;
            const float dx = x - from[0], dz = z - from[2];
            d2 = dx * dx + dz * dz;
            return d2 <= 60.0f * 60.0f;
        };
        const std::vector<engine::Splats::Splat>& sl = g_renderer.splats().splats();
        for (size_t i = 0; i < sl.size(); ++i) {
            const engine::Splats::Splat& q = sl[i];
            if (q.pressed) continue;                       // once, as it lands
            if (q.n[1] < 0.5f) {                           // on a wall or a trunk: no grass to press
                g_renderer.splats().mark_pressed(i);
                continue;
            }
            float d2;
            if (!near_enough(q.pos[0], q.pos[2], d2)) continue;
            cand.push_back(Disc{d2, q.pos[0], q.pos[2], 0.5f * q.size + kGoreGrassReach, engine::TrampleMap::kMaxLean,
                                int(i), q.pos[0], q.pos[2]});
        }
        if (g_world.drops().ready())
            for (const engine::Drops::Drop& d : g_world.drops().drops()) {
                // Settled (no longer flying) or fading: lying still, so it
                // presses nothing. In the air: nothing under it to press.
                if (!d.gib || d.going || !d.flying) continue;
                if (!d.grounded) continue;
                const float mx = d.pos[0] - d.prev[0], mz = d.pos[2] - d.prev[2];
                if (mx * mx + mz * mz < 0.004f * 0.004f) continue;   // still: at rest on the ground
                float d2;
                if (!near_enough(d.pos[0], d.pos[2], d2)) continue;
                // Its own width and a little: the blades it actually ran
                // through, not the reach of one leaning over something lying.
                cand.push_back(Disc{d2, d.pos[0], d.pos[2], 0.5f * d.size + 0.2f, engine::TrampleMap::kMaxLean, -1,
                                    d.prev[0], d.prev[2]});
            }
        std::sort(cand.begin(), cand.end(), [](const Disc& a, const Disc& b) { return a.d2 < b.d2; });
        static std::vector<Disc> took;
        took.clear();
        for (const Disc& c : cand) {
            // Only a splat can be held, and only by another splat: a chunk's
            // stamp is a moving capsule, which neither sits inside a disc nor
            // is one to sit inside.
            bool held = false;
            if (c.splat >= 0)
                for (const Disc& t : took) {
                    if (t.splat < 0) continue;
                    const float dx = c.x - t.x, dz = c.z - t.z;
                    if (std::sqrt(dx * dx + dz * dz) + c.r <= t.r && c.s <= t.s) { held = true; break; }
                }
            if (held) {
                // Inside a disc pressed this frame: pressed by it.
                if (c.splat >= 0) g_renderer.splats().mark_pressed(size_t(c.splat));
                continue;
            }
            const size_t before = tm.stamp_count();
            tm.add(c.x0, c.z0, c.x, c.z, c.r, c.s);
            if (tm.stamp_count() == before) break;         // the map is full: the rest wait for a later frame
            took.push_back(c);
            ++g_trample_gore;
            if (c.splat >= 0) {
                g_renderer.splats().mark_pressed(size_t(c.splat));
                ++g_trample_gore_splats;
            } else {
                ++g_trample_gore_trail;
            }
        }
    }
}

// The nearest live creatures, posed and handed to the character renderer,
// and after them the bodies of quadrupeds that died a moment ago.
// --- The guide's world (ADR-022 phase 4): what Aetos Dios asks of the game ------

bool guide_can_listen() { return g_walk && !talk_open() && g_guide.can_listen(g_feet); }
void guide_listen_now() { guide_listen(); }

// The eagle's conversation was heard to its end: he leaves.
void guide_heard() { g_guide.heard(); }

// Something over the head: the edited ground above it (an overhang, a cave,
// a pit's roof) or a built piece within 40 m straight up.
bool guide_covered(const float feet[3]) {
    const float head[3] = {feet[0], feet[1] + 1.6f, feet[2]};
    const float top = g_world.ground_below(head[0], head[2], head[1] + 150.0f);
    if (top > head[1] + 0.3f) return true;
    if (g_build_ok) {
        const float up[3] = {0.0f, 1.0f, 0.0f};
        if (g_structures.gi_bvh().occluded(head, up, 40.0f)) return true;
    }
    return false;
}

// A creature that hunts the player, within 30 m, that has noticed them in
// the last few seconds: a fight is on.
bool guide_in_fight() {
    if (!g_creatures_ok || !g_walk) return false;
    for (const engine::mobs::Mob& m : g_creatures.live()) {
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m.kind)];
        if (!K.hunts.player || K.npc) continue;
        const float dx = m.pos[0] - g_feet[0], dz = m.pos[2] - g_feet[2];
        // What a creature has noticed is the host's to know: near is as good as noticed.
        if (g_guest && dx * dx + dz * dz < 20.0f * 20.0f) return true;
        if (dx * dx + dz * dz > 30.0f * 30.0f) continue;
        if (g_minds_ok && g_minds.unaware_s(m, g_me.id) < 5.0) return true;
    }
    return false;
}

// Why he cannot come now, or "" (for the tests and the log).
std::string guide_held_by() {
    if (company_scripted() && !g_script_eagle) return "a test's hand";
    if (!g_walk || !g_surv_ok || g_surv.dead()) return "not on foot";
    if (g_physics.medium() == engine::Medium::Swimming) return "swimming";
    if (guide_covered(g_feet)) return "under cover";
    if (guide_in_fight()) return "in a fight";
    return "";
}

// Somewhere to land near the player (decision 4): in their view, 4-8 m off,
// dry and above the sea, level, clear of trunks, rocks and pieces, with open
// air over it. Rings of candidates ahead of the camera first.
bool guide_landing_spot(const float feet[3], const float fwd[3], const engine::guide::Flight& f, float out[3]) {
    const float sea = g_world.ground().table().sea_level;
    const float base = std::atan2(fwd[0], fwd[2]);
    const float mid = 0.5f * (f.land_min + f.land_max);
    const float radii[5] = {mid, mid - 1.0f, mid + 1.0f, f.land_min + 0.3f, f.land_max - 0.3f};
    // Within 40 degrees of where they look: further round is the edge of a
    // 16:9 view or past it (the first stills had him in the corner).
    const float angles[7] = {0.0f, 0.2f, -0.2f, 0.4f, -0.4f, 0.6f, -0.6f};
    for (float a : angles)
        for (float r : radii) {
            const float x = feet[0] + std::sin(base + a) * r, z = feet[2] + std::cos(base + a) * r;
            const float gy = g_world.ground_below(x, z, feet[1] + 25.0f);
            if (std::fabs(gy - feet[1]) > 2.5f || gy < sea + 0.3f) continue;
            float lo = gy, hi = gy;
            for (int k = 0; k < 4; ++k) {
                const float h = g_world.ground_below(x + (k & 1 ? 0.6f : -0.6f), z + (k & 2 ? 0.6f : -0.6f), gy + 3.0f);
                lo = (std::min)(lo, h);
                hi = (std::max)(hi, h);
            }
            if (hi - lo > 0.45f) continue;
            if (trees_within(x, z, 2.2f)) continue;
            const float p[3] = {x, gy, z};
            if (guide_covered(p)) continue;
            // A rock or a log (a prop) where he would stand.
            {
                const float from[3] = {x, gy + 3.0f, z}, down[3] = {0.0f, -1.0f, 0.0f};
                int prop = 0;
                const float t = g_physics.probe_ray(from, down, 3.5f, prop);
                if (t >= 0.0f && prop) continue;
            }
            if (g_build_ok) {
                std::vector<uint32_t> close_by;
                const float c[3] = {x, gy + 0.8f, z};
                g_structures.gi_bvh().in_sphere(c, 1.2f, close_by);
                if (!close_by.empty()) continue;
            }
            out[0] = x;
            out[1] = gy;
            out[2] = z;
            return true;
        }
    return false;
}

engine::guide::World guide_world() {
    engine::guide::World w;
    w.player = [](float feet[3], float fwd[3]) {
        if (!g_walk || !g_surv_ok || g_surv.dead()) return false;
        for (int k = 0; k < 3; ++k) feet[k] = g_feet[k];
        float rt[3], up[3];
        g_camera.basis(fwd, rt, up);
        const float l = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
        if (l < 1e-4f) { fwd[0] = 0.0f; fwd[2] = 1.0f; }
        else { fwd[0] /= l; fwd[2] /= l; }
        fwd[1] = 0.0f;
        return true;
    };
    w.can_come = [] { return guide_held_by().empty(); };
    w.daylight = [] { return g_renderer.sky_frame().sun_elevation_deg > -1.0f; };
    w.ground = [](float x, float z, float from_y) { return g_world.ground_below(x, z, from_y); };
    w.landing_spot = [](const float feet[3], const float fwd[3], const engine::guide::Flight& f, float out[3]) {
        return guide_landing_spot(feet, fwd, f, out);
    };
    return w;
}

// A frame of the guide: the visit moves on, his body is posed, and a visit
// heard is told to the script.
void guide_frame(float dt) {
    if (!g_guide_ok) return;
    g_guide.update(dt, guide_world());
    for (const auto& d : g_guide.take_done())
        if (g_guest) story_visited(d.second);
        else if (g_progress_ok) g_progress.guide_done(d.second, d.first);
    if (!g_guide.visible() || !g_guide_model) {
        if (g_guide_drawn) g_guide_bodies.clear();
        g_guide_drawn = false;
        return;
    }
    if (!g_guide_drawn) {
        g_guide_live = engine::BirdAnimator();
        g_guide_live.bind(g_guide_model.get(), g_guide_rig);
        g_guide_live.set_scale(g_guide_scale);
        g_guide_live.set_flap_hz(g_guide_table.flight().flap_hz);
        g_guide_live.snap(g_guide.pose());
    }
    const bool speaking = talk_open() && g_talk.guide;
    g_guide_live.update(dt, g_guide.pose(), speaking);
    GuideBody gb;
    gb.anim = g_guide_live;
    for (int k = 0; k < 3; ++k) gb.pos[k] = g_guide.pos()[k];
    gb.yaw = g_guide.yaw();
    gb.pitch = g_guide.pitch();
    gb.roll = g_guide.roll();
    g_guide_bodies.clear();
    g_guide_bodies.push_back(gb);
    g_guide_drawn = true;
}

const float kCreatureMoveAfter = 0.75f;   // seconds from a blow landing to the end of its move

void body_flames();
// ARROWS IN A BODY (docs/adr-037): each fixed to the joint whose skin it went in at,
// so it moves with the creature, falls with its body and goes when that bursts.
struct BodyArrow {
    uint32_t who = 0;       // the creature's id, and its body's once it is dead
    uint64_t serial = 0;    // ids are given out again after a load, this is not
    int   item = -1, joint = 0;
    float local[12] = {};   // the arrow in that joint's skin matrix's frame
    float t = 0.0f, stays_s = 0.0f;
    uint32_t id = 0;        // the drop it was: the renderer's, for the motion vectors
};
std::vector<BodyArrow> g_body_arrows;
const size_t kMaxBodyArrows = 40;
const float kArrowFade = 1.0f;       // seconds, past stays_s

void mul34(const float a[12], const float b[12], float o[12]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            o[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + (c == 3 ? a[r * 4 + 3] : 0.0f);
}
// Where the skin of a live creature is along the flight that hit it, and that arrow
// fixed there. False if it has no posed body to be in.
bool body_arrow_in(uint32_t who, int item, const engine::Drops::Drop& d) {
    const engine::mobs::Mob* m = drawn_mob(who);
    if (!m) return false;
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m->kind)];
    std::vector<float> S;
    const engine::CharacterModel* M = nullptr;
    if (K.quadruped()) {
        const auto q = g_mob_quad.find(who);
        if (q == g_mob_quad.end()) return false;
        q->second.skin(m->pos, m->yaw, S);
        M = g_kind_quad[size_t(m->kind)].get();
    } else {
        const auto a = g_mob_anim.find(who);
        if (a == g_mob_anim.end()) return false;
        a->second.skin(m->pos, m->yaw, S);
        M = K.satyr() ? g_kind_quad[size_t(m->kind)].get() : &g_renderer.character().model();
    }
    if (!M || S.size() != M->joints.size() * 12 || M->vertices.empty()) return false;
    std::vector<float> P(M->vertices.size() * 3);
    for (size_t i = 0; i < M->vertices.size(); ++i) {
        const engine::CharacterVertex& v = M->vertices[i];
        for (int j = 0; j < 4; ++j) {
            if (!v.weights[j]) continue;
            const float* s = &S[size_t(v.joints[j]) * 12];
            const float w = float(v.weights[j]) / 255.0f;
            for (int r = 0; r < 3; ++r)
                P[i * 3 + size_t(r)] += w * (s[r * 4] * v.pos[0] + s[r * 4 + 1] * v.pos[1] + s[r * 4 + 2] * v.pos[2] + s[r * 4 + 3]);
        }
    }
    float dir[3];
    const float y[3] = {0.0f, 1.0f, 0.0f};
    engine::build::piece_dir(d.rot, y, dir);
    float o[3];
    for (int k = 0; k < 3; ++k) o[k] = d.tip0[k] - dir[k] * 0.5f;
    // The first skin on that line; or, past the edge of it (what it is struck by is
    // rounder than what is drawn), the skin nearest the line, and the arrow moved to it.
    float best = 8.0f, near2 = 1e9f;
    uint32_t at_v = 0;
    bool met = false;
    const size_t end = M->bald ? size_t(M->bald) : M->indices.size();
    for (size_t t = 0; t + 2 < end; t += 3) {
        const float* A = &P[size_t(M->indices[t]) * 3];
        const float* B = &P[size_t(M->indices[t + 1]) * 3];
        const float* C = &P[size_t(M->indices[t + 2]) * 3];
        float e1[3], e2[3], s[3];
        for (int k = 0; k < 3; ++k) { e1[k] = B[k] - A[k]; e2[k] = C[k] - A[k]; s[k] = o[k] - A[k]; }
        const float h[3] = {dir[1] * e2[2] - dir[2] * e2[1], dir[2] * e2[0] - dir[0] * e2[2], dir[0] * e2[1] - dir[1] * e2[0]};
        const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
        if (std::fabs(det) < 1e-12f) continue;
        const float u = (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]) / det;
        const float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
        const float w = (dir[0] * q[0] + dir[1] * q[1] + dir[2] * q[2]) / det;
        const float l = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det;
        if (u < 0.0f || w < 0.0f || u + w > 1.0f || l < 0.0f || l >= best) continue;
        best = l;
        met = true;
        at_v = M->indices[t + (u > w && u > 1.0f - u - w ? 1 : w > 1.0f - u - w ? 2 : 0)];
    }
    float p[3];
    if (met) {
        for (int k = 0; k < 3; ++k) p[k] = o[k] + dir[k] * best;
    } else {
        for (size_t t = 0; t < end; ++t) {
            const float* v = &P[size_t(M->indices[t]) * 3];
            const float r[3] = {v[0] - o[0], v[1] - o[1], v[2] - o[2]};
            const float l = r[0] * dir[0] + r[1] * dir[1] + r[2] * dir[2];
            const float d2 = r[0] * r[0] + r[1] * r[1] + r[2] * r[2] - l * l;
            if (d2 < near2) { near2 = d2; at_v = M->indices[t]; }
        }
        std::memcpy(p, &P[size_t(at_v) * 3], sizeof p);
    }
    const engine::CharacterVertex& v = M->vertices[at_v];
    int j = 0;
    for (int k = 1; k < 4; ++k) if (v.weights[k] > v.weights[j]) j = k;
    BodyArrow a;
    a.who = who;
    a.serial = m->serial;
    a.item = item;
    a.id = d.id;
    a.joint = int(v.joints[j]);
    a.stays_s = d.stays_s;
    float W[12];
    const float reach = g_world.drops().held_reach(d.item);
    for (int c = 0; c < 3; ++c) {
        const float e[3] = {c == 0 ? 1.0f : 0.0f, c == 1 ? 1.0f : 0.0f, c == 2 ? 1.0f : 0.0f};
        float w[3];
        engine::build::piece_dir(d.rot, e, w);
        for (int r = 0; r < 3; ++r) W[r * 4 + c] = w[r];
    }
    for (int r = 0; r < 3; ++r) W[r * 4 + 3] = p[r] + dir[r] * (0.13f - reach);     // its head and a little more in
    const float* s = &S[size_t(a.joint) * 12];
    const float c0 = s[5] * s[10] - s[6] * s[9], c1 = s[6] * s[8] - s[4] * s[10], c2 = s[4] * s[9] - s[5] * s[8];
    const float det = s[0] * c0 + s[1] * c1 + s[2] * c2;
    if (std::fabs(det) < 1e-12f) return false;
    float I[12] = {c0, s[2] * s[9] - s[1] * s[10], s[1] * s[6] - s[2] * s[5], 0, c1, s[0] * s[10] - s[2] * s[8], s[2] * s[4] - s[0] * s[6], 0,
                   c2, s[1] * s[8] - s[0] * s[9], s[0] * s[5] - s[1] * s[4], 0};
    for (float& x : I) x /= det;
    for (int r = 0; r < 3; ++r) I[r * 4 + 3] = -(I[r * 4] * s[3] + I[r * 4 + 1] * s[7] + I[r * 4 + 2] * s[11]);
    mul34(I, W, a.local);
    if (g_body_arrows.size() >= kMaxBodyArrows) g_body_arrows.erase(g_body_arrows.begin());
    g_body_arrows.push_back(a);
    return true;
}
// Those in one body, placed by the skin it is about to be drawn with.
struct ArrowDraw { float m[12]; int model; uint32_t id; float fade; };
std::vector<ArrowDraw> g_arrow_draws;
void body_arrows_place(uint32_t who, const std::vector<float>& skin, float fade) {
    for (const BodyArrow& a : g_body_arrows) {
        if (a.who != who || size_t(a.joint + 1) * 12 > skin.size() || size_t(a.item) >= g_thrown_models.size() || g_thrown_models[size_t(a.item)] < 0) continue;
        ArrowDraw w;
        mul34(&skin[size_t(a.joint) * 12], a.local, w.m);
        w.model = g_thrown_models[size_t(a.item)];
        w.id = a.id;
        w.fade = (std::max)(fade, (a.t - a.stays_s) / kArrowFade);
        g_arrow_draws.push_back(w);
    }
}
// Older by dt; gone when their time is up, or what they were in is.
void body_arrows_age(float dt) {
    for (size_t i = 0; i < g_body_arrows.size();) {
        BodyArrow& a = g_body_arrows[i];
        a.t += dt;
        bool there = a.t < a.stays_s + kArrowFade;
        const engine::mobs::Mob* m = there ? drawn_mob(a.who) : nullptr;
        if (m && m->serial != a.serial) there = false;
        if (there && !m) {
            there = false;
            for (const Corpse& c : g_corpses) there = there || c.id == a.who;
        }
        if (there) ++i;
        else g_body_arrows.erase(g_body_arrows.begin() + std::ptrdiff_t(i));
    }
}

// WHAT A CREATURE'S BODY IS DOING as it is drawn, out of whichever world that is.
struct BodyNow {
    float at[3] = {0, 0, 0}, yaw = 0.0f;
    engine::LocomotionInput in;            // its going, and no more
    float stagger = -1.0f;                 // 0..1 through one, under 0 in none
    bool  fore = false;
    bool  blow = false;                    // it is making one, `u` through it: -1 as it begins, 0 as it lands
    float u = 0.0f;
    uint64_t body = 0;                     // one body to the renderer for as long as this is the same
};
bool copy_body(const engine::mobs::Mob& m, BodyNow& b);
void copy_happened(std::vector<uint32_t>& staggered, std::vector<uint32_t>& flinched, std::vector<uint32_t>& began);
BodyNow body_now(const engine::mobs::Mob& m) {
    BodyNow b;
    b.in.grounded = true;
    if (copy_body(m, b)) return b;
    b.body = m.serial;
    g_sim.drawn(m, g_steps.between(), b.at, b.yaw);
    if (const engine::mobs::Locomotion::Body* lb = g_loco.body(m.id)) {
        b.in.speed = lb->speed;
        b.in.grounded = lb->grounded;
        b.in.swimming = lb->swimming;
        b.in.vertical = lb->vertical;
    }
    if (const engine::Poise* po = g_combat.poise(m.id)) {
        b.stagger = po->staggered() ? po->u() : -1.0f;
        b.fore = po->fore;
    }
    b.blow = g_combat.swing_u(m.id, kCreatureMoveAfter, b.u, float(g_steps.ahead()));
    return b;
}

// Everybody else's bodies, put at the head of those lists (with the clothes, below).
void publish_people(float dt, std::vector<float>& bones, std::vector<float>& tints, std::vector<int>& models, std::vector<uint64_t>& ids,
                    std::vector<engine::CharacterRenderer::Dress>& dress);
void publish_creatures(float dt, const float from[3]) {
    g_arrow_draws.clear();
    body_arrows_age(dt);
    engine::CharacterRenderer& cr = g_renderer.character();
    if (!g_creatures_ok || !cr.can_draw()) return;
    const std::vector<engine::mobs::Mob>& live = drawn_mobs();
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
    static std::vector<int> models;
    // One id a body, stable from frame to frame, so the renderer finds its
    // last pose for the motion vectors: a creature's serial, a ragdoll's
    // creature with the top bit set, the guide's own.
    static std::vector<uint64_t> ids;
    static std::vector<int> grooms, pelts;   // strand hair, by kind (docs/adr-029)
    static std::vector<int> held;            // what is in its hand, and the grip
    static std::vector<float> sockets;
    grooms.clear();
    pelts.clear();
    held.clear();
    sockets.clear();
    bones.clear();
    tints.clear();
    models.clear();
    ids.clear();
    std::unordered_map<uint32_t, bool> seen;
    // Other people first: they are never what there is no room for.
    static std::vector<engine::CharacterRenderer::Dress> dress;
    publish_people(dt, bones, tints, models, ids, dress);
    size_t drawn = models.size();
    grooms.assign(drawn, g_renderer.player_groom());
    for (size_t i = 0; i < n; ++i) {
        const engine::mobs::Mob& m = live[order[i]];
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m.kind)];
        const int mi = size_t(m.kind) < g_kind_model.size() ? g_kind_model[size_t(m.kind)] : -1;
        const BodyNow now = body_now(m);
        const float* at = now.at;
        const float yaw = now.yaw;
        engine::LocomotionInput in = now.in;
        in.dt = dt;
        {
            const auto so = g_anim_speed_override.find(m.id);
            if (so != g_anim_speed_override.end()) in.speed = so->second;
        }
        if (K.quadruped()) {
            // A FOUR-LEGGED BODY built from the row's numbers (ADR-017
            // decision 5), its own animator.
            if (mi <= 0 || !g_kind_quad[size_t(m.kind)]) continue;
            seen[m.id] = true;
            auto it = g_mob_quad.find(m.id);
            if (it == g_mob_quad.end()) {
                it = g_mob_quad.emplace(m.id, engine::QuadAnimator()).first;
                it->second.bind(g_kind_quad[size_t(m.kind)].get(), g_kind_rig[size_t(m.kind)]);
                it->second.set_scale(K.scale * g_creature_table.level(m.stars).scale);
                in.dt += float(m.id % 97u) * 0.031f;   // out of step with its neighbours
            }
            it->second.set_stagger(now.stagger, now.fore);
            it->second.update(in, m.anim);
            it->second.skin(at, yaw, one);
            // A quadruped's tint record is its SADDLE's colour (sRGB): its
            // other colours are in its vertices (character.hlsl).
            tints.insert(tints.end(), K.body.saddle_c, K.body.saddle_c + 3);
        } else {
            if (!cr.ready() || (K.satyr() && (mi <= 0 || !g_kind_quad[size_t(m.kind)]))) continue;
            seen[m.id] = true;
            auto it = g_mob_anim.find(m.id);
            if (it == g_mob_anim.end()) {
                it = g_mob_anim.emplace(m.id, engine::CharacterAnimator()).first;
                it->second.bind(K.satyr() ? g_kind_quad[size_t(m.kind)].get() : &cr.model(),
                                !g_anim.clips() ? nullptr : (K.satyr() && !g_man_lib.clips.empty() ? &g_man_lib : &g_anim_lib));
                // A creature walks in the same body, at its kind's own scale.
                // A starred one is drawn a little bigger (ADR-017 decision 1);
                // its physics capsule is still the size class's.
                it->second.set_scale(g_anim.scale() * K.scale * g_creature_table.level(m.stars).scale);
                it->second.set_tempo(K.tempo);
                in.dt += float(m.id % 97u) * 0.031f;
            }
            // What it holds, and the blow it is making with it: a move of
            // moves.json on the swing's own clock.
            const int item = K.holds.empty() ? -1 : g_items.find(K.holds);
            const int hm = item >= 0 && size_t(item) < g_held_models.size() ? g_held_models[size_t(item)] : -1;
            in.held = hm > 0;
            if (now.stagger >= 0.0f) {
                in.move = g_moves.find(g_items.tuning.poise.moves[now.fore ? 1 : 0]);
                in.move_u = now.stagger;
            } else if (!K.attack.move.empty()) {
                const auto still = g_mob_move_u.find(m.id);
                if (still != g_mob_move_u.end()) { in.move = g_moves.find(K.attack.move); in.move_u = still->second; }
                else if (now.blow) { in.move = g_moves.find(K.attack.move); in.move_u = now.u; }
            }
            it->second.update(in);
            it->second.skin(at, yaw, one);
            float socket[12];
            if (hm > 0 && it->second.held_matrix(at, yaw, socket)) {
                held.resize(drawn, -1);
                held.push_back(hm);
                sockets.resize(drawn * 12, 0.0f);
                sockets.insert(sockets.end(), socket, socket + 12);
            }
            tints.insert(tints.end(), K.tint, K.tint + 3);
        }
        body_arrows_place(m.id, one, 0.0f);
        bones.insert(bones.end(), one.begin(), one.end());
        models.push_back(K.quadruped() || K.satyr() ? mi : 0);
        ids.push_back(now.body);
        grooms.push_back(size_t(m.kind) < g_kind_groom.size() ? g_kind_groom[size_t(m.kind)] : -1);
        pelts.push_back(size_t(m.kind) < g_kind_pelt.size() ? g_kind_pelt[size_t(m.kind)] : -1);
        ++drawn;
    }
    // THE BODIES of quadrupeds killed a moment ago: rolled onto their side,
    // then sunk into the ground and gone (a kill's loot is already lying
    // beside them). Nothing else knows about them.
    // A RAGDOLL is skinned by corpses_frame and only read here; sinking,
    // its last pose goes down 0.6 m over kCorpseSink.
    static std::vector<float> fades;
    fades.assign(drawn, 0.0f);
    for (Corpse& k : g_corpses) {
        if (drawn >= size_t(engine::CharacterRenderer::kMaxBodies - 1)) break;
        fades.push_back(k.fade);
        if (!k.keep.empty()) {
            one = k.skin;
            const float down = k.sink_t > 0.0f ? 0.6f * (std::min)(1.0f, k.sink_t / kCorpseSink) : 0.0f;
            for (size_t j = 0; j * 12 < one.size(); ++j) one[j * 12 + 7] -= down;
        } else {
            engine::LocomotionInput in;
            in.dt = dt;
            k.anim.update(in, 0);
            float at[3] = {k.pos[0], k.pos[1], k.pos[2]};
            at[1] -= 0.6f * (std::max)(0.0f, (k.t - (kCorpseLife - kCorpseSink)) / kCorpseSink);
            k.anim.skin(at, k.yaw, one);
        }
        body_arrows_place(k.id, one, k.fade);
        bones.insert(bones.end(), one.begin(), one.end());
        tints.insert(tints.end(), k.saddle, k.saddle + 3);
        models.push_back(k.model);
        ids.push_back((uint64_t(1) << 63) | uint64_t(k.id));
        grooms.push_back(size_t(k.kind) < g_kind_groom.size() ? g_kind_groom[size_t(k.kind)] : -1);
        pelts.push_back(size_t(k.kind) < g_kind_pelt.size() ? g_kind_pelt[size_t(k.kind)] : -1);
        ++drawn;
    }
    // The guide's bodies (ADR-022): posed by whoever owns them, drawn here.
    // The tint record is the flight feathers' bars (character.hlsl).
    for (const GuideBody& gb : g_guide_bodies) {
        if (g_guide_model_index < 0 || drawn >= size_t(engine::CharacterRenderer::kMaxBodies - 1)) break;
        gb.anim.skin(gb.pos, gb.yaw, gb.pitch, gb.roll, one);
        bones.insert(bones.end(), one.begin(), one.end());
        tints.insert(tints.end(), g_guide_body.bar, g_guide_body.bar + 3);
        models.push_back(g_guide_model_index);
        ids.push_back((uint64_t(1) << 62) + ids.size());
        fades.push_back(0.0f);
        ++drawn;
    }
    // THINGS THROWN FROM THE HAND (docs/adr-027), flying or lying there: the
    // item's own held mesh on its body's pose, so it is lit, shadowed and
    // given motion vectors as it was in the hand.
    for (const engine::Drops::Drop& d : drawn_drops().drops()) {
        if (d.shape != engine::Drops::Shape::Held) continue;
        if (drawn >= size_t(engine::CharacterRenderer::kMaxBodies - 1)) break;
        const int it = g_items.find(d.item);
        const int mi = it >= 0 && size_t(it) < g_thrown_models.size() ? g_thrown_models[size_t(it)] : -1;
        const float dx = d.pos[0] - g_camera.x, dz = d.pos[2] - g_camera.z;
        if (mi < 0 || dx * dx + dz * dz > 120.0f * 120.0f) continue;
        float at[3], rot[4];
        drawn_drops().drawn(d, at, rot);
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col) {
                if (col == 3) { bones.push_back(at[row]); continue; }
                const float e[3] = {col == 0 ? 1.0f : 0.0f, col == 1 ? 1.0f : 0.0f, col == 2 ? 1.0f : 0.0f};
                float w[3];
                engine::build::piece_dir(rot, e, w);
                bones.push_back(w[row] * d.shrink);
            }
        tints.insert(tints.end(), 3, 1.0f);
        models.push_back(mi);
        ids.push_back((uint64_t(1) << 61) | uint64_t(d.id));
        fades.push_back(1.0f - d.fade);
        ++drawn;
    }
    for (const ArrowDraw& a : g_arrow_draws) {
        if (drawn >= size_t(engine::CharacterRenderer::kMaxBodies - 1)) break;
        bones.insert(bones.end(), a.m, a.m + 12);
        tints.insert(tints.end(), 3, 1.0f);
        models.push_back(a.model);
        ids.push_back((uint64_t(3) << 60) | uint64_t(a.id));
        fades.push_back((std::max)(0.0f, (std::min)(1.0f, a.fade)));
        ++drawn;
    }
    // A clip it was striking with is dropped by a stagger; a blow its poise held
    // is a flinch, over nothing it is doing.
    std::vector<uint32_t> staggered = g_combat.take_staggered(), flinched = g_combat.take_flinched(), began = g_combat.take_started();
    copy_happened(staggered, flinched, began);
    for (const uint32_t id : staggered) {
        const auto a = g_mob_anim.find(id);
        if (a != g_mob_anim.end()) a->second.set_action_time(-1.0f);
    }
    for (const uint32_t id : flinched) {
        const auto a = g_mob_anim.find(id);
        const engine::mobs::Mob* m = drawn_mob(id);
        if (a != g_mob_anim.end() && m && !body_now(*m).blow)
            a->second.trigger_action("Hit_Chest", 0.0f);
    }
    for (const uint32_t id : began) {
        const auto a = g_mob_anim.find(id);
        const engine::mobs::Mob* m = drawn_mob(id);
        if (a != g_mob_anim.end()) {
            // A slow body plays the clip's FIRST strike alone: at half time
            // the second it holds would be a whole swing that hits nothing.
            if (m && !g_creature_table.kinds[size_t(m->kind)].attack.move.empty() &&
                g_moves.find(g_creature_table.kinds[size_t(m->kind)].attack.move))
                continue;   // it makes a move of its own of it
            const bool slow = m && g_creature_table.kinds[size_t(m->kind)].tempo < 1.0f;
            a->second.trigger_action(nullptr, slow ? 0.78f : 0.0f);
        }
        const auto q = g_mob_quad.find(id);
        if (q != g_mob_quad.end()) {
            const engine::mobs::CreatureKind* K = m ? &g_creature_table.kinds[size_t(m->kind)] : nullptr;
            if (K) q->second.trigger_action(K->attack.windup_s, K->attack.leap_s);
        }
    }
    for (auto it = g_mob_anim.begin(); it != g_mob_anim.end();)
        it = seen.count(it->first) ? std::next(it) : g_mob_anim.erase(it);
    for (auto it = g_mob_quad.begin(); it != g_mob_quad.end();)
        it = seen.count(it->first) ? std::next(it) : g_mob_quad.erase(it);
    cr.set_creatures(bones, tints, models, drawn, &fades, &ids);
    grooms.resize(drawn, -1);
    cr.set_creature_grooms(grooms);
    pelts.resize(drawn, -1);
    cr.set_creature_pelts(pelts);
    held.resize(drawn, -1);
    cr.set_creature_held(held, sockets);
    cr.set_creature_dress(dress);
    body_flames();
}

// The eagle's body (ADR-022 phase 3), once: from guide.json's numbers, handed
// to the renderer beside the creatures' models.
void build_guide_model() {
    if (g_guide_model) return;   // a model is never taken back (the GPU may draw it)
    engine::CharacterRenderer& cr = g_renderer.character();
    g_guide_err.clear();
    engine::BirdBody b;
    float scale = 1.45f;
    if (!engine::load_bird_body("game/data/guide.json", b, scale, g_guide_err)) {
        if (g_guide_err.empty()) g_guide_err = "game/data/guide.json missing: the defaults";
    }
    g_guide_body = b;
    g_guide_scale = scale;
    g_guide_model.reset(new engine::CharacterModel());
    engine::build_bird(b, *g_guide_model, g_guide_rig);
    std::string err;
    g_guide_model_index = cr.can_draw() ? cr.add_model(*g_guide_model, err) : -1;
    if (FILE* sf = std::fopen("build/startup.txt", "a")) {
        std::fprintf(sf, "      the eagle: %zu joints, %zu vertices, %zu triangles, %.2f m span at x%.2f%s%s%s\n",
                     g_guide_model->joints.size(), g_guide_model->vertices.size(), g_guide_model->indices.size() / 3,
                     b.span * scale, scale, g_guide_model_index < 0 ? " -- NOT drawn: " : "",
                     g_guide_model_index < 0 ? err.c_str() : "", g_guide_err.empty() ? "" : (" (" + g_guide_err + ")").c_str());
        std::fclose(sf);
    }
}

// STRAND HAIR for the kinds whose row asks for it (docs/adr-029), grown on the
// body built for it, or on the player's pack.
void grow_kind_grooms() {
    const engine::CharacterRenderer& cr = g_renderer.character();
    const size_t nk = g_creature_table.kinds.size();
    g_kind_groom.assign(nk, -1);
    g_kind_pelt.assign(nk, -1);
    for (size_t k = 0; k < nk; ++k) {
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[k];
        const std::string worn = K.hair + (K.pelt.empty() ? "" : (K.hair.empty() ? "" : " and ") + K.pelt);
        if (worn.empty()) continue;
        const engine::CharacterModel* m = K.quadruped() || K.satyr() ? g_kind_quad[k].get() : (cr.ready() ? &cr.model() : nullptr);
        if (m && !K.hair.empty()) g_kind_groom[k] = g_renderer.hair_groom(K.hair, *m);
        if (m && !K.pelt.empty()) g_kind_pelt[k] = g_renderer.hair_groom(K.pelt, *m);
        if (FILE* sf = std::fopen("build/startup.txt", "a")) {
            std::fprintf(sf, "           %s: strand hair %s%s\n", K.id.c_str(), worn.c_str(),
                         (!K.hair.empty() && g_kind_groom[k] < 0) || (!K.pelt.empty() && g_kind_pelt[k] < 0) ? " NOT grown" : "");
            std::fclose(sf);
        }
    }
}

// Each kind's body (ADR-017 decision 5): a quadruped's model is BUILT from
// its row and handed to the renderer, which keeps every model it is given
// (the GPU may still be drawing an old one), so a reload only adds.
// Model 0 is the player's pack, for every "player" kind.
void build_creature_models() {
    g_mob_quad.clear();
    const size_t nk = g_creature_table.kinds.size();
    g_kind_model.assign(nk, 0);
    g_renderer.hair_forget_bodies();
    g_kind_quad.clear();
    g_kind_quad.resize(nk);
    g_kind_rig.assign(nk, engine::QuadRig());
    g_kind_ragdef.assign(nk, engine::RagdollDef());
    // Bodies owing loot pay it first: the defs are about to be rebuilt, and
    // the kinds with them, so it cannot wait for a burst.
    corpses_pay_all();
    for (Corpse& c : g_corpses) if (c.rag) g_physics.remove_ragdoll(c.rag);
    g_corpses.clear();        // their defs are about to be rebuilt
    engine::CharacterRenderer& cr = g_renderer.character();
    for (size_t k = 0; k < nk; ++k) {
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[k];
        if (!K.quadruped() && !K.satyr()) continue;
        g_kind_model[k] = -1;
        std::unique_ptr<engine::CharacterModel> m(new engine::CharacterModel());
        std::string err;
        bool built = true;
        if (K.satyr()) {
            built = cr.man() && engine::build_satyr(K.satyr_body, *cr.man(), *m, err);
            if (!cr.man()) err = "no male character pack to build it from";
            // The shade under its curls and beard, before it goes to the GPU.
            const int hd = g_renderer.hair_table().find(K.hair);
            if (built && hd >= 0) {
                std::vector<uint8_t> cover;
                engine::hair::scalp_cover(g_renderer.hair_table().grooms[size_t(hd)], *m, cover);
                for (size_t i = 0; i < cover.size(); ++i)
                    if ((m->vertices[i].material & 0x80000000u) == 0u) m->vertices[i].material |= uint32_t(cover[i]) << 16;
            }
        } else {
            engine::build_quadruped(K.body, *m, g_kind_rig[k]);
        }
        const int mi = built && cr.can_draw() ? cr.add_model(*m, err) : -1;
        if (FILE* sf = std::fopen("build/startup.txt", "a")) {
            std::fprintf(sf, "           %s: a %s of %zu joints, %zu vertices, %zu triangles, %.2f m tall%s%s\n",
                         K.id.c_str(), K.model.c_str(), m->joints.size(), m->vertices.size(), m->indices.size() / 3, m->height,
                         mi < 0 ? " -- NOT drawn: " : "", mi < 0 ? err.c_str() : "");
            std::fclose(sf);
        }
        g_kind_model[k] = mi;
        // ... and the ragdoll its body becomes (ADR-018 decision 5).
        if (K.satyr()) { if (built) engine::ragdoll_def_humanoid(*m, g_kind_ragdef[k]); }
        else engine::ragdoll_def_quadruped(*m, g_kind_rig[k], K.body, g_kind_ragdef[k]);
        g_kind_quad[k] = std::move(m);
    }
    grow_kind_grooms();
    // The humanoids share the player's pack, and so one ragdoll.
    if (cr.ready()) engine::ragdoll_def_humanoid(cr.model(), g_human_ragdef);
    // How many chunks may lie about at once (ADR-018 decision 6).
    g_world.drops().set_max_gibs(g_creature_table.gore.max_chunks);
}

// The player as creatures perceive them (none while flying), and the ray
// their sight is blocked by.
engine::mobs::Minds::Player minds_player(const engine::player::Player& w = g_me) {
    engine::mobs::Minds::Player p;
    p.id = w.id;
    p.present = w.on_foot;
    for (int k = 0; k < 3; ++k) p.feet[k] = w.feet[k];
    p.level_db = w.stealth.level_db();
    p.visibility = w.stealth.visibility();
    p.lux = w.stealth.lux();
    p.cover = w.stealth.cover();
    p.cover_rule = w.stealth.tuning().grass_rule;
    return p;
}
std::vector<engine::mobs::Minds::Player> minds_players() {
    std::vector<engine::mobs::Minds::Player> out;
    for (const engine::player::Player* p : g_players) out.push_back(minds_player(*p));
    return out;
}

bool minds_clear(const float a[3], const float b[3]) { return g_sim.clear(a, b); }

// The tool in hand, for what a swing does to a creature. Empty hands, or a
// tool with no `tool` block, do nothing: damage 0.
engine::player::ToolStats hand_tool() {
    engine::player::ToolStats t;
    t.damage = 0.0f;
    if (!g_surv_run) return t;
    // EMPTY HANDS ARE A TOOL: the fist (items.json player.fist).
    const int slot = g_surv.equipped();
    if (!engine::player::Inventory::valid(slot)) return g_surv.tuning().fist;
    const engine::player::Slot& sl = g_surv.inventory().at(slot);
    if (sl.empty() || !g_items.valid(sl.item)) return g_surv.tuning().fist;
    t = g_items[sl.item].tool;
    // A worn tool bites less, whatever it is swung at (docs/adr-034).
    const float k = g_items.wear.strength(g_surv.condition(sl.item, sl.wear));
    t.damage *= k;
    if (t.creature_damage > 0.0f) t.creature_damage *= k;
    return t;
}

// For a test: put `id` in the bag if it is not there and take it in hand,
// as 1-8 would. A new game starts with nothing (items.json "start"), so a
// test that swings an axe has to have one. True if it is in hand.
bool equip_item(const char* id) {
    if (!g_surv_ok) return false;
    const int it = g_items.find(id);
    if (it < 0) return false;
    if (g_surv.inventory().count_of(it) == 0) g_surv.give(it, 1);
    for (int k = 0; k < engine::player::Inventory::kSlots; ++k) {
        const engine::player::Slot& sl = g_surv.inventory().at(k);
        if (sl.empty() || sl.item != it) continue;
        if (g_surv.equipped() != k) g_surv.use_slot(k);
        return g_surv.equipped() == k;
    }
    return false;
}

// Empty hands: a swing is a punch.
bool bare_handed() { return g_surv_ok && g_surv.hand() == engine::player::ToolUse::None; }

// Something in the right hand, to be drawn there and gripped (ADR-025).
bool throw_hand_empty();
int held_item_now() {
    if (g_held_force_item >= 0) return g_held_force_item;
    if (abed()) return -1;
    if (throw_hand_empty()) return -1;      // it has just left the hand: the next is not in it yet
    if (!g_surv_ok || g_surv.hand() == engine::player::ToolUse::None) return -1;
    const int slot = g_surv.equipped();
    if (slot < 0) return -1;
    const engine::player::Slot& sl = g_surv.inventory().at(slot);
    // A bow is in the LEFT hand (place_bow); the right has the arrow on its string.
    if (!sl.empty() && g_items[sl.item].bow.has) return g_archer.on ? g_items.find(g_items[sl.item].bow.ammo) : -1;
    return sl.empty() ? -1 : sl.item;
}
bool held_in_hand() { return held_item_now() >= 0; }
const char* held_hold_anim(float& weight) {
    const int it = held_item_now();
    if (it < 0 || it >= g_items.size() || g_items[it].held.hold_anim.empty()) return nullptr;
    weight = g_items[it].held.hold_weight;
    return g_items[it].held.hold_anim.c_str();
}

// What can be thrown (an item's `throw`): its held mesh about its own middle,
// as a body for physics and as a one-joint model for the renderer. The body
// is made whatever the renderer can draw.
void build_thrown_models() {
    g_thrown_models.assign(size_t(g_items.size()), -1);
    g_thrown_mid.assign(size_t(g_items.size()) * 3, 0.0f);
    sv::held_bodies(g_items, g_world.drops(), [](int i, engine::CharacterModel& m, const float mid[3]) {
        for (int k = 0; k < 3; ++k) g_thrown_mid[size_t(i) * 3 + size_t(k)] = mid[k];
        if (!g_renderer.character().can_draw()) return;
        std::string err;
        g_thrown_models[size_t(i)] = g_renderer.character().add_model(m, err);
    });
}

// Every item's `held` block made into a mesh (ADR-025 phase 2). A model is
// never taken away (the GPU may be drawing it), so an F12 reload adds a new
// set; reloads are rare and a set is a few hundred kilobytes.
void build_held_models() {
    build_thrown_models();
    g_held_models.assign(g_items.size(), -1);
    g_held_flame.assign(size_t(g_items.size()) * 4, 0.0f);
    for (int i = 0; i < g_items.size(); ++i) {
        const engine::player::HeldShape& h = g_items[i].held;
        if (!h.has || h.head != engine::player::kHeadTorch) continue;
        engine::held_flame_point(h, &g_held_flame[size_t(i) * 4]);
        g_held_flame[size_t(i) * 4 + 3] = 1.0f;
    }
    if (!g_anim.grip_report().ok || !g_renderer.character().can_draw()) return;
    int built = 0;
    std::string errs;
    for (size_t i = 0; i < g_items.size(); ++i) {
        const engine::player::HeldShape& h = g_items[int(i)].held;
        const engine::player::ShieldShape& sh = g_items[int(i)].wear.shield;
        const engine::player::BowStats& bw = g_items[int(i)].bow;
        if (!h.has && !sh.has && !bw.has) continue;
        engine::CharacterModel m;
        if (sh.has) engine::build_shield(sh, m);
        else if (bw.has) engine::build_bow(bw, m);
        else engine::build_held(h, m);
        std::string err;
        g_held_models[i] = g_renderer.character().add_model(m, err);
        if (g_held_models[i] >= 0) ++built;
        else errs += " " + g_items[int(i)].id + ": " + err;
    }
    if (FILE* sf = std::fopen("build/startup.txt", "a")) {
        std::fprintf(sf, "          held items -- %d meshes built from items.json%s%s\n", built,
                     errs.empty() ? "" : "; FAILED:", errs.c_str());
        std::fclose(sf);
    }
}

// WHAT THE PLAYER WEARS, DRAWN (engine/character/garment.h): every item with a
// `garment` made for this body, and an OUTFIT for each combination worn -- the
// body, and each garment, with what lies over them left out. An outfit is made
// when it is first put on and kept. Models are never taken away, so an F12 reload
// adds new ones.
std::vector<engine::Garment> g_garments;          // by item; no triangles for one not drawn
struct Outfit { int body = -1, hair = -1; std::vector<int> meshes; engine::HairHat hat; bool hatted = false; float sole = 0.0f; };
typedef std::array<int, engine::player::kWearSlots> Worn;
std::map<Worn, Outfit> g_outfits;                 // by the items shown, by part
std::vector<int> g_wear_give;                     // --wear a,b,c: in the bag and put on, as a player would

void build_garments() {
    g_garments.assign(size_t(g_items.size()), engine::Garment());
    g_outfits.clear();
    if (!g_renderer.character().ready()) return;
    std::vector<int> made;
    for (int i = 0; i < g_items.size(); ++i) if (g_items[i].wear.look.has) made.push_back(i);
    std::vector<std::string> errs(made.size());
    std::vector<std::thread> workers;
    for (size_t k = 0; k < made.size(); ++k)
        workers.emplace_back([&, k] {
            const engine::GarmentShape& s = g_items[made[k]].wear.look;
            engine::Garment& g = g_garments[size_t(made[k])];
            if (!engine::build_garment(s, g_renderer.character().model(), s.wool ? g_renderer.wool_row() : g_renderer.leather_row(), g, errs[k]))
                g = engine::Garment();
        });
    for (std::thread& w : workers) w.join();
    if (FILE* sf = std::fopen("build/startup.txt", "a")) {
        for (size_t k = 0; k < made.size(); ++k)
            std::fprintf(sf, "          garment %s -- %s\n", g_items[made[k]].id.c_str(),
                         errs[k].empty() ? g_garments[size_t(made[k])].note.c_str() : ("NOT made: " + errs[k]).c_str());
        std::fclose(sf);
    }
}

// Inside to outside: trousers under the tunic and over foot wraps, but INTO boots;
// the tunic under the hood.
const Outfit& outfit_of(const Worn& worn) {
    const auto at = g_outfits.find(worn);
    if (at != g_outfits.end()) return at->second;
    Outfit& o = g_outfits[worn];
    engine::CharacterRenderer& cr = g_renderer.character();
    std::vector<const engine::Garment*> on;
    using namespace engine::player;
    const int feet = worn[kWearFeet];
    const bool boots = g_items.valid(feet) && g_items[feet].wear.look.cut == engine::GarmentCut::Boots;
    for (int it : {boots ? -1 : feet, worn[kWearLegs], boots ? feet : -1, worn[kWearChest], worn[kWearHead]})
        if (it >= 0 && size_t(it) < g_garments.size() && !g_garments[size_t(it)].mesh.indices.empty()) on.push_back(&g_garments[size_t(it)]);
    if (on.empty()) return o;
    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    std::vector<uint8_t> hide(on[0]->hide.size(), 0);
    std::vector<const engine::CharacterModel*> lies_on;
    for (size_t k = 0; k < on.size(); ++k) {
        for (size_t t = 0; t < hide.size(); ++t) hide[t] |= on[k]->hide[t];
        engine::CharacterModel m = on[k]->mesh;
        std::vector<uint8_t> under(m.vertices.size(), 0);
        for (size_t j = k + 1; j < on.size(); ++j)
            for (size_t v = 0; v < under.size(); ++v) if (!under[v]) under[v] = on[j]->covers(m.vertices[v].pos, 0.012f);
        for (size_t j = k + 1; j < on.size(); ++j)
            if (on[j]->tuck) for (engine::CharacterVertex& v : m.vertices) on[j]->tuck(v.pos);
        std::vector<uint32_t> ix;
        for (size_t t = 0; t + 2 < m.indices.size(); t += 3)
            if (!(under[m.indices[t]] && under[m.indices[t + 1]] && under[m.indices[t + 2]])) ix.insert(ix.end(), m.indices.begin() + std::ptrdiff_t(t), m.indices.begin() + std::ptrdiff_t(t + 3));
        m.indices.swap(ix);
        const int mesh = cr.add_model(m, err);
        if (mesh >= 0) o.meshes.push_back(mesh);
        const bool hat = on[k]->hat.gap[3] != 0.0f;
        o.sole = (std::max)(o.sole, on[k]->sole);
        if (hat) { o.hat = on[k]->hat; o.hatted = true; }
        // Hair goes under a hat, not over it, and cannot reach a pair of trousers.
        else if (on[k]->mesh.vertices[0].pos[1] > 0.6f) lies_on.push_back(&on[k]->mesh);
    }
    o.body = cr.dressed_body(hide, err);
    if (o.body < 0) o.meshes.clear();
    if (!lies_on.empty()) o.hair = g_renderer.hair_surface_over(lies_on, err);
    if (FILE* sf = std::fopen("build/startup.txt", "a")) {
        std::fprintf(sf, "          outfit of %zu -- %zu meshes, body %d, hair %d, %.0f ms %s\n", on.size(), o.meshes.size(), o.body, o.hair,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), err.c_str());
        std::fclose(sf);
    }
    return o;
}

void dress_player() {
    Worn worn;
    worn.fill(-1);
    if (g_surv_ok) {
        for (int give : g_wear_give) {
            const int part = g_items[give].wear.slot;
            if (g_surv.worn(part) >= 0 || g_surv.give(give, 1) != 0) continue;
            for (int k = 0; engine::player::Inventory::valid(k) && g_surv.worn(part) < 0; ++k)
                if (g_surv.inventory().at(k).item == give) g_surv.use_slot(k);
        }
        for (int k = 0; k < engine::player::kWearSlots; ++k) worn[size_t(k)] = g_surv.shown(k);   // what it SHOWS, not what it is
        worn[size_t(engine::player::kWearShield)] = -1;      // a thing carried, not cloth: place_shield
    }
    const Outfit& o = outfit_of(worn);
    g_renderer.character().set_player_worn(o.body, o.meshes);
    g_anim.set_sole(o.sole);
    static int hair = -1;
    if (o.hair != hair) g_renderer.wear_hair_surface(hair = o.hair);
    g_renderer.set_player_hat(o.hatted ? o.hat.plane : nullptr, o.hatted ? o.hat.gap : nullptr);
}

// EVERYBODY ELSE'S BODY (docs/adr-036 phase 3): what the player's own is drawn with, one
// each, and fed from what is known of them (sv::Person) where theirs is from physics, the
// camera and the keys. It goes in with the creatures', dressed.
void affliction_shows(engine::player::Afflicted& s, const float feet[3], float r, float h, float dt);
struct Fellow {
    engine::CharacterAnimator anim;
    engine::player::Afflicted shown;      // the fire and the blood on them, as drawn
    float at[3] = {0, 0, 0}, yaw = 0.0f;
    uint64_t body = 0;                    // to the renderer: another once they have been put somewhere
    int   surface = -1;                   // what their hair lies on, and whose hat is on it
    const Outfit* hat = nullptr;
    uint32_t torch = 0;                   // the light they carry
    int   clothes = 0, holds = 0;         // meshes drawn on them and with them, for the test
    bool  seen = false;
};
std::map<int, Fellow> g_fellows;
void fellow_gone(Fellow& f) {
    if (f.torch) g_renderer.remove_light(f.torch);
    if (f.shown.light) g_renderer.remove_light(f.shown.light);
    if (f.body) g_renderer.dress_hair(f.body, -1, nullptr, nullptr);
    f.torch = f.shown.light = 0;
}
// Every one of them made again: the tables were read afresh, or it is another world.
void fellows_forget() {
    for (auto& f : g_fellows) fellow_gone(f.second);
    g_fellows.clear();
}

// LYING IN A BED: the last moment of the clip of falling dead, which is the only one there
// is of a body on its back.
void lying(engine::LocomotionInput& in) {
    in.body_clip = "Death01";
    in.body_t = 2.36f;                     // held at its end, which is at 2.4
    in.speed = in.vertical = 0.0f;
    in.grounded = true;
    in.swimming = in.crouch = in.held = in.torch = in.bow = in.bow_up = in.shield_up = false;
    in.hold_anim = nullptr;
}

// How the animator is to pose one, and what the right hand holds (-1 nothing).
void fellow_input(const sv::Person& p, engine::LocomotionInput& in, int& item) {
    const sv::PersonState& L = p.is;
    const int bow = g_items.valid(L.hand) && g_items[L.hand].bow.has ? L.hand : -1;
    const int shield = L.on_arm ? L.wears[engine::player::kWearShield] : -1;
    in.speed = p.speed;
    in.grounded = p.grounded;
    in.swimming = p.swimming;
    in.vertical = p.vertical;
    in.crouch = p.crouched;
    in.torch = L.lit;
    in.aim_pitch = p.pitch;
    // The arrow is in the hand while the bow is drawn, and what is thrown is gone from it
    // before the next is in it.
    item = bow >= 0 ? (p.act == sv::Act::Draw ? g_items.find(g_items[bow].bow.ammo) : -1) : L.hand;
    if (p.act == sv::Act::Thrown && g_items.valid(p.with) && p.act_t < 0.7f * g_items[p.with].thrown.recover_s) item = -1;
    if (p.act == sv::Act::Abed) { item = -1; lying(in); return; }
    in.held = item >= 0;
    if (g_items.valid(item) && !g_items[item].held.hold_anim.empty()) {
        in.hold_anim = g_items[item].held.hold_anim.c_str();
        in.hold_weight = g_items[item].held.hold_weight;
    }
    in.held_mid = item >= 0 && size_t(item) * 3 + 1 < g_thrown_mid.size() ? g_thrown_mid[size_t(item) * 3 + 1] : 0.0f;
    in.bow = bow >= 0;
    in.bow_up = p.act == sv::Act::Draw || p.act == sv::Act::Loosed;
    in.shield_up = p.act == sv::Act::Guard && shield >= 0;
    if (p.stagger >= 0.0f) {
        in.move = g_moves.find(g_items.tuning.poise.moves[p.fore ? 1 : 0]);
        in.move_u = p.stagger;
    } else if (p.act == sv::Act::Dodge && p.with >= 0 && size_t(p.with) < g_items.tuning.loads.size()) {
        const engine::player::PlayerTuning::Dodge& d = g_items.tuning.loads[size_t(p.with)].dodge;
        in.body_clip = d.clip.c_str();
        in.body_t = d.clip_s[0] + (d.clip_s[1] - d.clip_s[0]) * (std::min)(1.0f, p.act_t / d.time_s);
        in.crouch = false;
        in.grounded = true;
    } else in.move = move_of(p.act, p.act_t, p.with, shield, in.move_u);
}

void publish_people(float dt, std::vector<float>& bones, std::vector<float>& tints, std::vector<int>& models, std::vector<uint64_t>& ids,
                    std::vector<engine::CharacterRenderer::Dress>& dress) {
    dress.clear();
    for (engine::player::Player* p : g_players) p->flinched += dt;
    // Those on a vessel, on her deck as she is drawn this time.
    people_on_decks(dt);
    engine::CharacterRenderer& cr = g_renderer.character();
    for (auto& f : g_fellows) f.second.seen = false;
    static std::vector<float> one;
    for (const sv::Person& p : drawn_people()) {
        if (p.id == g_me.id || !cr.ready() || !g_anim.ready() || dress.size() >= size_t(sv::kMaxPlayer) / 8) continue;
        Fellow& f = g_fellows[p.id];
        f.seen = true;
        if (!f.anim.ready()) {
            f.anim.bind(&cr.model(), g_anim.clips() ? &g_anim_lib : nullptr);
            f.anim.set_scale(g_anim.scale());
        }
        for (int k = 0; k < 3; ++k) f.at[k] = p.at[k];
        f.yaw = p.yaw;
        const uint64_t body = (uint64_t(1) << 59) | uint64_t(p.id) | (uint64_t(p.cuts & 0xffffu) << 16);
        if (body != f.body) {
            if (f.body) g_renderer.dress_hair(f.body, -1, nullptr, nullptr);
            f.body = body;
            f.surface = -1;
            f.hat = nullptr;
            f.anim.drop_move();
        }
        // Their clothes, as the player's own are: one outfit a combination, whoever wears it.
        Worn worn;
        for (int k = 0; k < engine::player::kWearSlots; ++k) worn[size_t(k)] = p.is.wears[k];
        worn[size_t(engine::player::kWearShield)] = -1;
        const Outfit& o = outfit_of(worn);
        f.anim.set_sole(o.sole);
        const Outfit* hat = o.hatted ? &o : nullptr;
        if (f.surface != o.hair || f.hat != hat) {
            g_renderer.dress_hair(f.body, o.hair, hat ? o.hat.plane : nullptr, hat ? o.hat.gap : nullptr);
            f.surface = o.hair;
            f.hat = hat;
        }

        engine::LocomotionInput in;
        in.dt = dt;
        int item = -1;
        fellow_input(p, in, item);
        // A blow that is a clip and not a move is started once, and then goes by the act's own
        // clock; what cuts it short here cuts it short there.
        const char* clip = nullptr;
        float length = 0.0f;
        if (p.act == sv::Act::Swing && !in.move) {
            const engine::player::ToolStats& t = g_items.valid(p.with) ? g_items[p.with].tool : g_items.tuning.fist;
            clip = t.anim.c_str();
            length = t.anim_s;
        } else if (p.act == sv::Act::Thrown && !in.move && g_items.valid(p.with)) {
            clip = g_items[p.with].thrown.anim.c_str();
            length = g_items[p.with].thrown.anim_s;
        } else if (p.act == sv::Act::Flinch) clip = "Hit_Chest";
        if (clip) {
            if (p.began) f.anim.trigger_action(clip, length);
            f.anim.set_action_time((std::max)(0.0f, p.act_t - dt));
        } else if (p.stagger >= 0.0f || p.act == sv::Act::Dodge || p.act == sv::Act::Guard) f.anim.set_action_time(-1.0f);
        f.anim.update(in);
        f.anim.skin(f.at, f.yaw, one);

        engine::CharacterRenderer::Dress d;
        d.worn = o.meshes;
        float m[12], nock[12];
        auto model = [](int it) { return it >= 0 && size_t(it) < g_held_models.size() ? g_held_models[size_t(it)] : -1; };
        const bool grips = f.anim.held_matrix(f.at, f.yaw, m);
        if (model(item) >= 0 && grips) d.hold(engine::CharacterRenderer::kRight, model(item), m);
        float flame[3];
        bool burns = p.is.lit;
        if (burns && model(item) >= 0 && grips && size_t(item) * 4 + 3 < g_held_flame.size() && g_held_flame[size_t(item) * 4 + 3] > 0.5f) {
            const float* fp = &g_held_flame[size_t(item) * 4];
            for (int k = 0; k < 3; ++k) flame[k] = m[k * 4] * fp[0] + m[k * 4 + 1] * fp[1] + m[k * 4 + 2] * fp[2] + m[k * 4 + 3];
            flame[1] += kTorchFlameAbove;
        } else if (burns && f.anim.joint_world(cr.model().find("hand_r"), f.at, f.yaw, flame)) flame[1] += 0.25f;
        else burns = false;
        const int sh = p.is.wears[engine::player::kWearShield];
        if (model(sh) >= 0 && p.act != sv::Act::Abed && f.anim.shield_matrix(f.at, f.yaw, !p.is.on_arm, m)) d.hold(engine::CharacterRenderer::kShield, model(sh), m);
        const int bow = in.bow ? p.is.hand : -1;
        if (model(bow) >= 0 && f.anim.bow_matrix(f.at, f.yaw, g_items[bow].bow.brace_m, p.act == sv::Act::Draw, m, nock)) {
            d.hold(engine::CharacterRenderer::kBow, model(bow), m);
            d.hold(engine::CharacterRenderer::kString, model(bow), nock);
        }
        f.clothes = int(d.worn.size());
        f.holds = 0;
        for (const int held : d.held) f.holds += held >= 0 ? 1 : 0;
        dress.push_back(d);

        bones.insert(bones.end(), one.begin(), one.end());
        tints.insert(tints.end(), 3, 1.0f);
        models.push_back(o.body > 0 ? o.body : 0);
        ids.push_back(body);

        // The torch in it: a light that goes with it, like a thrown one's.
        if (!burns) {
            if (f.torch) g_renderer.remove_light(f.torch);
            f.torch = 0;
        } else if (!f.torch || !g_renderer.move_light(f.torch, flame)) {
            engine::LocalLight l = engine::make_torch();
            for (int k = 0; k < 3; ++k) l.pos[k] = flame[k];
            l.bounce = false;
            l.clear = engine::kTorchBodyClear;
            f.torch = g_renderer.add_light(l);
        }
        f.shown.a.left[engine::kBleeding] = p.is.bleeding ? 1.0f : 0.0f;
        f.shown.a.left[engine::kBurning] = p.is.burning ? 1.0f : 0.0f;
        if (dt > 0.0f) affliction_shows(f.shown, f.at, 0.3f, 1.7f, dt);
    }
    for (auto it = g_fellows.begin(); it != g_fellows.end();) {
        if (it->second.seen) { ++it; continue; }
        fellow_gone(it->second);
        it = g_fellows.erase(it);
    }
}

// THE PLAYER'S SWING, at a sapling (layer 10's struck kind): any swing --
// a punch, the axe, a club -- shakes leaves out of its crown, as a struck
// tree does, and knocks a branch off: one loose stick on the ground at its
// foot, one wood, for E to pick up. After its `strikes` blows the sapling
// is gone, for good (archetypes.json's forage species, regrow_days 0).
// NOTHING SAYS SO -- no prompt, no message: that a sapling gives wood is
// meant to be found by accident. True if a sapling took the blow.
int g_sapling_leaves = 0;   // leaf particles the strikes threw, for --survival-test
// A blow at one sapling the swing reached (swing_query's target).
bool strike_sapling(uint32_t id, const float point[3], const float dir[3]) {
    const engine::Forage& F = g_world.forage();
    const worldgen::ForageInstance* plant = nullptr;
    for (const worldgen::ForageInstance& f : F.plants()) if (f.id == id) { plant = &f; break; }
    if (!plant || !F.struck_kind(plant->species) || !F.ripe(id, g_world.game_time())) return false;
    // Leaves shaken loose from the crown, falling -- the tree's own burst.
    {
        const float crown[3] = {plant->x, plant->y + 0.75f * 0.6f * F.scale_of(*plant), plant->z};
        g_sapling_leaves += g_shows.sapling(crown);
        if (g_guest) g_world.forage().knock(id, dir[0], dir[2]);       // it is the host's to strike
    }
    sv::Request q = asking(sv::Ask::StrikeSapling, id);
    for (int k = 0; k < 3; ++k) { q.point[k] = point[k]; q.dir[k] = dir[k]; }
    const std::shared_ptr<bool> refused = std::make_shared<bool>(false);
    ask(q, [refused](const sv::Answer& a) { *refused = !a.ok; pocket(g_me, a.gives); });
    return !*refused;
}

// THE PLAYER'S SWING, at a bush (engine/foliage/undergrowth.h). Any swing
// does it, a punch included: the first ones shake leaves out of it, and the
// one that has done its `health` of damage in all takes it apart -- leaves
// flung out of the whole crown, twigs with them -- and leaves its wood on the
// ground, as one loose branch. It is gone from that world for good. True if a
// bush took the blow.
int g_bush_leaves = 0;     // particles thrown by blows at bushes, for the tests
int g_bushes_broken = 0;
bool strike_bush(uint64_t id, const float point[3], const float dir[3], float damage) {
    const engine::Undergrowth::Blow b = g_renderer.strike_bush(id, damage > 0.0f ? damage : 6.0f, dir[0], dir[2]);
    if (!b.hit) return false;
    const engine::Undergrowth::Kind& K = g_renderer.undergrowth().kind(b.kind);
    const float back[3] = {-0.5f * dir[0], 1.0f, -0.5f * dir[2]};
    g_bush_leaves += g_renderer.emit_particles(K.burst.c_str(), point, back, 0.22f, 1.0f, b.gone ? 24 : 16);
    sound("bush_rustle", point);
    if (!b.gone) return true;
    ++g_bushes_broken;
    sound("bush_break", b.mid);
    // Out of every part of the crown at once: five bursts round it and one
    // from the top, each thrown outward and a little the way of the blow.
    for (int k = 0; k < 6; ++k) {
        const float a = 6.2831853f * float(k) / 5.0f + float(id & 255u);
        const float out = k < 5 ? 0.45f * b.radius : 0.0f;
        const float at[3] = {b.mid[0] + std::cos(a) * out, b.mid[1] + (k < 5 ? 0.0f : 0.30f * b.height), b.mid[2] + std::sin(a) * out};
        const float to[3] = {(k < 5 ? std::cos(a) : 0.0f) + 0.6f * dir[0], k < 5 ? 0.7f : 1.2f, (k < 5 ? std::sin(a) : 0.0f) + 0.6f * dir[2]};
        g_bush_leaves += g_renderer.emit_particles(K.burst.c_str(), at, to, 0.45f * b.radius, 1.0f, 34);
        g_bush_leaves += g_renderer.emit_particles("bush_twig", at, to, 0.30f * b.radius, 1.0f, 5);
    }
    // Its wood, on the side it was struck from: loose branches, never a pile.
    float side[2] = {-dir[0], -dir[2]};
    const float l = std::sqrt(side[0] * side[0] + side[1] * side[1]);
    if (l > 1e-4f) { side[0] /= l; side[1] /= l; }
    const int item = g_items.find(K.item);
    for (int k = 0; k < b.gives; ++k) {
        const float at[3] = {b.foot[0] + side[0] * (0.25f + 0.3f * float(k)), b.foot[1], b.foot[2] + side[1] * (0.25f + 0.3f * float(k))};
        if (g_guest && item >= 0) {
            sv::Request down = asking(sv::Ask::SetDown, 0);
            down.stacks.push_back({item, 1, 0.0f});
            for (int c = 0; c < 3; ++c) down.point[c] = at[c];
            ask(down, nullptr);
        } else if (g_world.drops().ready())
            g_world.drops().add(K.item, 1, at, g_surv_ok ? g_clock.seconds() : 0.0, engine::Drops::Shape::Branch);
        else if (item >= 0 && g_surv_ok)
            g_surv.give(item, 1);   // no drop layer (--no-drops): straight into the bag
    }
    return true;
}

// ADR-017 decision 2: a kind's drops name items.json ids, and a typo would
// be a kind that silently drops nothing. "" when every one is known.
std::string creature_drops_unknown(const engine::mobs::CreatureTable& t, const engine::player::ItemTable& items) { return sv::drops_unknown(t, items); }

// Every item's colour on the ground (items.json drop_colour), and wood's
// as it always was.
void set_drop_tints() {
    if (!g_surv_ok) return;
    const float wood_rgb[3] = {0.42f, 0.29f, 0.17f};
    g_renderer.drop_draw().set_tint(g_items.logs.wood_item, wood_rgb);
    // ...and what a felled tree leaves wears the photographed bark and grain.
    g_renderer.drop_draw().set_scanned(g_items.logs.wood_item);
    for (int i = 0; i < g_items.size(); ++i) {
        if (g_items[i].has_drop_colour) g_renderer.drop_draw().set_tint(g_items[i].id, g_items[i].drop_colour);
        // ... and its shape there (ADR-018 decision 2).
        g_world.drops().set_shape(g_items[i].id, engine::Drops::Shape(g_items[i].drop_shape));
    }
}

uint64_t& g_creature_drops = g_sim.tally.loot;   // items a kill has set down this session (the reports)
std::vector<std::pair<size_t, int> > roll_drops(const engine::mobs::Mob& m) { return g_sim.roll_loot(m); }
int creature_drops(const engine::mobs::Mob& m) { return g_sim.throw_loot(m); }

// THE BODY (ADR-018 decision 5): a ragdoll in the pose the animator last
// gave it, moving as the creature was, and thrown by the blow that killed
// it if one did a moment ago. Only a creature that has been DRAWN has a
// pose -- one dying out of sight leaves no body, as before.
void corpse_pay(Corpse& c, const float* at);
// True if it left a body (the last of g_corpses).
// `going`: how it was moving, where the simulation is not to be asked (copy_deaths).
bool corpse_from(const engine::mobs::Mob& m, const float* going = nullptr) {
    const size_t k = size_t(m.kind);
    if (k >= g_creature_table.kinds.size()) return false;
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[k];
    engine::CharacterRenderer& cr = g_renderer.character();
    Corpse c;
    c.kind = m.kind;
    c.id = m.id;
    c.serial = m.serial;
    for (int i = 0; i < 3; ++i) c.pos[i] = c.centre[i] = m.pos[i];
    c.yaw = m.yaw;
    const engine::CharacterModel* model = nullptr;
    float scale = 1.0f;
    bool quad_fallback = false;
    if (K.quadruped()) {
        const auto q = g_mob_quad.find(m.id);
        if (q == g_mob_quad.end() || k >= g_kind_model.size() || g_kind_model[k] <= 0) return false;
        c.anim = q->second;
        c.model = g_kind_model[k];
        std::memcpy(c.saddle, K.body.saddle_c, sizeof c.saddle);
        q->second.skin(m.pos, m.yaw, c.skin);
        model = g_kind_quad[k].get();
        scale = q->second.scale();
        c.def = k < g_kind_ragdef.size() && g_kind_ragdef[k].ok() ? &g_kind_ragdef[k] : nullptr;
        quad_fallback = true;
        g_mob_quad.erase(q);
    } else {
        const auto a = g_mob_anim.find(m.id);
        if (a == g_mob_anim.end() || !cr.ready()) return false;
        const bool own = K.satyr() && k < g_kind_model.size() && g_kind_model[k] > 0;
        c.model = own ? g_kind_model[k] : 0;
        std::memcpy(c.saddle, K.tint, sizeof c.saddle);
        a->second.skin(m.pos, m.yaw, c.skin);
        model = own ? g_kind_quad[k].get() : &cr.model();
        scale = a->second.scale();
        c.def = own ? (g_kind_ragdef[k].ok() ? &g_kind_ragdef[k] : nullptr) : (g_human_ragdef.ok() ? &g_human_ragdef : nullptr);
    }
    if (c.def && model && c.skin.size() == model->joints.size() * 12) {
        std::vector<engine::PhysicsWorld::RagdollPart> parts;
        std::vector<float> frames;
        engine::ragdoll_parts_from_skin(*c.def, *model, c.skin.data(), scale, parts, frames);
        // Moving as it was: its walk or run along its heading, and its fall.
        float vel[3] = {0, 0, 0};
        if (going) for (int i = 0; i < 3; ++i) vel[i] = going[i];
        else if (const engine::mobs::Locomotion::Body* lb = g_loco.body(m.id)) {
            vel[0] = std::sin(m.yaw) * lb->speed;
            vel[1] = lb->vertical;
            vel[2] = std::cos(m.yaw) * lb->speed;
        }
        // Past the cap, the oldest body still in physics starts to sink.
        size_t live_rags = 0;
        for (const Corpse& o : g_corpses) if (o.rag) ++live_rags;
        for (Corpse& o : g_corpses) {
            if (live_rags < kMaxRagdolls) break;
            if (!o.rag) continue;
            // Its loot comes out as it starts to sink, not into the ground.
            corpse_pay(o, o.centre);
            g_physics.remove_ragdoll(o.rag);
            o.rag = 0;
            o.sink_t = 0.0f;
            --live_rags;
        }
        c.rag = g_physics.add_ragdoll(parts.data(), int(parts.size()), c.def->density, vel);
        if (c.rag) {
            // A carcass floats low (ADR-026 phase 0); its parts' own 1000
            // kg/m^3 is water's, which would hang it just under the surface.
            g_physics.set_ragdoll_float_density(c.rag, g_items.buoyancy.carcass_kg_m3);
            engine::ragdoll_bind(*c.def, c.skin.data(), frames, c.keep);
            c.mass = g_physics.ragdoll_mass(c.rag);
            const auto lb = g_last_blow.find(m.id);
            // One that is only told of the death hears of it that much later.
            if (lb != g_last_blow.end() && wall_s() - lb->second.at < (going ? 1.5 : 0.5)) {
                const float* d = lb->second.dir;
                const float h = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                const float hx = h > 1e-4f ? d[0] / h : 0.0f, hz = h > 1e-4f ? d[2] / h : 0.0f;
                const float imp[3] = {hx * c.mass * kBlowThrow, c.mass * kBlowLift, hz * c.mass * kBlowThrow};
                g_physics.ragdoll_impulse(c.rag, lb->second.point, imp);
            }
        }
    }
    if (!c.rag) {
        if (!quad_fallback) return false;   // a humanoid with no ragdoll leaves nothing, as before
        c.anim.die();
    }
    g_corpses.push_back(std::move(c));
    return true;
}

// Time for a body's loot, out of `at` (its middle where it lies). Said once or
// not at all: it is the simulation that owes it.
void corpse_pay(Corpse& c, const float* at) { if (!c.told) g_sim.pay(c.serial, at); }
// Every body still owing loot pays it now, where it lies -- before a SAVE,
// since bodies are not saved and loot owed by one would be lost with it.
void corpses_pay_all() {
    for (Corpse& c : g_corpses) corpse_pay(c, c.centre);
    g_sim.pay_all();
}

// A creature leaves the world: whether it leaves a body here to burst. Only a
// RAGDOLL has a pop to wait for; a death out of sight, or the roll-over fallback,
// drops its loot at once.
bool creature_leaves_body(const engine::mobs::Mob& dead) {
    if (drawing_copy()) return false;      // what is drawn of it is alive a while yet (copy_deaths)
    const bool body = corpse_from(dead) && g_corpses.back().rag;
    g_mob_anim.erase(dead.id);
    g_last_blow.erase(dead.id);
    g_creature_hurt_at.erase(dead.id);
    return body;
}
void creature_died(uint32_t id) { g_sim.leave(id); }

// THE BURST (docs/adr-018 decision 6). The body's parts are where it
// lies (`frames`, 12 floats a part); it is taken out of physics FIRST, so
// its own blast does not shove it, then the blast shoves what is round it,
// then it comes apart into chunks (gibs the drop layer throws) and spray
// (the kind's particle rows). Everything scales with the Gore slider and
// the body's mass; every roll is the creature's own, so a burst repeats.
void corpse_burst(Corpse& c, const float* frames, int n) {
    if (c.kind < 0 || size_t(c.kind) >= g_creature_table.kinds.size() || n <= 0 || !c.def) return;
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(c.kind)];
    const engine::mobs::GoreTuning& T = g_creature_table.gore;
    const float g = (std::max)(0.0f, g_gore) * kGoreScale * K.gore.amount;
    if (c.rag) { g_physics.remove_ragdoll(c.rag); c.rag = 0; }
    // The middle, mass-weighted by part volume near enough: the parts'
    // own centres, the torso counted three times.
    float centre[3] = {0, 0, 0}, wsum = 0.0f;
    for (int p = 0; p < n; ++p) {
        const float w = c.def->parts[size_t(p)].torso ? 3.0f : 1.0f;
        for (int k = 0; k < 3; ++k) centre[k] += frames[size_t(p) * 12 + size_t(k) * 4 + 3] * w;
        wsum += w;
    }
    for (float& v : centre) v /= wsum;
    const float bodyk = (std::min)(3.0f, (std::max)(0.4f, c.mass / 60.0f));
    BurstReport R;
    R.kind = c.kind;
    R.mass = c.mass;
    for (int k = 0; k < 3; ++k) R.centre[k] = centre[k];
    // The blast: shoves, never hurts. Its reach grows with the body.
    const float radius = T.blast_m * std::sqrt(bodyk) * (g > 0.0f ? 1.0f : 0.0f);
    R.radius = radius;
    if (radius > 0.0f) {
        // What lies about is the host's to shove, whose own burst this is not.
        if (!c.told) R.bodies_shoved = g_physics.blast(centre, radius, T.blast_speed, T.blast_lift);
        if (!c.told && g_world.drops().ready())
            R.drops_thrown = g_world.drops().shove(centre, radius, T.blast_speed * 0.6f, T.blast_lift);
        if (g_walk) {
            const float chest[3] = {g_feet[0], g_feet[1] + 1.0f, g_feet[2]};
            const float dx = chest[0] - centre[0], dz = chest[2] - centre[2];
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d < radius) {
                const float fall = 1.0f - d / radius;
                const float hx = d > 1e-3f ? dx / d : 0.0f, hz = d > 1e-3f ? dz / d : 0.0f;
                const float v[3] = {hx * T.knock_ms * fall, T.knock_ms * 0.4f * fall, hz * T.knock_ms * fall};
                g_physics.knock_character(v);
                R.knock = T.knock_ms * fall;
            }
        }
    }
    // The chunks. A kind with no palette takes red meat, bone and offal.
    std::vector<engine::mobs::CreatureKind::Gore::Chunk> pal = K.gore.chunks;
    if (pal.empty()) {
        engine::mobs::CreatureKind::Gore::Chunk m, b, o;
        m.shape = 0; m.colour[0] = 0.48f; m.colour[1] = 0.11f; m.colour[2] = 0.10f; m.share = 0.6f;
        b.shape = 1; b.colour[0] = 0.89f; b.colour[1] = 0.85f; b.colour[2] = 0.77f; b.share = 0.2f;
        o.shape = 0; o.colour[0] = 0.29f; o.colour[1] = 0.08f; o.colour[2] = 0.07f; o.share = 0.2f;
        pal = {m, b, o};
    }
    float share_sum = 0.0f;
    for (const auto& ch : pal) share_sum += ch.share;
    auto mix = [](uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    };
    uint64_t h = mix(uint64_t(c.id) * 0x2545F4914F6CDD1Dull ^ 0xB0057ull);
    auto rnd = [&]() { h = mix(h); return float(h >> 40) / float(1ull << 24); };
    const float want = (std::max)(float(T.chunks_min), (std::min)(float(T.chunks_max), c.mass * T.chunks_per_kg));
    const int nchunks = int(std::floor(want * g + 0.5f));
    const float sizek = 0.85f + 0.15f * (std::min)(g, 6.0f);
    if (g_world.drops().ready() && share_sum > 0.0f)
        for (int i = 0; i < nchunks; ++i) {
            float pick = rnd() * share_sum;
            size_t ci = 0;
            for (; ci + 1 < pal.size(); ++ci) {
                if (pick < pal[ci].share) break;
                pick -= pal[ci].share;
            }
            const int p = int(rnd() * float(n)) % n;
            const float* F = frames + size_t(p) * 12;
            const float r = c.def->parts[size_t(p)].radius;
            float pos[3] = {F[3] + (rnd() - 0.5f) * r, F[7] + (rnd() - 0.5f) * r, F[11] + (rnd() - 0.5f) * r};
            float dir[3] = {pos[0] - centre[0], pos[1] - centre[1] + 0.35f, pos[2] - centre[2]};
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            if (dl > 1e-4f) for (float& v : dir) v /= dl; else { dir[0] = 0.0f; dir[1] = 1.0f; dir[2] = 0.0f; }
            const float sp = T.blast_speed * (0.5f + 0.8f * rnd());
            const float vel[3] = {dir[0] * sp, dir[1] * sp + T.blast_lift * (0.5f + 0.5f * rnd()), dir[2] * sp};
            const float spin[3] = {(rnd() - 0.5f) * 30.0f, (rnd() - 0.5f) * 30.0f, (rnd() - 0.5f) * 30.0f};
            const float size = (T.chunk_m[0] + (T.chunk_m[1] - T.chunk_m[0]) * rnd() * rnd()) * sizek;
            // Clear of the ground: a shin lying in the grass is thinner than what
            // comes out of it, the terrain is one-sided, and a chunk born under it
            // fell for good (one or two a burst, more on a slope).
            const float gy = g_world.ground_below(pos[0], pos[2], pos[1] + 0.6f);
            if (gy > pos[1] - 1.0f) pos[1] = (std::max)(pos[1], gy + 0.6f * size + 0.02f);
            if (g_world.drops().throw_gib(pal[ci].shape, size, pal[ci].colour, pos, vel, spin, T.chunk_life_s))
                ++R.chunks;
        }
    // The spray: blood off every part, the torso most; bits and a mist from
    // the middle. The rows are the kind's own.
    const float up[3] = {0.0f, 1.0f, 0.0f};
    auto cap = [](float v) { return (std::min)(4096, (std::max)(0, int(v + 0.5f))); };
    // A burst request holds at most kMaxBurstCount (256); a big one is
    // several, so the slider's top end is not clamped in silence.
    auto emit = [&](const char* row, const float at[3], float radius, float size, int count) {
        int done = 0;
        while (count > 0) {
            const int k = (std::min)(count, 256);
            done += g_renderer.emit_particles(row, at, up, radius, size, k);
            count -= k;
        }
        return done;
    };
    if (g > 0.0f) {
        for (int p = 0; p < n; ++p) {
            const float* F = frames + size_t(p) * 12;
            const float at[3] = {F[3], F[7], F[11]};
            const bool torso = c.def->parts[size_t(p)].torso;
            const int cnt = cap((torso ? 60.0f : 14.0f) * g * bodyk);
            if (cnt > 0) R.blood += emit(K.gore.blood.c_str(), at, c.def->parts[size_t(p)].radius, 1.0f, cnt);
        }
        R.bits += emit(K.gore.bits.c_str(), centre, 0.3f * std::sqrt(bodyk), 1.0f, cap(30.0f * g * bodyk));
        R.mist += emit(K.gore.mist.c_str(), centre, 0.35f * std::sqrt(bodyk), 0.8f + 0.3f * bodyk,
                       cap(3.0f + 3.0f * g * std::sqrt(bodyk)));
    }
    // SPLATS (phase 4): rays out from the middle -- one straight down for
    // the pool under it, the rest mostly downward -- and where one meets
    // something that does not move, blood is laid on it. Nearer is bigger.
    if (g > 0.0f && g_renderer.splats().ready()) {
        const int nray = (std::min)(160, int(std::floor(float(T.splats) * (std::min)(g, 12.0f) + 0.5f)));
        const float reach = T.splat_reach_m * std::sqrt(bodyk);
        for (int i = 0; i < nray; ++i) {
            float dir[3] = {0.0f, -1.0f, 0.0f};
            if (i > 0) {
                for (int tries = 0; tries < 8; ++tries) {
                    dir[0] = rnd() * 2.0f - 1.0f;
                    dir[1] = -1.0f + rnd() * 1.25f;
                    dir[2] = rnd() * 2.0f - 1.0f;
                    const float l = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    if (l > 0.2f && l <= 1.0f) { for (float& v : dir) v /= l; break; }
                }
            }
            float n[3];
            const float t = g_physics.static_ray(centre, dir, reach, n);
            if (t < 0.0f) continue;
            const float at[3] = {centre[0] + dir[0] * t, centre[1] + dir[1] * t, centre[2] + dir[2] * t};
            const float near_k = 1.0f - 0.5f * (t / reach);
            const float size = (T.splat_m[0] + (T.splat_m[1] - T.splat_m[0]) * rnd()) * near_k *
                               std::sqrt(bodyk) * (i == 0 ? 1.5f : 1.0f);
            g_renderer.splats().add(at, n, size, K.gore.splat_colour, T.splat_life_s,
                                    uint32_t(c.id * 977u + uint32_t(i) * 131u));
            ++R.splats;
        }
    }
    // ...AND ITS LOOT, OUT OF THE MIDDLE OF IT, after the blast so the blast
    // does not throw it a second time: the kill's drops pop out with the
    // gore rather than lying there before it.
    corpse_pay(c, centre);
    g_last_burst = R;
    ++g_bursts;
}

// Every body gone at once, ragdolls and all (a test between sections).
void corpses_clear() {
    corpses_pay_all();
    for (Corpse& c : g_corpses) if (c.rag) g_physics.remove_ragdoll(c.rag);
    g_corpses.clear();
}

// A body's life after death (ADR-018 decision 5), every frame with the
// drops: read its parts back, notice it has come to rest, let it lie, then
// sink it and let it go. The draw only reads what this leaves.
void copy_deaths();
bool copy_bursts(uint64_t serial, float& in_s);
// How far a body at rest is into its swelling, or its fading: s, under 0 for not yet.
// This machine's own bursts when it is ready to, and says so; one of a creature of
// somebody else's bursts when they said it would, as its loot comes out of it then.
float corpse_since(Corpse& c) {
    const engine::mobs::GoreTuning& GT = g_creature_table.gore;
    const float whole = g_gore > 0.0f ? GT.swell_s : GT.fade_s;
    if (c.told) {
        float left = 0.0f;
        return copy_bursts(c.serial, left) ? whole - left : (c.t > engine::server::kBodyWaits ? whole : -1.0f);
    }
    const float since = c.rest_t >= 0.0f ? c.t - c.rest_t - GT.swell_after_s : -1.0f;
    if (since > 0.0f && !c.said) {
        c.said = true;
        g_sim.bursts(c.serial, (std::max)(0.0f, whole - since));
    }
    return since;
}
void corpses_frame(float dt) {
    copy_deaths();
    std::vector<float> frames, local;
    g_renderer.splats().update(dt);
    for (size_t i = 0; i < g_corpses.size();) {
        Corpse& c = g_corpses[i];
        c.t += dt;
        if (c.rag) {
            const int n = g_physics.ragdoll_parts(c.rag);
            frames.assign(size_t(n) * 12, 0.0f);
            for (int p = 0; p < n; ++p) {
                float pos[3], rot[4];
                g_physics.ragdoll_drawn(c.rag, p, pos, rot);
                engine::frame_from_pose(pos, rot, &frames[size_t(p) * 12]);
            }
            // THE SWELL (ADR-018 decision 6): once at rest a moment, the
            // torso's parts swell and every part twitches, growing, until
            // it bursts. A part's own 3 x 3, in its own frame.
            const engine::mobs::GoreTuning& GT = g_creature_table.gore;
            local.assign(size_t(n) * 9, 0.0f);
            bool any_local = false;
            const float since = corpse_since(c);
            if (since > 0.0f && g_gore > 0.0f && c.def) {
                const float u = (std::min)(1.0f, since / GT.swell_s);
                const float e = u * u * (3.0f - 2.0f * u);
                const float tw = GT.twitch_deg * 0.0174533f * u;
                for (int p = 0; p < n; ++p) {
                    const bool torso = size_t(p) < c.def->parts.size() && c.def->parts[size_t(p)].torso;
                    const float sc = torso ? 1.0f + (GT.swell - 1.0f) * e : 1.0f;
                    if (sc > g_swell_peak) g_swell_peak = sc;
                    // A twitch: a small turn about a fixed axis of its own,
                    // jerking at about a dozen beats a second.
                    const float ph = float((c.id * 131u + uint32_t(p) * 977u) % 1000u) * 0.0063f;
                    const float a = tw * std::sin(c.t * 41.0f + ph) * std::sin(c.t * 17.0f + ph * 3.1f);
                    float ax[3] = {std::sin(ph * 2.3f), std::cos(ph * 1.7f), std::sin(ph * 3.9f)};
                    const float al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
                    for (float& v : ax) v /= al;
                    const float cs = std::cos(a), sn = std::sin(a), t1 = 1.0f - cs;
                    const float Rm[9] = {cs + ax[0] * ax[0] * t1, ax[0] * ax[1] * t1 - ax[2] * sn, ax[0] * ax[2] * t1 + ax[1] * sn,
                                         ax[1] * ax[0] * t1 + ax[2] * sn, cs + ax[1] * ax[1] * t1, ax[1] * ax[2] * t1 - ax[0] * sn,
                                         ax[2] * ax[0] * t1 - ax[1] * sn, ax[2] * ax[1] * t1 + ax[0] * sn, cs + ax[2] * ax[2] * t1};
                    for (int k = 0; k < 9; ++k) local[size_t(p) * 9 + size_t(k)] = Rm[k] * sc;
                }
                any_local = true;
            }
            if (n > 0) {
                c.centre[0] = frames[3]; c.centre[1] = frames[7]; c.centre[2] = frames[11];
                engine::ragdoll_skin(*c.def, c.keep, frames.data(), c.skin, any_local ? local.data() : nullptr);
                const float dx = frames[3] - c.pos[0], dz = frames[11] - c.pos[2];
                c.rest_drop = std::sqrt(dx * dx + dz * dz);
            }
            bool asleep = false;
            float mean = 0.0f;
            c.top_speed = g_physics.ragdoll_speed(c.rag, asleep, &c.top_part, &mean);
            // RIGOR: after the fall, the joints stiffen. A forearm lying on
            // the ground against its own cone limit otherwise swings eight
            // centimetres either way at 3 Hz for seconds (traced on the
            // satyr), which reads as a twitch.
            if (c.t - dt < kCorpseStiffen && c.t >= kCorpseStiffen)
                g_physics.ragdoll_damping(c.rag, 0.6f, 4.0f);
            // At rest when the BODY has stopped -- the mass-weighted speed,
            // not the fastest limb -- and then told so, as a log is.
            c.still_t = mean < kCorpseStillSpeed ? c.still_t + dt : 0.0f;
            if (c.rest_t < 0.0f && (asleep || c.still_t >= kCorpseStillFor || c.t >= kCorpseMaxFall)) {
                g_physics.ragdoll_sleep(c.rag);
                c.rest_t = c.t;
                c.rest_low = 1e9f;
                for (int p = 0; p < n; ++p) {
                    const float* F = &frames[size_t(p) * 12];
                    c.rest_low = (std::min)(c.rest_low, F[7] - g_world.ground_below(F[3], F[11], F[7] + 2.0f));
                }
                if (n > 0) { c.rest_root[0] = frames[3]; c.rest_root[1] = frames[7]; c.rest_root[2] = frames[11]; }
            }
            // Then it BURSTS, or with the slider at 0 it FADES away whole.
            if (c.rest_t >= 0.0f || (c.told && since > 0.0f)) {
                if (g_gore > 0.0f && since >= GT.swell_s && n > 0) {
                    corpse_burst(c, frames.data(), n);
                    corpse_pay(c, c.centre);   // a burst that returned early
                    g_corpses.erase(g_corpses.begin() + std::ptrdiff_t(i));
                    continue;
                }
                if (g_gore <= 0.0f && since > 0.0f) {
                    c.fade = (std::min)(1.0f, since / GT.fade_s);
                    if (c.fade >= 1.0f) {
                        corpse_pay(c, c.centre);   // Gore 0: as the body goes
                        g_physics.remove_ragdoll(c.rag);
                        g_corpses.erase(g_corpses.begin() + std::ptrdiff_t(i));
                        ++g_corpse_fades;
                        continue;
                    }
                }
            }
        } else if (!c.keep.empty()) {
            if (c.sink_t < 0.0f) c.sink_t = 0.0f;
            c.sink_t += dt;
            if (c.sink_t > kCorpseSink) {
                corpse_pay(c, c.centre);
                g_corpses.erase(g_corpses.begin() + std::ptrdiff_t(i));
                continue;
            }
        } else if (c.t > kCorpseLife) {           // the roll-over fallback
            corpse_pay(c, nullptr);
            g_corpses.erase(g_corpses.begin() + std::ptrdiff_t(i));
            continue;
        }
        ++i;
    }
}

// Seconds of wall clock since the first call: what "struck a moment ago"
// is measured in, so a nameplate stays up for the same time at any clock
// rate and while the game clock is paused.
double wall_s() {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
// A blow at one creature the swing reached (swing_query's target), at
// `point`, the swing travelling along `dir`. True if it took it.
uint64_t& g_sneak_attacks = g_sim.tally.sneaks;            // this session, for the tests
uint64_t& g_creature_staggers = g_sim.tally.staggers;      // this session (the reports)
bool wear_creature(engine::mobs::Mob& m, float poise, float dx, float dz) { return g_sim.wear(m, poise, dx, dz); }

// HOW WELL THE WEAPON SUITS WHAT IT STRUCK (docs/adr-034), said once a session
// for each kind and each verdict: which weapon to bring is meant to be learned.
// --- BLEEDING AND BURNING (engine/conditions.h) ----------------------------
// A creature's is the simulation's (hits.cpp). A PLAYER'S IS THEIR OWN: what a blow
// builds on them goes by the armour, the guard and the dodge their machine judged
// it with (docs/adr-036 decision 4), and what stops it by how they move.
std::unordered_map<uint32_t, engine::server::Simulation::Afflicted>& g_afflicted = g_sim.afflicted;   // creatures, by id
std::unordered_map<uint32_t, Afflicted> g_afflicted_shown;   // ... and what is drawn on them, with a copy of it
engine::player::Afflicted& g_player_afflicted = g_me.afflicted;
void afflict_creature(const engine::mobs::Mob& m, const float builds[engine::kConditions], float k, bool by_player) {
    g_sim.afflict(m, builds, k, by_player ? g_me.id : 0);
}
void afflict_player(engine::player::Player& p, const float builds[engine::kConditions], float k) {
    for (int c = 0; c < engine::kConditions; ++c)
        if (p.afflicted.a.build(c, builds[c] * k, g_items.conditions.player[c], false, g_items.conditions) && &p == &g_me)
            hud_say(c == engine::kBurning ? "You are on fire -- water, or a roll" : "You are bleeding -- stand still to stop it");
}
void afflict_player(const float builds[engine::kConditions], float k) { afflict_player(g_me, builds, k); }
void clear_player_afflictions(engine::player::Player& p) {
    if (p.afflicted.light) g_renderer.remove_light(p.afflicted.light);
    p.afflicted = Afflicted();
}
void clear_player_afflictions() { clear_player_afflictions(g_me); }

// The fire on a burning body, and the blood off a bleeding one. `r` and `h` its
// size; flames and a light that goes with it (sparks and smoke come off that).
void affliction_shows(Afflicted& s, const float feet[3], float r, float h, float dt) {
    // The flames climb as it takes, sink as it burns out, and are gone a moment
    // after it does (body_flames draws them).
    const float want = s.a.on(engine::kBurning) ? (std::min)(1.0f, 0.45f + 0.4f * s.a.left[engine::kBurning]) : 0.0f;
    const float step = 4.0f * dt;
    s.flame = want > s.flame ? (std::min)(want, s.flame + step) : (std::max)(want, s.flame - step);
    for (int k = 0; k < 3; ++k) {
        const float v = s.flame > 0.0f && s.flamed ? (feet[k] - s.was[k]) / dt : 0.0f;
        s.vel[k] += (((std::fabs(v) < 20.0f) ? v : 0.0f) - s.vel[k]) * (std::min)(1.0f, 10.0f * dt);
        s.was[k] = feet[k];
    }
    s.flamed = true;
    const float mid[3] = {feet[0], feet[1] + 0.55f * h, feet[2]};
    if (s.a.on(engine::kBurning)) {
        // At its crown: from inside the chest it bleached the skin white, and
        // over the head its halo in the mist was a ball hanging in the air.
        const float at[3] = {feet[0], feet[1] + h + 0.12f, feet[2]};
        if (!s.light || !g_renderer.move_light(s.light, at)) {
            engine::LocalLight l = engine::make_torch();
            for (int k = 0; k < 3; ++k) l.pos[k] = at[k];
            l.lumens = 140.0f;
            l.range = 12.0f;
            l.shadow = false;      // it moves with every step
            l.bounce = false;
            l.card = !g_renderer.flame_cards_on();
            l.body = true;
            s.light = g_renderer.add_light(l);
            s.key = s.light;
        }
    } else if (s.light) {
        g_renderer.remove_light(s.light);
        s.light = 0;
    }
    if (s.a.on(engine::kBleeding) && (s.drip -= dt) <= 0.0f) {
        s.drip = 0.4f;
        const float down[3] = {0.0f, -1.0f, 0.0f};
        g_renderer.emit_particles("blood", mid, down, 0.5f * r, 1.0f, 4);
    }
}

// THE FLAMES ON EVERYTHING ALIGHT, as flame cards (Renderer::BodyFlame) rooted
// on the POSED body: tongues round the trunk, off the shoulders and the head,
// down the arms and legs, so it is a body that burns and not a fire that has
// swallowed one. After the bodies are posed. All sizes are shares of its height.
void body_flames() {
    std::vector<engine::Renderer::BodyFlame>& out = g_body_flames;
    out.clear();
    auto put = [&](const Afflicted& s, const float p[3], float around, float off, float w, float h) {
        engine::Renderer::BodyFlame b;
        b.at[0] = p[0] + off * std::sin(around);
        b.at[1] = p[1] - 0.2f * h;
        b.at[2] = p[2] + off * std::cos(around);
        const float dx = b.at[0] - g_camera.x, dy = b.at[1] - g_camera.y, dz = b.at[2] - g_camera.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < 0.5f || d2 > 60.0f * 60.0f) return;   // not in the eye's own face
        for (int k = 0; k < 3; ++k) b.vel[k] = s.vel[k];
        b.width = w * (0.6f + 0.4f * s.flame);
        b.height = 1.25f * h * s.flame;
        b.light = s.key;
        b.key = s.key * 64u + uint32_t(out.size() % 64u) + 1u;
        out.push_back(b);
    };
    auto on_man = [&](const Afflicted& s, const engine::CharacterAnimator& a, const engine::CharacterModel& model,
                      const float feet[3], float yaw, float H) {
        struct Root { const char* joint; const char* to; float t, around, off, w, h; };
        static const Root kRoots[] = {
            {"spine_01", nullptr, 0, 0.8f, 0.09f, 0.15f, 0.26f},  {"spine_01", nullptr, 0, 3.9f, 0.09f, 0.15f, 0.26f},
            {"spine_03", nullptr, 0, 2.4f, 0.09f, 0.16f, 0.30f},  {"spine_03", nullptr, 0, 5.5f, 0.09f, 0.16f, 0.30f},
            {"upperarm_l", nullptr, 0, 0, 0, 0.11f, 0.24f},       {"upperarm_r", nullptr, 0, 0, 0, 0.11f, 0.24f},
            {"Head", nullptr, 0, 3.1f, 0.04f, 0.11f, 0.24f},
            {"lowerarm_l", "hand_l", 0.4f, 0, 0, 0.08f, 0.17f},   {"lowerarm_r", "hand_r", 0.4f, 0, 0, 0.08f, 0.17f},
            {"thigh_l", "calf_l", 0.45f, 0.5f, 0.04f, 0.11f, 0.22f}, {"thigh_r", "calf_r", 0.45f, 3.6f, 0.04f, 0.11f, 0.22f},
            {"calf_l", "foot_l", 0.5f, 2.0f, 0.02f, 0.08f, 0.17f},   {"calf_r", "foot_r", 0.5f, 5.0f, 0.02f, 0.08f, 0.17f}};
        for (const Root& r : kRoots) {
            float p[3], q[3];
            if (!a.joint_world(model.find(r.joint), feet, yaw, p)) continue;
            if (r.to && a.joint_world(model.find(r.to), feet, yaw, q))
                for (int k = 0; k < 3; ++k) p[k] += (q[k] - p[k]) * r.t;
            put(s, p, yaw + r.around, r.off * H, r.w * H, r.h * H);
        }
    };
    engine::CharacterRenderer& cr = g_renderer.character();
    if (g_player_afflicted.flame > 0.0f && cr.ready())
        on_man(g_player_afflicted, g_anim, cr.model(), g_feet, g_char_yaw, 1.7f);
    for (const auto& f : g_fellows)
        if (f.second.shown.flame > 0.0f && cr.ready()) on_man(f.second.shown, f.second.anim, cr.model(), f.second.at, f.second.yaw, 1.7f);
    for (const engine::mobs::Mob& m : drawn_mobs()) {
        const auto it = g_afflicted_shown.find(m.id);
        if (it == g_afflicted_shown.end() || it->second.serial != m.serial || it->second.flame <= 0.0f) continue;
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m.kind)];
        const float k = K.scale * g_creature_table.level(m.stars).scale;
        if (K.quadruped()) {
            const auto q = g_mob_quad.find(m.id);
            engine::QuadHitCapsule c[3];
            if (q == g_mob_quad.end()) continue;
            const int n = q->second.hit_capsules(K.body, m.pos, m.yaw, c);
            // Its back, both flanks, and the neck and head.
            for (int i = 0; i < n; ++i) {
                const int many = i == 0 ? 7 : 2;
                for (int j = 0; j < many; ++j) {
                    const float t = (float(j) + 0.5f) / float(many);
                    float p[3];
                    for (int x = 0; x < 3; ++x) p[x] = c[i].a[x] + (c[i].b[x] - c[i].a[x]) * t;
                    const float side = j % 3 == 0 ? 0.0f : (j % 3 == 1 ? 1.0f : -1.0f);
                    p[1] += side == 0.0f ? 0.7f * c[i].r : 0.1f * c[i].r;
                    put(it->second, p, m.yaw + 1.5708f * side, side == 0.0f ? 0.0f : 0.9f * c[i].r,
                        (std::max)(0.1f, 1.1f * c[i].r), (std::max)(0.2f, 2.1f * c[i].r));
                }
            }
        } else {
            const auto a = g_mob_anim.find(m.id);
            const engine::CharacterModel* own = size_t(m.kind) < g_kind_quad.size() ? g_kind_quad[size_t(m.kind)].get() : nullptr;
            if (a == g_mob_anim.end() || !cr.ready() || (K.satyr() && !own)) continue;
            on_man(it->second, a->second, K.satyr() ? *own : cr.model(), m.pos, m.yaw, 1.7f * k);
        }
    }
    g_renderer.set_body_flames(out);
}

// The creatures' fires and blood, drawn.
void creature_conditions_shown(float dt) {
    const engine::mobs::Sufferings& all = drawn_suffering();
    std::vector<uint32_t> seen;
    for (const engine::mobs::Mob& m : drawn_mobs()) {
        const auto it = all.find(m.id);
        const bool has = it != all.end() && it->second.serial == m.serial;
        if (!has && !g_afflicted_shown.count(m.id)) continue;
        Afflicted& s = g_afflicted_shown[m.id];
        if (s.serial != m.serial) {
            if (s.light) g_renderer.remove_light(s.light);
            s = Afflicted();
            s.serial = m.serial;
        }
        s.a = has ? it->second.a : engine::Afflictions();
        if (!s.a.any() && !s.light && s.flame <= 0.0f) continue;
        seen.push_back(m.id);
        float r = 0.4f, h = 1.8f;
        engine::mobs::body_capsule(g_creature_table.kinds[size_t(m.kind)].size, r, h);
        affliction_shows(s, m.pos, r, h, dt);
    }
    for (auto it = g_afflicted_shown.begin(); it != g_afflicted_shown.end();) {
        const bool keep = std::find(seen.begin(), seen.end(), it->first) != seen.end();
        if (!keep && it->second.light) g_renderer.remove_light(it->second.light);
        it = keep ? std::next(it) : g_afflicted_shown.erase(it);
    }
}

uint64_t& g_condition_kills = g_sim.tally.by_conditions;     // this session (the tests)
// A step of it: the creatures' in the simulation, every player's here.
void conditions_frame(float dt) {
    if (dt <= 0.0f || !g_surv_ok) return;
    if (!g_guest) g_sim.step_conditions(dt);
    const engine::ConditionTuning& T = g_items.conditions;
    const float hearth[engine::kConditions] = {0.0f, T.hearth_s * dt};
    const float sea = g_world.ground().table().sea_level;

    for (engine::player::Player* who : g_players) {
        engine::player::Player& p = *who;
        if (p.elsewhere) continue;                                 // theirs to run, and to say
        const bool here = who == &g_me;
        engine::player::Survival& surv = p.surv;
        if (!p.on_foot || !g_surv_run || surv.dead()) {
            if (!g_paused) clear_player_afflictions(p);
            continue;
        }
        Afflicted& s = p.afflicted;
        if (g_sim.in_fire(p.feet)) afflict_player(p, hearth, 1.0f);
        const bool wet = here ? g_physics.medium() != engine::Medium::Dry : p.feet[1] < sea - 0.25f;
        if (s.a.on(engine::kBurning) && wet) {
            s.a.left[engine::kBurning] = s.a.meter[engine::kBurning] = 0.0f;
            if (here) hud_say("The water puts you out");
        }
        const float speed = std::hypot(p.walk_v[0], p.walk_v[1]);
        const float fast = speed > 3.0f ? T.bleed_run : 1.0f, still = speed < 0.3f ? T.bleed_still : 1.0f;
        const float rain = s.a.on(engine::kBurning) ? g_sim.rain_on(p.feet, 1.7f) : 0.0f;
        const float max = surv.max_health();
        float hurt = fast * s.a.run(engine::kBleeding, dt, max, still, T);
        const bool burning = s.a.on(engine::kBurning);
        hurt += surv.takes().by[engine::kFire] * s.a.run(engine::kBurning, dt, max, 1.0f + (T.burn_rain - 1.0f) * rain, T);
        if (burning)
            for (int g = 0; g < engine::player::kWearSlots; ++g) surv.wear_garment(g, T.burn_garment_s * dt);
        if (hurt > 0.0f) {
            if (here && hurt >= surv.health()) hud_say(burning ? "You burned to death" : "You bled to death");
            surv.damage(hurt);
            if (here) g_hurt = (std::max)(g_hurt, 0.3f);
        }
        if (here) affliction_shows(s, p.feet, 0.3f, 1.7f, dt);      // anybody else's where they are drawn (publish_people)
    }

    if (!drawing_copy()) creature_conditions_shown(dt);     // else by the frame (creatures_frame)
}

float creature_through(int kind, const engine::player::ToolStats& tool) {
    return engine::damage_through(tool.types, g_creature_table.kinds[size_t(kind)].takes);
}
void say_how_it_took(int kind, float through) {
    const int verdict = through <= 0.75f ? 0 : through >= 1.15f ? 1 : -1;
    static std::set<std::pair<std::string, int> > said;
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(kind)];
    if (verdict < 0 || !said.insert(std::make_pair(K.id, verdict)).second) return;
    hud_say(verdict ? "That bites deep into the " + lower_case(K.name) : "The " + lower_case(K.name) + " hardly feels that");
}

// What it looks like is at once; what it did is the host's to say. False if it is
// known to have done nothing. `thrown`: by something that has left the hand.
bool strike_creature(uint32_t id, const float point[3], const float dir[3],
                     const engine::player::ToolStats& tool, bool thrown = false) {
    const engine::mobs::Mob* target = g_creatures_ok ? drawn_mob(id) : nullptr;
    if (!target || tool.flesh() <= 0.0f) return false;
    const int kind = target->kind;
    const std::string name = g_creature_table.kinds[size_t(kind)].name;
    if (!g_creature_table.kinds[size_t(kind)].npc) {
        g_last_blow[id] = LastBlow{{point[0], point[1], point[2]}, {dir[0], dir[1], dir[2]}, wall_s()};
        // Blood where the blow landed, thrown back towards whoever struck.
        g_shows.blood(point, dir);
    }
    sv::Request q = asking(sv::Ask::StrikeCreature, id);
    q.serial = target->serial;
    q.thrown = thrown;
    q.damage = tool.flesh();      // what it does to a creature, not to a tree (docs/adr-033)
    q.types = tool.types;
    for (int c = 0; c < engine::kConditions; ++c) q.builds[c] = tool.builds[c];
    q.poise = tool.poise;
    q.sneak_mult = tool.sneak_mult;
    for (int k = 0; k < 3; ++k) { q.point[k] = point[k]; q.dir[k] = dir[k]; }
    const std::shared_ptr<bool> refused = std::make_shared<bool>(false);
    ask(q, [=](const sv::Answer& a) {
        *refused = !a.ok;
        if (a.npc) hud_say("The " + lower_case(name) + " steps back from the blow");
        if (!a.ok) return;
        say_how_it_took(kind, a.through);
        if (a.died) {
            hud_say(a.sneak ? "Sneak attack! " + name + " dies" : name + " dies");
        } else {
            g_creature_hurt_at[id] = wall_s();
            if (a.sneak) hud_say("Sneak attack on the " + name);
            std::snprintf(g_tree_msg, sizeof g_tree_msg, "hit the %s", name.c_str());
        }
    });
    return !*refused;
}

// WHAT THE STORY DOES TO THE WORLD (server/deeds.h): the craters, the breach, what it builds
// and who comes to live somewhere, shared with the server that has nobody at it.
sv::Deeds g_deeds;
std::vector<sv::Deeds::Arrival>& g_arrivals = g_deeds.arrivals;
sv::Deeds::Bore& g_bore = g_deeds.bore;
int& g_bores_started = g_deeds.bores;              // for --boss-test: a breach is once a world
uint64_t& g_prefab_pieces = g_deeds.prefab_pieces; // world-owned pieces placed this session, for the tests
using Breach = sv::Deeds::Breach;

// Would anybody notice somebody appearing there?
bool anybody_sees(const float feet[3], const float head[3]) {
    const float h = float(g_renderer.height());
    bool seen = player_could_see(g_camera, h > 0.0f ? float(g_renderer.width()) / h : 1.0f, feet, head);
    for (const engine::player::Player* p : g_players) {
        const float dx = feet[0] - p->feet[0], dz = feet[2] - p->feet[2];
        seen = seen || dx * dx + dz * dz < 4.0f || (p != &g_me && p->on_foot && other_could_see(*p, head));
    }
    return seen;
}

// The nameplates' data (ADR-017 decision 3): every live creature within
// 40 m whose head is in front of the camera and in clear view, its head's
// place on screen as a fraction of the view. Which of them to SHOW is
// hud.lua's.
std::vector<engine::ui::CreatureView> creature_views() {
    std::vector<engine::ui::CreatureView> out;
    if (!g_creatures_ok) return out;
    const float w = float(g_renderer.width()), h = float(g_renderer.height());
    const float aspect = h > 0.0f ? w / h : 1.0f;
    const float th = 0.5773503f;   // tan of half the 60 degree vertical field (player_could_see's)
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    const double now = wall_s();
    const engine::mobs::Sufferings& ailing = drawn_suffering();
    for (const engine::mobs::Mob& m : drawn_mobs()) {
        if (m.kind < 0 || size_t(m.kind) >= g_creature_table.kinds.size()) continue;
        const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m.kind)];
        const BodyNow b = body_now(m);
        const float* at = b.at;
        const float dx = at[0] - g_feet[0], dy = at[1] - g_feet[1], dz = at[2] - g_feet[2];
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist > 40.0f) continue;
        // Over the DRAWN head: the player's 1.7 m body at the kind's and
        // the star's scale, as creatures_draw sizes it.
        const int mi = size_t(m.kind) < g_kind_model.size() ? g_kind_model[size_t(m.kind)] : 0;
        const float drawn_h = K.quadruped() && mi > 0 ? g_renderer.character().model_height(mi) : 1.75f;
        const float tall = drawn_h * K.scale * g_creature_table.level(m.stars).scale;
        const float head[3] = {at[0], at[1] + tall + 0.35f, at[2]};
        const float d[3] = {head[0] - eye[0], head[1] - eye[1], head[2] - eye[2]};
        const float z = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
        if (z < 0.3f) continue;
        const float nx = (d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) / (z * th * aspect);
        const float ny = (d[0] * up[0] + d[1] * up[1] + d[2] * up[2]) / (z * th);
        if (nx < -1.05f || nx > 1.05f || ny < -1.05f || ny > 1.05f) continue;
        const float chest[3] = {at[0], at[1] + tall * 0.6f, at[2]};
        if (!minds_clear(eye, head) && !minds_clear(eye, chest)) continue;
        engine::ui::CreatureView v;
        v.id = m.id;
        v.kind = K.id;
        v.name = K.npc ? npc_known_as(K.id) : K.name;
        if (v.name.empty()) v.name = K.name;
        v.stars = m.stars;
        v.npc = K.npc;
        v.health = m.health;
        v.max_health = engine::mobs::mob_max_health(g_creature_table, m);
        v.dist = dist;
        const auto hi = g_creature_hurt_at.find(m.id);
        v.hurt_s = hi == g_creature_hurt_at.end() ? -1.0f : float(now - hi->second);
        const auto af = ailing.find(m.id);
        if (af != ailing.end() && af->second.serial == m.serial) {
            v.bleeding = af->second.a.on(engine::kBleeding);
            v.burning = af->second.a.on(engine::kBurning);
        }
        v.sx = 0.5f + 0.5f * nx;
        v.sy = 0.5f - 0.5f * ny;
        out.push_back(v);
    }
    std::sort(out.begin(), out.end(), [](const engine::ui::CreatureView& a, const engine::ui::CreatureView& b) {
        return a.dist < b.dist;
    });
    // Forget the struck of creatures that are gone (killed elsewhere, frozen).
    if (g_creature_hurt_at.size() > 64) {
        for (auto it = g_creature_hurt_at.begin(); it != g_creature_hurt_at.end();)
            it = drawn_mob(it->first) ? std::next(it) : g_creature_hurt_at.erase(it);
    }
    return out;
}

// THE NAMES of the people in view, over their heads: further than a creature's, since a
// friend is looked for, and not through a hill.
std::vector<engine::ui::PersonView> person_views() {
    std::vector<engine::ui::PersonView> out;
    const float w = float(g_renderer.width()), h = float(g_renderer.height());
    const float aspect = h > 0.0f ? w / h : 1.0f, th = 0.5773503f;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    for (const sv::Person& p : drawn_people()) {
        if (p.id == g_me.id) continue;
        const float tall = p.swimming ? 1.5f : p.crouched ? 1.2f : 1.75f;
        const float head[3] = {p.at[0], p.at[1] + tall + 0.15f, p.at[2]}, chest[3] = {p.at[0], p.at[1] + 0.6f * tall, p.at[2]};
        const float d[3] = {head[0] - eye[0], head[1] - eye[1], head[2] - eye[2]};
        const float z = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
        engine::ui::PersonView v;
        v.dist = std::hypot(std::hypot(p.at[0] - g_feet[0], p.at[1] - g_feet[1]), p.at[2] - g_feet[2]);
        if (z < 0.3f || v.dist > 120.0f) continue;
        const float nx = (d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) / (z * th * aspect);
        const float ny = (d[0] * up[0] + d[1] * up[1] + d[2] * up[2]) / (z * th);
        if (std::fabs(nx) > 1.05f || std::fabs(ny) > 1.05f || (!minds_clear(eye, head) && !minds_clear(eye, chest))) continue;
        v.id = p.id;
        v.name = p.is.name;
        v.sx = 0.5f + 0.5f * nx;
        v.sy = 0.5f - 0.5f * ny;
        out.push_back(v);
    }
    std::sort(out.begin(), out.end(), [](const engine::ui::PersonView& a, const engine::ui::PersonView& b) { return a.dist < b.dist; });
    return out;
}

// Where the ground at (x, z) stands in the play view, for the map's ping:
// creature_views' projection, a body's height over the ground (or the sea).
// Off screen, and behind the camera above all, the answer is pushed well past
// the edge on the side to TURN to, so a line to it from the middle is the way.
engine::ui::ViewPoint view_point(float x, float z) {
    engine::ui::ViewPoint p;
    const float h = float(g_renderer.height());
    const float aspect = h > 0.0f ? float(g_renderer.width()) / h : 1.0f;
    const float th = 0.5773503f;   // tan of half the 60 degree vertical field
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float y = (std::max)(g_world.ground().height(x, z), g_world.ground().table().sea_level) + 1.5f;
    const float d[3] = {x - g_camera.x, y - g_camera.y, z - g_camera.z};
    const float df = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
    float nx = (d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) / (th * aspect);
    float ny = (d[0] * up[0] + d[1] * up[1] + d[2] * up[2]) / th;
    if (df > 0.3f) {
        nx /= df;
        ny /= df;
        p.on = std::fabs(nx) <= 1.0f && std::fabs(ny) <= 1.0f;
    } else {
        // Behind: turning is what helps, so it is left or right, never up.
        nx = nx < 0.0f ? -10.0f : 10.0f;
        ny = 0.0f;
    }
    p.sx = 0.5f + 0.5f * nx;
    p.sy = 0.5f - 0.5f * ny;
    p.dist = std::hypot(x - (g_walk ? g_feet[0] : g_camera.x), z - (g_walk ? g_feet[2] : g_camera.z));
    return p;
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
// A PIECE TAKEN DOWN, by whatever did it (ADR-009 decision 12). There is
// no penalty branch anywhere in this layer: its full cost comes back,
// onto the GROUND, because the thing that broke it may have been a tree
// and the player may be two hundred metres away. The one place that
// knows both the recipe and the drop layer, so the swing and the falling
// tree spend their blows through the same door.
int returned_count(const engine::player::RecipeDef& r, size_t c, float fuel_left) { return g_sim.returned(r, c, fuel_left); }
float fire_fuel_left(uint32_t id) { return g_sim.fuel_left(id); }

// --- Prefabs (ADR-022 decision 7): a building the world puts up -----------------
engine::build::PrefabTable g_prefabs;
bool g_prefabs_ok = false;
std::string g_prefabs_err;

// Spend a blow on a piece. THE RETURN SAYS WHETHER IT CAME DOWN, not
// whether it took the blow: a caller asking that wants the health.
bool build_take_blow(uint32_t id, float dmg) {
    if (!g_build_ok || !g_sim.take_blow(id, dmg)) return false;
    build_world_changed();
    return true;
}

// THE PLAYER'S SWING, at what they have built (ADR-009 decision 12). One
// swing, one target: a piece in the way takes the blow and the tree
// behind it does not, exactly as a creature in the way does. The tool's
// own damage and reach, in the axe's currency, which is the piece's too
// -- so an axe takes a wall down in the same number of blows it takes to
// fell a tree of that health, and no second scale exists.
//
// The HAMMER is the way to take a piece back in full and unbroken
// (middle mouse); this is the way to destroy one, and decision 12 gives
// the same refund either way. The difference is that a swing is what a
// creature can also do, and what a stranger's door is up against.
bool strike_piece(uint32_t id, const float at[3], const float dir[3],
                  const engine::player::ToolStats& tool) {
    if (!g_build_ok || tool.damage <= 0.0f) return false;
    const engine::build::Placed* q = g_structures.find(id);
    if (!q) return false;
    const std::string name = int(q->type) < g_pieces.size()
                                 ? g_pieces[int(q->type)].name : std::string("piece");
    g_shows.piece_hit(at, dir);      // chips off the timber, where the blow landed
    sv::Request r = asking(sv::Ask::StrikePiece, id);
    for (int k = 0; k < 3; ++k) r.point[k] = at[k];
    r.damage = tool.damage;
    ask(r, [name](const sv::Answer& a) {
        if (!a.ok) return;
        if (a.gone) { build_world_changed(); hud_say("The " + lower_case(name) + " comes apart"); }
        else std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s %.0f/%.0f", lower_case(name).c_str(), double(a.left), double(a.whole));
    });
    return true;
}

// ---------------------------------------------------------------------------
// THE SWING VOLUME (engine/player/swing_volume.h; docs/gaps.md "A swing is
// ONE RAY"). Every target kind a swing can strike is gathered here as hit
// shapes -- each creature's (a quadruped's barrel, neck and head, POSED by
// its animator when it is drawn), every sapling's stem and crown, every
// trunk and log, every built piece's box -- and one sweep of the tool's
// wedge decides what it reaches. Creatures and saplings are struck all
// through the wedge; wood and pieces SHIELD what is behind them along each
// ray, and so does the ground.
//
// A BUILT PIECE IS ONLY STRUCK BY THE CROSSHAIR: the centre ray's first
// shape. Everywhere else in the wedge it only shields. A wedge biased below
// the view line would otherwise chip the floor under every fight indoors,
// and the walls either side of it.
//
// The one place a swing finds its targets, so the one place a hit spark, a
// hit pause and a hit sound will go.
// ---------------------------------------------------------------------------
struct SwingTarget {
    enum Kind { kCreature = 0, kSapling = 1, kWood = 2, kPiece = 3, kOre = 4, kBush = 5 };
    Kind kind = kCreature;
    uint32_t id = 0;                         // creature, sapling or piece
    uint64_t bush = 0;                       // kBush
    int species = -1;                        // a sapling's
    engine::TreeFelling::WoodShape wood;     // kWood
    worldgen::RockInstance rock = {};        // kOre: the node as it is drawn now
    float point[3] = {0, 0, 0};
    float t = 0.0f, off = 0.0f;
    bool centre_first = false;
};
struct SwingStats {
    int rays = 0, shapes = 0, targets = 0;
    double ms = 0.0;
};
SwingStats g_swing_stats;   // the last query's, for the tests
// The head every swing volume uses: an axe's bit, a fist.
constexpr float kSwingHeadR = 0.15f;

std::vector<SwingTarget> swing_query(const float origin[3], const float dir[3],
                                     const engine::player::ToolStats& tool) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<SwingTarget> owners;
    std::vector<engine::player::SwingShape> shapes;
    const float reach = tool.reach_m;
    const float gather = reach + 1.0f;
    auto capsule = [&](const float a[3], const float b[3], float r, bool solid) {
        engine::player::SwingShape sh;
        for (int k = 0; k < 3; ++k) { sh.a[k] = a[k]; sh.b[k] = b[k]; }
        sh.r = r;
        sh.solid = solid;
        sh.owner = uint32_t(owners.size() - 1);
        shapes.push_back(sh);
    };
    if (g_creatures_ok) {
        for (const engine::mobs::Mob& m : drawn_mobs()) {      // where they are seen to be
            if (m.kind < 0 || size_t(m.kind) >= g_creature_table.kinds.size()) continue;
            const float dx = m.pos[0] - origin[0], dy = m.pos[1] - origin[1], dz = m.pos[2] - origin[2];
            if (dx * dx + dy * dy + dz * dz > (gather + 2.5f) * (gather + 2.5f)) continue;
            const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(m.kind)];
            const auto q = g_mob_quad.find(m.id);
            engine::QuadHitCapsule c[3];
            const int n = engine::mobs::creature_hit_shapes(K, m, K.scale * g_creature_table.level(m.stars).scale,
                                                            q == g_mob_quad.end() ? nullptr : &q->second, c);
            SwingTarget tg;
            tg.kind = SwingTarget::kCreature;
            tg.id = m.id;
            owners.push_back(tg);
            for (int i = 0; i < n; ++i) capsule(c[i].a, c[i].b, c[i].r, false);
        }
    }
    if (g_world.forage_on() && g_world.forage().ready()) {
        std::vector<engine::Forage::StrikeShape> ss;
        g_world.forage().strike_shapes(origin, gather, g_world.game_time(), ss);
        for (const engine::Forage::StrikeShape& f : ss) {
            SwingTarget tg;
            tg.kind = SwingTarget::kSapling;
            tg.id = f.id;
            tg.species = f.species;
            owners.push_back(tg);
            const float top[3] = {f.foot[0], f.foot[1] + f.height, f.foot[2]};
            const float mid[3] = {f.foot[0], f.foot[1] + 0.45f * f.height, f.foot[2]};
            capsule(f.foot, top, f.stem_r, false);
            capsule(mid, top, f.crown_r, false);
        }
    }
    // Bushes: a swing carries THROUGH one, as through a sapling. Leaves stop
    // no axe, and whatever is standing in a bush is hit with it.
    if (g_renderer.undergrowth_on() && g_renderer.undergrowth().ready()) {
        std::vector<engine::Undergrowth::Shape> us;
        g_renderer.undergrowth().strike_shapes(origin, gather, us);
        for (const engine::Undergrowth::Shape& u : us) {
            SwingTarget tg;
            tg.kind = SwingTarget::kBush;
            tg.bush = u.id;
            tg.species = u.kind;
            owners.push_back(tg);
            capsule(u.a, u.b, u.r, false);
        }
    }
    {
        std::vector<engine::TreeFelling::WoodShape> ws;
        g_felling.wood_near(origin, gather, ws);
        for (const engine::TreeFelling::WoodShape& w : ws) {
            SwingTarget tg;
            tg.kind = SwingTarget::kWood;
            tg.wood = w;
            owners.push_back(tg);
            capsule(w.a, w.b, w.r, true);
        }
    }
    // ORE NODES (engine/rocks/mining.h): every layer 9 rock whose kind has a
    // harvest item, as its far level's own triangles -- an outcrop's box is
    // mostly air over its ledges. Solid: a node shields what is behind it.
    // Outlives the sweep: the shapes point into it.
    std::vector<std::vector<float> > ore_tris;
    if (g_renderer.rocks().ready()) {
        const engine::RockRenderer& RR = g_renderer.rocks();
        for (const worldgen::RockInstance& rk : g_world.rock_field().rocks()) {
            const engine::RockKindLook* lk = RR.look(rk.kind);
            if (!lk || lk->item.empty()) continue;
            const float dx = rk.x - origin[0], dz = rk.z - origin[2];
            if (dx * dx + dz * dz > (gather + rk.size) * (gather + rk.size)) continue;
            const engine::RockModel& m = RR.model(engine::rock_model(RR.kind_family(rk.kind), rk.variant));
            const engine::RockMeshes& M = RR.meshes();
            float q[4];
            engine::rock_rotation(rk, q);
            std::vector<float> tri;
            tri.reserve(size_t(m.count[1]) * 3);
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (uint32_t i = 0; i < m.count[1]; ++i) {
                const float* v = M.v[M.idx[m.first[1] + i]].pos;
                const float p[3] = {v[0] * rk.size, v[1] * rk.size, v[2] * rk.size};
                // p' = p + w t + q x t, t = 2 (q x p)
                const float t[3] = {2.0f * (q[1] * p[2] - q[2] * p[1]), 2.0f * (q[2] * p[0] - q[0] * p[2]),
                                    2.0f * (q[0] * p[1] - q[1] * p[0])};
                const float w[3] = {rk.x + p[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]),
                                    rk.y + p[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]),
                                    rk.z + p[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0])};
                for (int k = 0; k < 3; ++k) {
                    tri.push_back(w[k]);
                    lo[k] = (std::min)(lo[k], w[k]);
                    hi[k] = (std::max)(hi[k], w[k]);
                }
            }
            if (tri.empty()) continue;
            ore_tris.push_back(std::move(tri));
            SwingTarget tg;
            tg.kind = SwingTarget::kOre;
            tg.rock = rk;
            owners.push_back(tg);
            engine::player::SwingShape sh;
            sh.box = true;
            for (int k = 0; k < 3; ++k) { sh.lo[k] = lo[k]; sh.hi[k] = hi[k]; }
            sh.solid = true;
            sh.owner = uint32_t(owners.size() - 1);
            shapes.push_back(sh);
        }
        // The triangles are pointed at only once the vector has stopped
        // growing (a reallocation would move them).
        size_t oi = 0;
        for (engine::player::SwingShape& sh : shapes)
            if (owners[sh.owner].kind == SwingTarget::kOre) {
                sh.tris = ore_tris[oi].data();
                sh.ntris = ore_tris[oi].size() / 9;
                ++oi;
            }
    }
    // Outlives the sweep: the piece shapes point into it.
    std::vector<engine::build::Structures::AimBox> bs;
    if (g_build_ok) {
        g_structures.boxes_in_reach(origin, gather, bs);
        for (const engine::build::Structures::AimBox& b : bs) {
            SwingTarget tg;
            tg.kind = SwingTarget::kPiece;
            tg.id = b.id;
            owners.push_back(tg);
            engine::player::SwingShape sh;
            sh.box = true;
            for (int k = 0; k < 3; ++k) { sh.lo[k] = b.lo[k]; sh.hi[k] = b.hi[k]; }
            // Its real shape decides (`BIOMES_SWING_BOXES=1`, the A/B, keeps
            // the bare box -- which a head standing under a roof is inside).
            static const bool boxes_only = std::getenv("BIOMES_SWING_BOXES") != nullptr;
            if (!boxes_only && !b.tris.empty()) {
                sh.tris = b.tris.data();
                sh.ntris = b.tris.size() / 9;
            }
            sh.solid = true;
            sh.owner = uint32_t(owners.size() - 1);
            shapes.push_back(sh);
        }
    }
    engine::player::SwingVolume v;
    for (int k = 0; k < 3; ++k) { v.origin[k] = origin[k]; v.dir[k] = dir[k]; }
    v.reach = reach;
    v.arc_deg = tool.arc_deg;
    v.arc_v_deg = tool.arc_v_deg;
    v.head_r = kSwingHeadR;
    // A/Bs: BIOMES_SWING_RAY=1 is the centre ray alone with no head (the
    // old single ray, against the new hit shapes); BIOMES_SWING_NO_OCCLUDE=1
    // lets every shape be swung through (nothing shields).
    static const bool ray_only = std::getenv("BIOMES_SWING_RAY") != nullptr;
    static const bool no_occlude = std::getenv("BIOMES_SWING_NO_OCCLUDE") != nullptr;
    if (ray_only) { v.arc_deg = v.arc_v_deg = 0.0f; v.head_r = 0.0f; }
    if (no_occlude) for (engine::player::SwingShape& sh : shapes) sh.solid = false;
    // The ground shields too, asked only of the rays that reached
    // something (a march of the field is dear; most rays reach nothing).
    const engine::player::SwingClear clear = [](const float from[3], const float to[3]) {
        float d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l < 0.05f) return true;
        for (float& x : d) x /= l;
        float hit[3], dist = 0.0f;
        return !g_world.aim_terrain(from, d, l - 0.02f, hit, dist);
    };
    const std::vector<engine::player::SwingHit> hits = engine::player::sweep(v, shapes, clear);
    std::vector<SwingTarget> out;
    for (const engine::player::SwingHit& h : hits) {
        SwingTarget tg = owners[h.owner];
        for (int k = 0; k < 3; ++k) tg.point[k] = h.point[k];
        tg.t = h.t;
        tg.off = h.off;
        tg.centre_first = h.centre_first;
        out.push_back(tg);
    }
    std::vector<float> rd, ro;
    engine::player::swing_rays(v, rd, ro);
    g_swing_stats.rays = int(ro.size());
    g_swing_stats.shapes = int(shapes.size());
    g_swing_stats.targets = int(out.size());
    g_swing_stats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

// The player's swing at what they have built, alone: the crosshair's piece,
// if the wedge's centre ray meets one first (ADR-009 decision 12). The
// HAMMER is the way to take a piece back in full and unbroken (middle
// mouse); this is the way to destroy one, and decision 12 gives the same
// refund either way.
bool swing_at_build(const float eye[3], const float dir[3],
                    const engine::player::ToolStats& tool) {
    if (!g_build_ok || tool.damage <= 0.0f) return false;
    for (const SwingTarget& tg : swing_query(eye, dir, tool))
        if (tg.kind == SwingTarget::kPiece && tg.centre_first) return strike_piece(tg.id, tg.point, dir, tool);
    return false;
}

// The player's swing at creatures, alone: EVERY creature the wedge
// reaches. True if any took it.
bool swing_at_creature(const float eye[3], const float dir[3], const engine::player::ToolStats& tool, bool thrown = false) {
    if (!g_creatures_ok || tool.damage <= 0.0f) return false;
    bool any = false;
    for (const SwingTarget& tg : swing_query(eye, dir, tool))
        if (tg.kind == SwingTarget::kCreature) any = strike_creature(tg.id, tg.point, dir, tool, thrown) || any;
    return any;
}

// ... and at saplings, alone.
bool swing_at_sapling(const float eye[3], const float dir[3], const engine::player::ToolStats& tool) {
    if (!g_world.forage().ready()) return false;
    bool any = false;
    for (const SwingTarget& tg : swing_query(eye, dir, tool))
        if (tg.kind == SwingTarget::kSapling) any = strike_sapling(tg.id, tg.point, dir) || any;
    return any;
}

// What a swing that bounced off hard wood says: the axe that WOULD bite,
// named from the item table (the first axe of at least that tier), or that
// none can be made yet. Read from the data, so a bronze axe added to
// items.json names itself here with no code.
std::string too_hard_text(int need_tier) {
    std::string best;
    int best_tier = 1 << 30;
    if (g_surv_ok)
        for (int i = 0; i < g_items.size(); ++i) {
            const engine::player::ItemDef& d = g_items[i];
            if (d.use != engine::player::ToolUse::Axe || d.tool.tier < need_tier || d.tool.tier >= best_tier) continue;
            best_tier = d.tool.tier;
            best = d.name;
        }
    if (best.empty()) return "Too hard for any axe you can make yet";
    return "Too hard for this axe -- it needs a " + lower_case(best);
}

// What a pick that bounced says: the pick that WOULD bite, named from the
// item table as too_hard_text names an axe.
std::string pick_too_hard_text(int need_tier) {
    std::string best;
    int best_tier = 1 << 30;
    if (g_surv_ok)
        for (int i = 0; i < g_items.size(); ++i) {
            const engine::player::ItemDef& d = g_items[i];
            if (d.use != engine::player::ToolUse::Pick || d.tool.tier < need_tier || d.tool.tier >= best_tier) continue;
            best_tier = d.tool.tier;
            best = d.name;
        }
    if (best.empty()) return "Too hard for any pick you can make yet";
    return "Too hard for this pick -- it needs a " + lower_case(best);
}

// A blow at an ORE NODE (engine/rocks/mining.h; ADR-015 decision 5). Only a
// PICK breaks one, of at least the node's tool_tier, in the hands of someone
// holding the capability it needs; anything else rings off it and says so.
// Every health / chunks of damage breaks a chunk off, which THROWS its ore
// (the drop layer's thrown loot, ADR-018 decision 1) back towards the
// miner, and the node is drawn and collided smaller; the last chunk takes
// it, for good. 0: not an ore node; 1 it bit; 2 it was refused.
int strike_ore(const worldgen::RockInstance& r, const float at[3], const float fwd[3],
               const engine::player::ToolStats& tool, engine::player::ToolUse use, bool say_why) {
    const engine::RockKindLook* k = g_renderer.rocks().look(r.kind);
    if (!k || k->item.empty()) return 0;
    g_shows.ore_hit(at, fwd, use == engine::player::ToolUse::Pick);
    const std::string ore = int(g_items.find(k->item)) >= 0 ? g_items[g_items.find(k->item)].name : k->item;
    if (use != engine::player::ToolUse::Pick) {
        if (say_why) hud_say("That is " + lower_case(ore) + " -- it wants a pick");
        return 2;
    }
    if (tool.tier < k->tool_tier) {
        if (say_why) hud_say(pick_too_hard_text(k->tool_tier));
        return 2;
    }
    if (!k->needs.empty() && (!g_surv_ok || !g_surv.has_capability(k->needs))) {
        if (say_why) {
            std::string what;
            if (g_surv_ok)
                for (const auto& kv : g_items.capabilities) if (kv.first == k->needs) what = kv.second;
            hud_say("You cannot work this yet: it needs " + (what.empty() ? k->needs : "a gift by which " + what));
        }
        return 2;
    }
    sv::Request q = asking(sv::Ask::StrikeOre, r.id);
    for (int i = 0; i < 3; ++i) { q.point[i] = at[i]; q.dir[i] = fwd[i]; }
    q.damage = tool.damage * action_effect(engine::player::Action::Mine, engine::player::Effect::DamageMult);
    q.tier = tool.tier;
    ++g_ore_strikes;
    ask(q, [q, ore](const sv::Answer& a) {
        if (!a.ok) return;
        g_ore_chunks += uint64_t(a.broken);
        g_shows.ore_breaks(q.point, q.dir, a.broken);
        if (a.gone) hud_say("The " + lower_case(ore) + " is worked out");
        else std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s %.0f/%.0f", lower_case(ore).c_str(), double(a.left), double(a.whole));
    });
    if (g_skills_ok) {
        train_action(engine::player::Action::Mine, g_skills.xp_mine);
        train_named(tool.use_skill, g_skills.xp_mine);
    }
    return 1;
}

// THE GROUND UNDER A PICK (a tool's `dig` block, items.h). The renderer
// searches its offset table out to the most a row may ask for.
static_assert(engine::kOriginalDepthMax == engine::player::kDigDepthMax,
              "the depth search must reach every dig.depth_m the loader allows");
uint64_t g_pick_digs = 0, g_pick_dig_refusals = 0, g_pick_dig_yields = 0;   // this session (the tests)
float    g_last_dig_depth = 0.0f;     // the last pick dig's depth from the original surface
double   g_last_dig_ms = 0.0;         // ... and what it cost, the depth search included
float    g_last_dig_centre[3] = {0.0f, 0.0f, 0.0f};   // ... and the lattice point it took

uint64_t g_pick_pebbles = 0, g_pick_dust = 0;   // pebbles and dust thrown by pick digs (the tests)

// WHAT A PICK KNOCKS OUT OF THE GROUND, beside the `dirt` specks: a small
// puff of `dig_dust` and 3-4 PEBBLES that are real physics bodies (gibs of
// the drop layer, Drops::throw_gib kind 3) -- thrown back towards the
// swinger and up, out of the hole being dug, so they land beside it rather
// than on ground the dig is about to take away. Each fades out a moment
// after it comes to rest, or as soon as it is 8 m from where it was thrown
// (down a slope, a shaft, the sea); none outlives 10 s. Never picked up,
// merged or saved. A refused dig puffs a little and throws none.
void pick_debris(const float hit[3], const float fwd[3], bool refused) {
    const float up[3] = {0.0f, 1.0f, 0.0f};
    const float at[3] = {hit[0], hit[1] + 0.08f, hit[2]};
    g_pick_dust += uint64_t((std::max)(0, g_renderer.emit_particles("dig_dust", at, up, -1.0f, refused ? 0.7f : 1.0f,
                                                                    refused ? 1 : 0)));
    if (refused) return;
    // Back towards the swinger, flattened; straight down (a shaft) has no
    // "back", so the throw takes a heading from the hash.
    const uint64_t seed = (g_pick_pebbles + 1) * 0x9E3779B97F4A7C15ull ^ (uint64_t(g_pick_digs) << 17);
    float bx = -fwd[0], bz = -fwd[2];
    float bl = std::sqrt(bx * bx + bz * bz);
    if (bl < 0.2f) {
        const float a = 6.2831853f * swing_roll(seed ^ 0xA5A5ull);
        bx = std::cos(a); bz = std::sin(a); bl = 1.0f;
    }
    bx /= bl; bz /= bl;
    // sRGB in 0..1: weathered greys and browns.
    static const float kTints[4][3] = {{0.463f, 0.424f, 0.376f}, {0.376f, 0.353f, 0.329f},
                                       {0.525f, 0.463f, 0.384f}, {0.329f, 0.298f, 0.259f}};
    const int n = 3 + int(swing_roll(seed ^ 0x51ull) * 2.0f);
    for (int i = 0; i < n; ++i) {
        const uint64_t k = seed + uint64_t(i + 1) * 0x2545F4914F6CDD1Dull;
        const float turn = (swing_roll(k ^ 1u) * 2.0f - 1.0f) * 1.2f;       // +-70 degrees
        const float c = std::cos(turn), sn = std::sin(turn);
        const float dx = bx * c - bz * sn, dz = bx * sn + bz * c;
        const float hs = 0.9f + 1.5f * swing_roll(k ^ 2u), vs = 2.2f + 1.4f * swing_roll(k ^ 3u);
        const float pos[3] = {hit[0] + dx * 0.14f, hit[1] + 0.14f, hit[2] + dz * 0.14f};
        const float vel[3] = {dx * hs, vs, dz * hs};
        const float spin[3] = {(swing_roll(k ^ 4u) - 0.5f) * 24.0f, (swing_roll(k ^ 5u) - 0.5f) * 12.0f,
                               (swing_roll(k ^ 6u) - 0.5f) * 24.0f};
        const float size = 0.06f + 0.04f * swing_roll(k ^ 7u);
        const float* tint = kTints[int(swing_roll(k ^ 8u) * 3.999f)];
        if (g_world.drops().throw_gib(3, size, tint, pos, vel, spin, 10.0f, 1.2f, 8.0f)) ++g_pick_pebbles;
    }
}

// What a pick refused for depth says: the pick that WOULD reach, named
// from the item table (the shallowest pick digging deeper than this one).
std::string pick_too_deep_text(float limit) {
    std::string best;
    float best_depth = 1e30f;
    if (g_surv_ok)
        for (int i = 0; i < g_items.size(); ++i) {
            const engine::player::ItemDef& d = g_items[i];
            if (d.use != engine::player::ToolUse::Pick || d.tool.dig_depth_m <= limit + 1e-3f ||
                d.tool.dig_depth_m >= best_depth) continue;
            best_depth = d.tool.dig_depth_m;
            best = d.name;
        }
    if (best.empty()) return "Too deep to dig with any pick you can make yet";
    return "Too deep for this pick -- it needs a " + lower_case(best);
}

// WHETHER A TOOL MAY DIG THIS LATTICE POINT, and if not, what it says. The
// ONE place a tool's dig is refused, so every rule that guards the ground
// lands here: today the depth below the ORIGINAL surface (`depth` is set
// either way, searched out to `limit`); PROTECTED GROUND -- a site's pad,
// a world-owned hut -- belongs here too when it is decided, and nothing
// else needs to learn of it. The jackhammer is a debug tool and does not
// ask.
// THE LIMIT IS ON THE FLOOR, not on the point: taking a lattice point at
// depth d with a sphere of radius r leaves the hole's floor at d + r, so a
// pick of `depth_m` 2 lowers the ground by up to 2 m.
std::string dig_refusal(const float centre[3], const engine::player::ToolStats& tool, float limit, float& depth) {
    depth = g_world.original_depth(centre, limit);
    if (depth + tool.dig_radius_m > tool.dig_depth_m + 1e-3f) return pick_too_deep_text(tool.dig_depth_m);
    return std::string();
}

// A PICK'S SWING THAT STRUCK NOTHING ELSE, at the ground under the
// crosshair. The crosshair is the CAMERA's ray; the reach is from the HAND
// (chop_origin) -- the drops' and the build layer's lesson, since in third
// person the camera is metres behind the player. One lattice point (the
// tool's dig.radius_m) comes out if dig_refusal allows it; past the soil a
// spot may throw the tool's dig.yield, from a hash of the lattice point and
// the world. 0 nothing in reach, 1 dug, 2 refused.
int pick_dig(const float fwd[3], const engine::player::ToolStats& tool) {
    const auto start = std::chrono::steady_clock::now();
    float hand[3];
    chop_origin(hand);
    const float cam[3] = {g_camera.x, g_camera.y, g_camera.z};
    const float hx = hand[0] - cam[0], hy = hand[1] - cam[1], hz = hand[2] - cam[2];
    const float cam_to_hand = std::sqrt(hx * hx + hy * hy + hz * hz);
    engine::GameWorld::AimedDig a = drawn_world().dig_target(cam, fwd, cam_to_hand + tool.reach_m + 1.0f);
    if (!a.hit) return 0;
    {
        const float dx = a.hit_pos[0] - hand[0], dy = a.hit_pos[1] - hand[1], dz = a.hit_pos[2] - hand[2];
        if (dx * dx + dy * dy + dz * dz > (tool.reach_m + 0.5f * engine::kEditVoxel) * (tool.reach_m + 0.5f * engine::kEditVoxel))
            return 0;
    }
    // Searched no further than a point that could still be dug (its floor,
    // the point plus the radius, within the limit), or the yield's soil.
    const float limit = (std::max)(tool.dig_depth_m - tool.dig_radius_m, tool.dig_item.empty() ? 0.0f : tool.dig_below_m);
    float depth = 0.0f;
    const std::string why = dig_refusal(a.centre, tool, limit, depth);
    g_last_dig_depth = depth;
    for (int k = 0; k < 3; ++k) g_last_dig_centre[k] = a.centre[k];
    if (!why.empty()) {
        ++g_pick_dig_refusals;
        hud_say(why);
        g_shows.dig_refused(a.hit_pos, fwd);
        g_last_dig_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return 2;
    }
    ++g_pick_digs;
    if (g_walk) g_ev_dug = true;
    const int item = g_surv_ok && g_surv.equipped() >= 0 ? g_surv.inventory().at(g_surv.equipped()).item : -1;
    sv::Request q = asking(sv::Ask::Dig, 0);
    for (int k = 0; k < 3; ++k) { q.point[k] = a.centre[k]; q.hit[k] = a.hit_pos[k]; q.dir[k] = fwd[k]; }
    q.radius = tool.dig_radius_m;
    q.item = item;
    const float reaches = tool.dig_depth_m, xp = g_skills_ok ? g_skills.xp_mine * tool.dig_xp : 0.0f;
    const std::string use = tool.use_skill;
    ask(q, [=](const sv::Answer& r) {
        if (!r.ok) return;
        g_pick_dig_yields += uint64_t(r.broken);
        if (g_skills_ok && r.voxels > 0) {
            train_action(engine::player::Action::Mine, xp);
            train_named(use, xp);
        }
        std::snprintf(g_tree_msg, sizeof g_tree_msg, "dug %d voxels, %.1f m from the original surface (the pick reaches %.1f)",
                      r.voxels, double(depth), double(reaches));
    });
    g_shows.dug(a.hit_pos, fwd);
    g_last_dig_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return 1;
}
// The jackhammer, a testing tool: digs or fills where the camera looks, however deep.
void hammer_dig(bool fill, float radius) {
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    const engine::GameWorld::AimedDig d = drawn_world().dig_target(eye, fwd, kDigReach, fill);
    if (!d.hit) {
        std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s: no ground within %.0f m", fill ? "fill" : "dig", kDigReach);
        return;
    }
    if (g_walk) g_ev_dug = true;
    sound("dig", d.hit_pos);
    sv::Request q = asking(sv::Ask::Dig, 0);
    for (int k = 0; k < 3; ++k) { q.point[k] = d.centre[k]; q.hit[k] = d.hit_pos[k]; q.dir[k] = fwd[k]; }
    q.radius = radius;
    q.fill = fill;
    for (int i = 0; i < g_items.size(); ++i) if (g_items[i].use == engine::player::ToolUse::Dig) q.item = i;
    const float dist = d.dist;
    ask(q, [=](const sv::Answer& a) {
        if (a.ok) std::snprintf(g_tree_msg, sizeof g_tree_msg, "%s r %.2f m at %.1f m, %d voxels", fill ? "filled" : "dug", radius, dist, a.voxels);
    });
}

int land_swing_now(float t, engine::TreeFelling::Blow* out);
// WHAT A SOLID THING IS that a point has met at `p`, for what it costs the
// point: a trunk or a log, a rock, or else something built.
engine::player::Contact solid_at(const float p[3]) { return g_thrown.solid_at(p); }
// Said when one blow takes a good part of what a thing has.
void hard_on(int item, float points) {
    const engine::player::ItemDef& d = g_items[item];
    if (d.durability > 0.0f && points >= 0.15f * d.durability) hud_say("That is hard on the " + lower_case(d.name));
}
// How hard a creature is on what strikes it (creatures.json `hide`).
float creature_hide(uint32_t id) {
    const engine::mobs::Mob* m = g_creatures_ok ? drawn_mob(id) : nullptr;
    return m ? g_creature_table.kinds[size_t(m->kind)].hide : 1.0f;
}
int land_swing(float t, engine::TreeFelling::Blow* out = nullptr) {
    if (!g_walk || !g_swing.aimed()) return land_swing_now(t, out);
    // IT LANDS WHERE IT WAS AIMED (docs/adr-031): the look put back for the
    // blow, from where the body has got to, and everything in it -- the wedge,
    // the crosshair's piece, the pick's ground -- asks that look.
    const engine::Camera look = g_camera;
    const float dist = g_cam_dist_now, crouch = g_crouch_cam;
    g_camera.yaw = g_swing.aim_yaw();
    g_camera.pitch = g_swing.aim_pitch();
    place_walk_camera(0.0f);
    const int r = land_swing_now(t, out);
    g_camera = look;
    g_cam_dist_now = dist;
    g_crouch_cam = crouch;
    return r;
}
// THE chop of a swing, the one nearest the crosshair: what came of it, and whether
// the swing had gone by before that was known.
struct Chop { int r = engine::TreeFelling::kChopNothing; engine::TreeFelling::Blow b; bool late = false; };
void say_chop(int r, const engine::TreeFelling::Blow& b) {
    switch (r) {
    case engine::TreeFelling::kChopHit:
        std::snprintf(g_tree_msg, sizeof g_tree_msg, b.piece ? "cut %d/%d" : "chop %d/%d", b.hits, b.need);
        break;
    case engine::TreeFelling::kChopTooHard:
        hud_say(too_hard_text(b.need_tier));
        break;
    case engine::TreeFelling::kChopFelled: hud_say("Timber!"); break;
    case engine::TreeFelling::kChopSplit:  hud_say("The log breaks in two"); break;
    case engine::TreeFelling::kChopBilleted:
        hud_say("Firewood -- " + std::to_string(b.wood) + " wood to pick up");
        break;
    default: break;
    }
}
int land_swing_now(float t, engine::TreeFelling::Blow* out) {
    if (out) *out = engine::TreeFelling::Blow();
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    float eye[3];
    chop_origin(eye);
    // The axe is heard where it bites, not on the press; a punch, softer.
    // The sound is the same event the stealth spike reads its level from.
    if (bare_handed()) g_ev_punched = true; else g_ev_swung = true;
    g_shows.swung(eye, fwd, bare_handed());
    const engine::player::ToolStats& tool0 = g_swing.tool();
    // THE SKILLS ON THE BLOW (docs/adr-019-skills.md). The weapon's TYPE
    // raises what it does to a creature and, from its perk level, may make
    // the swing a CRITICAL hit -- rolled once a swing, from the swing's own
    // count, so a test reproduces it. Woodcutting raises what it does to
    // wood. What it does to a built piece is the tool's own.
    ++g_swing_count;
    const float crit_chance = named_skill_effect(tool0.skill, engine::player::Effect::CritChance);
    g_last_crit = crit_chance > 0.0f && swing_roll(g_swing_count) < crit_chance;
    g_last_clean = clean_bite(g_swing_count);
    engine::player::ToolStats tool = tool0;
    // From here `tool` is for creatures; wood, ore and pieces ask tool0.
    tool.damage = tool0.flesh() * named_skill_effect(tool0.skill, engine::player::Effect::DamageMult) *
                  (g_last_crit ? named_skill_effect(tool0.skill, engine::player::Effect::CritMult) : 1.0f);
    tool.creature_damage = -1.0f;
    // ONE QUERY for everything the swing reaches (swing_query above): every
    // creature and sapling in the wedge, every piece of wood not shielded,
    // and the piece under the crosshair.
    const std::vector<SwingTarget> targets = swing_query(eye, fwd, tool);
    const bool punch = bare_handed();
    // A torch is one too: it fells nothing, and burns what it touches.
    const bool weapon = g_surv_ok && (g_surv.hand() == engine::player::ToolUse::Weapon || g_surv.hand() == engine::player::ToolUse::Torch);
    const bool pick = g_surv_ok && g_surv.hand() == engine::player::ToolUse::Pick;
    // WHAT IT COST THE TOOL (docs/adr-034): the dearest thing this swing met.
    const int slot = g_surv_ok ? g_surv.equipped() : -1;
    const int held = slot >= 0 ? g_surv.inventory().at(slot).item : -1;
    float wear = 0.0f;
    auto met = [&](engine::player::Contact c, float times = 1.0f) {
        if (held >= 0) wear = (std::max)(wear, g_items[held].contact_cost(g_items.wear, c) * times);
    };
    // What they have built: only the crosshair's piece (a wall in the way
    // still shields the creature and the tree behind it, along each ray).
    // A PUNCH breaks nothing anyone built.
    bool piece = false;
    if (!punch)
        for (const SwingTarget& tg : targets)
            if (tg.kind == SwingTarget::kPiece && tg.centre_first) {
                piece = strike_piece(tg.id, tg.point, fwd, tool0) || piece;
                met(engine::player::kTouchPiece);
            }
    // The wood. A punch fells nothing and a WEAPON is for what comes at
    // you, not trees: both still have their swing shielded by it. Every
    // piece the wedge reaches takes the blow; the one nearest the crosshair
    // is THE chop, whose result is returned and said.
    const std::shared_ptr<Chop> chop = std::make_shared<Chop>();
    bool wood_seen = false;
    int bites = 0;
    // ORE: a pick breaks every node the wedge reaches unshielded; anything
    // else rings off the one under the crosshair and says what it wants.
    bool ore = false;
    for (const SwingTarget& tg : targets) {
        if (tg.kind != SwingTarget::kOre) continue;
        if (!pick && !tg.centre_first) continue;
        const int bit = strike_ore(tg.rock, tg.point, fwd, tool0,
                                   g_surv_ok ? g_surv.hand() : engine::player::ToolUse::None, tg.centre_first || !ore);
        if (bit > 0) met(bit == 1 ? engine::player::kTouchOre : engine::player::kTouchOreHard);
        ore = bit > 0 || ore;
    }
    if (!punch && !weapon && !pick) {
        // What the tool takes off wood. With no item table in hand the
        // reference chop stands, so a chop still fells a tree.
        const float dmg = (tool0.damage > 0.0f ? tool0.damage : g_felling.tuning().chop_damage) *
                          action_effect(engine::player::Action::Chop, engine::player::Effect::DamageMult) *
                          (g_last_clean ? action_effect(engine::player::Action::Chop, engine::player::Effect::CritMult) : 1.0f);
        for (const SwingTarget& tg : targets) {
            if (tg.kind != SwingTarget::kWood) continue;
            const bool hard = g_felling.too_hard(tg.wood, tool.tier) > 0, first = !wood_seen;
            met(hard ? engine::player::kTouchWoodHard : engine::player::kTouchWood);
            wood_seen = true;
            // One knock a swing, at the bite nearest the crosshair.
            if (first) g_shows.knock(tg.point, hard, g_last_clean ? 1.5f : 1.0f);
            sv::Request q = asking(sv::Ask::StrikeWood, tg.wood.key);
            q.piece = tg.wood.piece;
            for (int k = 0; k < 3; ++k) q.point[k] = tg.point[k];
            q.damage = dmg;
            q.tier = tool.tier;
            g_frame_t = t;
            ask(q, [first, chop, q](const sv::Answer& a) {
                if (!first || !a.ok) return;
                chop->r = a.result;
                chop->b.result = a.result;
                chop->b.tree = a.tree;
                chop->b.piece = a.piece;
                chop->b.stage = a.stage;
                chop->b.hits = a.hits;
                chop->b.need = a.need;
                chop->b.wood = a.wood;
                chop->b.need_tier = a.need_tier;
                if (a.result == engine::TreeFelling::kChopFelled) g_shows.tree_falls(q.point);
                if (chop->late) say_chop(chop->r, chop->b);
            });
            if (hard) continue;
            ++bites;
            // Wood chips where the axe bit (ADR-008 phase 2), and leaves out of a standing crown.
            if (!tg.wood.piece && g_guest) tree_struck_here(uint32_t(tg.wood.key), drawn_time(t));
            g_shows.bite(tg.point, fwd, up, !tg.wood.piece, g_last_clean ? 3 : 1);
        }
    }
    if (out) *out = chop->b;
    if (g_last_clean && bites > 0) hud_say("A clean bite!");
    // Said now if the host has answered, and when it does if not.
    if (wood_seen) {
        if (chop->r != engine::TreeFelling::kChopNothing) say_chop(chop->r, chop->b);
        else chop->late = true;
    }
    // A WEAPON on a trunk or a log does it nothing, and does the weapon harm:
    // the one under the crosshair, so a fight among trees costs nothing extra.
    bool jarred = false;
    if (weapon)
        for (const SwingTarget& tg : targets)
            if (tg.kind == SwingTarget::kWood && tg.centre_first) {
                met(engine::player::kTouchWoodHard);
                g_shows.knock(tg.point, true);
                jarred = true;
            }
    // Saplings and creatures: every one the wedge reached. Last, so their
    // line is the one the status shows.
    bool other = false;
    for (const SwingTarget& tg : targets)
        if ((tg.kind == SwingTarget::kSapling && strike_sapling(tg.id, tg.point, fwd)) ||
            (tg.kind == SwingTarget::kBush && strike_bush(tg.bush, tg.point, fwd, tool0.damage))) {
            other = true;
            met(engine::player::kTouchPlant);
        }
    int hits = 0;
    for (const SwingTarget& tg : targets) {
        if (tg.kind != SwingTarget::kCreature) continue;
        const float hide = creature_hide(tg.id);      // before the blow, which may be its last
        if (strike_creature(tg.id, tg.point, fwd, tool)) {
            met(engine::player::kTouchFlesh, hide);
            other = true;
            ++hits;
            g_shows.flesh(tg.point, g_last_crit ? 1.4f : 1.0f);
            if (g_last_crit) g_shows.crit(tg.point, fwd);      // twice the blood
        }
    }
    // THE GROUND, LAST AND ONLY IF NOTHING ELSE TOOK THE SWING: a pick
    // whose swing struck no creature, sapling, ore or piece, and whose
    // crosshair is not on any shape first (a trunk in the way, say), digs
    // where the crosshair meets the terrain. Fighting a sheep in the grass
    // must not pock the ground under it.
    int dug = 0;
    if (pick && tool0.dig_depth_m > 0.0f && !other && !piece && !ore) {
        bool blocked = false;
        for (const SwingTarget& tg : targets) blocked = blocked || tg.centre_first;
        if (!blocked) dug = pick_dig(fwd, tool0);
        if (dug) met(engine::player::kTouchGround);
    }
    // A ROCK, which is no target of a swing's: what the crosshair meets if the
    // swing met nothing else.
    if (!punch && !pick && !other && !piece && !ore && !wood_seen && !jarred) {
        int prop = 0;
        const float d = g_physics.probe_ray(eye, fwd, tool.reach_m + kSwingHeadR, prop);
        const float at[3] = {eye[0] + fwd[0] * d, eye[1] + fwd[1] * d, eye[2] + fwd[2] * d};
        if (d >= 0.0f && prop && solid_at(at) == engine::player::kTouchOreHard) {
            met(engine::player::kTouchOreHard);
            g_shows.ore_hit(at, fwd, false);
            jarred = true;
        }
    }
    if (held >= 0) {
        hard_on(held, wear);
        g_surv.wear_hand(wear);
    }
    // What it trained: a hit trains the weapon's type AND its use, for
    // every creature struck; each piece of wood bitten trains woodcutting.
    // A swing at the air trains nothing.
    g_last_hits = hits;
    if (g_skills_ok) {
        if (hits > 0) {
            train_named(tool0.skill, g_skills.xp_hit * float(hits));
            train_named(tool0.use_skill, g_skills.xp_hit * float(hits));
            if (g_last_crit) hud_say("Critical hit!");
        }
        if (bites > 0) train_action(engine::player::Action::Chop, g_skills.xp_chop * float(bites));
    }
    if (punch && !other) {
        // Swung at wood with bare hands, it says so -- that is the moment a
        // player learns they need an axe.
        float d = 0.0f;
        if (g_felling.wood_in_reach(eye, fwd, d) && d <= tool.reach_m + 0.6f)
            hud_say("Too thick to break with bare hands -- make an axe");
        else
            std::snprintf(g_tree_msg, sizeof g_tree_msg, "nothing in reach");
    } else if (!other && !piece && !wood_seen && !ore && !dug) {
        std::snprintf(g_tree_msg, sizeof g_tree_msg, "nothing in reach");
    }
    return chop->r;
}

// The creatures' blows: windups run on, and one that comes due takes health
// (and stamina) off the player and paints the screen red for a moment. A
// blow is only felt while the player is on foot and alive.
uint64_t& g_creature_kills_by_creatures = g_sim.tally.by_creatures;   // this session (the reports)
int apply_creature_blows() { return g_sim.creature_blows(); }

// What the simulation shows, says and asks of this machine (Simulation::Effects).
void sim_effects() {
    engine::server::Simulation::Effects& e = g_sim.effects;
    e.bitten = [](const engine::mobs::Mob& v, const engine::mobs::Combat::CreatureBlow& b) {
        float rr = 0.4f, hh = 1.8f;
        engine::mobs::body_capsule(g_creature_table.kinds[size_t(v.kind)].size, rr, hh);
        const float at[3] = {v.pos[0], v.pos[1] + hh * 0.6f, v.pos[2]};
        // From the attacker's feet to the victim: the way the body is thrown.
        g_last_blow[b.victim] = LastBlow{{at[0], at[1], at[2]}, {v.pos[0] - b.from[0], 0.0f, v.pos[2] - b.from[2]}, wall_s()};
        g_onlook.shows.bitten(at);
    };
    e.judged = [](int id, Met met) {
        const engine::player::Player* p = player_of(id);
        if (!p || met == Met::Missed) return;
        if (met != Met::Body) guard_shows(*p, met);
        else g_onlook.shows.hurt(p->feet);
    };
    e.staggered = [](const engine::mobs::Mob& m) { g_onlook.shows.creature_staggers(m.pos); };
    e.caught = [](const engine::mobs::Mob& m, int c, int by) {
        if (engine::player::Player* p = player_of(by))
            tell(*p, "The " + lower_case(g_creature_table.kinds[size_t(m.kind)].name) + (c == engine::kBurning ? " catches fire" : " is bleeding"));
    };
    e.sapped = [](const engine::mobs::Mob& m) { g_creature_hurt_at[m.id] = wall_s(); };
    e.succumbed = [](const std::string& name, int by) { if (engine::player::Player* p = player_of(by)) tell(*p, name + " dies"); };
    // progression.lua hears every death, by kind id, where it fell and who struck it.
    e.dying = [](const engine::mobs::Mob& m, int killer) {
        if (!g_progress_ok) return;
        const std::string kind = g_creature_table.kinds[size_t(m.kind)].id;
        const float at[3] = {m.pos[0], m.pos[1], m.pos[2]};
        g_progress.creature_killed(kind, at, m.id, killer);
    };
    e.body = creature_leaves_body;
    // No drop layer (--no-drops): straight into the bag.
    e.nowhere = [](const std::string& item, int n) { if (g_surv_ok && g_items.find(item) >= 0) g_surv.give(g_items.find(item), n); };
    e.doused = [](const engine::build::Placed& q) {
        for (engine::player::Player* p : g_players)
            if (std::hypot(q.pos[0] - p->feet[0], q.pos[2] - p->feet[2]) < 30.0f)
                tell(*p, "The rain puts out the " + lower_case(g_pieces[int(q.type)].name));
    };
    e.pieces_down = [](int down, bool felled) {
        build_world_changed();
        if (felled) hud_say(down == 1 ? "Something came down on it" : "Your building is coming down");
    };
    // A RAFT'S PASSENGER (ADR-023 decision 12): a creature in the water cannot
    // reach over the hull, so a blow at someone aboard from below the deck lands
    // on the raft.
    g_sim.vessels = [](const float from[3], const float dir[3], float reach, float damage, float player_d, int player) {
        const engine::build::Raft* raft = g_rafts.steered_by(player == 0 ? g_me.id : player);
        if (raft && from[1] < raft->pos[1] + 0.6f && g_rafts.hull_distance(*raft, from) <= reach) {
            raft_take_blow(raft->id, damage);
            return true;
        }
        float rt = 0.0f;
        const uint32_t rid = g_rafts.ready() ? g_rafts.ray(from, dir, reach, rt) : 0;
        if (!rid || (player_d >= 0.0f && rt >= player_d)) return false;
        raft_take_blow(rid, damage);
        return true;
    };
}

// --mirror (docs/adr-036 phase 3): A SECOND WORLD in this program, as a friend's
// machine would have it: the seed, and past that what it is told. When the program
// ends the two are compared, build/mirror.txt: whatever the game did to its own that
// nobody was told of is in it. Any mode takes it; no player ever needs it.
const int kMirrorId = 250;
struct MirrorOwn {                           // the second world itself
    engine::GameWorld world;
    engine::build::Structures builds;
    engine::Mining mining;
    engine::TreeFelling felling;
    engine::mobs::Creatures creatures;
    engine::mobs::Sufferings suffering;
    sv::Looks looks;
    engine::build::Rafts vessels;
};
extern sv::Looks g_looks;
struct MirrorWorld {
    std::unique_ptr<MirrorOwn> own;          // none: a guest's, whose only world it is
    engine::GameWorld& world;
    engine::build::Structures& builds;
    engine::Mining& mining;
    engine::TreeFelling& felling;
    engine::mobs::Creatures& creatures;
    engine::mobs::Sufferings& suffering;
    sv::Looks& looks;
    engine::build::Rafts& vessels;
    explicit MirrorWorld(MirrorOwn* o)
        : own(o), world(o ? o->world : g_world), builds(o ? o->builds : g_structures), mining(o ? o->mining : g_mining),
          felling(o ? o->felling : g_felling), creatures(o ? o->creatures : g_creatures), suffering(o ? o->suffering : g_afflicted),
          looks(o ? o->looks : g_looks), vessels(o ? o->vessels : g_rafts) {}
    sv::Mirror mirror;
    sv::Stores stores;
    sv::Watch watch;                         // how well it has what moves
    sv::Picture picture;                     // what is drawn of what moves (--draw-mirror)
    uint64_t pictures = 0;                   // how many there have been
    float whole_s = 0.0f;                    // how long it has had all there is
};
MirrorWorld* g_mirror = nullptr;             // --mirror's is never deleted: it is compared as the program ends
bool g_mirror_checked = false;               // --mirror
bool g_copy_want = false, g_copy_shown = false;
bool g_mirror_fed = false;                   // the queue has run since the bodies last did
sv::Looks g_looks;                           // how everybody looks, as the others are told of it
sv::People g_people;                         // everybody else, as the host's own world has them drawn
sv::Stores world_stores() {
    sv::Stores s;
    s.world = &g_world;
    s.builds = &g_structures;
    s.mining = &g_mining;
    s.felling = &g_felling;
    s.items = &g_items;
    s.creatures = &g_creatures;
    s.suffering = &g_afflicted;
    s.sim = &g_sim;
    s.looks = &g_looks;
    s.vessels = &g_rafts;
    return s;
}
void mirror_report() {
    if (!g_mirror) return;
    // The last of it goes out, and a round or two of marks after it.
    g_feed.marks_every = 0.05f;
    g_feed.rate = 1.0e9f;
    g_feed.window = size_t(1) << 30;
    for (int i = 0; i < 400; ++i) { g_link.update(0.05f); g_feed.update(0.05f, 0.0f, true); }
    std::vector<std::string> how;
    float at[2] = {g_feet[0], g_feet[2]};
    const size_t n = sv::differences(world_stores(), g_mirror->stores, at, 150.0f, 40, how);
    const sv::Mirror::Tally& t = g_mirror->mirror.tally;
    if (FILE* f = std::fopen("build/mirror.txt", "w")) {
        std::fprintf(f, "%zu differences, %llu found by the marks, %llu refused, %llu unsendable; told of %llu digs, %llu bricks, %llu things, %llu gone\n", n,
                     static_cast<unsigned long long>(t.amiss), static_cast<unsigned long long>(t.refused), static_cast<unsigned long long>(g_link.tally.bad),
                     static_cast<unsigned long long>(t.digs), static_cast<unsigned long long>(t.bricks), static_cast<unsigned long long>(t.things),
                     static_cast<unsigned long long>(t.gone));
        const sv::Watch::Look& w = g_mirror->watch.look;
        std::fprintf(f, "what moves: %zu looks, creatures within %.3f m of where they were then, logs %.3f, things thrown %.3f, %.4f in the mean (the worst %s); %.2f s ago at most, "
                        "%.2f times as fast at most, %zu put somewhere, %llu waits; %llu places in %.1f KB\n",
                     w.looks, double(w.of[0]), double(w.of[1]), double(w.of[2]), w.off_sum / double((std::max)(size_t(1), w.looks)), w.what.c_str(), double(w.behind),
                     double(w.step), w.cuts, static_cast<unsigned long long>(g_mirror->mirror.tracks.tally.stalls), static_cast<unsigned long long>(g_feed.tally.places),
                     double(g_link.tally.places) / 1024.0);
        for (const std::string& h : how) std::fprintf(f, "  %s\n", h.c_str());
        std::fclose(f);
    }
    g_mirror = nullptr;
}
void mirror_open() {
    MirrorWorld* m = new MirrorWorld(g_guest ? nullptr : new MirrorOwn);
    const int id = g_guest ? g_me.id : kMirrorId;
    std::string err;
    // Its workers are the host's number where it is to be drawn: it is streamed as far.
    if (!g_guest && !m->world.open(engine::SeedGround::world_seed, err, g_copy_want ? 3 : 1, g_copy_want ? 2 : 1)) {
        if (FILE* f = std::fopen("build/mirror.txt", "w")) { std::fprintf(f, "it did not open: %s\n", err.c_str()); std::fclose(f); }
        delete m;
        g_copy_want = false;
        return;
    }
    if (!g_guest) {
        m->world.set_rocks(g_world.rocks_on());
        m->world.set_forage(g_world.forage_on());
        m->builds.init(&g_pieces, nullptr);      // read by now or not, it is the one
        m->felling.init(&m->world, &g_sim.props, nullptr);
        m->felling.set_tuning(g_items.logs);
        m->creatures.set_table(&g_creature_table);
        m->vessels.init(&g_pieces);
        m->vessels.set_me(kMirrorId, true);
    }
    m->stores.world = &m->world;
    m->stores.builds = &m->builds;
    m->stores.mining = &m->mining;
    m->stores.felling = &m->felling;
    m->stores.items = &g_items;
    m->stores.creatures = &m->creatures;
    m->stores.suffering = &m->suffering;
    m->stores.looks = &m->looks;
    m->stores.vessels = &m->vessels;
    m->mirror.init(m->stores);
    m->mirror.amiss = [](sv::What w, const std::vector<uint64_t>& keys) { g_link.amiss(g_guest ? g_me.id : kMirrorId, w, keys); };
    if (g_guest) {
        m->mirror.voice.say = [id](const sv::Places& p) { g_link.cast(id, true, p); };
        m->mirror.voice.tell = [id](const sv::PersonState& p, double when) {
            sv::Request q;
            q.ask = sv::Ask::Look;
            q.person = p;
            q.when = when;
            return g_link.ask(id, q, nullptr);
        };
    }
    m->picture.init(m->stores, m->mirror);
    m->picture.drops.set_tuning(g_items.drops);
    m->picture.drops.init();
    m->picture.reach = [](const std::string& item) { return g_world.drops().held_reach(item); };
    g_mirror = m;
    if (!g_guest) g_feed.join(kMirrorId);
}

void thrown_lights();
uint64_t g_piece_light_gen = ~0ull, g_piece_light_fuel_gen = ~0ull;   // build_lights_frame's

// --- drawing it (--draw-mirror, and "Draw what a player is told" among the tunables) ---
bool copy_wanted() { return g_copy_want; }
void want_copy(bool on) { g_copy_want = on || g_guest; }
bool drawing_copy() { return g_copy_shown; }
engine::GameWorld& drawn_world() { return g_copy_shown ? g_mirror->world : g_world; }
const engine::build::Structures& drawn_builds() { return g_copy_shown ? g_mirror->builds : g_structures; }
const engine::TreeFelling& drawn_felling() { return g_copy_shown ? g_mirror->felling : g_felling; }
const engine::Drops& drawn_drops() { return g_copy_shown ? g_mirror->picture.drops : g_world.drops(); }
const std::vector<engine::mobs::Mob>& drawn_mobs() { return g_copy_shown ? g_mirror->picture.mobs() : g_creatures.live(); }
const engine::mobs::Mob* drawn_mob(uint32_t id) {
    if (!g_copy_shown) return g_creatures.find_live(id);
    for (const engine::mobs::Mob& m : g_mirror->picture.mobs()) if (m.id == id) return &m;
    return nullptr;
}
const engine::mobs::Sufferings& drawn_suffering() { return g_copy_shown ? g_mirror->picture.suffering() : g_afflicted; }
const std::vector<sv::Person>& drawn_people() { return g_copy_shown ? g_mirror->picture.people.all() : g_people.all(); }
// The host's word of it is a line's delay behind, and is then no second blow.
void tree_struck_here(uint32_t tree, float t) {
    g_renderer.tree_hit(tree, t);
    if (g_mirror) g_mirror->picture.struck(tree, t);
}
float drawn_time(float t) { return g_copy_shown ? float(g_mirror->mirror.play_time()) : t; }

bool copy_body(const engine::mobs::Mob& m, BodyNow& b) {
    if (!g_copy_shown) return false;
    b.body = m.serial;
    for (int k = 0; k < 3; ++k) b.at[k] = m.pos[k];
    b.yaw = m.yaw;
    const sv::Picture::Body* q = g_mirror->picture.body(m.serial);
    if (!q) return true;
    // Put somewhere, it is another body: no motion is drawn from the one to the other.
    b.body = m.serial | (uint64_t(q->cuts & 0xffff) << 44);
    b.in.speed = q->speed;
    b.in.vertical = q->vertical;
    b.in.grounded = q->grounded;
    b.in.swimming = q->swimming;
    b.stagger = q->stagger;
    b.fore = q->fore;
    const float w = g_creature_table.kinds[size_t(m.kind)].attack.windup_s;
    if (q->blow && q->lands > -kCreatureMoveAfter) {
        b.blow = true;
        b.u = q->lands > 0.0f ? (w > 1e-4f ? (std::max)(-1.0f, -q->lands / w) : 0.0f) : -q->lands / kCreatureMoveAfter;
    }
    return true;
}
// What has begun since the last picture, each of it once.
void copy_happened(std::vector<uint32_t>& staggered, std::vector<uint32_t>& flinched, std::vector<uint32_t>& began) {
    static uint64_t last = 0;
    if (!g_copy_shown) return;
    staggered.clear();
    flinched.clear();
    began.clear();
    if (last == g_mirror->pictures) return;
    last = g_mirror->pictures;
    const std::vector<engine::mobs::Mob>& all = g_mirror->picture.mobs();
    for (size_t i = 0; i < all.size(); ++i) {
        const sv::Picture::Body& b = g_mirror->picture.bodies()[i];
        if (b.staggered) staggered.push_back(all[i].id);
        if (b.flinched) flinched.push_back(all[i].id);
        if (b.began) began.push_back(all[i].id);
    }
}
// THOSE SEEN TO DIE leave a body of this machine's own making, which nobody is told of.
// Its loot is the host's, and comes out as it bursts: when that is, is said beforehand.
void copy_deaths() {
    if (!g_copy_shown) return;
    for (const sv::Picture::Death& d : g_mirror->picture.take_deaths()) {
        if (corpse_from(d.dead, d.vel)) g_corpses.back().told = true;
        g_mob_anim.erase(d.dead.id);
        g_last_blow.erase(d.dead.id);
        g_creature_hurt_at.erase(d.dead.id);
    }
}
bool copy_bursts(uint64_t serial, float& in_s) {
    double when = 0.0;
    if (!g_mirror || !g_mirror->mirror.bursts(serial, when)) return false;
    in_s = float(when - g_mirror->mirror.tracks.shown_now());
    return true;
}
// Once a picture, and after the bodies have been stepped: the wood, and with what is
// told of on the ground the things this machine throws about for its own eyes alone.
void copy_wood() {
    static uint64_t last = 0;
    MirrorWorld& m = *g_mirror;
    if (last != m.pictures) {
        last = m.pictures;
        std::vector<engine::Drops::Drop> all = m.picture.drops.drops();
        for (const engine::Drops::Drop& own : g_world.drops().drops()) {
            if (!own.gib && own.stays_s <= 0.0f) continue;
            engine::Drops::Drop d = own;
            g_world.drops().drawn(own, d.pos, d.rot);
            d.moved = false;
            d.body = 0;
            all.push_back(d);
        }
        m.picture.drops.show(all);
    }
    // A guest's logs have bodies of his own, which have moved since the picture was made.
    static std::vector<engine::TreeGpuInstance> wood;
    if (g_guest) { wood = m.picture.wood(); g_own_logs.draw(m.picture.wood_keys(), wood); }
    g_renderer.set_tree_extras(g_guest ? wood : m.picture.wood());
}
uint32_t copy_guess(const sv::Request& q) {
    return g_copy_shown && q.ask == sv::Ask::Dig ? g_mirror->mirror.guess_dig(q.point, q.radius, q.fill, 1) : 0;
}
void copy_answered(uint32_t guess, bool dug) { if (guess && g_mirror) g_mirror->mirror.answered(guess, dug); }

void copy_builds_changed() {
    if (!g_copy_shown || g_guest) return;
    static std::vector<float> boxes;
    g_mirror->builds.take_changed(boxes);
    for (size_t i = 0; i + 5 < boxes.size(); i += 6) g_renderer.build_changed(&boxes[i], &boxes[i + 3]);
    if (!boxes.empty()) g_mirror->builds.rebuild_gi_bvh();
    boxes.clear();
}

// One world for the other. Everything made from the one is made again from the other.
void copy_show(bool on) {
    if (on == g_copy_shown || (on && !g_mirror)) return;
    g_copy_shown = on;
    g_renderer.show_world(drawn_world());
    g_renderer.set_drops(on ? &g_mirror->picture.drops : nullptr);
    g_renderer.set_structures(&drawn_builds());
    // Round everything built in either: the grass goes through such a box a tile at a time.
    float lo[3] = {1.0e9f, 1.0e9f, 1.0e9f}, hi[3] = {-1.0e9f, -1.0e9f, -1.0e9f};
    for (const engine::build::Structures* s : {static_cast<const engine::build::Structures*>(&g_structures), static_cast<const engine::build::Structures*>(&g_mirror->builds)})
        for (const engine::build::Placed& q : s->pieces())
            for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], q.pos[k] - 8.0f); hi[k] = (std::max)(hi[k], q.pos[k] + 8.0f); }
    if (g_build_ok && lo[0] < hi[0]) g_renderer.build_changed(lo, hi);
    g_piece_light_gen = g_piece_light_fuel_gen = ~0ull;
    // Every body there is belongs to the world that is left; its loot is owed as ever.
    if (on) corpses_pay_all();
    for (Corpse& c : g_corpses) if (c.rag) g_physics.remove_ragdoll(c.rag);
    g_corpses.clear();
    fellows_forget();
    // With no body here, the host still says when one would have burst.
    g_sim.watched = on;
    if (FILE* f = std::fopen("build/startup.txt", "a")) {
        std::fprintf(f, "           drawing %s\n", on ? "a player's copy of the world" : "the host's world");
        std::fclose(f);
    }
}
// Whether it has everything the host has told, and a moment more of what moves.
bool copy_whole() { return g_mirror && g_mirror->whole_s > 0.5f; }
bool copy_caught_up() { return g_guest ? g_mirror && g_mirror->mirror.ready() : g_copy_want == g_copy_shown && (!g_copy_want || copy_whole()); }
void copy_close() {
    if (g_guest) return;                     // it is the only one there is
    copy_show(false);
    if (!g_mirror || g_mirror_checked) return;
    g_feed.leave(kMirrorId);
    g_mirror->world.shutdown();
    delete g_mirror;
    g_mirror = nullptr;
}
void copy_told_anew() { if (g_mirror) g_mirror->whole_s = 0.0f; }
void copy_switch() {
    if (g_copy_want && !g_mirror) mirror_open();
    if (!g_copy_want && g_mirror && !g_mirror_checked) copy_close();
    if (g_copy_want != g_copy_shown && (!g_copy_want || copy_whole())) copy_show(g_copy_want);
}
void copy_host_frame(float t) {
    if (!g_copy_shown || g_guest) return;
    // Round the camera, as the renderer does: a player not put down yet has no place.
    const float x = g_camera.x, z = g_camera.z;
    g_world.stream_rocks(x, z, engine::GameWorld::kPeopleReach, false);
    g_world.stream_trees(x, z, engine::GameWorld::kPeopleReach, false);
    g_world.stream_forage(x, z, engine::Forage::kStreamRadius, false);
    g_world.settle_on_ground(t, false);
    g_world.update_weather(t);
    static std::vector<engine::BrickKey> unseen;
    unseen.clear();
    g_world.edits().take_dirty(unseen);
}

// Somebody's body as others are to see it. Whoever this machine moves.
sv::Place body_place(const engine::player::Player& p) {
    sv::Place b;
    b.of = sv::Place::Of::Person;
    b.key = uint64_t(p.id);
    for (int k = 0; k < 3; ++k) b.pos[k] = p.feet[k];
    b.yaw = p.yaw;
    b.speed = p.speed;
    b.grounded = p.grounded;
    b.swimming = p.swimming;
    b.pitch = p.pitch;
    b.crouched = p.crouch;
    if (&p == &g_me) {
        b.grounded = g_physics.character_supported();
        b.swimming = g_physics.medium() == engine::Medium::Swimming;
        b.pitch = g_camera.pitch;
        if (p.abed) { b.grounded = true; b.swimming = b.crouched = false; b.speed = 0.0f; }
        if (raft_aboard()) { b.grounded = b.crouched = true; b.swimming = false; }      // seated at the helm
    }
    if (p.deck != 0) {
        b.on = p.deck;
        for (int k = 0; k < 3; ++k) b.pos[k] = p.deck_at[k];
        b.yaw = p.deck_yaw;
    }
    if (p.swing.aimed()) b.pitch = p.swing.aim_pitch();
    b.stagger = p.poise.left;
    b.fore = p.poise.fore;
    what_at(p, b.act, b.act_t, b.with);
    return b;
}
// ... and what it is drawn from.
sv::PersonState person_state(const engine::player::Player& p) {
    const bool here = &p == &g_me;
    sv::PersonState s;
    s.name = sv::sendable(here ? g_char_name : p.name);
    s.there = p.on_foot && !(g_surv_run && p.surv.dead());
    s.bleeding = p.afflicted.a.on(engine::kBleeding);
    s.burning = p.afflicted.a.on(engine::kBurning);
    s.hidden = p.hidden;
    if (!g_surv_ok) return s;
    for (int k = 0; k < engine::player::kWearSlots; ++k) s.wears[k] = p.surv.shown(k);
    s.hand = held_tool(p);
    s.lit = here ? g_renderer.carried_torch() : p.surv.hand() == engine::player::ToolUse::Torch;
    s.on_arm = shield_on_arm(p) >= 0;
    return s;
}
// WHERE EVERYBODY ELSE IS in the host's own world, for a picture of it: those this machine
// moves as they stand, and those another does a moment ago, as their friends see them.
void people_frame(float dt) {
    static double now = 0.0;
    now += double(dt);
    g_people.begin();
    for (const engine::player::Player* p : g_players) {
        if (p == &g_me) continue;
        if (!p->elsewhere) { g_people.see(p->id, body_place(*p), now, false, person_state(*p), g_items, dt); continue; }
        sv::Tracks::Seen at;
        sv::PersonState is;
        if (g_feed.bodies.drawn(p->id, at, is)) g_people.see(p->id, at.p, at.at, at.cut, is, g_items, dt);
    }
    g_people.end();
}
// WHAT IS DONE, SEEN AND HEARD (server/onlook.h): by this machine's own player as they do it,
// and by everybody else as they are drawn doing it. A host knows what his guests strike, as
// they ask it of him; a guest works it out from what he sees.
sv::Shows  g_shows;
sv::Onlook g_onlook;
void onlook_setup() {
    for (sv::Shows* s : {&g_shows, &g_onlook.shows}) {
        s->burst = [](const char* row, const float pos[3], const float dir[3], float radius, float size, int count) {
            return g_renderer.emit_particles(row, pos, dir, radius, size, count);
        };
        s->sound = [](const char* id, const float pos[3], float gain) { sound(id, pos, gain); };
        s->debris = pick_debris;
    }
    g_onlook.init(world_stores(), g_sim.props, true);
    g_onlook.phase = [](int id) {
        const auto f = g_fellows.find(id);
        return f != g_fellows.end() && f->second.anim.ready() ? f->second.anim.phase() : -1.0f;
    };
    g_onlook.gait = [](float speed) { return g_stealth.gait_level(speed, false, false, false); };
    g_onlook.struck = [](uint32_t id, const float at[3], const float dir[3]) { g_last_blow[id] = LastBlow{{at[0], at[1], at[2]}, {dir[0], dir[1], dir[2]}, wall_s()}; };
    // The bushes are each picture's own: they shake here for a swing through them, and which of
    // them it broke is not told.
    g_onlook.bushes = [](const float eye[3], const float fwd[3], const engine::player::ToolStats& tool) {
        if (!g_renderer.undergrowth_on() || !g_renderer.undergrowth().ready()) return;
        std::vector<engine::Undergrowth::Shape> us;
        g_renderer.undergrowth().strike_shapes(eye, tool.reach_m + 1.0f, us);
        std::vector<engine::player::SwingShape> shapes;
        for (size_t i = 0; i < us.size(); ++i) {
            engine::player::SwingShape s;
            for (int k = 0; k < 3; ++k) { s.a[k] = us[i].a[k]; s.b[k] = us[i].b[k]; }
            s.r = us[i].r;
            s.solid = false;
            s.owner = uint32_t(i);
            shapes.push_back(s);
        }
        if (shapes.empty()) return;
        engine::player::SwingVolume v;
        for (int k = 0; k < 3; ++k) { v.origin[k] = eye[k]; v.dir[k] = fwd[k]; }
        v.reach = tool.reach_m;
        v.arc_deg = tool.arc_deg;
        v.arc_v_deg = tool.arc_v_deg;
        for (const engine::player::SwingHit& h : engine::player::sweep(v, shapes)) {
            const engine::Undergrowth::Blow b = g_renderer.strike_bush(us[h.owner].id, 0.001f, fwd[0], fwd[2]);
            if (!b.hit) continue;
            const float back[3] = {-0.5f * fwd[0], 1.0f, -0.5f * fwd[2]};
            g_renderer.emit_particles(g_renderer.undergrowth().kind(b.kind).burst.c_str(), h.point, back, 0.22f, 1.0f, 16);
            sound("bush_rustle", h.point);
        }
    };
    // Nobody is told of an arrow, so one is loosed here for the eye alone, as a guest's own is.
    g_onlook.arrow = [](const sv::Person& p, int bow, float drawn) {
        if (!g_items.valid(bow) || !g_items[bow].bow.has || !g_world.drops().ready()) return;
        const int item = g_items.find(g_items[bow].bow.ammo);
        if (item < 0) return;
        const float cp = std::cos(p.pitch), fwd[3] = {cp * std::sin(p.yaw), std::sin(p.pitch), cp * std::cos(p.yaw)};
        const float head[3] = {p.at[0], p.at[1] + kEyeAboveFeet, p.at[2]};
        const float from[3] = {head[0] - 0.28f * std::cos(p.yaw) + 0.5f * fwd[0], head[1] + 0.5f * fwd[1], head[2] + 0.28f * std::sin(p.yaw) + 0.5f * fwd[2]};
        float to[3], vel[3], l = 0.0f;
        for (int k = 0; k < 3; ++k) { to[k] = head[k] + 40.0f * fwd[k] - from[k]; l += to[k] * to[k]; }
        for (float& x : to) x /= std::sqrt(l);
        engine::player::throw_velocity(g_items[item].thrown, to, drawn, vel);
        const uint32_t id = g_world.drops().throw_point(g_items[item].id, head, from, vel, g_clock.seconds());
        if (id) g_world.drops().set_thrower(id, p.id);
    };
    g_server.asked = [](const sv::Request& q) { if (!g_guest) g_onlook.asked(q); };
    g_server.did = [](const sv::Request& q, const sv::Answer& a) { if (!g_guest) g_onlook.did(q, a); };
}
// Once a picture. BIOMES_NO_ONLOOK=1: none of it, to show what it is worth.
void onlook_frame(float dt) {
    static const bool off = std::getenv("BIOMES_NO_ONLOOK") != nullptr;
    if (off || !g_surv_ok || dt <= 0.0f) return;
    float ear[3];
    ear_position(ear);
    g_onlook.me = g_me.id;
    g_onlook.update(dt, ear, drawn_people(), g_guest ? &g_mirror->picture : nullptr);
}
// WHAT FRIENDS POINT OUT, until the map's script has taken it (engine.pings).
std::vector<engine::ui::PingView> g_pings;
engine::ui::PingView g_ping_last;            // for the tests, and how many there have been
int g_pings_seen = 0;
void ping_seen(int player, const float at[3]) {
    engine::ui::PingView v;
    v.player = player;
    v.x = at[0];
    v.z = at[2];
    const auto l = g_looks.all.find(player);
    if (l != g_looks.all.end()) v.name = l->second.is.name;
    if (g_pings.size() < 16) g_pings.push_back(v);
    g_ping_last = v;
    ++g_pings_seen;
}
void point_out(float x, float z) {
    if (!in_company()) return;
    sv::Request q = asking(sv::Ask::Ping, 0);
    q.point[0] = x;
    q.point[2] = z;
    ask(q, nullptr);
}
// Where friends are, for the map: all of them, near or far, but for those who would rather not.
std::vector<engine::ui::FriendView> friend_views() {
    std::vector<engine::ui::FriendView> out;
    for (const sv::Person& p : drawn_people()) {
        if (p.id == g_me.id || p.is.hidden) continue;
        engine::ui::FriendView v;
        v.id = p.id;
        v.name = p.is.name;
        v.x = p.at[0];
        v.z = p.at[2];
        v.yaw = p.yaw;
        out.push_back(v);
    }
    return out;
}

// The host's clock, as a guest has it.
double host_moment() { return g_mirror ? g_mirror->mirror.tracks.now() : 0.0; }
// Where one that this machine does not move is to be drawn, and as of when.
bool vessel_told(uint32_t id, sv::Tracks::Seen& at) {
    return g_guest ? g_mirror && g_mirror->mirror.tracks.drawn(sv::Place::Of::Vessel, id, at) : g_feed.bodies.vessel_drawn(id, at);
}
bool deck_place(uint32_t vessel, const float on[3], float at[3], float& yaw) { return g_rafts.deck(vessel, on, at, &yaw); }
void people_on_decks(float dt) { (g_copy_shown ? g_mirror->picture.people : g_people).decks(deck_place, dt); }

// The two halves of the queue, both in this program (docs/adr-036 phase 3).
void story_told(const sv::Event& e);
// Those who have joined, and all a host does for them (server/company.h).
sv::Company g_company;
void bolt_falls(float x, float z);
void onlook_setup();
void server_setup() {
    onlook_setup();
    {
        sv::Deeds::World w;
        w.world = &g_world; w.sim = &g_sim; w.builds = &g_structures; w.prefabs = &g_prefabs;
        w.mining = &g_mining; w.items = &g_items; w.clock = &g_clock;
        g_deeds.init(w);
        g_deeds.bolt = bolt_falls;
        g_deeds.built = [] { build_world_changed(); };
        g_deeds.seen = anybody_sees;
        g_deeds.arrived = [](const std::string& kind, uint32_t id, const float at[3]) { if (g_progress_ok) g_progress.creature_arrived(kind, id, at); };
    }
    {
        sv::Company::World w;
        w.world = &g_world; w.physics = &g_physics; w.sim = &g_sim; w.builds = &g_structures; w.mining = &g_mining; w.vessels = &g_rafts;
        w.items = &g_items; w.clock = &g_clock; w.host = &g_server; w.link = &g_link; w.feed = &g_feed; w.looks = &g_looks; w.lent = &g_lent;
        w.story = &g_story; w.script = &g_progress; w.script_on = &g_progress_ok; w.sites = &g_site_info; w.players = &g_players; w.me = g_me.id;
        g_company.wire(w);
        g_company.my_name = &g_char_name;
        g_company.tell = [](engine::player::Player& p, const std::string& s) { tell(p, s); };
        g_company.night_told = night_told;
        g_company.night_passes = night_goes;
    }
    g_server.rammed = [](uint32_t, const float at[3], float) { raft_splinters(at); };
    g_server.body = [](int id, sv::Host::Body& b) {
        const engine::player::Player* p = player_of(id);
        if (!p) return false;
        // Flying, or looking out of their own eyes, the camera is where they are.
        const bool eye = p == &g_me && (!g_walk || first_person());
        const float cam[3] = {g_camera.x, g_camera.y, g_camera.z};
        for (int k = 0; k < 3; ++k) { b.feet[k] = p->feet[k]; b.at[k] = eye ? cam[k] : p->feet[k]; }
        b.radius = g_physics.character_radius();
        return true;
    };
    g_server.frame_time = [] { return g_frame_t; };
    g_link.on_event = [](int id, const sv::Event& e) {
        if (e.tell == sv::Tell::Night) { if (g_guest) night_told(e.abed, e.wanted, e.passing); }
        else if (e.tell == sv::Tell::Ping) { if (g_guest) ping_seen(e.player, e.at); }
        else if (e.tell == sv::Tell::Story) { if (g_guest) story_told(e); }
        else if (e.tell == sv::Tell::Lean) { if (g_guest) g_own_logs.leant(e); }
        else if (e.tell == sv::Tell::Strike) { if (g_guest) g_renderer.summon_strike(e.at[0], e.at[2], 3.0f); }
        else if (g_mirror && id == (g_guest ? g_me.id : kMirrorId) && e.tell != sv::Tell::Arrived && e.tell != sv::Tell::Said && e.tell != sv::Tell::Save) g_mirror->mirror.hear(e);
        else if (e.tell == sv::Tell::Arrived) drop_arrived(id, e);
        else if (e.tell == sv::Tell::Said && g_guest) hud_say(e.text);
        else if (e.tell == sv::Tell::Save && g_guest) guest_saves();
    };
    g_feed.init(world_stores(), g_link);
    g_feed.where = [](int id, float at[2]) {
        const engine::player::Player* p = id == kMirrorId ? &g_me : player_of(id);
        if (p) { at[0] = p->feet[0]; at[1] = p->feet[2]; }
        return p != nullptr;
    };
    g_link.on_places = [](int id, bool up, const sv::Places& p) {
        if (up) g_feed.bodies.take(id, p, g_feed.time());
        else if (g_mirror && id == (g_guest ? g_me.id : kMirrorId)) g_mirror->mirror.hear(p);
    };
    g_feed.people = [](std::vector<sv::Place>& out) {
        for (const engine::player::Player* p : g_players) {
            if (p->elsewhere) continue;
            out.push_back(body_place(*p));
            g_looks.set(p->id, person_state(*p), g_feed.time());
        }
    };
    if (!g_guest && std::string(GetCommandLineA()).find("--mirror") != std::string::npos) {
        g_mirror_checked = true;
        std::remove("build/mirror.txt");
        mirror_open();
        std::atexit(mirror_report);
    }
}
void mirror_step(float dt) {
    MirrorWorld& m = *g_mirror;
    if (g_mirror_checked) m.watch.note(world_stores(), g_feed);
    m.mirror.update(dt);
    if (g_mirror_checked && dt > 0.0f) m.watch.at(m.mirror.tracks, g_feed.time(), dt);
    if (!g_copy_want) return;
    m.whole_s = m.mirror.whole() && (m.whole_s > 0.0f || g_feed.owed(kMirrorId) == 0) ? m.whole_s + dt : 0.0f;
    m.picture.update(dt, float(m.mirror.play_time()));
    ++m.pictures;
}
// A frame of it, before the frame's steps: what has arrived is served now.
void link_frame(float t, float dt) {
    g_frame_t = t;
    if (g_guest) return;                     // his goes by the wall's clock (guest_frame)
    // Told of a world that stands still, before anybody is let into it.
    const bool catching = g_copy_want && dt <= 0.0f && !copy_whole();
    if (catching) dt = 1.0f / 60.0f;
    g_link.update(dt);
    g_feed.update(dt, world_stopped() || world_held() || catching ? 0.0f : g_clock.rate());
    g_company.elsewhere();
    g_company.senses(dt);
    if (g_mirror) mirror_step(dt);
    copy_switch();
    g_mirror_fed = true;
}
// A still has no frames of its own to be told in.
void copy_settle() {
    if (!g_copy_want) return;
    g_feed.rate = 1.0e9f;
    const double t0 = engine::startup_now_ms();
    int n = 0;
    for (; n < 4000 && !copy_caught_up(); ++n) link_frame(g_frame_t, 0.0f);
    if (FILE* f = std::fopen("build/startup.txt", "a")) {
        std::fprintf(f, "           drawing a copy: %s after %d frames of being told, %.1f s\n", g_copy_shown ? "all of it" : "GAVE UP", n,
                     (engine::startup_now_ms() - t0) * 0.001);
        std::fclose(f);
    }
    build_world_changed();
    build_lights_frame();
    felling_draw();
    const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
    publish_creatures(0.0f, from);
    thrown_lights();
}
// Most test modes step the world and never the queue: with --mirror the second world
// is told as they go all the same, not only of what is left at the end.
void mirror_frame(float dt) {
    if (g_guest) return;
    if (g_mirror && !g_mirror_fed) {
        g_link.update(dt);
        g_feed.update(dt, 0.0f);
        mirror_step(dt);
    }
    g_mirror_fed = false;
}

bool wear_player(engine::player::Player& p, float poise, float dx, float dz, float more = 0.0f);
// What is seen and heard of a blow that met something held up in its way.
void guard_shows(const engine::player::Player& p, Met met) {
    (&p == &g_me ? g_shows : g_onlook.shows).guarded(p.feet, p.yaw, met == Met::Parry);
}
// A CREATURE'S BLOW HAS FOUND SOMEBODY, and this is what it does to them: the machine that
// moves them runs it, the host's or their own (docs/adr-036 decision 4). `parry` is what
// theirs is worth, off the attacker's poise, for whoever keeps that.
Met take_blow(engine::player::Player& p, const engine::mobs::Combat::Blow& struck, float& parry) {
    engine::mobs::Combat::Blow b = struck;
    const auto& G = p.surv.tuning().guard;
    const Met met = meet_guard(p, b);
    engine::player::GuardStats with;
    guard_with(p, with);
    const bool shield = shield_on_arm(p) >= 0;
    const float builds = met == Met::Guard ? with.damage : 1.0f;
    if (met != Met::Body) {
        p.guard.knock = 0.0f;
        guard_shows(p, met);
        if (met == Met::Parry) {
            ++g_parries;
            parry = with.parry;
            return met;
        }
        ++g_blocks;
        // A shield takes what it stops, as a garment does.
        if (shield) p.surv.wear_garment(engine::player::kWearShield, struck.damage);
        else p.surv.wear_hand(G.wear);
    }
    // Through what they are wearing (Survival::hit). A falling tree is
    // NOT: its blow arrives a frame's growth at a time (felling.h), and
    // armour's curve taken off each slice would cancel a crushing weight.
    p.surv.hit(b.damage, b.types);
    const engine::mobs::CreatureKind& K = g_creature_table.kinds[size_t(b.kind)];
    afflict_player(p, K.attack.builds, builds * engine::damage_through(b.types, p.surv.takes()));
    // Poise holds, or it does not; only then is their wind knocked out too.
    const bool down = !p.surv.dead() && wear_player(p, b.poise, p.feet[0] - b.from[0], p.feet[2] - b.from[2],
                                                    met == Met::Guard ? G.poise : 0.0f);
    if (down) p.surv.drain(b.stamina);
    const bool held = met == Met::Guard && !down;      // its own sound has been made
    sv::Shows& shows = &p == &g_me ? g_shows : g_onlook.shows;
    const float* where = &p == &g_me ? nullptr : p.feet;
    if (&p != &g_me) { if (!held) { if (down) shows.staggered(where); else shows.hurt(where); } return met; }
    g_hurt = (std::max)(g_hurt, held ? 0.35f : 1.0f);
    if (held) return met;
    if (down) shows.staggered(where); else shows.hurt(where);
    hud_say(K.name + (!down ? " hits you" : met == Met::Guard ? " breaks your guard" : " staggers you"));
    return met;
}
// A leap comes down, on somebody or not.
void slam_shows(const float pos[3], float yaw) {
    const float at[3] = {pos[0] + 0.55f * std::sin(yaw), pos[1] + 0.05f, pos[2] + 0.55f * std::cos(yaw)};
    const float up[3] = {0.0f, 1.0f, 0.0f};
    g_renderer.emit_particles("dirt", at, up);
    g_renderer.emit_particles("dig_dust", at, up);
    sound("stomp", at);
}
// Everyone as a creature's blow finds them.
std::vector<engine::mobs::Combat::Target> blow_targets() {
    std::vector<engine::mobs::Combat::Target> out;
    for (const engine::player::Player* p : g_players) {
        engine::mobs::Combat::Target t;
        t.player = p->id;
        t.present = p->on_foot && !(g_surv_run && p->surv.dead());
        t.judges = t.present && asks_for_himself(*p);
        for (int k = 0; k < 3; ++k) t.feet[k] = p->feet[k];
        out.push_back(t);
    }
    return out;
}
bool sleeping();
void combat_frame(float dt) {
    // In a dodge's safe part no blow finds them at all.
    std::vector<engine::mobs::Combat::Target> marks = blow_targets();
    for (engine::mobs::Combat::Target& t : marks)
        t.present = t.present && g_surv_run && !dodge_safe(*player_of(t.player)) && !(g_server.night.passing() && g_server.night.lies(t.player)) &&
                    !(t.player == g_me.id && sleeping());
    g_sim.blows(dt, marks, [](const engine::mobs::Combat::Blow& struck) {
        // Somebody at another machine is not asked of here: their own has seen it land, or
        // not, and says so (Ask::Judge).
        engine::player::Player* p = player_of(struck.player);
        if (!g_surv_run || !p) return;
        float parry = 0.0f;
        const Met met = take_blow(*p, struck, parry);
        g_combat.met(met);
        if (met == Met::Parry) g_sim.parry(struck.id, parry, struck.from[0] - p->feet[0], struck.from[2] - p->feet[2]);
    });
    for (const engine::mobs::Combat::Slam& s : g_combat.take_slams()) slam_shows(s.pos, s.yaw);
    conditions_frame(dt);
    if (g_hurt > 0.0f) g_hurt = (std::max)(0.0f, g_hurt - dt / kHurtFade);
}

// What fell on the player: a trunk coming down, a log rolling into them.
// The damage is worked out where the blow is (felling.h) in the axe's own
// currency, so a crown that would take a sapling down takes them with it --
// which is the whole point, and why standing in the wrong place while a
// tree goes over is how people die in their first hour.
// WHAT THE PLAYER HAS BUILT THAT BURNS (ADR-010 decision 7). A piece with
// a `light` block owns a LocalLight for as long as it stands: a real
// point source with a shadow cube and a flicker, which is what a flame
// is and what the surface cache deliberately is not -- "a few rays a
// probe make a small bright thing noise, so a candle, a torch or a
// carried lantern stays a local light with its own shadow".
//
// Synced on the structures' own generation, like everything else that
// has to notice a placement: place, remove and damage are the only
// writers and each bumps it.
std::unordered_map<uint32_t, uint32_t> g_piece_light;   // piece id -> light id
void build_lights_frame() {
    if (!g_build_ok) return;
    // A fire going out, or fed, is not a placement: the fuel has a generation
    // of its own.
    const engine::build::Structures& S = drawn_builds();
    if (S.generation() == g_piece_light_gen && S.fuel_generation() == g_piece_light_fuel_gen) return;
    g_piece_light_gen = S.generation();
    g_piece_light_fuel_gen = S.fuel_generation();
    std::unordered_map<uint32_t, uint32_t> keep;
    const std::vector<engine::build::Placed>& ps = S.pieces();
    for (size_t i = 0; i < ps.size(); ++i) {
        const engine::build::Placed& q = ps[i];
        if (int(q.type) >= g_pieces.size()) continue;
        const engine::build::PieceDef& d = g_pieces[int(q.type)];
        if (!d.burns()) continue;
        if (d.fuelled() && q.out) continue;   // gone out: its light goes with it
        std::unordered_map<uint32_t, uint32_t>::iterator it = g_piece_light.find(q.id);
        if (it != g_piece_light.end()) {
            keep[q.id] = it->second;
            g_piece_light.erase(it);
            continue;
        }
        engine::LocalLight l;
        const float up[3] = {0.0f, d.light_height, 0.0f};
        engine::build::piece_point(q.pos, q.rot, up, l.pos);
        l.lumens = d.light_lumens;
        l.range = d.light_range;
        for (int k = 0; k < 3; ++k) l.color[k] = d.light_colour[k];
        l.flicker = d.light_flicker;
        l.shadow = d.light_shadow;
        l.bounce = d.light_bounce;
        keep[q.id] = g_renderer.add_light(l);
    }
    // Whatever is left in the old map belongs to a piece that has gone.
    for (std::unordered_map<uint32_t, uint32_t>::iterator it = g_piece_light.begin();
         it != g_piece_light.end(); ++it)
        g_renderer.remove_light(it->second);
    g_piece_light.swap(keep);
}

float g_felled_on[2] = {0.0f, 0.0f};      // damage off falling wood, for the tests: here, and as the host sees it on those elsewhere
void felling_hits_frame(float dt) {
    const std::vector<engine::TreeFelling::PlayerHit> hits = g_felling.player_hits();
    g_felling.clear_player_hits();
    for (engine::player::Player* p : g_players) {
        float dmg = 0.0f;
        int stage = 0;
        for (const engine::TreeFelling::PlayerHit& h : hits)
            if (h.player == p->id) { dmg += h.damage; stage = h.stage; }
        if (dmg <= 0.0f) { p->tree_quiet += dt; continue; }
        g_felled_on[asks_for_himself(*p) ? 1 : 0] += dmg;
        if (p->surv.dead() || asks_for_himself(*p)) continue;      // his own machine sees it fall (guest_struck)
        p->surv.damage(dmg);
        if (p == &g_me) g_hurt = 1.0f;
        // Blood at the chest. The HUD line is said once for a dozen frames of
        // one tree bearing down (below), but the BLEEDING is not one event --
        // it goes on as long as the weight does, which is what it should look
        // like; the per-kind budget is what stops it piling up.
        const float chest[3] = {p->feet[0], p->feet[1] + 1.2f, p->feet[2]};
        const float up2[3] = {0.0f, 1.0f, 0.0f};
        g_renderer.emit_particles("blood", chest, up2);
        // A tree bearing down on them hurts for a dozen frames running, and
        // that is ONE thing happening: the health goes every frame, the line
        // is said once.
        if (p->tree_quiet > 0.75f) tell(*p, stage == 0 ? "A falling tree hits you" : "A log hits you");
        p->tree_quiet = 0.0f;
    }
}

// A frame of the creatures: zones round the player wake and freeze, spawns
// come due on the game clock, the nearest are drawn.
// How far from this machine's player the ground is still collided with finely
// enough for a creature's body (the clipmap's LOD 0 and 1).
const float kGroundReach = 90.0f;
void creatures_frame(float dt, bool paused, float aspect) {
    people_frame(paused ? 0.0f : dt);
    if (!g_guest) onlook_frame(paused ? 0.0f : dt);       // his is by the wall's clock (guest_frame)
    if (!g_creatures_ok) return;
    const float player[3] = {g_walk ? g_feet[0] : g_camera.x, g_walk ? g_feet[1] : g_camera.y,
                             g_walk ? g_feet[2] : g_camera.z};
    const int steps = paused ? 0 : g_steps.take(dt);
    for (int s = 0; s < steps; ++s) {
        if (g_guest) {                       // nobody else's: only what he himself bleeds and burns
            const float h = float(engine::server::kStep);
            conditions_frame(h);
            if (g_hurt > 0.0f) g_hurt = (std::max)(0.0f, g_hurt - h / kHurtFade);
            continue;
        }
        engine::server::Simulation::Frame f;
        f.now = g_surv_ok ? g_clock.seconds() : double(g_renderer.time_of_day()) * 3600.0;
        // Round everyone; bodies only by those this machine has ground under.
        f.round.assign(1, std::array<float, 3>{{player[0], player[1], player[2]}});
        f.bodies = f.round;
        for (const engine::player::Player* p : g_players) {
            if (p == &g_me || !p->on_foot) continue;
            const std::array<float, 3> at = {{p->feet[0], p->feet[1], p->feet[2]}};
            f.round.push_back(at);
            if (std::hypot(at[0] - player[0], at[2] - player[2]) < kGroundReach || far_ground_at(at[0], at[2])) f.bodies.push_back(at);
        }
        f.players = minds_players();
        f.env = creature_env(g_camera, aspect);
        g_sim.step(f, combat_frame);
    }
    if (steps > 0 && !g_guest) g_deeds.run_arrivals();
    if (drawing_copy() && dt > 0.0f && g_surv_ok) creature_conditions_shown(dt);
    publish_creatures(dt, player);
}

// ---------------------------------------------------------------------------
// THROWING (docs/adr-027): the hand's half. The arithmetic is
// engine/player/throwing.h, what a throw is worth is the item's `throw` row,
// and the thing in the air is one more drop (Drops::Shape::Held), so physics,
// the sea, saving and E are the drop layer's. What is here is the aim, the
// arc, what a throw hits, and a thrown torch's light.
// ---------------------------------------------------------------------------

// The torch in the hand is the renderer's carried light.
void hand_light_sync() {
    const bool torch = g_surv.hand() == engine::player::ToolUse::Torch;
    if (torch == g_torch_in_hand) return;
    g_torch_in_hand = torch;
    g_renderer.set_carried_torch(torch);
}

// The item in the hand if it can be thrown, -1 if not.
int throwable_in_hand() {
    if (!g_surv_ok || g_surv.equipped() < 0) return -1;
    const engine::player::Slot& s = g_surv.inventory().at(g_surv.equipped());
    return !s.empty() && g_items[s.item].thrown.has ? s.item : -1;
}

// ... and the player is somewhere they could throw it from.
bool throw_ready() {
    return !g_dodge.on && !g_poise.staggered() && throwable_in_hand() >= 0 && g_walk && g_captured && !g_paused && !g_surv.dead() && !talk_open() &&
           !raft_aboard() && g_physics.medium() != engine::Medium::Swimming && g_world.drops().ready();
}

// ... and a left click alone throws it (its row's `quick`).
bool throw_quick_ready() { return throw_ready() && g_items[throwable_in_hand()].thrown.quick > 0.0f; }

bool thrown_meets(const float a[3], const float b[3], float pad, uint32_t& id, float at[3]);

// Where it leaves the hand and how fast: off the right shoulder, half a metre
// ahead, pulled back from any wall in the way so nothing is let go inside one.
// `converge`, for a throw with no arc to read: at the point under the crosshair
// rather than beside it by the width of a shoulder.
void throw_launch(const engine::player::ThrowStats& t, float charge, float from[3], float vel[3], bool converge = false) {
    float fwd[3], right[3], up[3], head[3];
    g_camera.basis(fwd, right, up);
    chop_origin(head);
    float d[3];
    for (int k = 0; k < 3; ++k) d[k] = right[k] * 0.28f + fwd[k] * 0.5f;
    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (float& x : d) x /= l;
    const float clear = 0.35f;   // about half its length
    float n[3];
    const float hit = g_physics.static_ray(head, d, l + clear, n);
    const float go = hit < 0.0f ? l : (std::max)(0.0f, hit - clear);
    for (int k = 0; k < 3; ++k) from[k] = head[k] + d[k] * go;
    if (converge) {
        // From level with the head on: what is behind the player is not aimed at.
        const float cam[3] = {g_camera.x, g_camera.y, g_camera.z};
        const float s0 = (std::max)(0.0f, (head[0] - cam[0]) * fwd[0] + (head[1] - cam[1]) * fwd[1] + (head[2] - cam[2]) * fwd[2]);
        float a[3], b[3], at = 40.0f;
        for (int k = 0; k < 3; ++k) { a[k] = cam[k] + fwd[k] * s0; b[k] = a[k] + fwd[k] * at; }
        const float solid = g_physics.point_ray(a, b, n);
        if (solid >= 0.0f) at = solid;
        for (float s = 0.0f; s < at; s += 1.0f) {
            float p[3], q[3], where[3];
            uint32_t who = 0;
            for (int k = 0; k < 3; ++k) { p[k] = a[k] + fwd[k] * s; q[k] = p[k] + fwd[k]; }
            if (thrown_meets(p, q, 0.0f, who, where)) { at = s + 0.5f; break; }
        }
        at = (std::max)(at, 4.0f);
        for (int k = 0; k < 3; ++k) fwd[k] = a[k] + fwd[k] * at - from[k];
        const float fl = std::sqrt(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
        for (float& x : fwd) x /= fl;
    }
    engine::player::throw_velocity(t, fwd, charge, vel);
}
const float kThrownR = sv::Thrown::kWide, kPointR = sv::Thrown::kPoint;

// The first creature a thing going from a to b meets, and where: asked of
// the arc while aiming and of the throw as it flies, so they agree.
bool thrown_meets(const float a[3], const float b[3], float pad, uint32_t& id, float at[3]) {
    return g_creatures_ok && g_thrown.meet(a, b, pad, id, at);
}

// THE ARC of a throw from `from` at `vel`: where it goes until it first meets
// something solid, a creature, or the water. The last point is the end. What is
// swept is the thing in hand, turning as the throw will turn it. With a
// `reach`, that of the POINT of a thing flying point first, swept from the head
// on its first step as the throw's is.
// The turn a throw leaves the hand at, and its spin (world, rad/s): end over
// end, forwards. throw_release and the arc both ask here.
void throw_turn(const engine::player::ThrowStats& t, float rot[4], float spin[3]) {
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float yaw = g_camera.yaw;
    rot[0] = rot[2] = 0.0f;
    rot[1] = std::sin(yaw * 0.5f);
    rot[3] = std::cos(yaw * 0.5f);
    for (int k = 0; k < 3; ++k) spin[k] = -right[k] * t.spin;
}
struct ThrowArc { std::vector<float> p; float end[3] = {0, 0, 0}; bool landed = false; uint32_t creature = 0; };
void throw_arc(const float from[3], const float vel[3], ThrowArc& out, float reach = 0.0f) {
    out = ThrowArc();
    float p[3], v[3], mid[3];
    for (int k = 0; k < 3; ++k) { p[k] = mid[k] = from[k]; v[k] = vel[k]; }
    if (reach > 0.0f) chop_origin(p);
    out.p.insert(out.p.end(), p, p + 3);
    const engine::SeaParams& sea = g_physics.sea();
    const int item = throwable_in_hand();
    float rot0[4] = {0, 0, 0, 1}, spin[3] = {0, 0, 0};
    if (item >= 0) throw_turn(g_items[item].thrown, rot0, spin);
    const float rate = std::sqrt(spin[0] * spin[0] + spin[1] * spin[1] + spin[2] * spin[2]);
    for (int i = 0; i < 120 && !out.landed; ++i) {   // four seconds, two physics steps a ray
        float q[3] = {p[0], p[1], p[2]};
        if (reach > 0.0f) {
            engine::player::throw_step_point(mid, v, engine::PhysicsWorld::kGravity, 1.0f / 30.0f);
            engine::player::throw_tip(mid, v, reach, q);
        } else {
            for (int s = 0; s < 2; ++s) engine::player::throw_step(q, v, engine::PhysicsWorld::kGravity, 1.0f / 60.0f);
        }
        float d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l < 1e-5f) break;
        for (float& x : d) x /= l;
        // ITS OWN SHAPE, turned as it will be half way through this step: a
        // line slid past slopes that half a metre of tumbling torch clips, and
        // a 20 cm ball ended the arc on trunks it goes by, since end over end
        // it is long up and down and 3 cm across.
        float n[3], hit;
        if (reach > 0.0f) hit = g_physics.point_ray(p, q, n);
        else {
            const float half = 0.5f * rate * (float(i) + 0.5f) / 30.0f, s = rate > 0.0f ? std::sin(half) / rate : 0.0f;
            const float a[4] = {spin[0] * s, spin[1] * s, spin[2] * s, std::cos(half)};
            const float r[4] = {a[3] * rot0[0] + a[0] * rot0[3] + a[1] * rot0[2] - a[2] * rot0[1],
                                a[3] * rot0[1] - a[0] * rot0[2] + a[1] * rot0[3] + a[2] * rot0[0],
                                a[3] * rot0[2] + a[0] * rot0[1] - a[1] * rot0[0] + a[2] * rot0[3],
                                a[3] * rot0[3] - a[0] * rot0[0] - a[1] * rot0[1] - a[2] * rot0[2]};
            hit = item >= 0 ? g_world.drops().held_sweep(g_items[item].id, p, r, d, l) : -1.0f;
        }
        if (hit >= 0.0f) {
            for (int k = 0; k < 3; ++k) q[k] = p[k] + d[k] * hit;
            out.landed = true;
        }
        float at[3];
        if (thrown_meets(p, q, reach > 0.0f ? kPointR : kThrownR, out.creature, at)) out.landed = true;
        else if (sea.on && p[1] >= sea.level && q[1] < sea.level) {
            const float f = (p[1] - sea.level) / (p[1] - q[1]);
            for (int k = 0; k < 3; ++k) q[k] = p[k] + (q[k] - p[k]) * f;
            out.landed = true;
        }
        out.p.insert(out.p.end(), q, q + 3);
        for (int k = 0; k < 3; ++k) p[k] = q[k];
    }
    for (int k = 0; k < 3; ++k) out.end[k] = p[k];
}

// The arc as the build layer's marks: evenly spaced dots, and a lit ring where
// it ends (one lit dot was lost in the grass).
void throw_arc_marks(const ThrowArc& a, engine::build::Ghost& g) {
    g = engine::build::Ghost();
    g.arc = true;
    float total = 0.0f;
    const size_t n = a.p.size() / 3;
    auto seg = [&](size_t i) {
        const float *u = &a.p[i * 3], *w = u + 3;
        return std::sqrt((w[0] - u[0]) * (w[0] - u[0]) + (w[1] - u[1]) * (w[1] - u[1]) + (w[2] - u[2]) * (w[2] - u[2]));
    };
    for (size_t i = 0; i + 1 < n; ++i) total += seg(i);
    const int kRing = 10;
    const int most = engine::build::Ghost::kMaxMarks - kRing;
    const float gap = (std::max)(0.6f, total / float(most));
    float next = 0.8f, s = 0.0f;       // none in the player's own face
    for (size_t i = 0; i + 1 < n; ++i) {
        const float l = seg(i);
        for (; next <= s + l && g.marks < most; next += gap) {
            const float f = l > 0.0f ? (next - s) / l : 0.0f;
            for (int k = 0; k < 3; ++k) g.mark_p[g.marks][k] = a.p[i * 3 + k] + (a.p[i * 3 + 3 + k] - a.p[i * 3 + k]) * f;
            ++g.marks;
        }
        s += l;
    }
    if (a.landed) {
        for (int i = 0; i < kRing; ++i) {
            const float t = 6.2831853f * float(i) / float(kRing);
            g.mark_p[g.marks][0] = a.end[0] + 0.35f * std::cos(t);
            g.mark_p[g.marks][1] = a.end[1];
            g.mark_p[g.marks][2] = a.end[2] + 0.35f * std::sin(t);
            g.mark_chosen[g.marks++] = true;
        }
    }
}

uint64_t g_thrown_hits = 0;                              // this session, for --throw-test
std::unordered_map<uint32_t, uint32_t> g_thrown_light;   // drop id -> light id

// THE ARM BEHIND A THROW AND A THRUST (docs/adr-030). A click starts it and
// the thing leaves the hand when the arm has come through (`left`, seconds);
// then the follow-through. Session state: nothing here is saved.
engine::player::ThrowArm& g_arm = g_me.arm;

bool throw_hand_empty() { return g_arm.follow >= 0.0f && g_arm.follow < 0.7f * g_arm.follow_s; }
bool throw_arm_busy() { return g_arm.on || g_arm.follow >= 0.0f; }

int held_tool(const engine::player::Player& p) {
    if (!g_surv_ok) return -1;
    const int slot = p.surv.equipped();
    if (!engine::player::Inventory::valid(slot)) return -1;
    const int it = p.surv.inventory().at(slot).item;
    return !p.surv.inventory().at(slot).empty() && g_items.valid(it) && g_items[it].kind == engine::player::ItemKind::Tool ? it : -1;
}
void what_at(const engine::player::Player& p, sv::Act& act, float& t, int& with) {
    act = sv::Act::None;
    t = 0.0f;
    with = -1;
    if (p.abed) { act = sv::Act::Abed; return; }
    if (p.poise.staggered()) return;
    if (p.dodge.on) {
        act = sv::Act::Dodge;
        t = p.dodge.t;
        const std::vector<engine::player::PlayerTuning::Load>& all = p.surv.tuning().loads;
        for (size_t i = 0; i < all.size(); ++i) if (&all[i] == &p.surv.load()) with = int(i);
        return;
    }
    if (p.guard.up) {
        act = sv::Act::Guard;
        t = (std::min)(p.guard.knock, sv::kActMost);
        return;
    }
    if ((p.bow.on || p.bow.recovering()) && g_items.valid(p.bow.item)) {
        act = p.bow.on ? sv::Act::Draw : sv::Act::Loosed;
        t = p.bow.on ? p.bow.draw : p.bow.after;
        with = p.bow.item;
        return;
    }
    const ThrowArm& arm = p.arm;
    if (arm.on && g_items.valid(arm.item)) {
        const engine::player::ThrowStats& s = g_items[arm.item].thrown;
        act = sv::Act::Throw;
        with = arm.item;
        if (const engine::Move* m = g_moves.find(s.move)) {
            if (arm.quick && arm.t < s.draw_s) t = -1.0f + (m->drawn + 1.0f) * arm.t / s.draw_s;
            else {
                const float from = arm.quick ? m->drawn : arm.u0, t0 = arm.quick ? s.draw_s : 0.0f;
                const float span = arm.len - t0;
                const float k = span > 1e-4f ? (arm.t - t0) / span : 1.0f;
                t = from * (1.0f - (k > 1.0f ? 1.0f : k));
            }
        }
        return;
    }
    if (arm.follow >= 0.0f) {
        act = sv::Act::Thrown;
        t = arm.follow;
        with = arm.item;
        return;
    }
    const int hand = held_tool(p);
    const bool aims = p.aim.aiming() && hand >= 0 && g_items[hand].thrown.has;
    if (p.swing.busy() && !(aims && p.swing.tool().move.empty())) {
        act = sv::Act::Swing;
        t = p.swing.time();
        with = hand;
    } else if (aims) {
        act = sv::Act::Aim;
        t = p.arm.draw;
        with = hand;
    } else if (p.flinched < 0.5f) {
        act = sv::Act::Flinch;
        t = p.flinched;
    }
}

const engine::Move* move_of(sv::Act act, float t, int with, int shield, float& u) {
    const bool has = g_items.valid(with);
    switch (act) {
    case sv::Act::Guard:     // knocked back in a twentieth of a second, and up again over a quarter
        u = t < 0.05f ? 0.4f * t / 0.05f : (std::max)(0.0f, 0.4f * (1.0f - (t - 0.05f) / 0.25f));
        return g_moves.find(shield >= 0 ? g_items[shield].wear.shield.move : g_items.tuning.guard.move);
    case sv::Act::Draw: case sv::Act::Loosed: {
        const engine::Move* m = has ? g_moves.find(g_items[with].bow.move) : nullptr;
        if (m) u = act == sv::Act::Draw ? -1.0f + (m->drawn + 1.0f) * t : t / g_items[with].bow.recover_s;
        return m;
    }
    case sv::Act::Throw:
        u = t;
        return has ? g_moves.find(g_items[with].thrown.move) : nullptr;
    case sv::Act::Thrown: {
        const float follow = has ? g_items[with].thrown.recover_s : 0.0f;
        u = follow > 1e-4f ? (std::min)(1.0f, t / follow) : 1.0f;
        return has ? g_moves.find(g_items[with].thrown.move) : nullptr;
    }
    case sv::Act::Swing: {
        const engine::player::ToolStats& s = has ? g_items[with].tool : g_items.tuning.fist;
        if (s.move.empty()) return nullptr;
        u = engine::strike_u(t, s.impact_s, s.recover_s);
        return g_moves.find(s.move);
    }
    case sv::Act::Aim: {
        const engine::Move* m = has ? g_moves.find(g_items[with].thrown.move) : nullptr;
        if (m) u = -1.0f + (m->drawn + 1.0f) * t;
        return m;
    }
    default: return nullptr;
    }
}
const engine::Move* move_now(float& u) {
    if (g_poise.staggered()) {
        u = g_poise.u();
        return g_moves.find(g_surv.tuning().poise.moves[g_poise.fore ? 1 : 0]);
    }
    sv::Act act;
    float t = 0.0f;
    int with = -1;
    what_at(g_me, act, t, with);
    return move_of(act, t, with, act == sv::Act::Guard ? shield_on_arm(g_me) : -1, u);
}

// The body goes with the look until the blow or the throw has gone.
bool move_faces() {
    float u = 1.0f;
    return !g_swing.busy() && !g_poise.staggered() && move_now(u) && u < 0.35f;   // a swing has its own rule, swing_locked
}

// A THRUST CARRIES THE BODY (moves.json `travel`): the way it covers between
// this frame's start and end, whatever the frame rate, as a speed along the
// look. A walk that is already that fast forward gets none on top; one going
// backwards is still carried. Not over an edge, in the water or off the ground.
void lunge_frame(float dt, float& vx, float& vz) {
    g_lunge_speed = g_poise.staggered() ? std::sqrt(vx * vx + vz * vz) : 0.0f;   // its step back is no stride
    if (dt <= 1e-5f || g_poise.staggered() || !g_swing.busy() || g_swing.tool().move.empty()) return;
    const engine::player::ToolStats& t = g_swing.tool();
    const engine::Move* m = g_moves.find(t.move);
    if (!m || !m->track[engine::kMvTravel].has() || !g_physics.character_supported() || g_physics.character_held() ||
        g_physics.medium() == engine::Medium::Swimming)
        return;
    const float a = m->travel(engine::strike_u(g_swing.time(), t.impact_s, t.recover_s));
    const float b = m->travel(engine::strike_u(g_swing.time() + dt, t.impact_s, t.recover_s));
    const float dx = std::sin(swing_yaw()), dz = std::cos(swing_yaw());
    const float walk = (std::max)(0.0f, vx * dx + vz * dz);
    const float add = (b - a) / dt * (g_crouch ? 0.5f : 1.0f) - walk;
    if (add <= 0.0f) return;
    const float foot[3] = {g_feet[0] + dx * 0.55f, g_feet[1] + 0.6f, g_feet[2] + dz * 0.55f}, down[3] = {0.0f, -1.0f, 0.0f};
    int prop = 0;
    if (g_physics.probe_ray(foot, down, 1.9f, prop) < 0.0f) return;
    vx += dx * add;
    vz += dz * add;
    g_lunge_speed = add;
}

// A SWING COMMITS (docs/adr-031). Its direction is the look's on the press and
// its tool says how long the body is not the player's.
bool  swing_locked() { return g_walk && g_swing.locked(); }
bool  body_locked() { return abed() || swing_locked() || g_dodge.on || g_poise.staggered(); }
float swing_yaw() { return g_swing.aimed() ? g_swing.aim_yaw() : g_camera.yaw; }
float swing_pitch() { return g_swing.aimed() ? g_swing.aim_pitch() : g_camera.pitch; }
// ... and its feet: not a swimmer's, a passenger's or a held body's.
bool swing_holds_feet() {
    return swing_locked() && g_physics.medium() != engine::Medium::Swimming && !g_physics.character_held() && !raft_aboard();
}

bool feet_held() { return abed() || swing_holds_feet() || g_dodge.on || g_poise.staggered(); }

// What somebody would guard with: null for bare hands, the hammer and the
// jackhammer, and for what the right button aims (the spear, the torch).
const engine::player::ToolStats* guard_tool(const engine::player::Player& p) {
    if (!g_surv_ok) return nullptr;
    const int slot = p.surv.equipped();
    if (!engine::player::Inventory::valid(slot)) return nullptr;
    const engine::player::Slot& s = p.surv.inventory().at(slot);
    if (s.empty() || !g_items.valid(s.item)) return nullptr;
    const engine::player::ItemDef& d = g_items[s.item];
    return engine::player::swings(d.use) && !d.thrown.has ? &d.tool : nullptr;
}
int shield_on_arm(const engine::player::Player& p) {
    if (!g_surv_ok) return -1;
    const int it = p.surv.worn(engine::player::kWearShield);
    if (it < 0 || p.surv.broken(it, p.surv.worn_wear(engine::player::kWearShield))) return -1;
    if (&p == &g_me ? g_physics.medium() == engine::Medium::Swimming : p.swimming) return -1;
    const int slot = p.surv.equipped();
    if (!engine::player::Inventory::valid(slot) || p.surv.inventory().at(slot).empty()) return it;
    const engine::player::ItemDef& d = g_items[p.surv.inventory().at(slot).item];
    return d.kind == engine::player::ItemKind::Tool && d.hands == engine::player::kHandsTwo ? -1 : it;
}
// Drawn on the forearm, or slung on the back while the hands are both busy.
void place_shield(bool show) {
    const int sh = show && !abed() && g_surv_ok ? g_surv.shown(engine::player::kWearShield) : -1;
    const int model = sh >= 0 && size_t(sh) < g_held_models.size() ? g_held_models[size_t(sh)] : -1;
    float place[12];
    const bool on = model >= 0 && g_anim.shield_matrix(g_feet, g_char_yaw, shield_on_arm(g_me) < 0, place);
    g_renderer.character().set_shield(on ? model : -1, on ? place : nullptr);
}
bool guard_with(const engine::player::Player& p, engine::player::GuardStats& g) {
    const int sh = shield_on_arm(p);
    if (sh >= 0) {
        // Not with the hammer or the jackhammer: the right button is theirs.
        const engine::player::ToolUse u = p.surv.hand();
        if (u == engine::player::ToolUse::Hammer || u == engine::player::ToolUse::Dig) return false;
        g = g_items[sh].wear.shield.guard;
        return true;
    }
    const engine::player::ToolStats* w = guard_tool(p);
    if (w) g = w->guard;
    return w != nullptr;
}
// Can this machine's player have one up? Never through anything the body is
// committed to; `running`: a sprint drops it.
bool guard_ready(bool running) {
    engine::player::GuardStats any;
    return g_walk && g_captured && !g_paused && g_surv_run && !g_surv.dead() && !running && !body_locked() && !throw_arm_busy() &&
           !talk_open() && !raft_aboard() && !g_physics.character_held() && g_physics.medium() != engine::Medium::Swimming &&
           guard_with(g_me, any);
}
void guard_frame(float dt, bool running) {
    if (!g_captured) g_guard.release();      // the button went up over a panel
    if (g_guard.update(dt, guard_ready(running), g_surv.tuning().guard.again_s))
        g_anim.set_action_time(-1.0f);       // out of what is left of a swing's clip
}

// A CREATURE'S BLOW MEETS A GUARD, anybody's: what is left of it, in `b`, and how.
// The player struck is who judges it (docs/adr-036 decision 4), so all this asks
// is what they are doing and where the blow came from.
Met meet_guard(engine::player::Player& p, engine::mobs::Combat::Blow& b) {
    engine::player::GuardStats w;
    const auto& G = p.surv.tuning().guard;
    if (!p.guard.up || !guard_with(p, w) || !engine::player::Guard::covers(p.yaw, b.from[0] - p.feet[0], b.from[2] - p.feet[2], G.arc_deg)) return Met::Body;
    if (p.guard.parries(G.parry_s)) return Met::Parry;
    if (!p.surv.spend(G.stamina * w.stamina * b.damage)) return Met::Body;      // no strength left to hold it
    b.damage *= w.damage;
    b.poise *= w.poise;
    return Met::Guard;
}

// A creature's blow on the player's poise (docs/adr-033), going the way
// (dx, dz). Broken: a swing not yet landed, a throw drawn or a dodge ending is
// lost, and commit_frame carries the body its step. True if it staggered them.
// Not afloat, in the air or at a helm: there is no footing to lose. `more`: poise
// on top of the body's, a guard's.
bool wear_player(engine::player::Player& p, float poise, float dx, float dz, float more) {
    // What this machine's physics and animator know, they know of its own player.
    const bool here = &p == &g_me;
    if (!p.on_foot) return false;
    if (here && (!g_physics.character_supported() || g_physics.medium() == engine::Medium::Swimming ||
                 g_physics.character_held() || raft_aboard()))
        return false;
    const auto& P = p.surv.tuning().poise;
    if (!p.poise.blow(poise, p.surv.poise_max() + more, P.stagger_s, P.immune_s)) {
        if (here && !p.guard.up && !body_locked() && !g_swing.busy() && !throw_arm_busy() && !g_throw.aiming()) g_anim.trigger_action("Hit_Chest", 0.0f);
        p.flinched = 0.0f;
        return false;
    }
    const float l = std::sqrt(dx * dx + dz * dz);
    p.poise.struck(l > 1e-4f ? dx / l : -std::sin(p.yaw), l > 1e-4f ? dz / l : -std::cos(p.yaw),
                   std::sin(p.yaw), std::cos(p.yaw));
    p.swing.clear();
    p.guard.lower();
    p.bow = engine::player::BowDraw();
    if (here) g_anim.set_action_time(-1.0f);
    p.aim.cancel();
    p.arm = ThrowArm();
    if (p.dodge.on) {
        const float again = p.dodge.how.again_s;
        p.dodge = DodgeRun();
        p.dodge.again = again;
    }
    p.stagger_strike = false;
    return true;
}
bool wear_player(float poise, float dx, float dz) { return wear_player(g_me, poise, dx, dz); }

// The way the body had on the press: on the ground it runs out over a tenth of
// a second or so, in the air it carries on until the feet are down.
const float kCommitSkid = 0.10f;
float (&g_walk_v)[2] = g_me.walk_v;      // what was last asked of physics
float (&g_commit_v)[2] = g_me.commit_v;
void commit_frame(float dt, float& vx, float& vz, bool& jump) {
    const bool was = g_poise.staggered();
    const float u0 = g_poise.u();
    g_poise.update(dt, g_surv.tuning().poise.back_s);
    if (was) {
        // Knocked a step the way the blow went, most of it at once; not off an edge.
        auto way = [](float u) { u = (std::min)(1.0f, u / 0.6f); return u * (2.0f - u); };
        float v = dt > 1e-5f ? g_surv.tuning().poise.step_m * (way(g_poise.u()) - way(u0)) / dt : 0.0f;
        const float foot[3] = {g_feet[0] + g_poise.dir[0] * 0.55f, g_feet[1] + 0.6f, g_feet[2] + g_poise.dir[1] * 0.55f};
        const float down[3] = {0.0f, -1.0f, 0.0f};
        int prop = 0;
        if (g_physics.probe_ray(foot, down, 1.9f, prop) < 0.0f) v = 0.0f;
        vx = g_walk_v[0] = g_poise.dir[0] * v;
        vz = g_walk_v[1] = g_poise.dir[1] * v;
        jump = false;
        if (g_physics.medium() == engine::Medium::Swimming || g_physics.character_held()) g_poise.left = 0.0f;
        return;
    }
    if (g_dodge.on) {
        // Fastest as it goes, down to about a jog as the feet come under again:
        // the way covered from here to the end of this frame, as a speed.
        const auto& d = g_dodge.how;
        auto way = [](float u) { u = (std::min)(1.0f, u); return u * (1.35f - 0.35f * u); };
        const float v = dt > 1e-5f ? g_dodge.dist * (way((g_dodge.t + dt) / d.time_s) - way(g_dodge.t / d.time_s)) / dt : 0.0f;
        vx = g_walk_v[0] = g_dodge.dir[0] * v;
        vz = g_walk_v[1] = g_dodge.dir[1] * v;
        jump = false;
        g_dodge.t += dt;
        if (g_dodge.t >= d.time_s || g_physics.medium() == engine::Medium::Swimming || g_physics.character_held()) {
            g_dodge.on = false;
            g_dodge.again = d.again_s;
        }
        return;
    }
    if (!swing_holds_feet()) {
        g_walk_v[0] = vx;
        g_walk_v[1] = vz;
        return;
    }
    if (g_physics.character_supported())
        for (float& v : g_commit_v) v *= std::exp(-dt / kCommitSkid);
    vx = g_commit_v[0];
    vz = g_commit_v[1];
    jump = false;
}

// Is a creature's blow going through the player this moment?
bool dodge_safe(const engine::player::Player& p) {
    const auto& d = p.dodge.how;
    return p.dodge.on && p.dodge.t >= d.safe_s[0] && p.dodge.t < d.safe_s[1];
}

// Its clip, and how far into it.
const char* dodge_clip(float& t) {
    const auto& d = g_dodge.how;
    t = d.clip_s[0] + (d.clip_s[1] - d.clip_s[0]) * (std::min)(1.0f, g_dodge.t / d.time_s);
    return d.clip.c_str();
}

float run_share() { return g_surv_ok ? g_surv.load().speed * g_surv.hand_speed() : 1.0f; }
float jog_speed() { return kJogSpeed * run_share(); }
float sprint_speed() { return kSprintSpeed * run_share(); }

// CROUCH, JUDGED (docs/adr-032), with (wx, wz) the way the player is asking to
// go and `speed` what they would go at. At a jog or faster, standing, it is a
// dodge that way; still, slow or already crouched it is the crouch it always
// was. A dodge pressed while committed to a swing is kept for a moment and goes
// as the swing lets go -- cutting the rest of its recovery short.
void dodge_frame(float dt, float wx, float wz, float speed) {
    const auto& d = g_surv.load().dodge;
    if (!g_dodge.on) g_dodge.again = (std::max)(0.0f, g_dodge.again - dt);
    g_dodge.want = (std::max)(0.0f, g_dodge.want - dt);
    const float l = std::sqrt(wx * wx + wz * wz);
    const bool land = g_walk && !raft_aboard() && !g_physics.character_held() && g_physics.medium() != engine::Medium::Swimming;
    const bool fast = g_surv_ok && l > 0.1f && speed > 0.9f * jog_speed() && !g_crouch;
    if (g_dodge.pressed) {
        g_dodge.pressed = false;
        if (land && fast) g_dodge.want = 0.3f + dt;
        else if (land && !body_locked()) g_crouch = !g_crouch;
    }
    // The end of a stagger may be rolled out of (docs/adr-033).
    const bool out = g_poise.staggered() && g_poise.left <= g_surv.tuning().poise.dodge_cut_s;
    if (g_dodge.want <= 0.0f || !land || !fast || (body_locked() && !out) || g_dodge.again > 0.0f || g_arm.on ||
        !g_physics.character_supported())
        return;
    g_dodge.want = 0.0f;
    if (g_surv_run && !g_surv.spend(d.stamina)) { hud_say("Too tired to dodge"); return; }
    g_poise.left = 0.0f;
    g_swing.clear();
    g_anim.set_action_time(-1.0f);
    g_throw.cancel();
    g_archer.down();
    g_dodge = DodgeRun();
    g_dodge.on = true;
    {   // a roll beats some of the fire out
        float& fire = g_player_afflicted.a.left[engine::kBurning];
        fire = (std::max)(0.0f, fire - g_items.conditions.burn_roll_s);
    }
    g_dodge.dir[0] = wx / l;
    g_dodge.dir[1] = wz / l;
    g_dodge.yaw = std::atan2(wx, wz);
    g_dodge.how = d;
    g_dodge.dist = speed > 0.5f * (jog_speed() + sprint_speed()) ? d.sprint_m : d.jog_m;
    g_shows.leapt(g_feet);
}

// The player's swing begun: its clock, its aim, and its clip or its move.
void start_swing(const engine::player::ToolStats& tool) {
    if (!g_swing.begin(tool) || !g_walk) return;
    g_guard.lower();
    g_swing.aim(g_camera.yaw, g_camera.pitch);
    g_commit_v[0] = g_walk_v[0];
    g_commit_v[1] = g_walk_v[1];
    g_char_yaw = g_camera.yaw;
    if (tool.move.empty() || !g_moves.find(tool.move)) g_anim.trigger_action(tool.anim.c_str(), tool.anim_s);
}

// LET GO. The thing leaves the bag and flies; another of the same in the bag
// comes to hand, so a bundle of torches can be thrown one after another. The
// drop's id, 0 if nothing was thrown.
// `charge` under 0: what the aim has reached. `paid`: its stamina went on the click.
uint32_t throw_release(bool quick = false, float charge = -1.0f, bool paid = false) {
    const int item = throwable_in_hand();
    if (item < 0) return 0;
    const engine::player::ThrowStats t = g_items[item].thrown;
    if (!paid && g_surv_run && !g_surv.spend(t.stamina * named_skill_effect(t.use_skill, engine::player::Effect::StaminaMult))) {
        hud_say("Too tired to throw");
        return 0;
    }
    float from[3], vel[3], rot[4], spin[3];
    throw_launch(t, quick ? engine::player::charge_for(t, t.quick) : (charge < 0.0f ? g_throw.charge() : charge), from, vel, quick);
    throw_turn(t, rot, spin);
    float head[3];
    chop_origin(head);
    engine::Drops& D = g_world.drops();
    if (g_guest) {
        // Asked for as it leaves the hand; refused, it is still in the bag.
        sv::Request q = asking(sv::Ask::Throw, 0);
        q.item = item;
        q.count = g_items[item].use == engine::player::ToolUse::Torch ? 1 : 0;
        q.wear = g_surv.inventory().at(g_surv.equipped()).wear;
        for (int k = 0; k < 3; ++k) { q.point[k] = from[k]; q.vel[k] = vel[k]; q.spin[k] = spin[k]; }
        for (int k = 0; k < 4; ++k) q.rot[k] = rot[k];
        ask(q, [q](const sv::Answer& a) { if (!a.ok) g_surv.give(q.item, 1, q.wear); });
    }
    const uint32_t id = g_guest ? ~0u : t.point ? D.throw_point(g_items[item].id, head, from, vel, g_clock.seconds())
                                : D.throw_held(g_items[item].id, from, rot, vel, spin,
                                               g_items[item].use == engine::player::ToolUse::Torch, g_clock.seconds());
    if (!id) return 0;
    g_throw_wait = t.recover_s;
    const int slot = g_surv.equipped();
    D.set_wear(id, g_surv.inventory().at(slot).wear);
    D.set_thrower(id, g_me.id);
    g_surv.inventory().take(slot, 1);
    g_thrown_from[g_items[item].id] = slot;
    if (g_surv.inventory().at(slot).empty()) {
        g_surv.use_slot(slot);           // an empty slot in hand: hands empty
        equip_from_bag(item);
    }
    hand_light_sync();
    g_throw.cancel();
    if (g_walk) {
        g_char_yaw = g_camera.yaw;
        if (!g_moves.find(t.move)) g_anim.trigger_action(t.anim.c_str(), t.anim_s);
    }
    g_arm = ThrowArm();
    if (g_moves.find(t.move)) {
        g_arm.follow = 0.0f;
        g_arm.follow_s = t.recover_s;
        g_arm.move = t.move;
        g_arm.item = item;
    }
    g_shows.threw(from);
    return id;
}

// The click: the arm starts, or with no move the thing goes at once.
void throw_begin(bool quick) {
    const int item = throwable_in_hand();
    if (item < 0) return;
    const engine::player::ThrowStats& t = g_items[item].thrown;
    const engine::Move* m = g_moves.find(t.move);
    if (!m) { throw_release(quick); return; }
    if (g_surv_run && !g_surv.spend(t.stamina * named_skill_effect(t.use_skill, engine::player::Effect::StaminaMult))) {
        hud_say("Too tired to throw");
        return;
    }
    const float draw = quick ? 0.0f : g_arm.draw;
    g_arm = ThrowArm();
    g_arm.on = true;
    g_arm.quick = quick;
    g_arm.item = item;
    g_arm.draw = draw;
    g_arm.charge = g_throw.charge();
    g_arm.u0 = -1.0f + (m->drawn + 1.0f) * draw;
    // Clicked before the arm was half way back, it gets there first.
    g_arm.len = t.release_s + (quick ? t.draw_s : (std::max)(0.0f, 0.5f - draw) * t.draw_s);
}

// A frame of the AIM: the strength building, the arc, and the click.
void throw_frame(float dt) {
    static bool drawn = false;
    if (g_throw.aiming() && !throw_ready()) g_throw.cancel();
    g_throw_wait = (std::max)(0.0f, g_throw_wait - dt);
    if (g_arm.follow >= 0.0f) {
        g_arm.follow += dt;
        if (g_arm.follow >= g_arm.follow_s) g_arm = ThrowArm();
    }
    if (g_arm.on) {
        g_arm.t += dt;
        // Put away, or no longer somewhere it can be thrown from: it is not.
        if (!throw_ready() || throwable_in_hand() != g_arm.item) g_arm = ThrowArm();
        else if (g_arm.t >= g_arm.len) throw_release(g_arm.quick, g_arm.charge, true);
    } else if (g_throw.aiming()) {
        const engine::player::ThrowStats& t = g_items[throwable_in_hand()].thrown;
        g_throw.update(dt, t.charge_s);
        // THE ARM DRAWS WITH THE STRENGTH, up and half way back at once.
        if (!throw_arm_busy() && !g_swing.busy()) {
            const float want = 0.5f + 0.5f * g_throw.charge(), step = t.draw_s > 1e-3f ? dt / t.draw_s : 1.0f;
            g_arm.draw += (std::max)(-step, (std::min)(step, want - g_arm.draw));
        }
        if (g_want_throw && g_throw_wait <= 0.0f) throw_begin(false);
    } else {
        g_arm.draw = 0.0f;
        if (g_want_quick && throw_quick_ready() && g_throw_wait <= 0.0f && !g_swing.busy()) throw_begin(true);
    }
    g_want_throw = g_want_quick = false;
    const bool show = g_throw.aiming() && !g_arm.on && g_items[throwable_in_hand()].thrown.arc;
    if (show) {
        float from[3], vel[3];
        throw_launch(g_items[throwable_in_hand()].thrown, g_throw.charge(), from, vel);
        ThrowArc a;
        const engine::player::ItemDef& d = g_items[throwable_in_hand()];
        throw_arc(from, vel, a, d.thrown.point ? g_world.drops().held_reach(d.id) : 0.0f);
        engine::build::Ghost g;
        throw_arc_marks(a, g);
        g_renderer.set_ghost(&g);
    } else if (drawn) {
        g_renderer.set_ghost(nullptr);
    }
    drawn = show;
}

// The light of every burning thing lying or flying about, at its own head.
// It never goes into the surface cache (LocalLight::bounce): it moves.
void thrown_lights() {
    std::unordered_map<uint32_t, uint32_t> keep;
    for (const engine::Drops::Drop& d : drawn_drops().drops()) {
        if (d.shape != engine::Drops::Shape::Held || !d.lit || d.going) continue;
        const int it = g_items.find(d.item);
        if (it < 0 || size_t(it) * 3 + 2 >= g_thrown_mid.size()) continue;
        float fp[3], at[3], pos[3], rot[4];
        drawn_drops().drawn(d, pos, rot);
        engine::held_flame_point(g_items[it].held, fp);
        for (int k = 0; k < 3; ++k) fp[k] -= g_thrown_mid[size_t(it) * 3 + size_t(k)];
        engine::build::piece_point(pos, rot, fp, at);
        at[1] += kTorchFlameAbove;
        const auto was = g_thrown_light.find(d.id);
        if (was != g_thrown_light.end() && g_renderer.move_light(was->second, at)) {
            keep[d.id] = was->second;
            g_thrown_light.erase(was);
            continue;
        }
        engine::LocalLight l = engine::make_torch();
        for (int k = 0; k < 3; ++k) l.pos[k] = at[k];
        l.bounce = false;
        keep[d.id] = g_renderer.add_light(l);
    }
    for (const auto& gone : g_thrown_light) g_renderer.remove_light(gone.second);
    g_thrown_light.swap(keep);
}

// TAKEN BACK BY COMING NEAR (a row's `auto_pickup`: a weapon thrown again and
// again): within a metre of the body, or pick-up reach if that is further, once
// its flight is over. Into the hand it left, if that is empty.
const float kThrownNear = 1.0f;
void thrown_reach(engine::player::Player& who) {
    if (!who.on_foot || who.surv.dead() || asks_for_himself(who)) return;
    float a[3], b[3], r;
    body_line(who, a, b, r);
    const float near_m = (std::max)(kThrownNear, g_skills_ok ? action_effect(who, engine::player::Action::Pickup,
                                                                          engine::player::Effect::RadiusM) : 0.0f);
    std::vector<std::pair<uint32_t, int> > got;
    for (const engine::Drops::Drop& d : g_world.drops().drops()) {
        if (d.shape != engine::Drops::Shape::Held || d.going || d.pulled || engine::Drops::untouched(d)) continue;
        if (d.thrower && d.thrower != who.id && (g_guest || player_of(d.thrower))) continue;   // theirs, to come back for
        const int it = g_items.find(d.item);
        if (it < 0 || !g_items[it].thrown.auto_pickup) continue;
        const float along[3] = {0.0f, g_world.drops().held_reach(d.item), 0.0f}, back[3] = {0.0f, -along[1], 0.0f};
        float p[3], q[3];
        engine::build::piece_point(d.pos, d.rot, along, p);
        engine::build::piece_point(d.pos, d.rot, back, q);
        if (engine::Drops::path_distance(p, q, a, b) - r <= near_m) got.push_back(std::make_pair(d.id, it));
    }
    for (const auto& g : got) {
        if (room_past_pulls(g.second, who) >= 1) pull_drop(g.first, 0, engine::Drops::PullBy::Thrown, who);
    }
}

// --- the bow -----------------------------------------------------------------
int bow_in_hand() {
    if (!g_surv_ok || g_surv.equipped() < 0) return -1;
    const engine::player::Slot& s = g_surv.inventory().at(g_surv.equipped());
    return !s.empty() && g_items[s.item].bow.has ? s.item : -1;
}
bool bow_ready() {
    return bow_in_hand() >= 0 && g_walk && g_captured && !g_paused && !g_surv.dead() && !body_locked() && !talk_open() &&
           !raft_aboard() && !g_physics.character_held() && g_physics.medium() != engine::Medium::Swimming && g_world.drops().ready();
}
// The left button down: an arrow on the string, if there is one and the strength.
void bow_press() {
    const int bow = bow_in_hand();
    g_archer.want = g_archer.recovering();      // held on, it is drawn as soon as the arm is back
    if (bow < 0 || !bow_ready() || g_archer.on || g_archer.recovering()) return;
    const engine::player::BowStats& b = g_items[bow].bow;
    const int arrow = g_items.find(b.ammo);
    if (g_surv.inventory().count_of(arrow) < 1) { hud_say("No " + lower_case(g_items[arrow].name) + "s"); return; }
    if (g_surv_run && !g_surv.spend(b.stamina)) { hud_say("Too tired to draw"); return; }
    g_archer.begin(bow);
    g_shows.drew(g_feet);
}
// It leaves aimed at the point under the crosshair, as fast as the string was back,
// and falls on the way. The machine it was loosed on says what it meets
// (docs/adr-036 decision 4), as with anything thrown. Its drop, or 0.
uint32_t bow_loose() {
    const engine::player::BowStats& b = g_items[g_archer.item].bow;
    const int arrow = g_items.find(b.ammo);
    const engine::player::ThrowStats& t = g_items[arrow].thrown;
    float from[3], vel[3], head[3];
    throw_launch(t, g_archer.draw, from, vel, true);
    chop_origin(head);
    engine::Drops& D = g_world.drops();
    if (g_guest) {
        // The host's hits; the one seen from here is this machine's own.
        sv::Request q = asking(sv::Ask::Throw, 0);
        q.item = arrow;
        for (int k = 0; k < 3; ++k) { q.point[k] = from[k]; q.vel[k] = vel[k]; }
        ask(q, [arrow](const sv::Answer& a) { if (!a.ok) g_surv.give(arrow, 1); });
    }
    const uint32_t id = D.throw_point(g_items[arrow].id, head, from, vel, g_clock.seconds());
    if (id) {
        g_surv.inventory().remove(arrow, 1);
        g_surv.wear_hand(b.wear);
        g_shows.loosed(from);
    }
    g_archer.loosed(b.recover_s);
    return id;
}
void archer_frame(float dt) {
    if (!g_archer.on) {
        g_archer.update(dt, 1.0f);
        if (g_archer.want && !g_archer.recovering()) bow_press();
        return;
    }
    const int bow = bow_in_hand();
    if (!bow_ready() || bow != g_archer.item) { g_archer.down(); return; }
    const engine::player::BowStats& b = g_items[bow].bow;
    if (g_archer.let_go) {
        if (g_archer.draw >= b.least) bow_loose();
        else g_archer.down();
        return;
    }
    g_archer.update(dt, b.draw_s);
    // Held all the way back it tires the arm, until there is nothing left to hold it.
    if (g_archer.draw >= 1.0f && g_surv_run) {
        g_surv.drain(b.hold_stamina * dt);
        if (g_surv.stamina() <= 0.0f) g_archer.down();
    }
}
void place_bow(bool show) {
    const int bow = show && !abed() ? bow_in_hand() : -1;
    const int model = bow >= 0 && size_t(bow) < g_held_models.size() ? g_held_models[size_t(bow)] : -1;
    float at[12], nock[12];
    const bool on = model >= 0 && g_anim.bow_matrix(g_feet, g_char_yaw, g_items[bow].bow.brace_m, g_archer.on, at, nock);
    g_renderer.character().set_bow(on ? model : -1, on ? at : nullptr, on ? nock : nullptr);
}

// THE STREAK behind what flies point first (docs/adr-037, engine/render/trails.h): the
// places it has been, each with its age, drawn till the last of them has faded.
struct Trail {
    uint32_t id = 0;
    float life = 0.4f, width = 0.04f;
    bool  done = false;                          // it has landed
    std::vector<std::array<float, 4> > at;       // where, and how long ago
};
std::vector<Trail> g_trails;
void trail_to(uint32_t id, const float p[3], bool done) {
    for (Trail& t : g_trails)
        if (t.id == id && !t.done) { t.at.push_back({{p[0], p[1], p[2], 0.0f}}); t.done = done; return; }
}
void trails_frame(float dt) {
    static std::vector<engine::TrailSegment> out;
    out.clear();
    for (Trail& t : g_trails) for (auto& p : t.at) p[3] += dt;
    for (const engine::Drops::Drop& d : drawn_drops().drops()) {
        if (!d.point || !d.flying) { if (d.stuck) trail_to(d.id, d.tip, true); continue; }
        const int it = g_items.find(d.item);
        if (it < 0 || g_items[it].thrown.trail_s <= 0.0f || !d.swept) continue;
        float at[3], rot[4];
        drawn_drops().drawn(d, at, rot);
        bool had = false;
        for (const Trail& t : g_trails) had = had || (t.id == d.id && !t.done);
        if (!had) {
            Trail t;
            t.id = d.id;
            t.life = g_items[it].thrown.trail_s;
            t.width = g_items[it].thrown.trail_m;
            t.at.push_back({{at[0] - d.fly_v[0] * dt, at[1] - d.fly_v[1] * dt, at[2] - d.fly_v[2] * dt, dt}});
            g_trails.push_back(t);
        }
        trail_to(d.id, at, false);
    }
    for (size_t i = 0; i < g_trails.size();) {
        Trail& t = g_trails[i];
        // Its last place is as old as can be: over, wherever it went.
        if (t.at.back()[3] >= t.life) { g_trails.erase(g_trails.begin() + std::ptrdiff_t(i)); continue; }
        for (size_t k = 1; k < t.at.size(); ++k) {
            const auto &a = t.at[k - 1], &b = t.at[k];
            if (b[3] >= t.life) continue;
            engine::TrailSegment s = {};
            for (int c = 0; c < 3; ++c) { s.a[c] = a[size_t(c)]; s.b[c] = b[size_t(c)]; }
            s.ka = (std::max)(0.0f, 1.0f - a[3] / t.life);
            s.kb = 1.0f - b[3] / t.life;
            s.width = t.width;
            out.push_back(s);
        }
        ++i;
    }
    g_renderer.set_trails(out);
}

// A STEP of what has been thrown, after the drops' own: what it hits, the knock of
// it landing, the water putting a torch out.
void thrown_step(float dt) {
    if (!g_surv_ok) return;
    sv::Thrown& T = g_thrown;
    static bool joined = false;
    if (!joined) {
        joined = true;
        // One thrown by nobody in particular, or by somebody gone, is this player's.
        const auto mine = [](const engine::Drops::Drop& d) { return !d.thrower || d.thrower == g_me.id || !player_of(d.thrower); };
        T.skill = [mine](const engine::Drops::Drop& d, int it) {
            return mine(d) ? named_skill_effect(g_items[it].tool.skill, engine::player::Effect::DamageMult) : 1.0f;
        };
        T.met = [](const engine::Drops::Drop& d, const float at[3]) { trail_to(d.id, at, true); };
        T.stays = body_arrow_in;
        T.strikes = [mine](const engine::Drops::Drop& d, int it, uint32_t who, const float at[3], const float dir[3], const engine::player::ToolStats& blow) {
            if (d.lit) g_renderer.emit_particles("spark", at, dir);
            if (!mine(d)) {
                g_last_blow[who] = LastBlow{{at[0], at[1], at[2]}, {dir[0], dir[1], dir[2]}, wall_s()};
                g_onlook.shows.blood(at, dir);
                if (!g_thrown.strike(d, who, at, dir, blow)) return false;
            } else if (!strike_creature(who, at, dir, blow, true)) return false;
            ++g_thrown_hits;
            (mine(d) ? g_shows : g_onlook.shows).flesh(at, 0.7f);
            if (g_skills_ok && mine(d)) {
                train_named(g_items[it].thrown.use_skill, g_skills.xp_hit);
                train_named(g_items[it].tool.skill, g_skills.xp_hit);
            }
            return true;
        };
        T.wore = [mine](const engine::Drops::Drop& d, int it, float cost) { if (mine(d)) hard_on(it, cost); };
        T.broke = [](const engine::Drops::Drop& d, int it) {
            sound("item_break", d.pos);
            engine::player::Player* p = d.thrower ? player_of(d.thrower) : nullptr;
            tell(p ? *p : g_me, "Your " + lower_case(g_items[it].name) + " is broken");
        };
        T.landed = [mine](const engine::Drops::Drop& d, const float at[3], const float back[3], float speed, bool stuck) {
            (mine(d) ? g_shows : g_onlook.shows).lands(at, back, speed, stuck);
        };
        T.doused = [](const engine::Drops::Drop& d, int it) {
            engine::player::Player* p = d.thrower ? player_of(d.thrower) : nullptr;
            tell(p ? *p : g_me, "The water puts the " + lower_case(g_items[it].name) + " out");
        };
    }
    static std::vector<std::array<float, 3> > near_now;
    near_now.clear();
    for (const engine::player::Player* p : g_players)
        if (p->on_foot && (p == &g_me || std::hypot(p->feet[0] - g_feet[0], p->feet[2] - g_feet[2]) < kGroundReach || far_ground_at(p->feet[0], p->feet[2])))
            near_now.push_back({{p->feet[0], p->feet[1], p->feet[2]}});
    T.step(dt, near_now);
}
// ... and a FRAME: whose it is to take back, its light and its streak.
void thrown_frame(float dt) {
    if (!g_world.drops().ready() || !g_surv_ok) return;
    for (engine::player::Player* p : g_players) thrown_reach(*p);
    thrown_lights();
    trails_frame(dt);
}

void die_and_wake();
extern bool g_last_death_bed;
bool lay_in_grave(engine::player::Player& p, float wake[3], bool& grave, uint32_t* bed = nullptr);
void look_about(engine::player::Player& p);
// Everyone who is NOT at this machine: their hunger and breath, dying, and the
// sites they come near. What they press is theirs to send (ADR-036 phase 3).
void others_frame(float dt) {
    for (engine::player::Player* p : g_players) {
        if (p == &g_me) continue;
        if (p->elsewhere) continue;          // the rest is their own machine's (Company::senses)
        engine::player::Motion m;
        m.body = m.grounded = p->on_foot;
        m.moving = p->speed > 0.3f;
        m.crouching = p->crouch;
        m.feet_y = p->feet[1];
        p->surv.update(dt, m);
        for (const std::string& s : p->surv.take_messages()) tell(*p, s);
        if (p->surv.dead()) {
            float wake[3];
            bool grave = false;
            const bool bed = lay_in_grave(*p, wake, grave);
            for (int k = 0; k < 3; ++k) p->feet[k] = wake[k];
            g_feed.let_jump(p->id);
            p->surv.respawn();
            p->surv.reset_fall();
            p->swing.clear();
            p->arm = ThrowArm();
            p->dodge = DodgeRun();
            p->guard = engine::player::Guard();
            p->bow = engine::player::BowDraw();
            p->poise = engine::Poise();
            clear_player_afflictions(*p);
            tell(*p, bed ? "You wake in your bed" : "You wake where you began");
        }
        if (p->on_foot) look_about(*p);
    }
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
        // The head under the sea (the half-space: every bit of air below
        // sea level is water, so a flooded pit or tunnel counts too).
        m.head_under = ear_underwater();
        // Sneaking trains faster with something near enough to hear it.
        m.crouching = g_crouch;
        if (g_crouch && moving && g_creatures_ok && g_skills_ok) {
            const float r2 = g_skills.sneak_near_m * g_skills.sneak_near_m;
            for (const engine::mobs::Mob& c : g_creatures.live()) {
                const float dx = c.pos[0] - g_feet[0], dz = c.pos[2] - g_feet[2];
                if (dx * dx + dz * dz <= r2) { m.creature_near = true; break; }
            }
        }
    }
    felling_hits_frame(dt);
    fires_frame(dt);
    spark_frame(dt);
    flame_frame(dt);
    smoke_frame(dt);
    if (!g_guest && !world_held()) g_clock.run(dt);
    g_surv.update(dt, m);
    if (g_time_lapse && dt > 0.0f && !g_guest) g_clock.advance(double(dt) * 360.0);   // H: an hour every ten seconds
    if (g_surv.dead()) {
        die_and_wake();
        g_swing.clear();          // a swing in flight dies with them
        g_arm = ThrowArm();
        g_dodge = DodgeRun();
        g_guard = engine::player::Guard();
        g_archer = engine::player::BowDraw();
        g_poise = engine::Poise();
        clear_player_afflictions();
        drain_survival_messages();
        hud_say(g_last_death_bed ? "You wake in your bed" : "You wake where you began");
    }
    others_frame(dt);
    drain_survival_messages();
    hand_light_sync();
    // Every frame: the renderer moves the sun with it and integrates the
    // sky's light only as often as that shows (update_sky).
    g_renderer.set_time_of_day(drawing_copy() ? float(std::fmod(drawn_world().game_time() / 3600.0, 24.0)) : g_clock.hour());
    g_world.set_game_time(g_clock.seconds());
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_ui.ready() && g_ui.on_message(hwnd, msg, wp, lp, g_captured)) return 0;
    // Behind the loading screen a click may take the mouse and nothing else.
    if (loading_blocks() && ((msg == WM_LBUTTONDOWN && g_captured) || msg == WM_RBUTTONDOWN ||
                             msg == WM_MBUTTONDOWN || msg == WM_MOUSEWHEEL))
        return 0;
    switch (msg) {
        case WM_ERASEBKGND:
            if (g_splash) return 1;   // WM_PAINT covers all of it
            break;
        case WM_PAINT:
            if (g_splash) {
                PAINTSTRUCT ps;
                const HDC dc = BeginPaint(hwnd, &ps);
                if (dc) engine::ui::paint_splash(hwnd, dc);
                EndPaint(hwnd, &ps);
                return 0;
            }
            break;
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
            // Aiming a throw, it is the strength (docs/adr-027).
            if (g_throw.aiming()) { g_throw.nudge(notches); return 0; }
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
            // A conversation open: a click is the next line, never a swing.
            else if (talk_open()) talk_next();
            // Aiming with the right button held: the click lets go.
            else if (g_throw.aiming()) g_want_throw = true;
            // A bow: draw while it is down (docs/adr-037).
            else if (bow_in_hand() >= 0) bow_press();
            // A thrown weapon: a click is its quick throw (docs/adr-027).
            else if (throw_quick_ready()) g_want_quick = true;
            else if (dig_in_hand()) { g_want_dig = true; g_dig_fill = false; g_dig_held = true; g_dig_timer = 0.0f; }
            else if (hammer_in_hand()) g_want_build = true;
            else g_want_chop = true;
            return 0;
        case WM_LBUTTONUP:
            g_archer.let_go = g_archer.on;
            g_archer.want = false;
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
            else if (g_archer.on) g_archer.down();      // let down, the arrow kept
            else if (dig_in_hand() || !g_surv_ok) { g_want_dig = true; g_dig_fill = g_surv_ok; g_dig_held = true; g_dig_timer = 0.0f; }
            else if (hammer_in_hand()) g_want_unbuild = true;
            // With a shield on the arm it is always the shield (docs/adr-037)...
            else if (shield_on_arm(g_me) >= 0) g_guard.press();
            // ... without, a thing that can be thrown is AIMED while this is held.
            else if (throw_ready() && !body_locked()) g_throw.begin();
            // ... and any other weapon is held up in the way (docs/adr-037).
            else if (guard_tool(g_me)) g_guard.press();
            return 0;
        case WM_RBUTTONUP:
            g_guard.release();
            g_throw.cancel();
            g_want_throw = false;
            if (g_dig_fill || !g_surv_ok) g_dig_held = false;
            return 0;
        case WM_MBUTTONDOWN:
            // The hammer's remove. It moved off right mouse when that
            // became the build menu, and a wheel CLICK is where a builder
            // reaches for it anyway -- the wheel's turn already picks the
            // piece.
            if (g_captured && hammer_in_hand()) g_want_unbuild = true;
            // A weapon whose left click throws it still strikes, here.
            else if (throw_quick_ready() && !g_throw.aiming() && engine::player::swings(g_surv.hand())) g_want_chop = true;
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
                g_world.set_sea_state(g_world.sea_state() + d);
                return 0;
            }
            if (wp == VK_OEM_5) {
                g_world.weather().set_auto();
                return 0;
            }
            if (wp == VK_OEM_1) {
                // ;: turn the wind 45 degrees.
                const engine::WeatherState& w = g_world.weather_state();
                float h = std::atan2(w.wind_dir[1], w.wind_dir[0]) + 0.78539816f;
                if (h < 0.0f) h += 6.2831853f;
                g_world.weather().set_heading(h);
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
            if (wp == 'M' && ((GetKeyState(VK_SHIFT) & 0x8000) || !g_ui.ready())) {
                // Wireframe over the same camera: where the chunk boundaries
                // are, and which LOD a piece of ground came from. SHIFT + M
                // since ADR-016: M alone is the map, the script's (ui.cpp);
                // with no UI there is no map and M is the wireframe as before.
                const engine::Mode m = g_renderer.mode();
                g_renderer.set_mode(m == engine::Mode::Mesh ? engine::Mode::Wireframe
                                                            : engine::Mode::Mesh);
                return 0;
            }
            // Left Ctrl crouches (a toggle, as Valheim's), on land: in the
            // water Ctrl dives while held. Right Ctrl (extended) does nothing.
            if (wp == VK_CONTROL && !(lp & (1 << 24)) && !(lp & (1 << 30))) {
                if (g_walk && g_captured && !g_paused) g_dodge.pressed = true;   // a crouch, or at a run a dodge: dodge_frame
                return 0;
            }
            // F10 flies / walks (Tab is the inventory's now, the script's).
            if (wp == VK_F10) { toggle_walk(); return 0; }
            // 1-8 use the hotbar. The UI's script does it when the UI is up
            // (it sees the key first); this is the fallback without one.
            if (wp >= '1' && wp <= '8') { use_hotbar_slot(int(wp - '1')); return 0; }
            // F2 is the frame profile (game/scripts/profile.lua); with no UI
            // to show it, it still times, and the title bar says the totals.
            if (wp == VK_F2) {
                const bool on = !engine::cpu_profile().enabled();
                engine::cpu_profile().set_enabled(on);
                g_renderer.set_live_profile(on);
                return 0;
            }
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
                if (g_guest) return 0;
                if (g_surv_run) g_clock.advance(double(wp == VK_PRIOR ? step : -step) * 3600.0);
                else g_renderer.set_time_of_day(g_renderer.time_of_day() + (wp == VK_PRIOR ? step : -step));
                return 0;
            }
            // Local lights (ADR-004 L3): F carries a torch; V drops a campfire
            // on the ground four metres ahead; C clears the campfires.
            if (wp == 'F') { g_renderer.set_carried_torch(!g_renderer.carried_torch()); return 0; }
            // E picks up what the crosshair is on: for now a glowing mushroom
            // in a cave (engine/props/glow_mushrooms.h), counted, no inventory.
            if (wp == 'E') { if (g_captured && !body_locked()) g_want_pick = true; return 0; }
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
                const float gen = g_world.ground().height(l.pos[0], l.pos[2]);
                const float from = g_world.edited_density(l.pos[0], eye, l.pos[2]) > 0.0f ? gen + 1.0f : eye;
                l.pos[1] = g_world.ground_below(l.pos[0], l.pos[2], from, true) + 0.5f;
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
            if (wp == VK_F11) { g_want_breach = true; return 0; }
            if (wp == VK_F12) { g_want_reload = true; return 0; }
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
    const engine::SeedGround& wg = g_world.ground();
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

// --- THE SAVE SPLIT (ADR-015 decision 10) ------------------------------------
// One pair of functions per side, and EVERY caller goes through them: F6/F9,
// the snapshot (F8, --write-snapshot) and --snapshot's load, and the phase 5
// test. engine/save/saves.h says which side each thing is on and why.

std::string world_name() {
    if (!g_world_name.empty()) return g_world_name;
    return "seed" + std::to_string(static_cast<unsigned long long>(engine::SeedGround::world_seed));
}

// A number nobody else has had: a character's own, a world's book.
using sv::any_number;

// Every file the WORLD owns, into `dir`, with world.txt naming the world and
// holding its clock. False at the first that fails.
bool save_world(const std::string& dir, std::string& err) {
    g_link.settle();        // nothing half done: not in the bag and still in the world
    if (!engine::saves::make_dirs(dir)) { err = "cannot make " + dir; return false; }
    // Bodies are not saved: loot one still owes comes out now, so a save
    // between a kill and its burst does not lose it (thrown drops save
    // mid-flight, DROPS003).
    corpses_pay_all();
    return sv::save_files(world_files(), dir, world_name(), err);
}

// What has been mined, onto the rock field: every node part broken or gone.
void apply_mined() {
    engine::RockField& rf = g_world.rock_field();
    rf.clear_all_mined();
    for (const auto& kv : g_mining.all()) rf.set_mined(kv.first, kv.second.left);
    rf.commit_drops();
}

using WorldLoad = sv::Loaded;
sv::Files world_files() {
    sv::Files f;
    f.world = &g_world;
    f.sim = &g_sim;
    if (g_build_ok) { f.builds = &g_structures; f.vessels = &g_rafts; }
    f.mining = &g_mining;
    f.story = &g_story;
    f.state = &g_world_state;
    if (g_surv_ok) f.clock = &g_clock;
    const uint32_t fid = g_world.ground().field_id();
    f.save_more = [fid](const std::string& dir, std::string& err) { return g_renderer.undergrowth().save((dir + "/bushes.bin").c_str(), fid, err); };
    // The bushes broken. A world with no bushes.bin is one where none has been
    // (Undergrowth::load clears and says true).
    f.load_more = [fid](const std::string& dir, std::string& err) { return g_renderer.undergrowth().load((dir + "/bushes.bin").c_str(), fid, err); };
    return f;
}

// Every file the WORLD owns, out of `dir` (server/keep.h).
WorldLoad load_world(const std::string& dir) {
    g_link.clear();         // it was asked of the world that is going
    const WorldLoad r = sv::load_files(world_files(), dir);
    if (r.meta && r.mismatch && !r.any) return r;
    felling_draw();         // drawn now, not on the first update a still never runs
    g_deeds.clear();        // whoever was on his way was on his way in the other state
    g_mob_anim.clear();
    if (g_build_ok) {
        if (raft_aboard()) raft_hold_passenger();
        else g_physics.set_character_held(false);
    }
    if (g_nav_ok) g_nav.invalidate_all();
    thrown_lights();     // a torch left burning is burning now, a still included
    g_feed.restart();    // it is another world, and what was on its way of the last is gone
    copy_told_anew();
    return r;
}

// The CHARACTER: Survival's own save (inventory, health, stamina, foods, the
// held set, the journal and its per-world marks), and never the clock.
bool save_character(const std::string& path, std::string& err) {
    g_link.settle();
    if (!g_surv_ok) { err = "no item table, so no character"; return false; }
    const size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && !engine::saves::make_dirs(path.substr(0, slash))) {
        err = "cannot make " + path.substr(0, slash);
        return false;
    }
    if (!g_surv.save(path.c_str(), err)) return false;
    // ...and the map this character has explored of THIS world, beside the
    // text file: the other worlds' masks there are left as they are.
    return explored_save(path, err);
}

// `legacy_clock` gets a pre-split save's clock (or < 0); it is NOT applied
// here, since a character carried into a world takes that world's hour.
bool load_character(const std::string& path, std::string& err, double* legacy_clock = nullptr) {
    if (!g_surv_ok) { err = "no item table, so no character"; return false; }
    g_link.clear();
    g_feed.restart();
    if (!g_surv.load(path.c_str(), err, legacy_clock)) return false;
    explored_load(path);
    g_surv.reset_fall();
    g_jump_window = 0.0f;
    return true;
}

// --- THE SESSION AND THE MAIN MENU -----------------------------------------
// A window opens on the MAIN MENU, over a backdrop world, and nothing is
// saved from it. Choosing a world and a character ENTERS a session: from
// then on the session saves itself -- every `autosave_s` of real time, on
// "Save and quit", and when the window closes. A session is entered once a
// process: the world is built inside renderer init (its seed decides every
// layer), so playing another seed, or going back to the menu, starts the
// engine again (`relaunch`), which is also what guarantees that nothing of
// one world leaks into the next. Entering the seed already built behind the
// menu happens in place, so "Continue" costs nothing.
struct Session {
    bool front_end = false;     // the main menu is up over the backdrop
    bool pristine = true;       // nothing entered in this process yet
    bool active = false;        // a world and character entered: they save themselves
    double since_save = 0.0;    // real seconds
    double autosave_s = 300.0;  // --autosave <minutes>; 0 never
    std::string relaunch;       // set: start again with these flags once shut down
    std::string message;        // for the menu: why the last request was refused
    bool join_refused = false;  // ... which was to join somebody
    std::string body;           // --character male|female, carried through a relaunch
    std::string keep_flags;     // dev flags carried through a relaunch
    // From the command line (WinMain).
    bool seed_given = false;    // --seed: the backdrop is that seed, not the last world's
    bool want_enter = false;    // --enter: straight into --world-name with --char-name
    bool new_world = false;     // --new-world: ... making the world from --seed
    bool no_menu = false;       // --no-menu: the old start -- a fresh world, saved by F6 alone
} g_session;

// The grave and the bed (Valheim's death): what a death does, in one place.
int g_deaths = 0;               // this session's, for the death screen's cue
bool g_last_death_grave = false;
bool g_last_death_bed = false;

void explored_reset();

// A world's files through a folder of their own, swapped in whole
// (saves.h): a save interrupted half way leaves the last one standing.
bool save_world_atomic(const std::string& dir, std::string& err) {
    const std::string tmp = engine::saves::saving_dir(dir);
    if (engine::saves::path_exists(tmp)) {
        std::string terr;
        engine::saves::trash_path(tmp, terr);   // a save that never finished
    }
    return save_world(tmp, err) && engine::saves::commit_dir(tmp, dir, err);
}

bool keep_character(const engine::player::Survival& who, const std::string& path, std::string& err) {
    const size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && !engine::saves::make_dirs(path.substr(0, slash))) {
        err = "cannot make " + path.substr(0, slash);
        return false;
    }
    const std::string tmp = path + ".saving";
    if (!who.save(tmp.c_str(), err) || !engine::saves::commit_file(tmp, path, err)) return false;
    std::remove((path + ".aside").c_str());   // older than this now (company.inl)
    return explored_save(path, err);
}
bool save_character_atomic(const std::string& path, std::string& err) {
    g_link.settle();
    if (!g_surv_ok) { err = "no item table, so no character"; return false; }
    return keep_character(g_surv, path, err);
}

// Where the player stands, kept on the character for this world -- so the
// next session in it starts here -- but only once they are really standing
// somewhere: not before the walk has begun, and not dead.
void note_place() {
    if (!g_surv_ok || !g_walk || g_snap_walk_frames >= 0 || g_surv.dead()) return;
    g_surv.set_place(g_world.ground().field_id(), g_feet, g_char_yaw);
}

// This world and this character, both atomically. The session's save, F6's
// and the autosave's.
bool save_session(std::string& err) {
    note_place();
    const std::string wd = engine::saves::world_dir(world_name());
    const std::string cp = engine::saves::character_path(g_char_name);
    if (!save_world_atomic(wd, err)) return false;
    company_saved();                 // before anything more is done to it
    if (g_surv_ok && !save_character_atomic(cp, err)) return false;
    engine::saves::LastSession ls;
    ls.world = world_name();
    ls.character = g_char_name;
    engine::saves::write_last_session(ls);
    g_session.since_save = 0.0;
    return true;
}

// F6: this world into its folder and this character into its file.
void save_game() {
    if (g_session.front_end) { hud_say("Nothing to save at the main menu"); return; }
    if (g_guest) {
        // Kept apart from the world, he would not be of its moment (decision 8).
        hud_say("You are saved when the host saves");
        return;
    }
    std::string err;
    const bool ok = save_session(err);
    hud_say(ok ? "Saved " + world_name() + " and " + engine::saves::clean_name(g_char_name)
               : "Save FAILED: " + err);
}

// F9: the world first (it sets the clock), then the character (which does
// not touch it). With nothing in build/saves/ yet, the flat pre-split save
// in build/ is read instead -- its player.txt clock handed to the world.
void load_game() {
    if (g_session.front_end) { hud_say("Nothing to load at the main menu"); return; }
    if (not_in_company("Loading")) return;
    const std::string wd = engine::saves::world_dir(world_name());
    const std::string cp = engine::saves::character_path(g_char_name);
    const bool split = engine::saves::file_exists(wd + "/world.txt") || engine::saves::file_exists(cp);
    std::string cerr;
    if (split) {
        const WorldLoad w = load_world(wd);
        company_rewound();
        if (w.mismatch && w.meta) { hud_say("Load REFUSED: " + w.err); return; }
        const bool c = load_character(cp, cerr);
        if (!w.any && !c) { hud_say("Nothing to load"); return; }
        hud_say(std::string("Loaded ") + (w.any ? world_name() : std::string("no world")) + " and " +
                (c ? engine::saves::clean_name(g_char_name) : std::string("no character")) +
                (w.mismatch ? " (some files were made in another world)" : ""));
        return;
    }
    const WorldLoad w = load_world("build");
    double legacy_clock = -1.0;
    const bool c = load_character("build/player.txt", cerr, &legacy_clock);
    if (c && legacy_clock >= 0.0) {
        g_clock.set(legacy_clock);
        g_world.set_game_time(legacy_clock);
    }
    hud_say(w.any || c ? "Loaded the old flat save in build/ (F6 now writes build/saves/)" : "Nothing to load");
}

// The flags that start this engine again on `world` with `character` --
// a fresh process that enters straight away (--enter), or, with an empty
// world, the main menu over `seed`.
std::string session_flags(const std::string& world, const std::string& character, uint64_t seed, bool create) {
    // Out of somebody else's world, the menu stands before the last one of their own.
    std::string a = world.empty() && g_guest ? std::string() : "--seed " + std::to_string(static_cast<unsigned long long>(seed)) + " ";
    if (world.empty()) a += "--menu";
    else {
        a += "--enter --world-name " + engine::saves::clean_name(world) + " --char-name " +
             engine::saves::clean_name(character);
        if (create) a += " --new-world";
    }
    if (!g_session.body.empty()) a += " --character " + g_session.body;
    if (!g_session.keep_flags.empty()) a += " " + g_session.keep_flags;
    if (hosting_wanted()) a += " --host" + (g_host_at.empty() ? std::string() : " " + g_host_at);
    return a;
}
// Words as one flag, whoever wrote them: letters and figures as they are, '_' a space, and
// anything else by its number.
std::string as_flag(const std::string& words) {
    std::string out;
    for (char c : words) {
        char b[8];
        if (std::isalnum(uint8_t(c)) && uint8_t(c) < 0x80) out += c;
        else if (c == ' ') out += '_';
        else { std::snprintf(b, sizeof b, "%%%02X", unsigned(uint8_t(c))); out += b; }
        if (out.size() > 900) break;
    }
    return out;
}
std::string from_flag(const std::string& flag) {
    std::string out;
    for (size_t i = 0; i < flag.size(); ++i) {
        if (flag[i] == '_') out += ' ';
        else if (flag[i] == '%' && i + 2 < flag.size() && std::isxdigit(uint8_t(flag[i + 1])) && std::isxdigit(uint8_t(flag[i + 2]))) {
            out += char(std::strtol(flag.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else out += flag[i];
    }
    return out;
}

// Starts this executable again with `flags`, from the same folder. Called
// after the window loop, once this process has saved and let go of the GPU.
bool start_engine(const std::string& flags) {
    char exe[MAX_PATH] = {};
    if (!GetModuleFileNameA(nullptr, exe, MAX_PATH)) return false;
    std::string cl = std::string("\"") + exe + "\" " + flags;
    STARTUPINFOA si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(exe, &cl[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    // This window stays until the next one covers it, or the desktop shows
    // through between them.
    struct Find { DWORD pid; bool up; } find = {pi.dwProcessId, false};
    for (int k = 0; k < 250 && !find.up && WaitForSingleObject(pi.hProcess, 20) == WAIT_TIMEOUT; ++k)
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            Find& q = *reinterpret_cast<Find*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            q.up = pid == q.pid && IsWindowVisible(h);
            return !q.up;
        }, reinterpret_cast<LPARAM>(&find));
    if (find.up) Sleep(100);   // ... and has painted itself
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Where a death wakes the player: their bed in this world, if a bed still
// stands where they claimed it, else the world's spawn. True for the bed.
bool wake_point(float out[3], engine::player::Player& p, uint32_t* which) {
    float bed[3];
    if (g_surv_ok && g_build_ok && p.surv.bed(g_world.ground().field_id(), bed)) {
        for (const engine::build::Placed& q : g_structures.pieces()) {
            if (int(q.type) >= g_pieces.size() || !g_pieces[int(q.type)].bed) continue;
            const float dx = q.pos[0] - bed[0], dy = q.pos[1] - bed[1], dz = q.pos[2] - bed[2];
            if (dx * dx + dy * dy + dz * dz > 0.75f * 0.75f) continue;
            // Beside it, not on it: a metre off its long side (the model's
            // x; a bed is a floor-kind box 1 m across and 2 m along z).
            const float yaw = 2.0f * std::atan2(q.rot[1], q.rot[3]);
            out[0] = q.pos[0] + std::cos(yaw) * 1.1f;
            out[1] = q.pos[1] + 0.3f;
            out[2] = q.pos[2] - std::sin(yaw) * 1.1f;
            if (which) *which = q.id;
            return true;
        }
        // The bed is gone: so is the claim.
        p.surv.clear_bed(g_world.ground().field_id());
    }
    out[0] = g_spawn.x;
    out[1] = g_spawn.ground + 1.0f;
    out[2] = g_spawn.z;
    return false;
}

// THE DEATH (Valheim's): everything carried goes into a grave where they
// fell, the map marks it, and they wake at their bed or the spawn with
// nothing -- foods, health and stamina back at their base. The death
// screen is the UI's, cued by g_deaths.
// Whoever it is: their grave, the mark on their map, and where they wake, in
// `wake`. Returns whether that is their bed.
bool lay_in_grave(engine::player::Player& p, float wake[3], bool& grave, uint32_t* bed) {
    const uint32_t fid = g_world.ground().field_id();
    const double now = g_clock.seconds();
    grave = false;
    if (g_guest) {
        // The host lays it; refused, it is all still his.
        sv::Request q = asking(sv::Ask::Grave, 0, p);
        for (const engine::player::Carried& c : p.surv.strip_inventory())
            if (g_items.find(c.item) >= 0 && c.count > 0) q.stacks.push_back({g_items.find(c.item), c.count, c.wear});
        for (int k = 0; k < 3; ++k) q.point[k] = p.feet[k];
        grave = !q.stacks.empty();
        ask(q, [q](const sv::Answer& a) {
            if (!a.ok) for (const sv::Stack& s : q.stacks) g_surv.give(s.item, s.count, s.wear);
        }, p);
    } else if (g_world.drops().ready()) {
        g_world.drops().let_all_fall(p.id);      // what was on its way to them lies where they died
        const std::vector<engine::player::Carried> stuff = p.surv.strip_inventory();
        if (!stuff.empty()) {
            g_world.drops().add_grave(&p == &g_me ? g_char_name : p.name, stuff, p.feet, now);
            grave = true;
        }
    }
    // Where they fell, on the map (ADR-016 decision 3): the ENGINE's mark,
    // one a world, replaced each death, and not theirs to remove.
    p.surv.remove_marks(fid, "death", engine::player::Survival::MarkBy::Engine);
    p.surv.add_mark(fid, p.feet, grave ? "Your grave" : "Where you fell", "death",
                    engine::player::Survival::MarkBy::Engine, 0);
    return wake_point(wake, p, bed);
}
void die_and_wake() {
    float wake[3];
    uint32_t bed = 0;
    g_last_death_bed = lay_in_grave(g_me, wake, g_last_death_grave, &bed);
    if (g_guest) {
        // Where he is now is believed only once the host has heard why.
        sv::Request q = asking(sv::Ask::Wake, bed);
        for (int k = 0; k < 3; ++k) q.point[k] = wake[k];
        ask(q, nullptr);
    }
    // Off any raft they died on (ADR-023): a passenger is held at the seat.
    raft_let_go();
    g_me.deck = 0;
    g_physics.set_character_held(false);
    g_physics.place_character(wake[0], wake[1], wake[2]);
    g_feed.let_jump(g_me.id);
    g_have_prev_feet = false;
    g_surv.respawn();
    g_surv.reset_fall();
    ++g_deaths;
}

// E on a grave: everything back that fits; what does not stays in it.
void take_grave(uint32_t id) {
    if (g_link.waiting(g_me.id, sv::Ask::TakeGrave, id)) return;
    sv::Request q = asking(sv::Ask::TakeGrave, id);
    engine::player::Inventory bag = g_surv.inventory();
    int rest = 0;
    for (const auto& c : g_world.drops().grave_contents(id)) {
        const int item = g_items.find(c.item);
        if (item < 0) continue;          // an item the table has lost goes with it
        const int over = bag.add(item, c.count, c.wear);
        if (c.count > over) q.stacks.push_back({item, c.count - over, c.wear});
        rest += over;
    }
    ask(q, [rest](const sv::Answer& a) {
        if (!a.ok) return;
        int taken = 0;
        for (const sv::Stack& k : a.gives) taken += k.count;
        pocket(g_me, a.gives);
        if (rest == 0) hud_say("You take back your things");
        else hud_say("You take back " + std::to_string(taken) + " things -- your inventory is full, the rest stay in the grave");
    });
}

// A bed under the crosshair: its id, or false.
bool aim_bed(uint32_t& id) {
    if (!g_build_ok) return false;
    float fwd[3], right[3], up[3];
    g_camera.basis(fwd, right, up);
    const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
    float hand[3];
    chop_origin(hand);
    float dist = 0.0f;
    if (!g_structures.aim(eye, fwd, hand, kPickReach + 0.5f, id, dist)) return false;
    const engine::build::Placed* q = g_structures.find(id);
    return q && int(q->type) < g_pieces.size() && g_pieces[int(q->type)].bed;
}

// Is this bed the one the character wakes at?
bool bed_is_mine(uint32_t id) {
    const engine::build::Placed* q = g_structures.find(id);
    float bed[3];
    if (!q || !g_surv_ok || !g_surv.bed(g_world.ground().field_id(), bed)) return false;
    const float dx = q->pos[0] - bed[0], dy = q->pos[1] - bed[1], dz = q->pos[2] - bed[2];
    return dx * dx + dy * dy + dz * dz <= 0.75f * 0.75f;
}

// SLEEP in a claimed bed: from sundown until items.json's sleep_latest_hour
// (03:00) -- no naps, only a night's sleep -- waking at sleep_wake_hour
// (06:00) with the health full and the foods as they were. The screen fades
// down, the clock jumps while it is dark, and fades back up; the game is
// paused throughout, so nothing happens to a sleeper.
struct SleepState {
    int phase = 0;          // 0 awake, 1 falling asleep, 2 asleep, 3 waking
    float t = 0.0f;         // seconds into the phase (wall clock)
    float dark = 0.0f;      // 0..1, what the screen shows
    int day = 0;            // the day they wake on
    bool was_paused = false;
    bool company = false;   // the world goes on round them, and the host says when the night goes
} g_sleep;
constexpr float kSleepFall = sv::kNightFalls, kSleepHold = 1.6f, kSleepWake = 1.2f;
// THE WEATHER SLEEPS THROUGH THE NIGHT TOO. The weather, the sea, the clouds
// and the lightning run on the window loop's own clock (`t`, real seconds of
// play), not the game clock, so a sleep that jumps only the game clock wakes
// to the evening's weather. sleep_now adds the night's worth of PLAY -- the
// game seconds slept over the clock's rate, 10 minutes for 8 hours at a
// 30-minute day -- here, and the loop adds it to `t` on its next frame,
// while the screen is still dark. Every one of those is a pure function of
// `t`, so a jump forward is the same weather as having played through it.
double g_clock_skip = 0.0;

// Why a sleep in `bed` cannot happen now, or empty when it can (server/night.h).
std::string sleep_refusal(uint32_t bed) {
    if (!g_surv_ok) return "No one to sleep";
    return sv::sleep_refusal(g_sim, g_structures, g_clock, g_items, bed);
}
double sleep_wake_seconds() { return sv::wakes_at(g_clock, g_items); }

bool sleeping() { return g_sleep.phase != 0; }

void fall_asleep(bool company);
void lie_down(uint32_t bed);
void rise_from(const float at[3]);
void night_goes();
void rested();
const float kLyingOff = 0.75f;     // of the feet from a lying body's middle, along the bed

// E on their own bed. False, with the reason said, when they cannot sleep; and false too in
// company, where they lie down once the host has said they may.
bool try_sleep(uint32_t bed) {
    if (sleeping()) return false;
    if (!bed_is_mine(bed)) return false;
    const std::string why = sleep_refusal(bed);
    if (!why.empty()) { hud_say(why); return false; }
    if (in_company()) { lie_down(bed); return false; }
    fall_asleep(false);
    g_paused = true;
    return true;
}
void fall_asleep(bool company) {
    g_sleep.phase = 1;
    g_sleep.t = 0.0f;
    g_sleep.dark = 0.0f;
    g_sleep.was_paused = g_paused;
    g_sleep.company = company;
    g_sleep.day = int(sleep_wake_seconds() / 86400.0) + 1;
    g_swing.clear();
}

// IN COMPANY NOTHING STOPS (docs/adr-036 decision 9): they lie down, and lie there until half
// of everybody does, which the host counts (server/night.h), or until they get up again: by
// any key that would have moved them or done something, or by being hurt.
struct Abed {
    uint32_t bed = 0;
    float back[3] = {0, 0, 0};      // where they stood
    float health = 0.0f;
    int in_bed = 0, wanted = 0;     // of everybody, as the host last said
} g_abed;
bool abed() { return g_me.abed; }
std::string abed_prompt() {
    std::string s = "[E] Get up";
    if (g_abed.wanted > 1) s += "   " + std::to_string(g_abed.in_bed) + " of " + std::to_string(g_abed.wanted) + " in bed";
    return s;
}
// Where the feet go for the body to lie along it, head to one end: on its back, that is most
// of a metre behind them.
bool bed_place(uint32_t bed, float feet[3], float& yaw) {
    const engine::build::Placed* q = g_structures.find(bed);
    if (!q || int(q->type) >= g_pieces.size()) return false;
    const engine::build::PieceDef& d = g_pieces[int(q->type)];
    const float to[3] = {0.5f * (d.lo[0] + d.hi[0]), d.hi[1], 0.5f * (d.lo[2] + d.hi[2]) + kLyingOff}, z[3] = {0.0f, 0.0f, 1.0f};
    float way[3];
    engine::build::piece_point(q->pos, q->rot, to, feet);
    engine::build::piece_dir(q->rot, z, way);
    yaw = std::atan2(way[0], way[2]);
    return true;
}
void lie_down(uint32_t bed) {
    if (g_me.abed || g_link.waiting(g_me.id, sv::Ask::Sleep, bed)) return;
    float at[3], yaw = 0.0f;
    if (!bed_place(bed, at, yaw)) return;
    sv::Request q = asking(sv::Ask::Sleep, bed);
    for (int k = 0; k < 3; ++k) q.point[k] = at[k];
    ask(q, [=](const sv::Answer& a) {
        if (!a.ok) { hud_say(a.why == sv::Why::Taken ? "Somebody is in this bed" : "You cannot sleep now"); return; }
        if (!g_walk || g_surv.dead()) { rise_from(g_feet); return; }
        g_abed.bed = bed;
        g_abed.health = g_surv.health();
        for (int k = 0; k < 3; ++k) { g_abed.back[k] = g_feet[k]; g_feet[k] = at[k]; }
        g_me.abed = true;
        g_char_yaw = yaw;
        g_crouch = false;
        g_swing.clear();
        g_guard.lower();
        g_archer.down();
        g_throw.cancel();
        g_physics.set_character_held(true, at);
        g_physics.place_character(at[0], at[1], at[2]);
        g_feed.let_jump(g_me.id);
    });
}
void rise_from(const float at[3]) {
    sv::Request q = asking(sv::Ask::Sleep, 0);
    for (int k = 0; k < 3; ++k) q.point[k] = at[k];
    ask(q, nullptr);
}
void get_up() {
    if (!g_me.abed) return;
    rise_from(g_abed.back);
    g_me.abed = false;
    g_physics.set_character_held(false);
    g_physics.place_character(g_abed.back[0], g_abed.back[1] + 0.05f, g_abed.back[2]);
    for (int k = 0; k < 3; ++k) g_feet[k] = g_abed.back[k];
    g_have_prev_feet = false;
    g_feed.let_jump(g_me.id);
}
// What they press while they lie there, `moving` a key that walks: none of it does what it
// does out of bed.
void abed_keys(bool moving) {
    if (!g_me.abed) return;
    const bool any = moving || g_want_chop || g_want_pick || g_want_build || g_want_unbuild || g_want_quick || g_want_throw || g_want_dig || g_dodge.pressed || g_archer.on;
    g_want_chop = g_want_pick = g_want_build = g_want_unbuild = g_want_quick = g_want_throw = g_want_dig = g_dig_held = g_dodge.pressed = false;
    if (g_archer.on) g_archer.down();
    if (any && !sleeping()) get_up();
}
bool morning_already() { return sv::morning(g_clock, g_items); }
void night_told(int in_bed, int wanted, bool passing) {
    g_abed.in_bed = in_bed;
    g_abed.wanted = wanted;
    if (!passing) return;
    if (g_me.abed && !sleeping()) fall_asleep(true);
    else if (!sleeping()) hud_say("The night passes");
}

// The night passes, while the screen is dark.
void sleep_now() {
    night_goes();
    rested();
}
void night_goes() {
    g_clock_skip += sv::night_goes(g_clock, g_items);
    g_renderer.set_time_of_day(g_clock.hour());
    g_world.set_game_time(g_clock.seconds());
}
void rested() {
    g_surv.rest();
    g_surv.journal().add(g_clock.seconds(), engine::player::JournalCat::Milestone,
                         "You slept until morning", std::string(), false);
    if (g_progress_ok) g_progress.slept(g_me.id);   // what a first night earns is the script's (ADR-022)
}

// A frame of a sleep, on the wall clock (the game is paused, unless they are in company).
void sleep_frame(float wall_dt) {
    if (g_me.abed) {
        const float health = g_surv.health();
        const bool hurt = health < g_abed.health - 0.01f;
        g_abed.health = health;
        if (!g_walk || g_surv.dead()) { g_me.abed = false; g_physics.set_character_held(false); rise_from(g_feet); }
        else if (!sleeping() && (hurt || !g_structures.find(g_abed.bed) || morning_already())) get_up();
    }
    if (!sleeping()) return;
    if (g_sleep.company && (g_surv.dead() || !g_me.abed)) { g_sleep = SleepState(); return; }
    g_sleep.t += wall_dt;
    if (g_sleep.phase == 1) {
        g_sleep.dark = (std::min)(1.0f, g_sleep.t / kSleepFall);
        if (g_sleep.t >= kSleepFall) {
            if (!g_sleep.company) sleep_now();
            g_sleep.phase = 2;
            g_sleep.t = 0.0f;
            g_sleep.dark = 1.0f;
        }
    } else if (g_sleep.phase == 2) {
        // The host's clock is what goes to morning: on a bad line the word of it is late.
        if (g_sleep.t >= kSleepHold && (!g_sleep.company || morning_already() || g_sleep.t > 8.0f)) {
            if (g_sleep.company) rested();
            g_sleep.phase = 3;
            g_sleep.t = 0.0f;
        }
    } else {
        g_sleep.dark = (std::max)(0.0f, 1.0f - g_sleep.t / kSleepWake);
        if (g_sleep.t >= kSleepWake) {
            g_sleep.phase = 0;
            g_sleep.dark = 0.0f;
            if (g_sleep.company) get_up();
            else g_paused = g_sleep.was_paused;
            hud_say("You wake rested");
        }
    }
}

// Has everything a player can touch or see from the camera streamed in? The
// clipmap meshed to its edge, the collision meshes physics is owed (dug
// ground, overhangs) read back, and the trees, rocks and forage placed. The
// last heights reach physics a frame or two after their chunk is meshed, so
// callers ask for it to hold for kWorldSteady frames running. Not the
// navmesh: seconds of work, and only creatures walk on it.
constexpr int kWorldSteady = 8;
bool world_streamed() {
    const engine::FrameStats st = g_renderer.stats();
    // The host's too where a copy is drawn: its trunks and rocks are what is walked into.
    auto placed = [](engine::GameWorld& w) { return (!g_renderer.trees_on() || w.tree_field().settled()) && w.rock_field().settled(); };
    return copy_caught_up() && st.pending == 0 && st.mesh_backlog == 0 && placed(drawn_world()) && placed(g_world);
}

// THE SAME WAIT FOR A TEST. A mode that starts at the spawn begins in a world
// that is there: terrain and its colliders, trees, rocks, and the navmesh
// (which a player need not wait for and a creature test does). Each used to
// count its own warm-up frames, and a count is not a wait -- with vsync off
// ninety of them are over before the workers have placed a tree. Rendered
// with no body, so nobody falls through ground that has not arrived; the
// camera is put back. A mode that then moves somewhere else waits there
// itself. BIOMES_TEST_COLD=1 skips it: the A/B for "was it the loading".
void load_world_for_test_at(float x, float z, float ground);
void load_world_for_test() { load_world_for_test_at(g_spawn.x, g_spawn.z, g_spawn.ground); }

// ... and round anywhere else a test goes to.
void load_world_for_test_at(float x, float z, float ground) {
    if (std::getenv("BIOMES_TEST_COLD")) return;
    const engine::Camera was = g_camera;
    const bool vs = g_renderer.vsync();
    g_renderer.set_vsync(false);
    g_camera.x = x;
    g_camera.y = ground + 1.7f;
    g_camera.z = z;
    const double t0 = engine::startup_now_ms();
    int steady = 0, frames = 0;
    while (steady < kWorldSteady && engine::startup_now_ms() - t0 < 60000.0) {
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        if (copy_wanted()) {                             // --draw-mirror: it has to be told first,
            link_frame(0.0f, 0.0f);
            copy_host_frame(0.0f);                       // and the navmesh waits for the host's own trees
        }
        sync_physics_terrain();
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), 0.0f, v);
        g_renderer.render(v);
        if (g_nav_ok) g_nav.update(x, z, kNavRadius);
        steady = world_streamed() && (!g_nav_ok || g_nav.settled()) ? steady + 1 : 0;
        ++frames;
    }
    sync_physics_terrain();   // the last frame's: each chunk's heights are handed over once
    g_camera = was;
    g_renderer.set_vsync(vs);
    if (FILE* f = std::fopen("build/startup.txt", "a")) {
        std::fprintf(f, "           test world loaded round (%.0f, %.0f): %d frames, %.1f s%s\n", double(x), double(z), frames,
                     (engine::startup_now_ms() - t0) * 0.001, steady < kWorldSteady ? " -- GAVE UP WAITING" : "");
        std::fclose(f);
    }
}

// A frame of the loading screen, on the wall clock. Setting
// g_snap_walk_frames asks for one (a session entered, a snapshot, --no-menu).
constexpr float kLoadWorldMax = 30.0f;    // never hold someone out for ever: a pool that cannot fill
constexpr float kLoadLandMax = 2.0f;      // spawned in the air, on a boat: let them go
constexpr float kLoadFade = 0.9f;
void loading_frame(float wall_dt) {
    LoadingState& L = g_loading;
    auto enter = [&](LoadingState::Phase p) { L.phase = p; L.t = 0.0f; L.steady = 0; };
    if (g_snap_walk_frames >= 0 && L.phase != LoadingState::World) {
        enter(LoadingState::World);
        L.dark = 1.0f;
        return;
    }
    if (L.phase == LoadingState::None) return;
    L.t += wall_dt;
    if (L.phase == LoadingState::World) {
        L.dark = 1.0f;
        L.steady = world_streamed() ? L.steady + 1 : 0;
        if (L.steady < kWorldSteady && (L.t < kLoadWorldMax || (g_guest && !copy_caught_up()))) return;
        if (FILE* f = std::fopen("build/startup.txt", "a")) {
            std::fprintf(f, "           loading screen: the world round the player in %.1f s%s\n", L.t,
                         L.steady < kWorldSteady ? " -- GAVE UP WAITING" : "");
            std::fclose(f);
        }
        g_snap_walk_frames = -1;
        g_walk = true;
        g_physics.place_character(g_snap_feet[0], g_snap_feet[1] + 0.2f, g_snap_feet[2]);
        g_feed.let_jump(g_me.id);
        g_char_yaw = g_camera.yaw;
        g_have_prev_feet = false;
        if (g_snap_cam_dist >= 0.0f) g_cam_dist = g_snap_cam_dist;
        enter(LoadingState::Landing);
    } else if (L.phase == LoadingState::Landing) {
        const bool stands = g_physics.character_supported() || g_physics.medium() == engine::Medium::Swimming;
        L.steady = stands ? L.steady + 1 : 0;
        if (L.steady >= 5 || L.t >= kLoadLandMax) enter(LoadingState::Fading);
    } else {
        L.dark = (std::max)(0.0f, 1.0f - L.t / kLoadFade);
        if (L.t >= kLoadFade) { L.dark = 0.0f; enter(LoadingState::None); }
    }
}

// The session's opening weather: drawn from the climate of the biome the
// player loads in at (Weather::draw_start), so launches differ. startup.txt
// says what it drew.
engine::Weather::Sky g_start_sky = engine::Weather::kClear;
void draw_start_weather(float x, float z) {
    const engine::SeedGround& wg = g_world.ground();
    int bio[4];
    float bw[4];
    const int n = worldgen::biome_mix(wg.world(), wg.params(), x, z, bio, bw);
    engine::Weather& w = g_world.weather();
    const engine::Climate c = w.climate_of(bio, bw, n);
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    const uint64_t r = worldgen::hash64(uint64_t(q.QuadPart)) ^
                       uint64_t(std::chrono::system_clock::now().time_since_epoch().count());
    const double now = g_world.weather_time();
    g_start_sky = w.draw_start(c, now, r);
    if (FILE* f = std::fopen("build/startup.txt", "a")) {
        std::fprintf(f, "           opening weather: %s (storm %.2f), from odds of clear %.0f%%, rain %.0f%%, thunder %.0f%%"
                        " at (%.0f, %.0f)\n",
                     engine::Weather::sky_name(g_start_sky), w.storm_at(now), 100.0f * c.clear, 100.0f * c.rain,
                     100.0f * c.thunder, x, z);
        std::fclose(f);
    }
}

enum class Enter { Entered, Relaunch, Refused };

// Enters `world` with `character` in THIS process if it can: the world must
// be the seed built behind the menu and nothing may have been entered yet.
// Otherwise Relaunch (the caller starts the engine again with
// session_flags), or Refused with `err` saying why. `create` makes the
// world if it does not exist, from `seed`; a character that does not exist
// is always made -- a new person, who walks into the world's own hour.
Enter enter_session(const std::string& world_in, const std::string& char_in, bool create, uint64_t seed,
                    std::string& err) {
    const std::string world = engine::saves::clean_name(world_in);
    const std::string ch = engine::saves::clean_name(char_in);
    const std::string wd = engine::saves::world_dir(world);
    engine::saves::WorldMeta m;
    std::string merr;
    const bool exists = engine::saves::read_world_meta(wd, m, merr);
    if (exists) {
        if (m.generator != worldgen::kGeneratorVersion) {
            err = world + " was made by world generator v" + std::to_string(m.generator) + " and this build is v" +
                  std::to_string(worldgen::kGeneratorVersion) + ": it cannot be loaded. Regenerate it from its seed.";
            return Enter::Refused;
        }
        seed = m.seed;
    } else {
        if (!create) { err = "there is no world called " + world; return Enter::Refused; }
        if (engine::saves::path_exists(wd)) { err = wd + " is there and is not a world"; return Enter::Refused; }
    }
    if (!g_session.pristine || seed != engine::SeedGround::world_seed) return Enter::Relaunch;
    if (!g_surv_ok) { err = "the item table did not load, so there is no character to play"; return Enter::Refused; }

    g_world_name = world;
    g_char_name = ch;
    const uint32_t fid = g_world.ground().field_id();
    if (exists) {
        const WorldLoad wl = load_world(wd);
        if (wl.mismatch) { err = "cannot load " + world + ": " + wl.err; return Enter::Refused; }
    } else {
        // A new world starts at the clock block's hour, before dawn.
        g_clock.set(double(g_items.start_hour) * 3600.0);
        g_world.set_game_time(g_clock.seconds());
    }
    const std::string cp = engine::saves::character_path(ch);
    if (engine::saves::file_exists(cp)) {
        if (!load_character(cp, err)) { err = "cannot load " + ch + ": " + err; return Enter::Refused; }
    } else {
        g_surv.new_character();        // the world's clock stands
        explored_reset();
    }
    // Where they last stood in this world, else the start.
    engine::player::Survival::Place pl;
    if (g_surv.place(fid, pl)) {
        for (int k = 0; k < 3; ++k) g_snap_feet[k] = pl.pos[k];
        g_camera.yaw = pl.yaw;
    } else {
        g_snap_feet[0] = g_spawn.x;
        g_snap_feet[1] = g_spawn.ground + 0.5f;
        g_snap_feet[2] = g_spawn.z;
    }
    g_camera.x = g_snap_feet[0];
    g_camera.y = g_snap_feet[1] + 1.7f;
    g_camera.z = g_snap_feet[2];
    g_camera.pitch = -0.15f;
    draw_start_weather(g_snap_feet[0], g_snap_feet[2]);
    g_snap_cam_dist = -1.0f;
    g_snap_walk_frames = 90;
    g_session.front_end = false;
    g_session.pristine = false;
    g_session.active = true;
    g_session.message.clear();
    // What this character is owed here (ADR-022): the script asks the eagle.
    g_guide.clear();
    if (g_progress_ok) g_progress.session_start(g_me.id);
    // Saved at once, so a world or character made just now is on the menu's
    // lists even if the game dies before the first autosave.
    std::string serr;
    if (!save_session(serr)) hud_say("Save FAILED: " + serr);
    hud_say(std::string(exists ? "Entered " : "Made ") + world + " as " + ch);
    return Enter::Entered;
}

// --- What the main menu asks (engine.saves, engine.play, ...) -------------

engine::ui::SavesView saves_view() {
    engine::ui::SavesView v;
    for (const engine::saves::WorldEntry& e : engine::saves::list_worlds(worldgen::kGeneratorVersion)) {
        engine::ui::WorldSaveView w;
        w.name = e.name;
        w.why = e.why;
        w.modified = engine::saves::format_time(e.modified);
        w.seed = static_cast<unsigned long long>(e.meta.seed);
        w.generator = e.meta.generator;
        const double c = e.meta.has_clock ? e.meta.clock : 0.0;
        w.day = int(std::floor(c / 86400.0)) + 1;
        w.hour = float(std::fmod(c, 86400.0) / 3600.0);
        w.playable = e.current;
        v.worlds.push_back(w);
    }
    for (const engine::saves::CharacterEntry& e : engine::saves::list_characters()) {
        engine::ui::CharacterSaveView c;
        c.name = e.name;
        c.modified = engine::saves::format_time(e.modified);
        v.characters.push_back(c);
    }
    const engine::saves::LastSession ls = engine::saves::read_last_session();
    v.last_world = ls.world;
    v.last_character = ls.character;
    if (g_session.active) {
        v.world = world_name();
        v.character = g_char_name;
    }
    v.message = g_session.message;
    v.backdrop_seed = static_cast<unsigned long long>(engine::SeedGround::world_seed);
    v.generator = worldgen::kGeneratorVersion;
    v.front_end = g_session.front_end;
    v.active = g_session.active;
    v.friends = hosting_wanted();
    const engine::saves::LastJoin lj = engine::saves::read_last_join();
    // One just refused is still there to be put right.
    v.join_address = g_session.join_refused ? g_join_at : lj.address;
    v.join_password = lj.password;
    v.join_character = g_session.join_refused ? g_char_name : lj.character;
    return v;
}

// A seed as typed: digits are the number; anything else is hashed, so a
// word is a seed too; nothing at all is a fresh random one.
uint64_t seed_from_text(const std::string& t) {
    bool digits = !t.empty();
    for (char c : t) digits = digits && c >= '0' && c <= '9';
    if (digits && t.size() <= 19) return std::strtoull(t.c_str(), nullptr, 10);
    uint64_t h = 1469598103934665603ull;
    if (t.empty()) {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        const uint64_t parts[2] = {uint64_t(q.QuadPart), uint64_t(GetTickCount64())};
        for (uint64_t p : parts) { h ^= p; h *= 1099511628211ull; }
        return h % 1000000000ull;     // short enough to read out and type back
    }
    for (unsigned char c : t) { h ^= c; h *= 1099511628211ull; }
    return h;
}

std::string request_play(const engine::ui::PlayRequest& r) {
    if (g_session.active) return "a game is already running";
    if (engine::saves::clean_name(r.world) != r.world || r.world.empty())
        return "a world's name is letters, digits, '_' and '-'";
    if (engine::saves::clean_name(r.character) != r.character || r.character.empty())
        return "a character's name is letters, digits, '_' and '-'";
    const std::string wd = engine::saves::world_dir(r.world);
    uint64_t seed = engine::SeedGround::world_seed;
    engine::saves::WorldMeta m;
    std::string merr;
    const bool exists = engine::saves::read_world_meta(wd, m, merr);
    if (r.create) {
        if (exists || engine::saves::path_exists(wd)) return "there is already a world called " + r.world;
        seed = seed_from_text(r.seed);
    } else if (exists) {
        seed = m.seed;
    }
    std::string err;
    want_hosting(r.friends);
    const Enter e = enter_session(r.world, r.character, r.create, seed, err);
    if (e == Enter::Entered) return "";
    if (e == Enter::Refused) {
        g_session.message = err;
        return err;
    }
    g_session.relaunch = session_flags(r.world, r.character, seed, r.create);
    PostQuitMessage(0);
    return "relaunch";
}

std::string delete_save(const std::string& kind, const std::string& name) {
    if (engine::saves::clean_name(name) != name) return "no such save";
    std::string err;
    if (kind == "world") {
        if (g_session.active && name == world_name()) return "that world is being played";
        const std::string wd = engine::saves::world_dir(name);
        if (!engine::saves::trash_path(wd, err)) return err;
        if (engine::saves::path_exists(wd + ".old")) engine::saves::trash_path(wd + ".old", err);
        return "";
    }
    if (kind == "character") {
        if (g_session.active && name == g_char_name) return "that character is being played";
        const std::string cp = engine::saves::character_path(name);
        if (!engine::saves::trash_path(cp, err)) return err;
        for (const std::string& extra : {cp + ".old", cp + ".aside", engine::map::explored_dir_for(cp)})
            if (engine::saves::path_exists(extra)) engine::saves::trash_path(extra, err);
        return "";
    }
    return "no such kind of save";
}

// An outdated world is never loaded. Regenerating it keeps it, renamed
// <name>_v<generator> (still listed, still refused, deletable), and puts a
// FRESH world under its name from the same seed: a world.txt and nothing
// else, which load_world reads as a world where nothing has happened.
std::string regenerate_world(const std::string& name) {
    if (engine::saves::clean_name(name) != name) return "no such world";
    const std::string wd = engine::saves::world_dir(name);
    engine::saves::WorldMeta m;
    std::string err;
    if (!engine::saves::read_world_meta(wd, m, err)) return err;
    if (m.generator == worldgen::kGeneratorVersion) return name + " is already current";
    std::string keep = name + "_v" + std::to_string(m.generator);
    for (int n = 2; engine::saves::path_exists(engine::saves::world_dir(keep)); ++n)
        keep = name + "_v" + std::to_string(m.generator) + "_" + std::to_string(n);
    if (!engine::saves::rename_path(wd, engine::saves::world_dir(keep), err)) return err;
    if (engine::saves::path_exists(wd + ".old")) {
        std::string oerr;
        engine::saves::rename_path(wd + ".old", engine::saves::world_dir(keep) + ".old", oerr);
    }
    engine::saves::WorldMeta fresh;
    fresh.name = name;
    fresh.seed = m.seed;
    fresh.generator = worldgen::kGeneratorVersion;
    fresh.field_id = engine::SeedGround::field_id_for(m.seed);
    fresh.clock = double(g_items.start_hour) * 3600.0;
    fresh.has_clock = true;
    if (!engine::saves::make_dirs(wd) || !engine::saves::write_world_meta(wd, fresh, err)) return err;
    // The kept one's world.txt names it under its new folder.
    engine::saves::WorldMeta old = m;
    old.name = keep;
    std::string werr;
    engine::saves::write_world_meta(engine::saves::world_dir(keep), old, werr);
    return "";
}

std::string save_and_quit(bool to_menu) {
    if (g_session.active) {
        std::string err;
        if (!save_session(err)) return "Save FAILED: " + err;
    }
    if (to_menu) g_session.relaunch = session_flags("", "", engine::SeedGround::world_seed, false);
    PostQuitMessage(0);
    return "";
}

// F8: a folder that stands someone else exactly here. snapshot.txt's "args:"
// line is command-line flags (camera, time, fixed weather, exposure, torch,
// walking), which --snapshot <dir> appends to the command line; the rest of
// the folder is a WORLD save and a character (save_world, save_character --
// F6's own); shot.bmp and shot.bmp.txt
// are this view as a still, its exposure report included (the meter, the
// histogram), so what the screen showed can be compared with what a rerun
// shows. Returns the folder, or "" if it could not be written.
// Where F8 writes: a test points it somewhere of its own, as it points the
// saves root, so a test's snapshot never lands among the player's.
std::string g_snapshot_root = "build/snapshots";
std::string write_snapshot(const engine::ViewConstants& view) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[64];
    std::snprintf(name, sizeof name, "%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    engine::saves::make_dirs(g_snapshot_root);
    const std::string dir = g_snapshot_root + "/" + name;
    if (!CreateDirectoryA(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return "";
    std::string err;
    // A COPY OF THE WORLD (ADR-015 decision 10): every file F6 writes for
    // the world -- the edits, the felled trees, what is BUILT (a snapshot is
    // for standing exactly where someone was, and that is as likely to be a
    // hut as a hillside), the creatures, the drops, the picks, the clock and
    // the world state -- through the same save_world F6 uses, so the two
    // cannot drift. And, optionally per the decision, the character.
    save_world(dir, err);
    if (g_surv_ok) save_character(dir + "/character.txt", err);
    FILE* f = std::fopen((dir + "/snapshot.txt").c_str(), "w");
    if (!f) return "";
    const engine::WeatherState& ws = g_world.weather_state();
    float heading = std::atan2(ws.wind_dir[1], ws.wind_dir[0]) * 57.29578f;
    if (heading < 0.0f) heading += 360.0f;
    std::fprintf(f, "args: --cam %.3f %.3f %.3f %.5f %.5f --time %.4f --sea-state %.4f --wind %.3f --wind-dir %.2f "
                    "--swell %.3f --ev-comp %.2f",
                 g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch, g_renderer.time_of_day(),
                 g_world.sea_state(), ws.wind_speed, heading, ws.swell_hs, g_renderer.ev_comp());
    if (g_world.rain_override() >= 0.0f) std::fprintf(f, " --rain %.3f", g_world.rain_override());
    // The ground's wetness is the weather's recent history, not its state
    // now: fixing the storm dial alone left a soaked tunnel dry on replay,
    // and dry soil is twice as bright.
    {
        float wet_now = 0.0f, puddle_now = 0.0f;
        g_renderer.wetness(wet_now, puddle_now);
        std::fprintf(f, " --wet %.3f", wet_now);
    }
    if (g_renderer.carried_torch()) std::fprintf(f, " --torch");
    if (engine::SeedGround::world_seed != 0)
        std::fprintf(f, " --seed %llu", static_cast<unsigned long long>(engine::SeedGround::world_seed));
    // Campfires (V), each where it stands.
    for (const engine::LocalLight& l : g_renderer.lights())
        std::fprintf(f, " --fire %.3f %.3f %.3f", l.pos[0], l.pos[1], l.pos[2]);
    if (g_walk) std::fprintf(f, " --snap-walk %.3f %.3f %.3f %.3f", g_feet[0], g_feet[1], g_feet[2], g_cam_dist);
    std::fprintf(f, "\n");
    std::fprintf(f, "# Reproduce: engine.exe --snapshot %s   (window, standing here)\n", dir.c_str());
    std::fprintf(f, "#            engine.exe --snapshot %s --shot build/repro.bmp   (this view as a still)\n",
                 dir.c_str());
    std::fprintf(f, "# world: field id %08x; walking: %s; feet (%.2f, %.2f, %.2f); edits: %zu voxels in %zu bricks\n",
                 g_world.ground().field_id(), g_walk ? "yes" : "no", g_feet[0], g_feet[1], g_feet[2],
                 g_world.edits().edited_voxels(), g_world.edits().brick_count());
    std::fprintf(f, "# near field: %s, %s; heightfield GI %s\n", g_renderer.near_field_on() ? "on" : "off",
                 g_renderer.near_field().ready() ? "ready" : "not ready", g_renderer.hfgi() ? "on" : "off");
    std::fprintf(f, "# campfires: %zu; pieces built: %zu; a world (world.txt and its files) and a character "
                    "(character.txt); not kept: logs' poses beyond trees.bin, the clock's own weather\n",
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
    // BIOMES_NO_VSYNC=1: present as fast as the frame goes, whatever the
    // saved settings say -- what --profile-log needs to see the frame's own
    // cost rather than the display's cadence.
    static const bool no_vsync = std::getenv("BIOMES_NO_VSYNC") != nullptr;
    if (no_vsync) d.vsync = false;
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

#include "engine/hair/hair_test.inl"

bool hosting_wanted();
void want_hosting(bool on);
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

    // Audio: the options screen too, saved (docs/adr-020-audio.md). The
    // volumes are kept whether or not a device opened, so a saved setting
    // survives a run that was silent.
    {
        const char* A = "Audio";
        using engine::audio::Bus;
        range("vol_master", A, "Master volume", 0.0f, 1.0f, 0.05f, "",
              [] { return g_audio.master(); }, [](float v) { g_audio.set_master(v); });
        range("vol_effects", A, "Effects", 0.0f, 1.0f, 0.05f, "",
              [] { return g_audio.bus_volume(Bus::World); }, [](float v) { g_audio.set_bus_volume(Bus::World, v); });
        range("vol_ambience", A, "Ambience", 0.0f, 1.0f, 0.05f, "",
              [] { return g_audio.bus_volume(Bus::Ambience); },
              [](float v) { g_audio.set_bus_volume(Bus::Ambience, v); });
        range("vol_interface", A, "Interface", 0.0f, 1.0f, 0.05f, "",
              [] { return g_audio.bus_volume(Bus::Ui); }, [](float v) { g_audio.set_bus_volume(Bus::Ui, v); });
    }

    // Graphics: the options screen, saved.
    const char* G = "Graphics";
    toggle("shadows", G, "Sun shadows", [&] { return R.shadows(); }, [&](bool b) { R.set_shadows(b); });
    toggle("light_shadows", G, "Torch and fire shadows", [&] { return R.light_shadows(); },
           [&](bool b) { R.set_light_shadows(b); });
    toggle("ao", G, "Ambient occlusion", [&] { return R.ao(); }, [&](bool b) { R.set_ao(b); });
    range("ao_strength", G, "Ambient occlusion strength", 0.25f, 4.0f, 0.05f, "x",
          [&] { return R.ao_strength(); }, [&](float v) { R.set_ao_strength(v); });
    toggle("contact", G, "Contact shadows", [&] { return R.contact(); }, [&](bool b) { R.set_contact(b); });
    toggle("taa", G, "Temporal anti-aliasing", [&] { return R.taa(); }, [&](bool b) { R.set_taa(b); });
    toggle("pom", G, "Parallax occlusion", [&] { return R.pom(); }, [&](bool b) { R.set_pom(b); });
    range("pom_depth", G, "Parallax depth", 0.25f, 2.0f, 0.05f, "x",
          [&] { return R.pom_depth(); }, [&](float v) { R.set_pom_depth(v); });
    toggle("hfgi", G, "Terrain bounce light", [&] { return R.hfgi(); }, [&](bool b) { R.set_hfgi(b); });
    toggle("canopy", G, "Canopy shade", [&] { return R.canopy(); }, [&](bool b) { R.set_canopy(b); });
    toggle("foliage", G, "Ground cover", [&] { return R.foliage_on(); }, [&](bool b) { R.set_foliage(b); });
    toggle("undergrowth", G, "Bushes, ferns and flowers", [&] { return R.undergrowth_on(); }, [&](bool b) { R.set_undergrowth(b); });
    range("plant_density", G, "Plant density", 0.0f, 1.0f, 0.05f, "x",
          [&] { return R.undergrowth().look.density; }, [&](float v) { R.undergrowth().look.density = v; });
    // Where the full meshes hand over to the coarser ones: what a player sees
    // as pop-in, against what the denser cards cost.
    range("plant_detail", G, "Bush detail distance", 15.0f, 120.0f, 5.0f, "m",
          [&] { return R.undergrowth().look.detail_m; }, [&](float v) { R.undergrowth().look.detail_m = v; });
    toggle("hair", G, "Strand hair", [&] { return R.hair().settings().on; }, [&](bool b) { R.hair().settings().on = b; });
    range("hair_density", G, "Strand hair density", 0.25f, 2.0f, 0.05f, "x",
          [&] { return R.hair().settings().density; }, [&](float v) { R.hair().settings().density = v; });
    // Counts only where a head fills the view: at half size, or a quarter, to fit.
    choice("hair_detail", G, "Strand hair close-up detail", {"Low", "Medium", "High (full resolution)"},
           [&] { return float(R.hair().settings().detail); }, [&](float v) { R.hair().settings().detail = int(v); });
    range("hair_shadow", "Hair", "Self shadow", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.hair().settings().self_shadow; }, [&](float v) { R.hair().settings().self_shadow = v; });
    range("hair_ambient", "Hair", "Sky light", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.hair().settings().ambient; }, [&](float v) { R.hair().settings().ambient = v; });
    range("hair_sheen", "Hair", "Sheen from the sky", 0.0f, 4.0f, 0.05f, "x",
          [&] { return R.hair().settings().sheen; }, [&](float v) { R.hair().settings().sheen = v; });
    range("hair_fire_day", "Hair", "Firelight by day", 0.0f, 1.0f, 0.05f, "",
          [&] { return R.hair().settings().fire_day; }, [&](float v) { R.hair().settings().fire_day = v; });
    range("hair_wind", "Hair", "Wind", 0.0f, 4.0f, 0.05f, "x",
          [&] { return R.hair().settings().wind; }, [&](float v) { R.hair().settings().wind = v; });
    range("hair_water", "Hair", "Water's eddies", 0.0f, 4.0f, 0.05f, "x",
          [&] { return R.hair().settings().water; }, [&](float v) { R.hair().settings().water = v; });
    range("hair_wet", "Hair", "Wetness (-1 the weather's)", -1.0f, 1.0f, 0.05f, "",
          [&] { return R.hair().settings().wet; }, [&](float v) { R.hair().settings().wet = v; });
    range("plant_scatter", "Plants", "Light through a bush", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.undergrowth().look.scatter; }, [&](float v) { R.undergrowth().look.scatter = v; });
    range("plant_through", "Plants", "Light through a leaf", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.undergrowth().look.through; }, [&](float v) { R.undergrowth().look.through = v; });
    range("plant_gloss", "Plants", "Leaf gloss", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.undergrowth().look.gloss; }, [&](float v) { R.undergrowth().look.gloss = v; });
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
    // ADR-018 decision 6: how a dead body goes. 0 it fades away whole; 1 a
    // realistic burst; 3 ludicrous. Counts and chunk size, by the body's mass.
    range("gore", G, "Gore", 0.0f, kGoreSliderMax, 0.25f, "x", [&] { return g_gore; }, [&](float v) { g_gore = v; });
    // The player's Brightness: a display gamma (dark vision's last step).
    range("brightness", G, "Brightness", 0.6f, 1.8f, 0.05f, "", [&] { return R.dark_vision().brightness; },
          [&](float v) { R.dark_vision().brightness = v; });
    range("tree_distance", G, "Tree draw distance", 100.0f, 2000.0f, 50.0f, "m",
          [&] { return R.tree_settings().max_dist; }, [&](float v) { R.tree_settings().max_dist = v; });
    range("tree_detail", G, "Tree detail distance", 30.0f, 150.0f, 5.0f, "m",
          [&] { return R.tree_settings().lod0_dist; }, [&](float v) { R.tree_settings().lod0_dist = v; });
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
    // The RENDER SCALE (ADR-024 phase 2): the scene is drawn at this share
    // of the window's size and upscaled to it. Below 1 it is the frame-time
    // lever, and until FSR arrives (phase 3) it only resamples, so it softens.
    choice("render_scale", G, "Render scale",
           // FSR's own ratios: performance 2.0, balanced 1.7, quality 1.5,
           // ultra quality 1.3 (phase 3 names them by these).
           {"50% (performance)", "59% (balanced)", "67% (quality)", "77% (ultra quality)", "100%"},
           [&] {
               const float k = R.render_scale();
               return k < 0.55f ? 0.0f : k < 0.63f ? 1.0f : k < 0.72f ? 2.0f : k < 0.88f ? 3.0f : 4.0f;
           },
           [&](float v) {
               static const float kScales[5] = {0.5f, 1.0f / 1.7f, 1.0f / 1.5f, 1.0f / 1.3f, 1.0f};
               const int i = int(v + 0.5f);
               R.set_render_scale(kScales[i < 0 ? 0 : (i > 4 ? 4 : i)]);
           });
    // THE UPSCALER (ADR-024 phase 3): our own TAA, or AMD's FSR (4.1 where
    // the card has it, 3.1.6 otherwise) in its place at every render scale.
    // FSR needs the SDK fetched (tools/fsr/fetch_fsr.py); without it the
    // choice stays TAA, and the shot report says why.
    choice("upscaler", G, "Upscaler", {"TAA (built in)", "AMD FSR"},
           [&] { return float(R.upscaler()); }, [&](float v) { R.set_upscaler(v > 0.5f ? 1 : 0); });
    choice("shadow_quality", G, "Shadow resolution",
           {"Low (64 MB)", "Medium (256 MB)", "High (256 MB)", "Very high (576 MB)", "Ultra (1024 MB)"},
           [&] { return R.shadow_quality(); }, [&](float v) { R.set_shadow_quality(v); });
    // The clouds' march against the render size, each way.
    choice("cloud_quality", G, "Cloud resolution", {"Low (quarter)", "Medium (half)", "High (full)"},
           [&] { return R.cloud_quality(); }, [&](float v) { R.set_cloud_quality(v); });
    // Depth of field (Valheim's kind: the view focuses on what it looks at,
    // and what lies beyond blurs). The focus never comes nearer than the
    // first distance or, on land and sea, goes further than the second (whose
    // top is the far plane); looking at the sky focuses on the sky.
    toggle("dof", G, "Depth of field", [&] { return R.depth_of_field().on; },
           [&](bool b) { R.depth_of_field().on = b; });
    range("dof_strength", G, "Depth of field strength", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.depth_of_field().strength; }, [&](float v) { R.depth_of_field().strength = v; });
    range("dof_min", G, "Nearest focus", 1.0f, 500.0f, 1.0f, "m",
          [&] { return R.depth_of_field().min_focus; },
          [&](float v) {
              R.depth_of_field().min_focus = v;
              if (R.depth_of_field().max_focus < v) R.depth_of_field().max_focus = v;
          });
    range("dof_max", G, "Furthest focus", 10.0f, 16000.0f, 10.0f, "m",
          [&] { return R.depth_of_field().max_focus; },
          [&](float v) {
              R.depth_of_field().max_focus = v;
              if (R.depth_of_field().min_focus > v) R.depth_of_field().min_focus = v;
          });
    // ... and its finer dials, live in the tuning panel.
    range("dof_focus_time", "Depth of field", "Focus time", 0.0f, 3.0f, 0.05f, "s",
          [&] { return R.depth_of_field().focus_time; }, [&](float v) { R.depth_of_field().focus_time = v; });
    range("dof_max_blur", "Depth of field", "Largest blur", 0.002f, 0.05f, 0.001f, "of height",
          [&] { return R.depth_of_field().max_blur; }, [&](float v) { R.depth_of_field().max_blur = v; });
    range("dof_fixed", "Depth of field", "Fixed focus (0 auto)", 0.0f, 16000.0f, 5.0f, "m",
          [&] { return R.depth_of_field().fixed_focus; }, [&](float v) { R.depth_of_field().fixed_focus = v; });

    // Time.
    range("time", "Time", "Time of day", 0.0f, 24.0f, 0.05f, "h",
          [&] { return R.time_of_day(); }, [&](float v) { R.set_time_of_day(v); });
    range("golden_stretch", "Time", "Golden hours: length", 1.0f, 8.0f, 0.25f, "x",
          [&] { return R.golden_stretch(); }, [&](float v) { R.set_golden_stretch(v); });
    range("golden_hues", "Time", "Golden hours: colour", 0.0f, 2.0f, 0.05f, "x",
          [&] { return R.golden_hues(); }, [&](float v) { R.set_golden_hues(v); });
    toggle("time_lapse", "Time", "Run the clock (1 h / 10 s)", [] { return g_time_lapse; },
           [](bool b) { g_time_lapse = b; });

    // Weather. Setting the storm or the wind fixes the dial; "automatic"
    // hands it back to the seed's weather.
    const char* W = "Weather";
    toggle("weather_auto", W, "Automatic weather", [&] { return g_world.weather().automatic(); },
           [&](bool b) { if (b) g_world.weather().set_auto(); else g_world.set_sea_state(g_world.sea_state()); });
    range("storm", W, "Storm", 0.0f, 1.0f, 0.01f, "", [&] { return g_world.sea_state(); },
          [&](float v) { g_world.set_sea_state(v); });
    range("wind", W, "Wind speed", 0.0f, 30.0f, 0.5f, "m/s", [&] { return g_world.weather_state().wind_speed; },
          [&](float v) { g_world.weather().set_wind(v); });
    range("wind_dir", W, "Wind heading", 0.0f, 359.0f, 1.0f, "deg",
          [&] {
              const engine::WeatherState& w = g_world.weather_state();
              float h = std::atan2(w.wind_dir[1], w.wind_dir[0]) * 57.29578f;
              return h < 0.0f ? h + 360.0f : h;
          },
          [&](float v) { g_world.weather().set_heading(v * 0.01745329f); });
    range("swell", W, "Swell height", 0.0f, 4.0f, 0.05f, "m", [&] { return g_world.weather_state().swell_hs; },
          [&](float v) { g_world.weather().set_swell(v); });
    toggle("rain_auto", W, "Rain follows the storm", [&] { return g_world.rain_override() < 0.0f; },
           [&](bool b) { g_world.set_rain(b ? -1.0f : R.rain_intensity()); });
    range("rain", W, "Rain", 0.0f, 1.0f, 0.01f, "", [&] { return R.rain_intensity(); },
          [&](float v) { g_world.set_rain(v); });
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
    range("cloud_shadow_soft", W, "Cloud shadow softness", 0.0f, 150.0f, 5.0f, "m",
          [&] { return R.cloud_shadow_soft(); }, [&](float v) { R.set_cloud_shadow_soft(v); });
    range("cloud_crisp", W, "Cloud fine detail", 0.0f, 2.0f, 0.05f, "x",
          [&] { return R.cloud_crisp(); }, [&](float v) { R.set_cloud_crisp(v); });
    range("cloud_cirrus", W, "High cloud (cirrus)", 0.0f, 2.0f, 0.05f, "x",
          [&] { return R.cloud_cirrus(); }, [&](float v) { R.set_cloud_cirrus(v); });
    range("sky_facing", "Lighting", "Sky light by direction", 0.0f, 2.0f, 0.05f, "x",
          [&] { return R.sky_facing(); }, [&](float v) { R.set_sky_facing(v); });
    range("leaf_bounce", "Lighting", "Green light under crowns", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.leaf_bounce(); }, [&](float v) { R.set_leaf_bounce(v); });
    range("stars", W, "Stars", 0.0f, 3.0f, 0.05f, "x",
          [&] { return R.stars(); }, [&](float v) { R.set_stars(v); });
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
    // How much a draught makes a flame gutter. 1 ships; 0 leaves every
    // flame at its authored flicker whatever the weather, which is the
    // A/B -- and how violent a campfire in a gale should look is a taste
    // nobody has had a dial for until now.
    // THE LINE TO THE HOST (engine/server/link.h): 0 and 0 is through memory.
    range("net_ping", "Network", "Ping", 0.0f, 500.0f, 10.0f, "ms",
          [&] { return g_link.ping() * 1000.0f; }, [&](float v) { g_link.rough(v * 0.001f, g_link.loss()); });
    toggle("on_map", "Play", "Friends see me on their maps", [] { return !g_me.hidden; }, [](bool b) { g_me.hidden = !b; });
    toggle("host", "Network", "Let friends join", [&] { return hosting_wanted(); }, [&](bool b) { want_hosting(b); });
    toggle("draw_mirror", "Network", "Draw what a player is told", [&] { return copy_wanted(); }, [&](bool b) { want_copy(b); });
    range("friends", "Network", "Scripted friends", 0.0f, 3.0f, 1.0f, "",
          [&] { return float(g_friends_want); }, [&](float v) { g_friends_want = int(v + 0.5f); });
    range("net_loss", "Network", "Lost", 0.0f, 30.0f, 1.0f, "%",
          [&] { return g_link.loss() * 100.0f; }, [&](float v) { g_link.rough(g_link.ping(), v * 0.01f); });
    range("flame_draught", "Lighting", "Wind on flames", 0.0f, 3.0f, 0.1f, "",
          [&] { return R.flame_draught_gain(); }, [&](float v) { R.set_flame_draught(v); });
    // How far a flame own centre wanders, which is what moves the
    // shadows it throws. 0 pins it and they stand still: the A/B.
    range("flame_wander", "Lighting", "Flame wander", 0.0f, 3.0f, 0.1f, "",
          [&] { return R.flame_wander_gain(); }, [&](float v) { R.set_flame_wander(v); });
    // FIRE BY DAY: how far flames, sparks, embers and a burning piece's
    // glow follow the eye up into daylight (Renderer::fire_gain). 1 keeps a
    // fire as bright against the scene at noon as at midnight, and at noon
    // that clips the ember bed to a flat orange (a half-float target holds
    // four stops over daylight grey, not the seven a night fire sits at);
    // 0.9 ships, three stops shy of it, with the flames plain at 20 m and
    // the bed still textured. 0 is the authored night nits at every hour --
    // invisible by day -- and the A/B.
    // The water a ship's bow throws driving into a wave (bow_frame).
    // The shore's foam and the ring round what stands in the water (water.hlsl).
    range("shore_foam", "Water", "Shore foam", 0.0f, 2.0f, 0.1f, "",
          [&] { return engine::FoamPattern::shore_gain; }, [&](float v) { engine::FoamPattern::shore_gain = v; });
    range("bow_spray", "Water", "Bow spray", 0.0f, 2.0f, 0.1f, "",
          [&] { return g_bow_gain; }, [&](float v) { g_bow_gain = v; });
    range("fire_day", "Lighting", "Fire by day", 0.0f, 1.0f, 0.05f, "",
          [&] { return R.fire_day(); }, [&](float v) { R.set_fire_day(v); });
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
    // THE SURFACE CACHE'S FLAT VALUE (docs/adr-012 phase 0). Here because
    // phase 0 has one thing to look at and this is it: at 1.0 the cache is
    // the identity and the picture cannot move, and sliding it is how a
    // person sees for themselves that every piece is drawn through it.
    // Phase 1 traces, and this knob goes with the fill it belongs to.
    range("build_lightmap_fill", "Build", "Surface cache fill (debug)",
          0.0f, 2.0f, 0.05f, "", [&] { return R.build_lightmap_fill(); },
          [&](float v) { R.set_build_lightmap_fill(v); });
    toggle("build_lightmap", "Build", "Surface cache read",
           [&] { return R.build_lightmap_on(); }, [&](bool b) { R.set_build_lightmap(b); });
    toggle("build_trace", "Build", "Surface cache traced",
           [&] { return R.build_trace_on(); }, [&](bool b) { R.set_build_trace(b); });
    // INFINITE MATERIALS for build testing (survival.h). In the tuning
    // panel rather than the options screen because it is a debug dial,
    // live and never saved: `, the panel, this toggle, and every piece in
    // the build menu is buildable for nothing with the bag untouched.
    toggle("build_free", "Build", "Free materials (debug)",
           [] { return g_surv_ok && g_surv.free_materials(); },
           [](bool b) { if (g_surv_ok) g_surv.set_free_materials(b); });
    // THE JACKHAMMER, for dig testing (ADR-009 decision 13: a testing item
    // in no recipe). --give jackhammer only reaches the bag at startup, and
    // a session that loads a character replaces the bag after it; this is
    // live. On gives one (through give(), so it is HELD as anything picked
    // up is); off takes every one away, put down first if it is in hand.
    toggle("build_jackhammer", "Build", "Jackhammer in the bag (debug)",
           [] {
               if (!g_surv_ok) return false;
               const int it = g_items.find("jackhammer");
               return it >= 0 && g_surv.inventory().count_of(it) > 0;
           },
           [](bool b) {
               if (!g_surv_ok) return;
               const int it = g_items.find("jackhammer");
               if (it < 0) return;
               const int have = g_surv.inventory().count_of(it);
               if (b) {
                   if (have == 0 && g_surv.give(it, 1) > 0) g_surv.say("No room for a jackhammer");
                   return;
               }
               const int eq = g_surv.equipped();
               if (eq >= 0 && g_surv.inventory().at(eq).item == it) g_surv.use_slot(eq);
               if (have > 0) g_surv.inventory().remove(it, have);
           });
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
    // The baked leaf masks (leaf_mask.hlsl) against the leaves computed per
    // fragment, live.
    toggle("leaf_mask", "Trees", "Baked leaf masks", [&] { return R.tree_settings().leaf_mask; },
           [&](bool b) { R.tree_settings().leaf_mask = b; });
    // The broadleaf trees' photographed leaves against the procedural ones.
    toggle("photo_leaves", "Trees", "Photographed leaves", [&] { return R.tree_settings().photo_leaves; },
           [&](bool b) { R.tree_settings().photo_leaves = b; });
    // How far a needle's baked roundness tilts a conifer spray's normal
    // (leaf_mask.hlsl B A); 0 lights the sprays by the crown's normal alone.
    range("needle_normals", "Trees", "Needle normals", 0.0f, 2.0f, 0.05f, "",
          [&] { return R.tree_settings().needle_normals; },
          [&](float v) { R.tree_settings().needle_normals = v; });
    toggle("grass_prepass", "Trees", "Grass depth prepass", [&] { return R.grass_prepass(); },
           [&](bool b) { R.set_grass_prepass(b); });
    // Terrain: its depth prepass, live, for A/B (--no-terrain-prepass).
    toggle("terrain_prepass", "Terrain", "Depth prepass", [&] { return R.terrain_prepass(); },
           [&](bool b) { R.set_terrain_prepass(b); });
}

// Brings the UI up over the window loop. Failure leaves the engine as it was
// before the UI existed (Esc releases the mouse, then quits); the reason is
// in build/ui_log.txt.
// --- The map (ADR-016) -------------------------------------------------------
// The picture is painted from the seed on a WORKER (map_paint.h), started the
// first time the UI comes up -- a headless mode that never shows a map never
// pays for one -- and handed to the draw pass on the main thread when it is
// done. Nothing about it is saved: it is a pure function of the seed.
struct MapPaintJob {
    std::thread thread;
    std::atomic<bool> done{false}, cancel{false};
    bool started = false, ok = false, handed = false;
    engine::map::MapImage image;
    std::string error;
    // A std::thread still joinable at static destruction is std::terminate.
    ~MapPaintJob() {
        cancel = true;
        if (thread.joinable()) thread.join();
    }
};
MapPaintJob g_map_job;
engine::map::MapRenderer g_map_draw;
bool g_map_draw_ok = false;
const int kMapSize = 2048;

// What the character has explored of this world (explored.h), and the
// numbers that reveal it (game/data/map.json). Made the first time anything
// asks, since the extent is the world's.
engine::map::ExploredMask g_explored;
engine::map::MapTuning g_map_tuning;
bool g_map_reveal_cmdline = false;   // --map-reveal
float g_explore_last[2] = {0.0f, 0.0f};
bool g_explore_have_last = false;

void ensure_explored() {
    if (g_explored.size() > 0) return;
    std::string err;
    if (!engine::map::load_map_tuning("game/data/map.json", g_map_tuning, err)) {
        if (FILE* ef = std::fopen("build/engine_error.txt", "a")) {
            std::fprintf(ef, "map tuning not loaded (defaults used):\n%s\n", err.c_str());
            std::fclose(ef);
        }
    }
    g_explored.init(kMapSize, 2.0f * g_world.ground().params().radius);
    if (g_map_tuning.reveal_all || g_map_reveal_cmdline) g_explored.fill();
    g_map_draw.set_fog(g_map_tuning.fog[0], g_map_tuning.fog[1], g_map_tuning.fog[2]);
}

// Reveals round the player's feet whenever they have moved a step -- on
// foot or swimming, never flying: the debug camera is not anybody.
void discover_near(engine::player::Player& p) {
    if (!g_surv_ok || g_guest) return;           // a guest's are the host's to see (look_about)
    g_company.discover_m = g_map_tuning.discover_m;
    g_company.look_step_m = g_map_tuning.explore_step_m;
    g_company.come_upon(p);
}
// ... once every few steps, for somebody at another machine.
void look_about(engine::player::Player& p) {
    if (g_story.with(p.id) && !g_story.in(p.id)) return;      // what they have come upon already is still to be said
    if (std::hypot(p.feet[0] - p.looked[0], p.feet[2] - p.looked[1]) < g_map_tuning.explore_step_m) return;
    p.looked[0] = p.feet[0];
    p.looked[1] = p.feet[2];
    discover_near(p);
}
void explore_frame() {
    if (!g_walk) {
        g_explore_have_last = false;
        return;
    }
    ensure_explored();
    const float dx = g_feet[0] - g_explore_last[0], dz = g_feet[2] - g_explore_last[1];
    const float step = g_map_tuning.explore_step_m;
    if (g_explore_have_last && dx * dx + dz * dz < step * step) return;
    g_explored.reveal(g_feet[0], g_feet[2], g_map_tuning.explore_radius_m, g_map_tuning.explore_fade_m);
    g_explore_last[0] = g_feet[0];
    g_explore_last[1] = g_feet[2];
    g_explore_have_last = true;
    // ...and the sites they have come near (ADR-016 decision 3), on the
    // same step: ONCE per character per site, recorded whether or not the
    // script pins it, so a pin the player deletes does not come back.
    discover_near(g_me);
}

bool explored_save(const std::string& character_path, std::string& err) {
    ensure_explored();
    const std::string dir = engine::map::explored_dir_for(character_path);
    if (!engine::saves::make_dirs(dir)) {
        err = "cannot make " + dir;
        return false;
    }
    return g_explored.save(dir, g_world.ground().field_id(), err);
}

// A mask that will not load is not a reason to refuse the character: the
// map starts unexplored and the file is left for someone to look at.
void explored_load(const std::string& character_path) {
    ensure_explored();
    std::string err;
    if (!g_explored.load(engine::map::explored_dir_for(character_path), g_world.ground().field_id(), err)) {
        g_explored.clear();
        if (FILE* ef = std::fopen("build/engine_error.txt", "a")) {
            std::fprintf(ef, "explored map not loaded (starting unexplored):\n%s\n", err.c_str());
            std::fclose(ef);
        }
    }
    if (g_map_tuning.reveal_all || g_map_reveal_cmdline) g_explored.fill();
    g_explore_have_last = false;   // reveal where they stand next frame
}

// A new character has explored nothing of this world.
void explored_reset() {
    ensure_explored();
    g_explored.clear();
    if (g_map_tuning.reveal_all || g_map_reveal_cmdline) g_explored.fill();
    g_explore_have_last = false;
}

void start_map_paint() {
    if (g_map_job.started) return;
    g_map_job.started = true;
    g_map_job.thread = std::thread([] {
        const engine::SeedGround& wg = g_world.ground();
        std::vector<float> rgb;
        std::string err;
        bool ok = engine::map::load_map_colours(wg.table(), "worldgen/data/archetypes.json", rgb, err);
        // Half the cores: the paint overlaps the streaming's first seconds,
        // and a window that stutters on its first frames to save a quarter
        // of a second on a map nobody has opened yet is the wrong trade.
        const unsigned hw = std::thread::hardware_concurrency();
        if (ok) ok = engine::map::paint_map(wg.world(), wg.params(), wg.table(), rgb, kMapSize,
                                            int(hw > 2 ? hw / 2 : 1), g_map_job.image, &g_map_job.cancel);
        if (!ok && err.empty()) err = "the paint was cancelled";
        g_map_job.error = err;
        g_map_job.ok = ok;
        g_map_job.done = true;
    });
}

// For a still and the test: the map has to be there before it is shot.
bool wait_map_paint() {
    start_map_paint();
    if (g_map_job.thread.joinable()) g_map_job.thread.join();
    return g_map_job.ok;
}

// Where the player is, for the arrow and for map(): the body's feet on foot,
// the camera flying. Facing is the camera's (Camera: forward = sin, cos yaw).
void map_player(float& x, float& z, float& fx, float& fz) {
    x = g_camera.x;
    z = g_camera.z;
    if (g_walk) {
        float f[3];
        g_physics.character_position(f);
        x = f[0];
        z = f[2];
    }
    fx = std::sin(g_camera.yaw);
    fz = std::cos(g_camera.yaw);
}

// The finished paint, to the draw pass (main thread: it makes resources; the
// copy itself is recorded by the next draw). Asked from map() as well as from
// the overlay, so a script that opens the map sees it ready the frame the
// paint finishes rather than a frame later.
void map_hand_over() {
    if (!g_map_draw_ok) return;
    if (g_map_job.done && g_map_job.ok && !g_map_job.handed) {
        std::string err;
        g_map_job.handed = true;
        if (!g_map_draw.set_image(g_map_job.image, err)) {
            g_map_job.ok = false;
            g_map_job.error = err;
        }
        g_map_job.image.rgba.clear();
        g_map_job.image.rgba.shrink_to_fit();
    }
}

// Drawn first in the overlay, so RmlUi's chrome lands on top of it.
void map_overlay(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT w, UINT h) {
    if (!g_map_draw_ok) return;
    map_hand_over();
    float x, z, fx, fz;
    map_player(x, z, fx, fz);
    g_map_draw.set_player(x, z, fx, fz);
    g_map_draw.draw(cmd, rtv, w, h);
}

// The biome's name under the minimap. The dominant share of the blend at the
// feet, and it changes only once another leads it by kBiomeLead, so a walk
// along a border does not flicker between two. Nothing out over the sea.
struct BiomeNamer {
    std::vector<std::string> titles;
    int now = -1;
    float x = 1.0e9f, z = 1.0e9f;
    bool sea = false;

    std::string at(float px, float pz) {
        constexpr float kBiomeLead = 0.2f;
        constexpr float kSeaDepth = 1.5f;   // wading off a beach is still the beach's biome
        const engine::SeedGround& wg = g_world.ground();
        if (titles.empty())
            titles = engine::map::load_biome_titles(wg.table(), "worldgen/data/archetypes.json");
        if (std::hypot(px - x, pz - z) > 0.5f) {
            x = px;
            z = pz;
            sea = wg.height(px, pz) < wg.params().sea_level - kSeaDepth;
            int bio[4];
            float bw[4];
            const int n = worldgen::biome_mix(wg.world(), wg.params(), px, pz, bio, bw);
            std::vector<float> share(titles.size(), 0.0f);
            for (int k = 0; k < n; ++k)
                if (bio[k] >= 0 && size_t(bio[k]) < share.size()) share[size_t(bio[k])] += bw[k];
            const int best = int(std::max_element(share.begin(), share.end()) - share.begin());
            const float held = now >= 0 ? share[size_t(now)] : -1.0f;
            if (share[size_t(best)] > 0.0f && share[size_t(best)] > held + (held > 0.0f ? kBiomeLead : 0.0f)) now = best;
        }
        return sea || now < 0 ? std::string() : titles[size_t(now)];
    }
};
BiomeNamer g_biome_namer;

void setup_map_host() {
    if (!g_map_draw_ok) {
        std::string err;
        g_map_draw_ok = g_map_draw.init(g_renderer.device(), DXGI_FORMAT_R8G8B8A8_UNORM, err);
        if (!g_map_draw_ok) {
            if (FILE* ef = std::fopen("build/engine_error.txt", "a")) {
                std::fprintf(ef, "map init failed (running without it):\n%s\n", err.c_str());
                std::fclose(ef);
            }
        }
        g_map_draw.set_radius(g_world.ground().params().radius);
        ensure_explored();
        g_map_draw.set_mask(&g_explored);
    }
    g_map_draw.set_target(g_renderer.width(), g_renderer.height());
    start_map_paint();
    g_host.map_info = [] {
        map_hand_over();
        engine::ui::MapInfo m;
        // Ready only once the IMAGE is on the draw pass: a paint that is
        // done but not yet handed over would show an empty rect for a frame.
        m.ready = g_map_draw_ok && g_map_draw.has_image();
        m.extent = g_map_draw.extent();
        m.radius = g_world.ground().params().radius;
        m.width = int(g_map_draw.target_width());
        m.height = int(g_map_draw.target_height());
        map_player(m.x, m.z, m.fx, m.fz);
        m.spawn_x = g_spawn.x;
        m.spawn_z = g_spawn.z;
        ensure_explored();
        m.spans = g_map_tuning.minimap_spans_m;
        m.span = g_map_tuning.minimap_span;
        m.ping_s = g_map_tuning.ping_s;
        m.biome = g_biome_namer.at(m.x, m.z);
        return m;
    };
    g_host.map_show = [](const engine::ui::MapShow& s) {
        engine::map::MapView v;
        v.x = s.x; v.y = s.y; v.w = s.w; v.h = s.h;
        v.cx = s.cx; v.cz = s.cz; v.mpp = s.mpp;
        g_map_draw.set_view(s.on, v);
    };
    g_host.map_mini = [](const engine::ui::MapShow& s) {
        engine::map::MapView v;
        v.x = s.x; v.y = s.y; v.w = s.w; v.h = s.h;
        v.cx = s.cx; v.cz = s.cz; v.mpp = s.mpp;
        g_map_draw.set_mini(s.on, v);
    };
    g_host.map_to_screen = [](float x, float z, bool mini, float& px, float& py) {
        engine::map::world_to_screen(mini ? g_map_draw.mini() : g_map_draw.resolved(), x, z, px, py);
    };
    // The character's marks in this world (ADR-016 phase 4).
    g_host.raft = [] { return raft_view(); };
    g_host.map_marks = [] {
        std::vector<engine::ui::MapMarkView> out;
        if (!g_surv_ok) return out;
        for (const engine::player::Survival::MapMark& m : g_surv.marks(g_world.ground().field_id())) {
            engine::ui::MapMarkView v;
            v.id = m.id;
            v.site = m.site;
            v.x = m.pos[0];
            v.z = m.pos[2];
            v.label = m.label == "-" ? std::string() : m.label;   // "-" is the save's word for none
            v.kind = m.kind;
            v.mine = m.by == engine::player::Survival::MarkBy::Player;
            out.push_back(v);
        }
        return out;
    };
    g_host.map_pin = [](float x, float z) -> uint32_t {
        if (!g_surv_ok) return 0;
        const uint32_t fid = g_world.ground().field_id();
        const float p[3] = {x, g_world.ground().height(x, z), z};
        return g_surv.add_mark(fid, p, "", g_map_tuning.pin_kinds[0].kind, engine::player::Survival::MarkBy::Player, 0);
    };
    g_host.map_edit = [](uint32_t id, const std::string& label, const std::string& kind) {
        if (!g_surv_ok) return false;
        const uint32_t fid = g_world.ground().field_id();
        // A pin kind, or the icon it already has (a discovered site's).
        bool known = false;
        for (const engine::map::MapTuning::PinKind& p : g_map_tuning.pin_kinds) known = known || p.kind == kind;
        for (const engine::player::Survival::MapMark& m : g_surv.marks(fid)) known = known || (m.id == id && m.kind == kind);
        return known && g_surv.edit_player_mark(fid, id, label, kind);
    };
    g_host.map_pin_kinds = [] {
        std::vector<engine::ui::MapPinKindView> out;
        for (const engine::map::MapTuning::PinKind& p : g_map_tuning.pin_kinds) out.push_back({p.kind, p.name});
        return out;
    };
    g_host.view_point = [](float x, float z) { return view_point(x, z); };
    g_host.map_unpin = [](uint32_t id) {
        return g_surv_ok && g_surv.remove_player_mark(g_world.ground().field_id(), id);
    };
    g_host.map_to_world = [](float px, float py, float& x, float& z) {
        engine::map::screen_to_world(g_map_draw.resolved(), px, py, x, z);
    };
}

void setup_ui(HWND hwnd) {
    register_tunables();
    g_host.quit = [] { PostQuitMessage(0); };
    g_host.saves = [] { return saves_view(); };
    g_host.play = [](const engine::ui::PlayRequest& r) { return request_play(r); };
    g_host.delete_save = [](const std::string& kind, const std::string& name) { return delete_save(kind, name); };
    g_host.regenerate = [](const std::string& name) { return regenerate_world(name); };
    g_host.save_and_quit = [](bool to_menu) { return save_and_quit(to_menu); };
    g_host.join = [](const std::string& address, const std::string& character, const std::string& password) { return join_call(address, character, password); };
    g_host.joining = [] { return join_state(); };
    g_host.join_stop = [] { join_stop(); };
    g_host.join_enter = [] { join_enter(); };
    g_host.company = [] { return company_view(); };
    g_host.let_friends = [](bool on) { want_hosting(on); };
    g_host.set_paused = [](bool p) { g_paused = p; };
    g_host.play_sound = [](const std::string& id, const float* p) { return sound(id.c_str(), p); };
    g_host.paused = [] { return g_paused; };
    // A test's hand is not on the mouse, which stays the user's own.
    g_host.capture_mouse = [hwnd](bool on) { if (company_scripted()) g_captured = on; else set_capture(hwnd, on); };
    g_host.display = [hwnd] { return current_display(hwnd); };
    g_host.display_modes = [hwnd] { return display_modes(hwnd); };
    g_host.apply_display = [hwnd](const engine::ui::DisplayState& d) { apply_display(hwnd, d); };
    g_host.creatures = [] { return creature_views(); };
    g_host.people = [] { return person_views(); };
    g_host.friends = [] { return friend_views(); };
    g_host.ping = [](float x, float z) { point_out(x, z); };
    g_host.pings = [] { std::vector<engine::ui::PingView> v; v.swap(g_pings); return v; };
    // The frame profile (F2): the CPU's laps and the GPU's live windows.
    g_host.set_profile = [](bool on) {
        engine::cpu_profile().set_enabled(on);
        g_renderer.set_live_profile(on);
    };
    g_host.profile = [] {
        engine::ui::ProfileView p;
        const engine::CpuProfile& c = engine::cpu_profile();
        p.on = c.enabled();
        p.ready = c.published();
        p.vsync = g_renderer.vsync();
        p.width = int(g_renderer.width());
        p.height = int(g_renderer.height());
        p.fps = c.fps();
        p.frame_ms = c.frame_ms();
        p.frame_max_ms = c.frame_max_ms();
        for (const engine::CpuProfile::Row& r : c.rows()) {
            engine::ui::ProfileRow row;
            row.name = r.name;
            row.ms = r.ms;
            row.max_ms = r.max_ms;
            p.cpu.push_back(row);
        }
        const engine::Renderer::LiveGpu& g = g_renderer.live_gpu();
        p.gpu_ms = g.frame_ms;
        p.gpu_serial_ms = g.serial_ms;
        for (size_t i = 0; i < g.passes.size(); ++i) {
            engine::ui::ProfileRow row;
            row.name = g.passes[i].first;
            row.ms = g.passes[i].second.first;
            row.max_ms = g.passes[i].second.second;
            p.gpu.push_back(row);
        }
        return p;
    };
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
            p.day = g_clock.day();
            p.hour = g_clock.hour();
            p.equipped = g_surv.equipped() + 1;
            for (int k = 0; k < engine::player::kWearSlots; ++k)
                if (g_surv.worn(k) >= 0) {
                    p.worn[k] = g_items[g_surv.worn(k)].id;
                    p.worn_condition[k] = g_surv.condition(g_surv.worn(k), g_surv.worn_wear(k));
                }
            for (int k = 0; k < engine::player::kWearSlots; ++k) p.look[k] = g_surv.look(k);
            p.armor = g_surv.armor();
            p.weight = g_surv.worn_kg();
            p.load = g_surv.load().name;
            for (size_t k = 0; k + 1 < g_surv.tuning().loads.size(); ++k) p.load_lines.push_back(g_surv.tuning().loads[k].to_kg);
            p.poise_max = g_surv.poise_max();
            p.poise = (std::max)(0.0f, 1.0f - g_poise.worn / p.poise_max);
            p.staggered = g_poise.staggered();
            p.draw = g_archer.on ? g_archer.draw : -1.0f;
            p.breath = g_surv.breath();
            p.max_breath = g_surv.max_breath();
            p.capabilities = g_surv.capabilities();
            switch (g_surv.hand()) {
                case engine::player::ToolUse::Axe: p.hand = "axe"; break;
                case engine::player::ToolUse::Torch: p.hand = "torch"; break;
                case engine::player::ToolUse::Dig: p.hand = "dig"; break;
                case engine::player::ToolUse::Hammer: p.hand = "hammer"; break;
                case engine::player::ToolUse::Weapon: p.hand = "weapon"; break;
                case engine::player::ToolUse::Pick: p.hand = "pick"; break;
                case engine::player::ToolUse::Bow: p.hand = "bow"; break;
                default: break;
            }
            p.crouching = g_walk && g_crouch;
            p.noise_db = g_stealth.level_db();
            // With the grass in it, as a creature out across the sward sees.
            p.visibility = g_stealth.hidden_visibility();
            p.light = g_stealth.light();
            p.lux = g_stealth.lux();
            p.hurt = g_hurt;
            p.deaths = g_deaths;
            p.death_grave = g_last_death_grave;
            p.death_bed = g_last_death_bed;
            p.sleep = g_sleep.dark;
            p.sleep_day = g_sleep.day;
            p.loading = g_loading.dark;
            for (int c = 0; c < engine::kConditions; ++c) {
                const engine::Afflictions& a = g_player_afflicted.a;
                if (!a.on(c) && a.meter[c] <= 0.0f) continue;
                p.conditions.push_back({engine::condition_name(c), a.left[c] / g_items.conditions.row[c].time_s,
                                        (std::min)(1.0f, a.meter[c] / (std::max)(1e-3f, g_items.conditions.player[c]))});
            }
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
                v[size_t(i)].condition = g_surv.condition(sl.item, sl.wear);
                v[size_t(i)].strength = g_items.wear.strength(v[size_t(i)].condition);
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
                   : d.kind == engine::player::ItemKind::Tool ? "tool"
                   : d.kind == engine::player::ItemKind::Wear ? "wear" : "resource";
            if (d.kind == engine::player::ItemKind::Wear) {
                v.wear_slot = engine::player::wear_slot_name(d.wear.slot);
                v.armor = d.wear.armor;
                v.poise = d.wear.poise;
                v.takes = engine::damage_takes_words(d.wear.takes);
                v.weight = d.wear.weight_kg;
                v.noise = d.wear.noise_db;
                if (d.wear.shield.has) v.guard = d.wear.shield.guard.damage;
            }
            if (d.kind == engine::player::ItemKind::Tool) {
                v.hand_speed = g_surv.hand_speed(i);
                v.damage = d.tool.flesh();      // to a creature; to wood too, for what cuts it
                v.wood_damage = d.use == engine::player::ToolUse::Axe ? d.tool.damage : 0.0f;
                v.poise = d.tool.poise;
                if (engine::player::swings(d.use) && !d.thrown.has) v.guard = d.tool.guard.damage;
                v.types = engine::damage_mix_words(d.tool.types);
                for (int c = 0; c < engine::kConditions; ++c)
                    if (d.tool.builds[c] > 0.0f)
                        v.builds += (v.builds.empty() ? "" : ", ") + std::string(c == engine::kBurning ? "fire " : "bleeding ") + std::to_string(int(d.tool.builds[c] + 0.5f));
                v.reach = d.tool.reach_m;
            }
            v.stack = d.stack;
            v.wears = d.durability > 0.0f;
            if (v.wears) {
                const engine::player::Survival::RepairRule r = g_surv.repair_rule(i);
                if (r.item >= 0) v.mends = g_items[r.item].name;
                v.mends_at = r.station;
            }
            v.health = d.food.health;
            v.stamina = d.food.stamina;
            v.regen = d.food.regen;
            v.duration = d.food.duration_s;
            return v;
        };
        g_host.take_off = [](int part) { if (body_locked()) return; const std::string m = g_surv.take_off(part); if (!m.empty()) hud_say(m); };
        g_host.use_slot = [](int i) { use_hotbar_slot(i); };
        g_host.set_look = [](int part, const std::string& look) { return g_surv.set_look(part, look); };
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
            if (c == engine::player::CraftResult::Ok) { sound("craft", nullptr); return std::string(); }
            return g_surv.craft_why(r, c);
        };
        g_host.mends_here = [] { return g_surv_ok && g_surv.mends_here(); };
        g_host.repairs = [] {
            std::vector<engine::ui::RepairView> out;
            if (!g_surv_ok) return out;
            for (const engine::player::Survival::Repair& r : g_surv.repairs()) {
                engine::ui::RepairView v;
                v.place = r.place + 1;
                v.worn = r.place >= engine::player::Inventory::kSlots;
                v.id = g_items[r.item].id;
                v.name = g_items[r.item].name;
                v.condition = r.condition;
                v.after = r.after;
                v.cost.id = g_items[r.material].id;
                v.cost.name = g_items[r.material].name;
                v.cost.need = r.need;
                v.cost.have = r.have;
                out.push_back(v);
            }
            return out;
        };
        g_host.repair = [](int place) {
            const engine::player::CraftResult c = g_surv.repair(place - 1);
            drain_survival_messages();
            if (c == engine::player::CraftResult::Ok) { sound("craft", nullptr); return std::string(); }
            return std::string(engine::player::Survival::craft_message(c));
        };
        g_host.station = [] { return g_surv_ok && !g_surv.at_station().empty() ? g_station_name : std::string(); };
        g_host.station_id = [] { return g_surv_ok ? g_surv.at_station() : std::string(); };
        g_host.leave_station = [] { leave_station(); };
        g_host.dialogue = [] {
            engine::ui::DialogueView d;
            const engine::progress::Conversation* c = g_talk.open ? g_dialogue.find(g_talk.id) : nullptr;
            if (!c || g_talk.line >= int(c->lines.size())) return d;
            d.open = true;
            d.speaker = c->speaker;
            d.text = c->lines[size_t(g_talk.line)];
            d.line = g_talk.line + 1;
            d.lines = int(c->lines.size());
            return d;
        };
        g_host.dialogue_next = [] { talk_next(); };
        g_host.journal = [](int count) { return journal_views(count); };
        g_host.skills = [] { return skill_views(); };
        g_host.toasts = [] {
            std::vector<engine::ui::JournalView> v;
            if (!g_surv_ok) return v;
            for (const engine::player::JournalEntry& e : g_surv.journal().take_toasts())
                v.push_back(journal_view(e));
            return v;
        };
        g_host.image = [](const std::string& name, std::vector<unsigned char>& rgba, int& w, int& h) {
            // "orn.<name>": a painted ornament of the UI's own.
            if (name.compare(0, 4, "orn.") == 0) {
                std::string why;
                if (engine::ui::paint_ornament("game/data/ornaments.json", name.substr(4), rgba, w, h, why)) return true;
                std::fprintf(stderr, "ornament: %s\n", why.c_str());
                return false;
            }
            // "map.<kind>": a mark's icon, from map.json (ADR-016 phase 4).
            if (name.compare(0, 4, "map.") == 0) {
                ensure_explored();   // loads map.json
                const engine::map::MapTuning::Icon* ic = g_map_tuning.icon(name.substr(4));
                if (!ic) return false;
                engine::player::ItemDef d;
                d.icon = ic->shapes;
                // A vessel's plan is drawn far bigger than a mark.
                w = h = name.compare(4, 7, "vessel_") == 0 ? 160 : 48;
                engine::player::paint_icon(d, w, rgba);
                return true;
            }
            // "ui.bleed", "ui.burn": the conditions, a drop and a flame.
            if (name == "ui.bleed" || name == "ui.burn") {
                const bool burn = name == "ui.burn";
                engine::player::ItemDef d;
                auto poly = [&](std::vector<float> pts, float r, float g, float b) {
                    engine::player::IconShape s;
                    s.type = engine::player::IconShape::Poly;
                    s.pts = std::move(pts);
                    s.col[0] = r; s.col[1] = g; s.col[2] = b; s.col[3] = 1.0f;
                    d.icon.push_back(s);
                };
                if (burn) {
                    poly({0.52f, 0.03f, 0.70f, 0.28f, 0.76f, 0.42f, 0.84f, 0.34f, 0.90f, 0.62f, 0.80f, 0.86f, 0.60f, 0.97f, 0.38f, 0.97f,
                          0.18f, 0.85f, 0.10f, 0.62f, 0.18f, 0.40f, 0.29f, 0.52f, 0.34f, 0.28f}, 0.95f, 0.42f, 0.10f);
                    poly({0.51f, 0.38f, 0.66f, 0.62f, 0.67f, 0.80f, 0.58f, 0.93f, 0.42f, 0.93f, 0.32f, 0.80f, 0.35f, 0.62f}, 1.0f, 0.82f, 0.30f);
                } else {
                    poly({0.50f, 0.04f, 0.66f, 0.34f, 0.79f, 0.58f, 0.78f, 0.78f, 0.66f, 0.92f, 0.50f, 0.97f, 0.34f, 0.92f, 0.22f, 0.78f,
                          0.21f, 0.58f, 0.34f, 0.34f}, 0.80f, 0.10f, 0.08f);
                    poly({0.36f, 0.60f, 0.42f, 0.62f, 0.42f, 0.76f, 0.50f, 0.84f, 0.42f, 0.84f, 0.34f, 0.74f}, 1.0f, 0.62f, 0.56f);
                }
                engine::player::paint_icon(d, 64, rgba);
                w = h = 64;
                return true;
            }
            // "ui.star": a creature's quality star (ADR-017 decision 3).
            // Lato has no star glyph, so it is painted like an icon.
            if (name == "ui.star") {
                engine::player::ItemDef d;
                engine::player::IconShape st;
                st.type = engine::player::IconShape::Poly;
                for (int k = 0; k < 10; ++k) {
                    const float a = 3.14159265f * float(k) / 5.0f;
                    const float r = (k & 1) ? 0.21f : 0.48f;
                    st.pts.push_back(0.5f + r * std::sin(a));
                    st.pts.push_back(0.53f - r * std::cos(a));
                }
                const float gold[4] = {0.98f, 0.80f, 0.25f, 1.0f};
                for (int k = 0; k < 4; ++k) st.col[k] = gold[k];
                d.icon.push_back(st);
                engine::player::paint_icon(d, 32, rgba);
                w = h = 32;
                return true;
            }
            const int i = g_items.find(name);
            if (i < 0) return false;
            engine::player::paint_icon(g_items[i], 64, rgba);
            w = h = 64;
            return true;
        };
    }
    setup_map_host();
    std::string err;
    if (!g_ui.init(hwnd, g_renderer.device(), g_renderer.width(), g_renderer.height(), &g_host, err)) {
        if (FILE* ef = std::fopen("build/engine_error.txt", "w")) {
            std::fprintf(ef, "ui init failed (running without it):\n%s\n", err.c_str());
            std::fclose(ef);
        }
        return;
    }
    g_renderer.set_overlay([](ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT w, UINT h) {
        map_overlay(cmd, rtv, w, h);
        g_ui.draw(cmd, rtv, w, h);
        // The player's arrow LAST, over the marks' icons (ADR-016 phase 4).
        if (g_map_draw_ok) g_map_draw.draw_arrows(cmd, rtv);
    });
}

// --- Reloading what is DATA (ADR-015 phase 0, F12) --------------------------
// "Everything in this ADR that might change is data or Lua" is only worth
// anything if it can be changed without a restart, and a restart here is
// fifteen seconds of shader cache, world build and streaming. So one key
// re-reads game/data/*.json and game/scripts/*.lua into the running game.
//
// THREE RULES, and the whole of the difficulty is in them.
//
// 1. A TABLE THAT FAILS IS REFUSED AND THE OLD ONE STAYS. Every loader in
//    the engine clears its table before it can throw, so calling one again
//    on a bad edit would leave the game with NO items rather than the ones
//    it had. Each reload below loads into a temporary and only then copies
//    it into the global -- into it, not over it, so the object's ADDRESS
//    does not move and every `&g_items` the engine handed out stays good.
//    What moves is the INDICES.
//
// 2. ...WHICH LIVE STATE IS FULL OF. A slot holds an item index, a Mob a
//    kind index, a Placed a type index, a live particle its kind in a
//    packed word. Each is read back through the string id it used to mean
//    -- which is exactly what every one of these systems' SAVES already
//    does, because a save under an edited table is the same problem. So
//    the pieces go round through `Structures::save`/`load` rather than
//    through a second remap written for this.
//
// 3. A VALUE COPIED OUT OF A TABLE AT STARTUP GOES STALE IN SILENCE. The
//    stealth tuning, the log tuning, the drops' tuning and tint and the
//    minds' light curve are copies, not pointers. They are re-pushed
//    below; forgetting one is the fault this comment exists to prevent.
//
// What it does NOT do is archetypes.json: fourteen files read that, it
// feeds the field function itself, and reloading it is regenerating the
// world -- every chunk re-meshed, the forest and fog maps re-baked, the
// scan arrays rebuilt, the navmesh thrown away, the golden hash moved.
// That is roadmap A6 and a phase of its own.
engine::FileWatch g_watch;
bool g_watch_set = false;

// Every file of one kind under one key. A file ADDED after this is not
// watched (its key still fires if a sibling moved), which is as far as a
// startup enumeration goes; --reload-test drives the reload directly.
void watch_glob(const char* key, const char* dir, const char* pattern) {
    WIN32_FIND_DATAA fd;
    const std::string glob = std::string(dir) + "\\" + pattern;
    HANDLE h = FindFirstFileA(glob.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        g_watch.watch(key, std::string(dir) + "/" + fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

void watch_data_files() {
    if (g_watch_set) return;
    g_watch_set = true;
    // ITEMS AND RECIPES ARE ONE KEY, because they are one load: a recipe
    // table is validated against an item table (every ingredient must name
    // a real item), so recipes carried over an item reload would be a
    // table nobody has checked against the items it now refers to.
    g_watch.watch("items", "game/data/items.json");
    g_watch.watch("items", "game/data/recipes.json");
    g_watch.watch("moves", "game/data/moves.json");
    g_watch.watch("pieces", "game/data/pieces.json");
    g_watch.watch("creatures", "game/data/creatures.json");
    g_watch.watch("particles", "game/data/particles.json");
    g_watch.watch("hair", "game/data/hair.json");
    g_watch.watch("audio", "game/data/audio.json");
    // ADR-015 phase 5: what a site means and the rules of progress, one key
    // -- the script reads the table, so the two go in together.
    g_watch.watch("progression", "game/data/sites.json");
    g_watch.watch("progression", "game/scripts/progression.lua");
    g_watch.watch("progression", "game/data/dialogue.json");
    g_watch.watch("progression", "game/data/prefabs.json");
    g_watch.watch("progression", "game/data/guide.json");
    // The UI's scripts and its documents are one reload (one Lua state
    // owns the documents); the creature minds are another. The shared
    // modules under game/scripts are watched by both, since either side
    // may require one.
    watch_glob("ui", "game/scripts", "*.lua");
    watch_glob("ui", "game/ui", "*.rml");
    watch_glob("ui", "game/ui", "*.rcss");
    g_watch.watch("ui", "game/data/ornaments.json");
    watch_glob("minds", "game/scripts", "*.lua");
    watch_glob("minds", "game/scripts/creatures", "*.lua");
}

// The moves (docs/adr-030), in place of what was there if they load; and every
// move an item names must be one. The animator holds a pointer into the table.
std::string moves_unknown(const engine::MoveTable& t, const engine::player::ItemTable& items) {
    for (int i = 0; i < items.size(); ++i)
        for (const std::string& m : {items[i].tool.move, items[i].thrown.move})
            if (!m.empty() && !t.find(m)) return items[i].id + ": no move '" + m + "' in moves.json";
    for (const std::string& m : items.tuning.poise.moves)
        if (!t.find(m)) return "player.poise: no move '" + m + "' in moves.json";
    return "";
}
bool load_moves(std::string& note) {
    engine::MoveTable fresh;
    if (!fresh.load("game/data/moves.json", note)) return false;
    const std::string bad = moves_unknown(fresh, g_items);
    if (!bad.empty()) { note = bad; return false; }
    g_anim.drop_move();
    fellows_forget();
    g_moves = fresh;
    note = std::to_string(g_moves.moves.size()) + " moves";
    return true;
}

// Items and recipes together (rule 1 above). True if the pair went in.
bool reload_items(std::string& note) {
    engine::player::ItemTable fresh;
    std::string err;
    if (!fresh.load("game/data/items.json", err)) { note = err; return false; }
    if (!g_moves.moves.empty() && !moves_unknown(g_moves, fresh).empty()) { note = moves_unknown(g_moves, fresh); return false; }
    engine::player::RecipeTable fresh_r;
    if (!fresh_r.load("game/data/recipes.json", fresh, err)) { note = err; return false; }
    if (g_creatures_ok) {
        const std::string bad = creature_drops_unknown(g_creature_table, fresh);
        if (!bad.empty()) { note = bad; return false; }
    }
    if (g_build_ok) {
        const std::string bad = piece_cook_unknown(g_pieces, fresh);
        if (!bad.empty()) { note = bad; return false; }
    }
    // Past here nothing can fail, which is what makes the swap atomic.
    const engine::player::ItemTable previous = g_items;
    g_items = fresh;
    g_recipes = fresh_r;
    fellows_forget();
    build_held_models();   // ADR-025: a tool's look is its row's
    build_garments();
    if (!g_surv_ok) {
        // It was never up (a broken table at startup): a fresh game rather
        // than a remap, since there is no live state to carry.
        g_surv.init(&g_items);
        g_surv.set_clock(&g_clock);
        g_clock.set_day_length(g_items.day_length_s);
        g_surv.set_recipes(&g_recipes);
        new_game(14.0f);
    } else {
        g_surv.remap_items(previous);           // rule 2: the bag, by id
        g_surv.set_recipes(&g_recipes);         // resizes known_ and re-derives it
        g_clock.set_day_length(g_items.day_length_s);
    }
    // Skills ride with the items (a tool names its skills): read again,
    // into the table in place, the character's levels read back by id. A
    // skills.json that will not load, or that a tool names wrongly, keeps
    // the old table.
    {
        engine::player::SkillTable fresh_s;
        std::string serr;
        if (fresh_s.load("game/data/skills.json", serr) && skills_unknown(fresh_s, g_items).empty()) {
            const engine::player::SkillTable prev_s = g_skills;
            const bool had = g_skills_ok;
            g_skills = fresh_s;
            g_skills_ok = true;
            if (had) {
                g_surv.skills().retable(&g_skills, prev_s);
            } else {
                g_surv.set_skill_table(&g_skills);
            }
        }
    }
    // Rule 3: every value copied out of the table at startup.
    g_stealth.set_tuning(stealth_tuning(g_items.stealth));
    g_felling.set_tuning(g_items.logs);
    g_world.drops().set_tuning(g_items.drops);
    set_drop_tints();
    push_buoyancy();
    if (g_minds_ok) g_minds.light() = g_items.stealth.light;
    g_surv_ok = g_recipes_ok = true;
    g_sim.items = &g_items;
    g_sim.recipes = &g_recipes;
    char b[96];
    std::snprintf(b, sizeof b, "%d items, %d recipes", g_items.size(), g_recipes.size());
    note = b;
    return true;
}

bool reload_pieces(std::string& note) {
    engine::build::PieceTable fresh;
    std::string err;
    if (!fresh.load("game/data/pieces.json", err)) { note = err; return false; }
    if (g_surv_ok) {
        const std::string bad = piece_cook_unknown(fresh, g_items);
        if (!bad.empty()) { note = bad; return false; }
    }
    const uint64_t fid = g_world.ground().field_id();
    // THE PLACED PIECES GO ROUND THROUGH THE SAVE PATH (rule 2): it already
    // writes a piece by its type's ID and drops on load what the table no
    // longer has. Saved and cleared with the OLD table in place -- `clear`
    // works out each piece's world box to say what changed, and a type
    // index read against the new table would be the wrong box or none.
    const char* tmp = "build/reload_pieces.tmp";
    const bool had = g_build_ok && !g_structures.pieces().empty();
    if (had) {
        std::string se;
        if (!g_structures.save(tmp, fid, se)) { note = se; return false; }
        g_structures.clear();
    }
    const engine::build::PieceTable previous = g_pieces;
    const char* rtmp = "build/reload_rafts.tmp";
    bool rafts_saved = false;
    {
        std::string re;
        rafts_saved = g_rafts.ready() && g_rafts.save(rtmp, fid, re);
    }
    g_pieces = fresh;
    std::string missing_scan, rerr;
    if (!g_renderer.reload_builds(&g_pieces, missing_scan, rerr)) {
        // Put the old table back, so a bad edit costs the building layer
        // nothing. If even that fails the layer goes off and says so.
        g_pieces = previous;
        std::string back, ms;
        g_build_ok = g_renderer.reload_builds(&g_pieces, ms, back);
        note = rerr + (g_build_ok ? "" : " -- and the old table did not come back: no building");
    } else {
        note = missing_scan.empty()
                   ? std::string()
                   : "the scan " + missing_scan + " is new; a restart is needed to load it";
        g_build_ok = true;
    }
    g_structures.init(&g_pieces, &g_physics);
    g_placement.init(&g_pieces, &g_structures);
    // The rafts go round a save too, their types by id (the indices moved):
    // written before the table was swapped, read back after.
    {
        std::string re;
        rafts_setup();
        if (rafts_saved) g_rafts.load(rtmp, fid, re);
        std::remove(rtmp);
    }
    if (had) {
        std::string le;
        bool mismatch = false;
        g_structures.load(tmp, fid, le, mismatch);
        std::remove(tmp);
    }
    build_world_changed();   // the navmesh, the near field and the GI tree
    if (!g_build_ok) return false;
    char b[240];
    std::snprintf(b, sizeof b, "%d piece types, %zu placed%s%s", g_pieces.size(),
                  g_structures.pieces().size(), note.empty() ? "" : " -- ", note.c_str());
    note = b;
    return true;
}

bool reload_creatures(std::string& note) {
    engine::mobs::CreatureTable fresh;
    std::string err;
    if (!fresh.load("game/data/creatures.json", g_world.ground().table(), err)) { note = err; return false; }
    if (g_surv_ok) {
        const std::string bad = creature_drops_unknown(fresh, g_items);
        if (!bad.empty()) { note = bad; return false; }
    }
    const engine::mobs::CreatureTable previous = g_creature_table;
    g_creature_table = fresh;
    g_creatures.set_table(&g_creature_table);
    if (g_creatures_ok) g_creatures.remap_kinds(previous);   // rule 2
    g_mob_anim.clear();
    build_creature_models();   // kind indices moved: every animator starts again
    g_loco.set(&g_creature_table, g_nav_ok ? &g_nav : nullptr, &g_physics,
               g_world.ground().table().sea_level);
    g_creatures_ok = true;
    // The minds go with the table: their scripts are kept by kind index,
    // and Minds::init is already shutdown-then-init. Per-creature SESSION
    // state (the tick phase, whether on_wake has run) goes; the behaviour's
    // own state and mark live on the Mob and come through.
    std::string merr;
    g_minds.set_sea(g_world.ground().table().sea_level);
    g_minds_ok = g_minds.init(&g_creature_table, &g_creatures, &g_loco, g_nav_ok ? &g_nav : nullptr,
                              &g_combat, merr);
    if (g_minds_ok && g_surv_ok) g_minds.light() = g_items.stealth.light;
    g_loco.skip_wander.assign(g_creature_table.kinds.size(), false);
    for (size_t k = 0; k < g_creature_table.kinds.size(); ++k)
        g_loco.skip_wander[k] = g_minds.scripted(int(k));
    char b[200];
    std::snprintf(b, sizeof b, "%zu kinds, %zu rules, %zu live%s", g_creature_table.kinds.size(),
                  g_creature_table.spawns.size(), g_creatures.live().size(),
                  g_minds_ok ? "" : " (scripts failed)");
    note = b;
    if (!g_minds_ok) note += ": " + merr;
    return g_minds_ok;
}

bool reload_particle_table(std::string& note) {
    std::string err;
    // The pool is thrown away with everything in flight, which costs
    // nothing: a particle is a moment and not a thing. The smoke field is
    // the one piece of CPU state that holds a kind index, so it forgets
    // which kind it was and configures itself again on its next tick.
    const bool ok = g_renderer.reload_particles(err);
    g_smoke_field.forget();
    if (!ok) { note = err; return false; }
    char b[96];
    std::snprintf(b, sizeof b, "%zu kinds, pool %u",
                  g_renderer.particles().table().kinds.size(), g_renderer.particles().pool_size());
    note = b;
    return true;
}

// The sound events (docs/adr-020-audio.md). Phase 0's rule: into a
// temporary, the old one stays if it will not load -- and the mixer is
// rebuilt on the new one before it replaces the old, so a file that will
// not decode is refused too. The stealth spikes are copied out of it, so
// they are re-pushed (rule 3).
engine::audio::AudioTable g_audio_table_next;
bool reload_audio(std::string& note) {
    engine::audio::AudioTable fresh;
    std::string err;
    if (!load_audio_table(fresh, err)) { note = err; return false; }
    g_audio_table_next = fresh;
    if (g_audio.running() && !g_audio.set_table(&g_audio_table_next, err)) { note = err; return false; }
    g_audio_table = g_audio_table_next;   // into it, not over it: the address the mixer holds stays good
    if (g_audio.running()) g_audio.set_table(&g_audio_table, err);
    g_audio_table_ok = true;
    sound_posts_reset();
    if (g_surv_ok) g_stealth.set_tuning(stealth_tuning(g_items.stealth));
    note = std::to_string(g_audio_table.size()) + " sound events";
    return true;
}

// One press. `lines` gets a line per key attempted; the return is how many
// failed, so the caller can say so in one HUD line and the test can assert.
int reload_data(std::vector<std::string>& lines) {
    if (not_in_company("Reading the tables again")) { lines.push_back("not with somebody else in the world"); return 0; }
    watch_data_files();
    const std::vector<std::string> keys = g_watch.moved_keys();
    if (keys.empty()) {
        lines.push_back("nothing changed on disk");
        return 0;
    }
    g_link.settle();        // what is asked goes by places in the old tables
    copy_close();           // ... and so does all it was told: it is told again, by the new
    int bad = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
        const std::string& key = keys[i];
        std::string note;
        bool ok = false;
        if (key == "items") ok = reload_items(note);
        else if (key == "moves") ok = load_moves(note);
        else if (key == "pieces") ok = reload_pieces(note);
        else if (key == "creatures") ok = reload_creatures(note);
        else if (key == "particles") ok = reload_particle_table(note);
        else if (key == "hair") {
            ok = g_renderer.reload_hair(note);
            if (ok) { grow_kind_grooms(); note = g_renderer.hair_note(); }
        }
        else if (key == "audio") ok = reload_audio(note);
        else if (key == "progression") {
            // Phase 0's rule: what will not load is refused and the old one
            // stays. The table into a temporary, and the script tried in a
            // state of its own, before either touches what is running. The
            // WORLD STATE is not reloaded: it is the world's, not a table.
            engine::progress::SiteMeanings trial_m;
            engine::progress::DialogueTable trial_d;
            std::string merr;
            if (!load_site_meanings(trial_m, merr)) { ok = false; note = merr; }
            else if (!load_dialogue(trial_d, merr)) { ok = false; note = merr; }
            else if (g_build_ok && !engine::build::PrefabTable().load("game/data/prefabs.json", g_pieces, merr)) {
                ok = false;
                note = merr;
            }
            else {
                engine::progress::Progression trial_p;
                std::string perr;
                if (!trial_p.init("game/scripts/progression.lua", &trial_m, &g_site_info, &g_world_state,
                                  progression_verbs(), perr)) {
                    ok = false;
                    note = perr;
                } else {
                    trial_p.shutdown();
                    g_site_meanings = trial_m;   // into it, not over it: the address stays
                    g_sites_ok = true;
                    g_dialogue = trial_d;
                    g_dialogue_ok = true;
                    g_prefabs_ok = g_build_ok && g_prefabs.load("game/data/prefabs.json", g_pieces, g_prefabs_err);
                    // The guide's table refers to conversations: after them.
                    {
                        engine::guide::GuideTable gt;
                        std::string gerr;
                        if (gt.load("game/data/guide.json", &g_dialogue, gerr)) {
                            g_guide_table = gt;
                            g_guide_ok = true;
                        } else {
                            note += "; " + gerr;
                        }
                    }
                    g_progress.set_dialogue(&g_dialogue);
                    g_progress_ok = g_progress.init("game/scripts/progression.lua", &g_site_meanings, &g_site_info,
                                                    &g_world_state, progression_verbs(), perr);
                    ok = g_progress_ok;
                    note = ok ? std::to_string(g_site_meanings.size()) + " site kinds, progression.lua" : perr;
                }
            }
        }
        else if (key == "ui") {
            // THE GPU FIRST. Ui::shutdown frees the overlay's own pipeline
            // and descriptor heap, and a frame in flight may still be
            // drawing with them -- the particle and piece reloads each
            // wait inside the renderer, and an edit to a .lua on its own
            // reaches none of them.
            if (g_ui.ready()) {
                g_renderer.flush();
                ok = g_ui.reload(note);
            } else { ok = true; note = "no ui"; }
        } else if (key == "minds") {
            // The scripts alone: the table is the one it already has.
            std::string merr;
            if (!g_creatures_ok) { ok = true; note = "no creature table"; }
            else {
                g_minds.set_sea(g_world.ground().table().sea_level);
                g_minds_ok = g_minds.init(&g_creature_table, &g_creatures, &g_loco,
                                          g_nav_ok ? &g_nav : nullptr, &g_combat, merr);
                if (g_minds_ok && g_surv_ok) g_minds.light() = g_items.stealth.light;
                ok = g_minds_ok;
                note = ok ? "creature scripts" : merr;
            }
        } else
            continue;
        // ACCEPTED EITHER WAY: a file that will not load is reported ONCE
        // and not again on every press until it is edited again.
        g_watch.accept(key);
        if (!ok) ++bad;
        lines.push_back(std::string(ok ? "" : "FAILED ") + key + ": " + note);
    }
    return bad;
}

#include "engine/test_helpers.inl"

// ZEUS' BOLT, as the game makes it (server/deeds.h).
Breach breach_strike(float x, float z, float diam, float depth, bool sync, bool bolt = true, bool trees = true) {
    return g_deeds.strike(x, z, diam, depth, sync, bolt, trees);
}

// --- ADR-015 phase 5: the sites as the script sees them, sites.json, and
// progression.lua with its verbs. After the world, the items and the
// creatures; F12 calls it again when sites.json or the script moves.
// dialogue.json (ADR-022), checked against the items and the creatures.
bool load_dialogue(engine::progress::DialogueTable& into, std::string& err) {
    std::vector<std::string> kinds;
    for (const engine::mobs::CreatureKind& k : g_creature_table.kinds) kinds.push_back(k.id);
    return into.load("game/data/dialogue.json", g_surv_ok ? &g_items : nullptr, g_creatures_ok ? &kinds : nullptr,
                     err);
}

bool load_site_meanings(engine::progress::SiteMeanings& into, std::string& err) {
    const worldgen::SiteTable& st = g_world.ground().table().sites;
    std::vector<std::string> names;
    for (const worldgen::SiteKind& k : st.kinds) names.push_back(k.name);
    return into.load("game/data/sites.json", names, g_surv_ok ? &g_items : nullptr, err);
}

bool rocks_nearest(const std::string& kind, const float from[3], int n, float max_m,
                   std::vector<engine::progress::Verbs::RockSpot>& out, std::string& why) {
    return g_deeds.rocks_nearest(kind, from, n, max_m, out, why);
}

// Where a player is, for the story: the local one's camera when they are flying.
bool where_is(int who, float out[3]) {
    const engine::player::Player* p = player_of(who);
    if (!p || (p != &g_me && !p->on_foot)) return false;
    if (g_story.with(who) && !g_story.in(who)) return false;
    if (p == &g_me) player_at(out);
    else for (int k = 0; k < 3; ++k) out[k] = p->feet[k];
    return true;
}
engine::player::Survival* bag_of(int who) {
    engine::player::Player* p = g_surv_ok ? player_of(who) : nullptr;
    return p ? &p->surv : nullptr;
}

// Of somebody at another machine each of these asks g_story, which tells them what is done to
// them; there the same verbs do it to them (company.inl).
engine::progress::Verbs progression_verbs() {
    engine::progress::Verbs v;
    g_deeds.verbs(v);
    v.players_within = [](const float pos[3], float r) {
        std::vector<int> out;
        for (const engine::player::Player* p : g_players) {
            float at[3];
            if (!where_is(p->id, at)) continue;
            const float dx = at[0] - pos[0], dy = at[1] - pos[1], dz = at[2] - pos[2];
            if (dx * dx + dy * dy + dz * dz <= r * r) out.push_back(p->id);
        }
        return out;
    };
    v.player_pos = [](int who, float out[3]) { return where_is(who, out); };
    // THROUGH Survival::give, the one place a player comes to have held a
    // thing -- so a Gift is held, and teaches whatever it unlocks. What does
    // not fit is set down at their feet rather than lost.
    v.give = [](int who, const std::string& item, int count, std::string& why) {
        if (!g_surv_ok) { why = "no item table"; return -1; }
        engine::player::Survival* S = bag_of(who);
        if (!S) { why = "no such player"; return -1; }
        const int it = g_items.find(item);
        if (it < 0) { why = "items.json does not list '" + item + "'"; return -1; }
        if (count <= 0) return 0;
        if (g_story.with(who)) return g_story.give(who, it, count);
        if (g_guest) return count - pocket(*player_of(who), {{it, count, 0.0f}});
        const int left = S->give(it, count);
        float at[3];
        if (left > 0 && where_is(who, at)) {
            g_world.drops().add(item, left, at, g_clock.seconds());
        }
        return count - left;
    };
    // On the CHARACTER, keyed by this world (decision 10's fourth row).
    v.mark = [](int who, const float pos[3], const std::string& label, const std::string& kind, uint32_t site,
                bool own) {
        if (g_story.with(who)) { g_story.mark(who, pos, label, kind, site, own); return; }
        engine::player::Survival* S = bag_of(who);
        if (!S) return;
        const uint32_t fid = g_world.ground().field_id();
        // A site already on the map is not marked twice -- a second clue
        // for one place, or discovery after a tablet named it.
        if (site != 0 && S->site_marked(fid, site)) return;
        S->add_mark(fid, pos, label, kind,
                        own ? engine::player::Survival::MarkBy::Player : engine::player::Survival::MarkBy::Script, site);
        S->journal().add(g_clock.seconds(), engine::player::JournalCat::Discovery,
                             "Marked on your map: " + label, std::string(), true);
    };
    v.marked_site = [](int who, uint32_t site) {
        if (g_story.with(who)) return g_story.marked(who, site);
        const engine::player::Survival* S = bag_of(who);
        return S && S->site_marked(g_world.ground().field_id(), site);
    };
    v.say = [](int who, const std::string& text) { if (engine::player::Player* p = player_of(who)) tell(*p, text); };
    v.journal = [](int who, const std::string& text) {
        if (g_story.with(who)) { g_story.journal(who, text); return; }
        engine::player::Survival* S = bag_of(who);
        if (S) S->journal().add(g_clock.seconds(), engine::player::JournalCat::Milestone, text, std::string(),
                             true);
    };
    // ADR-022: what this character keeps about THIS world.
    v.player_wrote = [](int who, const std::string& key) { if (g_story.with(who)) g_story.noted(who, key); };
    v.after = [] { g_story.flush(); };
    v.player_state = [](int who) -> engine::progress::WorldState* {
        if (g_story.with(who)) return g_story.notes(who);
        engine::player::Survival* S = bag_of(who);
        if (!S) return nullptr;
        return &S->player_state(g_world.ground().field_id());
    };
    v.held = [](int who, const std::string& item) { if (g_story.with(who)) return g_story.held(who, g_items.find(item)); const engine::player::Survival* S = bag_of(who); return S && S->held(item); };
    v.dialogue_start = [](int who, const std::string& id, uint32_t creature, const float at[3], std::string& why) {
        if (!g_story.with(who)) return talk_start(who, id, creature, at, why);
        if (!g_dialogue_ok || !g_dialogue.find(id)) { why = "dialogue.json has no conversation '" + id + "'"; return false; }
        const engine::mobs::Mob* m = creature && g_creatures_ok ? g_creatures.find_live(creature) : nullptr;
        return g_story.talk(who, id, creature, m ? m->pos : at);
    };
    v.guide_visit = [](int who, const std::string& id, std::string& why) {
        // Each is visited by an eagle of their own, which nobody else sees.
        if (g_story.with(who)) {
            if (!g_guide_table.find(id)) { why = "guide.json has no visit '" + id + "'"; return false; }
            if (g_story.visit(who, id)) return true;
            why = "the visit '" + id + "' is already asked for";
            return false;
        }
        if (who != g_me.id) { why = "no such player here"; return false; }
        if (!g_guide_ok) { why = "guide.json did not load: " + g_guide_table_err; return false; }
        return g_guide.visit(who, id, why);
    };
    v.carries = [](int who, const std::string& item) {
        if (g_story.with(who)) return g_story.carries(who, g_items.find(item));
        const engine::player::Survival* S = bag_of(who);
        const int i = S ? g_items.find(item) : -1;
        return i >= 0 ? S->inventory().count_of(i) : 0;
    };
    v.take = [](int who, const std::string& item, int count) {
        engine::player::Survival* S = bag_of(who);
        const int i = S ? g_items.find(item) : -1;
        if (i < 0 || count <= 0) return 0;
        if (g_story.with(who)) return g_story.take(who, i, count);
        const int n = (std::min)(count, S->inventory().count_of(i));
        if (n > 0) S->inventory().remove(i, n);
        return n;
    };
    v.explored = [](int who, const float pos[3]) {
        if (g_story.with(who)) return g_story.explored(who, pos);
        return who == g_me.id && g_explored.size() > 0 && g_explored.at(pos[0], pos[2]) > 0.05f;
    };
    return v;
}

void hear_gives(engine::player::Player& p) {
    const int who = p.id;
    p.surv.set_on_given([who](int item, int count) {
        if (g_guest) { story_got(item, count); return; }
        if (g_progress_ok && item >= 0 && item < int(g_items.size()))
            g_progress.item_received(g_items[item].id, count, who);
    });
}
// Somebody comes into this world, and goes. `p` is the caller's, and stays where
// it is until leave_world.
void join_world(engine::player::Player& p) {
    p.surv.init(&g_items);
    p.surv.set_clock(&g_clock);
    p.surv.set_recipes(&g_recipes);
    if (g_skills_ok) p.surv.set_skill_table(&g_skills);
    p.stealth.set_tuning(g_stealth.tuning());
    hear_gives(p);
    g_players.push_back(&p);
}
void leave_world(engine::player::Player& p) {
    g_link.settle();
    clear_player_afflictions(p);
    g_company.drop(p);
}

#include "engine/server/friends.inl"
#include "engine/server/company.inl"
#include "engine/server/join_test.inl"
#include "engine/server/server_test.inl"

void init_progression() {
    // Anything that enters the bag -- found, made, a Gift, a drop -- is an
    // event, which is how a CLUE item reveals (ADR-016 decision 3).
    if (g_surv_ok) hear_gives(g_me);
    g_site_info = sv::sites_of(g_world, g_spawn.x, g_spawn.z);
    g_site_err.clear();
    g_sites_ok = load_site_meanings(g_site_meanings, g_site_err);
    g_dialogue_err.clear();
    g_dialogue_ok = load_dialogue(g_dialogue, g_dialogue_err);
    g_prefabs_err.clear();
    g_prefabs_ok = g_build_ok && g_prefabs.load("game/data/prefabs.json", g_pieces, g_prefabs_err);
    g_guide_table_err.clear();
    g_guide_ok = g_guide_table.load("game/data/guide.json", g_dialogue_ok ? &g_dialogue : nullptr, g_guide_table_err);
    g_guide.set_table(g_guide_ok ? &g_guide_table : nullptr);
    if (!g_build_ok) g_prefabs_err = "pieces.json did not load";
    g_progress.set_dialogue(g_dialogue_ok ? &g_dialogue : nullptr);
    g_progress_err.clear();
    g_progress_ok = g_progress.init("game/scripts/progression.lua", g_sites_ok ? &g_site_meanings : nullptr,
                                    &g_site_info, &g_world_state, progression_verbs(), g_progress_err);
    sv::Story::World sw;
    sw.script = &g_progress;
    sw.meanings = &g_site_meanings;
    sw.sites = &g_site_info;
    sw.words = &g_dialogue;
    sw.items = &g_items;
    sw.creatures = &g_creatures;
    sw.kinds = &g_creature_table;
    g_story.init(sw);
    static bool booked = false;
    if (!booked) {                               // a world that has not been saved yet
        std::string err;
        bool mis = false;
        booked = g_story.load("", g_world.ground().field_id(), any_number(), err, mis);
    }
    if (FILE* sf = std::fopen("build/startup.txt", "a")) {
        int interactive = 0;
        for (const engine::progress::SiteMeaning& m : g_site_meanings.rows())
            interactive += m.verb != engine::progress::SiteVerb::None ? 1 : 0;
        std::fprintf(sf, "           sites: %zu placed; sites.json %s (%zu kinds mean something, %d interact)\n",
                     g_site_info.size(), g_sites_ok ? "loaded" : g_site_err.c_str(), g_site_meanings.size(),
                     interactive);
        // ADR-022: where the hermit lives, and a --cam in front of his door
        // (the hut is put up the first time someone comes near ON FOOT, so
        // F10 to walk once there).
        for (const engine::progress::SiteInfo& si : g_site_info) {
            if (si.kind_name != "hermit_hut") continue;
            const float r = float(si.id % 4u) * 1.5707963f;   // progression.lua's yaw
            const float fx = -std::sin(r), fz = -std::cos(r);
            const float cx = si.x + fx * 14.0f, cz = si.z + fz * 14.0f;
            std::fprintf(sf, "     hermit's hut: (%.0f, %.1f, %.0f), %.2f km from the spawn  --cam %.0f %.1f %.0f %.3f 0.05\n",
                         si.x, si.y, si.z, std::hypot(si.x - g_spawn.x, si.z - g_spawn.z) / 1000.0f, cx,
                         g_world.ground().height(cx, cz) + 1.7f, cz, std::atan2(-fx, -fz));
        }
        std::fprintf(sf, "           guide: %s\n",
                     g_guide_ok ? (std::to_string(g_guide_table.size()) + " visits in game/data/guide.json").c_str()
                                : g_guide_table_err.c_str());
        std::fprintf(sf, "         prefabs: %s\n",
                     g_prefabs_ok ? (std::to_string(g_prefabs.size()) + " in game/data/prefabs.json").c_str()
                                  : g_prefabs_err.c_str());
        std::fprintf(sf, "        dialogue: %s\n",
                     g_dialogue_ok ? (std::to_string(g_dialogue.size()) + " conversations, " +
                                      std::to_string(g_dialogue.npc_count()) + " npcs").c_str()
                                   : g_dialogue_err.c_str());
        std::fprintf(sf, "     progression: %s; saves go to %s and %s\n",
                     g_progress_ok ? "game/scripts/progression.lua loaded" : g_progress_err.c_str(),
                     engine::saves::world_dir(world_name()).c_str(),
                     engine::saves::character_path(g_char_name).c_str());
        std::fclose(sf);
    }
}

// A crater worked out on a worker lands on the frame it is ready; whatever
// lives outside the renderer is told then. Every frame, beside the dig.
void breach_frame() { g_deeds.run_digs(); }

#include "engine/world/crater_test.inl"
#include "engine/nav/nav_report.inl"
#include "engine/mobs/satyr_test.inl"
#include "engine/player/throw_test.inl"
#include "engine/player/commit_test.inl"
#include "engine/player/dodge_test.inl"

#include "engine/player/players_test.inl"

#include "engine/player/block_test.inl"
#include "engine/player/bow_test.inl"
#include "engine/player/poise_test.inl"
#include "engine/character/move_sheet.inl"
#include "engine/mobs/combat_test.inl"
#include "engine/mobs/wildlife_test.inl"
#include "engine/mobs/move_test.inl"
#include "engine/progress/progress_test.inl"
#include "engine/save/session_test.inl"
#include "engine/reload_test.inl"
#include "engine/particles/smoke_test.inl"
#include "engine/mobs/mob_test.inl"
#include "engine/player/skills_test.inl"
#include "engine/audio/audio_test.inl"
#include "engine/player/craft_test.inl"
#include "engine/guide/guide_test.inl"
#include "engine/progress/smith_test.inl"
#include "engine/progress/boss_test.inl"
#include "engine/map/map_test.inl"
#include "engine/server/request_test.inl"
#include "engine/server/copy_test.inl"

#include "engine/server/people_test.inl"
#include "engine/foliage/bush_test.inl"
#include "engine/player/survival_test.inl"

}  // namespace

#include "engine/render/sea_report.inl"

// The tests that were written in WinMain (test_list.h).
namespace {
#include "engine/render/shot.inl"
#include "engine/field/field_reports.inl"
#include "engine/world/dig_test.inl"
#include "engine/physics/overhang_test.inl"
#include "engine/render/leak_test.inl"
#include "engine/render/lights_report.inl"
#include "engine/build/build_stress.inl"
#include "engine/build/build_test.inl"
#include "engine/trees/fell_test.inl"
#include "engine/player/tab_test.inl"
#include "engine/render/dig_water_test.inl"
#include "engine/physics/swim_test.inl"
#include "engine/build/ship_test.inl"
#include "engine/build/raft_test.inl"
#include "engine/player/dive_test.inl"
#include "engine/render/wake_test.inl"
#include "engine/physics/float_test.inl"
#include "engine/character/pose_sheet.inl"
#include "engine/player/walk_report.inl"
#include "engine/streaming/flight_report.inl"
}  // namespace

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
            engine::SeedGround::diag_no_overhang = true;
        }
        // --seed <n>: which world. 0, the default, is the one every measured
        // view in CLAUDE.md was taken on; the world viewer passes others.
        {
            const size_t sd = cl.find("--seed ");
            if (sd != std::string::npos) {
                engine::SeedGround::world_seed = std::strtoull(cl.c_str() + sd + 7, nullptr, 10);
                g_session.seed_given = true;
            }
        }
        // The session (the main menu): --enter goes straight into the named
        // world (made from --seed with --new-world), --menu opens on the
        // menu whatever else is given, --no-menu starts as before the menu
        // existed, --autosave <minutes> (0 never). --character and the
        // flags below are carried through a relaunch.
        {
            g_session.want_enter = cl.find("--enter") != std::string::npos;
            g_session.new_world = cl.find("--new-world") != std::string::npos;
            g_session.no_menu = cl.find("--no-menu") != std::string::npos;
            const size_t as = cl.find("--autosave ");
            if (as != std::string::npos) g_session.autosave_s = std::strtod(cl.c_str() + as + 11, nullptr) * 60.0;
            const size_t chb = cl.find("--character ");
            if (chb != std::string::npos) {
                std::string b = cl.substr(chb + 12);
                g_session.body = b.substr(0, b.find(' '));
            }
            // --saves-root <dir>: saves somewhere other than build/saves (a
            // still of the menu over a test's saves; a second set to play with).
            const size_t sr = cl.find("--saves-root ");
            if (sr != std::string::npos) {
                std::string d = cl.substr(sr + 13);
                d = d.substr(0, d.find(' '));
                if (!d.empty()) {
                    engine::saves::set_root(d);
                    g_session.keep_flags += std::string(g_session.keep_flags.empty() ? "" : " ") + "--saves-root " + d;
                }
            }
            want_copy(cl.find("--draw-mirror") != std::string::npos);
            // --friends <n>: people nobody plays, beside the player (friends.inl).
            const size_t fr = cl.find("--friends ");
            if (fr != std::string::npos) {
                g_friends_want = std::atoi(cl.c_str() + fr + 10);
                g_session.keep_flags += std::string(g_session.keep_flags.empty() ? "" : " ") + "--friends " + std::to_string(g_friends_want);
            }
            for (const char* f : {"--free-build", "--debuglayer", "--map-reveal", "--draw-mirror"})
                if (cl.find(f) != std::string::npos) g_session.keep_flags += std::string(g_session.keep_flags.empty() ? "" : " ") + f;
            // --net-rough <ms> <loss %>: what is asked of the host goes there and
            // back in bytes, that slowly, that many of them lost (link.h).
            const size_t nr = cl.find("--net-rough ");
            if (nr != std::string::npos) {
                char* rest = nullptr;
                const double ms = std::strtod(cl.c_str() + nr + 12, &rest), lost = std::strtod(rest, nullptr);
                // Between two machines it is the socket that is made bad, and one end does it for both.
                if (cl.find("--join ") != std::string::npos || cl.find("--host") != std::string::npos) sv::Transport::rough(float(ms) * 0.001f, float(lost) * 0.01f);
                else g_link.rough(float(ms) * 0.001f, float(lost) * 0.01f);
                char again[64];
                std::snprintf(again, sizeof again, "%s--net-rough %g %g", g_session.keep_flags.empty() ? "" : " ", ms, lost);
                g_session.keep_flags += again;
            }
        }
        // --char-name <name> / --world-name <name> (ADR-015 decision 10):
        // which character F6/F9 write and read, and which world folder. The
        // world defaults to one per seed ("seed0"), the character to "player".
        {
            auto word_after = [&](const char* flag) {
                const size_t at = cl.find(flag);
                if (at == std::string::npos) return std::string();
                std::string v = cl.substr(at + std::strlen(flag));
                return v.substr(0, v.find(' '));
            };
            g_script = word_after("--script ");
            g_script_dir = word_after("--script-dir ");
            g_script_only = word_after("--script-only ");
            const std::string cn = word_after("--char-name ");
            if (!cn.empty()) g_char_name = engine::saves::clean_name(cn);
            // A guest, or a host (company.inl).
            const size_t jn = cl.find("--join ");
            if (jn != std::string::npos) {
                g_guest = true;
                g_join_at = word_after("--join ");
                g_join_as = word_after("--join-as ");
                g_guest_named = !cn.empty();
                g_session.want_enter = false;
                g_session.no_menu = true;
            }
            const size_t hs = cl.find("--host");
            if (hs != std::string::npos && !g_guest) {
                g_host_want = true;
                g_host_at = word_after("--host ");
                if (!g_host_at.empty() && !std::isdigit(uint8_t(g_host_at[0]))) g_host_at.clear();
            }
            // Why the last game ended, from the one that started this.
            g_session.message = from_flag(word_after("--menu-says "));
            const std::string wn = word_after("--world-name ");
            if (!wn.empty()) g_world_name = engine::saves::clean_name(wn);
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
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));   // until the first frame is presented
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
    // --bush-test: the undergrowth's placement, and a bush broken through the swing.
    const bool bush_mode = hl.find("--bush-test") != std::string::npos;
    // --dive-test (ADR-015 phase 7): the tin bed nearest the spawn, dived to
    // with and without the Gift, through the real physics.
    const bool dive_mode = hl.find("--dive-test") != std::string::npos;
    // --float-test (ADR-026 phase 0): what floats and what sinks, dropped
    // into deep water near the spawn through the real physics and drops.
    const bool float_mode = hl.find("--float-test") != std::string::npos;
    // --wake-test (ADR-026 phase 1): a pressure patch driven across calm deep
    // water, the wake read back and measured against Kelvin.
    const bool wake_mode = hl.find("--wake-test") != std::string::npos;
    // --raft-test (docs/adr-023-raft.md): the raft from its recipe to a
    // strait crossed, through the window's own build and E paths.
    const bool raft_mode = hl.find("--raft-test") != std::string::npos;
    // --ship-test: the holkas, a planked ship on the same vessel layer.
    const bool ship_mode = hl.find("--ship-test") != std::string::npos;
    const bool craft_mode = hl.find("--craft-test") != std::string::npos;
    const bool skills_mode = hl.find("--skills-test") != std::string::npos;
    const bool audio_mode = hl.find("--audio-test") != std::string::npos;
    const bool build_mode = hl.find("--build-test") != std::string::npos;
    // --build-stress [n]: a BIG build -- rooms by the hundred -- for what
    // the surface cache's bake costs when a player has built something
    // nobody designed a test around. The cost that matters is ONE BATCH
    // and the BVH rebuild beside it, so the mode places the pieces, lets
    // the queue drain, then times a full retrace against an idle frame.
    const bool stress_mode = hl.find("--build-stress") != std::string::npos;
    int stress_n = 4000;
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t sp = cl.find("--build-stress ");
        if (sp != std::string::npos) {
            const int v = std::atoi(cl.c_str() + sp + 15);
            if (v > 0) stress_n = v;
        }
    }
    const bool mob_mode = hl.find("--mob-test") != std::string::npos;
    const bool nav_mode = hl.find("--nav-report") != std::string::npos;
    const bool move_mode = hl.find("--move-test") != std::string::npos;
    const bool satyr_mode = hl.find("--satyr-test") != std::string::npos;
    const bool combat_mode = hl.find("--combat-test") != std::string::npos;
    const bool wildlife_mode = hl.find("--wildlife-test") != std::string::npos;
    // --throw-test (docs/adr-027): throwing what is in the hand.
    const bool throw_mode = hl.find("--throw-test") != std::string::npos;
    // --request-test (docs/adr-036): what a player asks of the host, over a bad line.
    const bool request_mode = hl.find("--request-test") != std::string::npos;
    // --copy-test (docs/adr-036): a player's copy of the world drawn instead of the host's.
    const bool copy_mode = hl.find("--copy-test") != std::string::npos;
    const bool commit_mode = hl.find("--commit-test") != std::string::npos;
    const bool dodge_mode = hl.find("--dodge-test") != std::string::npos;
    const bool players_mode = hl.find("--players-test") != std::string::npos;
    const bool block_mode = hl.find("--block-test") != std::string::npos;
    const bool bow_mode = hl.find("--bow-test") != std::string::npos;
    const bool poise_mode = hl.find("--poise-test") != std::string::npos || hl.find("--poise-stills") != std::string::npos;
    // --smoke-test (docs/adr-014 phase 1): the plume, measured on the
    // elements' own positions. Headless like every other *-test.
    const bool smoke_mode = hl.find("--smoke-test") != std::string::npos;
    // --crater-test (ADR-015's breach spike): one crater-sized dig, timed.
    const bool crater_mode = hl.find("--crater-test") != std::string::npos;
    // --reload-test (ADR-015 phase 0): the F12 reload, driven through
    // reload_data itself. Needs the device and the world: the particle
    // pool and the build layer are half of what it swaps.
    const bool reload_mode = hl.find("--reload-test") != std::string::npos;
    // --progress-test (ADR-015 phase 5): the progression API, sites.json and
    // the save split; it starts a second process, --progress-carry, on the
    // next seed for the cross-world half.
    const bool progress_mode = hl.find("--progress-test") != std::string::npos;
    // --map-test (ADR-016 phase 1): the map's paint, its orientation, a still.
    const bool map_mode = hl.find("--map-test") != std::string::npos;
    // --boss-test (ADR-015 phase 6): the tier-1 loop, end to end.
    const bool boss_mode = hl.find("--boss-test") != std::string::npos;
    // --guide-test (ADR-022 phase 1): dialogue, player state, the hermit.
    const bool guide_mode = hl.find("--guide-test") != std::string::npos;
    // --smith-test (ADR-028): Hephaestus, from the first ore to the furnace.
    const bool smith_mode = hl.find("--smith-test") != std::string::npos;
    // --map-reveal: the whole map shown, as map.json's reveal_all does.
    g_map_reveal_cmdline = hl.find("--map-reveal") != std::string::npos;
    const bool carry_mode = hl.find("--progress-carry") != std::string::npos;
    // --session-test: the main menu's session, saves and the death.
    const bool session_mode = hl.find("--session-test") != std::string::npos;
    const bool session_carry = hl.find("--session-carry") != std::string::npos;
    const bool headless = session_mode || session_carry || boss_mode || guide_mode || smith_mode || map_mode || progress_mode || carry_mode || report_mode || fell_mode || chain_mode || dig_tree_mode || lights_mode || leak_mode ||
                          pit_mode || survival_mode || bush_mode || dive_mode || float_mode || wake_mode || raft_mode || ship_mode || mob_mode || nav_mode || move_mode || satyr_mode ||
                          combat_mode || wildlife_mode || throw_mode || request_mode || copy_mode || commit_mode || dodge_mode || poise_mode || players_mode || block_mode || bow_mode || smoke_mode || crater_mode || reload_mode ||
                          !shot_path.empty() || flight_seconds > 0.0 ||
                          walk_seconds > 0.0 || swim_seconds > 0.0 ||
                          overhang_seconds > 0.0 ||
                          dig_seconds > 0.0 || mode_dig_save || mode_dig_verify ||
                          mode_dig_stress || sea_shot ||
                          std::string(cmdline ? cmdline : "").find("--tab-test") != std::string::npos ||
                          craft_mode || skills_mode || audio_mode || build_mode || stress_mode ||
                          std::string(cmdline ? cmdline : "").find("--pose-sheet") != std::string::npos ||
                          std::string(cmdline ? cmdline : "").find("--move-sheet") != std::string::npos ||
                          std::string(cmdline ? cmdline : "").find("--hair-test") != std::string::npos;

    // THE MAIN MENU: a window opens on it unless it is reproducing a
    // snapshot, standing at a --cam, entering a session (--enter) or told
    // --no-menu. Behind it stands the LAST session's world when it can still
    // be played, so "Continue" enters in place -- the world is built inside
    // renderer init, below, and its seed is chosen here.
    // The seed behind it.
    auto menu_backdrop = [] {
        if (g_session.seed_given) return;
        const engine::saves::LastSession ls = engine::saves::read_last_session();
        engine::saves::WorldMeta m;
        std::string merr;
        if (!ls.world.empty() && engine::saves::read_world_meta(engine::saves::world_dir(ls.world), m, merr) &&
            m.generator == worldgen::kGeneratorVersion)
            engine::SeedGround::world_seed = m.seed;
    };
    if (!headless) {
        const bool force_menu = std::string(cmdline ? cmdline : "").find("--menu") != std::string::npos;
        g_session.front_end = force_menu || (!g_session.want_enter && !g_session.no_menu &&
                                             g_snapshot_dir.empty() && !have_cam);
        if (g_session.front_end) g_session.want_enter = false;
        if (g_session.front_end) menu_backdrop();
    }

    // PLAY: the window is up, showing the loading screen (g_splash), from the
    // start, where it will stay -- the
    // seconds of building a world used to pass with nothing on the screen at
    // all, and "play another world" (a new process) dropped the player onto
    // their desktop. Over the whole monitor if that is what the saved settings
    // will ask for, so it does not jump when they are applied. Nothing pumps
    // messages until the loop, so Windows is told not to grey it over.
    if (!headless) {
        DisableProcessWindowsGhosting();
        if (!res_given) {
            std::string saved;
            if (FILE* sf = std::fopen("build/settings.lua", "r")) {
                char line[512];
                while (std::fgets(line, sizeof line, sf)) saved += line;
                std::fclose(sf);
            }
            if (saved.find("mode = \"borderless\"") != std::string::npos) {
                MONITORINFO mi = {};
                mi.cbSize = sizeof mi;
                GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
                const RECT& m = mi.rcMonitor;
                SetWindowLongPtrA(hwnd, GWL_STYLE, LONG_PTR(WS_POPUP));
                SetWindowPos(hwnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top,
                             SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
            }
        }
        engine::ui::prepare_splash(hwnd);
        g_splash = true;
        ShowWindow(hwnd, company_scripted() ? SW_SHOWNOACTIVATE : show == SW_HIDE ? SW_SHOWNORMAL : show);
        UpdateWindow(hwnd);
    }

    // --only, for a test that has sections: refused here for the rest, before anything is built.
    // The join test says it in its own report.
    {
        std::string only, why;
        const engine::TestDef* asked = engine::test_asked(hl);
        if (!(asked && asked->sections[0]) && !engine::test_only(hl, only, why)) {
            if (FILE* ef = std::fopen("build/engine_error.txt", "w")) { std::fprintf(ef, "%s\n", why.c_str()); std::fclose(ef); }
            return 1;
        }
    }

    // --craft-test wants no device, no physics and no world: it is the item
    // table, the recipe table and the player's own rules. Out before any of
    // that is built, so it runs on a machine with no GPU at all.
    if (craft_mode) return run_craft_test();
    // Two and more copies of the game, and no world here.
    if (hl.find("--server-test") != std::string::npos) return run_server_test();
    if (hl.find("--join-test") != std::string::npos) return run_join_test();
    if (skills_mode) return run_skills_test();
    if (audio_mode) return run_audio_test();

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
        // --hair-style <id>: the player in any groom of hair.json, to try one on.
        char style[64] = {};
        const size_t hs = cl.find("--hair-style ");
        if (hs != std::string::npos && std::sscanf(cl.c_str() + hs + 13, "%63s", style) == 1) g_renderer.set_hair_style(style);
    }
    // THE PIECE TABLE BEFORE THE RENDERER, for one reason: the scans the
    // pieces wear have to be in the texture arrays, which are built once
    // in init. Read again below where the build layer starts, as before.
    {
        engine::build::PieceTable pre;
        std::string pe;
        if (pre.load("game/data/pieces.json", pe)) g_renderer.set_extra_scans(pre.scan_names());
        const std::string cl(cmdline ? cmdline : "");
        if (cl.find("--no-build-scans") != std::string::npos) g_renderer.set_build_scans(false);
        // v27: the ring's own mist, baked into the fog map inside init, so
        // the switch has to be thrown here and not where the test runs.
        // --build-test holds it off for every section, which is one scene
        // for all of them rather than a confound in whichever one happens
        // to have the wall in frame: 31c already holds the clouds and the
        // ambient field off and this is the same kind of thing.
        if (cl.find("--no-wall-mist") != std::string::npos ||
            cl.find("--build-test") != std::string::npos)
            engine::FogMap::wall_mist_scale = 0.0f;
    }
    if (g_guest) {
        std::string why;
        if (!guest_call(why)) {
            if (company_scripted() && g_script != "back") return 3;
            // Nothing is built yet: this program is the menu's instead, and says so there.
            g_guest = false;
            want_copy(false);
            g_session.no_menu = false;
            g_session.front_end = g_session.join_refused = true;
            g_session.message = "You could not join: " + why;
            g_world_name.clear();
            menu_backdrop();
        }
    }
    const double init_t0 = engine::startup_now_ms();
    // The world first, then what draws it.
    const double world_t0 = engine::startup_now_ms();
    bool init_ok = g_world.open(engine::SeedGround::world_seed, error);
    engine::startup_log().push_back(
        std::make_pair(std::string("phase: world build (CPU seed)"), engine::startup_now_ms() - world_t0));
    g_renderer.set_world(&g_world);
    init_ok = init_ok && g_renderer.init(hwnd, error, debug_layer);
    // A test on a clock of its own does not wait for the display's (test_list.h).
    if (const engine::TestDef* asked = engine::test_asked(hl)) g_renderer.set_vsync(asked->clock == engine::TestDef::Wall);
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
        const engine::CharacterModel* man = g_renderer.character().man();
        if (clips && man && man != &g_renderer.character().model() &&
            !g_man_lib.load("assets/models/packed/ual.anim", *man, aerr))
            g_man_lib.clips.clear();
        // DRAWN TO FIT THE BODY IT WALKS IN: the model's own top is its hair,
        // 1.84 m on the male pack, and the capsule is 1.70 -- unscaled, a
        // head that physics lets under an eave goes through it on screen.
        {
            const float mh = g_renderer.character().model().height;
            if (mh > 0.5f) g_anim.set_scale((std::min)(1.0f, g_physics.character_height() / mh));
        }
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
    fill_prop_shapes();
    g_sim.init_bodies(g_world, g_physics);
    sim_effects();
    server_setup();
    {
        engine::TreeFelling::Effects e;
        e.burst = [](const char* row, const float pos[3], const float dir[3], float radius, float size, int count) {
            return g_renderer.emit_particles(row, pos, dir, radius, size, count);
        };
        e.sound = [](const char* id, const float pos[3], float gain) { sound(id, pos, gain); };
        e.shake = [](uint32_t tree, float time) { g_renderer.tree_hit(tree, time); };
        g_felling.set_effects(e);
    }
    {
        const double ts = engine::startup_now_ms();
        const engine::SeedGround& wg = g_world.ground();
        g_spawn = worldgen::find_spawn(wg.world(), wg.params(), wg.table());
        {
            // The creatures (ADR-007): their table, against this world's biomes.
            std::string cerr;
            g_sim.targets = blow_targets;
            g_sim.trees_on = [] { return g_renderer.trees_on() && g_renderer.trees().ready(); };
            g_sim.more_obstacles = [](engine::nav::TileInput& in) {
                in.obstacles.insert(in.obstacles.end(), g_nav_extra.begin(), g_nav_extra.end());
            };
            if (g_sim.load_table(g_world, "game/data/creatures.json", cerr)) build_creature_models();
            build_guide_model();
            std::string nerr, merr;
            g_sim.init_nav(g_world, g_structures, 3, nerr);
            g_sim.init_minds(g_physics, merr);
            if (g_creatures_ok) {
                if (g_surv_ok) g_minds.light() = g_items.stealth.light;
                if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                    std::fprintf(sf, "           creature scripts: %s\n", g_minds_ok ? "loaded" : merr.c_str());
                    std::fclose(sf);
                }
            }
            if (!g_nav_ok) {
                if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                    std::fprintf(sf, "           navmesh NOT started: %s\n", nerr.c_str());
                    std::fclose(sf);
                }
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
        // The window opens over the start, 40 m up, FACING THE SUNRISE.
        //
        // The sun's own azimuth at the hour a fresh game starts, not a
        // hard-coded east: declination +15 at latitude 40 puts sunrise north
        // of due east, and taking it from Sky means the facing follows if the
        // start hour, the latitude or the declination ever move. Below the
        // horizon at 04:30, which is fine -- only the azimuth is wanted.
        //
        // atan2 is allowed here and nowhere in worldgen: this is downstream
        // of the hash. The convention is Camera's own, forward = (sin yaw,
        // cos yaw), and it is read from the same expression cave_jump uses
        // rather than written out again -- CLAUDE.md's standing warning is
        // that a hand-rolled sin/cos pair here comes out mirrored.
        g_camera.x = g_spawn.x;
        g_camera.z = g_spawn.z - 60.0f;
        g_camera.y = g_spawn.ground + 40.0f;
        {
            float sun[3] = {0.0f, 1.0f, 0.0f}, moon[3] = {0.0f, -1.0f, 0.0f};
            engine::Sky::light_dirs(g_items.start_hour, sun, moon);
            const float hx = sun[0], hz = sun[2];
            if (hx * hx + hz * hz > 1.0e-6f) {
                g_camera.yaw = std::atan2(hx, hz);
                g_char_yaw = g_camera.yaw;
            }
        }
        if (FILE* sf = std::fopen("build/startup.txt", "a")) {
            std::fprintf(sf, "%9.0f ms  seed %llu: spawn at (%.0f, %.1f, %.0f), %.0f m from the centre, "
                             "calmest biome %d at weight %.2f%s\n",
                         engine::startup_now_ms() - ts,
                         static_cast<unsigned long long>(engine::SeedGround::world_seed),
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
            // ADR-021 decision 4 (revised): the massifs, nearest first, each
            // with a --cam that stands off its foot looking up at it. The
            // boss candidates are marked; which is TRUE is a hash nothing
            // visible reads, and is printed here for testing only.
            {
                const worldgen::SeedWorld& sw = wg.world();
                std::vector<worldgen::MountainPeak> pk;
                worldgen::mountain_peaks(sw, wg.params(), wg.table(), pk);
                std::vector<size_t> ord;
                for (size_t i = 0; i < pk.size() && int(i) < sw.mountain_parents; ++i) ord.push_back(i);
                std::sort(ord.begin(), ord.end(), [&](size_t a2, size_t b2) {
                    const float da = (pk[a2].x - g_spawn.x) * (pk[a2].x - g_spawn.x) + (pk[a2].z - g_spawn.z) * (pk[a2].z - g_spawn.z);
                    const float db = (pk[b2].x - g_spawn.x) * (pk[b2].x - g_spawn.x) + (pk[b2].z - g_spawn.z) * (pk[b2].z - g_spawn.z);
                    return da < db;
                });
                std::fprintf(sf, "           mountains: %d massifs (%d with satellites), %d boss candidates (the true one: %d)\n",
                             sw.mountain_parents, sw.mountains.count, sw.boss_candidates, sw.true_summit);
                for (size_t k = 0; k < ord.size(); ++k) {
                    const size_t i = ord[k];
                    const worldgen::MountainPeak& m = pk[i];
                    const float dx = m.x - g_spawn.x, dz = m.z - g_spawn.z;
                    const float d = std::sqrt(dx * dx + dz * dz);
                    // Stand back on the line from the spawn, beyond the foot,
                    // eye 30 m over the ground there (never under the sea).
                    const float back = sw.mountains.rb[i] * 1.6f + 300.0f;
                    const float ux = d > 1.0f ? dx / d : 1.0f, uz = d > 1.0f ? dz / d : 0.0f;
                    const float vx = m.x - ux * back, vz = m.z - uz * back;
                    float gy = wg.height(vx, vz);
                    if (gy < 0.0f) gy = 0.0f;
                    const float ey = gy + 30.0f;
                    // Yaw so the view faces the peak: Camera::forward is
                    // (sin yaw, cos yaw) in x and z.
                    const float yaw = std::atan2(ux, uz);
                    const float pitch = std::atan2(m.y - ey, back) * 0.6f;
                    std::fprintf(sf, "             %s%2zu apex (%.0f, %.0f, %.0f), %.0f m over its foot, %.1f km from spawn"
                                     "  --cam %.0f %.1f %.0f %.3f %.3f\n",
                                 int(i) < sw.boss_candidates ? (int(i) == sw.true_summit ? "BOSS*" : "boss ") : "     ",
                                 i, m.x, m.y, m.z, m.y - m.base, d / 1000.0f, vx, ey, vz, yaw, pitch);
                }
            }
            // ADR-015 decision 6: layer 11's sites, and the nearest of each
            // kind, because a site is a thing a player walks to and has to be
            // findable from outside the generator -- the flat sites, the
            // caves and the ore nodes all have the same line.
            {
                const std::vector<worldgen::SeedWorld::Site>& si = wg.world().sites;
                const worldgen::SiteTable& stt = wg.table().sites;
                std::fprintf(sf, "           sites: %zu", si.size());
                for (size_t k = 0; k < stt.kinds.size(); ++k) {
                    size_t at = si.size();
                    float bd = 3.4e38f;
                    for (size_t m = 0; m < si.size(); ++m) {
                        if (si[m].kind != static_cast<int>(k)) continue;
                        const float ax = si[m].x - g_spawn.x, az = si[m].z - g_spawn.z;
                        const float d = std::sqrt(ax * ax + az * az);
                        if (d < bd) { bd = d; at = m; }
                    }
                    if (at < si.size())
                        std::fprintf(sf, "; %s (%.0f, %.0f) %.0f m", stt.kinds[k].name.c_str(),
                                     si[at].x, si[at].z, bd);
                }
                std::fprintf(sf, "\n");
            }
            // ADR-015 decision 3: this seed's ring, and a --cam that stands
            // 600 m outside it on the spawn's own bearing looking in. The
            // radius and the crest are both solved per seed, so they are
            // worth printing rather than worked out from the table.
            {
                const worldgen::SeedWorld& sw = g_world.ground().world();
                if (sw.r_wall_m > 0.0f) {
                    const float sr = std::sqrt(g_spawn.x * g_spawn.x + g_spawn.z * g_spawn.z);
                    const float ux = sr > 1.0f ? g_spawn.x / sr : 1.0f;
                    const float uz = sr > 1.0f ? g_spawn.z / sr : 0.0f;
                    const float cr = sw.r_wall_m + 600.0f;
                    // forward = (sin yaw, 0, cos yaw), so looking inward from
                    // (ux, uz) * cr is yaw = atan2(-ux, -uz). Presentation,
                    // on the far side of the hash: atan2 is allowed here.
                    const float yaw = std::atan2(-ux, -uz);
                    std::fprintf(sf, "           wall: r %.0f m (%.3f of R), crest %.0f m over sea, "
                                     "ground under it up to %.0f m, %.0f m from spawn\n",
                                 sw.r_wall_m, sw.r_wall, sw.wall_crest_m, sw.wall_ground_max,
                                 sr - sw.r_wall_m);
                    std::fprintf(sf, "             --cam %.0f %.0f %.0f %.3f -0.05\n",
                                 ux * cr, sw.wall_crest_m * 0.45f, uz * cr, yaw);
                }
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
    // The sound events before the items: the stealth model's spikes are
    // read out of them (docs/adr-020-audio.md decision 3).
    g_audio_table_ok = load_audio_table(g_audio_table, g_audio_table_err);
    if (g_audio_table_ok) sound_posts_reset();
    if (FILE* sf = std::fopen("build/startup.txt", "a")) {
        if (g_audio_table_ok) std::fprintf(sf, "           sound events: %d (game/data/audio.json)\n", g_audio_table.size());
        else std::fprintf(sf, "           sound events NOT loaded (silent, stealth on its defaults): %s\n",
                          g_audio_table_err.c_str());
        std::fclose(sf);
    }
    // The player's survival: the item table, and a fresh game (the window
    // loop sets its clock from --time before it starts it).
    {
        std::string err;
        g_surv_ok = g_items.load("game/data/items.json", err);
        {
            std::string note;      // with none, a tool with a move plays its clip
            const bool ok = load_moves(note);
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                std::fprintf(sf, "          moves -- %s%s\n", ok ? "" : "NOT loaded: ", note.c_str());
                std::fclose(sf);
            }
        }
        std::string rerr;
        if (g_surv_ok) {
            g_surv.init(&g_items);
        g_surv.set_clock(&g_clock);
        g_clock.set_day_length(g_items.day_length_s);
            // ADR-025: the grip socket the animator worked out from this
            // pack's fist (at bind), and each tool's mesh to hold in it.
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                const engine::GripReport& gr = g_anim.grip_report();
                if (gr.ok)
                    std::fprintf(sf, "          grip socket -- the fist's hole %.1f cm round its axis (joint centres), "
                                     "its middle %.1f cm from hand_r, axis . edge %.2f before squaring\n",
                                 100.0f * gr.hole_r, 100.0f * gr.palm, gr.axis_dot_edge);
                else
                    std::fprintf(sf, "          grip socket -- none (no clips, or no right hand): nothing is drawn held\n");
                std::fclose(sf);
            }
            build_held_models();
            // The recipes before the new game: new_game marks the start
            // items held, and what they unlock is known from second one.
            g_recipes_ok = g_recipes.load("game/data/recipes.json", g_items, rerr);
            g_sim.items = &g_items;
            if (g_recipes_ok) g_sim.recipes = &g_recipes;
            if (g_recipes_ok) g_surv.set_recipes(&g_recipes);
            // Skills (ADR-019) before the new game, which resets them.
            std::string serr;
            g_skills_ok = g_skills.load("game/data/skills.json", serr);
            if (g_skills_ok) {
                serr = skills_unknown(g_skills, g_items);
                if (!serr.empty()) g_skills_ok = false;
            }
            if (g_skills_ok) g_surv.set_skill_table(&g_skills);
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                if (g_skills_ok) std::fprintf(sf, "           skills: %d (game/data/skills.json)\n", g_skills.size());
                else std::fprintf(sf, "           skills NOT loaded: %s\n", serr.c_str());
                std::fclose(sf);
            }
            // The clock block's hour, not --time's: a fresh game starts
            // before dawn so the world is travelled inwards from a lit
            // shore, while every headless mode keeps 14 and every measured
            // baseline in CLAUDE.md with it.
            new_game(g_items.start_hour);
            g_stealth.set_tuning(stealth_tuning(g_items.stealth));
        }
        // What a felled tree is worth and what it takes to break up, even
        // without survival: the defaults in LogTuning stand if it failed.
        if (g_surv_ok) g_felling.set_tuning(g_items.logs);
        // ADR-017: a creature's drops name items, and the two tables load
        // apart. A drop items.json does not list refuses the creatures --
        // the creature loader's own rule for a biome it does not know.
        if (g_surv_ok && g_creatures_ok) {
            const std::string bad = creature_drops_unknown(g_creature_table, g_items);
            if (!bad.empty()) {
                g_creatures_ok = false;
                if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                    std::fprintf(sf, "           creatures NOT loaded: %s\n", bad.c_str());
                    std::fclose(sf);
                }
            }
        }
        // Items lying on the ground (ADR-009 decision 12b). The tint is
        // the item's own, so a bundle of wood is brown and the next
        // material is a colour rather than a mesh; the icon's biggest
        // shape would be a cleverer source and is not worth the guessing.
        // What can be built (ADR-009 phase 2). A table that will not load
        // is not fatal: the engine runs with no building and says so.
        {
            std::string perr;
            g_build_ok = g_pieces.load("game/data/pieces.json", perr);
            // A spit's foods name items (ADR-017): a typo refuses the table,
            // by name, as a creature's drops do.
            if (g_build_ok && g_surv_ok) {
                perr = piece_cook_unknown(g_pieces, g_items);
                g_build_ok = perr.empty();
            }
            if (g_build_ok) g_build_ok = g_renderer.init_builds(&g_pieces, perr);
            if (g_build_ok) {
                g_structures.init(&g_pieces, &g_physics);
                g_placement.init(&g_pieces, &g_structures);
                g_placement.set_ground([](float x, float z, float from_y) {
                    return g_world.ground_below(x, z, from_y);
                });
                g_placement.set_station([](const std::string& name, const float at[3], int& level) {
                    const float me[3] = {g_walk ? g_feet[0] : g_camera.x,
                                         g_walk ? g_feet[1] : g_camera.y,
                                         g_walk ? g_feet[2] : g_camera.z};
                    return g_structures.station_for(name, me, at, level);
                });
                g_renderer.set_structures(&g_structures);
                rafts_setup();
            }
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                if (g_build_ok)
                    std::fprintf(sf, "          pieces: %d in game/data/pieces.json\n", g_pieces.size());
                else
                    std::fprintf(sf, "          pieces NOT loaded (no building): %s\n", perr.c_str());
                std::fclose(sf);
            }
        }
        build_garments();
        {
            const std::string wcl = cmdline ? cmdline : "";
            if (wcl.find("--hide-headgear") != std::string::npos && g_surv_ok) g_surv.set_look(engine::player::kWearHead, "-");
            const size_t at = wcl.find("--wear ");
            char ids[256] = {};
            if (at != std::string::npos && std::sscanf(wcl.c_str() + at + 7, "%255s", ids) == 1)
                for (char* id = std::strtok(ids, ","); id; id = std::strtok(nullptr, ",")) {
                    const int it = g_items.find(id);
                    if (it >= 0 && g_items[it].kind == engine::player::ItemKind::Wear) g_wear_give.push_back(it);
                }
        }
        g_world.drops().set_physics(&g_physics);
        // Where a bundle comes to rest: the EDITED ground under it, so one
        // dropped over a dug pit lands on the pit's floor.
        g_world.drops().set_ground([](float x, float z, float from_y) {
            return g_world.ground_below(x, z, from_y);
        });
        if (g_surv_ok) {
            g_world.drops().set_tuning(g_items.drops);
            set_drop_tints();
            push_buoyancy();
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
    // What the sites mean and the rules of progress (ADR-015 phase 5): after
    // the items (sites.json's offerings are item ids) and the creatures
    // (spawn_creature), before a snapshot's world state is read into it.
    init_progression();
    // A snapshot: its camera (the window opens there; --shot re-applies it),
    // its edits and felled trees, and -- in the window -- the character back
    // at its feet once the ground round them has streamed in.
    if (have_cam) {
        g_camera.x = cam_arg[0]; g_camera.y = cam_arg[1]; g_camera.z = cam_arg[2];
        g_camera.yaw = cam_arg[3]; g_camera.pitch = cam_arg[4];
    }
    if (!g_snapshot_dir.empty()) {
        // The snapshot's WORLD (and its character, if it kept one) through
        // the same load_world F9 uses. An older snapshot holds edits, trees
        // and structures only, and the rest is left as a fresh start has it.
        const WorldLoad wl = load_world(g_snapshot_dir);
        const bool mismatch = wl.mismatch;
        if (!wl.mismatch && engine::saves::file_exists(g_snapshot_dir + "/character.txt")) {
            std::string cerr;
            load_character(g_snapshot_dir + "/character.txt", cerr);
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
    if (sea_state >= 0.0f) g_world.set_sea_state(sea_state);
    if (wind_mps >= 0.0f) g_world.weather().set_wind(wind_mps);
    if (wind_dir_deg > -999.0f) {
        float rad = wind_dir_deg * 0.017453293f;
        while (rad < 0.0f) rad += 6.2831853f;
        g_world.weather().set_heading(rad);
    }
    if (swell_hs >= 0.0f) g_world.weather().set_swell(swell_hs);
    g_renderer.set_water_debug(water_debug);
    // ADR-026: the A/Bs for the wakes' look. --no-wakes stops the solver (and
    // the slick and white water with it); --no-caustics keeps the wakes and
    // takes the sun's focusing off a shallow bed.
    {
        const std::string cl = cmdline ? cmdline : "";
        if (cl.find("--no-wakes") != std::string::npos) {
            engine::Wakes::Tuning wt = g_renderer.wakes().tuning();
            wt.on = false;
            g_renderer.set_wake_tuning(wt);
        }
        if (cl.find("--no-caustics") != std::string::npos) g_renderer.set_caustics(false);
        // --no-wake-depth: the waves at one depth everywhere (phase 6's A/B).
        if (cl.find("--no-wake-depth") != std::string::npos) g_renderer.wakes().set_depth_levels(false);
        // --no-far-wakes: no wake drawn past the window (phase 5).
        if (cl.find("--no-far-wakes") != std::string::npos) g_renderer.set_far_wakes(false);
        // --no-fine-wakes: the coarse window carries the whole spectrum again
        // (no band split), as phases 1 and 2 had it.
        if (cl.find("--no-fine-wakes") != std::string::npos) {
            engine::Wakes::Tuning wt = g_renderer.wakes().tuning();
            wt.fine = false;
            g_renderer.set_wake_tuning(wt);
        }
    }
    if (no_water) g_renderer.set_water(false);
    if (cmdline) {
        const std::string sfc(cmdline);
        const size_t at = sfc.find("--shore-foam ");
        if (at != std::string::npos) engine::FoamPattern::shore_gain = float(std::atof(sfc.c_str() + at + 13));
    }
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
        if (rn != std::string::npos) g_world.set_rain(float(std::atof(c3.c_str() + rn + 7)));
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
        if (c2.find("--no-ring-hysteresis") != std::string::npos) g_renderer.set_ring_hysteresis(false);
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
        if (c2.find("--no-leaf-mask") != std::string::npos) g_renderer.tree_settings().leaf_mask = false;
        if (c2.find("--no-photo-leaves") != std::string::npos) g_renderer.tree_settings().photo_leaves = false;
        const size_t nnm = c2.find("--needle-normals");
        if (nnm != std::string::npos) g_renderer.tree_settings().needle_normals = float(std::atof(c2.c_str() + nnm + 16));
        if (c2.find("--no-grass-prepass") != std::string::npos) g_renderer.set_grass_prepass(false);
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
        // --afflict: the player bleeding and burning, for a still of the HUD.
        if (c2.find("--afflict") != std::string::npos && g_surv_ok) {
            const float all[engine::kConditions] = {1000.0f, 1000.0f};
            afflict_player(all, 1.0f);
            g_player_afflicted.a.left[engine::kBleeding] = 0.0f;
            g_player_afflicted.a.meter[engine::kBleeding] = 14.0f;
        }
        // --worn-out <0..1>: everything in the bag that wears is that far gone,
        // and --at-station <id> uses a station that is not there: a still of the
        // repair tab, and trying what breaking is like. Testing flags.
        {
            const size_t wo = c2.find("--worn-out "), as = c2.find("--at-station ");
            if (wo != std::string::npos && g_surv_ok)
                for (int i = 0; i < engine::player::Inventory::kSlots; ++i) {
                    engine::player::Slot& sl = g_surv.inventory().at(i);
                    if (!sl.empty() && g_items[sl.item].durability > 0.0f)
                        sl.wear = (std::min)(1.0f, (std::max)(0.0f, float(std::atof(c2.c_str() + wo + 11))));
                }
            char st[96] = "";
            if (as != std::string::npos && g_surv_ok && std::sscanf(c2.c_str() + as + 13, "%95s", st) == 1) {
                g_surv.set_at_station(st);
                g_station_name = st;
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
        if (c2.find("--no-pickup-cue") != std::string::npos) g_pickup_cue = false;
        if (c2.find("--no-splats") != std::string::npos) g_renderer.set_splats(false);
        // `--no-build` is a PREFIX of `--no-build-gi` and `find()` does
        // not care, so the longer name is tested first and the shorter
        // only matches when it ends the word (CLAUDE.md's --ground trap).
        if (c2.find("--no-build-gi") != std::string::npos) g_renderer.set_build_gi(false);
        // The SURFACE CACHE (docs/adr-012 phase 0): the pieces still draw,
        // and their lighting is not told the cache exists. At the flat
        // 1.0 this is a no-op by construction, which is what phase 0's
        // guard rests on -- and `--build-lightmap <k>` is the mutant that
        // proves the sample is really in the shading path.
        if (c2.find("--no-build-lightmap") != std::string::npos)
            g_renderer.set_build_lightmap(false);
        // ADR-012 phase 1: the TRACE, leaving the atlas read and holding
        // the flat open-ground answer. Paired with --build-lightmap <k>
        // this is also how to ask what is NOT the cache: fill 0 and no
        // trace puts every piece's sky and bounce at zero, so whatever
        // light is left in a sealed room is the terrain, the air or the
        // sun and never a texel.
        if (c2.find("--no-build-trace") != std::string::npos)
            g_renderer.set_build_trace(false);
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
            // What a STATIC local light's bounce is worth in the cache.
            // 0 leaves every light lit and shadowing and tells the cache
            // nothing -- the A/B, and what a decorative light does by
            // its own `light.bounce` flag.
            if (c2.find("--no-build-light-bounce") != std::string::npos)
                g_renderer.set_build_light_bounce(0.0f);
            const size_t blb = c2.find("--build-light-bounce ");
            if (blb != std::string::npos)
                g_renderer.set_build_light_bounce(float(std::atof(c2.c_str() + blb + 21)));
            const size_t bl = c2.find("--build-lightmap ");
            if (bl != std::string::npos)
                g_renderer.set_build_lightmap_fill(float(std::atof(c2.c_str() + bl + 17)));
            const size_t bd = c2.find("--build-dir ");
            if (bd != std::string::npos) g_renderer.set_build_dir(float(std::atof(c2.c_str() + bd + 12)));
            const size_t lf = c2.find("--local-fill ");
            if (lf != std::string::npos) g_renderer.set_local_fill(float(std::atof(c2.c_str() + lf + 13)));
            // --fire-day <k>: how far fires follow the eye into daylight,
            // 0 for the authored night nits at every hour (the A/B).
            const size_t fd = c2.find("--fire-day ");
            if (fd != std::string::npos) g_renderer.set_fire_day(float(std::atof(c2.c_str() + fd + 11)));
            const size_t fr = c2.find("--fill-reach ");
            if (fr != std::string::npos)
                g_renderer.set_local_fill_reach(float(std::atof(c2.c_str() + fr + 13)));
            // --flame-draught <k>: how much the wind makes a flame gutter,
            // 0 for none, which is the A/B.
            const size_t fd2 = c2.find("--flame-draught ");
            if (fd2 != std::string::npos)
                g_renderer.set_flame_draught(float(std::atof(c2.c_str() + fd2 + 16)));
            const size_t fw2 = c2.find("--flame-wander ");
            if (fw2 != std::string::npos)
                g_renderer.set_flame_wander(float(std::atof(c2.c_str() + fw2 + 15)));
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
        // --burn: the fires BURN in a still. A capture runs none of the
        // window loop's emitters, so without it a campfire is drawn as its
        // logs and its light and nothing in the air. Every captured frame
        // throws a thirtieth of a second's sparks and flames and flies
        // them, over 330 frames (11 s). It was 45 -- 1.5 s, past a flame's
        // longest life -- and SMOKE lives up to eleven seconds and needs
        // every one of them to build a plume: at 45 frames a campfire's
        // column is three elements tall and reads as a smudge over the
        // fire. A still has to hold the steady state of the SLOWEST thing
        // in it, not of the fastest. Old comment follows:
        // ...over 45 frames (1.5 s, past a flame's longest life), so
        // the still holds the steady state and not the first lick.
        if (c2.find("--burn") != std::string::npos) {
            // 1/15 s a tick and 180 of them: TWELVE SECONDS of simulated
            // time, which is what smoke needs (it lives up to eleven), at
            // half the FRAMES -- 330 renders of a full scene took minutes
            // and never finished a still at all. The flames and the sparks
            // are coarser at 1/15 and neither lives long enough to care.
            g_renderer.set_post_dt_override(1.0f / 15.0f);
            // The pool copied back, so the report's `smoke:` line is a
            // count and not a zero: particle_live_kind reads that copy, and
            // a still makes none unless it is asked to. It costs a copy per
            // captured frame, which a still can afford and a frame cannot.
            g_renderer.set_particle_readback(true);
            g_renderer.set_capture_tick([] {
                spark_frame(1.0f / 15.0f);
                flame_frame(1.0f / 15.0f);
                smoke_frame(1.0f / 15.0f);
            }, 180);
        }
        // --drop <item> x z [count] (any number): an item lying on the edited
        // ground there, as a felled tree or a kill leaves one -- for a still
        // of the pick-up cue (ADR-019), which then runs over 3 s of captured
        // ticks so the still holds its steady state. --no-pickup-cue is the A/B.
        {
            int dropped = 0;
            for (size_t dp = c2.find("--drop "); dp != std::string::npos; dp = c2.find("--drop ", dp + 7)) {
                char item[64] = "";
                float x = 0.0f, z = 0.0f;
                int count = 1;
                const int got = std::sscanf(c2.c_str() + dp + 7, "%63s %f %f %d", item, &x, &z, &count);
                if (got < 3 || !g_world.drops().ready()) continue;
                const float at[3] = {x, g_world.ground_below(x, z, g_world.ground().height(x, z) + 20.0f) + 0.3f, z};
                g_world.drops().add(item, count < 1 ? 1 : count, at, g_surv_ok ? g_clock.seconds() : 0.0);
                ++dropped;
            }
            g_world.drops().finish_pops();
            // At 1/60 s a tick, as play runs: at 1/15 a rising mote jumps
            // four pixels a frame and TAA throws most of it away, which is
            // a still lying about the picture rather than showing it.
            if (dropped > 0 && c2.find("--burn") == std::string::npos) {
                g_renderer.set_post_dt_override(1.0f / 30.0f);
                g_renderer.set_capture_tick([] { drops_cue_frame(1.0f / 60.0f); }, 180);
            }
        }
        // --puff <kind> x z [size] [count] [age s] (repeatable): a burst of a
        // particle kind on the edited ground at (x, z), aimed up, flown `age`
        // seconds (1 by default; the LONGEST asked for sets the still) by the
        // still's own ticks at 1/60 s -- for a still of what felling throws
        // (the landing dust, a rolling trail, firewood bursting), which --fell
        // can only ever shoot through whatever wood the tree fell in. A felled
        // bole's landing is `--puff dust x z 1.6 6`; a round coming apart is
        // `--puff splinter x z 1 24 0.3 --puff bark_flake x z 1 8 0.3 --puff
        // sawdust x z 1 2 0.3`.
        {
            struct Puff { char kind[64]; float at[3]; float size; int count; };
            static std::vector<Puff> puffs;
            static int puff_tick = 0;
            puffs.clear();
            float age_max = 0.0f;
            for (size_t pp = c2.find("--puff "); pp != std::string::npos; pp = c2.find("--puff ", pp + 7)) {
                Puff pf = {};
                pf.size = 1.0f;
                float px = 0.0f, pz = 0.0f, age = 1.0f;
                if (std::sscanf(c2.c_str() + pp + 7, "%63s %f %f %f %d %f", pf.kind, &px, &pz, &pf.size,
                                &pf.count, &age) < 3)
                    continue;
                pf.at[0] = px;
                pf.at[2] = pz;
                pf.at[1] = g_world.ground_below(px, pz, g_world.ground().height(px, pz) + 20.0f) +
                           0.45f * pf.size;
                puffs.push_back(pf);
                age_max = (std::max)(age_max, age);
            }
            if (!puffs.empty()) {
                puff_tick = 0;
                g_renderer.set_particle_readback(true);
                g_renderer.set_post_dt_override(1.0f / 30.0f);
                g_renderer.set_capture_tick([] {
                    if (puff_tick++ != 0) return;
                    const float up[3] = {0.0f, 1.0f, 0.0f};
                    for (const Puff& pf : puffs)
                        g_renderer.emit_particles(pf.kind, pf.at, up, 0.6f, pf.size, pf.count);
                }, int(age_max * 60.0f + 0.5f));
            }
        }
        // --fire-ground x z (any number): a campfire on the edited ground
        // under (x, z) -- the floor of a pit, for a test.
        for (size_t fp = c2.find("--fire-ground "); fp != std::string::npos; fp = c2.find("--fire-ground ", fp + 14)) {
            engine::LocalLight l = engine::make_campfire();
            if (std::sscanf(c2.c_str() + fp + 14, "%f %f", &l.pos[0], &l.pos[2]) == 2) {
                const float gen = g_world.ground().height(l.pos[0], l.pos[2]);
                l.pos[1] = g_world.ground_below(l.pos[0], l.pos[2], gen + 1.0f, true) + 0.5f;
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
            const size_t as = c2.find("--ao-strength ");   // ambient occlusion's strength; 1 as computed
            if (as != std::string::npos) g_renderer.set_ao_strength(float(std::atof(c2.c_str() + as + 14)));
            const size_t pd = c2.find("--pom-depth ");   // the parallax depth multiplier
            if (pd != std::string::npos) g_renderer.set_pom_depth(float(std::atof(c2.c_str() + pd + 12)));
        }
        {
            // The scans' anisotropic filtering (1 trilinear, 2, 4, 8, 16).
            const size_t an = c2.find("--aniso ");
            if (an != std::string::npos) g_renderer.set_scan_aniso(float(std::atof(c2.c_str() + an + 8)));
            // Sun shadow resolution: 0 low, 1 medium, 2 high, 3 very high, 4 ultra.
            const size_t sq = c2.find("--shadow-quality ");
            if (sq != std::string::npos) g_renderer.set_shadow_quality(float(std::atof(c2.c_str() + sq + 17)));
            // The clouds' resolution: 0 a quarter each way, 1 half, 2 full.
            const size_t cq = c2.find("--cloud-quality ");
            if (cq != std::string::npos) g_renderer.set_cloud_quality(float(std::atof(c2.c_str() + cq + 16)));
            // The clouds' finer billows (archetypes.json clouds.crisp; 0 none).
            const size_t cc = c2.find("--cloud-crisp ");
            if (cc != std::string::npos) g_renderer.set_cloud_crisp(float(std::atof(c2.c_str() + cc + 14)));
            const size_t cir = c2.find("--cirrus ");
            if (cir != std::string::npos) g_renderer.set_cloud_cirrus(float(std::atof(c2.c_str() + cir + 9)));
            const size_t skf = c2.find("--sky-facing ");
            if (skf != std::string::npos) g_renderer.set_sky_facing(float(std::atof(c2.c_str() + skf + 13)));
            const size_t lfb = c2.find("--leaf-bounce ");
            if (lfb != std::string::npos) g_renderer.set_leaf_bounce(float(std::atof(c2.c_str() + lfb + 14)));
            const size_t sta = c2.find("--stars ");
            const size_t gst = c2.find("--golden-stretch ");
            if (gst != std::string::npos) g_renderer.set_golden_stretch(float(std::atof(c2.c_str() + gst + 17)));
            const size_t ghu = c2.find("--golden-hues ");
            if (ghu != std::string::npos) g_renderer.set_golden_hues(float(std::atof(c2.c_str() + ghu + 14)));
            if (sta != std::string::npos) g_renderer.set_stars(float(std::atof(c2.c_str() + sta + 8)));
            // The RENDER SCALE (ADR-024 phase 2): the scene drawn at this
            // share of the window's size and upscaled. 1 is the window's.
            const size_t rs = c2.find("--render-scale ");
            if (rs != std::string::npos) g_renderer.set_render_scale(float(std::atof(c2.c_str() + rs + 15)));
            // AMD FSR in place of TAA (ADR-024 phase 3); --no-fsr back to TAA.
            if (c2.find("--no-fsr-masks") != std::string::npos) g_renderer.set_fsr_masks(false);
            if (c2.find("--no-fsr ") != std::string::npos || (c2.size() >= 8 && c2.compare(c2.size() - 8, 8, "--no-fsr") == 0))
                g_renderer.set_upscaler(0);
            else if (c2.find("--fsr") != std::string::npos) g_renderer.set_upscaler(1);
        }
        if (c2.find("--no-rocks") != std::string::npos) g_world.set_rocks(false);
        if (c2.find("--no-mushrooms") != std::string::npos) g_renderer.set_mushrooms(false);
        if (c2.find("--no-forage") != std::string::npos) g_world.set_forage(false);
        // The bushes, ferns and flowers alone, leaving the grass; and their light, a
        // term at a time: --plant-scatter <k> through a crown, --plant-through
        // <k> through a leaf, --plant-gloss <k>; --plant-debug 1 those two
        // terms alone, 2 how deep in its crown a leaf is, up the light.
        if (c2.find("--no-undergrowth") != std::string::npos) g_renderer.set_undergrowth(false);
        // Strand hair (docs/adr-029): off, how much of it, how wet, and a view:
        // 1 each strand its own colour, 2 how much of each pixel it covers.
        {
            engine::HairSystem::Settings& S = g_renderer.hair().settings();
            float dbg = 0.0f, detail = float(S.detail);
            const struct { const char* f; float* v; } dial[] = {{"--hair-detail ", &detail}, {"--hair-density ", &S.density}, {"--hair-wet ", &S.wet}, {"--hair-debug ", &dbg},
                                                                {"--hair-shadow ", &S.self_shadow}, {"--hair-ambient ", &S.ambient},
                                                                {"--hair-wind ", &S.wind}, {"--hair-sheen ", &S.sheen}, {"--hair-fire-day ", &S.fire_day}};
            for (const auto& d : dial) {
                const size_t at = c2.find(d.f);
                if (at != std::string::npos) *d.v = float(std::atof(c2.c_str() + at + std::strlen(d.f)));
            }
            S.debug = int(dbg);
            S.detail = int(detail);
            if (c2.find("--hair-rigid") != std::string::npos) S.sim = false;
            if (c2.find("--no-hair") != std::string::npos) S.on = false;
        }
        {
            engine::UndergrowthLook& L = g_renderer.undergrowth().look;
            const struct { const char* f; float* v; } dial[] = {{"--plant-scatter ", &L.scatter}, {"--plant-through ", &L.through},
                                                                {"--plant-gloss ", &L.gloss}, {"--plant-detail ", &L.detail_m}, {"--plant-debug ", &L.debug}};
            for (const auto& d : dial) {
                const size_t at = c2.find(d.f);
                if (at != std::string::npos) *d.v = float(std::atof(c2.c_str() + at + std::strlen(d.f)));
            }
        }
        // The ILLUMINATION a lighting particle kind casts (ADR-008
        // decision 7), without taking the particles themselves away: the
        // two are different things and a pixel count cannot tell them
        // apart unless they can be switched apart.
        if (c2.find("--no-particle-lights") != std::string::npos)
            g_renderer.set_particle_lights(false);
        // ADR-013's TRANSLUCENT pass alone, leaving the cutout and
        // additive ones drawing. Same argument as the line above: three
        // passes into one target, and a pixel count cannot tell them apart
        // unless they can be switched apart.
        // The SORT alone, leaving the pass drawing: the list keeps the
        // pool's own order, which is phase 2's mutation. Tested BEFORE
        // `--no-translucent`, which is a prefix of it -- CLAUDE.md's
        // `--ground` trap, where find() matches inside a longer flag.
        // Six-way lighting alone (docs/adr-013 phase 3), leaving the pass
        // drawing with phase 1's flat stand-in: no self-shadowing at all.
        if (c2.find("--no-bow-spray") != std::string::npos) g_bow_gain = 0.0f;
        if (c2.find("--no-smoke-escape") != std::string::npos) g_smoke_escape = false;
        else if (c2.find("--no-smoke") != std::string::npos) g_smoke = false;
        if (c2.find("--no-sixway") != std::string::npos) g_renderer.set_sixway(false);
        if (c2.find("--no-flame-cards") != std::string::npos) g_renderer.set_flame_cards(false);
        if (c2.find("--no-emit-light") != std::string::npos)
            g_renderer.set_translucent_emit_light(false);
        // The shadow one element casts on ANOTHER (phase 4), alone.
        if (c2.find("--no-group-shadow") != std::string::npos)
            g_renderer.set_translucent_group(false);
        if (c2.find("--no-translucent-sort") != std::string::npos)
            g_renderer.set_translucent_sort(false);
        else if (c2.find("--no-translucent") != std::string::npos)
            g_renderer.set_particles_translucent(false);
        // Layer C (ADR-008 decision 5): the ambient fields.
        if (c2.find("--no-ambient") != std::string::npos) g_renderer.set_ambient_field(false);
        // The A/B for a body's light indoors: off, the character and the
        // creatures are lit as the open air wherever they stand.
        if (c2.find("--no-body-room") != std::string::npos || std::getenv("BIOMES_NO_BODY_ROOM"))
            g_renderer.set_body_room(false);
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
        // Depth of field, on by default in the window and OFF in every headless
        // mode: they measure other things, and an autofocus plus a blurred
        // sky only adds drift to their pixel comparisons. --dof turns it on,
        // --no-dof off; --dof-strength, --dof-min and --dof-max (m),
        // --dof-focus <m> a fixed focus, --dof-max-blur (a share of the
        // height). Each value flag implies --dof.
        {
            engine::Renderer::DepthOfField& dof = g_renderer.depth_of_field();
            if (headless) dof.on = false;
            auto dof_arg = [&](const char* key, float& out) {
                const size_t at = c2.find(key);
                if (at == std::string::npos) return;
                out = float(std::atof(c2.c_str() + at + std::strlen(key)));
                dof.on = true;
            };
            if (c2.find("--dof ") != std::string::npos ||
                (c2.size() >= 5 && c2.compare(c2.size() - 5, 5, "--dof") == 0))
                dof.on = true;
            dof_arg("--dof-strength ", dof.strength);
            dof_arg("--dof-min ", dof.min_focus);
            dof_arg("--dof-max ", dof.max_focus);
            dof_arg("--dof-focus ", dof.fixed_focus);
            dof_arg("--dof-max-blur ", dof.max_blur);
            if (c2.find("--no-dof") != std::string::npos) dof.on = false;
        }
        const size_t pdb = c2.find("--post-debug");
        if (pdb != std::string::npos) g_renderer.set_post_debug(float(std::atof(c2.c_str() + pdb + 12)));
        if (c2.find("--no-motion") != std::string::npos) g_renderer.set_motion(false);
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
            {
                // ADR-018: the Gore slider, for a still or a test.
                const size_t gp = c2.find("--gore ");
                if (gp != std::string::npos) g_gore = float(std::atof(c2.c_str() + gp + 7));
            }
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
        // The most of LOD 0 the shadow passes take (--tree-cast-lod0).
        const size_t tlc = c2.find("--tree-cast-lod0 ");
        if (tlc != std::string::npos) g_renderer.tree_settings().cast_lod0 = float(std::atof(c2.c_str() + tlc + 17));
        // Where LOD 1 hands over to the impostors, in metres.
        const size_t tl1 = c2.find("--tree-lod1");
        if (tl1 != std::string::npos) g_renderer.tree_settings().lod1_dist = float(std::atof(c2.c_str() + tl1 + 11));
    }
    if (lod_fade >= 0) g_renderer.set_lod_fade_frames(lod_fade);
    g_physics.set_column_height([](float x, float z) {
        return g_world.ground().height(x, z);
    });
    // The wakes under what floats (ADR-026 phase 4); --no-wake-physics A/Bs it.
    if (cmdline && std::strstr(cmdline, "--no-wake-physics")) g_wake_physics = false;
    g_physics.set_wave_fn(wake_wave_at);
    // A ship's hold is dry whatever the swell outside her planking does.
    g_physics.set_dry_fn([](float x, float y, float z) {
        const float p[3] = {x, y, z};
        return g_rafts.in_hold(p);
    });

    // What a test is given (test_list.h).
    engine::TestRun args;
    args.hwnd = hwnd;
    args.cmdline = cmdline;
    args.hl = hl;
    args.shot_path = shot_path;
    args.shot_altitude = shot_altitude;
    args.sea_shot = sea_shot;
    args.have_cam = have_cam;
    for (int k = 0; k < 5; ++k) args.cam[k] = cam_arg[k];
    args.debug_layer = debug_layer;
    args.no_lod_hold = no_lod_hold;
    args.dig_save = mode_dig_save;
    args.dig_verify = mode_dig_verify;
    args.dig_seconds = dig_seconds;
    args.overhang_seconds = overhang_seconds;
    args.swim_seconds = swim_seconds;
    args.walk_seconds = walk_seconds;
    args.flight_seconds = flight_seconds;
    args.flight_vsync = flight_vsync;
    args.stress_n = stress_n;

    if (sea_shot) {
        // Waves are metres tall and the world is twenty kilometres wide,
        // so no camera that can judge the ARCHIPELAGO can also judge the
        // SURFACE. This finds the nearest coast to the origin, stands just
        // off it at eye height, and looks out to sea -- which is the only
        // vantage from which a 7 m storm swell is a swell rather than a
        // texture.
        const engine::SeedGround& wg = g_world.ground();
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

    if (!shot_path.empty()) return run_shot(args);

    if (std::string(cmdline ? cmdline : "").find("--normal-check") != std::string::npos) return run_normal_check(args);

    if (std::string(cmdline ? cmdline : "").find("--blend-report") != std::string::npos) return run_blend_report(args);

    if (std::string(cmdline ? cmdline : "").find("--band-report") != std::string::npos) return run_band_report(args);

    if (std::string(cmdline ? cmdline : "").find("--probe-field") != std::string::npos) return run_probe_field(args);

    // Never honour SW_HIDE: every mode that genuinely wants no window has
    // already returned above this line, so there is no caller for whom hidden
    // is the right answer.
    //
    // (A window for PLAY has been up since before the renderer: see
    // DisableProcessWindowsGhosting above.) Startup compiles the
    // field shaders (unless cached -- see shader_compile.h) and builds the
    // whole seed before the first frame: ~1 s warm, ~8 s cold, with
    // build/startup.txt saying where it went. During a cold start the process
    // burns a core with no window up and looks like a hang. It is not one.
    // No SetForegroundWindow: grabbing focus seconds after launch would
    // interrupt whatever the user moved on to.
    ShowWindow(hwnd, show == SW_HIDE ? SW_SHOWNORMAL : show);

    // The gameplay tests start in a world that has finished loading. Not the
    // modes that measure loading itself (--flight, --tab-test) or that time
    // or photograph a scene of their own.
    if (survival_mode || bush_mode || dive_mode || float_mode || raft_mode || ship_mode || build_mode || mob_mode ||
        nav_mode || move_mode || satyr_mode || combat_mode || wildlife_mode || throw_mode || request_mode || copy_mode || commit_mode || dodge_mode || poise_mode || players_mode || block_mode || bow_mode || smoke_mode ||
        progress_mode || boss_mode || guide_mode || smith_mode || session_mode || fell_mode)
        load_world_for_test();

    if (mode_dig_save || mode_dig_verify) return run_dig_save(args);

    if (mode_dig_stress) return run_dig_stress(args);

    if (dig_seconds > 0.0) return run_dig(args);

    if (overhang_seconds > 0.0) return run_overhang(args);

    if (leak_mode) return run_leak_test(args);

    if (lights_mode) return run_lights_report(args);

    if (wildlife_mode) {
        const int r = run_wildlife_test();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (bow_mode) {
        const int r = run_bow_test(hwnd, hl);
        g_loco.clear();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (block_mode) {
        const int r = run_block_test(hwnd, hl);
        g_loco.clear();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (players_mode) {
        const int r = run_players_test();
        g_loco.clear();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (poise_mode) {
        const int r = run_poise_test(hl);
        g_loco.clear();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (dodge_mode) {
        const int r = run_dodge_test(hl);
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (commit_mode) {
        const int r = run_commit_test();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (request_mode || copy_mode) {
        // --copy-test world, or people, for the one half of it.
        const bool halves[2] = {hl.find("--copy-test people") == std::string::npos, hl.find("--copy-test world") == std::string::npos};
        const int r = request_mode ? run_request_test() : (halves[0] ? run_copy_test() : 0) + (halves[1] ? run_people_test() : 0);
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }
    if (throw_mode) {
        const int r = run_throw_test();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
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

    if (satyr_mode) {
        const int r = run_satyr_test();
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

    if (crater_mode) {
        const int r = run_crater_test(cmdline);
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (nav_mode) {
        const int r = run_nav_report(cmdline);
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

    if (smoke_mode) {
        const int r = run_smoke_test();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (session_mode || session_carry) {
        const int r = session_mode ? run_session_test(hwnd) : run_session_carry(cmdline);
        g_progress.shutdown();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (progress_mode || carry_mode) {
        const int r = progress_mode ? run_progress_test(cmdline) : run_progress_carry(cmdline);
        g_progress.shutdown();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (reload_mode) {
        const int r = run_reload_test();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (guide_mode || smith_mode) {
        const int r = guide_mode ? run_guide_test() : run_smith_test();
        g_progress.shutdown();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (boss_mode) {
        const int r = run_boss_test();
        g_progress.shutdown();
        g_minds.shutdown();
        g_loco.clear();
        g_nav.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (map_mode) {
        const int r = run_map_test(hwnd);
        g_map_draw.shutdown();
        g_renderer.shutdown();
        g_physics.shutdown();
        return r;
    }

    if (bush_mode) {
        const int r = run_bush_test();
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

    if (stress_mode) return run_build_stress(args);

    if (build_mode) return run_build_test(args);

    if (dig_tree_mode) return run_dig_settle(args);

    if (chain_mode) return run_fell_chain(args);

    if (fell_mode) return run_fell(args);

    if (std::string(cmdline ? cmdline : "").find("--tab-test") != std::string::npos) return run_tab_test(args);

    if (pit_mode) return run_dig_water(args);

    if (swim_seconds > 0.0) return run_swim(args);

    if (ship_mode) return run_ship_test(args);

    if (raft_mode) return run_raft_test(args);

    if (dive_mode) return run_dive_test(args);

    if (wake_mode) return run_wake_test(args);

    if (float_mode) return run_float_test(args);

    if (std::string(cmdline ? cmdline : "").find("--hair-test") != std::string::npos)
        return hair_test(cmdline ? cmdline : "");

    if (std::string(cmdline ? cmdline : "").find("--move-sheet") != std::string::npos)
        return run_move_sheet(cmdline ? cmdline : "");

    if (std::string(cmdline ? cmdline : "").find("--pose-sheet") != std::string::npos) return run_pose_sheet(args);

    if (walk_seconds > 0.0) return run_walk(args);

    if (flight_seconds > 0.0) return run_flight(args);

    LARGE_INTEGER freq, start;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    double last = 0.0, fps_accum = 0.0, worst_frame_ms = 0.0;
    int    fps_frames = 0;
    float  t = 0.0f;

    // --profile-log <s>: the F2 readout, open from the first frame, written
    // to build/profile.txt <s> seconds in, and the window closed. What the
    // window LOOP costs -- creatures, physics, the UI, presenting -- which
    // no still can measure, for a person or a script to read afterwards.
    double profile_log_s = 0.0;
    // BIOMES_FRAME_LOG=<path>: one line a frame -- its wall time, what the
    // streamer did, and the CPU sections that frame spent most on -- for the
    // hitches a window's mean and worst cannot place. BIOMES_AUTO_ORBIT
    // turns the camera with nobody at the mouse.
    FILE* frame_log = nullptr;
    float frame_log_orbit = 0.0f;
    if (const char* fl = std::getenv("BIOMES_FRAME_LOG")) {
        frame_log = std::fopen(fl, "w");
        engine::cpu_profile().set_enabled(true);
        if (frame_log)
            std::fprintf(frame_log, "t_s frame_ms cam_x cam_y cam_z meshed budget mesh_ms pending resident "
                                    "free retired held digs deferrals uploaded invalidated ring_moves | top CPU sections\n");
    }
    if (const char* ao = std::getenv("BIOMES_AUTO_ORBIT")) frame_log_orbit = float(std::atof(ao));
    {
        const std::string pcl = cmdline ? cmdline : "";
        const size_t at = pcl.find("--profile-log");
        if (at != std::string::npos) profile_log_s = std::atof(pcl.c_str() + at + 13);
        if (std::getenv("BIOMES_NO_VSYNC")) g_renderer.set_vsync(false);
        if (profile_log_s > 0.0) {
            engine::cpu_profile().set_enabled(true);
            g_renderer.set_live_profile(true);
        }
    }

    // The game: its clock from --time (or the default), and a window that
    // opens over the start walks there once the ground has streamed in
    // (unless a --cam or a snapshot put the camera somewhere on purpose).
    if (g_surv_ok) {
        g_surv_run = true;
        g_clock.set(double(g_renderer.time_of_day()) * 3600.0);
        g_world.set_game_time(g_clock.seconds());
        if (!have_cam && g_snapshot_dir.empty() && g_snap_walk_frames < 0 && !g_session.front_end &&
            !g_session.want_enter && !g_guest) {
            draw_start_weather(g_spawn.x, g_spawn.z);
            g_snap_feet[0] = g_spawn.x;
            g_snap_feet[1] = g_spawn.ground + 0.5f;
            g_snap_feet[2] = g_spawn.z;
            g_snap_cam_dist = -1.0f;
            g_snap_walk_frames = 90;
        }
    }
    // THE DEVICE, in the window only (every headless mode stays silent and
    // never touches one). Before the UI, so its saved volumes land on a
    // running mixer. A device that will not open leaves the game silent and
    // says why; the event table, and stealth's numbers in it, are unaffected.
    {
        const std::string acl = cmdline ? cmdline : "";
        if (g_audio_table_ok && acl.find("--no-audio") == std::string::npos) {
            std::string aerr;
            const double ta = engine::startup_now_ms();
            const bool aok = g_audio.init(&g_audio_table, true, aerr);
            if (FILE* sf = std::fopen("build/startup.txt", "a")) {
                if (aok) std::fprintf(sf, "           audio: %d events, %u Hz (%.0f ms to decode)\n",
                                      g_audio_table.size(), g_audio.sample_rate(), engine::startup_now_ms() - ta);
                else std::fprintf(sf, "           audio NOT started (silent): %s\n", aerr.c_str());
                std::fclose(sf);
            }
        }
    }
    setup_ui(hwnd);
    // --profile-log: the panel open too, so its own cost is in what it measures.
    if (profile_log_s > 0.0 && g_ui.ready()) g_ui.run("profile.cycle()");
    // No UI, no menu: the start there was before it, with F6 to save.
    if (!g_ui.ready() && (g_session.front_end || g_session.want_enter)) {
        g_session.front_end = g_session.want_enter = false;
        g_snap_feet[0] = g_spawn.x;
        g_snap_feet[1] = g_spawn.ground + 0.5f;
        g_snap_feet[2] = g_spawn.z;
        g_snap_cam_dist = -1.0f;
        g_snap_walk_frames = 90;
    }
    if (g_session.want_enter) {
        std::string err;
        const Enter r = enter_session(g_world_name.empty() ? world_name() : g_world_name, g_char_name,
                                      g_session.new_world, engine::SeedGround::world_seed, err);
        if (r != Enter::Entered) {
            // Back to the menu over this world, saying why.
            g_session.front_end = true;
            g_session.message = r == Enter::Relaunch ? "that world is another seed" : err;
        }
    }
    if (g_session.front_end) {
        // The backdrop: the start, in the late afternoon, held still -- the
        // game is paused under the menu, so nothing spawns, grows or burns.
        g_paused = true;
        if (g_surv_ok) g_clock.set(16.5 * 3600.0);
        g_world.set_game_time(16.5 * 3600.0);
        g_renderer.set_time_of_day(16.5f);
        g_ui.run(g_session.join_refused ? "mainmenu.open() mainmenu.show('join')" : "mainmenu.open()");
    }
    if (g_guest) guest_begin();

    MSG msg = {};
    while (msg.message != WM_QUIT) {
        // A GPU that died ends the session rather than freezing it. Before
        // DRED the fence waits were INFINITE, so a TDR left the window
        // alive and waiting on a device that would never answer -- which is
        // what a player reports as a freeze, with nothing written down.
        // build/device_removed.txt now says what it was doing.
        if (g_renderer.device_is_lost()) {
            MessageBoxA(hwnd,
                        "The graphics device was lost (a driver reset).\n\n"
                        "build/device_removed.txt has what the GPU was doing when it went.",
                        "biomes", MB_OK | MB_ICONERROR);
            break;
        }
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
        if (world_stopped() || loading_world()) dt = 0.0;
        t += static_cast<float>(dt);
        // A night slept (sleep_now): the weather's clock jumps with it.
        if (g_clock_skip > 0.0) {
            t += static_cast<float>(g_clock_skip);
            g_clock_skip = 0.0;
        }
        engine::CpuProfile& cpu = engine::cpu_profile();
        cpu.frame_start();

        RECT cr;
        GetClientRect(hwnd, &cr);
        float w = static_cast<float>(cr.right - cr.left);
        float h = static_cast<float>(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) {
            // Put away, it still has its friends' world to run.
            if (!in_company()) continue;
            w = float(g_renderer.width());
            h = float(g_renderer.height());
            Sleep(8);
        }

        g_link_live = true;
        company_frame(float(wall_dt));
        friends_frame(float(dt));
        if (g_guest) guest_frame(float(wall_dt));
        link_frame(t, float(dt));
        bool walk_moving = false, walk_sprinting = false;
        if (world_stopped() || loading_world()) {
            // Still hand physics what streamed in: the events are this
            // frame's only (see step_window_physics).
            sync_physics_terrain();
        } else if (g_walk) {
            // The capsule moves; the camera rides it at eye height. Streaming
            // follows the camera, so this is also what keeps chunks loading
            // around the character rather than around a detached viewpoint.
            float mx = 0.0f, mz = 0.0f;
            const bool keys = !loading_blocks();
            if (keys && g_captured && GetForegroundWindow() == hwnd) {
                if (GetAsyncKeyState('W') & 0x8000) mz += 1.0f;
                if (GetAsyncKeyState('S') & 0x8000) mz -= 1.0f;
                if (GetAsyncKeyState('D') & 0x8000) mx += 1.0f;
                if (GetAsyncKeyState('A') & 0x8000) mx -= 1.0f;
            }
            if (company_scripted()) { mx = 0.0f; mz = g_script_ahead; }
            // Strafe along Camera::basis's right vector, (-cos yaw, 0, sin yaw),
            // which is what the view matrix puts on screen right. This used
            // (+cos, -sin) -- screen LEFT -- so A and D were swapped in walk
            // mode while fly mode, which uses basis(), had them right.
            const float sy = std::sin(g_camera.yaw), cy = std::cos(g_camera.yaw);
            // A jog; Shift sprints, Caps Lock (toggled) walks. A diagonal is
            // no faster than straight ahead.
            const bool swimming = g_physics.medium() == engine::Medium::Swimming;
            float sp = swimming ? kJogSpeed : jog_speed();   // physics makes a swim of it
            if (GetKeyState(VK_CAPITAL) & 1) sp = kWalkSpeed;
            // A sprint needs stamina (engine/player/survival.h); with none
            // left it is a jog until some has come back.
            const bool moving = mx != 0.0f || mz != 0.0f;
            const bool sprinting = (company_scripted() ? g_script_sprint : (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) && moving && !swimming && !g_throw.aiming() && !g_archer.on &&
                                   (!g_surv_run || g_surv.can_sprint());
            // Swimming and sprinting stand the player up; crouched is slow.
            if (swimming || (sprinting && !swing_holds_feet())) g_crouch = false;
            if (g_crouch) sp = g_stealth.tuning().crouch_speed;
            if (sprinting) sp = sprint_speed();
            walk_moving = moving;
            walk_sprinting = sprinting;
            if (abed()) abed_keys(moving || (keys && g_captured && !g_ui.typing() && (GetAsyncKeyState(VK_SPACE) & 0x8000)));
            // Committed to a swing: no stride, no sprint's cost, no turning.
            {
                const float dl = (std::max)(1.0f, std::sqrt(mx * mx + mz * mz));
                dodge_frame(float(dt), (sy * mz - cy * mx) / dl, (cy * mz + sy * mx) / dl, sp);
            }
            guard_frame(float(dt), sprinting);
            if (g_guard.up || g_archer.on) sp = (std::min)(sp, kWalkSpeed);
            if (feet_held()) { mx = mz = 0.0f; walk_moving = walk_sprinting = false; }
            const float ml = std::sqrt(mx * mx + mz * mz);
            if (ml > 1.0f) { mx /= ml; mz /= ml; }
            const float vx = (sy * mz - cy * mx) * sp;
            const float vz = (cy * mz + sy * mx) * sp;
            const bool space_key = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0 && g_captured && keys && !feet_held();
            // ABOARD A RAFT (ADR-023), Space stops piloting and stands the
            // player up on the deck -- and is not also a jump.
            const bool seated_now = raft_aboard() != nullptr;
            if (seated_now && space_key && !g_jump_was_down) raft_stand();
            const bool space = space_key && !seated_now && !g_physics.character_held();
            // A jump from the ground costs stamina, paid on the press; in the
            // water Space swims up and the swim's drain pays for it.
            bool jump = space;
            if (space && !g_jump_was_down && !swimming && g_physics.character_supported() &&
                (!g_surv_run || g_surv.stamina() * 2.0f >= jump_cost())) {
                g_ev_jumped = true;    // a jump is heard (stealth), and stands the player up
                g_shows.leapt(g_feet);
                g_crouch = false;
            }
            if (g_surv_run && !swimming) {
                if (space && !g_jump_was_down && g_physics.character_supported()) {
                    if (g_surv.spend(jump_cost())) {
                        g_jump_window = 0.25f;
                        if (g_skills_ok) train_action(engine::player::Action::Jump, g_skills.xp_jump);
                    }
                }
                jump = g_jump_window > 0.0f;
                g_jump_window -= float(dt);
            }
            g_jump_was_down = space_key;
            // Ctrl dives. Space is both jump and swim-up, so the way out of
            // the water is the key you would already be pressing.
            const float swim = keys && !g_ui.typing() && (GetAsyncKeyState(VK_CONTROL) & 0x8000) ? -1.0f : 0.0f;
            // ABOARD A RAFT (ADR-023) the keys are the raft's: A/D the
            // tiller, W/S the ladder. The body sits.
            if (raft_aboard()) {
                raft_controls(keys && g_captured && GetForegroundWindow() == hwnd);
                walk_moving = walk_sprinting = false;
            }
            // What the player is asking to walk: a raft they walk or swim
            // into is shoved (raft_frame).
            g_raft_wish[0] = raft_aboard() ? 0.0f : vx;
            g_raft_wish[1] = raft_aboard() ? 0.0f : vz;
            raft_frame(float(dt));
            const bool seated = raft_aboard() != nullptr;
            step_window_physics(float(dt), t, seated ? 0.0f : vx, seated ? 0.0f : vz, seated ? false : jump,
                                seated ? 0.0f : swim);
            cpu.lap("physics (step, terrain sync)");
            update_character(float(dt), t, vx, vz);
            cpu.lap("character animation");
        } else {
            if (!world_stopped()) raft_frame(float(dt));
            step_window_physics(float(dt), t, 0.0f, 0.0f, false, 0.0f);
            cpu.lap("physics (step, terrain sync)");
        }

        if (g_captured && GetForegroundWindow() == hwnd && !company_scripted()) {
            // Delta from the client centre, then recentre. Simpler than raw
            // input and good enough for a debug flycam.
            POINT c = {static_cast<LONG>(w) / 2, static_cast<LONG>(h) / 2};
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            const float dx = static_cast<float>(p.x - c.x);
            const float dy = static_cast<float>(p.y - c.y);
            const bool look = !loading_blocks() && !g_look_stale;   // still recentred, or the view would jump when it ends
            if (dx != 0.0f || dy != 0.0f) {
                // Minus dx: increasing yaw turns forward toward +x, and the
                // view's right vector at yaw 0 is -x (Camera::basis), so +yaw
                // turns LEFT on screen. Mouse right must decrease it.
                if (look) g_camera.look(-dx * 0.0030f, -dy * 0.0030f);
                POINT back = c;
                ClientToScreen(hwnd, &back);
                SetCursorPos(back.x, back.y);
            }
            g_look_stale = false;
            if (!g_walk && look) g_camera.update(static_cast<float>(dt));
        } else {
            g_look_stale = true;
        }
        survival_frame(float(dt), walk_moving, walk_sprinting);
        sleep_frame(float(wall_dt));   // a night in a claimed bed: the game is paused, so on the wall clock

        // BIOMES_AUTO_ORBIT=<rad/s>: turn the third-person camera round the
        // feet as a mouse would, so a stall that comes from LOOKING ABOUT can
        // be reproduced from a snapshot with no hand on the mouse.
        if (g_walk && !g_paused && frame_log_orbit != 0.0f) g_camera.yaw += float(dt) * frame_log_orbit;
        // The camera follows the character after the mouse has turned it, so
        // the orbit never lags the look by a frame.
        if (g_walk && !world_stopped()) place_walk_camera(float(dt));
        if (!g_walk) g_renderer.set_dof_ignore(0.0f);   // flying: no body in the view
        publish_character();
        cpu.lap("survival, camera, publish character");

        // Trees: colliders round the player, pieces posed by physics, crowns
        // shed and their debris aged out; then any swing, save or load the
        // window asked for this frame.
        felling_frame(g_walk ? g_feet[0] : g_camera.x, g_walk ? g_feet[2] : g_camera.z);
        cpu.lap("felling (trunk colliders, logs)");
        drops_frame(float(dt));
        thrown_frame(float(dt));
        cpu.lap("drops, corpses, gore");
        build_frame(float(dt));
        archer_frame(float(dt));
        throw_frame(float(dt));      // after the hammer's ghost: the arc is drawn as its marks are
        station_frame();
        talk_frame();
        guide_frame(float(dt));
        cpu.lap("building (ghost, lights, fuel)");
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
        if (throw_arm_busy()) g_want_chop = false;   // the arm is in the middle of a throw
        // A swing asked for in a dodge goes as it ends.
        if (g_dodge.on) { g_dodge.strike = g_dodge.strike || g_want_chop; g_want_chop = false; }
        else if (g_dodge.strike) { g_dodge.strike = false; g_want_chop = true; }
        // ... and one asked for near the end of a stagger, as that does.
        if (g_poise.staggered()) {
            g_stagger_strike = g_stagger_strike || (g_want_chop && g_poise.left <= g_surv.tuning().swing_buffer_s);
            g_want_chop = false;
        } else if (g_stagger_strike) { g_stagger_strike = false; g_want_chop = true; }
        if (g_want_chop && g_surv_run) {
            // The axe or a club: a weapon fights but fells nothing (that
            // part is land_swing's), a torch burns. Empty hands PUNCH. A hammer
            // in hand does not swing at all.
            const bool bare = bare_handed();
            if (!engine::player::swings(g_surv.hand()) && !bare) {
                g_want_chop = false;
                hud_say(throw_ready() ? "Hold the right button to aim a throw"
                                      : "Put it away to punch (1-8), or equip the axe or a club");
            } else if (g_walk && !g_surv.spend((bare ? g_surv.tuning().punch_cost : g_surv.tuning().axe_cost) *
                                               swing_stamina_mult(hand_tool()))) {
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
            start_swing(tool);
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
            hammer_dig(g_dig_fill, kDigRadii[g_dig_size]);
        }
        // F11: Zeus' bolt where the crosshair meets the generated ground, up
        // to 1.5 km off (marched against the field's height, since physics
        // only holds the ground near the player). A debug key until the
        // progression script calls it (ADR-015 decision 8's edit.crater).
        if (g_want_reload) {
            g_want_reload = false;
            // The whole of it goes to build/reload.txt -- this is a GUI
            // binary with no console, and a loader's refusal names a row
            // and will not fit on a HUD line.
            std::vector<std::string> lines;
            const int bad = reload_data(lines);
            if (FILE* lf = std::fopen("build/reload.txt", "w")) {
                for (size_t i = 0; i < lines.size(); ++i) std::fprintf(lf, "%s\n", lines[i].c_str());
                std::fclose(lf);
            }
            // One line in the game: what went in, or that something did
            // not and where to read why.
            if (bad > 0)
                std::snprintf(g_tree_msg, sizeof g_tree_msg,
                              "Reload: %d of %zu failed -- build/reload.txt", bad, lines.size());
            else if (lines.size() == 1 && lines[0].rfind("nothing", 0) == 0)
                std::snprintf(g_tree_msg, sizeof g_tree_msg, "Reload: nothing changed");
            else
                std::snprintf(g_tree_msg, sizeof g_tree_msg, "Reloaded %zu: %s", lines.size(),
                              lines.empty() ? "" : lines[0].c_str());
        }
        if (g_want_breach && g_guest) g_want_breach = false;
        if (g_want_breach) {
            g_want_breach = false;
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const engine::SeedGround& wg = g_world.ground();
            float hit = -1.0f;
            for (float s2 = 5.0f; s2 < 1500.0f; s2 += 2.0f) {
                const float x = g_camera.x + fwd[0] * s2, y = g_camera.y + fwd[1] * s2, z = g_camera.z + fwd[2] * s2;
                if (y < wg.height(x, z)) { hit = s2; break; }
            }
            if (hit < 0.0f) {
                std::snprintf(g_tree_msg, sizeof g_tree_msg, "Zeus: no ground within 1.5 km");
            } else {
                const float bx = g_camera.x + fwd[0] * hit, bz = g_camera.z + fwd[2] * hit;
                const Breach b = breach_strike(bx, bz, 90.0f, 15.0f, false);
                std::snprintf(g_tree_msg, sizeof g_tree_msg,
                              b.started ? "Zeus strikes %.0f m away: %d trees torn out, %d knocked over"
                                        : "Zeus: a crater is still landing",
                              hit, b.blast.uprooted, b.blast.knocked);
            }
        }
        cpu.lap("swing, prompt, edits");
        breach_frame();
        stealth_frame(float(dt));
        cpu.lap("stealth (light at the player)");
        audio_frame();
        nav_frame();
        cpu.lap("navmesh");
        creatures_frame(float(dt), world_stopped() || world_held() || loading_world(), w / h);
        cpu.lap("creatures (spawn, minds, move, combat)");
        loading_frame(float(wall_dt));
        if (g_want_snapshot) {
            g_want_snapshot = false;
            engine::ViewConstants sv = {};
            fill_view(g_camera, w, h, drawn_time(t), sv);
            const std::string dir = write_snapshot(sv);
            std::snprintf(g_tree_msg, sizeof g_tree_msg, dir.empty() ? "snapshot FAILED" : "snapshot %s",
                          dir.c_str());
        }
        // The session saves itself (above): on a timer of REAL time, not
        // game time -- a paused game still has things worth keeping.
        if (g_session.active && g_session.autosave_s > 0.0) {
            g_session.since_save += wall_dt;
            if (g_session.since_save >= g_session.autosave_s && !(g_surv_ok && g_surv.dead())) {
                std::string err;
                if (save_session(err)) hud_say("Saved");
                else {
                    hud_say("Autosave FAILED: " + err);
                    g_session.since_save = 0.0;   // try again a whole interval on, not every frame
                }
            }
        }
        // The backdrop turns, slowly.
        if (g_session.front_end) g_camera.yaw += float(wall_dt) * 0.012f;
        if (g_want_save || g_want_load) {
            // ADR-015 decision 10: a world folder and a character file.
            if (g_want_save) save_game();
            else load_game();
            g_want_save = g_want_load = false;
        }

        cpu.lap("saves, snapshots");
        g_ui.update(float(wall_dt));
        cpu.lap("UI update (Lua, RmlUi)");

        engine::ViewConstants view = {};
        copy_host_frame(t);
        fill_view(g_camera, w, h, drawn_time(t), view);
        g_renderer.render(view);
        g_splash = false;

        g_renderer.live_profile_tick(wall_dt);
        if (frame_log) {
            const engine::FrameStats st = g_renderer.stats();
            const engine::CpuProfile& cp = engine::cpu_profile();
            std::fprintf(frame_log, "%.3f %.2f %.2f %.2f %.2f %u %u %.3f %zu %zu %zu %zu %zu", elapsed,
                         wall_dt * 1000.0, g_camera.x, g_camera.y, g_camera.z, st.meshed_this_frame,
                         st.mesh_budget, st.mesh_ms, st.pending, st.resident, st.free_slots,
                         g_renderer.streamer().retired_keys().size(), g_renderer.streamer().held_count());
            unsigned long long moves = 0;
            for (int l = 0; l < engine::kLodCount; ++l) moves += g_renderer.streamer().ring_moves()[l];
            std::fprintf(frame_log, " %llu %llu %u %zu %llu |", (unsigned long long)g_world.dig_serial(),
                         st.brick_upload_deferrals, st.bricks_uploaded, st.chunks_invalidated, moves);
            std::vector<engine::CpuProfile::Row> top = cp.last_frame();
            std::sort(top.begin(), top.end(),
                      [](const engine::CpuProfile::Row& a, const engine::CpuProfile::Row& b) { return a.ms > b.ms; });
            for (size_t i = 0; i < top.size() && i < 4; ++i)
                std::fprintf(frame_log, " %s %.2f;", top[i].name.c_str(), top[i].ms);
            std::fputc('\n', frame_log);
            if (elapsed >= 60.0 && profile_log_s <= 0.0) { std::fclose(frame_log); frame_log = nullptr; }
        }
        if (profile_log_s > 0.0 && elapsed >= profile_log_s) {
            const engine::CpuProfile& cp = engine::cpu_profile();
            const engine::Renderer::LiveGpu& lg = g_renderer.live_gpu();
            if (FILE* pf = std::fopen("build/profile.txt", "w")) {
                std::fprintf(pf, "frame profile after %.0f s: %u x %u, vsync %s\n", elapsed, g_renderer.width(),
                             g_renderer.height(), g_renderer.vsync() ? "on" : "off");
                std::fprintf(pf, "fps %.1f, frame %.3f ms (worst %.3f); GPU %.3f ms, passes serialised %.3f ms\n\n",
                             cp.fps(), cp.frame_ms(), cp.frame_max_ms(), lg.frame_ms, lg.serial_ms);
                std::fprintf(pf, "%-48s %9s %9s\n", "CPU section", "ms", "worst");
                for (const engine::CpuProfile::Row& r : cp.rows())
                    std::fprintf(pf, "%-48s %9.3f %9.3f\n", r.name.c_str(), r.ms, r.max_ms);
                std::fprintf(pf, "\n%-48s %9s %9s\n", "GPU pass", "ms", "worst");
                for (size_t i = 0; i < lg.passes.size(); ++i)
                    std::fprintf(pf, "%-48s %9.3f %9.3f\n", lg.passes[i].first.c_str(), lg.passes[i].second.first,
                                 lg.passes[i].second.second);
                std::fclose(pf);
            }
            // And the panel as it looked, over the frame it measured.
            std::string perr;
            g_renderer.set_capture_overlay(true);
            g_renderer.capture(view, "build/profile.bmp", perr);
            g_renderer.set_capture_overlay(false);
            break;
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
                          g_world.weather_state().wind_speed, ww_significant_height(g_world.sea()),
                          g_world.weather().automatic() ? "" : " fixed",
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

    // A session saves itself on the way out, however the way out was taken
    // -- Save and quit, the window's close box, Alt+F4 -- but not after a
    // lost device, which may have left the renderer's state half written.
    if (g_session.active && !g_renderer.device_is_lost()) {
        std::string err;
        if (!save_session(err)) {
            if (FILE* ef = std::fopen("build/engine_error.txt", "a")) {
                std::fprintf(ef, "the save on quit FAILED: %s\n", err.c_str());
                std::fclose(ef);
            }
        }
    }
    company_end();
    g_far_ground.shutdown();
    g_renderer.flush();
    g_renderer.set_overlay(nullptr);
    g_ui.shutdown();
    g_audio.shutdown();
    g_map_draw.shutdown();
    copy_close();
    g_renderer.shutdown();
    g_physics.shutdown();
    // A test's hand is on the keys: it is the test that goes on from here.
    if (!g_session.relaunch.empty() && company_scripted()) { script_relaunch(g_session.relaunch); return 0; }
    // Another world, or back to the menu: this process has saved and let
    // the GPU go, and the next one starts.
    if (!g_session.relaunch.empty()) {
        g_splash = true;
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
    }
    if (!g_session.relaunch.empty() && !start_engine(g_session.relaunch)) {
        if (FILE* ef = std::fopen("build/engine_error.txt", "a")) {
            std::fprintf(ef, "could not start the engine again with: %s\n", g_session.relaunch.c_str());
            std::fclose(ef);
        }
    }
    return 0;
}

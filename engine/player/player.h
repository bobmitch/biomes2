// ---------------------------------------------------------------------------
// A PLAYER (docs/adr-036-multiplayer.md, phase 1): everything about one person in
// the world that the world has to know, in one place, so there can be several.
// main.cpp's g_me is the one at this machine.
//
// NOT here: the camera, the keys, the HUD, the sound and the drawn body, which
// belong to a machine; the clock, which is the world's (progress/world_clock.h).
//
// `surv` is saved, with the character. The rest is a moment and is not.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_PLAYER_H
#define ENGINE_PLAYER_PLAYER_H

#include "engine/conditions.h"
#include "engine/player/bow.h"
#include "engine/player/guard.h"
#include "engine/player/stealth.h"
#include "engine/player/survival.h"
#include "engine/player/swing.h"
#include "engine/player/throwing.h"
#include "engine/poise.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {
namespace player {

// The dodge under way (docs/adr-032).
struct DodgeRun {
    bool  on = false;
    float t = 0.0f, dist = 0.0f, dir[2] = {0.0f, 1.0f}, yaw = 0.0f;
    float again = 0.0f;       // before the next, s
    bool  pressed = false;    // crouch went down, not yet judged
    float want = 0.0f;        // a dodge asked for while it could not start, kept this long
    bool  strike = false;     // a swing asked for in it, for when it is over
    PlayerTuning::Dodge how;   // the load's, as it began
};

// The arm behind a throw and a thrust (docs/adr-030).
struct ThrowArm {
    float draw = 0.0f;        // 0 the arm down, 1 fully drawn: aiming
    bool  on = false;         // thrown, not yet let go
    bool  quick = false;
    int   item = -1;
    float charge = 0.0f, t = 0.0f, len = 0.0f, u0 = -1.0f;
    float follow = -1.0f, follow_s = 0.0f;   // seconds since it left the hand
    std::string move;         // of the follow-through: the hand is empty by then
};

// The conversation they are in (docs/adr-022).
struct Talk {
    bool open = false;
    std::string id;           // the conversation
    int line = 0;             // the line showing, 0-based
    uint32_t creature = 0;    // who speaks; 0 for a place
    float at[3] = {0, 0, 0};  // where the speaker stands, followed while it lives
    int player = 1;
    bool guide = false;       // Aetos Dios speaking (ADR-022 phase 4)
    float leave = 0.0f;       // how far off abandons it, if more than leave_m
};

// A body bleeding or alight (conditions.h), a player's or a creature's, and the
// fire drawn on it.
struct Afflicted {
    engine::Afflictions a;
    uint64_t serial = 0;        // whose it is: ids are handed out again
    uint32_t light = 0;         // the fire on them
    float drip = 0.0f;
    float flame = 0.0f;         // how high the fire on them stands, 0..1
    float was[3] = {0, 0, 0}, vel[3] = {0, 0, 0};
    bool flamed = false;
    uint32_t key = 0;           // the light's id, kept past it
};

struct Player {
    int   id = 1;                   // what the scripts call them (progression.h)
    std::string name;               // on their grave
    bool  on_foot = false;          // has a body: not the flying camera
    // --- the body
    float feet[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;               // its facing, Camera's convention
    float speed = 0.0f;             // horizontal, m/s
    bool  crouch = false;
    // The one at this machine is asked of physics and the camera; for anybody else:
    bool  grounded = true, swimming = false;
    float pitch = 0.0f;             // where they look, up positive
    // ON A VESSEL (build/raft.h), her id, 0 none: standing on her deck or at her tiller, and
    // where on her, and which way from her bow.
    uint32_t deck = 0;
    float deck_at[3] = {0.0f, 0.0f, 0.0f}, deck_yaw = 0.0f;
    bool  elsewhere = false;        // another machine moves them, and says so
    bool  abed = false;             // lying in a bed
    bool  hidden = false;           // they would rather not be on their friends' maps
    float walk_v[2] = {0.0f, 0.0f};     // the way last asked of physics
    float commit_v[2] = {0.0f, 0.0f};   // ... and as a swing began
    float lunge_speed = 0.0f;
    float heave = 0.0f;             // leaning on a log, 0..1
    // --- the person: health, food, the bag, what they wear, know and can do
    Survival surv;
    // --- the fight
    Swing    swing;
    Poise    poise;
    bool     stagger_strike = false;    // a swing asked for as a stagger ends
    float    flinched = 1e3f;            // seconds since a blow their poise held
    DodgeRun dodge;
    Guard    guard;                      // docs/adr-037
    BowDraw  bow;
    ThrowAim aim;
    ThrowArm arm;
    float    throw_wait = 0.0f;
    Afflicted afflicted;
    // --- as creatures find them
    Stealth stealth;
    bool    stealth_air = false;
    float   stealth_peak = 0.0f;
    // --- what they are at
    Talk talk;
    std::string station_name;
    uint32_t    station_piece = 0;
    uint32_t    chest = 0;          // the chest they have open, a piece; 0 none
    // The hotkey each thing was last thrown from, by item id (docs/adr-027).
    std::unordered_map<std::string, int> thrown_from;
    float tree_quiet = 10.0f;       // seconds since a log last hit them
    float looked[2] = {1e30f, 1e30f};   // where they last looked for sites near them
    // What the game has to tell somebody at ANOTHER machine, until there is a
    // connection to send it down (ADR-036 phase 3). The local one's is the HUD's.
    std::vector<std::string> said;
};

}  // namespace player
}  // namespace engine

#endif

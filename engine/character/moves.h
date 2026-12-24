// ---------------------------------------------------------------------------
// MOVES: animations written as DATA (game/data/moves.json, docs/adr-030).
//
// A move says where the FIST goes, which way the thing in it POINTS, how the
// torso turns and where the feet step -- not what any joint does. The animator
// (CharacterAnimator::apply_move) solves the joints for whatever body it is
// on, every frame, over whatever the legs are doing.
//
// ITS CLOCK IS `u`, and the caller's: -1 the press, 0 THE MOMENT (the blow
// landing, the thing leaving the hand), 1 the end. Gameplay owns the seconds
// (items.json impact_s, recover_s, draw_s, release_s) and maps them onto u, so
// a move cannot drift from the blow it is of, whatever either is retuned to.
//
// Vectors are [right, up, forward] of the body, metres at the kit's own size.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_MOVES_H
#define ENGINE_CHARACTER_MOVES_H

#include <string>
#include <vector>

namespace engine {

// One channel over u: a monotone cubic through its keys, so a held key holds
// and nothing overshoots. Flat before the first key and after the last.
struct MoveTrack {
    int n = 0;                  // values a key, 0 when the move has no such track
    std::vector<float> t, v;
    bool has() const { return n > 0; }
    void eval(float u, float* out) const;
};

enum MoveChannel {
    kMvHand, kMvElbow, kMvPoint, kMvThumb, kMvBalance,     // the right arm and what it holds
    kMvShoulder, kMvTwist, kMvLean, kMvSide, kMvHips,      // the torso, degrees
    kMvOffHand, kMvOffElbow,                               // the left arm
    kMvPelvis, kMvFootL, kMvFootR, kMvHeelL, kMvHeelR,     // standing still only
    kMvTravel,                                             // metres the BODY moves, by physics
    kMvChannels
};
const char* move_channel_name(int c);

struct Move {
    std::string id;
    float drawn = -0.3f;        // u of the fully drawn pose, held while aiming
    MoveTrack track[kMvChannels];
    float value(int c, float u) const { float x[3] = {0, 0, 0}; track[c].eval(u, x); return x[0]; }
    // How far the body has been carried by u.
    float travel(float u) const { return value(kMvTravel, u); }
};

struct MoveTable {
    std::vector<Move> moves;
    // A closed set of keys and tracks: a typo is refused. `error` says which.
    bool load(const std::string& path, std::string& error);
    const Move* find(const std::string& id) const;
};

// Seconds into a strike to u.
inline float strike_u(float t, float impact_s, float recover_s) {
    if (t < impact_s) return impact_s > 1e-4f ? t / impact_s - 1.0f : 0.0f;
    const float u = recover_s > 1e-4f ? (t - impact_s) / recover_s : 1.0f;
    return u > 1.0f ? 1.0f : u;
}

}  // namespace engine

#endif

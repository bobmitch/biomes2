// ---------------------------------------------------------------------------
// THE BOW (docs/adr-037 part 3): how far back the string is. Pure timing; the
// numbers are the item's `bow` block (items.h BowStats), and main.cpp's bow_frame
// has the button, the arrow and the body.
//
// HOLD the left button to draw, LET GO to loose. Under `least` of a draw there is
// nothing behind it, so it is let down and the arrow stays.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_BOW_H
#define ENGINE_PLAYER_BOW_H

namespace engine {
namespace player {

struct BowDraw {
    bool  on = false;        // an arrow on the string
    float draw = 0.0f;       // 0 at rest to 1 fully back
    int   item = -1;         // the bow it was begun with
    bool  let_go = false;    // the button came up, not yet acted on
    bool  want = false;      // pressed while the last was recovered from, and still held
    float after = -1.0f;     // seconds since one was loosed, until it is recovered from
    float after_s = 0.35f;

    void begin(int bow) { on = true; draw = 0.0f; item = bow; let_go = want = false; after = -1.0f; }
    void down() { on = false; draw = 0.0f; let_go = want = false; }
    void loosed(float recover_s) { down(); after = 0.0f; after_s = recover_s; }
    bool recovering() const { return after >= 0.0f; }
    void update(float dt, float draw_s) {
        if (after >= 0.0f && (after += dt) >= after_s) after = -1.0f;
        if (on) draw = draw + dt / draw_s < 1.0f ? draw + dt / draw_s : 1.0f;
    }
};

}  // namespace player
}  // namespace engine

#endif

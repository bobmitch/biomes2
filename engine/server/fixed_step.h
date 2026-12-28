// THE SERVER'S CLOCK (docs/adr-036-multiplayer.md, decision 2): the world is
// stepped sixty times a second whatever the frame rate, so what a creature does
// does not depend on whose machine it is done on.
//
// The steps run up to the frame's moment and AHEAD of it by less than one, and
// what is drawn is taken between the last two (`between`), at exactly that
// moment. So a game at sixty frames a second takes one step a frame and draws
// what it has just worked out, with nothing shown late.
//
// A PLAYER IS NOT STEPPED BY THIS (decision 3): their body moves with their own
// machine's frames, in the same physics world as the things that are. It meets
// them where their last step left them -- under a sixtieth of a second out, and
// at sixty frames a second not at all -- and what it does to them is an impulse,
// worth the frame's own time, which their next step turns into motion. So the
// frames between two steps add up to the shove one long frame would have given,
// and walking waits for nothing (PhysicsWorld::step_player, update_bodies).
#ifndef ENGINE_SERVER_FIXED_STEP_H
#define ENGINE_SERVER_FIXED_STEP_H

namespace engine {
namespace server {

const double kStep = 1.0 / 60.0;

class FixedStep {
public:
    // More than this behind (a quarter of a second) and the time is dropped,
    // rather than running to catch up and falling further behind for it.
    static constexpr int kMostSteps = 15;

    // How many steps this frame owes.
    int take(double dt) {
        if (dt > 0.0) owed_ += dt;
        if (owed_ > kStep * kMostSteps) owed_ = kStep * kMostSteps;
        int n = 0;
        while (owed_ > 1.0e-5) { owed_ -= kStep; ++n; }
        return n;
    }
    // Seconds the last step is ahead of the frame, 0 to one step.
    double ahead() const { return owed_ < 0.0 ? -owed_ : 0.0; }
    // Where the frame is between the step before the last (0) and the last (1).
    float between() const { return float(1.0 - ahead() / kStep); }
    void reset() { owed_ = 0.0; }

private:
    double owed_ = 0.0;
};

}  // namespace server
}  // namespace engine

#endif

// ---------------------------------------------------------------------------
// What the player hears (docs/adr-020-audio.md): miniaudio's ma_engine, the
// three buses and a pool of voices per event. No GPU and no window.
//
// miniaudio mixes on its own thread; everything here is called from the main
// thread and miniaudio's sound setters are safe against its mixer. With no
// DEVICE (a test) nothing is played: `read` pulls mixed frames instead, so a
// headless check hears exactly what a player would.
//
// The header keeps miniaudio out (it is ~97k lines): the state is behind a
// pointer.
// ---------------------------------------------------------------------------
#ifndef ENGINE_AUDIO_AUDIO_H
#define ENGINE_AUDIO_AUDIO_H

#include "engine/audio/audio_table.h"
#include "engine/audio/synth.h"

#include <cstdint>
#include <memory>
#include <string>

namespace engine {
namespace audio {

class Audio {
public:
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;

    // `device` false: no output, `read` pulls the mix (stereo, `rate` Hz).
    // Every file in the table is decoded here, so a file that will not
    // decode fails init rather than a first play.
    bool init(const AudioTable* table, bool device, std::string& err, uint32_t rate = 48000);
    void shutdown();
    bool running() const;

    // A reloaded table (F12): every voice stopped and rebuilt for it.
    bool set_table(const AudioTable* table, std::string& err);

    // The ear: where it is and which way it faces (world up is +y). The
    // camera's own basis, so left and right are the view's.
    void set_listener(const float pos[3], const float fwd[3]);

    // Plays event `ev` at `pos` (nullptr, or a non-spatial event: at the
    // listener). `gain` multiplies the row's volume, `pitch` its random pitch.
    // `now` is seconds on any steady clock, for the cooldown. False if it did
    // not start: out of range, inside its cooldown, or silent.
    // `occluded` (phase 3): 0 clear, 1 partly behind something (a low wall,
    // a trunk), 2 fully (a hill, a closed room): quieter and darker by a
    // route of its own. Only a placed world voice takes it.
    bool play(int ev, const float* pos, double now, float gain = 1.0f, float pitch = 1.0f, int occluded = 0);
    void stop_all();

    void set_bus_volume(Bus b, float v);
    float bus_volume(Bus b) const;
    void set_master(float v);
    float master() const;
    // Paused: the world and the ambience drop to a murmur, the interface not.
    void set_ducked(bool on);

    // THE ENVIRONMENT (decision 5): the beds and the rain follow `in` from
    // the next block on, easing so nothing clicks. Fires are placed voices
    // (at most kFires, nearest first; `lumens` 0 for none). A thunder roll
    // begins `delay_s` from now -- the caller's distance / 343.
    static const int kFires = 4;
    void set_ambience(const AmbienceInput& in);
    // The biomes' own recordings: how much of each of the table's loops is
    // wanted here, 0..1 (`n` of them; the rain's are set_ambience's). Call it
    // before set_ambience, which applies the shelter round the ear to both.
    void set_soundscapes(const float* level, int n);
    // A PLACED loop (LoopDef::placed), heard from `pos` at `level` 0..1 and over: a hull
    // through the water. kPlaced of each loop at once, a slot kept by whoever asks.
    static const int kPlaced = 2;
    void set_placed(int loop, int slot, const float pos[3], float level);
    void set_fires(const float pos[][3], const float* lumens, int n, const float* muffle = nullptr);
    // THE SPACE ROUND THE EAR (phase 3): `cutoff_hz` on everything but the
    // interface (under water ~450, open 20000), and the room's reverb --
    // `wet` 0..1 its level, `room` 0..1 its size, `damp` 0..1 how dull.
    struct Environment { float cutoff_hz = 20000.0f; float wet = 0.0f; float room = 0.5f; float damp = 0.5f; };
    void set_environment(const Environment& env);
    void thunder(float distance_m, float delay_s);
    int thunder_queued() const;

    // No device only: mix `frames` stereo frames into `out` (2 floats each).
    uint64_t read(float* out, uint64_t frames);
    uint32_t sample_rate() const;
    // How many voices are playing now, all events.
    int playing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}  // namespace audio
}  // namespace engine

#endif

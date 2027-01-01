// ---------------------------------------------------------------------------
// The sound EVENTS (docs/adr-020-audio.md decision 3): game/data/audio.json.
//
// A row is an event -- a thing that happened and makes a noise -- the way a
// particle kind is a row: the engine names events, never files, and a new
// sound is a row and no code. A row carries what is PLAYED (files, volume,
// pitch, distances, bus) and, where creatures can hear it, what is HEARD:
// `db`, the source level at 1 m that the stealth model raises its spike to.
// ONE TABLE for both is the point -- what the player hears and what a satyr
// hears cannot drift apart.
//
// No device, no miniaudio: a headless test loads it and reads it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_AUDIO_AUDIO_TABLE_H
#define ENGINE_AUDIO_AUDIO_TABLE_H

#include <string>
#include <vector>

namespace engine {
namespace player { struct StealthTuning; }
namespace audio {

// Where a voice is mixed. World and ambience go through the environment
// (phase 3: occlusion, reverb, underwater); the interface never does.
enum class Bus { World = 0, Ambience = 1, Ui = 2 };
constexpr int kBusCount = 3;

struct EventDef {
    std::string id;
    std::vector<std::string> files;   // under the table's root (assets/audio/)
    float db = -1.0f;                 // what creatures hear, dB at 1 m; < 0: nothing
    float volume = 1.0f;              // linear, what is PLAYED
    float pitch_lo = 1.0f, pitch_hi = 1.0f;
    float min_m = 1.0f, max_m = 40.0f;   // full level inside min_m, silent past max_m
    float cooldown_s = 0.0f;          // a second play sooner than this is dropped
    int   voices = 4;                 // at most this many at once; the oldest is stolen
    Bus   bus = Bus::World;
    bool  spatial = true;             // false: at the listener, no panning
};

// A RECORDING that loops while the world asks for it: the rain's two, and a
// biome's own ambience (a biome's row in archetypes.json names one with
// `soundscape`, so which biome sounds like what is data).
struct LoopDef {
    std::string id;
    std::string file;
    float volume = 1.0f;   // linear; recordings come at very different levels
    float fade_s = 2.0f;   // how much of its end is laid over its beginning
    bool  placed = false;  // heard from somewhere (a hull through the water: Audio::set_placed)
};
// The loops the engine itself asks for by name.
constexpr const char* kLoopRainLight = "rain_light";
constexpr const char* kLoopRainHeavy = "rain_heavy";

class AudioTable {
public:
    // Reads `path`; every file named must exist under `root`. A table that
    // fails is REFUSED whole with the reason in `err` (an unknown key, a
    // missing file, a duplicate id, an event stealth reads with no `db`):
    // a typo must never become a sound that silently does not play.
    bool load(const std::string& path, const std::string& root, std::string& err);

    int find(const std::string& id) const;   // -1 if none
    int size() const { return int(events.size()); }
    const EventDef& operator[](int i) const { return events[size_t(i)]; }
    const std::string& root() const { return root_; }
    std::string path_of(const std::string& file) const { return root_ + "/" + file; }

    std::vector<EventDef> events;
    std::vector<LoopDef> loops;
    int find_loop(const std::string& id) const;   // -1 if none
    float wind_volume = 1.0f, surf_volume = 1.0f;   // the `synth` block

private:
    std::string root_;
};

// The events the stealth model raises its spikes from. The table must carry
// a `db` on each (load refuses it otherwise), and these copy them into the
// tuning, which is the ONLY place the spike levels come from.
struct StealthEvents { const char* jump; const char* land; const char* swing; const char* punch; const char* dig; };
constexpr StealthEvents kStealthEvents = {"jump", "land", "axe_swing", "punch", "dig"};
// Each biome's loop (an index into `t.loops`, -1 none), in the biomes' own
// order, from archetypes.json's `soundscape` keys. False and `err` on a name
// the table has no loop for.
bool load_soundscapes(const AudioTable& t, const std::string& archetypes, std::vector<int>& out, std::string& err);
void apply_to_stealth(const AudioTable& t, player::StealthTuning& s);

}  // namespace audio
}  // namespace engine

#endif

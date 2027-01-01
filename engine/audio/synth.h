// ---------------------------------------------------------------------------
// The environment (docs/adr-020-audio.md decision 5): wind, surf, fire and
// thunder SYNTHESISED live from the numbers the world already has -- the gust
// at the ear, the sea's height, a fire's lumens, a strike's distance -- so
// they follow the weather exactly and never loop. The RAIN and each biome's
// own ambience are RECORDINGS, looped (LoopBed); the rain was synthesised
// until 2027-01-01.
//
// Plain C++, no miniaudio: each bed renders float frames into a buffer, so a
// test can render one directly and audio.cpp wraps it as a data source. The
// main thread sets TARGETS (atomics); the mixer thread eases every parameter
// towards its target per block, so a gust or a wall never clicks.
// ---------------------------------------------------------------------------
#ifndef ENGINE_AUDIO_SYNTH_H
#define ENGINE_AUDIO_SYNTH_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace engine {
namespace audio {

// What the world gives the beds, once a frame (main.cpp's ambience_input).
struct AmbienceInput {
    float wind = 0.0f;       // m/s at the ear: the mean times the gust field there
    float gust = 0.0f;       // 0..1 how gusty (the swell of the wind's level)
    float rain = 0.0f;       // 0..1 now
    float canopy = 0.0f;     // 0..1 trees round the ear (leaves in the wind)
    float roof = 0.0f;       // 0..1 something built over the ear (rain on boards)
    float open = 1.0f;       // 0..1 how much of the outside reaches the ear
    float surf = 0.0f;       // 0..~1.3 how near and how big the breaking sea is
    float swell_s = 8.0f;    // s between breakers
    float under = 0.0f;      // 0..1 the ear is under water (phase 3)
};

// --- small DSP pieces -------------------------------------------------------
struct Rng {
    uint32_t s = 0x2545F491u;
    float white() {   // -1..1
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return float(s >> 8) * (2.0f / 16777216.0f) - 1.0f;
    }
    float uni() { return 0.5f * (white() + 1.0f); }   // 0..1
};

// Paul Kellet's economy pink noise: -3 dB/octave, what wind and surf are made of.
struct Pink {
    float b0 = 0, b1 = 0, b2 = 0;
    float next(Rng& r) {
        const float w = r.white();
        b0 = 0.99765f * b0 + w * 0.0990460f;
        b1 = 0.96300f * b1 + w * 0.2965164f;
        b2 = 0.57000f * b2 + w * 1.0526913f;
        return (b0 + b1 + b2 + w * 0.1848f) * 0.25f;
    }
};

// Brown noise: integrated white, leaking so it cannot wander off.
struct Brown {
    float y = 0;
    float next(Rng& r) { y = 0.996f * y + 0.02f * r.white(); return y * 3.5f; }
};

// A state-variable filter (Chamberlin): low, band and high at once, tunable
// per sample without recomputing coefficients.
struct Svf {
    float lp = 0, bp = 0;
    float f = 0.1f, q = 1.0f;   // f = 2 sin(pi fc / fs), q = 1/Q
    void tune(float fc, float fs, float Q);
    float band(float x) { const float hp = x - lp - q * bp; bp += f * hp; lp += f * bp; return bp; }
    float low(float x)  { band(x); return lp; }
    float high(float x) { const float hp = x - lp - q * bp; bp += f * hp; lp += f * bp; return hp; }
};

// One-pole low-pass, for easing and for darkening.
struct OnePole {
    float y = 0, a = 0.0f;
    void tune(float fc, float fs);
    float next(float x) { y += a * (x - y); return y; }
};

// A parameter the main thread sets and the mixer eases towards.
struct Param {
    std::atomic<float> target{0.0f};
    float now = 0.0f;
    void set(float v) { target.store(v, std::memory_order_relaxed); }
    // Towards the target with a time constant of `tau` seconds over `dt`.
    float step(float dt, float tau);
};

// A short decaying burst: a crackle, a bubble.
struct Burst {
    float amp = 0, decay = 0, phase = 0, inc = 0;   // a decaying sine at `inc`, plus noise
    float noise = 0;
    bool  alive() const { return amp > 1e-4f; }
};

// --- the beds ---------------------------------------------------------------
// Each renders interleaved float frames (`ch` channels) at `fs` Hz, ADDING
// nothing: it writes. Silent when its inputs are zero, so a bed that is not
// wanted costs a few multiplies.
class WindBed {
public:
    explicit WindBed(float fs) : fs_(fs) { rng_[1].s = 0x9E3779B9u; }
    void set(const AmbienceInput& in);
    void render(float* out, int frames, int ch);
private:
    float fs_;
    Param speed_, gust_, open_, canopy_;
    Rng rng_[2];
    Pink pink_[2];
    Brown rumble_[2];
    Svf body_[2], leaf_[2];
    OnePole rlp_[2];
    float lfo_ = 0, lfo_target_ = 1, lfo_t_ = 0;   // the slow swell of a gusty wind
    float flutter_ = 0, flutter_target_ = 0, flutter_t_ = 0;
};

// A RECORDING looped for ever: interleaved stereo frames that somebody else
// owns (audio.cpp decodes them and has already crossfaded the end into the
// beginning, so wrapping is seamless). Its level and its muffle are eased; at
// nothing it is silent, costs nothing and holds its place.
class LoopBed {
public:
    LoopBed(float fs, const int16_t* frames, uint32_t n, uint32_t at = 0) : fs_(fs), data_(frames), n_(n), at_(at) {}
    void set(float level, float muffle) { level_.set(level); muffle_.set(muffle); }
    void render(float* out, int frames, int ch);
private:
    float fs_;
    const int16_t* data_;
    uint32_t n_, at_;
    Param level_, muffle_;
    OnePole dull_[2];
};

// Lays the last `fade` frames of a recording over its first and drops them
// from the end, at equal power: what is left wraps without a seam, whatever
// silence the encoder put at either end. Returns the frames left.
uint32_t close_loop(std::vector<float>& stereo, uint32_t fade);

// How much of what falls or sings OUTSIDE reaches the ear, and how dull: in
// the open all of it; under something built, never less than a part of it --
// through the boards -- and muffled; down a cave none.
struct Outside { float level = 1.0f, muffle = 0.0f; };
Outside outside_at_ear(const AmbienceInput& in);

// The rain's two recordings by how hard it falls (0..1): the light one alone
// in a drizzle, handing over at equal power to the heavy one in a downpour.
void rain_mix(float rain, float& light, float& heavy);

// How near the breaking sea is: whole within a few metres of the waterline,
// gone by kSurfReach, on the land side and the sea side alike.
constexpr float kSurfReach = 45.0f;
float surf_near(float shore_m);

class SurfBed {
public:
    explicit SurfBed(float fs) : fs_(fs) { rng_.s = 0xC0FFEE11u; }
    void set(const AmbienceInput& in);
    void render(float* out, int frames, int ch);
private:
    float fs_;
    Param surf_, open_, period_;
    Rng rng_;
    Brown brown_[2];
    Pink pink_[2];
    Svf wash_[2];
    OnePole dark_[2];
    float t_ = 0.0f;            // seconds into this breaker
    float len_ = 8.0f;          // this breaker's length
    float size_ = 1.0f;         // this breaker's size, varied
};

// A fire, mono (it is placed in the world): crackle and a low roar, as big
// as its lumens say.
class FireVoice {
public:
    explicit FireVoice(float fs, uint32_t seed) : fs_(fs) { rng_.s = seed | 1u; }
    void set_size(float lumens);   // 0: silent
    // Behind something solid (phase 3's occlusion): 0 clear, 1 the crackle
    // gone to a dull roar. Its own filter, since a synthesised voice can
    // muffle itself where a sample would need rerouting.
    void set_muffle(float m) { muffle_.set(m); }
    void render(float* out, int frames);
private:
    float fs_;
    Param size_, muffle_;
    OnePole mf_[2];
    Rng rng_;
    Brown roar_;
    Svf roar_f_, pop_f_;
    static const int kPops = 8;
    Burst pop_[kPops];
};

// Thunder, mono and not placed (it comes from everywhere): rumbles queued
// with a DELAY -- distance over the speed of sound -- each darker and longer
// the further it was.
class ThunderVoice {
public:
    explicit ThunderVoice(float fs) : fs_(fs) { rng_.s = 0x7A11CE5Du; }
    void post(float distance_m, float delay_s);
    void render(float* out, int frames);
    int queued() const;
private:
    struct Roll {
        double start = 0;       // seconds on this voice's own clock
        float dist = 0, gain = 0, len = 0;
        Svf f;
        OnePole env;
        float bump_t = 0, bump = 1, bump_target = 1;
    };
    float fs_;
    double clock_ = 0;          // seconds rendered
    Rng rng_;
    Brown brown_;
    mutable std::mutex m_;
    std::vector<Roll> pending_; // posted, not yet begun (under m_)
    std::vector<Roll> live_;    // the mixer's own
};

// Under water (phase 3): the world above goes to a murmur through the
// environment filter, and this is what fills the ear -- a low pressure
// rumble that swells slowly, and now and then a bubble rising past.
class UnderwaterBed {
public:
    explicit UnderwaterBed(float fs) : fs_(fs) { rng_.s = 0xB0BB1E5u; }
    void set(const AmbienceInput& in) { under_.set(in.under); }
    void render(float* out, int frames, int ch);
private:
    float fs_;
    Param under_;
    Rng rng_;
    Brown brown_[2];
    OnePole lp_[2];
    float swell_ = 1.0f, swell_target_ = 1.0f, swell_t_ = 0.0f;
    Burst bubble_[4];
    float bubble_sweep_[4] = {};
};

constexpr float kSpeedOfSound = 343.0f;

}  // namespace audio
}  // namespace engine

#endif

#include "engine/audio/synth.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace audio {

namespace {
const float kPi = 3.14159265f;
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
float smooth01(float x) { x = clampf(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }

// Start a burst: a decaying sine at `hz` (and some noise), amplitude `amp`,
// falling to 1/e over `tau` seconds.
void start_burst(Burst& b, float fs, float hz, float amp, float tau, float noise) {
    b.amp = amp;
    b.decay = std::exp(-1.0f / ((std::max)(tau, 1e-4f) * fs));
    b.phase = 0.0f;
    b.inc = 2.0f * kPi * hz / fs;
    b.noise = noise;
}
float burst_sample(Burst& b, Rng& r) {
    if (!b.alive()) return 0.0f;
    const float s = b.amp * (std::sin(b.phase) * (1.0f - b.noise) + r.white() * b.noise);
    b.phase += b.inc;
    b.amp *= b.decay;
    return s;
}
}  // namespace

void Svf::tune(float fc, float fs, float Q) {
    fc = clampf(fc, 20.0f, fs / 6.0f);   // the Chamberlin form is stable below fs/6
    f = 2.0f * std::sin(kPi * fc / fs);
    q = 1.0f / (std::max)(Q, 0.5f);
}

void OnePole::tune(float fc, float fs) { a = 1.0f - std::exp(-2.0f * kPi * fc / fs); }

float Param::step(float dt, float tau) {
    const float t = target.load(std::memory_order_relaxed);
    now += (t - now) * (1.0f - std::exp(-dt / (std::max)(tau, 1e-3f)));
    return now;
}

// --- wind -------------------------------------------------------------------
// Pink noise through a band-pass whose centre rises with the speed (a breeze
// sighs low, a gale roars and whistles higher), swelling slowly by the
// gustiness; a rumble under it past 8 m/s; and LEAVES -- bright, fluttering
// noise -- where trees stand round the ear. All of it scaled by how much of
// the outside reaches the ear.
void WindBed::set(const AmbienceInput& in) {
    speed_.set(in.wind);
    gust_.set(in.gust);
    open_.set(in.open);
    canopy_.set(in.canopy);
}

void WindBed::render(float* out, int frames, int ch) {
    const float dt = float(frames) / fs_;
    const float w0 = speed_.now, o0 = open_.now, c0 = canopy_.now;
    const float w = speed_.step(dt, 0.35f), g = gust_.step(dt, 1.0f), o = open_.step(dt, 0.25f),
                c = canopy_.step(dt, 1.0f);
    const float lvl0 = clampf(std::pow((std::max)(w0, 0.0f) / 18.0f, 1.5f), 0.0f, 1.6f) * o0;
    const float lvl1 = clampf(std::pow((std::max)(w, 0.0f) / 18.0f, 1.5f), 0.0f, 1.6f) * o;
    const float rum0 = clampf((w0 - 8.0f) / 12.0f, 0.0f, 1.0f) * o0, rum1 = clampf((w - 8.0f) / 12.0f, 0.0f, 1.0f) * o;
    const float leaf0 = c0 * clampf(w0 / 8.0f, 0.0f, 1.5f) * o0, leaf1 = c * clampf(w / 8.0f, 0.0f, 1.5f) * o;
    if (lvl0 + lvl1 + leaf0 + leaf1 < 1e-5f) {
        for (int i = 0; i < frames * ch; ++i) out[i] = 0.0f;
        return;
    }
    for (int k = 0; k < 2; ++k) {
        body_[k].tune((std::min)(180.0f + 38.0f * w, 1300.0f) * (k ? 1.07f : 1.0f), fs_, 0.9f);
        leaf_[k].tune(3600.0f * (k ? 1.1f : 1.0f), fs_, 0.8f);
        rlp_[k].tune(110.0f, fs_);
    }
    const float lfo_a = 1.0f - std::exp(-1.0f / (0.8f * fs_));
    const float fl_a = 1.0f - std::exp(-1.0f / (0.02f * fs_));
    for (int i = 0; i < frames; ++i) {
        const float t = float(i) / float(frames);
        // The slow swell: a new level every 1.5-4 s, as deep as it is gusty.
        lfo_t_ -= 1.0f / fs_;
        if (lfo_t_ <= 0.0f) {
            lfo_t_ = 1.5f + 2.5f * rng_[0].uni();
            lfo_target_ = 1.0f + g * (rng_[0].uni() * 1.3f - 0.7f);
        }
        lfo_ += (lfo_target_ - lfo_) * lfo_a;
        // The leaves' flutter: a new level every 40-120 ms.
        flutter_t_ -= 1.0f / fs_;
        if (flutter_t_ <= 0.0f) {
            flutter_t_ = 0.04f + 0.08f * rng_[1].uni();
            flutter_target_ = 0.25f + 0.75f * rng_[1].uni();
        }
        flutter_ += (flutter_target_ - flutter_) * fl_a;
        const float lvl = lerpf(lvl0, lvl1, t) * (std::max)(lfo_, 0.1f);
        const float rum = lerpf(rum0, rum1, t) * (std::max)(lfo_, 0.1f);
        const float leaf = lerpf(leaf0, leaf1, t) * flutter_;
        float s[2];
        for (int k = 0; k < 2; ++k) {
            const float n = pink_[k].next(rng_[k]);
            s[k] = body_[k].band(n) * lvl * 0.9f + rlp_[k].next(rumble_[k].next(rng_[k])) * rum * 0.5f +
                   leaf_[k].band(rng_[k].white()) * leaf * 0.12f;
        }
        if (ch == 1) out[i] = 0.5f * (s[0] + s[1]);
        else { out[i * ch] = s[0]; out[i * ch + 1] = s[1]; for (int c2 = 2; c2 < ch; ++c2) out[i * ch + c2] = 0.0f; }
    }
}

// --- rain -------------------------------------------------------------------
// Out in it: a bright hiss and scattered sharp drops. Under something built:
// a duller drumming on the boards, and the hiss fades. Under trees after the
// rain: slow fat drips off the leaves. How much reaches the ear is the
// openness, except the roof's own drumming, which is right overhead.
void RainBed::set(const AmbienceInput& in) {
    rain_.set(in.rain);
    open_.set(in.open);
    roof_.set(in.roof);
    drip_.set(in.drip);
    canopy_.set(in.canopy);
}

void RainBed::render(float* out, int frames, int ch) {
    const float dt = float(frames) / fs_;
    const float r = rain_.step(dt, 0.6f), o = open_.step(dt, 0.25f), f = roof_.step(dt, 0.25f),
                d = drip_.step(dt, 2.0f), c = canopy_.step(dt, 1.0f);
    const float outside = std::pow(r, 0.7f) * o * (1.0f - 0.85f * f);
    const float boards = std::pow(r, 0.8f) * f;
    const float drips = d * c * o;
    bool any = outside + boards + drips > 1e-5f;
    for (int k = 0; k < kDrops && !any; ++k) any = drop_[k].alive();
    if (!any) {
        for (int i = 0; i < frames * ch; ++i) out[i] = 0.0f;
        return;
    }
    for (int k = 0; k < 2; ++k) {
        hiss_[k].tune(5200.0f * (k ? 1.08f : 1.0f), fs_, 0.6f);
        board_[k].tune(850.0f * (k ? 1.1f : 1.0f), fs_, 0.7f);
    }
    // Drops a second: sharp ones outside, dull ones on the roof, drips.
    const float rate_out = 70.0f * outside, rate_roof = 45.0f * boards, rate_drip = 7.0f * drips;
    const float p_out = rate_out / fs_, p_roof = rate_roof / fs_, p_drip = rate_drip / fs_;
    for (int i = 0; i < frames; ++i) {
        float s[2] = {0.0f, 0.0f};
        for (int k = 0; k < 2; ++k) {
            s[k] += hiss_[k].band(rng_.white()) * outside * 0.22f;
            s[k] += board_[k].band(rng_.white()) * boards * 0.16f;
        }
        const float u = rng_.uni();
        int kind = -1;
        if (u < p_out) kind = 0;
        else if (u < p_out + p_roof) kind = 1;
        else if (u < p_out + p_roof + p_drip) kind = 2;
        if (kind >= 0) {
            int slot = 0;
            for (int k = 0; k < kDrops; ++k)
                if (!drop_[k].alive()) { slot = k; break; }
            const float a = rng_.uni();
            if (kind == 0) start_burst(drop_[slot], fs_, 2500.0f + 3500.0f * rng_.uni(), 0.05f + 0.18f * a * a, 0.004f + 0.006f * rng_.uni(), 0.5f);
            else if (kind == 1) start_burst(drop_[slot], fs_, 380.0f + 800.0f * rng_.uni(), 0.06f + 0.16f * a * a, 0.012f + 0.016f * rng_.uni(), 0.35f);
            else start_burst(drop_[slot], fs_, 300.0f + 600.0f * rng_.uni(), 0.08f + 0.2f * a, 0.025f + 0.02f * rng_.uni(), 0.2f);
            drop_ch_[slot] = rng_.uni() < 0.5f ? 0 : 1;
        }
        for (int k = 0; k < kDrops; ++k) {
            if (!drop_[k].alive()) continue;
            const float v = burst_sample(drop_[k], rng_);
            s[drop_ch_[k]] += v * 0.75f;
            s[1 - drop_ch_[k]] += v * 0.35f;
        }
        if (ch == 1) out[i] = 0.5f * (s[0] + s[1]);
        else { out[i * ch] = s[0]; out[i * ch + 1] = s[1]; for (int c2 = 2; c2 < ch; ++c2) out[i * ch + c2] = 0.0f; }
    }
}

// --- surf -------------------------------------------------------------------
// The sea breaking on the shore: a deep rumble that never stops and, a
// breaker at a time, a wash that rises, crashes brighter and drains away.
// Breakers come at the swell's period, each a little longer or shorter and
// bigger or smaller than the last.
void SurfBed::set(const AmbienceInput& in) {
    surf_.set(in.surf);
    open_.set(in.open);
    period_.set(in.swell_s);
}

void SurfBed::render(float* out, int frames, int ch) {
    const float dt = float(frames) / fs_;
    const float s0 = surf_.now * open_.now;
    const float sv = surf_.step(dt, 1.5f), ov = open_.step(dt, 0.25f), per = period_.step(dt, 3.0f);
    const float s1 = clampf(sv, 0.0f, 1.5f) * ov;
    if (s0 + s1 < 1e-5f) {
        for (int i = 0; i < frames * ch; ++i) out[i] = 0.0f;
        return;
    }
    for (int k = 0; k < 2; ++k) dark_[k].tune(320.0f, fs_);
    for (int i = 0; i < frames; ++i) {
        t_ += 1.0f / fs_;
        if (t_ >= len_) {
            t_ = 0.0f;
            len_ = (std::max)(per, 3.0f) * (0.8f + 0.45f * rng_.uni());
            size_ = 0.6f + 0.7f * rng_.uni();
        }
        const float x = t_ / len_;
        const float e = x < 0.22f ? smooth01(x / 0.22f) : std::exp(-(x - 0.22f) * 4.5f);
        const float env = 0.3f + 0.7f * size_ * e;
        if ((i & 63) == 0)
            for (int k = 0; k < 2; ++k) wash_[k].tune((380.0f + 1100.0f * e) * (k ? 1.06f : 1.0f), fs_, 0.7f);
        const float lvl = lerpf(s0, s1, float(i) / float(frames));
        float s[2];
        for (int k = 0; k < 2; ++k)
            s[k] = (dark_[k].next(brown_[k].next(rng_)) * 0.55f + wash_[k].band(pink_[k].next(rng_)) * 0.8f * e) * env * lvl;
        if (ch == 1) out[i] = 0.5f * (s[0] + s[1]);
        else { out[i * ch] = s[0]; out[i * ch + 1] = s[1]; for (int c2 = 2; c2 < ch; ++c2) out[i * ch + c2] = 0.0f; }
    }
}

// --- fire -------------------------------------------------------------------
void FireVoice::set_size(float lumens) { size_.set((std::max)(lumens, 0.0f) / 1500.0f); }

void FireVoice::render(float* out, int frames) {
    const float dt = float(frames) / fs_;
    const float sz = size_.step(dt, 0.3f);
    // The square root would hold an eased-out fire at an audible murmur for
    // seconds (sqrt of a small number is not small): under a candle's worth
    // it is out.
    const float lvl = sz < 0.004f ? 0.0f : clampf(std::sqrt(sz), 0.0f, 1.5f);
    bool any = lvl > 1e-4f;
    for (int k = 0; k < kPops && !any; ++k) any = pop_[k].alive();
    if (!any) {
        for (int i = 0; i < frames; ++i) out[i] = 0.0f;
        return;
    }
    roar_f_.tune(240.0f, fs_, 0.7f);
    // The muffle: clear is 16 kHz, fully behind something 700 Hz, and 0.45
    // of the level -- the numbers the sampled voices' routes use.
    const float mu = clampf(muffle_.step(dt, 0.15f), 0.0f, 1.0f);
    mf_[0].tune(16000.0f * std::pow(700.0f / 16000.0f, mu), fs_);
    mf_[1].a = mf_[0].a;
    const float mgain = 1.0f - 0.55f * mu;
    // A campfire crackles about 20 times a second, a candle hardly at all.
    const float p = (4.0f + 18.0f * clampf(sz, 0.0f, 1.5f)) * (lvl > 1e-4f ? 1.0f : 0.0f) / fs_;
    for (int i = 0; i < frames; ++i) {
        float s = roar_f_.low(roar_.next(rng_)) * lvl * 0.35f;
        if (rng_.uni() < p) {
            int slot = 0;
            for (int k = 0; k < kPops; ++k)
                if (!pop_[k].alive()) { slot = k; break; }
            const float a = rng_.uni();
            // Mostly small ticks, now and then a loud snap.
            const float amp = lvl * (0.04f + 0.3f * a * a * a * a);
            start_burst(pop_[slot], fs_, 1400.0f + 3600.0f * rng_.uni(), amp, 0.0015f + 0.003f * rng_.uni(), 0.7f);
        }
        for (int k = 0; k < kPops; ++k) s += burst_sample(pop_[k], rng_);
        out[i] = mf_[1].next(mf_[0].next(s)) * mgain;
    }
}

// --- under water --------------------------------------------------------------
void UnderwaterBed::render(float* out, int frames, int ch) {
    const float dt = float(frames) / fs_;
    const float u0 = under_.now, u1 = under_.step(dt, 0.15f);
    bool any = u0 + u1 > 1e-4f;
    for (int k = 0; k < 4 && !any; ++k) any = bubble_[k].alive();
    if (!any) {
        for (int i = 0; i < frames * ch; ++i) out[i] = 0.0f;
        return;
    }
    for (int k = 0; k < 2; ++k) lp_[k].tune(170.0f * (k ? 1.1f : 1.0f), fs_);
    const float sw_a = 1.0f - std::exp(-1.0f / (1.2f * fs_));
    const float p_bubble = 0.8f * u1 / fs_;
    for (int i = 0; i < frames; ++i) {
        swell_t_ -= 1.0f / fs_;
        if (swell_t_ <= 0.0f) { swell_t_ = 2.0f + 3.0f * rng_.uni(); swell_target_ = 0.6f + 0.8f * rng_.uni(); }
        swell_ += (swell_target_ - swell_) * sw_a;
        const float u = lerpf(u0, u1, float(i) / float(frames));
        if (rng_.uni() < p_bubble) {
            for (int k = 0; k < 4; ++k)
                if (!bubble_[k].alive()) {
                    start_burst(bubble_[k], fs_, 300.0f + 300.0f * rng_.uni(), 0.05f + 0.06f * rng_.uni(), 0.05f, 0.0f);
                    bubble_sweep_[k] = 1.0f + 2.5f / fs_;   // the pitch rises as it goes
                    break;
                }
        }
        float b = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (!bubble_[k].alive()) continue;
            bubble_[k].inc *= bubble_sweep_[k];
            b += burst_sample(bubble_[k], rng_);
        }
        float s[2];
        for (int k = 0; k < 2; ++k) s[k] = lp_[k].next(brown_[k].next(rng_)) * 0.6f * u * swell_ + b * 0.6f;
        if (ch == 1) out[i] = 0.5f * (s[0] + s[1]);
        else { out[i * ch] = s[0]; out[i * ch + 1] = s[1]; for (int c2 = 2; c2 < ch; ++c2) out[i * ch + c2] = 0.0f; }
    }
}

// --- thunder ----------------------------------------------------------------
void ThunderVoice::post(float distance_m, float delay_s) {
    Roll r;
    r.dist = (std::max)(distance_m, 1.0f);
    r.gain = 1.4f / (1.0f + r.dist / 600.0f);
    r.len = 2.5f + r.dist / 700.0f;
    r.f.tune(120.0f + 3200.0f / (1.0f + r.dist / 450.0f), fs_, 0.8f);
    r.env.tune(6.0f, fs_);
    std::lock_guard<std::mutex> lk(m_);
    // Relative to the mixer's clock as it stands: `start` is filled in when
    // the mixer takes it, from the delay carried in `start` meanwhile.
    r.start = -double(delay_s) - 1.0;   // < 0 marks "not yet anchored"; -1 so a delay of 0 is still negative
    pending_.push_back(r);
}

int ThunderVoice::queued() const {
    std::lock_guard<std::mutex> lk(m_);
    return int(pending_.size());
}

void ThunderVoice::render(float* out, int frames) {
    if (m_.try_lock()) {
        for (Roll& r : pending_) {
            r.start = clock_ + (-r.start - 1.0);
            live_.push_back(r);
        }
        pending_.clear();
        m_.unlock();
    }
    if (live_.empty()) {
        for (int i = 0; i < frames; ++i) out[i] = 0.0f;
        clock_ += double(frames) / fs_;
        return;
    }
    const float bump_a = 1.0f - std::exp(-1.0f / (0.12f * fs_));
    for (int i = 0; i < frames; ++i) {
        const double now = clock_ + double(i) / fs_;
        const float n = brown_.next(rng_);
        const float w = rng_.white();
        float s = 0.0f;
        for (Roll& r : live_) {
            const float t = float(now - r.start);
            if (t < 0.0f) continue;
            // The rolling: the rumble's level wanders as the sound arrives
            // from different lengths of the channel.
            r.bump_t -= 1.0f / fs_;
            if (r.bump_t <= 0.0f) {
                r.bump_t = 0.15f + 0.35f * rng_.uni();
                r.bump_target = 0.35f + 1.0f * rng_.uni();
            }
            r.bump += (r.bump_target - r.bump) * bump_a;
            const float att = 0.02f + r.dist / 8000.0f;
            const float env = t < att ? t / att : std::exp(-(t - att) * 3.0f / r.len);
            s += r.f.low(n) * r.gain * env * r.bump * 2.2f;
            // A near strike CRACKS before it rolls.
            if (r.dist < 900.0f) s += w * r.gain * std::exp(-t / 0.035f) * (1.0f - r.dist / 900.0f) * 0.6f;
        }
        out[i] = s;
    }
    clock_ += double(frames) / fs_;
    live_.erase(std::remove_if(live_.begin(), live_.end(),
                               [&](const Roll& r) { return clock_ - r.start > double(r.len) * 1.8 + 0.5; }),
                live_.end());
}

}  // namespace audio
}  // namespace engine

#include "engine/audio/audio.h"

#include "miniaudio.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace engine {
namespace audio {

namespace {

// A voice: one ma_sound, bound to one file of its event. It lives behind a
// pointer because miniaudio's node graph holds its address.
struct Voice {
    std::unique_ptr<ma_sound> snd;
    int file = -1;
    uint64_t order = 0;   // when it last started, for stealing the oldest
};

struct EventState {
    std::vector<Voice> voices;
    double last_play = -1e30;
    int last_file = -1;
};

}  // namespace

struct Audio::Impl {
    ma_engine engine;
    bool engine_ok = false;
    bool device = false;
    ma_sound_group bus[kBusCount];
    bool bus_ok[kBusCount] = {false, false, false};
    float bus_vol[kBusCount] = {1.0f, 1.0f, 1.0f};
    float master = 1.0f;
    bool ducked = false;
    const AudioTable* table = nullptr;
    std::vector<EventState> ev;
    uint64_t order = 0;
    uint32_t rng = 0x9E3779B9u;
    float listener[3] = {0.0f, 0.0f, 0.0f};

    float rand01() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return float(rng >> 8) * (1.0f / 16777216.0f);
    }

    void apply_bus(int b) {
        if (!bus_ok[b]) return;
        const bool world = b != int(Bus::Ui);
        ma_sound_group_set_volume(&bus[b], bus_vol[b] * (ducked && world ? 0.25f : 1.0f));
    }

    // One voice of event `e` bound to file `f`, configured from the row.
    bool make_voice(int e, int f, Voice& v, std::string& err) {
        const EventDef& d = (*table)[e];
        v.snd.reset(new ma_sound);
        const std::string path = table->path_of(d.files[size_t(f)]);
        // DECODE: into memory once (the resource manager shares the data
        // between every voice of the file), so a play never touches disk.
        const ma_result r = ma_sound_init_from_file(&engine, path.c_str(), MA_SOUND_FLAG_DECODE,
                                                    &bus[int(d.bus)], nullptr, v.snd.get());
        if (r != MA_SUCCESS) {
            v.snd.reset();
            err = "cannot decode " + path + " (" + ma_result_description(r) + ")";
            return false;
        }
        v.file = f;
        ma_sound* s = v.snd.get();
        ma_sound_set_spatialization_enabled(s, d.spatial ? MA_TRUE : MA_FALSE);
        if (d.spatial) {
            ma_sound_set_attenuation_model(s, ma_attenuation_model_inverse);
            ma_sound_set_rolloff(s, 1.0f);
            ma_sound_set_min_distance(s, d.min_m);
            ma_sound_set_max_distance(s, d.max_m);
            ma_sound_set_doppler_factor(s, 0.0f);   // one-shots: no velocity to speak of
        }
        return true;
    }

    void drop_voices() {
        for (EventState& s : ev)
            for (Voice& v : s.voices)
                if (v.snd) {
                    ma_sound_uninit(v.snd.get());
                    v.snd.reset();
                }
        ev.clear();
    }

    bool build_voices(std::string& err) {
        drop_voices();
        ev.resize(size_t(table->size()));
        // One voice per file up front: every file is decoded (and so proved)
        // at init, and the first play of each never waits on a decode.
        for (int e = 0; e < table->size(); ++e)
            for (int f = 0; f < int((*table)[e].files.size()); ++f) {
                Voice v;
                if (!make_voice(e, f, v, err)) return false;
                ev[size_t(e)].voices.push_back(std::move(v));
            }
        return true;
    }
};

Audio::Audio() : p_(new Impl) {}
Audio::~Audio() { shutdown(); }

bool Audio::init(const AudioTable* table, bool device, std::string& err, uint32_t rate) {
    shutdown();
    Impl& p = *p_;
    p.table = table;
    p.device = device;
    ma_engine_config cfg = ma_engine_config_init();
    cfg.listenerCount = 1;
    cfg.channels = 2;
    cfg.sampleRate = rate;
    if (!device) cfg.noDevice = MA_TRUE;
    const ma_result r = ma_engine_init(&cfg, &p.engine);
    if (r != MA_SUCCESS) {
        err = std::string("ma_engine_init: ") + ma_result_description(r);
        return false;
    }
    p.engine_ok = true;
    ma_engine_listener_set_world_up(&p.engine, 0, 0.0f, 1.0f, 0.0f);
    for (int b = 0; b < kBusCount; ++b) {
        if (ma_sound_group_init(&p.engine, 0, nullptr, &p.bus[b]) != MA_SUCCESS) {
            err = "ma_sound_group_init failed";
            shutdown();
            return false;
        }
        p.bus_ok[b] = true;
        p.apply_bus(b);
    }
    ma_engine_set_volume(&p.engine, p.master);
    if (!p.build_voices(err)) {
        shutdown();
        return false;
    }
    return true;
}

void Audio::shutdown() {
    Impl& p = *p_;
    if (!p.engine_ok) return;
    p.drop_voices();
    for (int b = 0; b < kBusCount; ++b)
        if (p.bus_ok[b]) {
            ma_sound_group_uninit(&p.bus[b]);
            p.bus_ok[b] = false;
        }
    ma_engine_uninit(&p.engine);
    p.engine_ok = false;
}

bool Audio::running() const { return p_->engine_ok; }

bool Audio::set_table(const AudioTable* table, std::string& err) {
    Impl& p = *p_;
    if (!p.engine_ok) return false;
    const AudioTable* old = p.table;
    p.table = table;
    if (p.build_voices(err)) return true;
    // The old table back, so a bad reload leaves the game sounding as it did.
    p.table = old;
    std::string ignore;
    p.build_voices(ignore);
    return false;
}

void Audio::set_listener(const float pos[3], const float fwd[3]) {
    Impl& p = *p_;
    for (int i = 0; i < 3; ++i) p.listener[i] = pos[i];
    if (!p.engine_ok) return;
    ma_engine_listener_set_position(&p.engine, 0, pos[0], pos[1], pos[2]);
    ma_engine_listener_set_direction(&p.engine, 0, fwd[0], fwd[1], fwd[2]);
}

bool Audio::play(int e, const float* pos, double now, float gain, float pitch) {
    Impl& p = *p_;
    if (!p.engine_ok || !p.table || e < 0 || e >= p.table->size()) return false;
    const EventDef& d = (*p.table)[e];
    EventState& st = p.ev[size_t(e)];
    const float vol = d.volume * gain;
    if (vol <= 0.0f) return false;
    if (now - st.last_play < double(d.cooldown_s)) return false;
    const bool placed = d.spatial && pos;
    if (placed) {
        const float dx = pos[0] - p.listener[0], dy = pos[1] - p.listener[1], dz = pos[2] - p.listener[2];
        if (dx * dx + dy * dy + dz * dz > d.max_m * d.max_m) return false;   // nobody is near enough
    }
    // A file at random, never the one just played (when there is a choice).
    const int nf = int(d.files.size());
    int f = nf > 1 ? int(p.rand01() * float(nf)) % nf : 0;
    if (nf > 1 && f == st.last_file) f = (f + 1 + int(p.rand01() * float(nf - 1))) % nf;
    // A free voice on that file; else a new one under the cap; else steal
    // the event's oldest.
    int playing = 0;
    Voice* use = nullptr;
    for (Voice& v : st.voices) {
        if (!v.snd) continue;
        const bool busy = ma_sound_is_playing(v.snd.get()) != 0;
        playing += busy ? 1 : 0;
        if (!busy && v.file == f && !use) use = &v;
    }
    std::string err;
    if (playing >= d.voices || !use) {
        if (playing < d.voices) {
            Voice v;
            if (!p.make_voice(e, f, v, err)) return false;
            st.voices.push_back(std::move(v));
            use = &st.voices.back();
        } else {
            Voice* oldest = nullptr;
            for (Voice& v : st.voices)
                if (v.snd && ma_sound_is_playing(v.snd.get()) && (!oldest || v.order < oldest->order)) oldest = &v;
            if (!oldest) return false;
            ma_sound_stop(oldest->snd.get());
            if (oldest->file != f) {
                ma_sound_uninit(oldest->snd.get());
                if (!p.make_voice(e, f, *oldest, err)) return false;
            }
            use = oldest;
        }
    }
    ma_sound* s = use->snd.get();
    const float span = d.pitch_hi - d.pitch_lo;
    ma_sound_set_pitch(s, (d.pitch_lo + span * p.rand01()) * pitch);
    ma_sound_set_volume(s, vol);
    if (d.spatial) {
        if (placed) {
            ma_sound_set_positioning(s, ma_positioning_absolute);
            ma_sound_set_position(s, pos[0], pos[1], pos[2]);
        } else {
            // At the listener: relative, at its own position.
            ma_sound_set_positioning(s, ma_positioning_relative);
            ma_sound_set_position(s, 0.0f, 0.0f, 0.0f);
        }
    }
    ma_sound_seek_to_pcm_frame(s, 0);
    ma_sound_start(s);
    use->order = ++p.order;
    st.last_play = now;
    st.last_file = f;
    return true;
}

void Audio::stop_all() {
    for (EventState& s : p_->ev)
        for (Voice& v : s.voices)
            if (v.snd) ma_sound_stop(v.snd.get());
}

void Audio::set_bus_volume(Bus b, float v) {
    p_->bus_vol[int(b)] = (std::max)(0.0f, v);
    p_->apply_bus(int(b));
}
float Audio::bus_volume(Bus b) const { return p_->bus_vol[int(b)]; }

void Audio::set_master(float v) {
    p_->master = (std::max)(0.0f, v);
    if (p_->engine_ok) ma_engine_set_volume(&p_->engine, p_->master);
}
float Audio::master() const { return p_->master; }

void Audio::set_ducked(bool on) {
    if (p_->ducked == on) return;
    p_->ducked = on;
    for (int b = 0; b < kBusCount; ++b) p_->apply_bus(b);
}

uint64_t Audio::read(float* out, uint64_t frames) {
    Impl& p = *p_;
    if (!p.engine_ok || p.device) return 0;
    ma_uint64 got = 0;
    ma_engine_read_pcm_frames(&p.engine, out, frames, &got);
    return got;
}

uint32_t Audio::sample_rate() const {
    return p_->engine_ok ? ma_engine_get_sample_rate(&p_->engine) : 0;
}

int Audio::playing() const {
    int n = 0;
    for (const EventState& s : p_->ev)
        for (const Voice& v : s.voices)
            if (v.snd && ma_sound_is_playing(v.snd.get())) ++n;
    return n;
}

}  // namespace audio
}  // namespace engine

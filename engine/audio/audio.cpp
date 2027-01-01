#include "engine/audio/audio.h"

#include "miniaudio.h"
#include "extras/nodes/ma_reverb_node/verblib.h"

#include <atomic>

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

// A synthesised bed as a miniaudio data source: the base miniaudio needs
// first, then which bed and its format. It never ends -- a bed with nothing
// to say renders silence -- so the sound playing it is started once.
enum class BedKind { Wind, Loop, Surf, Fire, Thunder, Under };

// --- THE ENVIRONMENT CHAIN (phase 3) ----------------------------------------
// Two small nodes of our own rather than miniaudio's filter and reverb
// nodes, for one reason: their parameters are changed from the MAIN thread
// every frame, and both of miniaudio's recompute filter state in the
// caller's thread while the mixer may be inside them. Here the main thread
// only stores a target in an atomic, and the node eases towards it on the
// mixer's own thread, block by block.

// A 12 dB/octave low-pass (two one-poles), its cutoff eased. Above 17 kHz it
// is a straight copy, so an open world is not coloured at all.
struct LpNode {
    ma_node_base base;
    std::atomic<float> target{20000.0f};
    float now = 20000.0f;
    float fs = 48000.0f;
    float y1[2] = {0, 0}, y2[2] = {0, 0};
};
void lp_process(ma_node* node, const float** in, ma_uint32* nin, float** out, ma_uint32* nout) {
    LpNode* n = reinterpret_cast<LpNode*>(node);
    (void)nin;
    const ma_uint32 frames = *nout;
    const float dt = float(frames) / n->fs;
    const float t = n->target.load(std::memory_order_relaxed);
    // Eased in the log of the frequency, over about 80 ms.
    const float k = 1.0f - std::exp(-dt / 0.08f);
    n->now = std::exp(std::log(n->now) + (std::log((std::max)(t, 20.0f)) - std::log(n->now)) * k);
    const float* x = in[0];
    float* y = out[0];
    if (n->now >= 17000.0f) {
        for (ma_uint32 i = 0; i < frames * 2; ++i) y[i] = x[i];
        n->y1[0] = n->y2[0] = x[frames * 2 - 2];
        n->y1[1] = n->y2[1] = x[frames * 2 - 1];
        return;
    }
    const float a = 1.0f - std::exp(-2.0f * 3.14159265f * n->now / n->fs);
    for (ma_uint32 i = 0; i < frames; ++i)
        for (int c = 0; c < 2; ++c) {
            n->y1[c] += a * (x[i * 2 + c] - n->y1[c]);
            n->y2[c] += a * (n->y1[c] - n->y2[c]);
            y[i * 2 + c] = n->y2[c];
        }
}
ma_node_vtable g_lp_vtable = {lp_process, nullptr, 1, 1, 0};

// THE ENVIRONMENT NODE: the low-pass (under water) and the room's reverb in
// ONE node, out = lp(x) + wet x reverb(lp(x)). It was a splitter feeding a
// dry path and a reverb node, and miniaudio pulled the splitter's input once
// per OUTPUT, so everything upstream played at twice the rate -- found by
// thunder arriving after 1 s where its distance said 2. One input and one
// output cannot do that. Freeverb is verblib (public domain), its size,
// damping and level eased here on the mixer's thread; with no room to speak
// of it is skipped, which outdoors is most of the time.
struct EnvNode {
    ma_node_base base;
    LpNode lp;            // its state only: lp_process's arithmetic is reused below
    verblib verb;
    std::atomic<float> t_wet{0.0f}, t_room{0.5f}, t_damp{0.5f};
    float wet = 0.0f, room = 0.5f, damp = 0.5f;
    float fs = 48000.0f;
    bool cold = true;
    float tmp[2 * 1024];
};
void env_process(ma_node* node, const float** in, ma_uint32* nin, float** out, ma_uint32* nout) {
    EnvNode* e = reinterpret_cast<EnvNode*>(node);
    e->lp.fs = e->fs;
    lp_process(reinterpret_cast<ma_node*>(&e->lp), in, nin, out, nout);   // the low-pass, into out
    const ma_uint32 frames = *nout;
    const float dt = float(frames) / e->fs;
    const float k = 1.0f - std::exp(-dt / 0.25f);
    const float tw = e->t_wet.load(std::memory_order_relaxed), tr = e->t_room.load(std::memory_order_relaxed),
                td = e->t_damp.load(std::memory_order_relaxed);
    e->wet += (tw - e->wet) * k;
    const float room0 = e->room, damp0 = e->damp;
    e->room += (tr - e->room) * k;
    e->damp += (td - e->damp) * k;
    if (e->wet < 1e-4f && tw < 1e-4f) { e->cold = true; return; }
    if (e->cold || std::fabs(e->room - room0) > 1e-4f) verblib_set_room_size(&e->verb, e->room);
    if (e->cold || std::fabs(e->damp - damp0) > 1e-4f) verblib_set_damping(&e->verb, e->damp);
    verblib_set_wet(&e->verb, e->wet);
    e->cold = false;
    float* y = out[0];
    for (ma_uint32 done = 0; done < frames;) {
        const ma_uint32 n = (std::min)(frames - done, ma_uint32(1024));
        verblib_process(&e->verb, y + done * 2, e->tmp, n);
        for (ma_uint32 i = 0; i < n * 2; ++i) y[done * 2 + i] += e->tmp[i];
        done += n;
    }
}
// Continuous: a reverb's tail must ring on after its input stops.
ma_node_vtable g_env_vtable = {env_process, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

template <class N>
ma_result init_node(ma_engine* e, N* n, ma_node_vtable* vt) {
    static const ma_uint32 ch[1] = {2};
    ma_node_config c = ma_node_config_init();
    c.vtable = vt;
    c.pInputChannels = ch;
    c.pOutputChannels = ch;
    n->fs = float(ma_engine_get_sample_rate(e));
    return ma_node_init(ma_engine_get_node_graph(e), &c, nullptr, &n->base);
}
struct BedSource {
    ma_data_source_base base;
    BedKind kind;
    void* bed;
    ma_uint32 channels;
    ma_uint32 rate;
};

ma_result bed_read(ma_data_source* ds, void* out, ma_uint64 frames, ma_uint64* got) {
    BedSource* b = static_cast<BedSource*>(ds);
    float* o = static_cast<float*>(out);
    // In blocks, so a bed's parameter easing steps at a steady rate however
    // the mixer slices its reads.
    ma_uint64 done = 0;
    while (done < frames) {
        const int n = int((std::min)(frames - done, ma_uint64(512)));
        float* p = o + done * b->channels;
        switch (b->kind) {
        case BedKind::Wind: static_cast<engine::audio::WindBed*>(b->bed)->render(p, n, int(b->channels)); break;
        case BedKind::Loop: static_cast<engine::audio::LoopBed*>(b->bed)->render(p, n, int(b->channels)); break;
        case BedKind::Surf: static_cast<engine::audio::SurfBed*>(b->bed)->render(p, n, int(b->channels)); break;
        case BedKind::Fire: static_cast<engine::audio::FireVoice*>(b->bed)->render(p, n); break;
        case BedKind::Thunder: static_cast<engine::audio::ThunderVoice*>(b->bed)->render(p, n); break;
        case BedKind::Under: static_cast<engine::audio::UnderwaterBed*>(b->bed)->render(p, n, int(b->channels)); break;
        }
        done += ma_uint64(n);
    }
    if (got) *got = frames;
    return MA_SUCCESS;
}
ma_result bed_seek(ma_data_source*, ma_uint64) { return MA_SUCCESS; }
ma_result bed_format(ma_data_source* ds, ma_format* fmt, ma_uint32* ch, ma_uint32* rate, ma_channel* map, size_t cap) {
    BedSource* b = static_cast<BedSource*>(ds);
    if (fmt) *fmt = ma_format_f32;
    if (ch) *ch = b->channels;
    if (rate) *rate = b->rate;
    if (map) ma_channel_map_init_standard(ma_standard_channel_map_default, map, cap, b->channels);
    return MA_SUCCESS;
}
ma_result bed_cursor(ma_data_source*, ma_uint64* c) { if (c) *c = 0; return MA_NOT_IMPLEMENTED; }
ma_result bed_length(ma_data_source*, ma_uint64* l) { if (l) *l = 0; return MA_NOT_IMPLEMENTED; }
ma_data_source_vtable g_bed_vtable = {bed_read, bed_seek, bed_format, bed_cursor, bed_length, nullptr, 0};

// A bed and the sound that plays it.
struct Bed {
    std::unique_ptr<BedSource> src;
    std::unique_ptr<ma_sound> snd;
};

// A looped recording, decoded and its ends joined, and the bed reading it.
struct Loop {
    std::string path;
    float fade_s = 0.0f;
    std::shared_ptr<std::vector<int16_t> > pcm;   // stereo; shared across a reload
    std::unique_ptr<engine::audio::LoopBed> bed;
    Bed snd;
    float want = 0.0f;   // set_soundscapes
    // ... or a placed one's voices (set_placed), which then has no bed of its own.
    std::unique_ptr<engine::audio::LoopBed> at[engine::audio::Audio::kPlaced];
    Bed at_snd[engine::audio::Audio::kPlaced];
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
    // The environment (decision 5).
    std::unique_ptr<engine::audio::WindBed> wind;
    std::unique_ptr<engine::audio::SurfBed> surf;
    std::unique_ptr<engine::audio::ThunderVoice> thunder;
    std::unique_ptr<engine::audio::FireVoice> fire[Audio::kFires];
    std::unique_ptr<engine::audio::UnderwaterBed> under;
    static const int kWindBed = 0, kSurfBed = 1, kFireBed = 3;
    std::vector<Bed> beds;   // wind, surf, thunder, the fires, then under water
    std::vector<Loop> loops; // the table's, in its order

    // The environment chain (phase 3): the world and ambience buses, and two
    // OCCLUDED routes (each through its own fixed low-pass), all into the
    // ENVIRONMENT node (the low-pass under water, and the room's reverb added
    // to what passes), and so to the endpoint. The interface goes straight to
    // the endpoint and is never coloured.
    ma_sound_group occl[2];               // partly and fully behind something
    bool occl_ok[2] = {false, false};
    std::unique_ptr<LpNode> occl_lp[2];
    std::unique_ptr<EnvNode> env;
    bool nodes_ok = false;

    bool build_chain(std::string& err) {
        ma_node* endpoint = ma_engine_get_endpoint(&engine);
        env.reset(new EnvNode);
        if (!verblib_initialize(&env->verb, (unsigned long)ma_engine_get_sample_rate(&engine), 2)) { err = "verblib"; return false; }
        verblib_set_dry(&env->verb, 0.0f);
        verblib_set_wet(&env->verb, 0.0f);
        verblib_set_width(&env->verb, 1.0f);
        if (init_node(&engine, env.get(), &g_env_vtable) != MA_SUCCESS) { err = "the environment node"; return false; }
        const float occl_cut[2] = {1800.0f, 650.0f};
        for (int i = 0; i < 2; ++i) {
            occl_lp[i].reset(new LpNode);
            occl_lp[i]->target = occl_cut[i];
            occl_lp[i]->now = occl_cut[i];
            if (init_node(&engine, occl_lp[i].get(), &g_lp_vtable) != MA_SUCCESS) { err = "an occlusion filter"; return false; }
            if (ma_sound_group_init(&engine, 0, nullptr, &occl[i]) != MA_SUCCESS) { err = "an occlusion group"; return false; }
            occl_ok[i] = true;
            ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&occl[i]), 0, &occl_lp[i]->base, 0);
            ma_node_attach_output_bus(&occl_lp[i]->base, 0, &env->base, 0);
        }
        ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&bus[int(Bus::World)]), 0, &env->base, 0);
        ma_node_attach_output_bus(reinterpret_cast<ma_node*>(&bus[int(Bus::Ambience)]), 0, &env->base, 0);
        ma_node_attach_output_bus(&env->base, 0, endpoint, 0);
        nodes_ok = true;
        return true;
    }

    void drop_chain() {
        for (int i = 0; i < 2; ++i)
            if (occl_ok[i]) { ma_sound_group_uninit(&occl[i]); occl_ok[i] = false; }
        if (env && nodes_ok) ma_node_uninit(&env->base, nullptr);
        for (int i = 0; i < 2; ++i)
            if (occl_lp[i] && nodes_ok) ma_node_uninit(&occl_lp[i]->base, nullptr);
        nodes_ok = false;
        env.reset();
        occl_lp[0].reset();
        occl_lp[1].reset();
    }

    bool add_bed(BedKind kind, void* bed, ma_uint32 channels, bool spatial, std::string& err) {
        Bed b;
        if (!make_bed(kind, bed, channels, spatial, b, err)) return false;
        beds.push_back(std::move(b));
        return true;
    }

    bool make_bed(BedKind kind, void* bed, ma_uint32 channels, bool spatial, Bed& b, std::string& err) {
        b.src.reset(new BedSource);
        b.src->kind = kind;
        b.src->bed = bed;
        b.src->channels = channels;
        b.src->rate = ma_engine_get_sample_rate(&engine);
        ma_data_source_config dc = ma_data_source_config_init();
        dc.vtable = &g_bed_vtable;
        if (ma_data_source_init(&dc, &b.src->base) != MA_SUCCESS) { err = "a bed's data source"; return false; }
        b.snd.reset(new ma_sound);
        if (ma_sound_init_from_data_source(&engine, &b.src->base, 0, &bus[int(Bus::Ambience)], b.snd.get()) != MA_SUCCESS) {
            ma_data_source_uninit(&b.src->base);
            err = "a bed's sound";
            return false;
        }
        ma_sound_set_spatialization_enabled(b.snd.get(), spatial ? MA_TRUE : MA_FALSE);
        if (spatial) {
            ma_sound_set_attenuation_model(b.snd.get(), ma_attenuation_model_inverse);
            ma_sound_set_min_distance(b.snd.get(), 1.5f);
            ma_sound_set_max_distance(b.snd.get(), 30.0f);
            ma_sound_set_doppler_factor(b.snd.get(), 0.0f);
        }
        ma_sound_start(b.snd.get());
        return true;
    }

    static void drop_bed(Bed& b) {
        if (!b.snd) return;
        ma_sound_uninit(b.snd.get());
        ma_data_source_uninit(&b.src->base);
        b.snd.reset();
        b.src.reset();
    }

    // The whole recording into memory, its end crossfaded over its start.
    bool decode_loop(const std::string& path, float fade_s, std::vector<int16_t>& out, std::string& err) {
        const ma_uint32 rate = ma_engine_get_sample_rate(&engine);
        ma_decoder_config dc = ma_decoder_config_init(ma_format_f32, 2, rate);
        ma_uint64 n = 0;
        void* mem = nullptr;
        const ma_result r = ma_decode_file(path.c_str(), &dc, &n, &mem);
        if (r != MA_SUCCESS || n < 64 || n > 0x7FFFFFFFu) {
            if (mem) ma_free(mem, nullptr);
            err = "cannot decode " + path + " (" + ma_result_description(r) + ")";
            return false;
        }
        const float* f = static_cast<const float*>(mem);
        std::vector<float> s(f, f + size_t(n) * 2);
        ma_free(mem, nullptr);
        engine::audio::close_loop(s, ma_uint32(fade_s * float(rate)));
        out.resize(s.size());
        for (size_t i = 0; i < s.size(); ++i)
            out[i] = int16_t(std::lround((std::max)(-1.0f, (std::min)(s[i], 1.0f)) * 32767.0f));
        return true;
    }

    void drop_loops() {
        for (Loop& l : loops) { drop_bed(l.snd); for (Bed& b : l.at_snd) drop_bed(b); }   // off the mixer before its samples go
        loops.clear();
    }

    // The table's loops. The new set is decoded before the old one goes, and
    // a file already decoded is not decoded again.
    bool build_loops(std::string& err) {
        std::vector<Loop> fresh;
        for (const LoopDef& d : table->loops) {
            Loop l;
            l.path = table->path_of(d.file);
            l.fade_s = d.fade_s;
            for (const Loop& o : loops)
                if (o.path == l.path && o.fade_s == l.fade_s) l.pcm = o.pcm;
            if (!l.pcm) {
                l.pcm.reset(new std::vector<int16_t>);
                if (!decode_loop(l.path, l.fade_s, *l.pcm, err)) return false;
            }
            fresh.push_back(std::move(l));
        }
        drop_loops();
        loops = std::move(fresh);
        const float fs = float(ma_engine_get_sample_rate(&engine));
        for (size_t i = 0; i < loops.size(); ++i) {
            Loop& l = loops[i];
            if (table->loops[i].placed) {
                const uint32_t n = uint32_t(l.pcm->size() / 2);
                for (int k = 0; k < Audio::kPlaced; ++k) {
                    // Two at once are at different places in it, or they would sound as one.
                    l.at[k].reset(new engine::audio::LoopBed(fs, l.pcm->data(), n, uint32_t(uint64_t(n) * uint64_t(k) / Audio::kPlaced)));
                    if (!make_bed(BedKind::Loop, l.at[k].get(), 1, true, l.at_snd[k], err)) return false;
                    ma_sound_set_min_distance(l.at_snd[k].snd.get(), 5.0f);
                    ma_sound_set_max_distance(l.at_snd[k].snd.get(), 80.0f);
                }
                continue;
            }
            l.bed.reset(new engine::audio::LoopBed(fs, l.pcm->data(), uint32_t(l.pcm->size() / 2)));
            if (!make_bed(BedKind::Loop, l.bed.get(), 2, false, l.snd, err)) return false;
        }
        return true;
    }

    void apply_synth_volumes() {
        if (beds.empty() || !table) return;
        ma_sound_set_volume(beds[size_t(kWindBed)].snd.get(), table->wind_volume);
        ma_sound_set_volume(beds[size_t(kSurfBed)].snd.get(), table->surf_volume);
    }

    bool build_beds(std::string& err) {
        const float fs = float(ma_engine_get_sample_rate(&engine));
        wind.reset(new engine::audio::WindBed(fs));
        surf.reset(new engine::audio::SurfBed(fs));
        thunder.reset(new engine::audio::ThunderVoice(fs));
        if (!add_bed(BedKind::Wind, wind.get(), 2, false, err) || !add_bed(BedKind::Surf, surf.get(), 2, false, err) ||
            !add_bed(BedKind::Thunder, thunder.get(), 1, false, err))
            return false;
        for (int i = 0; i < Audio::kFires; ++i) {
            fire[i].reset(new engine::audio::FireVoice(fs, 0xF14E0000u + uint32_t(i) * 7919u));
            if (!add_bed(BedKind::Fire, fire[i].get(), 1, true, err)) return false;
        }
        under.reset(new engine::audio::UnderwaterBed(fs));
        return add_bed(BedKind::Under, under.get(), 2, false, err);
    }

    void drop_beds() {
        drop_loops();
        for (Bed& b : beds) drop_bed(b);
        beds.clear();
    }

    float rand01() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return float(rng >> 8) * (1.0f / 16777216.0f);
    }

    void apply_bus(int b) {
        if (!bus_ok[b]) return;
        const bool world = b != int(Bus::Ui);
        const float v = bus_vol[b] * (ducked && world ? 0.25f : 1.0f);
        ma_sound_group_set_volume(&bus[b], v);
        // The occluded routes are the world bus's too.
        if (b == int(Bus::World))
            for (int i = 0; i < 2; ++i)
                if (occl_ok[i]) ma_sound_group_set_volume(&occl[i], v);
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
    }
    if (!p.build_chain(err)) {
        shutdown();
        return false;
    }
    for (int b = 0; b < kBusCount; ++b) p.apply_bus(b);
    ma_engine_set_volume(&p.engine, p.master);
    if (!p.build_voices(err) || !p.build_beds(err) || !p.build_loops(err)) {
        shutdown();
        return false;
    }
    p.apply_synth_volumes();
    return true;
}

void Audio::shutdown() {
    Impl& p = *p_;
    if (!p.engine_ok) return;
    p.drop_beds();
    p.drop_voices();
    p.drop_chain();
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
    if (p.build_voices(err) && p.build_loops(err)) { p.apply_synth_volumes(); return true; }
    // The old table back, so a bad reload leaves the game sounding as it did.
    p.table = old;
    std::string ignore;
    p.build_voices(ignore);
    p.build_loops(ignore);
    p.apply_synth_volumes();
    return false;
}

void Audio::set_listener(const float pos[3], const float fwd[3]) {
    Impl& p = *p_;
    for (int i = 0; i < 3; ++i) p.listener[i] = pos[i];
    if (!p.engine_ok) return;
    ma_engine_listener_set_position(&p.engine, 0, pos[0], pos[1], pos[2]);
    ma_engine_listener_set_direction(&p.engine, 0, fwd[0], fwd[1], fwd[2]);
}

bool Audio::play(int e, const float* pos, double now, float gain, float pitch, int occluded) {
    Impl& p = *p_;
    if (!p.engine_ok || !p.table || e < 0 || e >= p.table->size()) return false;
    const EventDef& d = (*p.table)[e];
    EventState& st = p.ev[size_t(e)];
    // Behind something: quieter, and through the route's low-pass. Only a
    // placed world voice; the interface and anything at the ear never are.
    const int route = (d.bus == Bus::World && d.spatial && pos) ? (std::max)(0, (std::min)(occluded, 2)) : 0;
    const float vol = d.volume * gain * (route == 1 ? 0.75f : route == 2 ? 0.45f : 1.0f);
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
    if (d.bus == Bus::World) {
        ma_node* to = route == 0 ? reinterpret_cast<ma_node*>(&p.bus[int(Bus::World)])
                                 : reinterpret_cast<ma_node*>(&p.occl[route - 1]);
        ma_node_attach_output_bus(reinterpret_cast<ma_node*>(s), 0, to, 0);
    }
    ma_sound_seek_to_pcm_frame(s, 0);
    ma_sound_start(s);
    use->order = ++p.order;
    st.last_play = now;
    st.last_file = f;
    return true;
}

void Audio::set_ambience(const AmbienceInput& in) {
    Impl& p = *p_;
    if (!p.engine_ok) return;
    p.wind->set(in);
    p.surf->set(in);
    p.under->set(in);
    // The recordings, each at its own level, as the ear's shelter lets them in.
    const Outside o = outside_at_ear(in);
    float light, heavy;
    rain_mix(in.rain, light, heavy);
    for (size_t i = 0; i < p.loops.size(); ++i) {
        const LoopDef& d = p.table->loops[i];
        if (!p.loops[i].bed) continue;   // placed
        const float want = d.id == kLoopRainLight ? light : d.id == kLoopRainHeavy ? heavy : p.loops[i].want;
        p.loops[i].bed->set(want * d.volume * o.level, o.muffle);
    }
}

void Audio::set_soundscapes(const float* level, int n) {
    for (size_t i = 0; i < p_->loops.size(); ++i) p_->loops[i].want = int(i) < n ? level[i] : 0.0f;
}

void Audio::set_placed(int loop, int slot, const float pos[3], float level) {
    Impl& p = *p_;
    if (!p.engine_ok || loop < 0 || size_t(loop) >= p.loops.size() || slot < 0 || slot >= kPlaced || !p.loops[size_t(loop)].at[slot]) return;
    Loop& l = p.loops[size_t(loop)];
    l.at[slot]->set(level * p.table->loops[size_t(loop)].volume, 0.0f);
    if (level > 0.0f) ma_sound_set_position(l.at_snd[slot].snd.get(), pos[0], pos[1], pos[2]);
}

void Audio::set_environment(const Environment& env) {
    Impl& p = *p_;
    if (!p.engine_ok || !p.nodes_ok) return;
    p.env->lp.target.store(env.cutoff_hz, std::memory_order_relaxed);
    p.env->t_wet.store((std::max)(0.0f, (std::min)(env.wet, 1.0f)), std::memory_order_relaxed);
    p.env->t_room.store((std::max)(0.0f, (std::min)(env.room, 0.98f)), std::memory_order_relaxed);
    p.env->t_damp.store((std::max)(0.0f, (std::min)(env.damp, 1.0f)), std::memory_order_relaxed);
}

void Audio::set_fires(const float pos[][3], const float* lumens, int n, const float* muffle) {
    Impl& p = *p_;
    if (!p.engine_ok) return;
    for (int i = 0; i < kFires; ++i) {
        const bool on = i < n && lumens[i] > 0.0f;
        p.fire[i]->set_size(on ? lumens[i] : 0.0f);
        p.fire[i]->set_muffle(on && muffle ? muffle[i] : 0.0f);
        if (on) ma_sound_set_position(p.beds[size_t(Impl::kFireBed + i)].snd.get(), pos[i][0], pos[i][1], pos[i][2]);
    }
}

void Audio::thunder(float distance_m, float delay_s) {
    if (p_->engine_ok) p_->thunder->post(distance_m, delay_s);
}

int Audio::thunder_queued() const { return p_->engine_ok ? p_->thunder->queued() : 0; }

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

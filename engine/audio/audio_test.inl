// --audio-test (docs/adr-020-audio.md decision 7): the sound layer with NO
// DEVICE -- miniaudio mixes into memory and the test reads the frames, so it
// hears exactly what a player would. A. what the event table refuses, on
// tables it writes itself (and the sound files, which it synthesises);
// B. the mix: left and right are the VIEW's, distance attenuates, the range,
// the cooldown, the voice cap, the buses and the pause duck; C. ONE TABLE:
// an event's db is what stealth raises its spike to; D. the shipping table
// loads and every file in it decodes, its looped RECORDINGS (rain, the
// biomes' own) are heard when asked for, and the spikes it gives stealth are
// the levels items.json used to carry; E. items.json refuses a spike key
// left behind. That the GAME POSTS its sounds is asserted by the callers'
// own modes (--fell, --walk), through the window's paths.
namespace audio_test {

// A mono 16-bit WAV of `secs` at 48 kHz: white noise (deterministic) or a sine.
bool write_wav(const std::string& path, float secs, bool noise, float hz = 440.0f) {
    const uint32_t rate = 48000, n = uint32_t(secs * float(rate));
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + n * 2); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    std::fwrite("data", 1, 4, f); u32(n * 2);
    uint32_t s = 0x12345678u;
    for (uint32_t i = 0; i < n; ++i) {
        float v;
        if (noise) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            v = (float(s >> 8) / 16777216.0f) * 2.0f - 1.0f;
        } else {
            v = std::sin(6.2831853f * hz * float(i) / float(rate));
        }
        const int16_t q = int16_t(v * 0.5f * 32767.0f);
        std::fwrite(&q, 2, 1, f);
    }
    std::fclose(f);
    return true;
}

bool at_write_text(const std::string& path, const std::string& text) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return true;
}

// The five events stealth reads, so a table is legal; `extra` rows after.
std::string table_json(const std::string& extra, const std::string& axe_db = "82") {
    return std::string("{ \"events\": [\n") +
           "  {\"id\": \"jump\", \"files\": [\"tone.wav\"], \"db\": 62},\n"
           "  {\"id\": \"land\", \"files\": [\"tone.wav\"], \"db\": 64},\n"
           "  {\"id\": \"axe_swing\", \"files\": [\"tone.wav\"], \"db\": " + axe_db + "},\n"
           "  {\"id\": \"punch\", \"files\": [\"tone.wav\"], \"db\": 60},\n"
           "  {\"id\": \"dig\", \"files\": [\"tone.wav\"], \"db\": 78}" +
           (extra.empty() ? std::string() : ",\n" + extra) + "\n] }\n";
}

// RMS of each channel over `frames` frames from now.
void rms(engine::audio::Audio& a, uint64_t frames, double& l, double& r) {
    std::vector<float> buf(size_t(frames) * 2, 0.0f);
    const uint64_t got = a.read(buf.data(), frames);
    double sl = 0.0, sr = 0.0;
    for (uint64_t i = 0; i < got; ++i) {
        sl += double(buf[size_t(i) * 2]) * buf[size_t(i) * 2];
        sr += double(buf[size_t(i) * 2 + 1]) * buf[size_t(i) * 2 + 1];
    }
    l = got ? std::sqrt(sl / double(got)) : 0.0;
    r = got ? std::sqrt(sr / double(got)) : 0.0;
}

// RMS of the mono mix and its zero-crossing rate (crossings a second), a
// cheap stand-in for brightness: hiss crosses often, rumble seldom.
void mono_stats(engine::audio::Audio& a, uint64_t frames, double& rms_out, double& zcr) {
    std::vector<float> buf(size_t(frames) * 2, 0.0f);
    const uint64_t got = a.read(buf.data(), frames);
    double s2 = 0.0;
    uint64_t cross = 0;
    float prev = 0.0f;
    for (uint64_t i = 0; i < got; ++i) {
        const float m = 0.5f * (buf[size_t(i) * 2] + buf[size_t(i) * 2 + 1]);
        s2 += double(m) * m;
        if ((m >= 0.0f) != (prev >= 0.0f)) ++cross;
        prev = m;
    }
    rms_out = got ? std::sqrt(s2 / double(got)) : 0.0;
    zcr = got ? double(cross) * double(a.sample_rate()) / double(got) : 0.0;
}

}  // namespace audio_test

int run_audio_test(const engine::TestRun&) {
    using namespace audio_test;
    using engine::audio::AudioTable;
    using engine::audio::Audio;
    using engine::audio::Bus;
    std::remove("build/audio_test.txt");
    FILE* f = std::fopen("build/audio_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    char buf[400];
    const std::string dir = "build/audio_test";
    CreateDirectoryA("build", nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
    check(write_wav(dir + "/tone.wav", 0.5f, false) && write_wav(dir + "/noise.wav", 1.0f, true) &&
              write_wav(dir + "/noise2.wav", 1.0f, true) && write_wav(dir + "/tap.wav", 0.02f, true),
          "synthesised the test's own sound files");
    const std::string tpath = dir + "/audio.json";

    // --- A. what the table refuses ---------------------------------------
    std::fprintf(f, "A. the event table's rules\n");
    auto refuses = [&](const std::string& json, const char* what, const char* needle) {
        at_write_text(tpath, json);
        AudioTable t;
        std::string err;
        const bool ok = t.load(tpath, dir, err);
        check(!ok && err.find(needle) != std::string::npos,
              std::string("refuses ") + what + (ok ? " (it LOADED)" : " -- " + err));
    };
    refuses(table_json("  {\"id\": \"a\", \"files\": [\"nope.wav\"]}"), "a missing file", "no file");
    refuses(table_json("  {\"id\": \"a\", \"files\": [\"tone.wav\"], \"volum\": 1}"), "an unknown key", "unknown key");
    refuses(table_json("  {\"id\": \"jump\", \"files\": [\"tone.wav\"]}"), "an id twice", "twice");
    refuses(table_json("  {\"id\": \"a\", \"files\": [\"tone.wav\"], \"pitch\": [1.2, 0.9]}"), "a pitch range backwards", "pitch");
    refuses(table_json("  {\"id\": \"a\", \"files\": [\"tone.wav\"], \"bus\": \"music\"}"), "an unknown bus", "bus");
    refuses(table_json("  {\"id\": \"a\", \"files\": []}"), "no files", "no files");
    refuses("{ \"events\": [ {\"id\": \"jump\", \"files\": [\"tone.wav\"], \"db\": 62} ] }",
            "a table without the events stealth reads", "stealth reads it");
    {
        std::string j = table_json("");
        const size_t at = j.find(", \"db\": 78");
        j.erase(at, 10);
        refuses(j, "a stealth event with no db", "needs a db");
    }
    const std::string good = table_json(
        "  {\"_note\": \"a comment row\"},\n"
        "  {\"id\": \"noise\", \"files\": [\"noise.wav\"], \"min_m\": 1, \"max_m\": 30},\n"
        "  {\"id\": \"two\", \"files\": [\"noise.wav\", \"noise2.wav\"], \"voices\": 2, \"max_m\": 30},\n"
        "  {\"id\": \"slow\", \"files\": [\"noise.wav\"], \"cooldown_s\": 0.5, \"max_m\": 30},\n"
        "  {\"id\": \"click\", \"files\": [\"noise.wav\"], \"bus\": \"ui\"},\n"
        "  {\"id\": \"tap\", \"files\": [\"tap.wav\"], \"max_m\": 30}");
    at_write_text(tpath, good);
    AudioTable T;
    std::string err;
    check(T.load(tpath, dir, err), "a good table loads, comment row and all " + err);
    check(T.size() == 10 && T.find("click") >= 0 && !T[T.find("click")].spatial,
          "ten events; the ui bus is not placed in the world");

    // --- B. the mix --------------------------------------------------------
    std::fprintf(f, "B. the mix, read back with no device\n");
    Audio A;
    const bool aok = A.init(&T, false, err);
    check(aok, "the mixer starts with no device " + err);
    if (aok) {
        const uint64_t win = 9600;   // 0.2 s at 48 kHz
        // The ear at the origin, facing the VIEW's forward at yaw 0.6: the
        // camera's own basis, so this is the handedness the player sees.
        engine::Camera cam;
        cam.yaw = 0.6f;
        cam.pitch = 0.0f;
        float fwd[3], right[3], up[3];
        cam.basis(fwd, right, up);
        const float o[3] = {0.0f, 0.0f, 0.0f};
        A.set_listener(o, fwd);
        double now = 0.0;
        auto hear = [&](const char* id, const float* p, double& l, double& r) {
            A.stop_all();
            now += 1.0;
            const bool started = A.play(T.find(id), p, now);
            rms(A, win, l, r);
            return started;
        };
        double l = 0, r = 0;
        const float at_right[3] = {right[0] * 3.0f, 0.0f, right[2] * 3.0f};
        hear("noise", at_right, l, r);
        std::snprintf(buf, sizeof buf, "a source 3 m to the VIEW's right is louder on the right: L %.4f R %.4f", l, r);
        check(r > 1.5 * l && r > 1e-3, buf);
        const float at_left[3] = {-right[0] * 3.0f, 0.0f, -right[2] * 3.0f};
        hear("noise", at_left, l, r);
        std::snprintf(buf, sizeof buf, "... and one to its left on the left: L %.4f R %.4f", l, r);
        check(l > 1.5 * r && l > 1e-3, buf);
        double l2 = 0, r2 = 0, l8 = 0, r8 = 0;
        const float at2[3] = {fwd[0] * 2.0f, 0.0f, fwd[2] * 2.0f}, at8[3] = {fwd[0] * 8.0f, 0.0f, fwd[2] * 8.0f};
        hear("noise", at2, l2, r2);
        hear("noise", at8, l8, r8);
        const double ratio = (l2 + r2) / (l8 + r8 + 1e-12);
        std::snprintf(buf, sizeof buf, "inverse distance: 2 m against 8 m is %.2fx (min_m 1: 4x)", ratio);
        check(ratio > 3.4 && ratio < 4.6, buf);
        const float beyond[3] = {fwd[0] * 40.0f, 0.0f, fwd[2] * 40.0f};
        A.stop_all();
        check(!A.play(T.find("noise"), beyond, now += 1.0), "past max_m nothing starts");
        // The cooldown.
        A.stop_all();
        const int slow = T.find("slow");
        const bool c0 = A.play(slow, at2, 100.0), c1 = A.play(slow, at2, 100.2), c2 = A.play(slow, at2, 100.6);
        check(c0 && !c1 && c2, "a cooldown of 0.5 s drops a second play at 0.2 s and lets one through at 0.6 s");
        // The voice cap: five plays of a two-voice event leave two playing.
        A.stop_all();
        int started = 0;
        for (int k = 0; k < 5; ++k) started += A.play(T.find("two"), at2, 200.0 + k) ? 1 : 0;
        std::snprintf(buf, sizeof buf, "voices 2: five plays all start (the oldest stolen), %d playing", A.playing());
        check(started == 5 && A.playing() == 2, buf);
        // The interface bus, and its volume.
        hear("click", nullptr, l, r);
        const double ui_on = l + r;
        std::snprintf(buf, sizeof buf, "the interface is centred: L %.4f R %.4f", l, r);
        check(std::fabs(l - r) < 0.05 * (l + r) && ui_on > 1e-3, buf);
        A.set_bus_volume(Bus::Ui, 0.0f);
        hear("click", nullptr, l, r);
        const double ui_off = l + r;
        A.set_bus_volume(Bus::Ui, 1.0f);
        std::snprintf(buf, sizeof buf, "the interface bus: %.4f, and %.6f with its volume at 0", ui_on, ui_off);
        check(ui_on > 1e-3 && ui_off < 1e-6, buf);
        // Paused: the world ducks, the interface does not.
        hear("noise", at2, l, r);
        const double w_on = l + r;
        A.set_ducked(true);
        hear("noise", at2, l, r);
        const double w_duck = l + r;
        hear("click", nullptr, l, r);
        const double ui_duck = l + r;
        A.set_ducked(false);
        std::snprintf(buf, sizeof buf, "paused, the world drops to %.2f of itself and the interface stays at %.2f",
                      w_duck / (w_on + 1e-12), ui_duck / (ui_on + 1e-12));
        check(w_duck / (w_on + 1e-12) < 0.35 && ui_duck / (ui_on + 1e-12) > 0.9, buf);
        A.shutdown();
    }

    // --- F. the environment, synthesised (phase 2) -------------------------
    // Each bed alone, on a fresh mixer so nothing carries over, eased in for
    // a second before it is measured.
    std::fprintf(f, "F. the synthesised environment\n");
    {
        Audio E;
        engine::Camera cam;
        cam.yaw = 0.6f;
        float fwd[3], right[3], up[3];
        cam.basis(fwd, right, up);
        const float o[3] = {0.0f, 0.0f, 0.0f};
        const uint64_t rate = 48000;
        auto fresh = [&]() {
            E.shutdown();
            std::string e2;
            const bool ok = E.init(&T, false, e2);
            E.set_listener(o, fwd);
            return ok;
        };
        // Set the beds, ease for `warm` s, then measure `secs` s.
        auto bed = [&](const engine::audio::AmbienceInput& in, double& r, double& z, double warm = 1.5, double secs = 2.0) {
            fresh();
            E.set_ambience(in);
            double ignore_r, ignore_z;
            mono_stats(E, uint64_t(warm * rate), ignore_r, ignore_z);
            mono_stats(E, uint64_t(secs * rate), r, z);
        };
        engine::audio::AmbienceInput quiet;
        double r0, z0;
        bed(quiet, r0, z0);
        std::snprintf(buf, sizeof buf, "every bed silent with nothing to say: rms %.6f", r0);
        check(r0 < 1e-5, buf);
        engine::audio::AmbienceInput w;
        double rw3, zw3, rw9, zw9, rw18, zw18;
        w.wind = 3.0f; bed(w, rw3, zw3);
        w.wind = 9.0f; bed(w, rw9, zw9);
        w.wind = 18.0f; bed(w, rw18, zw18);
        std::snprintf(buf, sizeof buf, "wind rises with the speed: 3 m/s %.4f, 9 m/s %.4f, 18 m/s %.4f", rw3, rw9, rw18);
        check(rw3 > 1e-4 && rw9 > 1.5 * rw3 && rw18 > 1.5 * rw9, buf);
        w.open = 0.0f;
        double rws, zws;
        bed(w, rws, zws);
        std::snprintf(buf, sizeof buf, "sheltered (open 0) the gale is %.4f of itself", rws / (rw18 + 1e-12));
        check(rws < 0.05 * rw18, buf);
        w.open = 1.0f; w.wind = 8.0f;
        double rl0, zl0, rl1, zl1;
        bed(w, rl0, zl0);
        w.canopy = 1.0f;
        bed(w, rl1, zl1);
        std::snprintf(buf, sizeof buf, "trees round the ear add leaves: brighter (%.0f against %.0f crossings/s) and louder (%.4f against %.4f)",
                      zl1, zl0, rl1, rl0);
        check(zl1 > 1.5 * zl0 && rl1 > rl0, buf);
        {
            engine::audio::AmbienceInput rn;
            rn.rain = 1.0f; rn.canopy = 1.0f;
            double rr, zr;
            bed(rn, rr, zr);
            std::snprintf(buf, sizeof buf, "no rain is synthesised: a downpour with no recordings in the table is silent, rms %.6f", rr);
            check(rr < 1e-5, buf);
        }
        // How near the sea is: nothing inland, nothing out at sea.
        {
            using engine::audio::surf_near;
            std::snprintf(buf, sizeof buf, "surf by the shoreline's distance: %.2f at 4 m, %.2f at 19, %.2f at 34, %.2f at 50, %.2f with none near",
                          surf_near(4.0f), surf_near(19.0f), surf_near(34.0f), surf_near(50.0f), surf_near(-1.0f));
            check(surf_near(4.0f) > 0.99f && surf_near(19.0f) > surf_near(34.0f) && surf_near(34.0f) > 0.0f &&
                      surf_near(50.0f) == 0.0f && surf_near(-1.0f) == 0.0f, buf);
        }
        // Surf: breakers come and go. RMS in quarter-second windows over
        // three periods of a 4 s swell.
        {
            fresh();
            engine::audio::AmbienceInput sf;
            sf.surf = 1.0f;
            sf.swell_s = 4.0f;
            E.set_ambience(sf);
            double ig, igz;
            mono_stats(E, rate * 4, ig, igz);
            double lo = 1e9, hi = 0.0;
            for (int k = 0; k < 48; ++k) {
                double r, z;
                mono_stats(E, rate / 4, r, z);
                lo = (std::min)(lo, r);
                hi = (std::max)(hi, r);
            }
            std::snprintf(buf, sizeof buf, "surf breaks in waves: quarter-second level %.4f to %.4f (x%.1f) over 12 s", lo, hi, hi / (lo + 1e-12));
            check(lo > 1e-4 && hi > 2.0 * lo, buf);
        }
        // Thunder: 686 m away is two seconds late.
        {
            // This check is also the guard on the mixer's RATE: a graph that
            // pulled its sources twice (a splitter did) puts the roll at 1 s.
            fresh();
            E.thunder(686.0f, 686.0f / engine::audio::kSpeedOfSound);
            double ra, za, rb, zb;
            mono_stats(E, uint64_t(1.85 * rate), ra, za);
            mono_stats(E, uint64_t(1.5 * rate), rb, zb);
            std::snprintf(buf, sizeof buf, "thunder 686 m off: %.5f in the first 1.85 s, %.4f after -- 2 s late, as sound is", ra, rb);
            check(ra < 1e-4 && rb > 5e-3, buf);
            fresh();
            E.thunder(300.0f, 0.0f);
            double rn3, zn3;
            mono_stats(E, rate * 2, rn3, zn3);
            fresh();
            E.thunder(3000.0f, 0.0f);
            double rf3, zf3;
            mono_stats(E, rate * 2, rf3, zf3);
            std::snprintf(buf, sizeof buf, "near thunder is louder and sharper than far: 300 m rms %.4f, %.0f crossings/s; 3 km %.4f, %.0f", rn3, zn3, rf3, zf3);
            check(rn3 > 2.0 * rf3 && zn3 > 1.5 * zf3, buf);
        }
        // A fire, placed: to the right is on the right.
        {
            fresh();
            const float fp[1][3] = {{right[0] * 3.0f, 0.0f, right[2] * 3.0f}};
            const float lm[1] = {1500.0f};
            E.set_fires(fp, lm, 1);
            double l, r;
            rms(E, rate, l, r);
            rms(E, rate * 2, l, r);
            std::snprintf(buf, sizeof buf, "a campfire 3 m to the right crackles on the right: L %.4f R %.4f", l, r);
            check(r > 1.5 * l && r > 1e-3, buf);
            // A fire fades out over a couple of seconds (its size eases, so a
            // voice handed to another fire does not click); listen after.
            E.set_fires(fp, lm, 0);
            rms(E, rate * 3, l, r);
            rms(E, rate, l, r);
            std::snprintf(buf, sizeof buf, "... and has gone quiet 3 s after it went out: %.6f", l + r);
            check(l + r < 1e-4, buf);
        }
        // WHAT IT COSTS: every bed at full, four fires and a roll of
        // thunder, ten seconds rendered as fast as it will go. This is the
        // mixer's own thread, not the frame's, so the measure is the share
        // of one core it takes in real time.
        {
            fresh();
            engine::audio::AmbienceInput all;
            all.wind = 16.0f; all.gust = 0.8f; all.rain = 1.0f; all.canopy = 1.0f;
            all.roof = 0.5f; all.surf = 1.2f; all.swell_s = 6.0f;
            E.set_ambience(all);
            const float fp[4][3] = {{2, 0, 0}, {-3, 0, 1}, {0, 0, 4}, {5, 0, -2}};
            const float lm[4] = {1500, 1500, 200, 13};
            E.set_fires(fp, lm, 4);
            E.thunder(400.0f, 0.0f);
            std::vector<float> scratch(size_t(rate) * 2);
            const double t0 = sound_clock();
            for (int k = 0; k < 10; ++k) E.read(scratch.data(), rate);
            const double ms = (sound_clock() - t0) * 1000.0;
            std::snprintf(buf, sizeof buf, "every bed at full, 4 fires and thunder: 10 s of sound in %.1f ms, %.2f%% of a core", ms, ms / 100.0);
            check(ms < 1000.0, buf);
        }
        E.shutdown();
    }

    // --- G. the space round the ear (phase 3) --------------------------------
    std::fprintf(f, "G. occlusion, the room, under water\n");
    {
        Audio E;
        engine::Camera cam;
        cam.yaw = 0.6f;
        float fwd[3], right[3], up[3];
        cam.basis(fwd, right, up);
        const float o[3] = {0.0f, 0.0f, 0.0f};
        const uint64_t rate = 48000;
        const float at2[3] = {fwd[0] * 2.0f, 0.0f, fwd[2] * 2.0f};
        auto fresh = [&]() {
            E.shutdown();
            std::string e2;
            E.init(&T, false, e2);
            E.set_listener(o, fwd);
        };
        // A voice through a route, measured over 0.4 s.
        auto through = [&](const char* id, const float* p, int occl, engine::audio::Audio::Environment env,
                           double& r, double& z) {
            fresh();
            E.set_environment(env);
            double ig, igz;
            mono_stats(E, rate / 2, ig, igz);   // the environment eased in
            E.play(T.find(id), p, 50.0, 1.0f, 1.0f, occl);
            mono_stats(E, rate * 2 / 5, r, z);
        };
        engine::audio::Audio::Environment open_env;
        double r0, z0, r1, z1, r2, z2;
        through("noise", at2, 0, open_env, r0, z0);
        through("noise", at2, 1, open_env, r1, z1);
        through("noise", at2, 2, open_env, r2, z2);
        std::snprintf(buf, sizeof buf, "behind something: clear %.4f / %.0f crossings/s, partly %.4f / %.0f, fully %.4f / %.0f",
                      r0, z0, r1, z1, r2, z2);
        check(r1 < 0.9 * r0 && r2 < 0.6 * r1 && z1 < 0.6 * z0 && z2 < 0.7 * z1, buf);
        engine::audio::Audio::Environment wet_env;
        wet_env.cutoff_hz = 450.0f;
        double ru, zu, rc, zc, rcu, zcu;
        through("noise", at2, 0, wet_env, ru, zu);
        through("click", nullptr, 0, open_env, rc, zc);
        through("click", nullptr, 0, wet_env, rcu, zcu);
        std::snprintf(buf, sizeof buf, "under water the world goes dull (%.0f crossings/s against %.0f) and the interface does not (%.0f against %.0f)",
                      zu, z0, zcu, zc);
        check(zu < 0.3 * z0 && std::fabs(zcu - zc) < 0.05 * zc, buf);
        // The room: a 20 ms tap, and what is left of it half a second on.
        auto tail = [&](float wet, float room) {
            fresh();
            engine::audio::Audio::Environment env;
            env.wet = wet;
            env.room = room;
            env.damp = 0.4f;
            E.set_environment(env);
            double ig, igz;
            mono_stats(E, rate, ig, igz);
            E.play(T.find("tap"), at2, 60.0);
            mono_stats(E, rate / 2, ig, igz);
            double r, z;
            mono_stats(E, rate / 2, r, z);
            return r;
        };
        const double t_dry = tail(0.0f, 0.5f), t_small = tail(0.5f, 0.45f), t_big = tail(0.5f, 0.92f);
        std::snprintf(buf, sizeof buf, "a tap's tail 0.5-1 s on: dry %.6f, a small room %.5f, a big one %.5f", t_dry, t_small, t_big);
        check(t_dry < 1e-5 && t_small > 1e-4 && t_big > 1.5 * t_small, buf);
        // Under water's own bed.
        {
            fresh();
            engine::audio::AmbienceInput uw;
            uw.under = 1.0f;
            E.set_ambience(uw);
            double ig, igz, r, z;
            mono_stats(E, rate, ig, igz);
            mono_stats(E, rate * 2, r, z);
            std::snprintf(buf, sizeof buf, "under water fills the ear with a low rumble: rms %.4f, %.0f crossings/s", r, z);
            check(r > 1e-3 && z < 400.0, buf);
        }
        // A fire behind something muffles itself.
        {
            const float fp[1][3] = {{fwd[0] * 3.0f, 0.0f, fwd[2] * 3.0f}};
            const float lm[1] = {1500.0f};
            double ra, za, rb, zb, ig, igz;
            const float clear[1] = {0.0f}, hidden[1] = {1.0f};
            fresh();
            E.set_fires(fp, lm, 1, clear);
            mono_stats(E, rate, ig, igz);
            mono_stats(E, rate * 2, ra, za);
            fresh();
            E.set_fires(fp, lm, 1, hidden);
            mono_stats(E, rate, ig, igz);
            mono_stats(E, rate * 2, rb, zb);
            std::snprintf(buf, sizeof buf, "a fire behind a wall: %.4f / %.0f crossings/s against %.4f / %.0f in sight", rb, zb, ra, za);
            check(rb < 0.7 * ra && zb < 0.6 * za, buf);
        }
        E.shutdown();
    }

    // --- C. one table ------------------------------------------------------
    std::fprintf(f, "C. what the player hears is what creatures hear\n");
    {
        at_write_text(tpath, table_json("", "90"));
        AudioTable T90;
        check(T90.load(tpath, dir, err), "a table with the axe at 90 dB loads " + err);
        engine::player::StealthTuning s;
        engine::audio::apply_to_stealth(T90, s);
        check(s.axe_db == 90.0f, "the axe's spike is the axe_swing event's db (90)");
        engine::player::Stealth st;
        st.set_tuning(s);
        engine::player::StealthInput in;
        in.body = true;
        in.swung = true;
        st.update(0.0f, in);
        // A listener whose range does not cap it (the satyr's 20 m would
        // hear both at 20 m and say nothing).
        const float d90 = st.heard_at(5000.0f, 34.0f);
        engine::player::StealthTuning s82;
        engine::player::Stealth st82;
        st82.set_tuning(s82);
        st82.update(0.0f, in);
        const float d82 = st82.heard_at(5000.0f, 34.0f);
        std::snprintf(buf, sizeof buf, "the swing is %.0f dB, and a 34 dB ear hears it from %.0f m where at 82 dB it was %.0f (x2.5 by 20 log10)",
                      st.level_db(), d90, d82);
        check(st.level_db() == 90.0f && d90 > 2.4f * d82 && d90 < 2.6f * d82, buf);
    }

    // --- D. the shipping table -------------------------------------------
    std::fprintf(f, "D. game/data/audio.json\n");
    {
        AudioTable S;
        const bool sok = S.load("game/data/audio.json", "assets/audio", err);
        check(sok, "audio.json loads " + err);
        if (sok) {
            Audio D;
            const double td = sound_clock();
            const bool dok = D.init(&S, false, err);
            const double dms = (sound_clock() - td) * 1000.0;
            int files = 0;
            for (const engine::audio::EventDef& e : S.events) files += int(e.files.size());
            std::snprintf(buf, sizeof buf, "every one of its %d files decodes, and its %d loops (%d events, %.0f ms) %s", files, int(S.loops.size()), S.size(), dms, err.c_str());
            check(dok, buf);
            // THE RECORDINGS: each asked for through set_ambience and
            // set_soundscapes as the window asks, on a fresh mixer.
            const uint64_t rate = 48000;
            auto hear = [&](const engine::audio::AmbienceInput& in, const char* scape, double& r, double& z) {
                D.shutdown();
                std::string e2;
                D.init(&S, false, e2);
                std::vector<float> lv(S.loops.size(), 0.0f);
                if (scape && S.find_loop(scape) >= 0) lv[size_t(S.find_loop(scape))] = 1.0f;
                D.set_soundscapes(lv.data(), int(lv.size()));
                D.set_ambience(in);
                double ir, iz;
                mono_stats(D, rate * 4, ir, iz);
                mono_stats(D, rate * 3, r, z);
            };
            engine::audio::AmbienceInput in;
            double q, zq, lo, zl, hi, zh, ro, zo, cv, zc, fo, zf;
            hear(in, nullptr, q, zq);
            in.rain = 0.3f; hear(in, nullptr, lo, zl);
            in.rain = 1.0f; hear(in, nullptr, hi, zh);
            in.roof = 1.0f; in.open = 0.0f; hear(in, nullptr, ro, zo);
            in.roof = 0.0f; hear(in, nullptr, cv, zc);
            std::snprintf(buf, sizeof buf, "recorded rain: dry %.6f, a light shower %.4f, a downpour %.4f", q, lo, hi);
            check(q < 1e-5 && lo > 5e-3 && hi > 1.5 * lo, buf);
            std::snprintf(buf, sizeof buf, "... under a roof quieter and duller (%.4f, %.0f crossings/s against %.0f), down a cave silent (%.6f)", ro, zo, zh, cv);
            check(ro > 2e-3 && ro < 0.7 * hi && zo < 0.7 * zh && cv < 1e-5, buf);
            in = engine::audio::AmbienceInput();
            hear(in, "forest_ambience", fo, zf);
            std::snprintf(buf, sizeof buf, "the forest's ambience, wanted: %.4f", fo);
            check(fo > 3e-3, buf);
            // A HULL'S WATER: placed, so louder near than far and on the side it is on, and
            // as loud as it is asked to be.
            {
                const int l = S.find_loop("hull_water");
                check(l >= 0 && S.loops[size_t(l)].placed, "the hull's water is a placed loop");
                auto hull = [&](float x, float level, double& left, double& right) {
                    D.shutdown();
                    std::string e2;
                    D.init(&S, false, e2);
                    const float ear[3] = {0, 0, 0}, fwd[3] = {0, 0, -1}, pos[3] = {x, 0, 0};
                    D.set_listener(ear, fwd);
                    D.set_placed(l, 0, pos, level);
                    std::vector<float> b(size_t(rate) * 2);
                    left = right = 0.0;
                    for (int s2 = 0; s2 < 10; ++s2) {
                        D.read(b.data(), rate);
                        if (s2 < 3) continue;
                        for (size_t i = 0; i < size_t(rate); ++i) { left += double(b[i * 2]) * b[i * 2]; right += double(b[i * 2 + 1]) * b[i * 2 + 1]; }
                    }
                    left = std::sqrt(left / (7.0 * double(rate)));
                    right = std::sqrt(right / (7.0 * double(rate)));
                };
                double n0, n1, w0, w1, f0, f1, o0, o1;
                hull(4.0f, 1.0f, n0, n1);
                hull(4.0f, 0.3f, w0, w1);
                hull(40.0f, 1.0f, f0, f1);
                hull(4.0f, 0.0f, o0, o1);
                std::snprintf(buf, sizeof buf, "a hull 4 m to the right: %.4f left, %.4f right; slower %.4f; 40 m off %.4f; none %.6f", n0, n1, w1, f1, o1);
                check(n1 > 8e-3 && n1 > 1.3 * n0 && w1 > 0.2 * n1 && w1 < 0.4 * n1 && f1 < 0.3 * n1 && o0 + o1 < 1e-6, buf);
                engine::build::PieceTable pieces;
                std::string perr;
                bool every = pieces.load("game/data/pieces.json", perr);
                int vessels = 0;
                for (int i = 0; every && i < pieces.size(); ++i) {
                    if (!pieces[i].is_vessel() || pieces[i].vessel.sound.empty()) continue;
                    const int at = S.find_loop(pieces[i].vessel.sound);
                    every = at >= 0 && S.loops[size_t(at)].placed;
                    ++vessels;
                }
                check(every && vessels >= 2, "every vessel's sound is a placed loop in the table " + perr);
                const engine::build::VesselDef& V = pieces[pieces.find("holkas")].vessel;
                std::snprintf(buf, sizeof buf, "a ship lying in a calm is %.2f loud, in a 2 m sea %.2f; at 3 m/s %.2f, at 8 %.2f, at 8 in that sea %.2f", hull_loudness(V, 0, 0),
                              hull_loudness(V, 0, 2), hull_loudness(V, 3, 0), hull_loudness(V, 8, 0), hull_loudness(V, 8, 2));
                check(hull_loudness(V, 0, 0) < 0.06f && hull_loudness(V, 0, 2) > 0.15f && hull_loudness(V, 3, 0) > 3.0f * hull_loudness(V, 0, 0) &&
                      hull_loudness(V, 8, 0) > 2.0f * hull_loudness(V, 3, 0) && hull_loudness(V, 8, 2) > 1.2f * hull_loudness(V, 8, 0), buf);
            }
            std::vector<int> per;
            std::string serr;
            const bool scok = engine::audio::load_soundscapes(S, "worldgen/data/archetypes.json", per, serr);
            int with = 0;
            for (int l : per) with += l >= 0 ? 1 : 0;
            std::snprintf(buf, sizeof buf, "the biomes' soundscapes: %d of %d name one %s", with, int(per.size()), serr.c_str());
            check(scok && with >= 1, buf);
            // Half as loud as they were synthesised.
            float half = 0.0f;
            {
                AudioTable F = S;
                F.wind_volume = 1.0f;
                engine::audio::AmbienceInput w;
                w.wind = 9.0f;
                double a, b, za, zb;
                hear(w, nullptr, a, za);
                Audio G;
                std::string e3;
                G.init(&F, false, e3);
                G.set_ambience(w);
                double ig, igz;
                mono_stats(G, rate * 4, ig, igz);
                mono_stats(G, rate * 3, b, zb);
                half = float(a / (b + 1e-12));
            }
            std::snprintf(buf, sizeof buf, "the synth block's wind volume %.2f is heard as %.2f", S.wind_volume, half);
            check(std::fabs(half - S.wind_volume) < 0.02f, buf);
            D.shutdown();
            // A loop's join: a file with silence at both ends (an mp3's) goes
            // round with no step and no gap. Noise, so equal power holds.
            {
                const uint32_t n = 48000 * 4, pad = 2400, fade = 48000;
                std::vector<float> s(size_t(n) * 2, 0.0f);
                engine::audio::Rng rg;
                for (uint32_t i = pad; i < n - pad; ++i) s[i * 2] = s[i * 2 + 1] = 0.3f * rg.white();
                const uint32_t keep = engine::audio::close_loop(s, fade);
                double least = 1e9, all = 0.0;
                for (uint32_t k = 0; k + 1200 <= keep; k += 1200) {
                    double e2 = 0.0;
                    for (uint32_t i = 0; i < 1200; ++i) e2 += double(s[(k + i) * 2]) * s[(k + i) * 2];
                    least = (std::min)(least, std::sqrt(e2 / 1200.0));
                    all += e2;
                }
                all = std::sqrt(all / double(keep));
                std::snprintf(buf, sizeof buf, "a loop joins over its encoder's silence: %u frames kept of %u, quietest 25 ms %.2f of the mean", keep, n, least / all);
                check(keep == n - fade && least > 0.7 * all, buf);
            }
            engine::player::StealthTuning was, now;
            engine::audio::apply_to_stealth(S, now);
            std::snprintf(buf, sizeof buf, "the spikes it gives stealth are the ones items.json carried: jump %.0f land %.0f axe %.0f punch %.0f dig %.0f",
                          now.jump_db, now.land_db, now.axe_db, now.punch_db, now.dig_db);
            check(now.jump_db == was.jump_db && now.land_db == was.land_db && now.axe_db == was.axe_db &&
                      now.punch_db == was.punch_db && now.dig_db == was.dig_db, buf);
            // Every event the engine and the scripts name is in it.
            const char* named[] = {"footstep", "footstep_wood", "jump", "land", "axe_swing", "punch", "dig",
                                   "chop_wood", "chop_hard", "tree_fall", "log_land", "hit_creature", "hit_piece",
                                   "pickup", "build_place", "build_remove", "player_hurt", "splash_small", "hull_splash", "boat_launch", "craft",
                                   "ui_open", "ui_close", "ui_click", "ui_error"};
            std::string missing;
            for (const char* n : named)
                if (S.find(n) < 0) missing += std::string(" ") + n;
            check(missing.empty(), "every event the game names is in the table" + (missing.empty() ? std::string() : ": missing" + missing));
        }
    }

    // --- a loop the table or a biome gets wrong ----------------------------
    {
        AudioTable B;
        std::string e1, e2;
        std::string j = table_json("");
        const size_t brace = j.find('{') + 1;
        at_write_text(dir + "/loops.json", std::string(j).insert(brace, " \"loops\": [{\"id\": \"rain_light\", \"file\": \"none.mp3\"}],"));
        const bool r1 = !B.load(dir + "/loops.json", dir, e1);
        at_write_text(dir + "/loops.json", std::string(j).insert(brace, " \"synth\": {\"wnd\": 0.5},"));
        const bool r2 = !B.load(dir + "/loops.json", dir, e2);
        check(r1 && r2, "a loop with no file and an unknown synth key are refused: " + e1 + "; " + e2);
        at_write_text(dir + "/biomes.json", "{\"biomes\": [{\"name\": \"a\", \"soundscape\": \"nope\"}]}");
        std::vector<int> per;
        std::string e3;
        const bool r3 = !engine::audio::load_soundscapes(B, dir + "/biomes.json", per, e3);
        check(r3, "a biome naming no loop is refused: " + e3);
    }

    // --- E. items.json refuses a spike key left behind --------------------
    std::fprintf(f, "E. items.json\n");
    {
        engine::player::ItemTable I;
        std::string ierr;
        check(I.load("game/data/items.json", ierr), "the shipping items.json loads without the spike keys " + ierr);
        std::FILE* in = std::fopen("game/data/items.json", "rb");
        std::string text;
        if (in) {
            char b[8192];
            size_t n;
            while ((n = std::fread(b, 1, sizeof b, in)) > 0) text.append(b, n);
            std::fclose(in);
        }
        const size_t at = text.find("\"land_db_per_m\"");
        if (at != std::string::npos) text.insert(at, "\"axe_db\": 82, ");
        at_write_text(dir + "/items.json", text);
        engine::player::ItemTable J;
        std::string jerr;
        const bool jok = J.load((dir + "/items.json").c_str(), jerr);
        check(at != std::string::npos && !jok && jerr.find("audio.json") != std::string::npos,
              "... and refuses one with axe_db put back, naming audio.json: " + jerr);
    }

    std::fprintf(f, "%s: %d failure%s\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

// --sea-report: what the weather's sea actually produces, measured on the C++
// side of the SAME function the shader draws. The thing that matters is not
// that waves exist but that the wind maps onto a usable range of weather, and
// that depth tames them -- and the spectrum in weather.cpp is not evidence of
// either, only the numbers it produces are.
//
// The assertion worth making is the one you would never catch by looking: the
// MEAN surface height must stay at sea level whatever the weather. A Gerstner
// sum has zero mean by construction, so a non-zero mean here means an amplitude
// or a steepness term has acquired a bias -- the sea would silently rise or
// fall with the weather, flooding or draining coastlines, and no screenshot of
// a rough sea would look wrong.
namespace {
struct SeaStats { double hi, lo, mean, slope, miss, naive; };

SeaStats measure_sea(const WwSea& sea, float depth, bool invert) {
    const int N = 160;          // sample grid a side
    const float span = 420.0f;  // metres, several of the longest wavelength
    SeaStats r = {-1e30, 1e30, 0.0, 0.0, 0.0, 0.0};
    double sum = 0.0;
    int n = 0;
    // Two times, because a single snapshot of a travelling wave can miss
    // the crest entirely and report a calm sea.
    for (int ti = 0; ti < 2; ++ti) {
        const float t = ti == 0 ? 0.0f : 7.3f;
        for (int j = 0; j < N; ++j) {
            for (int i = 0; i < N; ++i) {
                const float x = -span * 0.5f + span * float(i) / float(N - 1);
                const float z = -span * 0.5f + span * float(j) / float(N - 1);
                ww_float3 nrm;
                const ww_float3 p = ww_surface(x, z, t, sea, depth, 1.0f, 0.0f, nrm);
                if (p.y < r.lo) r.lo = p.y;
                if (p.y > r.hi) r.hi = p.y;
                sum += p.y;
                ++n;
                // ny is cos of the angle from vertical; smaller means steeper.
                const double sl = nrm.y > 1e-6f ? (1.0 / nrm.y) : 1e6;
                if (sl > r.slope) r.slope = sl;
                // The waterline physics asks for: the surface ABOVE (x, z),
                // not the water that started there. Every fourth sample is
                // plenty to find the worst case.
                if (invert && (i & 3) == 0 && (j & 3) == 0) {
                    const ww_float2 rp = ww_rest_point(x, z, t, sea, depth, 0.0f);
                    ww_float3 n2;
                    const ww_float3 q = ww_surface(rp.x, rp.y, t, sea, depth, 1.0f, 0.0f, n2);
                    const double mx = double(q.x) - x, mz = double(q.z) - z;
                    const double miss = std::sqrt(mx * mx + mz * mz);
                    if (miss > r.miss) r.miss = miss;
                    const double naive = std::fabs(double(p.y) - double(q.y));
                    if (naive > r.naive) r.naive = naive;
                }
            }
        }
    }
    r.mean = n ? sum / n : 0.0;
    return r;
}
}  // namespace

int run_sea_report(const engine::TestRun&) {
    const char* path = "build/sea_report.txt";
    FILE* f = std::fopen(path, "w");
    if (!f) return 1;
    engine::Weather weather;
    std::string err;
    if (!weather.load("worldgen/data/archetypes.json", err)) {
        std::fprintf(f, "%s\n", err.c_str());
        std::fclose(f);
        return 1;
    }
    weather.set_seed(1);
    weather.set_heading(0.6f);

    std::fprintf(f, "The sea surface, measured from engine/render/water_wave.h -- the same\n");
    std::fprintf(f, "text the shader compiles -- raised by engine/world/weather.cpp.\n");
    std::fprintf(f, "Heights are crest to trough over a 420 m patch at two times.\n\n");

    bool ok = true;
    double worst_mean = 0.0;
    auto check_mean = [&](const SeaStats& st) {
        const double am = std::fabs(st.mean);
        if (am > worst_mean) worst_mean = am;
        if (am > 0.05) ok = false;
    };

    // 1. The wind sea alone, deep water, steady wind (the sea fully answered).
    std::fprintf(f, "1. wind sea alone (no swell), deep water:\n");
    std::fprintf(f, "%-7s %8s %8s %9s %9s %9s %9s %9s\n", "wind", "storm", "Hs-m", "crest-m",
                 "trough-m", "height-m", "max-slope", "mean-m");
    const float winds[] = {0.5f, 2.0f, 3.5f, 6.0f, 10.0f, 15.0f, 20.0f, 24.0f};
    double inv_miss = 0.0;
    for (float u : winds) {
        weather.set_wind(u);
        weather.set_swell(0.0f);
        const engine::WeatherState w = weather.at(1000.0);
        const WwSea sea = weather.sea(w);
        const SeaStats st = measure_sea(sea, 1e4f, true);
        check_mean(st);
        if (st.miss > inv_miss) inv_miss = st.miss;
        double m0 = 0.0;
        for (int i = 0; i < WW_WAVES; ++i) m0 += 0.5 * double(sea.amp[i]) * sea.amp[i];
        std::fprintf(f, "%-7.1f %8.2f %8.2f %9.2f %9.2f %9.2f %9.2f %9.4f   (naive waterline error %.3f m)\n",
                     u, w.storm, 4.0 * std::sqrt(m0), st.hi, st.lo, st.hi - st.lo, st.slope, st.mean, st.naive);
    }

    // 2. The swell alone.
    std::fprintf(f, "\n2. swell alone (a calm wind), deep water:\n");
    std::fprintf(f, "%-7s %9s %9s\n", "Hs-m", "height-m", "max-slope");
    const float swells[] = {0.25f, 1.0f, 2.5f};
    for (float hs : swells) {
        weather.set_wind(0.5f);
        weather.set_swell(hs);
        const SeaStats st = measure_sea(weather.sea(weather.at(1000.0)), 1e4f, false);
        check_mean(st);
        std::fprintf(f, "%-7.2f %9.2f %9.2f\n", hs, st.hi - st.lo, st.slope);
    }

    // 3. Depth, at a near gale with its swell: the waves die towards the
    // shore, the long ones first, and nothing stands much taller than the
    // water is deep. The cap is on the significant height (WW_BREAK_HS x
    // depth); the biggest single wave of a random sea runs ~1.6-1.9 times
    // that, so the check is the tallest wave in the patch against 1.1 x
    // depth -- a wave that size is breaking, which is the point.
    std::fprintf(f, "\n3. depth, at 15 m/s wind with a 2 m swell:\n");
    std::fprintf(f, "%-8s %9s %9s %10s\n", "depth-m", "height-m", "limit-m", "verdict");
    weather.set_wind(15.0f);
    weather.set_swell(2.0f);
    const WwSea gale = weather.sea(weather.at(1000.0));
    const float depths[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f, 32.0f, 64.0f, 1e4f};
    double prev = 0.0;
    bool grows = true, held = true;
    for (float d : depths) {
        const SeaStats st = measure_sea(gale, d, d < 100.0f);
        check_mean(st);
        if (st.miss > inv_miss) inv_miss = st.miss;
        const double h = st.hi - st.lo;
        const double limit = 1.1 * d;
        const bool deep = d > 1000.0f;
        const bool in = deep || h <= limit + 0.01;
        if (!in) held = false;
        if (h + 0.01 < prev) grows = false;
        prev = h;
        std::fprintf(f, "%-8.2f %9.2f %9.2f %10s\n", deep ? 9999.0f : d, h,
                     deep ? 0.0 : limit, deep ? "deep" : (in ? "ok" : "TOO TALL"));
    }
    std::fprintf(f, "waves grow with depth up to deep water: %s\n", grows ? "PASS" : "FAIL");
    std::fprintf(f, "no wave taller than its water can hold: %s\n", held ? "PASS" : "FAIL");
    if (!grows || !held) ok = false;

    // 3b. Whitecaps: the trains' folding measure (ww_surface_with's Jacobian,
    // 1 on still water, 0 where a crest folds) against the share of the sea
    // that is whitecap at each wind, Monahan's fit W = 3.84e-6 U^3.41. The
    // J at that quantile is the threshold water.hlsl's foam is fitted to.
    std::fprintf(f, "\n3b. whitecaps: the trains' Jacobian J at the Monahan coverage, deep water, steady wind:\n");
    std::fprintf(f, "%-7s %10s %8s %8s %8s %12s\n", "wind", "Monahan-%", "J 1%", "J 5%", "J 20%", "J@Monahan");
    const float cap_winds[] = {4.0f, 6.0f, 8.0f, 10.0f, 12.0f, 15.0f, 18.0f, 20.0f, 24.0f};
    for (float u : cap_winds) {
        weather.set_wind(u);
        weather.set_swell(0.0f);
        const WwSea sea = weather.sea(weather.at(1000.0));
        const ww_float3 loc = ww_local(sea, 1e4f, 1.0f, 0.0f);
        std::vector<float> js;
        js.reserve(160 * 160 * 2);
        for (int ti = 0; ti < 2; ++ti) {
            const float t = ti == 0 ? 0.0f : 7.3f;
            for (int j = 0; j < 160; ++j) {
                for (int i = 0; i < 160; ++i) {
                    const float x = -210.0f + 420.0f * float(i) / 159.0f;
                    const float z = -210.0f + 420.0f * float(j) / 159.0f;
                    ww_float3 nrm;
                    float jac = 1.0f;
                    ww_surface_with(x, z, t, sea, 1e4f, 1.0f, 0.0f, loc.x, loc.y, nrm, jac);
                    js.push_back(jac);
                }
            }
        }
        std::sort(js.begin(), js.end());
        auto q = [&](double share) { return js[size_t((share < 0.999 ? share : 0.999) * double(js.size() - 1))]; };
        const double w0 = 3.84e-6 * std::pow(double(u), 3.41), w = w0 < 0.3 ? w0 : 0.3;
        std::fprintf(f, "%-7.1f %10.2f %8.3f %8.3f %8.3f %12.3f\n", u, 100.0 * w, q(0.01), q(0.05), q(0.20), q(w));
    }

    // 4. The automatic weather over six hours of four seeds: how often each wind.
    std::fprintf(f, "\n4. automatic weather, seeds 1-4, six hours each sampled every 10 s:\n");
    weather.set_auto();
    int bins[6] = {0, 0, 0, 0, 0, 0};
    const char* names[6] = {"calm <2", "light 2-5", "moderate 5-8", "fresh 8-14", "strong 14-18", "gale 18+"};
    double worst_swell = 0.0;
    const int per_seed = 2160, samples = 4 * per_seed;
    for (int k = 0; k < samples; ++k) {
        if (k % per_seed == 0) weather.set_seed(uint32_t(1 + k / per_seed));
        const engine::WeatherState w = weather.at(double(k % per_seed) * 10.0);
        const float u = w.wind_speed;
        bins[u < 2 ? 0 : u < 5 ? 1 : u < 8 ? 2 : u < 14 ? 3 : u < 18 ? 4 : 5]++;
        if (w.swell_hs > worst_swell) worst_swell = w.swell_hs;
    }
    for (int b = 0; b < 6; ++b) std::fprintf(f, "  %-13s %5.1f%%\n", names[b], 100.0 * bins[b] / samples);
    std::fprintf(f, "  biggest swell %.2f m\n", worst_swell);

    // 4a. The wind's shifts: start to start, timed off the heading itself.
    {
        const engine::WeatherSettings& ws = weather.settings();
        double gap_lo = 1e9, gap_hi = 0.0, gap_sum = 0.0, by_lo = 1e9, by_hi = 0.0;
        int gaps = 0;
        for (uint32_t sd = 1; sd <= 16; ++sd) {
            weather.set_seed(sd);
            double last = -1.0, from = 0.0;
            float prev = weather.heading_at(0.0);
            bool moving = false;
            for (int k = 1; k <= 6 * 3600 * 2; ++k) {
                const double t = 0.5 * k;
                const float h = weather.heading_at(t);
                const bool m = std::fabs(h - prev) > 1e-5f;
                if (m && !moving) {
                    if (last >= 0.0) {
                        const double g = t - last;
                        gap_lo = (std::min)(gap_lo, g);
                        gap_hi = (std::max)(gap_hi, g);
                        gap_sum += g;
                        ++gaps;
                    }
                    last = t;
                    from = prev;
                } else if (!m && moving) {
                    const double by = std::fabs(h - from) * 57.29578;
                    by_lo = (std::min)(by_lo, by);
                    by_hi = (std::max)(by_hi, by);
                }
                moving = m;
                prev = h;
            }
        }
        const bool in = gaps > 0 && gap_lo >= ws.veer_every_s[0] - 1.0 && gap_hi <= ws.veer_every_s[1] + 1.0;
        std::fprintf(f, "\n4a. the wind's shifts, seeds 1-16, six hours each: %d gaps, %.0f to %.0f s (mean %.0f), "
                        "each turning %.0f to %.0f degrees: %s\n",
                     gaps, gap_lo, gap_hi, gaps ? gap_sum / gaps : 0.0, by_lo, by_hi, in ? "PASS" : "FAIL");
        if (!in) ok = false;
    }

    // 4b. The climate: the share of time the sky is clear, rains and
    // thunders, against archetypes.json's weather.climate. The dial alone
    // (no lags), 32 seeds of a day each, so the sample is ~5,000 periods of
    // the storm noise and the shares are good to about a per cent.
    {
        const engine::WeatherSettings& ws = weather.settings();
        const int seeds = 32, per = 8640;  // a day at 10 s
        long n_clear = 0, n_rain = 0, n_thunder = 0, total = 0;
        double rain_spell = 0.0, dry_spell = 0.0;
        long rain_spells = 0, dry_spells = 0;
        for (int sd = 0; sd < seeds; ++sd) {
            weather.set_seed(uint32_t(100 + sd));
            bool was_rain = false;
            double run = 0.0;
            for (int k = 0; k < per; ++k) {
                const float s = weather.storm_at(double(k) * 10.0);
                const bool r = s > ws.rain_storm[0];
                n_clear += s < engine::Weather::kClearStorm;
                n_rain += r;
                n_thunder += s > ws.thunder_storm;
                ++total;
                if (k > 0 && r != was_rain) {
                    if (was_rain) { rain_spell += run; ++rain_spells; } else { dry_spell += run; ++dry_spells; }
                    run = 0.0;
                }
                was_rain = r;
                run += 10.0;
            }
        }
        const double c = double(n_clear) / total, r = double(n_rain) / total, t = double(n_thunder) / total;
        const bool c_ok = std::fabs(c - ws.clear) < 0.03, r_ok = std::fabs(r - ws.rain) < 0.03,
                   t_ok = std::fabs(t - ws.thunder) < 0.02;
        std::fprintf(f, "\n4b. the climate, seeds 100-131, a day each:\n");
        std::fprintf(f, "  clear   %5.1f%% (data %4.1f%%) %s\n", 100.0 * c, 100.0 * ws.clear, c_ok ? "PASS" : "FAIL");
        std::fprintf(f, "  rain    %5.1f%% (data %4.1f%%) %s\n", 100.0 * r, 100.0 * ws.rain, r_ok ? "PASS" : "FAIL");
        std::fprintf(f, "  thunder %5.1f%% (data %4.1f%%) %s\n", 100.0 * t, 100.0 * ws.thunder, t_ok ? "PASS" : "FAIL");
        std::fprintf(f, "  a shower lasts %.1f min on average, the dry spell between %.1f min\n",
                     rain_spells ? rain_spell / rain_spells / 60.0 : 0.0, dry_spells ? dry_spell / dry_spells / 60.0 : 0.0);
        if (!(c_ok && r_ok && t_ok)) ok = false;
        weather.set_seed(1);
    }

    // 4c. The opening weather, drawn from each biome's own odds.
    {
        std::fprintf(f, "\n4c. a session's opening sky by biome row, 4000 draws each over 16 seeds (data in brackets):\n");
        for (int b = 0; b < weather.biome_climates(); ++b) {
            const float one = 1.0f;
            const engine::Climate c = weather.climate_of(&b, &one, 1);
            const int draws = 4000;
            int got[4] = {0, 0, 0, 0};
            for (int k = 0; k < draws; ++k) {
                if (k % 250 == 0) weather.set_seed(uint32_t(200 + k / 250));
                ++got[weather.draw_start(c, 37.0, worldgen::hash64(uint64_t(b) * 1000003ull + uint64_t(k)))];
            }
            const double d = draws, cl = got[0] / d, th = got[3] / d, ra = got[2] / d + th;
            const bool in = std::fabs(cl - c.clear) < 0.035 && std::fabs(ra - c.rain) < 0.035 &&
                            std::fabs(th - c.thunder) < 0.03;
            std::fprintf(f, "  biome %d: clear %4.1f%% (%2.0f), rain %4.1f%% (%2.0f), thunder %4.1f%% (%2.0f) %s\n", b,
                         100.0 * cl, 100.0 * c.clear, 100.0 * ra, 100.0 * c.rain, 100.0 * th, 100.0 * c.thunder,
                         in ? "PASS" : "FAIL");
            if (!in) ok = false;
        }
        weather.set_seed(1);
    }

    std::fprintf(f, "\nmean surface height must stay at sea level: worst |mean| %.4f m -> %s\n",
                 worst_mean, worst_mean <= 0.05 ? "PASS" : "FAIL (the sea rises with the weather)");
    const bool inv_ok = inv_miss <= 0.001;
    std::fprintf(f, "waterline inversion (%d Newton steps) lands within 1 mm of the asked point: "
                    "worst %.6f m -> %s\n", WW_INVERT_STEPS, inv_miss, inv_ok ? "PASS" : "FAIL (raise WW_INVERT_STEPS)");
    if (!inv_ok) ok = false;
    std::fprintf(f, "\nmax-slope is 1/n.y, so 1.00 is flat and the Gerstner limit is\n");
    std::fprintf(f, "where crests come to a point. Steepness rises with the storm\n");
    std::fprintf(f, "on purpose -- sharpening crests is most of what makes a\n");
    std::fprintf(f, "storm read as one rather than as calm water scaled up.\n");
    std::fclose(f);
    return ok ? 0 : 1;
}

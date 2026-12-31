int run_wake_test(const engine::TestRun&) {
    // --wake-test (ADR-026 phase 1): DOES IT DRAW A WAKE, and is it a
    // Kelvin wake? A pressure patch the size of a small hull is driven in
    // a straight line across calm deep water at U, the field is read
    // back, and two things the dispersion relation alone decides are
    // measured: the transverse waves along the track must be 2 pi U^2 / g
    // apart, and the wake's arms (where its waves are biggest) must lie
    // about 19.5 degrees off the track. Then the MUTANT -- every
    // wavelength at one speed, as a plain wave equation has it -- must
    // fail both, or the checks were measuring something else. Then the
    // field must die away once nothing presses on it.
    FILE* f = std::fopen("build/wake_test.txt", "w");
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    auto fmt = [](const char* tx, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
        char buf[512];
        std::snprintf(buf, sizeof buf, tx, a, b, c, d);
        return std::string(buf);
    };
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.params().sea_level;
    // Calm by default: the trains are not what is measured.
    // BIOMES_WAKE_SEA=<0..1> sets the weather's dial (a breeze, to judge
    // the look where the wind's ripples compete), and BIOMES_WAKE_PLAIN=1
    // takes the look away -- no slope gain, crest tint, slick, white water,
    // bubbles or caustics -- for the before of a before-and-after.
    {
        const char* s = std::getenv("BIOMES_WAKE_SEA");
        g_world.set_sea_state(s ? float(std::atof(s)) : 0.0f);
    }
    g_renderer.set_rain_on(false);
    engine::Wakes& W = g_renderer.wakes();
    if (const char* plain = std::getenv("BIOMES_WAKE_PLAIN")) {
        if (plain[0] == '1') {
            engine::Wakes::Tuning pt = W.tuning();
            pt.slope_gain = 1.0f;
            pt.crest_tint = pt.slick = pt.white = pt.bubbles = pt.caustics = 0.0f;
            g_renderer.set_wake_tuning(pt);
        }
    }
    check(W.ready(), "the wakes' solver is up");
    // Open deep water: 5 m or more under the middle and every point of
    // rings at 25, 45 and 60 m.
    float wx = 0.0f, wz = 0.0f;
    bool found = false;
    for (float r = 0.0f; r < 4000.0f && !found; r += 16.0f) {
        const int n = (std::max)(1, int(6.2831853f * r / 16.0f));
        for (int a = 0; a < n && !found; ++a) {
            const float x = g_spawn.x + r * std::sin(6.2831853f * float(a) / float(n));
            const float z = g_spawn.z + r * std::cos(6.2831853f * float(a) / float(n));
            if (sea - wg.height(x, z) < 5.0f) continue;
            bool ok = true;
            for (float rr = 25.0f; rr <= 60.0f && ok; rr += 17.5f)
                for (int q = 0; q < 24 && ok; ++q) {
                    const float qa = 6.2831853f * float(q) / 24.0f;
                    ok = sea - wg.height(x + rr * std::sin(qa), z + rr * std::cos(qa)) > 4.0f;
                }
            if (ok) { wx = x; wz = z; found = true; }
        }
    }
    check(found, "open deep water (60 m round) near the spawn");
    if (found && W.ready()) {
        std::fprintf(f, "the water: (%.1f, %.1f), %.1f m from the spawn, %.1f m deep\n", wx, wz,
                     std::sqrt((wx - g_spawn.x) * (wx - g_spawn.x) + (wz - g_spawn.z) * (wz - g_spawn.z)),
                     sea - wg.height(wx, wz));
        g_renderer.set_vsync(false);
        // The camera holds still over the middle (the window follows the
        // camera), looking down.
        g_camera.x = wx; g_camera.y = sea + 60.0f; g_camera.z = wz;
        g_camera.yaw = 0.0f;
        g_camera.pitch = -1.45f;
        double t = 0.0;
        const float dt = 1.0f / 60.0f;
        const float U = 2.5f;              // m/s: transverse waves 4.0 m apart
        const float lam_kelvin = 6.2831853f * U * U / 9.81f;
        engine::Wakes::Source hull;
        hull.along = 1.5f;                 // a 3 m hull: Froude 0.46 on its length, Kelvin's regime
        hull.across = 0.75f;
        hull.heading[0] = -1.0f; hull.heading[1] = 0.0f;
        hull.pressure_m = 0.15f;
        // The turbulence a pass stirs in, as wake_sources_frame works it out
        // for a hull: the data's `stir` behind it at 2 m/s and over.
        hull.stir = engine::Wakes::stir_rate(g_renderer.wakes().tuning(), U, hull.along, 1.0f);
        auto frame = [&](const engine::Wakes::Source* s) {
            std::vector<engine::Wakes::Source> v;
            if (s) v.push_back(*s);
            g_renderer.set_wake_sources(v);
            sync_sea(float(t));
            engine::ViewConstants vc = {};
            fill_view(g_camera, g_res_w, g_res_h, float(t), vc);
            g_renderer.render(vc);
            t += dt;
        };
        std::vector<float> turb;
        auto read = [&](std::vector<float>& field) {
            W.request_readback();
            frame(nullptr);
            g_renderer.flush();
            return W.read(field, &turb);
        };
        struct Wake { double lam = 0, angle = 0, amp = 0; int crossings = 0, angles = 0; };
        // Drive it from +40 m to -25 m along x, then measure behind it.
        auto run = [&](float mutant_c, std::vector<float>& field, Wake& w, float& sx) {
            W.set_mutant(mutant_c);
            W.reset();
            for (int i = 0; i < 30; ++i) frame(nullptr);
            const double t0 = t;
            const float x0 = wx + 40.0f, run_s = 26.0f;
            while (t - t0 < run_s) {
                hull.x = x0 - U * float(t - t0);
                hull.z = wz;
                frame(&hull);
            }
            sx = hull.x;
            if (!read(field)) return false;
            // Along the track behind it: zero crossings of h from 6 to 30 m.
            std::vector<float> line;
            for (float d = 6.0f; d <= 30.0f; d += 0.05f)
                line.push_back(W.height_from(field, sx + d, wz));
            double first = -1, last = -1;
            for (size_t i = 1; i < line.size(); ++i)
                if ((line[i - 1] < 0.0f) != (line[i] < 0.0f)) {
                    const double d = 6.0 + 0.05 * double(i);
                    if (first < 0) first = d;
                    last = d;
                    ++w.crossings;
                }
            w.lam = w.crossings > 2 ? 2.0 * (last - first) / double(w.crossings - 1) : 0.0;
            // Across it: for each distance behind, where the wave energy
            // (h^2 over a metre of track) is greatest, either side.
            std::vector<double> ang;
            for (float d = 10.0f; d <= 34.0f; d += 1.0f) {
                double best = 0.0, by = 0.0;
                for (float y = 1.0f; y <= 22.0f; y += 0.25f) {
                    double e = 0.0;
                    for (float dd = -0.5f; dd <= 0.5f; dd += 0.25f) {
                        const float a = W.height_from(field, sx + d + dd, wz + y);
                        const float b = W.height_from(field, sx + d + dd, wz - y);
                        e += double(a) * a + double(b) * b;
                    }
                    if (e > best) { best = e; by = y; }
                }
                if (best > 0.0) ang.push_back(std::atan2(by, double(d)) * 57.2957795);
            }
            std::sort(ang.begin(), ang.end());
            w.angles = int(ang.size());
            w.angle = ang.empty() ? 0.0 : ang[ang.size() / 2];
            for (const float v : line) w.amp = (std::max)(w.amp, double(std::fabs(v)));
            return true;
        };
        std::vector<float> field;
        Wake k;
        float sx = 0.0f;
        const bool ran = run(0.0f, field, k, sx);
        check(ran, "the field was read back");
        std::fprintf(f, "\nKelvin (U %.2f m/s, a 3 m x 1.5 m hull pressing %.2f m): transverse waves %.2f m apart "
                        "(%d crossings; 2 pi U^2 / g = %.2f m), the arms at %.1f degrees (median of %d), "
                        "%.3f m high at most on the track\n",
                     U, hull.pressure_m, k.lam, k.crossings, lam_kelvin, k.angle, k.angles, k.amp);
        check(k.amp > 0.005, fmt("it makes waves: %.3f m on the track behind it", k.amp));
        check(std::fabs(k.lam - lam_kelvin) < 0.12 * lam_kelvin,
              fmt("the transverse waves are 2 pi U^2 / g apart: %.2f m against %.2f", k.lam, lam_kelvin));
        check(k.angle > 15.0 && k.angle < 24.0, fmt("the wake's arms are Kelvin's: %.1f degrees off the track (15..24)", k.angle));
        // THE TURBULENCE: white water right behind the hull and gone a
        // few hull lengths back; the slick a narrow lane along the track,
        // lasting.
        {
            const float white_near = W.channel_from(turb, sx + 2.0f, wz, 0);
            const float white_far = W.channel_from(turb, sx + 30.0f, wz, 0);
            const float slick_lane = W.channel_from(turb, sx + 20.0f, wz, 1);
            const float slick_side = W.channel_from(turb, sx + 20.0f, wz + 8.0f, 1);
            std::fprintf(f, "the turbulence: white water %.2f 2 m behind the hull and %.3f at 30 m; the slick %.2f "
                            "on the track 20 m back and %.3f 8 m to the side\n",
                         white_near, white_far, slick_lane, slick_side);
            check(white_near > 0.3f && white_far < 0.05f,
                  fmt("white water at the stern (%.2f) and gone 30 m back (%.3f)", white_near, white_far));
            check(slick_lane > 0.3f && slick_side < 0.1f,
                  fmt("the slick is a lane along the track (%.2f) and not beside it (%.3f)", slick_lane, slick_side));
        }
        // Stills: the field itself from above, and the sea as drawn.
        {
            engine::ViewConstants vc = {};
            g_renderer.set_water_debug(15.0f);
            fill_view(g_camera, g_res_w, g_res_h, float(t), vc);
            std::string err;
            check(g_renderer.capture(vc, "build/wake_field.bmp", err), "build/wake_field.bmp " + err);
            g_renderer.set_water_debug(0.0f);
            engine::Camera keep = g_camera;
            g_camera.x = sx - 4.0f; g_camera.y = sea + 4.0f; g_camera.z = wz - 7.0f;
            {
                // Forward is (sin yaw, cos yaw) (Camera::forward): face
                // the wake, 14 m behind where the hull stopped.
                const float ax = sx + 14.0f - g_camera.x, az = wz - g_camera.z;
                g_camera.yaw = std::atan2(ax, az);
            }
            g_camera.pitch = -0.28f;
            fill_view(g_camera, g_res_w, g_res_h, float(t), vc);
            check(g_renderer.capture(vc, "build/wake_sea.bmp", err), "build/wake_sea.bmp " + err);
            // Steeply down at it, from 7 m: where the surface reflects a few
            // percent and a wake's slope alone barely shows.
            g_camera.x = sx + 6.0f; g_camera.y = sea + 7.0f; g_camera.z = wz - 6.0f;
            {
                const float ax = sx + 14.0f - g_camera.x, az = wz - g_camera.z;
                g_camera.yaw = std::atan2(ax, az);
            }
            g_camera.pitch = -0.75f;
            fill_view(g_camera, g_res_w, g_res_h, float(t), vc);
            check(g_renderer.capture(vc, "build/wake_steep.bmp", err), "build/wake_steep.bmp " + err);
            g_camera = keep;
        }
        // The decay: twenty seconds with nothing pressing.
        {
            auto energy = [&](const std::vector<float>& fl) {
                double e = 0.0;
                for (size_t i = 0; i < fl.size(); i += 4) e += double(fl[i]) * fl[i];
                return e;
            };
            const double e0 = energy(field);
            const double t0 = t;
            while (t - t0 < 20.0) frame(nullptr);
            std::vector<float> later;
            read(later);
            const double e1 = energy(later);
            std::fprintf(f, "\nnothing pressing for 20 s: the field's energy %.3g -> %.3g (x%.2f)\n", e0, e1, e1 / (e0 > 0 ? e0 : 1));
            check(e1 < 0.6 * e0, fmt("it dies away once nothing presses on it (x%.2f in 20 s)", e1 / (e0 > 0 ? e0 : 1)));
        }
        // THE MUTANT: every wavelength at one speed, half the hull's.
        Wake m;
        run(0.5f * U, field, m, sx);
        W.set_mutant(0.0f);
        W.reset();
        std::fprintf(f, "\nthe mutant (omega = c k, c = U / 2: a plain wave equation): waves %.2f m apart (%d crossings), "
                        "the arms at %.1f degrees\n", m.lam, m.crossings, m.angle);
        const bool m_lam = std::fabs(m.lam - lam_kelvin) < 0.12 * lam_kelvin;
        const bool m_ang = m.angle > 15.0 && m.angle < 24.0;
        check(!(m_lam && m_ang), "the mutant fails the Kelvin checks (so they measure the dispersion)");
        // THE SHALLOWS: a splash in knee-deep water must still make rings.
        // The solver once damped everything over its last 40 cm of depth
        // a little every frame -- at 30 cm, x0.75 a frame, nothing in a
        // second -- so the water a player wades in had no wakes at all.
        {
            float sxw = 0.0f, szw = 0.0f;
            bool shallow = false;
            for (float r = 10.0f; r < 1500.0f && !shallow; r += 4.0f) {
                const int n = (std::max)(8, int(6.2831853f * r / 4.0f));
                for (int a = 0; a < n && !shallow; ++a) {
                    const float x = g_spawn.x + r * std::sin(6.2831853f * float(a) / float(n));
                    const float z = g_spawn.z + r * std::cos(6.2831853f * float(a) / float(n));
                    const float d = sea - wg.height(x, z);
                    if (d < 0.2f || d > 0.32f) continue;   // where 40 cm of damping bit
                    bool ok = true;   // shallow, not dry, for 3 m round
                    for (int q = 0; q < 8 && ok; ++q) {
                        const float qa = 6.2831853f * float(q) / 8.0f;
                        const float dq = sea - wg.height(x + 3.0f * std::sin(qa), z + 3.0f * std::cos(qa));
                        ok = dq > 0.15f && dq < 0.7f;
                    }
                    if (ok) { sxw = x; szw = z; shallow = true; }
                }
            }
            check(shallow, "knee-deep water near the spawn");
            if (shallow) {
                engine::Camera keep = g_camera;
                g_camera.x = sxw; g_camera.y = sea + 20.0f; g_camera.z = szw;
                W.reset();
                for (int i = 0; i < 10; ++i) frame(nullptr);
                engine::Wakes::Source splash;
                splash.x = sxw; splash.z = szw;
                splash.along = splash.across = 0.5f;
                splash.impulse_m = 0.05f;
                frame(&splash);
                const double t0 = t;
                while (t - t0 < 1.5) frame(nullptr);
                std::vector<float> sh;
                read(sh);
                float ring = 0.0f;
                for (float rr = 1.5f; rr <= 3.0f; rr += 0.25f)
                    for (int q = 0; q < 32; ++q) {
                        const float qa = 6.2831853f * float(q) / 32.0f;
                        ring = (std::max)(ring, std::fabs(W.height_from(sh, sxw + rr * std::sin(qa),
                                                                                      szw + rr * std::cos(qa))));
                    }
                std::fprintf(f, "\nthe shallows (%.2f m deep at (%.1f, %.1f)): a 5 cm splash's rings 1.5-3 m out "
                                "after 1.5 s, %.4f m at most\n",
                             sea - wg.height(sxw, szw), sxw, szw, ring);
                check(ring > 0.002f, fmt("a splash in knee-deep water makes rings (%.4f m 1.5-3 m out after 1.5 s)", ring));
                g_camera = keep;
            }
        }
        // PHASE 6: A WAKE IN SHALLOW WATER. The same hull at 2.6 m/s over
        // 1 m of water everywhere (one of the depth levels) and over 0.6 m
        // (between two): a transverse wave keeps pace with the hull, so
        // its length solves U^2 = (g / k) tanh(k d) -- 5.2 m at 1 m where
        // deep water makes 4.3 -- and the MUTANT with one deep level
        // everywhere (--no-wake-depth) must make the deep one. Not nearer
        // the critical speed sqrt(g d): there a transverse wave's energy
        // runs nearly as fast as the hull, the one x behind was made
        // x / (1 - n) back (n = cg / c), and no run in a 128 m window is
        // long enough (at 2.8 m/s it read 5.4 m against 7.1).
        {
            engine::Camera keep = g_camera;
            g_camera.x = wx; g_camera.y = sea + 60.0f; g_camera.z = wz;
            auto theory = [](float U, float d) {
                float k = 9.81f / (U * U);   // deep water's, then Newton on U^2 k - g tanh(k d)
                for (int i = 0; i < 40; ++i) {
                    const float th = std::tanh(k * d);
                    const float fk = U * U * k - 9.81f * th;
                    const float dfk = U * U - 9.81f * d * (1.0f - th * th);
                    k -= fk / dfk;
                }
                return 6.2831853f / k;
            };
            auto measure = [&](float U, float d, bool levels, float back) {
                W.set_depth_override(d);
                W.set_depth_levels(levels);
                W.reset();
                for (int i = 0; i < 10; ++i) frame(nullptr);
                engine::Wakes::Source hs = hull;
                const double t0 = t;
                const double run = 116.0 / double(U);
                while (t - t0 < run) {
                    hs.x = wx + 58.0f - U * float(t - t0);
                    hs.z = wz;
                    frame(&hs);
                }
                const float hx = hs.x;
                std::vector<float> field;
                read(field);
                W.set_depth_override(0.0f);
                W.set_depth_levels(true);
                // Zero crossings along the track 6-40 m behind.
                int cross = 0;
                double first = -1, last = -1;
                float prev = W.height_from(field, hx + 6.0f, wz);
                for (float s = 6.05f; s <= back; s += 0.05f) {
                    const float h = W.height_from(field, hx + s, wz);
                    if ((prev < 0.0f) != (h < 0.0f)) {
                        if (first < 0) first = s;
                        last = s;
                        ++cross;
                    }
                    prev = h;
                }
                return cross > 2 ? 2.0 * (last - first) / double(cross - 1) : 0.0;
            };
            const float U6 = 2.6f;
            const double deep = theory(U6, 100.0f), at1 = theory(U6, 1.0f), at06 = theory(U6, 0.6f);
            const double m1 = measure(U6, 1.0f, true, 30.0f), m1_mut = measure(U6, 1.0f, false, 30.0f);
            const double U2 = 1.9f;
            const double at06b = theory(float(U2), 0.6f), m06 = measure(float(U2), 0.6f, true, 24.0f);
            std::fprintf(f, "\nphase 6, a hull at %.1f m/s over 1 m of water: transverse waves %.2f m apart against "
                            "theory's %.2f (deep water %.2f); with one deep level (the mutant) %.2f. At %.1f m/s over "
                            "0.6 m (between two levels): %.2f m against %.2f (deep %.2f)\n",
                         double(U6), m1, at1, deep, m1_mut, U2, m06, at06b, double(theory(float(U2), 100.0f)));
            (void)at06;
            check(std::fabs(m1 - at1) < 0.07 * at1,
                  fmt("over 1 m of water a wake's waves are as long as the depth makes them: %.2f m against %.2f", m1, at1));
            check(std::fabs(m1_mut - deep) < 0.07 * deep && std::fabs(m1_mut - at1) > 0.1 * at1,
                  fmt("... and with one deep level they are deep water's (%.2f m against %.2f)", m1_mut, deep));
            g_camera = keep;
        }
        // A TRACK THAT AGES OUT UNDER ITS HULL (the crash on waking from
        // a night's sleep): a hull pressing, then the clock jumping ten
        // minutes in one frame, then pressing again -- every crumb gone
        // while the hull is still there.
        {
            engine::FarWakes fw;
            engine::Wakes::Source hs;
            hs.x = 10.0f; hs.z = 20.0f;
            hs.pressure_m = 0.2f;
            hs.owner = 77;
            hs.hull = true;
            std::vector<engine::Wakes::Source> one(1, hs);
            for (int i = 0; i < 30; ++i) fw.update(1.0f / 60.0f, one, 90.0f);
            fw.update(562.0f, one, 90.0f);   // the night: every crumb older than 90 s
            fw.update(1.0f / 60.0f, one, 90.0f);
            one[0].x += 6.0f;
            fw.update(1.0f / 60.0f, one, 90.0f);
            std::vector<fw_float4> buf;
            fw.pack(buf, engine::FarWakes::Params(), 0.0f, 0.0f);
            check(fw.tracks() == 1 && buf.size() == size_t(FW_FLOAT4S) && buf[0].x == 1.0f,
                  fmt("a track survives a clock jump that ages out every crumb under its hull (%.0f tracks, %.0f drawn)",
                      double(fw.tracks()), double(buf.empty() ? 0.0f : buf[0].x)));
        }
        // PHASE 5: THE FAR WAKE (far_wake.h) against the solver, where both
        // reach. A hull runs straight through the window; behind it the
        // solver's field and the closed-form wake must be the SAME WAVES
        // -- correlated, not just alike in size -- and the gain that
        // matches them is printed (archetypes.json `far_gain`). Two speeds,
        // so the fit is not one speed's. A slick lane the same.
        {
            engine::Camera keep = g_camera;
            g_camera.x = wx; g_camera.y = sea + 60.0f; g_camera.z = wz;
            const float speeds[2] = {2.5f, 3.7f};
            const float runs[2] = {40.0f, 30.0f};
            for (int sv = 0; sv < 2; ++sv) {
                const float Us = speeds[sv];
                W.reset();
                g_renderer.far_wakes().clear();
                for (int i = 0; i < 10; ++i) frame(nullptr);
                engine::Wakes::Source hs = hull;
                hs.owner = 0x5151ull;
                hs.hull = true;
                hs.stir = engine::Wakes::stir_rate(W.tuning(), Us, hs.along, 1.0f);
                const double t0 = t;
                const float x0 = wx + 0.5f * Us * runs[sv];
                while (t - t0 < double(runs[sv])) {
                    hs.x = x0 - Us * float(t - t0);
                    hs.z = wz;
                    frame(&hs);
                }
                const float hx = hs.x;
                std::vector<fw_float4> buf;
                engine::FarWakes::Params fp = g_renderer.far_wake_params();
                fp.gain = 1.0f;
                fp.slick = 1.0f;
                g_renderer.far_wakes().pack(buf, fp, wx, wz);
                std::vector<float> field;
                const bool rd = read(field);
                check(rd, "the field read back for the far wake");
                if (FILE* fd = std::fopen(sv == 0 ? "build/far_dump.txt" : "build/far_dump2.txt", "w")) {
                        for (float by = -16.0f; by <= 16.0f; by += 0.25f)
                            for (float bx = 4.0f; bx <= 60.0f; bx += 0.25f) {
                                float dx, dz, sl;
                                const float hf = fw_far(hx + bx, wz + by, dx, dz, sl, buf.data());
                                std::fprintf(fd, "%.2f %.2f %.5f %.5f\n", bx, by, W.height_from(field, hx + bx, wz + by), hf);
                            }
                        std::fclose(fd);
                    }
                double shh = 0, sff = 0, shf = 0, tss = 0, tsf = 0, tff = 0;
                int n = 0;
                for (float bx = 14.0f; bx <= 46.0f; bx += 0.25f)
                    for (float by = -14.0f; by <= 14.0f; by += 0.25f) {
                        const float x = hx + bx, z = wz + by;
                        float dx, dz, sl;
                        const float hf = fw_far(x, z, dx, dz, sl, buf.data());
                        const float hsv = W.height_from(field, x, z);
                        shh += double(hsv) * hsv; sff += double(hf) * hf; shf += double(hsv) * hf;
                        const float ts = W.channel_from(turb, x, z, 1);
                        tss += double(ts) * ts; tsf += double(ts) * sl; tff += double(sl) * sl;
                        ++n;
                    }
                const double corr = shf / std::sqrt((std::max)(shh * sff, 1e-30));
                const double gain = shf / (std::max)(sff, 1e-30);
                const double scorr = tsf / std::sqrt((std::max)(tss * tff, 1e-30));
                const double sgain = tsf / (std::max)(tff, 1e-30);
                std::fprintf(f, "%sphase 5, the far wake against the solver 14-46 m behind a hull at %.1f m/s (%d points): "
                                "correlation %.3f, the gain that matches %.3f (shipping %.3f). The slick: correlation "
                                "%.3f, gain %.3f (shipping %.3f)\n",
                             sv == 0 ? "\n" : "", double(Us), n, corr, gain, double(W.tuning().far_gain), scorr, sgain,
                             double(W.tuning().far_slick));
                // The cusp is where the closed form is weakest (the solver's
                // arms are a finite hull's): 0.80 at 2.5 m/s, 0.57 at 3.7.
                check(corr > 0.5, fmt("the far wake is the solver's waves at %.1f m/s (correlation %.3f)", Us, corr));
                check(std::fabs(gain / double(W.tuning().far_gain) - 1.0) < 0.3,
                      fmt("... at the solver's size (the gain that matches %.3f, shipping %.3f)", gain, W.tuning().far_gain));
                check(scorr > 0.6 && std::fabs(sgain / double(W.tuning().far_slick) - 1.0) < 0.35,
                      fmt("the far slick is the solver's lane (correlation %.3f, gain %.3f)", scorr, sgain));
            }
            // THE PICTURE: a hull at 3.7 m/s (a raft at full sail) runs 200 m
            // down the longest stretch of open water from here, the camera
            // following it; then it looks back along the track from 30 m up,
            // with the far wake and without (build/wake_far.bmp,
            // wake_far_off.bmp). The window reaches 64 m from the camera:
            // past it, the far wake is all there is.
            {
                float best_len = 0.0f, dxb = 1.0f, dzb = 0.0f;
                for (int a = 0; a < 16; ++a) {
                    const float ang = 6.2831853f * float(a) / 16.0f;
                    const float ddx = std::sin(ang), ddz = std::cos(ang);
                    float len = 0.0f;
                    for (float s = 0.0f; s < 400.0f; s += 4.0f) {
                        if (sea - wg.height(wx + ddx * s, wz + ddz * s) < 3.0f) break;
                        len = s;
                    }
                    if (len > best_len) { best_len = len; dxb = ddx; dzb = ddz; }
                }
                const float run = (std::min)(best_len - 20.0f, 220.0f);
                std::fprintf(f, "phase 5's still: %.0f m of open water along (%.2f, %.2f)\n", run, dxb, dzb);
                if (run > 80.0f) {
                    W.reset();
                    g_renderer.far_wakes().clear();
                    engine::Wakes::Source hs = hull;
                    hs.owner = 0x5152ull;
                    hs.hull = true;
                    hs.heading[0] = dxb; hs.heading[1] = dzb;
                    const float Us = 3.7f;
                    hs.stir = engine::Wakes::stir_rate(W.tuning(), Us, hs.along, 1.0f);
                    const double t0 = t;
                    while (t - t0 < double(run / Us)) {
                        const float s = Us * float(t - t0);
                        hs.x = wx + dxb * s;
                        hs.z = wz + dzb * s;
                        g_camera.x = hs.x; g_camera.z = hs.z;   // the window follows
                        frame(&hs);
                    }
                    // Ahead of the hull and to one side, looking back down the track.
                    g_camera.x = hs.x + dxb * 12.0f - dzb * 14.0f;
                    g_camera.z = hs.z + dzb * 12.0f + dxb * 14.0f;
                    g_camera.y = sea + 30.0f;
                    const float ax = (hs.x - dxb * 70.0f) - g_camera.x, az = (hs.z - dzb * 70.0f) - g_camera.z;
                    g_camera.yaw = std::atan2(ax, az);
                    g_camera.pitch = -0.30f;
                    engine::ViewConstants vf = {};
                    fill_view(g_camera, g_res_w, g_res_h, float(t), vf);
                    std::string err2;
                    check(g_renderer.capture(vf, "build/wake_far.bmp", err2), "build/wake_far.bmp " + err2);
                    g_renderer.set_far_wakes(false);
                    check(g_renderer.capture(vf, "build/wake_far_off.bmp", err2), "build/wake_far_off.bmp " + err2);
                    g_renderer.set_far_wakes(true);
                    // ... and straight down from 140 m over the middle of the
                    // track (build/wake_far_top.bmp, _top_off.bmp).
                    g_camera.x = hs.x - dxb * 0.5f * run;
                    g_camera.z = hs.z - dzb * 0.5f * run;
                    g_camera.y = sea + 140.0f;
                    g_camera.yaw = std::atan2(dxb, dzb);
                    g_camera.pitch = -1.5f;
                    fill_view(g_camera, g_res_w, g_res_h, float(t), vf);
                    check(g_renderer.capture(vf, "build/wake_far_top.bmp", err2), "build/wake_far_top.bmp " + err2);
                    g_renderer.set_far_wakes(false);
                    check(g_renderer.capture(vf, "build/wake_far_top_off.bmp", err2), "build/wake_far_top_off.bmp " + err2);
                    g_renderer.set_far_wakes(true);
                    // What it costs: frames with the sea filling the view over
                    // the track, the far wake drawn and not, in alternating
                    // blocks (the GPU-bound frame's wall time, vsync off).
                    {
                        double ms[2] = {0, 0};
                        int cnt[2] = {0, 0};
                        for (int blk = 0; blk < 6; ++blk) {
                            const int on = blk & 1;
                            g_renderer.set_far_wakes(on != 0);
                            for (int i = 0; i < 20; ++i) frame(nullptr);
                            g_renderer.flush();
                            const auto c0 = std::chrono::steady_clock::now();
                            for (int i = 0; i < 120; ++i) frame(nullptr);
                            g_renderer.flush();
                            ms[on] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
                            cnt[on] += 120;
                        }
                        g_renderer.set_far_wakes(true);
                        std::fprintf(f, "phase 5's cost, %dx%d over the track: %.3f ms a frame with the far wake, %.3f without\n",
                                     int(g_renderer.width()), int(g_renderer.height()), ms[1] / cnt[1], ms[0] / cnt[0]);
                    }
                }
            }
            g_camera = keep;
            g_renderer.far_wakes().clear();
        }
        // PHASE 4: THE DENT A STILL SOURCE HOLDS, against own_dent's model,
        // which physics takes back out (nothing floats on its own dent).
        // A pressure P held still over a footprint stands the water P
        // lower once steady; the coarse window keeps no wave under the
        // split, so it holds a small footprint's dent low-passed.
        {
            engine::Camera keep = g_camera;
            g_camera.x = wx; g_camera.y = sea + 20.0f; g_camera.z = wz;
            const float sizes[5][2] = {{0.15f, 0.15f}, {0.3f, 0.3f}, {0.6f, 0.6f}, {1.0f, 0.18f}, {1.5f, 0.75f}};
            float worst = 0.0f;
            for (int si = 0; si < 5; ++si) {
                W.reset();
                engine::Wakes::Source sd;
                sd.x = wx; sd.z = wz;
                sd.along = sizes[si][0]; sd.across = sizes[si][1];
                sd.heading[0] = 1.0f; sd.heading[1] = 0.0f;
                sd.pressure_m = 0.1f;
                sd.owner = 0x1234ull;
                const double t0 = t;
                while (t - t0 < 25.0) frame(&sd);
                g_renderer.flush();   // latches the newest field, with its sources
                std::fprintf(f, "%s", si == 0 ? "\nphase 4: a still source's dent (P 0.10 m) in the field, against own_dent's model:\n" : "");
                const float offs[4] = {0.0f, 0.4f, 0.8f, 1.2f};
                for (int k = 0; k < 4; ++k) {
                    const float a = (std::max)(sd.along, 0.5f);
                    const float x = wx + offs[k] * a;
                    float h, dx, dz, mx, mz;
                    W.sample(x, wz, h, dx, dz);
                    const float m = W.own_dent(x, wz, sd.owner, false, mx, mz);
                    worst = (std::max)(worst, std::fabs(h - m));
                    std::fprintf(f, "  %.2f x %.2f m, %.1f of its length out: field %+.4f, model %+.4f\n",
                                 double(sd.along), double(sd.across), double(offs[k]), double(h), double(m));
                }
            }
            check(worst < 0.015f, fmt("own_dent models what the field holds of a still source's dent (worst %.4f m of 0.10)", worst));
            g_camera = keep;
        }
        // THE FINE WINDOW (phase 3): a swimmer-sized source -- 0.6 m across
        // at 1 m/s, Froude 0.41 on its length -- leaves a Kelvin wake whose
        // transverse waves are 2 pi U^2 / g = 0.64 m apart, under the split:
        // the fine window must carry it and the coarse one must not (the
        // band split counts nothing twice).
        {
            engine::Wakes& Wf = g_renderer.wakes_fine();
            engine::Camera keep = g_camera;
            g_camera.x = wx; g_camera.y = sea + 20.0f; g_camera.z = wz;
            W.reset();
            Wf.reset();
            for (int i = 0; i < 10; ++i) frame(nullptr);
            const float Us = 1.0f;
            engine::Wakes::Source sw;
            sw.along = sw.across = 0.3f;
            sw.heading[0] = -1.0f; sw.heading[1] = 0.0f;
            sw.pressure_m = g_renderer.wakes().tuning().character_pressure_m;   // a swimmer's, from the data
            const double t0 = t;
            while (t - t0 < 9.0) {
                sw.x = wx + 6.0f - Us * float(t - t0);
                sw.z = wz;
                frame(&sw);
            }
            const float ssx = sw.x;
            std::vector<float> fine, coarse;
            Wf.request_readback();
            W.request_readback();
            frame(nullptr);
            g_renderer.flush();
            const bool rf = Wf.read(fine), rc = W.read(coarse);
            check(rf && rc, "both windows read back");
            const float lam_s = 6.2831853f * Us * Us / 9.81f;
            int cross = 0;
            double first = -1, last = -1;
            float amp_f = 0.0f, amp_c = 0.0f;
            float prev = Wf.height_from(fine, ssx + 0.6f, wz);
            for (float d = 0.62f; d <= 4.5f; d += 0.02f) {
                const float h = Wf.height_from(fine, ssx + d, wz);
                if ((prev < 0.0f) != (h < 0.0f)) {
                    if (first < 0) first = d;
                    last = d;
                    ++cross;
                }
                prev = h;
                amp_f = (std::max)(amp_f, std::fabs(h));
                amp_c = (std::max)(amp_c, std::fabs(W.height_from(coarse, ssx + d, wz) -
                                                    W.height_from(coarse, ssx + 6.0f, wz)));
            }
            const double lam_f = cross > 2 ? 2.0 * (last - first) / double(cross - 1) : 0.0;
            std::fprintf(f, "\nthe fine window (a 0.6 m swimmer at %.1f m/s): transverse waves %.2f m apart "
                            "(%d crossings; 2 pi U^2 / g = %.2f m), %.4f m high on the track; the coarse window's "
                            "own ripple there %.4f m\n", Us, lam_f, cross, lam_s, amp_f, amp_c);
            check(amp_f > 0.003f && std::fabs(lam_f - lam_s) < 0.15 * lam_s,
                  fmt("the fine window carries a swimmer's wake: %.2f m apart against %.2f", lam_f, lam_s));
            // How big, from the data's swimmer: a swimmer's waves are
            // centimetres, not half a metre (0.25 m of head made 0.48 m).
            check(amp_f < 0.15f, fmt("... centimetres high, as a swimmer's are: %.3f m", amp_f));
            check(amp_c < 0.5f * amp_f,
                  fmt("... and the coarse one does not (%.4f against the fine's %.4f): nothing counted twice",
                      amp_c, amp_f));
            g_camera = keep;
        }
        for (int i = 0; i < 4; ++i) frame(nullptr);
    }
    std::fprintf(f, fails ? "\nFAILED: %d failed\n" : "\nALL PASSED: %d failed\n", fails);
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return fails;
}

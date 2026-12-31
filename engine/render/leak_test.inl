int run_leak_test(const engine::TestRun& args) {
    const std::string& hl = args.hl;
    // --leak-test (ADR-004 L6): the failure every GI is judged by.
    // A sphere of air dug 10 m under flat ground -- sealed, its roof six
    // metres of rock -- and the camera in it: with no light inside, its
    // luminance must be ~0, and a torch must fill it. Measured as the
    // exposure meter's mean (nits, 10-90% band) after 240 frames, each
    // config against the same chamber.
    std::remove("build/leak_report.txt");
    FILE* f = std::fopen("build/leak_report.txt", "w");
    if (!f) return 1;
    const engine::SeedGround& wg = g_world.ground();
    const float sea = wg.params().sea_level;
    bool site = false;
    float cx = 0.0f, cz = 0.0f, grade = 0.0f;
    // From the spawn, as every other mode starts: from (40, 40), the
    // pre-v16 centre, v18's archipelago put the search in the sea on
    // every seed tried, and the test reported nothing.
    for (int i = 0; i < 400 && !site; ++i) {
        const float x = g_spawn.x + 8.0f * float(i % 20) - 76.0f, z = g_spawn.z + 8.0f * float(i / 20) - 76.0f;
        const float h = wg.height(x, z);
        if (h < sea + 12.0f) continue;
        float worst = 0.0f;
        const float o[4][2] = {{6, 0}, {-6, 0}, {0, 6}, {0, -6}};
        for (int d = 0; d < 4; ++d) worst = (std::max)(worst, std::fabs(wg.height(x + o[d][0], z + o[d][1]) - h));
        if (worst > 1.5f) continue;
        site = true;
        cx = x; cz = z; grade = h;
    }
    if (!site) {
        std::fprintf(f, "no flat site near spawn\n");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return 1;
    }
    const float kR = 4.0f, kDepth = 10.0f;
    const float cy = grade - kDepth;
    int leak_frames = 240;
    {
        const size_t k = hl.find("--leak-frames ");
        if (k != std::string::npos) leak_frames = std::atoi(hl.c_str() + k + 14);
    }
    g_world.dig(cx, cy, cz, kR, -4.0f, 1);
    std::fprintf(f, "leak test (ADR-004 L6): a sphere of air r %.1f m, centre %.1f m under flat ground at (%.0f, %.1f, %.0f); "
                    "roof %.1f m of rock\n",
                 kR, kDepth, cx, cy, cz, kDepth - kR);
    std::fprintf(f, "\n");
    // `hf`: the heightfield GI; without it the bare two-hemisphere
    // fallback is what leaked 566 nits. (DDGI's probe configurations went
    // with hardware RT: git tag rt-last.)
    struct Cfg { const char* name; bool inside, torch, fog, hf; };
    const Cfg cfgs[] = {
        {"sealed, heightfield GI", true, false, true, true},
        {"sealed, heightfield GI, no mist", true, false, false, true},
        {"sealed, bare fallback (--no-hfgi)", true, false, true, false},
        {"sealed, heightfield GI, torch", true, true, true, true},
        {"outside, standing on the ground above", false, false, true, true},
    };
    double dark = -1.0, dark_clear = -1.0, fallback = -1.0, torch = -1.0;
    // The configurations below drive the mist themselves; put back what
    // the COMMAND LINE asked for afterwards, not an unconditional true.
    // Forced on, --no-fog was silently ignored by everything after this
    // point -- which is the whole hut section, where the mist in the
    // room turned out to be the entire residue.
    const bool fog_cmd = g_renderer.fog();
    // Settle inside first: the chamber is re-meshed over the first frames.
    {
        g_camera.x = cx; g_camera.y = cy; g_camera.z = cz;
        g_camera.yaw = 0.0f; g_camera.pitch = -0.35f;
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        std::string err;
        g_renderer.capture(v, "build/leak.bmp", err);
        for (int i = 0; i < 300; ++i) g_renderer.step_offscreen(v);
    }
    for (const Cfg& c : cfgs) {
        g_renderer.set_carried_torch(c.torch);
        g_renderer.set_fog(c.fog);
        g_renderer.set_hfgi(c.hf);
        if (c.inside) {
            g_camera.x = cx; g_camera.y = cy; g_camera.z = cz;
            g_camera.yaw = 0.0f; g_camera.pitch = -0.35f;
        } else {
            g_camera.x = cx; g_camera.y = grade + 1.7f; g_camera.z = cz + 6.0f;
            g_camera.yaw = 0.0f; g_camera.pitch = -0.3f;
        }
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        std::string err;
        g_renderer.capture(v, "build/leak.bmp", err);
        for (int i = 0; i < leak_frames; ++i) g_renderer.step_offscreen(v);
        char path[64];
        std::snprintf(path, sizeof path, "build/leak_%d.bmp", int(&c - cfgs));
        const bool ok = g_renderer.capture(v, path, err);
        const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
        // The meter's own target stops at EV100 -2 (0.03 nits), so read
        // its histogram instead: the mean of the 10-90% band, in log2,
        // the way the meter weighs it -- down to 0.001 nits.
        double nits = -1.0;
        if (ex.valid && !ex.bins.empty()) {
            double total = 0.0;
            for (unsigned b : ex.bins) total += b;
            const double step = (ex.log_max - ex.log_min) / double(ex.bins.size());
            double seen = 0.0, acc = 0.0, w = 0.0;
            for (size_t b = 0; b < ex.bins.size(); ++b) {
                const double lo = seen / total, hi = (seen + ex.bins[b]) / total;
                seen += ex.bins[b];
                const double in = (std::min)(hi, 0.9) - (std::max)(lo, 0.1);
                if (in <= 0.0) continue;
                acc += in * (ex.log_min + (double(b) + 0.5) * step);
                w += in;
            }
            if (w > 0.0) nits = std::exp2(acc / w);
        }
        std::fprintf(f, "  %-40s %s mean %.4g nits (EV100 %.2f) -> %s\n", c.name, ok ? "" : "CAPTURE FAILED", nits,
                     ex.ev100, path);
        if (c.inside && !c.torch && c.fog && c.hf) dark = nits;
        if (c.inside && !c.torch && !c.fog && c.hf) dark_clear = nits;
        if (c.inside && !c.torch && !c.hf) fallback = nits;
        if (c.inside && c.torch) torch = nits;
    }
    g_renderer.set_carried_torch(false);
    g_renderer.set_fog(fog_cmd);
    g_renderer.set_hfgi(true);
    // A full moon puts ~0.01 nits on a meadow; sealed and unlit must be
    // well under that.
    std::fprintf(f, "\nverdict: sealed and unlit, the heightfield GI %.3g nits with mist, %.3g without (%s) -- under "
                    "0.01, a moonlit meadow; the bare fallback leaks %.4g; a carried torch %.3g\n",
                 dark, dark_clear, dark >= 0.0 && dark < 0.01 && dark_clear < 0.01 ? "PASS" : "LEAKS", fallback, torch);
    // --- A HUT ON THE SURFACE (ADR-009 decision 8, phase 3) ------------
    // The chamber above is the failure a GI is judged by; this is the
    // same question asked of the thing a PLAYER makes. A sealed hut
    // standing in full daylight must read as a dark room.
    //
    // WHAT IT NOW MEASURES IS A SCALAR, not a flood. Phase 3
    // voxelised the pieces into the near field's 1 m lattice and told
    // the sky-access flood about them, and the flood's distance to
    // the sky was half the verdict here. That is gone: a 1 m lattice
    // cannot represent a doorway (build_gi.h), so a building is
    // one enclosure scalar on the sky term, cast against the pieces'
    // own boxes. So the check is the RATIO -- a sealed hut must land
    // at the floor that scalar is allowed, which says the rays really
    // were all blocked rather than most of them.
    //
    // THE TEST CARRIES ITS OWN CONTROL: `--no-build-gi` leaves the
    // hut drawn, shadowing and collidable, and tells the lighting
    // nothing about it. So the comparison is of one scene with
    // itself, and the only thing that moves is what it was told.
    {
        const float hx = cx + 24.0f, hz = cz;
        // BIOMES_LEAK_DECK lifts the WHOLE hut clear of the ground, deck,
        // walls, ceiling and eye together. A diagnostic control, not a
        // setting: the deck is laid at ONE height and the ground under a
        // 4 m footprint is not flat, so terrain can stand through it -- and
        // terrain inside a sealed room is lit as open meadow, because the
        // building layer tells the terrain nothing (ADR-012 decision 4).
        // Lifted, the room holds pieces only and the reading is the cache's.
        float leak_deck = 0.0f;
        if (const char* ld = std::getenv("BIOMES_LEAK_DECK")) leak_deck = float(std::atof(ld));
        // BIOMES_LEAK_NOFLOOR leaves the deck out: the room is walls and
        // a ceiling standing on bare TERRAIN, which is what most people
        // build first and which the building layer tells the terrain
        // nothing about (ADR-012 decision 4). A diagnostic, to put a
        // number on that seam.
        const bool leak_nofloor = std::getenv("BIOMES_LEAK_NOFLOOR") != nullptr;
        const float hgy = wg.height(hx, hz) + leak_deck;
        std::fprintf(f, "\na hut on the surface at (%.0f, %.1f, %.0f), 4 m across, two courses of "
                        "wall and a roof\n", hx, hgy, hz);
        const int t_floor = g_pieces.find("wood_floor_2x2");
        const int t_wall = g_pieces.find("wood_wall_2x2");
        const int t_roof = g_pieces.find("wood_roof_2x2");
        if (!g_build_ok || t_floor < 0 || t_wall < 0 || t_roof < 0) {
            std::fprintf(f, "  VOID: the piece table did not load\n");
        } else {
            auto yq = [](float deg, float q[4]) {
                const float r = deg * 3.14159265f / 180.0f;
                q[0] = 0.0f; q[1] = std::sin(r * 0.5f); q[2] = 0.0f; q[3] = std::cos(r * 0.5f);
            };
            uint32_t door[2] = {0, 0};
            // The wall the window goes in: the lower course of the +z
            // side, its +x half, captured the way the doorway's two
            // are so nothing has to search for it later.
            uint32_t win_wall = 0;
            float q0[4];
            yq(0.0f, q0);
            // ALL FOUR TILES AT ONE HEIGHT, and the walls on top of
            // them. Laid at each tile's own ground the deck steps by a
            // few centimetres over this site, which leaves a hairline
            // slot between a tile's top and the wall standing on it --
            // and a slot is a real opening: once the rays reached below
            // the horizon (build_gi.h) a "sealed" hut read 30% open
            // through it. The word is sealed or the test says nothing.
            for (int i = 0; i < 4 && !leak_nofloor; ++i) {
                const float px = hx + ((i & 1) ? 1.0f : -1.0f), pz = hz + ((i & 2) ? 1.0f : -1.0f);
                const float p[3] = {px, hgy, pz};
                g_structures.place(t_floor, p, q0, 0.0);
            }
            const float top = hgy + 0.12f;
            for (int course = 0; course < 2; ++course)
                for (int side = 0; side < 4; ++side)
                    for (int half = 0; half < 2; ++half) {
                        const float al = half ? 1.0f : -1.0f;
                        float p[3], q[4];
                        if (side == 0) { p[0] = hx + al; p[2] = hz - 2.0f; yq(0.0f, q); }
                        else if (side == 1) { p[0] = hx + al; p[2] = hz + 2.0f; yq(0.0f, q); }
                        else if (side == 2) { p[0] = hx - 2.0f; p[2] = hz + al; yq(90.0f, q); }
                        else { p[0] = hx + 2.0f; p[2] = hz + al; yq(90.0f, q); }
                        p[1] = top + 2.0f * float(course);
                        const uint32_t id = g_structures.place(t_wall, p, q, 0.0);
                        if (side == 0 && half == 0) door[course] = id;
                        if (side == 1 && half == 1 && course == 0) win_wall = id;
                    }
            // A FLAT CEILING OF FLOOR PIECES, not a gabled roof. Two
            // 2x2 roof slopes over a square hut leave the two GABLE
            // ENDS open -- four square metres of sky each -- and the
            // first version of this measured 29.6 nits inside a "sealed"
            // hut that was open to the sky at both ends. The word is
            // sealed or the test says nothing.
            (void)t_roof;
            for (int i = 0; i < 4; ++i) {
                const float p[3] = {hx + ((i & 1) ? 1.0f : -1.0f), top + 4.0f,
                                    hz + ((i & 2) ? 1.0f : -1.0f)};
                g_structures.place(t_floor, p, q0, 0.0);
            }
            g_renderer.set_structures(&g_structures);
            build_world_changed();

            // Eye height inside, and the same spot as it was in the
            // open before the hut went up.
            int sky_dist = 0;
            auto measure = [&](const char* name, const char* path,
                              float tsec = 0.0f, bool quiet = false) {
                g_camera.x = hx; g_camera.y = hgy + 1.5f; g_camera.z = hz;
                g_camera.yaw = 0.0f; g_camera.pitch = -0.1f;
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsec, v);
                std::string err;
                if (!quiet) {
                    g_renderer.capture(v, path, err);
                    for (int i = 0; i < leak_frames; ++i) g_renderer.step_offscreen(v);
                }
                g_renderer.capture(v, path, err);
                const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
                double nits = -1.0;
                if (ex.valid && !ex.bins.empty()) {
                    double total = 0.0;
                    for (unsigned b : ex.bins) total += b;
                    const double step = (ex.log_max - ex.log_min) / double(ex.bins.size());
                    double seen = 0.0, acc = 0.0, w = 0.0;
                    for (size_t b = 0; b < ex.bins.size(); ++b) {
                        const double lo2 = seen / total, hi2 = (seen + ex.bins[b]) / total;
                        seen += ex.bins[b];
                        const double in = (std::min)(hi2, 0.9) - (std::max)(lo2, 0.1);
                        if (in <= 0.0) continue;
                        acc += in * (ex.log_min + (double(b) + 0.5) * step);
                        w += in;
                    }
                    if (w > 0.0) nits = std::exp2(acc / w);
                }
                // The flood's distance to the sky is printed for what
                // it still means -- the field's and the edits' own
                // sealing -- and is no longer part of the verdict: a
                // hut is not in the flood any more, so over open
                // ground it reads 0 whether or not one is standing
                // here.
                const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                if (!quiet)
                std::fprintf(f, "  %-44s mean %.4g nits (EV100 %.2f), %zu boxes, the enclosure at "
                                "the eye %.3f (the AIR's own, accumulated %.3f), the camera %d m "
                                "from the sky by path (darkness "
                                "%.2f) -> %s\n",
                             name, nits, ex.ev100, g_renderer.build_boxes(),
                             g_renderer.build_enclosure_at(eye),
                             g_renderer.build_cam_enclosure(),
                             g_renderer.near_field().camera_sky_dist(),
                             g_renderer.near_field().camera_dark(), path);
                sky_dist = g_renderer.near_field().camera_sky_dist();
                return nits;
            };
            const double sealed_told = measure("sealed, the GI told", "build/leak_hut.bmp");
            const float eye0[3] = {hx, hgy + 1.5f, hz};
            const float sealed_enc = g_renderer.build_enclosure_at(eye0);
            // WHERE THE SCALAR ACTUALLY LANDS, over the surfaces a room
            // is made of and not only at the eye: the shader evaluates it
            // per pixel, and the mean of the picture is what the meter
            // reads. Printed before anything is measured, so a reading
            // that disagrees with the nits says which of the two is wrong.
            {
                const char* nm[] = {"floor centre", "floor corner", "wall face",
                                    "ceiling under", "mid air"};
                const float pt[5][3] = {{hx, hgy + 0.14f, hz},
                                        {hx + 1.8f, hgy + 0.14f, hz + 1.8f},
                                        {hx, hgy + 2.0f, hz + 1.88f},
                                        {hx, hgy + 4.0f, hz},
                                        {hx, hgy + 1.5f, hz}};
                std::fprintf(f, "  the enclosure over the room:");
                for (int k = 0; k < 5; ++k)
                    std::fprintf(f, " %s %.3f;", nm[k], g_renderer.build_enclosure_at(pt[k]));
                std::fprintf(f, "\n");
            }
            const int d_sealed = sky_dist;
            g_renderer.set_build_gi(false);
            const double sealed_blind = measure("sealed, the GI NOT told (--no-build-gi)",
                                                "build/leak_hut_blind.bmp");
            const int d_blind = sky_dist;
            g_renderer.set_build_gi(true);

            // --- A LAMP IN THE SEALED ROOM (ADR-010 decision 7, phase 6) ---
            //
            // The room above is as dark as a timber shell is allowed to
            // be. Put one emissive piece in it and it must light up --
            // through the probe volume, with no entry in the light list
            // and no shadow map -- and NOTHING OUTSIDE IT MAY CHANGE,
            // which is the half that says the rays are occluded properly
            // rather than the lamp simply being added everywhere. The hut
            // is still sealed here, and the lamp is taken away again
            // before the doorway is opened, so every measurement after
            // this one is what it always was.
            bool ok_emit = false;
            bool ok_gone = false;
            {
                const int t_lamp = g_pieces.find("mushroom_lamp");
                if (t_lamp < 0) {
                    std::fprintf(f, "  VOID: no emissive piece in the table\n");
                } else {
                    // Against the inside of the +z wall, a metre up.
                    const float lp[3] = {hx, top + 0.5f, hz + 1.8f};
                    const uint32_t lamp = g_structures.place(t_lamp, lp, q0, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    const double lit_day = measure("sealed, with one mushroom lamp in it",
                                                   "build/leak_hut_lamp.bmp");
                    // AND AT NIGHT, WHICH IS WHAT A LAMP IS FOR. By day
                    // a sealed shed is already at its floor of the open
                    // sky -- 5% of a daylit world is a dim but usable
                    // room -- and a lamp that doubled THAT would be a
                    // floodlight. The night reading is the one the
                    // verdict rests on; the daylight one is printed
                    // because "it is worth little at noon" is the right
                    // answer and should be seen to be true.
                    const float hour = g_renderer.time_of_day();
                    g_renderer.set_time_of_day(23.0f);
                    const double lit = measure("the same, at 23:00",
                                               "build/leak_hut_lamp_night.bmp");
                    // THE CONTROL IS THE LAMP ITSELF: --no-build-emit
                    // leaves the panel placed, drawn and GLOWING and
                    // tells the room nothing, so the only thing that
                    // moves between these two is the light it sheds.
                    // AND THE EYE KNOWS IT IS THERE. An emissive
                    // piece is a light in view by every meaning the
                    // player has -- it is the thing making the room
                    // visible -- but it is not in the light list, so
                    // dark vision metered a room lit by a lamp panel
                    // as UNLIT and held the eye at the open-sky floor.
                    // Measured here because this is the one room in
                    // the engine lit by an emitter and nothing else.
                    const float lamp_lux = g_renderer.light_lux_at_eye();
                    const float lamp_seen = g_renderer.light_presence();
                    const float gain = g_renderer.build_emit();
                    g_renderer.set_build_emit(0.0f);
                    const double lamp_dark =
                        measure("at 23:00, its light not told (--no-build-emit)",
                                "build/leak_hut_lamp_off.bmp");
                    g_renderer.set_build_emit(gain);
                    g_renderer.set_time_of_day(hour);
                    // WHERE ITS LIGHT LANDS, exactly rather than through
                    // the lattice: out along the panel's own normal, and
                    // the same height two metres outside the wall it
                    // hangs on. Outside must be ZERO and not merely
                    // small -- every one of the thirty-two rays blocked,
                    // which is a statement a nit count cannot make.
                    //
                    // THE NEAR POINT IS WHAT IS ASSERTED, and the reason
                    // is that this is ONE estimate and not the volume's
                    // accumulated one: a square metre seen from two
                    // metres is a third of a ray in thirty-two, so a
                    // single turn finding none of it is the honest
                    // answer and not a fault. Half a metre out it is
                    // most of the cap and no turn can miss it.
                    const bool ok_seen = lamp_lux > 0.0f && lamp_seen > 0.5f;
                    std::fprintf(f, "  the lamp is a LIGHT IN VIEW: %.3g lux on the ground "
                                    "under the eye, light presence %.2f -- %s\n",
                                 double(lamp_lux), double(lamp_seen),
                                 ok_seen ? "PASS" : "FAIL");
                    const float lz[4] = {0.5f, 1.0f, 2.0f, 3.0f};
                    double lux[4] = {0, 0, 0, 0};
                    for (int k = 0; k < 4; ++k) {
                        const float at[3] = {hx, top + 1.0f, hz + 1.74f - lz[k]};
                        float v[3] = {0, 0, 0};
                        g_renderer.build_emit_at(at, v);
                        lux[k] = (v[0] + v[1] + v[2]) / 3.0;
                    }
                    const float c_out[3] = {hx, top + 1.0f, hz + 4.0f};
                    float lux_out[3] = {0, 0, 0};
                    g_renderer.build_emit_at(c_out, lux_out);
                    const double lo = (lux_out[0] + lux_out[1] + lux_out[2]) / 3.0;
                    ok_emit = g_renderer.build_emitters() == 1 && lux[0] > 20.0 && lo == 0.0 &&
                              lit > lamp_dark * 1.5;
                    std::fprintf(f, "  the lamp: %zu emitter(s); out along its normal %.4g / "
                                    "%.4g / %.4g / %.4g lux at 0.5 / 1 / 2 / 3 m, and %.4g two "
                                    "metres outside its wall; the room at 23:00 %.3g nits "
                                    "against %.3g with its light not told (%.1fx), by day "
                                    "%.3g -- %s\n",
                                 g_renderer.build_emitters(), lux[0], lux[1], lux[2], lux[3],
                                 lo, lit, lamp_dark, lamp_dark > 0.0 ? lit / lamp_dark : 0.0,
                                 lit_day, ok_emit ? "PASS" : "FAIL");
                    // WHAT THE DIRECTION BUYS (ADR-010 decision 7).
                    // The payload is a mean radiance AND the mean
                    // direction the light came from, and the first
                    // version of it had only the radiance, on the
                    // argument that an emitter breaks a room's
                    // symmetry by POSITION where the sky can only be
                    // told apart by occlusion. This is what that
                    // argument was worth: both readings against the
                    // cosine-weighted answer -- the honest irradiance
                    // on a surface facing that way -- at the SAME
                    // point and off one ray set, so the only thing
                    // that differs is the payload.
                    {
                        const float fy = top + 0.12f, cy2 = top + 4.0f;
                        double sum_i = 0.0, sum_m = 0.0, sum_e = 0.0;
                        int np = 0;
                        auto one = [&](const float at[3], const float nn[3]) {
                            float iso[3], dirv[3], ex[3];
                            g_renderer.build_emit_at(at, iso);              // no direction
                            g_renderer.build_emit_at(at, dirv, nn);         // what ships
                            g_renderer.build_emit_at(at, ex, nn, true);     // cosine-weighted
                            const double a = (iso[0] + iso[1] + iso[2]) / 3.0;
                            const double b = (dirv[0] + dirv[1] + dirv[2]) / 3.0;
                            const double c = (ex[0] + ex[1] + ex[2]) / 3.0;
                            sum_i += std::fabs(a - c);
                            sum_m += std::fabs(b - c);
                            sum_e += c;
                            ++np;
                        };
                        for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                            for (float y = fy + 0.4f; y <= cy2 - 0.4f; y += 0.4f) {
                                const float w0[3] = {hx + u, y, hz + 1.95f}, n0[3] = {0, 0, -1};
                                const float w1[3] = {hx + u, y, hz - 1.95f}, n1[3] = {0, 0, 1};
                                const float w2[3] = {hx - 1.95f, y, hz + u}, n2[3] = {1, 0, 0};
                                const float w3[3] = {hx + 1.95f, y, hz + u}, n3[3] = {-1, 0, 0};
                                one(w0, n0); one(w1, n1); one(w2, n2); one(w3, n3);
                            }
                        for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                            for (float w = -1.75f; w <= 1.76f; w += 0.5f) {
                                const float fp[3] = {hx + u, fy + 0.05f, hz + w}, fn[3] = {0, 1, 0};
                                const float cp3[3] = {hx + u, cy2 - 0.05f, hz + w}, cn[3] = {0, -1, 0};
                                one(fp, fn); one(cp3, cn);
                            }
                        std::fprintf(f, "  what the DIRECTION buys, over %d points on the "
                                        "room's surfaces against the cosine-weighted answer "
                                        "(%.3g lux mean): a mean radiance alone is out by "
                                        "%.3g lux (%.0f%%), with the direction %.3g (%.0f%%)\n",
                                     np, np ? sum_e / double(np) : 0.0,
                                     np ? sum_i / double(np) : 0.0,
                                     sum_e > 0.0 ? 100.0 * sum_i / sum_e : 0.0,
                                     np ? sum_m / double(np) : 0.0,
                                     sum_e > 0.0 ? 100.0 * sum_m / sum_e : 0.0);
                    }
                    // WHAT THE EMISSIVE PASS COSTS, in the one room
                    // that has an emitter in it: the same frame with
                    // the lamp standing and with it taken away, both
                    // settled, offscreen. The pass is dispatched on
                    // there BEING an emitter and not on the gain, so
                    // --no-build-emit is not the control here -- the
                    // lamp going away is.
                    {
                        g_camera.x = hx; g_camera.y = hgy + 1.5f; g_camera.z = hz;
                        g_camera.yaw = 0.0f; g_camera.pitch = -0.1f;
                        engine::ViewConstants v = {};
                        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                        LARGE_INTEGER fq2;
                        QueryPerformanceFrequency(&fq2);
                        auto run2 = [&](int nf) {
                            for (int i = 0; i < 120; ++i) g_renderer.step_offscreen(v);
                            LARGE_INTEGER a2, b2;
                            QueryPerformanceCounter(&a2);
                            for (int i = 0; i < nf; ++i) g_renderer.step_offscreen(v);
                            QueryPerformanceCounter(&b2);
                            return double(b2.QuadPart - a2.QuadPart) * 1000.0 /
                                   double(fq2.QuadPart) / double(nf);
                        };
                        const double with_lamp = run2(240);
                        // The READ apart from the PASS: a gain of 0
                        // stops every lit shader fetching the two
                        // volumes and leaves the pass dispatched, so
                        // the three rows say which half costs what.
                        g_renderer.set_build_emit(0.0f);
                        const double pass_only = run2(240);
                        g_renderer.set_build_emit(gain);
                        g_structures.remove(lamp);
                        build_world_changed();
                        // HOW LONG THE LIGHT TAKES TO FOLLOW, which is
                        // what a player sees and not what `measure`
                        // shows: a capture waits for the queue, play
                        // amortises it at kTexelsPerFrame. The queue's
                        // own length is the honest instrument -- it is
                        // what the removal re-queued -- and the frames
                        // are counted by stepping until it drains.
                        const size_t requeued = g_renderer.build_lightmap_dirty();
                        int drain = 0;
                        while (g_renderer.build_lightmap_dirty() > 0 && drain < 900) {
                            g_renderer.step_offscreen(v);
                            ++drain;
                        }
                        const double no_lamp = run2(240);
                        std::fprintf(f, "  what it costs at %.0f x %.0f, standing in the room: "
                                        "%.3f ms a frame with the lamp, %.3f with the pass "
                                        "running but nothing reading it, %.3f with the lamp "
                                        "taken away\n",
                                     g_res_w, g_res_h, with_lamp, pass_only, no_lamp);
                        // AND THE ROOM MUST GO DARK AGAIN. The cache is
                        // one-shot and purely geometric, so a texel holds
                        // whatever the last trace put there until
                        // something dirties it: a lamp taken down has to
                        // reach every texel it was lighting through
                        // `build_changed`, and if that call misses any of
                        // them the light simply stays on a wall with
                        // nothing emitting. Nothing measured that --
                        // --no-build-emit is a SWITCH, which requeues
                        // everything standing, and the removal above was
                        // only ever timed.
                        const float h2 = g_renderer.time_of_day();
                        g_renderer.set_time_of_day(23.0f);
                        const double gone = measure("the lamp taken away, at 23:00",
                                                    "build/leak_hut_lamp_gone.bmp");
                        g_renderer.set_time_of_day(h2);
                        ok_gone = gone < lamp_dark * 1.5;
                        std::fprintf(f, "  the lamp taken down: it re-queued %zu of %zu pieces "
                                        "and the queue drained in %d frames; the room is "
                                        "%.3g nits against %.3g with its light never told "
                                        "-- %s\n",
                                     requeued, g_structures.pieces().size(), drain, gone,
                                     lamp_dark, ok_gone ? "PASS" : "FAIL");
                    }
                }
            }

            // A WINDOW (ADR-012 phase 4), and the whole of its claim:
            // a room with one is BETWEEN a sealed room and a room with
            // a doorway. One 2 x 2 wall of the +z side comes out and
            // two 1 m modules go back in its place -- a panel and a
            // window -- so what is opened is a window and not a
            // missing wall. It is put back before the doorway is
            // opened, the way the lamp is, so nothing downstream moves.
            bool ok_window = false;
            double with_window = 0.0;
            {
                const int t_panel = g_pieces.find("wood_panel_1x2");
                const int t_win = g_pieces.find("wood_window_1x2");
                if (t_panel < 0 || t_win < 0 || !win_wall) {
                    std::fprintf(f, "  VOID: no window piece in the table\n");
                } else {
                    float wq[4];
                    yq(0.0f, wq);
                    float wp[3] = {hx + 1.0f, top, hz + 2.0f};
                    float pp[3] = {hx + 0.5f, top, hz + 2.0f};
                    float wpp[3] = {hx + 1.5f, top, hz + 2.0f};
                    g_structures.remove(win_wall);
                    const uint32_t pa = g_structures.place(t_panel, pp, wq, 0.0);
                    const uint32_t pb = g_structures.place(t_win, wpp, wq, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    with_window = measure("one wall module made a window",
                                          "build/leak_hut_window.bmp");
                    // AND BACK, so the doorway reading below is the one
                    // every earlier run took.
                    if (pa) g_structures.remove(pa);
                    if (pb) g_structures.remove(pb);
                    g_structures.place(t_wall, wp, wq, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    ok_window = pa != 0 && pb != 0 && with_window > sealed_told * 1.5;
                    std::fprintf(f, "  a window: the room is %.4g nits against %.4g sealed "
                                    "(%.1fx) -- %s\n",
                                 with_window, sealed_told,
                                 sealed_told > 0.0 ? with_window / sealed_told : 0.0,
                                 ok_window ? "PASS" : "FAIL");
                }
            }

            // A CANDLE, which is the other kind of light a building
            // can hold (ADR-010 decision 7). The mushroom lamp above
            // is a square metre of panel, all emissive and no light;
            // a candle is a centimetre of wick, all light and almost
            // no emissive -- a real point source with a shadow cube,
            // because no ray budget will ever find a flame and a
            // flame wants hard shadows anyway.
            //
            // So this measures what the OTHER path is worth in the
            // same sealed room, at the same hour, against the same
            // floor.
            bool ok_candle = false;
            {
                const int t_can = g_pieces.find("candle");
                if (t_can < 0) {
                    std::fprintf(f, "  VOID: no candle in the table\n");
                } else {
                    const engine::build::PieceDef& cd = g_pieces[t_can];
                    // ITS OWN REFERENCE: the same sealed room at the
                    // same hour with nothing in it, so the ratio is
                    // the candle's and not the lamp's leftovers.
                    const float hour0 = g_renderer.time_of_day();
                    g_renderer.set_time_of_day(23.0f);
                    const double dark_c = measure("sealed and unlit, at 23:00",
                                                  "build/leak_hut_night.bmp");
                    g_renderer.set_time_of_day(hour0);
                    const float cp[3] = {hx, top + 0.12f, hz};
                    const uint32_t can = g_structures.place(t_can, cp, q0, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    build_lights_frame();
                    const float hour2 = g_renderer.time_of_day();
                    g_renderer.set_time_of_day(23.0f);
                    const double lit_c = measure("sealed, with one candle in it",
                                                 "build/leak_hut_candle.bmp");
                    const float lux_c = g_renderer.light_lux_at_eye();
                    const float seen_c = g_renderer.light_presence();
                    g_renderer.set_time_of_day(hour2);
                    // ITS LIGHT IS NOT IN THE CACHE, and that is the
                    // decision rather than a gap: what IS in the cache
                    // is the room's own geometry, so the candle lights
                    // what it can see and the walls do the rest.
                    ok_candle = can != 0 && lit_c > dark_c * 5.0 && lux_c > 0.5f;
                    std::fprintf(f, "  a candle (%.0f lm, %.1f m, flicker %.2f, shadow %d): the room at "
                                    "23:00 %.4g nits against %.4g unlit (%.0fx); %.3g lux on "
                                    "the ground under the eye, presence %.2f -- %s\n",
                                 double(cd.light_lumens), double(cd.light_range),
                                 double(cd.light_flicker), cd.light_shadow ? 1 : 0,
                                 lit_c, dark_c,
                                 dark_c > 0.0 ? lit_c / dark_c : 0.0, double(lux_c),
                                 double(seen_c), ok_candle ? "PASS" : "FAIL");

                    // AND IT FLICKERS, which is the other half of being a flame.
                    // The thing to measure is the RATE, not the range: a slow sine
                    // sweeps just as far as a fast one given long enough, and the
                    // first metric here was a peak-to-peak over a third of a second,
                    // which called the campfire band (5.9%) BUSIER than the candle
                    // band (5.2%) and would have passed with the fix deleted. What
                    // the eye sees -- and what read as "not flickering" -- is how
                    // much the room moves between one frame and the next, so that is
                    // what is counted: the mean step between samples 1/30 s apart,
                    // against THE SAME COUNT OF SAMPLES AT ONE INSTANT as the drift
                    // floor, because two captures of one scene differ anyway. In
                    // nits, so the exposure is not in it.
                    // THE WIND IS PINNED, twice. A flame gutters harder in a
                    // draught, so the room would read differently on a gusty
                    // day -- and a sealed room MUST NOT, which is the whole
                    // point of sheltering the draught by what is built. Both
                    // runs are the same room; if they disagree, a candle in a
                    // closed hut is being blown about by the weather outside.
                    const int kFlickN = 12;
                    double sw[kFlickN], st[kFlickN];
                    g_renderer.set_time_of_day(23.0f);
                    for (int i = 0; i < kFlickN; ++i) {
                        sw[i] = measure("", "build/leak_hut_candle.bmp", float(i) / 30.0f, true);
                        st[i] = measure("", "build/leak_hut_candle.bmp", 0.0f, true);
                    }
                    g_renderer.set_time_of_day(hour2);
                    double mean_sw = 0.0, step_sw = 0.0, step_st = 0.0, lo = 1e30, hi = 0.0;
                    for (int i = 0; i < kFlickN; ++i) {
                        mean_sw += sw[i] / double(kFlickN);
                        lo = lo < sw[i] ? lo : sw[i];
                        hi = hi > sw[i] ? hi : sw[i];
                        if (i == 0) continue;
                        step_sw += std::fabs(sw[i] - sw[i - 1]) / double(kFlickN - 1);
                        step_st += std::fabs(st[i] - st[i - 1]) / double(kFlickN - 1);
                    }
                    const double rate = mean_sw > 0.0 ? step_sw / mean_sw : 0.0;
                    const double rate_floor = mean_sw > 0.0 ? step_st / mean_sw : 0.0;
                    const bool ok_flick = cd.light_flicker <= 0.0f ||
                                          (rate > 0.01 && rate > rate_floor * 4.0);
                    ok_candle = ok_candle && ok_flick;
                    std::fprintf(f, "  its flicker: the room moves %.2f%% a frame at 30 Hz "
                                    "(%.4g to %.4g nits over %.2f s) against a still-clock "
                                    "floor of %.2f%% -- %s\n",
                                 rate * 100.0, lo, hi, double(kFlickN - 1) / 30.0,
                                 rate_floor * 100.0, ok_flick ? "PASS" : "FAIL");


                    // WHAT THE WEATHER IS WORTH, either side of the wall. The
                    // draught is the law (the mean wind times the gust field at
                    // the point, times the enclosure); a reading inside the
                    // sealed room and one out in the open say whether the
                    // shelter is doing anything at all.
                    const float out_p[3] = {hx + 14.0f, top + 0.5f, hz};
                    const float wind_was = g_world.weather_state().wind_speed;
                    g_world.weather().set_wind(0.0f);
                    measure("", "build/leak_hut_candle.bmp", 0.0f, true);
                    const float d_in_calm = g_renderer.flame_draught(cp);
                    const float d_out_calm = g_renderer.flame_draught(out_p);
                    g_world.weather().set_wind(12.0f);
                    measure("", "build/leak_hut_candle.bmp", 0.0f, true);
                    const float d_in_blow = g_renderer.flame_draught(cp);
                    const float d_out_blow = g_renderer.flame_draught(out_p);
                    g_world.weather().set_wind(wind_was);
                    const bool ok_shelter = d_in_calm < 1.01f && d_in_blow < 1.05f &&
                                            d_out_blow > 1.3f * d_out_calm;
                    ok_candle = ok_candle && ok_shelter;
                    std::fprintf(f, "  the draught at the flame: in the sealed room %.2fx in a "
                            "calm and %.2fx in a 12 m/s blow, 14 m away in the open "
                            "%.2fx and %.2fx -- %s\n",
                                 double(d_in_calm), double(d_in_blow), double(d_out_calm),
                                 double(d_out_blow), ok_shelter ? "PASS" : "FAIL");


                    // AND THE SHADOWS IT THROWS MOVE, which is the half of being a
                    // flame that no amount of brightness can do: a light that
                    // never moves throws shadows that never move. Two captures a
                    // tenth of a second apart, counted the same way with the
                    // wander PINNED -- so the pinned pair is the intensity flicker
                    // on its own, a few per cent over the whole room, and the
                    // difference between them is the shadows swinging.
                    auto slurp_c = [](const char* pth, std::vector<unsigned char>& out) {
                        FILE* b = std::fopen(pth, "rb");
                        if (!b) return false;
                        std::fseek(b, 0, SEEK_END);
                        const long n = std::ftell(b);
                        std::fseek(b, 54, SEEK_SET);
                        if (n <= 54) { std::fclose(b); return false; }
                        out.resize(size_t(n - 54));
                        const size_t got = std::fread(out.data(), 1, out.size(), b);
                        std::fclose(b);
                        return got == out.size();
                    };
                    auto swing = [&](float gain) {
                        g_renderer.set_flame_wander(gain);
                        std::vector<unsigned char> A, B;
                        measure("", "build/leak_candle_t0.bmp", 0.0f, true);
                        const bool ra = slurp_c("build/leak_candle_t0.bmp", A);
                        measure("", "build/leak_candle_t1.bmp", 0.1f, true);
                        const bool rb = slurp_c("build/leak_candle_t1.bmp", B);
                        int n = 0;
                        if (ra && rb && A.size() == B.size())
                            for (size_t i = 0; i < A.size(); ++i)
                                if (std::abs(int(A[i]) - int(B[i])) > 8) ++n;
                        return n;
                    };
                    const float wander_was = g_renderer.flame_wander_gain();
                    g_renderer.set_time_of_day(23.0f);
                    // EACH IS RUN TWICE AND THE SECOND KEPT. A capture carries TAA history
                    // into the next, so the first pair after the light has moved is still
                    // converging from where it was -- which read as 52,149 channels against
                    // 6,666, the wrong way round, and would have been reported as the
                    // wander doing nothing.
                    // THE PIECES' SCANS ARE HELD OFF FOR THIS, as the
                    // ambient field is for --particle-burst: it measures
                    // where the LIGHT goes, and grained walls are a
                    // confound -- the brightness flicker alone moves a
                    // photographed board's bright texels over the 8-level
                    // line where a flat procedural one stayed under it,
                    // which took the pinned pair from 11,464 channels to
                    // 70,450 and the check red with nothing wrong.
                    const bool scans_were = g_renderer.build_scans();
                    g_renderer.set_build_scans(false);
                    swing(wander_was);
                    const int sw_on = swing(wander_was);
                    swing(0.0f);
                    const int sw_off = swing(0.0f);
                    g_renderer.set_build_scans(scans_were);
                    g_renderer.set_flame_wander(wander_was);
                    g_renderer.set_time_of_day(hour2);
                    const bool ok_swing = wander_was <= 0.0f ||
                                          // 2.5, not 4, and the number was picked the wrong way
                  // round the first time: sw_off is NOT a drift floor,
                  // it is the intensity flicker still moving the room
                  // with the wander pinned, so this asserts that the
                  // shadows move MORE than the brightness alone and the
                  // margin is not free to be large. Run the mutant
                  // before choosing a threshold -- the wander deleted
                  // gives 1.0.
                  (sw_on > 2000 && sw_on > sw_off * 2.5);
                    ok_candle = ok_candle && ok_swing;
                    std::fprintf(f, "  its shadows swing with it: 0.1 s apart, %d channels move "
                                    "over 8 levels against %d with the wander pinned -- %s\n",
                                 sw_on, sw_off, ok_swing ? "PASS" : "FAIL");

                    if (can) g_structures.remove(can);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    build_lights_frame();
                    // AND THE ROOM GOES BACK. Found by ordering: with
                    // this block before the window's, the window read
                    // 0.679 nits where it reads 0.614 on its own --
                    // a candle placed and taken away left the room
                    // 10% brighter. It is the class of fault a player
                    // reported twice, and it is cheap to assert where
                    // the subject is already standing.
                    const float hour3 = g_renderer.time_of_day();
                    g_renderer.set_time_of_day(23.0f);
                    const double back_c = measure("sealed and unlit again, at 23:00",
                                                  "build/leak_hut_night2.bmp");
                    g_renderer.set_time_of_day(hour3);
                    const bool ok_back = back_c < dark_c * 1.5;
                    std::fprintf(f, "  the candle taken away: %.4g nits against %.4g before "
                                    "it was ever placed -- %s\n",
                                 back_c, dark_c, ok_back ? "PASS" : "FAIL");
                    ok_candle = ok_candle && ok_back;
                    // AND ITS BOUNCE, which is the half the cache
                    // carries: the same candle with the cache told
                    // nothing about it, so what moves is only what
                    // the walls pass on. `local_fill_irradiance`
                    // keeps working either way -- this is what it
                    // cannot do, which is reach round a corner.
                    const uint32_t can2 = g_structures.place(t_can, cp, q0, 0.0);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    build_lights_frame();
                    const float hour4 = g_renderer.time_of_day();
                    g_renderer.set_time_of_day(23.0f);
                    const float gain4 = g_renderer.build_light_bounce();
                    g_renderer.set_build_light_bounce(0.0f);
                    const double no_b = measure("a candle, its bounce not told",
                                                "build/leak_hut_candle_nb.bmp");
                    g_renderer.set_build_light_bounce(gain4);
                    const double with_b = measure("a candle, its bounce told",
                                                  "build/leak_hut_candle_b.bmp");
                    g_renderer.set_time_of_day(hour4);
                    const bool ok_bounce = with_b > no_b;
                    std::fprintf(f, "  the candle's BOUNCE through the cache: %.4g nits "
                                    "against %.4g with it not told (%+.0f%%) -- %s\n",
                                 with_b, no_b,
                                 no_b > 0.0 ? 100.0 * (with_b - no_b) / no_b : 0.0,
                                 ok_bounce ? "PASS" : "FAIL");
                    ok_candle = ok_candle && ok_bounce;
                    if (can2) g_structures.remove(can2);
                    g_renderer.set_structures(&g_structures);
                    build_world_changed();
                    build_lights_frame();
                }
            }

            for (int c = 0; c < 2; ++c)
                if (door[c]) g_structures.remove(door[c]);
            build_world_changed();
            const double with_door = measure("a 2 x 4 m doorway opened", "build/leak_hut_door.bmp");
            // AND THE UPPER BOUND, which is the half of phase 4's claim
            // that a bigger hole would also pass: a window is BETWEEN a
            // sealed room and a doorway, so it has to be under one too.
            // A window that read as a doorway would mean the frame had
            // stopped occluding, which is what `occludes_light` being a
            // whole-piece bit risks.
            if (ok_window) {
                ok_window = with_window < with_door;
                std::fprintf(f, "  a window: ... and %.4g nits is under a 2 x 4 m doorway's "
                                "%.4g (%.0f%% of it) -- %s\n",
                             with_window, with_door,
                             with_door > 0.0 ? 100.0 * with_window / with_door : 0.0,
                             ok_window ? "PASS" : "FAIL");
            }
            // WHICH WAY THE OUTSIDE IS (ADR-010 decision 3), which is
            // the whole of phase 2 and the thing a player could not see:
            // one scalar served every surface in a room however it
            // faced, so a room read as a uniformly dim box instead of a
            // room lit from its door. The doorway is in the -z wall, so
            // the +z wall FACES it and the two x walls flank it. Each
            // probe is a hand's breadth off its wall at eye height with
            // that wall's own inward normal, and all four are evaluated
            // in one frame off one ray set, so the comparison between
            // them is exact whatever the single sample's own noise.
            bool ok_dir = false;
            {
                // WHICH WAY THE OUTSIDE IS (ADR-010 decision 3), which
                // is the whole of phase 2 and the thing a player could
                // not see: one scalar served every surface in a room
                // however it faced, so a room read as a uniformly dim
                // box instead of a room lit from its door.
                //
                // ONE POINT, FOUR NORMALS, which is the only way to
                // isolate it. The obvious test -- the wall facing the
                // doorway against the walls flanking it -- measures
                // something else: this hut's door is in the CORNER of
                // its -z wall (side 0, half 0), so how much of the
                // outside each wall sees is dominated by how far it is
                // from the opening, and the two flanking walls came out
                // 0.160 and 0.105 for that reason alone. At one point
                // the share that gets out is one number and only the
                // facing changes, so what is left is the direction.
                const float c[3] = {hx, hgy + 1.5f, hz};
                // The middle of the opening, from the room's middle.
                float d[3] = {-1.0f, top + 2.0f - (hgy + 1.5f), -2.0f};
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                // Across it, and level: the two ways of facing neither
                // towards the doorway nor away from it.
                float t[3] = {-d[2], 0.0f, d[0]};
                const float tl = std::sqrt(t[0] * t[0] + t[2] * t[2]);
                for (int k = 0; k < 3; ++k) t[k] /= tl;
                const float nr[4][3] = {{d[0], d[1], d[2]}, {t[0], t[1], t[2]},
                                        {-t[0], -t[1], -t[2]}, {-d[0], -d[1], -d[2]}};
                const char* nm[] = {"towards the doorway", "across it", "across it the other way",
                                    "away from it"};
                float e[4];
                std::fprintf(f, "  facing, from the middle of the room:");
                for (int k = 0; k < 4; ++k) {
                    e[k] = g_renderer.build_enclosure_at(c, nr[k]);
                    std::fprintf(f, " %s %.3f;", nm[k], e[k]);
                }
                const float across = 0.5f * (e[1] + e[2]);
                ok_dir = e[0] > across * 1.15f && across > e[3] * 1.05f;
                std::fprintf(f, "\n  a surface facing the doorway sees %.2fx what one facing across "
                                "it sees and %.2fx one facing away -- %s\n",
                             double(e[0] / (across > 0.0f ? across : 1.0f)),
                             double(e[0] / (e[3] > 0.0f ? e[3] : 1.0f)),
                             ok_dir ? "PASS" : "FAIL");
                // And where each WALL lands, which is the falloff from
                // the opening rather than the facing: reported, not
                // asserted, for the reason above.
                const char* wn[] = {"+z (opposite)", "-x", "+x", "-z (the door's own)"};
                const float wp[4][3] = {{hx, hgy + 1.5f, hz + 1.85f}, {hx - 1.85f, hgy + 1.5f, hz},
                                        {hx + 1.85f, hgy + 1.5f, hz}, {hx, hgy + 1.5f, hz - 1.85f}};
                const float wnr[4][3] = {{0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f},
                                         {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
                std::fprintf(f, "  and per wall:");
                for (int k = 0; k < 4; ++k)
                    std::fprintf(f, " %s %.3f;", wn[k], g_renderer.build_enclosure_at(wp[k], wnr[k]));
                std::fprintf(f, "\n");
            }
            
            // WHAT A LATTICE WOULD COST. NOTHING IN THE ENGINE SAMPLES
            // ONE TODAY -- ADR-010's volume and ADR-011's probes are both
            // deleted -- and this is kept because it is the EVIDENCE
            // docs/adr-012 rests on: a wall is 0.12 m, so any lattice
            // coarse enough to afford blurs the one thing it is meant to
            // resolve. Measuring it costs nothing and nobody can argue
            // with it later.
            //
            // The enclosure is a SMOOTH function, so the error of
            // sampling it on a grid is the blur, and it has two halves:
            // the trilinear sampling itself, and the NORMAL BIAS -- a
            // reader of such a volume must fetch a whole cell along the
            // normal to stay on its own side of a wall, which in a 4 m
            // room is a quarter of the way across it.
            //
            // Both are computed against the exact answer at the shaded
            // point, off ONE ray set in one frame, so nothing but the
            // lattice differs. The bias is one cell of the pitch, as
            // such a reader's would be.
            {
                const float floor_y = top + 0.12f, ceil_y = top + 4.0f;
                struct Face { float n[3]; };
                double sum[4] = {0, 0, 0, 0}, worst[4] = {0, 0, 0, 0};
                int ns = 0;
                // The third row holds the PITCH at a metre and shrinks only the
                // BIAS, which is what separates the two halves of the error.
                const float pitches[3] = {1.0f, 0.5f, 1.0f};
                const float biases[3] = {1.0f, 0.5f, 0.5f};
                auto raw_lerp = [&](const float at[3], float h, float out[4]) {
                    // The volume's own convention: cell centres at
                    // (k + 0.5) h, trilinear between the eight round it.
                    const float g[3] = {at[0] / h - 0.5f, at[1] / h - 0.5f, at[2] / h - 0.5f};
                    int b0[3];
                    float fr[3];
                    for (int k = 0; k < 3; ++k) {
                        b0[k] = int(std::floor(g[k]));
                        fr[k] = g[k] - float(b0[k]);
                    }
                    for (int k = 0; k < 4; ++k) out[k] = 0.0f;
                    for (int c = 0; c < 8; ++c) {
                        const float w = ((c & 1) ? fr[0] : 1.0f - fr[0]) *
                                        ((c & 2) ? fr[1] : 1.0f - fr[1]) *
                                        ((c & 4) ? fr[2] : 1.0f - fr[2]);
                        if (w <= 0.0f) continue;
                        const float cp[3] = {(float(b0[0] + ((c & 1) ? 1 : 0)) + 0.5f) * h,
                                             (float(b0[1] + ((c & 2) ? 1 : 0)) + 0.5f) * h,
                                             (float(b0[2] + ((c & 4) ? 1 : 0)) + 0.5f) * h};
                        float v[4];
                        g_renderer.build_field_raw(cp, v);
                        for (int k = 0; k < 4; ++k) out[k] += w * v[k];
                    }
                };
                const float fl2 = g_renderer.build_floor(), dg = g_renderer.build_dir();
                auto sample = [&](const float at[3], const float nn[3]) {
                    float ex[4];
                    g_renderer.build_field_raw(at, ex);
                    const double e0 = bg_enclosure_at(ex[0], ex[1], ex[2], ex[3], nn[0], nn[1],
                                                      nn[2], dg, fl2);
                    for (int k = 0; k < 3; ++k) {
                        const float h = pitches[k], bi = biases[k];
                        const float bp[3] = {at[0] + nn[0] * bi, at[1] + nn[1] * bi, at[2] + nn[2] * bi};
                        float sv[4];
                        raw_lerp(bp, h, sv);
                        const double s0 = bg_enclosure_at(sv[0], sv[1], sv[2], sv[3], nn[0],
                                                          nn[1], nn[2], dg, fl2);
                        const double d0 = std::fabs(s0 - e0);
                        sum[k] += d0;
                        if (d0 > worst[k]) worst[k] = d0;
                    }
                    sum[3] += e0;
                    ++ns;
                };
                for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                    for (float y = floor_y + 0.4f; y <= ceil_y - 0.4f; y += 0.4f) {
                        const float w0[3] = {hx + u, y, hz + 1.95f}, n0[3] = {0, 0, -1};
                        const float w1[3] = {hx + u, y, hz - 1.95f}, n1[3] = {0, 0, 1};
                        const float w2[3] = {hx - 1.95f, y, hz + u}, n2[3] = {1, 0, 0};
                        const float w3[3] = {hx + 1.95f, y, hz + u}, n3[3] = {-1, 0, 0};
                        sample(w0, n0); sample(w1, n1); sample(w2, n2); sample(w3, n3);
                    }
                for (float u = -1.75f; u <= 1.76f; u += 0.5f)
                    for (float w = -1.75f; w <= 1.76f; w += 0.5f) {
                        const float fp[3] = {hx + u, floor_y + 0.05f, hz + w}, fn[3] = {0, 1, 0};
                        const float cp2[3] = {hx + u, ceil_y - 0.05f, hz + w}, cn[3] = {0, -1, 0};
                        sample(fp, fn); sample(cp2, cn);
                    }
                const double mean_e = ns ? sum[3] / double(ns) : 1.0;
                const char* rn[3] = {"1.00 m pitch, 1.00 m bias",
                                     "0.50 m pitch, 0.50 m bias",
                                     "1.00 m pitch, 0.50 m bias (the bias alone)"};
                std::fprintf(f, "  what a LATTICE WOULD COST (nothing samples one today), over "
                                "%d points on the room's own "
                                "surfaces (the enclosure averages %.3f there):\n", ns, mean_e);
                for (int k = 0; k < 3; ++k)
                    std::fprintf(f, "    %-42s mean error %.4f (%.1f%% of it), worst %.4f\n",
                                 rn[k], ns ? sum[k] / double(ns) : 0.0,
                                 mean_e > 0.0 ? 100.0 * (sum[k] / double(ns)) / mean_e : 0.0,
                                 worst[k]);
            }
const float door_enc = g_renderer.build_enclosure_at(eye0);
            const int d_door = sky_dist;
            // A SEALED HUT MUST LAND AT THE FLOOR, which is the thing
            // a ratio can say and a nit count cannot: it means every
            // one of the enclosure's rays was blocked, not most of
            // them. Twice the floor is the bound -- the camera stands
            // a metre and a half up in a 4 m room, where a ray that
            // escapes would have to pass through a wall.
            // THE SLACK SITS BETWEEN THE RESIDUAL AND ONE RAY, and it
            // had to be said out loud the day the floor went to 0
            // (2026-12-03). It was 0.02, chosen when the floor
            // dominated the bound and the slack never decided
            // anything; at floor 0 the slack IS the bound, and the
            // geometry's own residual is 0.0190 (repeatable to a ten
            // thousandth over two runs) -- a thousandth under, so the
            // test would have been a coin toss rather than a check.
            // Two numbers bracket the honest value. The residual is
            // what a correctly sealed room reads, and what the
            // assertion MEANS is "not one ray got out": the probes
            // cast 32, so one ray is 1/32 of the hemisphere, 0.031,
            // and a room's brightness is near enough linear in the
            // open share for that to carry over to nits. 0.025 is
            // between them -- a third of headroom over a sealed room,
            // and a single escaping ray still fails. At the old
            // shipping floor it would be 0.125 against 0.12, which
            // decides nothing either way.
            const double fl = double(g_renderer.build_floor());
            const double keeps = sealed_blind > 0.0 ? sealed_told / sealed_blind : 1.0;
            const bool enclosed = keeps < 2.0 * fl + 0.025;
            // AND A DOORWAY MUST RAISE IT, which is the half the lattice
            // could never do gently: it went from sealed to open ground
            // over one metre of door width. The scalar itself is the
            // strong statement (it is what the shader puts on every
            // surface); the nits are the picture agreeing with it. A
            // 2 x 4 m opening is worth about 2.4x at the eye and 1.7x
            // in the metered room -- a 4 m room's own walls and ceiling
            // are most of what it can see either way.
            // AND THE DOORWAY'S OWN BOUND NEEDED AN ABSOLUTE TERM for
            // the same reason: at floor 0 a sealed room's scalar is
            // exactly 0, so "1.5x the sealed room" degenerates to
            // "greater than nothing" and asserts only that the ray set
            // is not identically blind. 0.02 of the open sky is the
            // floor under it -- a 2 x 4 m opening reads 0.094 at floor
            // 0 and 0.139 at 0.05, so it is headroom either way.
            const bool opened = door_enc > 1.5 * sealed_enc + 0.02 && with_door > sealed_told * 1.25;
            // WHAT IT COSTS, standing in the hut: the same frame with
            // the layer told and not told, offscreen (no present, no
            // vsync), after each has settled. The new work is all on
            // the CPU in `NearField::plan` -- `any_in_box` off the
            // build cell grid, then `solid_block` over the 512 points
            // of a block that holds something -- and the GPU's passes
            // and dispatches are the same either way.
            {
                g_camera.x = hx; g_camera.y = hgy + 1.5f; g_camera.z = hz;
                g_camera.yaw = 0.0f; g_camera.pitch = -0.1f;
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                LARGE_INTEGER fq;
                QueryPerformanceFrequency(&fq);
                auto run = [&](int n) {
                    for (int i = 0; i < 120; ++i) g_renderer.step_offscreen(v);
                    LARGE_INTEGER a, b;
                    QueryPerformanceCounter(&a);
                    for (int i = 0; i < n; ++i) g_renderer.step_offscreen(v);
                    QueryPerformanceCounter(&b);
                    return double(b.QuadPart - a.QuadPart) * 1000.0 / double(fq.QuadPart) / double(n);
                };
                const double told = run(240);
                g_renderer.set_build_gi(false);
                const double blind = run(240);
                g_renderer.set_build_gi(true);
                std::fprintf(f, "\n  cost at %.0f x %.0f, standing in it: %.3f ms a frame told, %.3f "
                                "ms not told\n",
                             g_res_w, g_res_h, told, blind);
            }
            std::fprintf(f, "\n  verdict: a sealed hut is %.3g nits against %.3g with the lighting not "
                            "told (%.1fx), and %.3g with a doorway in it (%.1fx the sealed room); it "
                            "keeps %.1f%% of the untold room against a floor of %.1f%% and the eye's own "
                            "enclosure goes %.3f -> %.3f; the flood "
                            "(the field's and the edits', not the hut's) puts the camera %d m / %d m "
                            "/ %d m from the sky -- %s\n",
                         sealed_told, sealed_blind,
                         sealed_told > 0.0 ? sealed_blind / sealed_told : 0.0, with_door,
                         sealed_told > 0.0 ? with_door / sealed_told : 0.0, 100.0 * keeps, 100.0 * fl,
                         sealed_enc, door_enc, d_sealed, d_blind, d_door,
                         (sealed_told > 0.0 && sealed_blind > sealed_told * 4.0 && enclosed &&
                          opened && ok_dir && ok_emit && ok_gone && ok_window && ok_candle)
                             ? "PASS"
                             : "FAIL");

            // --- A HALL: THE SAME QUESTION AT A ROOM'S SCALE ----------
            //
            // THE HUT IS 4 m ACROSS AND METERED FROM ITS OWN MIDDLE, so
            // every surface it has ever measured is within three metres
            // of the camera. THAT IS WHY A GUARD MUST BE A SUBJECT AND
            // NOT A CASE: for three attempts the hut was the only room
            // anyone metered, and a 4 m box fits inside anything -- so
            // it could not see a camera-centred box's edge, a far wall,
            // or a gather cap, which were the three things that actually
            // broke. ADR-011 died of exactly this (it read 9.8x from
            // this hall's middle and 72.5x from one end, with the hut
            // reporting 145x), and the subject outlives the system that
            // needed it: whatever docs/adr-012 builds must answer for a
            // room a player would actually stand in.
            //
            // 12 x 12 m, two courses and a flat ceiling: 120 pieces,
            // which is UNDER BG_BOXES (128) ON PURPOSE. The gather's cap
            // is a SECOND way a far wall stops occluding anything, and
            // this subject has to isolate the first.
            {
                const float Lx = cx, Lz = cz + 48.0f;
                // The deck at the HIGHEST ground under its footprint, so
                // no terrain stands through the floor and the room is
                // sealed by its own pieces whatever the site does.
                float lgy = wg.height(Lx, Lz);
                for (int i = -6; i <= 6; i += 2)
                    for (int j = -6; j <= 6; j += 2)
                        lgy = (std::max)(lgy, wg.height(Lx + float(i), Lz + float(j)));
                float q0h[4], q90h[4];
                yq(0.0f, q0h);
                yq(90.0f, q90h);
                for (int i = 0; i < 6; ++i)
                    for (int j = 0; j < 6; ++j) {
                        const float p[3] = {Lx + 2.0f * float(i) - 5.0f, lgy,
                                            Lz + 2.0f * float(j) - 5.0f};
                        g_structures.place(t_floor, p, q0h, 0.0);
                    }
                const float ltop = lgy + 0.12f;
                for (int course = 0; course < 2; ++course)
                    for (int k = 0; k < 6; ++k) {
                        const float u = 2.0f * float(k) - 5.0f;
                        const float y = ltop + 2.0f * float(course);
                        const float a[3] = {Lx + u, y, Lz - 6.0f};
                        const float b[3] = {Lx + u, y, Lz + 6.0f};
                        const float c2[3] = {Lx - 6.0f, y, Lz + u};
                        const float d2[3] = {Lx + 6.0f, y, Lz + u};
                        g_structures.place(t_wall, a, q0h, 0.0);
                        g_structures.place(t_wall, b, q0h, 0.0);
                        g_structures.place(t_wall, c2, q90h, 0.0);
                        g_structures.place(t_wall, d2, q90h, 0.0);
                    }
                for (int i = 0; i < 6; ++i)
                    for (int j = 0; j < 6; ++j) {
                        const float p[3] = {Lx + 2.0f * float(i) - 5.0f, ltop + 4.0f,
                                            Lz + 2.0f * float(j) - 5.0f};
                        g_structures.place(t_floor, p, q0h, 0.0);
                    }
                g_renderer.set_structures(&g_structures);
                build_world_changed();
                // TREES AND GROUND COVER OFF, as --build-test's stills
                // have them: this site is a wood, and two trunks through
                // the room fill the frame with bark. They are in both
                // halves of every ratio and so cannot bend one, but a
                // guard's picture is evidence and bark is not the
                // subject.
                g_renderer.set_trees(false);
                g_renderer.set_foliage(false);
                std::fprintf(f, "\na sealed HALL on the surface at (%.0f, %.1f, %.0f), 12 m "
                                "across, two courses of wall and a flat ceiling\n",
                             Lx, lgy, Lz);
                // From the MIDDLE and from one END, which is the whole
                // measurement: the middle's walls are 6 m off and inside
                // the cascade's box, the end's far wall is 11 m off and
                // is not. Nothing else differs -- one room, one hour,
                // one ray set.
                auto look = [&](float z, const char* name, const char* path) {
                    g_camera.x = Lx; g_camera.y = ltop + 1.5f; g_camera.z = z;
                    g_camera.yaw = 0.0f; g_camera.pitch = -0.05f;   // yaw 0 faces +z
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    std::string err;
                    g_renderer.capture(v, path, err);
                    for (int i = 0; i < leak_frames; ++i) g_renderer.step_offscreen(v);
                    g_renderer.capture(v, path, err);
                    const engine::Renderer::ExposureReport& ex = g_renderer.last_exposure();
                    double nits = -1.0;
                    if (ex.valid && !ex.bins.empty()) {
                        double total = 0.0;
                        for (unsigned b : ex.bins) total += b;
                        const double step = (ex.log_max - ex.log_min) / double(ex.bins.size());
                        double seen = 0.0, acc = 0.0, w = 0.0;
                        for (size_t b = 0; b < ex.bins.size(); ++b) {
                            const double lo2 = seen / total, hi2 = (seen + ex.bins[b]) / total;
                            seen += ex.bins[b];
                            const double in = (std::min)(hi2, 0.9) - (std::max)(lo2, 0.1);
                            if (in <= 0.0) continue;
                            acc += in * (ex.log_min + (double(b) + 0.5) * step);
                            w += in;
                        }
                        if (w > 0.0) nits = std::exp2(acc / w);
                    }
                    std::fprintf(f, "  %-44s mean %.4g nits (EV100 %.2f), %zu of %zu boxes%s -> %s\n",
                                 name, nits, ex.ev100, g_renderer.build_boxes(),
                                 g_renderer.build_boxes_total(),
                                 g_renderer.build_capped() ? " CAPPED" : "", path);
                    return nits;
                };
                // EACH SPOT AGAINST ITS OWN CONTROL. The two cameras see
                // different shares of floor, wall and ceiling and stand
                // at different distances from the far one, so their nits
                // are not comparable to each other -- only each to the
                // same frame with the lighting not told. What IS
                // comparable is the two RATIOS, and they are the finding.
                const double mid_told = look(Lz, "from the middle, the GI told",
                                             "build/leak_hall_mid.bmp");
                const double end_told = look(Lz - 5.0f, "from one end, the GI told",
                                             "build/leak_hall.bmp");
                g_renderer.set_build_gi(false);
                const double mid_blind = look(Lz, "from the middle, the GI NOT told",
                                              "build/leak_hall_mid_blind.bmp");
                const double end_blind = look(Lz - 5.0f, "from one end, the GI NOT told",
                                              "build/leak_hall_blind.bmp");
                g_renderer.set_build_gi(true);
                const double r_mid = mid_told > 0.0 ? mid_blind / mid_told : 0.0;
                const double r_end = end_told > 0.0 ? end_blind / end_told : 0.0;
                // ONE ROOM MUST BE ONE ROOM. Walking to the end of it may
                // not stop its far wall being a wall, so the two ratios
                // have to be of a kind -- a quarter is generous and the
                // measurement that opened this is 20x.
                // THE BAR IS WHAT A ROOM NEEDS, not what the shadow
                // cascades give for free. With no indoor GI at all this
                // reads about 12x from the sun being blocked, which is
                // why 8 was too low to mean anything: it passed on a
                // building the lighting had never heard of. 40x is the
                // acceptance test for docs/adr-012, and it is RED until
                // that exists.
                const bool ok_hall = r_end > 40.0 && r_end > r_mid * 0.25;
                std::fprintf(f, "  verdict: the hall darkens %.1fx from its middle (every wall 6 m "
                                "off) and %.1fx from one end (the far wall 11 m off), where the "
                                "4 m hut gives "
                                "%.1fx -- %s\n",
                             r_mid, r_end,
                             sealed_told > 0.0 ? sealed_blind / sealed_told : 0.0,
                             ok_hall ? "PASS" : "FAIL");

                // --- AND A SECOND STOREY ON IT: PAST THE CAP ----------
                //
                // The gather is the NEAREST BG_BOXES (128) pieces within
                // kGather (20 m) OF THE CAMERA, and a piece past either
                // is simply not there -- light straight through a wall
                // that is still drawn and still collidable. The hall
                // above is 120 pieces ON PURPOSE, so that it isolates
                // the cascade; this is the other half. Two more courses
                // and another ceiling is 84 pieces, which is what a
                // SECOND STOREY costs, and nobody who builds a house
                // stops at one. The room measured is the same ground
                // floor from the same spot: the only thing that changes
                // is how many pieces are standing near it.
                for (int course = 2; course < 4; ++course)
                    for (int k = 0; k < 6; ++k) {
                        const float u = 2.0f * float(k) - 5.0f;
                        const float y = ltop + 2.0f * float(course);
                        const float a[3] = {Lx + u, y, Lz - 6.0f};
                        const float b[3] = {Lx + u, y, Lz + 6.0f};
                        const float c2[3] = {Lx - 6.0f, y, Lz + u};
                        const float d2[3] = {Lx + 6.0f, y, Lz + u};
                        g_structures.place(t_wall, a, q0h, 0.0);
                        g_structures.place(t_wall, b, q0h, 0.0);
                        g_structures.place(t_wall, c2, q90h, 0.0);
                        g_structures.place(t_wall, d2, q90h, 0.0);
                    }
                for (int i = 0; i < 6; ++i)
                    for (int j = 0; j < 6; ++j) {
                        const float p[3] = {Lx + 2.0f * float(i) - 5.0f, ltop + 8.0f,
                                            Lz + 2.0f * float(j) - 5.0f};
                        g_structures.place(t_floor, p, q0h, 0.0);
                    }
                g_renderer.set_structures(&g_structures);
                build_world_changed();
                const double two_told = look(Lz - 5.0f, "the same room, a storey added above it",
                                             "build/leak_hall_two.bmp");
                g_renderer.set_build_gi(false);
                const double two_blind = look(Lz - 5.0f, "the same, the GI NOT told",
                                              "build/leak_hall_two_blind.bmp");
                g_renderer.set_build_gi(true);
                const double r_two = two_told > 0.0 ? two_blind / two_told : 0.0;
                // A ROOM MAY NOT GET BRIGHTER BECAUSE SOMETHING WAS
                // BUILT ON TOP OF IT. Nothing about the ground floor
                // changed; if its ratio falls, the gather dropped its
                // own walls.
                const bool ok_two = r_two > 40.0 && r_two > r_end * 0.6;
                std::fprintf(f, "  verdict: with a storey on top the same room darkens %.1fx "
                                "against %.1fx before it -- %s\n",
                             r_two, r_end, ok_two ? "PASS" : "FAIL");
                // WHAT A BUILDING OF THIS SIZE COSTS, which is the other
                // half of any argument about the cap: every piece in the
                // list is tested by every ray that looks for one.
                {
                    g_camera.x = Lx; g_camera.y = ltop + 1.5f; g_camera.z = Lz - 5.0f;
                    g_camera.yaw = 0.0f; g_camera.pitch = -0.05f;
                    engine::ViewConstants v = {};
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    LARGE_INTEGER fq3;
                    QueryPerformanceFrequency(&fq3);
                    auto run3 = [&](int nf) {
                        for (int i = 0; i < 120; ++i) g_renderer.step_offscreen(v);
                        LARGE_INTEGER a3, b3;
                        QueryPerformanceCounter(&a3);
                        for (int i = 0; i < nf; ++i) g_renderer.step_offscreen(v);
                        QueryPerformanceCounter(&b3);
                        return double(b3.QuadPart - a3.QuadPart) * 1000.0 / double(fq3.QuadPart) /
                               double(nf);
                    };
                    const double t_told = run3(240);
                    g_renderer.set_build_gi(false);
                    const double t_blind = run3(240);
                    g_renderer.set_build_gi(true);
                    std::fprintf(f, "  cost at %.0f x %.0f in the two-storey hall (%zu of %zu "
                                    "boxes): %.3f ms a frame told, %.3f not told\n",
                                 g_res_w, g_res_h, g_renderer.build_boxes(),
                                 g_renderer.build_boxes_total(), t_told, t_blind);
                }
                g_renderer.set_trees(true);
                g_renderer.set_foliage(true);
            }
        }
    }

    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return 0;
}

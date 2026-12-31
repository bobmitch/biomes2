int run_fell_chain(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    // --fell-chain: one tree dropped onto another. A falling trunk
    // carries real energy -- half its mass at the speed of the point
    // that lands -- and the tree it hits takes that as chopping damage
    // (items.json logs.impact_per_chop). Enough of it and the second
    // tree goes down too, away from the blow, with momentum of its own.
    const engine::SeedGround& wg = g_world.ground();
    g_walk = false;
    std::remove("build/fell_chain.txt");

    auto frame = [&](float tt) -> bool {
        sync_physics_terrain();
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) return false;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, tt, v);
        g_renderer.render(v);
        return true;
    };

    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 25.0f;
    g_camera.pitch = -0.35f;
    for (int i = 0; i < 900 && !g_world.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
    for (int i = 0; i < 5; ++i) { felling_frame(g_camera.x, g_camera.z); frame(0.0f); }

    FILE* f = std::fopen("build/fell_chain.txt", "w");
    if (!f) return 1;

    // The pair: the thickest trunk within 120 m of spawn that has a
    // neighbour inside its own reach, and of those neighbours the one it
    // is most likely to take with it -- the thinnest, nearest the tip.
    const std::vector<worldgen::TreeInstance> st = g_world.tree_field().standing();
    const worldgen::TreeInstance* fa = nullptr;
    const worldgen::TreeInstance* fb = nullptr;
    // `holds`: a middling tree onto one of the strongest, which must stand it and be
    // the weaker for it (a thin one only grazes: under a chop is not a blow). `near_x`, `near_z`: well clear of the first fall.
    auto pick = [&](bool holds, float near_x, float near_z) {
    fa = fb = nullptr;
    float best = -1.0f;
    for (size_t i = 0; i < st.size(); ++i) {
        float ba[3], ha = 0.0f, ra = 0.0f;
        int na = 0;
        if (!g_felling.tree_info(st[i].id, ba, ha, ra, na)) continue;
        const float dsp = (st[i].x - g_spawn.x) * (st[i].x - g_spawn.x) +
                          (st[i].z - g_spawn.z) * (st[i].z - g_spawn.z);
        if (dsp > 120.0f * 120.0f || ra < 0.18f) continue;
        for (size_t j = 0; j < st.size(); ++j) {
            if (j == i) continue;
            float bb[3], hb = 0.0f, rb = 0.0f;
            int nb = 0;
            if (!g_felling.tree_info(st[j].id, bb, hb, rb, nb)) continue;
            const float ex = st[j].x - st[i].x, ez = st[j].z - st[i].z;
            const float d = std::sqrt(ex * ex + ez * ez);
            // Inside the falling tree's reach, and not so close that it
            // is struck before the trunk has picked up any speed.
            if (d < 0.35f * ha || d > 0.80f * ha) continue;
            // ... and nothing else standing in the way: a third trunk in
            // the corridor takes the blow first, which is correct and
            // useless as a test. The corridor is as wide as a CROWN,
            // not as a trunk -- a crown is three metres of branches
            // either side of the axis, and at six metres the faller was
            // swiping big neighbours just outside the corridor, hanging
            // up on them and never reaching what it was felled at.
            bool clear = true;
            for (size_t k = 0; k < st.size() && clear; ++k) {
                if (k == i || k == j) continue;
                const float wx = st[k].x - st[i].x, wz = st[k].z - st[i].z;
                const float along = (wx * ex + wz * ez) / (d * d);
                if (along <= 0.02f || along >= 0.98f) continue;
                const float px = wx - ex * along, pz = wz - ez * along;
                if (px * px + pz * pz < 10.0f * 10.0f) clear = false;
            }
            if (!clear) continue;
            // Big faller, thin victim, struck well out along the trunk.
            if (holds && (nb < 14 || ra < 0.24f || ra > 0.42f || ha < 13.0f)) continue;
            if (holds && std::hypot(st[i].x - near_x, st[i].z - near_z) < 45.0f) continue;
            const float big = (ra * ra * ha) / (rb * rb * hb);
            const float score = (holds ? d / ha : big * (d / ha));
            if (score <= best) continue;
            best = score;
            fa = &st[i];
            fb = &st[j];
        }
    }
    };
    pick(false, 0.0f, 0.0f);
    if (!fa || !fb) {
        std::fprintf(f, "VOID RUN: no pair of trees within reach of each other near spawn (%zu standing)\n",
                     st.size());
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return 1;
    }
    const worldgen::TreeInstance A = *fa, B = *fb;
    float ab[3], ah = 0.0f, ar = 0.0f, bb[3], bh = 0.0f, br = 0.0f;
    int an = 0, bn = 0;
    g_felling.tree_info(A.id, ab, ah, ar, an);
    g_felling.tree_info(B.id, bb, bh, br, bn);
    const float ex = B.x - A.x, ez = B.z - A.z;
    const float gap = std::sqrt(ex * ex + ez * ez);
    float taken = 0.0f, bhealth = 0.0f;
    g_felling.tree_damage(B.id, taken, bhealth);
    std::fprintf(f, "faller  %08x: %.1f m tall, trunk radius %.2f m, at (%.1f, %.1f, %.1f)\n",
                 A.id, ah, ar, ab[0], ab[1], ab[2]);
    std::fprintf(f, "struck  %08x: %.1f m tall, trunk radius %.2f m, %.1f m away (%.0f%% of the\n"
                    "        faller's height); it has %.0f health, %d chops\n",
                 B.id, bh, br, gap, 100.0f * gap / ah, bhealth, bn);

    // Stand the camera off to one side, square to the fall.
    {
        // Where the woodcutter would be standing: beside the butt,
        // looking the way it is going. From outside, a wood this dense
        // shows nothing but its own canopy, and from inside it the
        // first shot was taken out of the middle of a crown.
        const float px = -ez / gap, pz = ex / gap;
        g_camera.x = A.x + px * 7.0f - ex / gap * 3.0f;
        g_camera.z = A.z + pz * 7.0f - ez / gap * 3.0f;
        g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.2f;
        const float look[3] = {A.x + ex * 0.45f, A.y + 2.0f, A.z + ez * 0.45f};
        g_camera.yaw = std::atan2(look[0] - g_camera.x, look[2] - g_camera.z);
        g_camera.pitch = 0.06f;
    }
    for (int i = 0; i < 30; ++i) { felling_frame(A.x, A.z); frame(0.0f); }

    const float dir[3] = {ex / gap, 0.0f, ez / gap};
    g_felling.clear_impacts();
    g_felling.reset_fx();
    const bool dropped = g_felling.fell_toward(A.id, dir);
    std::fprintf(f, "\nthe faller is cut and goes straight at it: %s\n", dropped ? "yes" : "FAILED");

    // Watch for ten seconds.
    std::fprintf(f, "\nblows -- who landed on whom, and what it cost them:\n");
    int blows = 0, chained = 0, log_blows = 0, log_breaks = 0;
    float first_fell = -1.0f;
    int weakened = 0, saved_chops = 0, saved_was = 0, saved_now = 0;
    std::unordered_map<uint64_t, float> first_blow;
    bool b_felled = false, hit = false;
    float hit_speed = 0.0f, hit_energy = 0.0f, hit_damage = 0.0f;
    bool shot = false;
    float tsim = 0.0f;
    const float step = 1.0f / 60.0f;
    for (int i = 0; i < 600; ++i) {
        tsim += step;
        sync_sea(tsim);
        g_physics.step_player(step, 0.0f, 0.0f, false, 0.0f);
        bodies_frame(step);
        felling_frame(A.x, A.z);
        // The list is NOT cleared each frame: felling keeps one entry
        // per pair and adds to it as the blow bears down, so the
        // totals are only right once the fall is over. All this
        // frame does is note when each pair was first struck.
        for (const engine::TreeFelling::Impact& im : g_felling.impacts()) {
            const uint64_t key = (uint64_t(im.faller) << 32) ^ im.struck;
            if (first_blow.find(key) == first_blow.end()) first_blow[key] = tsim;
            if (im.felled && first_fell < 0.0f) first_fell = tsim;
        }
        chained = 0;
        for (const engine::TreeFelling::Impact& im : g_felling.impacts())
            if (im.felled) ++chained;
        if (chained > 0 && !shot && tsim > 1.2f) {
            shot = true;
            RECT cr;
            GetClientRect(hwnd, &cr);
            engine::ViewConstants v = {};
            fill_view(g_camera, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
            std::string cerr;
            g_renderer.capture(v, "build/fell_chain.bmp", cerr);
        }
        frame(tsim);
    }
    if (!shot) {
        RECT cr;
        GetClientRect(hwnd, &cr);
        engine::ViewConstants v = {};
        fill_view(g_camera, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
        std::string cerr;
        g_renderer.capture(v, "build/fell_chain.bmp", cerr);
    }
    // AND ONE THAT IS HELD. Whether the first also brushed something big enough to
    // stand it was the wood's to say, and v52's start says no.
    pick(true, A.x, A.z);
    if (fa && fb) {
        const worldgen::TreeInstance C = *fa, E = *fb;
        const float cx = E.x - C.x, cz = E.z - C.z, cl = std::sqrt(cx * cx + cz * cz);
        const float to[3] = {cx / cl, 0.0f, cz / cl};
        for (int i = 0; i < 60; ++i) { felling_frame(C.x, C.z); frame(tsim); }
        const bool cut = g_felling.fell_toward(C.id, to);
        std::fprintf(f, "   (then %08x onto %08x, one of the strongest, %.1f m off: %s)\n", C.id, E.id, cl, cut ? "cut" : "FAILED");
        for (int i = 0; i < 480; ++i) {
            tsim += step;
            sync_sea(tsim);
            g_physics.step_player(step, 0.0f, 0.0f, false, 0.0f);
            bodies_frame(step);
            felling_frame(C.x, C.z);
            for (const engine::TreeFelling::Impact& im : g_felling.impacts()) {
                const uint64_t key = (uint64_t(im.faller) << 32) ^ im.struck;
                if (first_blow.find(key) == first_blow.end()) first_blow[key] = tsim;
            }
            frame(tsim);
        }
    }

    bool a_standing = false, b_standing = false;
    {
        const std::vector<worldgen::TreeInstance>& now = g_world.tree_field().standing();
        for (size_t i = 0; i < now.size(); ++i) {
            if (now[i].id == A.id) a_standing = true;
            if (now[i].id == B.id) b_standing = true;
        }
    }
    for (const engine::TreeFelling::Impact& im : g_felling.impacts()) {
        char what[64];
        if (im.piece)
            std::snprintf(what, sizeof what, "the %s of %08x",
                          im.stage == 0 ? "log" : "half-log", unsigned(im.struck));
        else
            std::snprintf(what, sizeof what, "%08x", unsigned(im.struck));
        const uint64_t key = (uint64_t(im.faller) << 32) ^ im.struck;
        if (blows < 10)
            std::fprintf(f, "   %5.2f s: %08x bears down on %s, hardest %.1f m/s"
                            " on %.0f kg = %.0f J; %.0f health in all%s\n",
                         first_blow.count(key) ? first_blow[key] : 0.0f, im.faller, what,
                         im.speed, im.mass, im.energy, im.damage,
                         im.felled ? " -- DOWN IT GOES"
                                   : (im.broke ? " -- IT BREAKS" : ""));
        ++blows;
        if (im.piece) { ++log_blows; if (im.broke) ++log_breaks; continue; }
        if (im.energy > hit_energy) { hit_speed = im.speed; hit_energy = im.energy; }
        hit_damage += im.damage;
        if (!im.felled) {
            // It held. What the blow is worth to the woodcutter is
            // the swings it saved: a tree that took a glancing hit
            // from its neighbour is standing, and weaker.
            float taken = 0.0f, full = 0.0f;
            if (g_felling.tree_damage(unsigned(im.struck), taken, full) && taken > 0.0f) {
                ++weakened;
                const float chop = g_felling.tuning().chop_damage;
                const int was = int(std::ceil(full / chop));
                const int now = int(std::ceil((full - taken) / chop));
                if (was - now > saved_chops) { saved_chops = was - now; saved_was = was; saved_now = now; }
            }
        }
        if (im.struck != uint64_t(B.id)) continue;
        hit = true;
        if (im.felled) b_felled = true;
    }
    std::fprintf(f, "\n%d blows in all, %.0f health between them; the heaviest at %.1f m/s\n"
                    "        carried %.0f J, which is %.1f chops of the axe's %.0f\n",
                 blows, hit_damage, hit_speed, hit_energy,
                 hit_energy / g_felling.tuning().impact_per_chop,
                 g_felling.tuning().chop_damage);
    std::fprintf(f, "%d of them brought a tree down (the first at %.2f s); trees down in all: %zu\n",
                 chained, first_fell, 
                 g_felling.felled());
    std::fprintf(f, "blows that landed on a log already down: %d, of which %d broke it\n",
                 log_blows, log_breaks);
    // A tree a falling one brings down only FALLS: whatever that blow had
    // left over is ignored, so none of its wood was ever hurt by the tree
    // that felled it (it went straight to firewood, 2026-12-25).
    int own_faller = 0;
    for (const engine::TreeFelling::Impact& im : g_felling.impacts()) {
        if (!im.piece) continue;
        for (const engine::TreeFelling::Impact& down : g_felling.impacts())
            if (down.felled && down.faller == im.faller && down.struck == uint64_t(im.tree)) {
                ++own_faller;
                break;
            }
    }
    std::fprintf(f, "logs hurt by the very tree that knocked them down (0 wanted): %d -- %s\n",
                 own_faller, own_faller == 0 ? "ok" : "FAIL");
    std::fprintf(f, "%d took a blow and held; the worst off needs %d chops now where it"
                    " needed %d\n", weakened, saved_now, saved_was);
    std::fprintf(f, "the tree it was aimed at (%08x, %.0f health): %s\n", B.id, bhealth,
                 b_felled ? "brought down by the blow"
                          : (b_standing ? "still standing -- the faller met another first" : "gone"));
    std::fprintf(f, "pieces %zu, debris %zu; faller standing: %s\n",
                 g_felling.pieces(), g_felling.debris(), a_standing ? "YES -- FAIL" : "no");
    // WHICH tree a falling one meets is the world's business -- a crown
    // is six metres across and takes whatever is in the way. What this
    // asserts is the mechanism: a blow landed, it was worth real damage,
    // and enough of it brought a second tree down.
    // The mechanism, not the body count: a blow landed and was worth
    // real damage; a big enough one brought a tree down and a smaller
    // one only weakened what it hit; and a tree brought down was left a
    // whole log by the one that did it.
    // WHAT THE BLOWS THREW (2026-12-14): wood meeting wood throws chips
    // where it struck and leaves out of the crowns, paid out of the energy
    // a chop at a time -- so a blow is a few bursts, never one a frame
    // (a pair's blow grows over a dozen frames, and the bound below is
    // what goes red if the owed rule is lost).
    const engine::TreeFelling::FxStats& fx = g_felling.fx();
    const bool fx_ok = fx.impact_bursts > 0 && fx.impact_chips > 0 && fx.impact_leaves > 0 &&
                       fx.impact_bursts <= 6 * blows && fx.landing_dust > 0;
    std::fprintf(f, "\nwhat it threw: %d bursts off tree-on-tree blows (%d chips, %d leaves),\n"
                    "   at most 6 a blow wanted (%d blows); %d dust elements in %d landing\n"
                    "   bursts, %d leaves off the crowns breaking up: %s\n",
                 fx.impact_bursts, fx.impact_chips, fx.impact_leaves, blows, fx.landing_dust,
                 fx.landing_bursts, fx.crown_leaves, fx_ok ? "ok" : "FAIL");
    const bool pass = dropped && !a_standing && blows > 0 && hit_energy > 0.0f &&
                      chained > 0 && weakened > 0 && saved_chops > 0 && own_faller == 0 && fx_ok;
    (void)hit;
    std::fprintf(f, "\n%s\n", pass ? "PASS" : "FAIL");
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return pass ? 0 : 1;
}

int run_fell(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    const char* cmdline = args.cmdline;
    const std::string& hl = args.hl;
    // --fell: the whole life of one tree, measured. Picks a real tree
    // near spawn, stands the character 1.6 m off its trunk, and:
    //   1. walks INTO the trunk for 1.5 s -- the capsule must stop at
    //      the bark, which is the trunk collider working;
    //   2. swings at it until it falls, counting swings;
    //   3. watches the log for 12 s: how far it tipped, whether it came
    //      to rest, and whether any part of it sank into the ground.
    // --fell-save then writes the felled tree out; --fell-verify, in a
    // SEPARATE process, loads it and checks the log is where it rested,
    // the tree no longer stands, and the stump does.
    const std::string cl = cmdline ? cmdline : "";
    const bool do_save = cl.find("--fell-save") != std::string::npos;
    const bool do_verify = cl.find("--fell-verify") != std::string::npos;
    const engine::SeedGround& wg = g_world.ground();
    g_walk = true;
    std::remove("build/fell.txt");
    // The axe in hand: a new game starts with nothing, and empty hands
    // punch, which fells no tree. The STONE axe, so the subject is the
    // one this mode has always felled (the nearest tree is usually an
    // oak, which a wooden axe bounces off); its tier picks the tree.
    equip_item("stone_axe");
    const int fell_tier = g_surv_ok && g_items.find("stone_axe") >= 0
                              ? g_items[g_items.find("stone_axe")].tool.tier : 0;

    // WHAT THE GAME'S OWN EMITTERS THREW. --particle-burst calls
    // `emit_particles` itself, so it proves the pool, the simulation and
    // the draw, and says nothing at all about whether CHOPPING throws
    // chips or a falling tree raises dust -- and when both stopped, every
    // test in the engine stayed green. This mode already drives the real
    // `land_swing` and the real felling, so it is the one place those
    // callers are exercised; it only had to be asked.
    g_renderer.set_particle_readback(true);
    int max_chips = 0, max_grit = 0, max_turf = 0, max_dust = 0;

    // Every frame hands its terrain to physics -- the gotcha CLAUDE.md
    // names, met again: the first version's settle frames rendered
    // without syncing, threw away every chunk that landed, and the
    // character fell through the world beneath the trunk it was meant to
    // walk into. Its contact list was empty, ground included.
    auto frame = [&](float tt) -> bool {
        sync_physics_terrain();
        MSG m = {};
        while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        RECT cr;
        GetClientRect(hwnd, &cr);
        const float w = float(cr.right - cr.left), h = float(cr.bottom - cr.top);
        if (w < 1.0f || h < 1.0f) return false;
        engine::ViewConstants v = {};
        fill_view(g_camera, w, h, tt, v);
        // What flies does so by this test's clock and not the wall's.
        g_renderer.set_post_dt_override(1.0f / 60.0f);
        g_renderer.render(v);
        g_renderer.set_post_dt_override(-1.0f);
        const int nc = g_renderer.particle_live_kind("wood_chip");
        const int nd = g_renderer.particle_live_kind("grit");
        const int ncl = g_renderer.particle_live_kind("grass_blade");
        if (nc > max_chips) max_chips = nc;
        if (nd > max_grit) max_grit = nd;
        if (ncl > max_turf) max_turf = ncl;
        const int nds = g_renderer.particle_live_kind("dust");
        if (nds > max_dust) max_dust = nds;
        return true;
    };

    // Let the tree field fill round spawn before choosing.
    g_camera.x = g_spawn.x; g_camera.z = g_spawn.z;
    g_camera.y = wg.height(g_camera.x, g_camera.z) + 2.0f;
    for (int i = 0; i < 600 && !g_world.tree_field().settled(); ++i) { frame(0.0f); Sleep(5); }
    for (int i = 0; i < 5; ++i) frame(0.0f);

    FILE* f = std::fopen("build/fell.txt", "w");
    if (!f) return 1;
    int verdict_fail = 0;
    // Woodcutting's XP in all (docs/adr-019-skills.md), read before a
    // later phase starts a new game.
    auto woodcut_xp = [&]() -> double {
        if (!g_skills_ok || !g_surv_ok) return 0.0;
        const int wc = g_surv.skill_for(engine::player::Action::Chop);
        double x = g_surv.skills().progress(wc);
        for (int l = 0; l < g_surv.skills().level(wc); ++l) x += g_skills.need(l);
        return x;
    };
    double fell_woodcut_xp = -1.0;

    if (do_verify) {
        std::string err;
        bool mismatch = false;
        float want[7] = {0, 0, 0, 0, 0, 0, 1};
        uint32_t want_id = 0;
        if (FILE* pf = std::fopen("build/fell_pose.txt", "r")) {
            std::fscanf(pf, "%u %f %f %f %f %f %f %f", &want_id, &want[0], &want[1], &want[2],
                        &want[3], &want[4], &want[5], &want[6]);
            std::fclose(pf);
        }
        const bool ok = g_felling.load("build/trees.bin", wg.field_id(), err, mismatch);
        for (int i = 0; i < 5; ++i) { felling_frame(g_camera.x, g_camera.z); frame(0.0f); }
        float pos[3], rot[4];
        bool active = false;
        const bool have = g_felling.log_pose(want_id, pos, rot, active);
        bool standing = false;
        const std::vector<worldgen::TreeInstance>& st = g_world.tree_field().standing();
        for (size_t i = 0; i < st.size(); ++i) if (st[i].id == want_id) standing = true;
        const float dx = pos[0] - want[0], dy = pos[1] - want[1], dz = pos[2] - want[2];
        const float dpos = std::sqrt(dx * dx + dy * dy + dz * dz);
        const float qd = std::fabs(rot[0] * want[3] + rot[1] * want[4] + rot[2] * want[5] + rot[3] * want[6]);
        std::fprintf(f, "a SEPARATE process: loaded build/trees.bin (%s)\n", ok ? "ok" : err.c_str());
        std::fprintf(f, "tree %08x: log %s, %.4f m from where it rested, rotation agreement %.5f\n",
                     want_id, have ? "present" : "MISSING", dpos, qd);
        std::fprintf(f, "the tree is standing again: %s\n", standing ? "YES -- FAIL" : "no");
        std::fprintf(f, "felled trees loaded: %zu\n", g_felling.felled());
        const bool pass = ok && have && !standing && dpos < 0.01f && qd > 0.9999f;
        std::fprintf(f, "\n%s\n", pass ? "SURVIVED the restart" : "FAILED");
        std::fclose(f);
        g_renderer.shutdown();
        g_physics.shutdown();
        return pass ? 0 : 1;
    }


    // A tree: nearest to spawn with a trunk worth felling, a clear place
    // to stand beside it, and ROOM TO COME DOWN AND BE WALKED INTO.
    // Picked by standing room alone, v52's start gave an oak that came to
    // rest 39 degrees over against its neighbour, the bole's tip 7.7 m
    // up: every walk-in passed under it. A tree hung up in its neighbours
    // is the felling working; it is no subject for phases 4 to 11.
    const std::vector<worldgen::TreeInstance> st = g_world.tree_field().standing();
    const worldgen::TreeInstance* pick = nullptr;
    float stand_x = 0.0f, stand_z = 0.0f, best = 1e30f;
    for (size_t i = 0; i < st.size(); ++i) {
        float base[3], height, tr;
        int hits;
        if (!g_felling.tree_info(st[i].id, base, height, tr, hits)) continue;
        // Thick enough that a jog meets the bole: a piece much under
        // Jolt's 0.4 m step-up is stepped OVER, with no knock at all, and
        // phase 8 failed one run in two on a trunk of 25 cm. A bole
        // tapers, so the trunk is well over that at the foot.
        if (tr < 0.28f || height < 8.0f) continue;
        if (fell_tier > 0 && g_felling.species_hardness(int(st[i].species)) > fell_tier) continue;
        // BIOMES_FELL_SPECIES=<index>: fell the nearest tree of one species
        // (a birch is 3), to look at a species' own fall and pieces.
        if (const char* fs = std::getenv("BIOMES_FELL_SPECIES"))
            if (int(st[i].species) != std::atoi(fs)) continue;
        // From the SPAWN: from the origin it read the trees nearest the
        // centre, which since ADR-021 put the start near it (1.2 km off on
        // v40's seed 0) is the edge of the field streamed round the
        // spawn -- 630 m away, where no physics had loaded: a void walk.
        const float d = (st[i].x - g_spawn.x) * (st[i].x - g_spawn.x) + (st[i].z - g_spawn.z) * (st[i].z - g_spawn.z);
        if (d >= best) continue;
        float ux = 0.0f, uz = 0.0f;
        if (!tree_lean(st[i], ux, uz)) continue;
        // 6 m either side, not phase 9's three: the crown sweeps wider
        // than the trunk and must not bring down a second tree, whose
        // pieces the phases below would count as this one's, and the
        // bole is walked into and rolled square to its length, which
        // wants a run-up beside it.
        const float side = 6.0f;
        if (!fall_clear(st, i, ux, uz, height, side)) continue;
        bool open = true;
        for (const worldgen::RockInstance& rk : g_world.rock_field().rocks()) {
            const float ex = rk.x - st[i].x, ez = rk.z - st[i].z;
            const float along = ex * ux + ez * uz, half = 0.5f * rk.size;
            if (along < -1.0f - half || along > height + 2.0f + half) continue;
            if (std::fabs(-ex * uz + ez * ux) < side + half) { open = false; break; }
        }
        // ... and gentle ground along and across it (1 in 5).
        for (int k = 1; k <= 4 && open; ++k) {
            const float u = 0.25f * k * height;
            const float gx = st[i].x + ux * u, gz = st[i].z + uz * u;
            open = std::fabs(wg.height(gx, gz) - st[i].y) < 0.2f * u &&
                   std::fabs(wg.height(gx - uz * 4.0f, gz + ux * 4.0f) -
                             wg.height(gx + uz * 4.0f, gz - ux * 4.0f)) < 0.2f * 8.0f;
        }
        if (!open) continue;
        for (int k = 0; k < 8; ++k) {
            const float a = 0.785398f * k;
            const float sx = st[i].x + std::cos(a) * (tr + 1.6f), sz = st[i].z + std::sin(a) * (tr + 1.6f);
            bool clear = std::fabs(wg.height(sx, sz) - st[i].y) < 0.8f;
            for (size_t j = 0; j < st.size() && clear; ++j) {
                if (j == i) continue;
                const float ex = st[j].x - sx, ez = st[j].z - sz;
                if (ex * ex + ez * ez < 2.5f * 2.5f) clear = false;
            }
            if (!clear) continue;
            best = d; pick = &st[i]; stand_x = sx; stand_z = sz;
            break;
        }
    }
    if (!pick) {
        std::fprintf(f, "VOID RUN: no fellable tree with room to stand and to fall near spawn (%zu standing)\n", st.size());
        std::fclose(f);
        return 1;
    }
    // WHAT EACH AXE COSTS IN SWINGS (items.json tool.damage against a
    // tree's health, archetypes.json hardness against tool.tier), over
    // every standing tree round the spawn: per species, and the MEDIAN
    // tree each axe can fell. The wooden axe is tuned so its median is
    // 6-7 swings and the stone axe's about 4.
    {
        const engine::TreeRenderer& trr = g_renderer.trees();
        std::fprintf(f, "swings by axe, %zu standing trees round the spawn:\n", st.size());
        std::vector<std::vector<float> > by_species(size_t(trr.species_count()));
        for (size_t i = 0; i < st.size(); ++i) {
            float b3[3], hh, tr;
            int hits;
            if (!g_felling.tree_info(st[i].id, b3, hh, tr, hits)) continue;
            if (st[i].species < by_species.size()) by_species[st[i].species].push_back(float(hits) * g_felling.tuning().chop_damage);
        }
        for (size_t sp = 0; sp < by_species.size(); ++sp) {
            std::vector<float>& v = by_species[sp];
            if (v.empty()) continue;
            std::sort(v.begin(), v.end());
            std::fprintf(f, "  species %zu (hardness %d): %zu trees, median health %.0f\n", sp,
                         g_felling.species_hardness(int(sp)), v.size(), double(v[v.size() / 2]));
        }
        for (int it = 0; g_surv_ok && it < g_items.size(); ++it) {
            const engine::player::ItemDef& d = g_items[it];
            if (d.use != engine::player::ToolUse::Axe || d.tool.damage <= 0.0f) continue;
            std::vector<int> sw;
            for (size_t sp = 0; sp < by_species.size(); ++sp) {
                if (g_felling.species_hardness(int(sp)) > d.tool.tier) continue;
                for (float hp : by_species[sp]) sw.push_back(int(std::ceil(hp / d.tool.damage - 1e-4f)));
            }
            std::sort(sw.begin(), sw.end());
            if (sw.empty()) { std::fprintf(f, "  %s: fells nothing here\n", d.name.c_str()); continue; }
            const int med = sw[sw.size() / 2];
            std::fprintf(f, "  %s (tier %d, %.0f a swing): %zu trees it can fell, %d to %d swings, MEDIAN %d\n",
                         d.name.c_str(), d.tool.tier, double(d.tool.damage), sw.size(), sw.front(), sw.back(), med);
            if (d.id == "axe" && (med < 6 || med > 7)) {
                std::fprintf(f, "  FAIL: the wooden axe's median tree should take 6-7 swings\n");
                ++verdict_fail;
            }
            if (d.id == "stone_axe" && (med < 3 || med > 5)) {
                std::fprintf(f, "  FAIL: the stone axe's median tree should take about 4 swings\n");
                ++verdict_fail;
            }
        }
    }
    const worldgen::TreeInstance tree = *pick;
    float base[3], height, trunk_r;
    int need = 0;
    g_felling.tree_info(tree.id, base, height, trunk_r, need);
    std::fprintf(f, "tree %08x, species %u, %.1f m tall, trunk radius %.2f m, at (%.1f, %.1f, %.1f), %.0f m from the spawn\n",
                 tree.id, unsigned(tree.species), height, trunk_r, base[0], base[1], base[2], std::sqrt(best));

    g_physics.place_character(stand_x, wg.height(stand_x, stand_z) + 0.3f, stand_z);
    g_physics.character_position(g_feet);
    // Face the trunk.
    g_camera.yaw = std::atan2(tree.x - stand_x, tree.z - stand_z);
    g_camera.pitch = -0.1f;

    // What physics has between the character and the trunk, before any
    // walking: a ray from the standing point at knee and chest height.
    for (int i = 0; i < 3; ++i) { felling_frame(g_feet[0], g_feet[2]); frame(0.0f); }
    for (int k = 0; k < 2; ++k) {
        const float hy = k == 0 ? 0.5f : 1.3f;
        const float from[3] = {stand_x, wg.height(stand_x, stand_z) + hy, stand_z};
        float d[3] = {tree.x - from[0], 0.0f, tree.z - from[2]};
        const float dl = std::sqrt(d[0] * d[0] + d[2] * d[2]);
        d[0] /= dl; d[2] /= dl;
        int prop = 0;
        const float hit = g_physics.probe_ray(from, d, 4.0f, prop);
        std::fprintf(f, "probe at %.1f m: %s at %.2f m (trunk axis %.2f m away, bark at %.2f)\n", hy,
                     hit < 0.0f ? "NOTHING" : (prop ? "a prop" : "terrain"), hit, dl, dl - trunk_r);
    }

    double total = 0.0;
    float min_axis = 1e9f;
    int max_prop_contacts = 0, max_contacts = 0;
    unsigned long long grounded_frames = 0;
    bool grounded_at_walk = false;
    int swings = 0;
    bool felled = false;
    double felled_at = -1.0;
    float max_tilt = 0.0f, mid_sink = 0.0f, butt_drift = 0.0f;
    double t10 = -1.0, t45 = -1.0, t80 = -1.0;
    bool rested = false;
    double rested_at = -1.0;
    unsigned long long frames = 0;
    size_t colliders_seen = 0;
    bool crown_shot = false;
    bool crown_cam_ok = false, dust_shot = false;
    int  dust_shot_cloud = -1, dust_shot_puff = -1;
    int  dust_shot_near = -1;
    engine::Camera crown_cam = {};
    double crown_cam_at = 0.0;
    double shed_at = -1.0;      // when the crown came off, after the cut
    float  shed_tilt = 0.0f;    // ... and how far over the trunk was
    double next_swing = 4.5;
    for (;;) {
        const double dt = 1.0 / 60.0;
        total += dt;
        // Sixteen seconds, not twelve: a log now keeps its crown until it
        // has stopped, then drops the bole and settles again, which took
        // 9.1 s on the test tree against 3.2 before.
        if (total >= 26.0 || (felled && total - felled_at > 16.0)) break;

        felling_frame(g_feet[0], g_feet[2]);
        if (g_felling.colliders() > colliders_seen) colliders_seen = g_felling.colliders();
        float vx = 0.0f, vz = 0.0f;
        if (total >= 2.45 && total < 2.5) grounded_at_walk = g_physics.character_grounded();
        if (total >= 2.5 && total < 4.0) {
            // Into the trunk at walking pace.
            const float ex = tree.x - g_feet[0], ez = tree.z - g_feet[2];
            const float el = std::sqrt(ex * ex + ez * ez);
            if (el > 1e-3f) { vx = ex / el * 3.0f; vz = ez / el * 3.0f; }
        }
        sync_sea(float(total));
        g_physics.step_player(float(dt), vx, vz, false, 0.0f);
        if (g_physics.character_grounded()) ++grounded_frames;
        g_physics.character_position(g_feet);
        bodies_frame(float(dt));
        if (total >= 2.5 && total < 4.0) {
            const float ex = tree.x - g_feet[0], ez = tree.z - g_feet[2];
            const float ax = std::sqrt(ex * ex + ez * ez);
            if (ax < min_axis) min_axis = ax;
            int ct = 0, cp = 0;
            g_physics.character_contacts(ct, cp);
            if (cp > max_prop_contacts) max_prop_contacts = cp;
            if (ct > max_contacts) max_contacts = ct;
        }
        g_camera.x = g_feet[0];
        g_camera.y = g_feet[1] + kEyeAboveFeet;
        g_camera.z = g_feet[2];

        if (!felled && total >= next_swing && swings < 40) {
            next_swing = total + 0.2;
            const float eye[3] = {g_feet[0], g_feet[1] + kEyeAboveFeet, g_feet[2]};
            float d[3] = {tree.x - eye[0], tree.y + 1.0f - eye[1], tree.z - eye[2]};
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (int k = 0; k < 3; ++k) d[k] /= dl;
            engine::TreeFelling::Blow b;
            // THROUGH THE PLAYER'S OWN SWING, not straight into
            // TreeFelling: `land_swing` is where the axe's chips are
            // thrown, and calling past it left that emitter with no
            // test at all. The camera is aimed as a player aims it,
            // which is what land_swing chops along.
            g_camera.yaw = std::atan2(d[0], d[2]);
            g_camera.pitch = std::asin((std::max)(-1.0f, (std::min)(1.0f, d[1])));
            const int r = land_swing(float(total), &b);
            if (r > 0 && b.tree == tree.id) ++swings;
            if (r == engine::TreeFelling::kChopFelled && b.tree == tree.id) {
                felled = true;
                felled_at = total;
            }
        }
        if (felled) {
            float pos[3], rot[4];
            bool active = true;
            if (g_felling.log_pose(tree.id, pos, rot, active)) {
                // The log's own up axis, and how far it is from vertical.
                const float up_y = 1.0f - 2.0f * (rot[0] * rot[0] + rot[2] * rot[2]);
                const float tilt = std::acos(std::fmax(-1.0f, std::fmin(1.0f, up_y))) * 57.29578f;
                if (tilt > max_tilt) max_tilt = tilt;
                // Where the BUTT is. `pos` is the model's origin, which
                // is the foot of the trunk, so its drift from the stump
                // is exactly how far the bottom has jumped out. A free
                // body turns about its centre of mass halfway up and
                // takes the butt with it; hinged, this stays at zero
                // until the trunk slips off.
                const float bx = pos[0] - tree.x, bz = pos[2] - tree.z;
                const float drift = std::sqrt(bx * bx + bz * bz);
                if (tilt < 20.0f && drift > butt_drift) butt_drift = drift;
                // The crown comes off against the first thing it meets,
                // so the clumps appearing IS that moment.
                if (shed_at < 0.0 && g_felling.debris() > 0) {
                    shed_at = total - felled_at;
                    shed_tilt = tilt;
                }
                if (tilt >= 10.0f && t10 < 0.0) t10 = total - felled_at;
                if (tilt >= 45.0f && t45 < 0.0) t45 = total - felled_at;
                if (tilt >= 80.0f && t80 < 0.0) t80 = total - felled_at;
                // Midpoint of the trunk, against the ground under it.
                const float ux = 2.0f * (rot[0] * rot[1] - rot[3] * rot[2]);
                const float uz = 2.0f * (rot[1] * rot[2] + rot[3] * rot[0]);
                const float half = 0.35f * height;
                const float mx = pos[0] + ux * half, my = pos[1] + up_y * half, mz = pos[2] + uz * half;
                const float sink = wg.height(mx, mz) - (my + trunk_r * 0.0f);
                if (total - felled_at > 3.0 && sink > mid_sink) mid_sink = sink;
                if (!active && !rested) { rested = true; rested_at = total - felled_at; }
            }
        }
        if (frame(float(total))) ++frames;
        // The crown coming apart, the moment it does: the trunk still
        // on its way over and the clumps of branches and leaves thrown
        // along with it. Shot on the clumps appearing rather than on a
        // timer, so the still is always of the thing itself.
        if (felled && !crown_shot && (shed_at >= 0.0 || total - felled_at > 6.0)) {
            crown_shot = true;
            float lp[3], lr[4];
            bool la = false;
            if (g_felling.log_pose(tree.id, lp, lr, la)) {
                // Aimed at the middle of the tree's own height, where the
                // crown is coming apart, from far enough back to hold it.
                const float look[3] = {lp[0], lp[1] + 0.35f * height, lp[2]};
                engine::Camera c = g_camera;
                c.x = look[0] - 9.0f; c.z = look[2] - 9.0f;
                c.y = wg.height(c.x, c.z) + 3.0f;
                c.yaw = std::atan2(look[0] - c.x, look[2] - c.z);
                c.pitch = std::atan2(look[1] - c.y, 12.7f);
                RECT cr2;
                GetClientRect(hwnd, &cr2);
                engine::ViewConstants v2 = {};
                fill_view(c, float(cr2.right - cr2.left), float(cr2.bottom - cr2.top), float(total), v2);
                std::string cerr;
                // FREEZE THE SIMULATION FOR THE SHUTTER. A capture
                // renders sixteen warm-up frames for TAA, and those
                // frames advance the particles like any others -- so a
                // still of a landing photographed a cloud that had
                // aged most of a life while the shutter was open, and
                // a cloud mote's coverage thins to nothing as it ages.
                // Dust was invisible in every --fell still for that
                // reason alone, with the motes alive, in frame and in
                // front of the camera the whole time. (--particle-burst
                // sets this the other way for the same reason: it WANTS
                // its burst flown, so it hands the still a dt.)
                g_renderer.set_post_dt_override(0.0f);
                g_renderer.capture(v2, "build/fell_crown.bmp", cerr);
                g_renderer.set_post_dt_override(-1.0f);
                crown_cam = c;
                crown_cam_at = total;
                crown_cam_ok = true;
            }
        }
        // ...AND THE SAME VIEW A MOMENT LATER, which is the only way to
        // see what the landing threw. fell_crown.bmp is shot on the frame
        // the crown sheds -- the frame the tree first MEETS the ground --
        // and the dust of that contact is raised later in the same frame,
        // after the capture, so the pair's first half can never hold any.
        // A guard can only see what is in shot (--particle-burst's own
        // lesson), and a count read back from the pool says a puff exists
        // somewhere, never that anyone could have seen it. Same camera,
        // same tree, 0.4 s apart: whatever differs between the two IS
        // the dust, the turf and the soil.
        if (crown_cam_ok && !dust_shot && total - crown_cam_at > 0.4) {
            dust_shot = true;
            RECT cr3;
            GetClientRect(hwnd, &cr3);
            engine::ViewConstants v3 = {};
            fill_view(crown_cam, float(cr3.right - cr3.left), float(cr3.bottom - cr3.top),
                      float(total), v3);
            std::string derr;
            const float dc[3] = {crown_cam.x, crown_cam.y, crown_cam.z};
            dust_shot_near = g_renderer.particle_live_kind("grass_blade", dc, 30.0f);
            dust_shot_cloud = g_renderer.particle_live_kind("grass_blade");
            dust_shot_puff = g_renderer.particle_live_kind("grit");
            g_renderer.set_post_dt_override(0.0f);
            g_renderer.capture(v3, "build/fell_land.bmp", derr);
            g_renderer.set_post_dt_override(-1.0f);
        }
    }

    float pos[3] = {0, 0, 0}, rot[4] = {0, 0, 0, 1};
    bool active = true;
    g_felling.log_pose(tree.id, pos, rot, active);
    bool standing = false;
    {
        const std::vector<worldgen::TreeInstance>& s2 = g_world.tree_field().standing();
        for (size_t i = 0; i < s2.size(); ++i) if (s2[i].id == tree.id) standing = true;
    }
    const float stop_at = min_axis;
    const float bark = trunk_r * 0.9f + 0.35f;
    const bool blocked = stop_at > bark - 0.08f;
    if (frames == 0) std::fprintf(f, "VOID RUN: no frames rendered.\n");
    std::fprintf(f, "\n1. walking into the trunk: closest approach of the feet to its axis %.2f m,\n"
                    "   bark plus capsule %.2f m: %s  (%zu trunk colliders round the player)\n",
                 stop_at, bark, blocked ? "BLOCKED -- collision holds" : "WALKED THROUGH", colliders_seen);
    std::fprintf(f, "   character contacts while walking: up to %d, of them props %d; standing when\n"
                    "   the walk began: %s; frames on the ground %llu\n",
                 max_contacts, max_prop_contacts, grounded_at_walk ? "yes" : "NO -- a void walk",
                 grounded_frames);
    std::fprintf(f, "2. swings to fell: %d of %d needed: %s\n", swings, need, felled ? "felled" : "NOT FELLED");
    const engine::TreeFelling::FxStats fall_fx = g_felling.fx();
    std::fprintf(f, "   particles the game's own emitters threw: %d wood chips at the bite,\n"
                    "   %d of grit where a chip landed (the on_hit chain), and %d blades of\n"
                    "   turf torn up where the tree came down; DUST, soft alpha now: %d\n"
                    "   elements in %d landing bursts (%d alive at most), and %d leaves off\n"
                    "   the crown as it broke up\n",
                 max_chips, max_grit, max_turf, fall_fx.landing_dust, fall_fx.landing_bursts,
                 max_dust, fall_fx.crown_leaves);
    std::fprintf(f, "3. the log: tipped to %.0f degrees, %s, deepest a trunk midpoint went below the\n"
                    "   ground %.2f m (negative: it lies on it)\n",
                 max_tilt, rested ? "came to rest" : "STILL MOVING after 16 s", mid_sink);
    if (rested) std::fprintf(f, "   rested %.1f s after the last swing\n", rested_at);
    std::fprintf(f, "   it pivots on its stump: the butt drifted %.3f m while under 20 degrees;\n"
                    "   reached 10 degrees at %.1f s, 45 at %.1f s, 80 at %.1f s\n",
                 butt_drift, t10, t45, t80);
    if (shed_at >= 0.0)
        std::fprintf(f, "   the crown broke off at %.1f s, %.0f degrees over --"
                        " the first thing it met\n", shed_at, shed_tilt);
    else
        std::fprintf(f, "   the crown NEVER came off\n");
    std::fprintf(f, "   in the landing still: %d blades of turf (%d within 30 m of that\n"
                    "   camera) and %d of grit alive\n",
                 dust_shot_cloud, dust_shot_near, dust_shot_puff);
    std::fprintf(f, "   build/fell_crown.bmp and fell_land.bmp are one camera 0.4 s apart,\n"
                    "   the contact and what it threw: only the second can hold any of it\n");
    std::fprintf(f, "   still standing in the tree field: %s\n", standing ? "YES -- FAIL" : "no");
    std::fprintf(f, "frames %llu, felled trees %zu, physics props %zu\n", frames, g_felling.felled(),
                 g_physics.prop_count());
    {
        float lin = 0.0f, ang = 0.0f;
        g_felling.piece_motion(tree.id, lin, ang);
        std::fprintf(f, "   the log is going %.3f m/s and turning %.3f rad/s; "
                        "%zu pieces, %zu debris\n",
                     lin, ang, g_felling.pieces(), g_felling.debris());
        const engine::TreeFelling::DebrisStats& ds = g_felling.debris_stats();
        std::fprintf(f, "   the crown: %d clumps stopped, %.1f m from where they came off "
                        "on average\n              (worst %.1f m), after %.1f s\n",
                     ds.stopped, ds.mean_travel(), ds.travel_max, ds.mean_stop_s());
    }
    // WHERE THE LOG LIES, and what it leans on: one propped in the air
    // by a neighbour cannot be walked into, which every phase after
    // this one does.
    {
        std::vector<engine::TreeFelling::Shape> sh;
        g_felling.shapes(sh);
        for (const engine::TreeFelling::Shape& lg : sh) {
            if (!lg.capsule) continue;
            float d[3];
            for (int k = 0; k < 3; ++k) d[k] = lg.b[k] - lg.a[k];
            std::fprintf(f, "   it lies %.0f degrees off level, its butt %.2f m and its tip %.2f m over the ground\n",
                         std::fabs(std::atan2(d[1], std::sqrt(d[0] * d[0] + d[2] * d[2]))) * 57.29578f,
                         lg.a[1] - wg.height(lg.a[0], lg.a[2]), lg.b[1] - wg.height(lg.b[0], lg.b[2]));
            for (const worldgen::TreeInstance& o : g_world.tree_field().standing()) {
                float ob[3], oh = 0.0f, orad = 0.0f;
                int on = 0;
                const float ex = o.x - lg.a[0], ez = o.z - lg.a[2];
                if (ex * ex + ez * ez > 40.0f * 40.0f || !g_felling.tree_info(o.id, ob, oh, orad, on)) continue;
                const float ll = d[0] * d[0] + d[2] * d[2];
                const float u = ll > 1e-4f ? (std::max)(0.0f, (std::min)(1.0f, (ex * d[0] + ez * d[2]) / ll)) : 0.0f;
                const float gx = ex - u * d[0], gz = ez - u * d[2];
                const float gap = std::sqrt(gx * gx + gz * gz) - lg.r - orad;
                if (gap < 0.6f)
                    std::fprintf(f, "   beside it, %.2f m off its bark: tree %08x, %.1f m tall, %.0f%% of the way along it\n",
                                 gap, o.id, oh, u * 100.0f);
            }
        }
    }
    // The crown must come off ON THE WAY DOWN, not at the shed_after_s
    // timer: that is the difference between a tree landing on its
    // branches and a log lying still that remembers to drop them.
    // ...AND THE EMITTERS THE GAME OWNS FIRED. Asserted, not printed:
    // these are what a player actually sees of the whole layer, and
    // they went silent with every other check in the engine green --
    // because the only thing that drew particles was a test that
    // emitted them itself.
    std::fprintf(f, "   (asserted: the axe throws chips, and a tree coming down raises dust)\n");
    const bool fall_pass = grounded_at_walk && blocked && felled && max_tilt > 60.0f && rested &&
                           mid_sink < 0.6f && !standing && max_chips > 0 && max_grit > 0 && max_turf > 0 &&
                           fall_fx.landing_dust > 0 && max_dust > 0 && fall_fx.crown_leaves > 0 &&
                           shed_at >= 0.0 && shed_at < double(g_items.logs.shed_after_s);
    std::fprintf(f, "   phases 1 to 3: %s\n", fall_pass ? "ok" : "FAILED");
    if (!fall_pass) verdict_fail = 1;

    if (do_save) {
        std::string err;
        const bool ok = g_felling.save("build/trees.bin", wg.field_id(), err);
        if (FILE* pf = std::fopen("build/fell_pose.txt", "w")) {
            std::fprintf(pf, "%u %.6f %.6f %.6f %.7f %.7f %.7f %.7f\n", tree.id, pos[0], pos[1], pos[2],
                         rot[0], rot[1], rot[2], rot[3]);
            std::fclose(pf);
        }
        std::fprintf(f, "saved to build/trees.bin: %s\n", ok ? "ok" : err.c_str());
    }

    // 4-8. What a felled tree is worth. The log can be shoved (barely),
    // chopped through into two halves, and a half chopped through into
    // rounds that E picks up -- and a round, being a fraction of the
    // weight, shifts where the whole log would not. The save above holds
    // the WHOLE log, so --fell-verify still finds it where it rested.
    int split_swings = 0, billet_swings = 0, billets_made = 0, wood_made = 0, wood_taken = 0;
    bool split_ok = false, billet_ok = false, pick_ok = false, push_ok = false;
    bool wall_ok = false;   // ADR-009 phase 4: a tree came down on a wall
    float log_moved = 0.0f, log_spent = 0.0f, log_mass = 0.0f, log_len = 0.0f;
    float round_moved = 0.0f, round_mass = 0.0f, round_len = 0.0f;
    int log_bumps = 0, round_bumps = 0, log_lean = 0;
    float log_lean_moved = 0.0f, round_walk = 0.0f, round_jog = 0.0f, round_sprint = 0.0f;
    {
        float tsim = 20.0f;
        // One simulated frame: physics, the felling layer and a draw, at
        // a fixed step, so the run does not depend on the frame rate.
        auto step = [&](float dt_s, float vx, float vz) {
            tsim += dt_s;
            sync_physics_terrain();
            sync_sea(tsim);
            push_frame(dt_s);
            g_physics.step_player(dt_s, vx, vz, false, 0.0f);
            g_physics.character_position(g_feet);
            // The player is a thing a log can hit, through all of the
            // shoving: walking into firewood hands the log momentum
            // (physics_world.h's bumps), and it must not hand the
            // player any back. Phase 9 reports what it cost them.
            g_felling.set_player(g_feet, 2.0f * g_physics.character_half_extent(),
                                 g_physics.character_radius());
            bodies_frame(dt_s);
            felling_frame(g_feet[0], g_feet[2]);
            // The wood a billeted log leaves on the ground, and the
            // bundles' own frame: the window loop's own call, so this
            // test exercises the caller and not just the layer.
            drops_frame(dt_s);
            frame(tsim);
        };
        auto settle = [&](float seconds) {
            for (float e = 0.0f; e < seconds; e += 1.0f / 60.0f) step(1.0f / 60.0f, 0.0f, 0.0f);
        };
        // THIS TREE'S pieces alone: a swing at the half can take a thin tree beside
        // it down, and that one's log was then the shortest, and the test's.
        auto own = [&](std::vector<engine::TreeFelling::Shape>& sh) {
            g_felling.shapes(sh);
            sh.erase(std::remove_if(sh.begin(), sh.end(), [&](const engine::TreeFelling::Shape& s) {
                return !s.capsule || s.tree != tree.id;
            }), sh.end());
        };
        auto own_pieces = [&]() { std::vector<engine::TreeFelling::Shape> sh; own(sh); return sh.size(); };
        // Stand beside a piece of this tree and look at its middle. Its
        // capsule comes from shapes(), which is what the navmesh reads.
        auto look_at = [&](int which, float eye[3], float dir[3]) -> bool {
            std::vector<engine::TreeFelling::Shape> sh;
            own(sh);
            int seen = 0;
            for (size_t i = 0; i < sh.size(); ++i) {
                if (!sh[i].capsule) continue;
                if (seen++ != which) continue;
                float mid[3];
                for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sh[i].a[k] + sh[i].b[k]);
                eye[0] = mid[0] + 1.6f;
                eye[2] = mid[2];
                eye[1] = mid[1] + 1.2f;
                for (int k = 0; k < 3; ++k) dir[k] = mid[k] - eye[k];
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                if (dl < 1e-3f) return false;
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                return true;
            }
            return false;
        };
        // The longest or the shortest piece lying about: before the log
        // is cut up that is the log, afterwards a half and a round.
        float piece_r = 0.2f;
        auto find_piece = [&](bool longest, uint64_t& key, float mid[3], float dir[3],
                              float& len) -> bool {
            std::vector<engine::TreeFelling::Shape> sh;
            own(sh);
            bool got = false;
            float best = longest ? -1.0f : 1e9f;
            for (size_t i = 0; i < sh.size(); ++i) {
                if (!sh[i].capsule) continue;
                float d[3];
                for (int k = 0; k < 3; ++k) d[k] = sh[i].b[k] - sh[i].a[k];
                const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (longest ? (l <= best) : (l >= best)) continue;
                best = l;
                key = sh[i].id;
                len = l;
                piece_r = sh[i].r;
                for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sh[i].a[k] + sh[i].b[k]);
                // Square to its length, on the horizontal: straight at
                // its side is the only direction that could roll it.
                const float hl = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                if (hl > 1e-3f) { dir[0] = -d[2] / hl; dir[1] = 0.0f; dir[2] = d[0] / hl; }
                else { dir[0] = 1.0f; dir[1] = 0.0f; dir[2] = 0.0f; }
                got = true;
            }
            return got;
        };
        auto piece_mid = [&](uint64_t key, float mid[3]) -> bool {
            std::vector<engine::TreeFelling::Shape> sh;
            own(sh);
            for (size_t i = 0; i < sh.size(); ++i) {
                if (!sh[i].capsule || sh[i].id != key) continue;
                for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sh[i].a[k] + sh[i].b[k]);
                return true;
            }
            return false;
        };
        // Walk into a piece for `seconds` and see what gives. The
        // survival layer is switched on for this -- the window loop is
        // what normally runs it -- so the heave's cost can be measured.
        // Walking INTO a piece, n times, backing off between: the
        // deterministic half of shoving, because every run starts from
        // the same stand-off at the same gait and the ground only gets
        // to decide how far the piece then slides. (Leaning on one for
        // three seconds and seeing whether the terrain helped never
        // was: it passed three runs in five.)
        // `kick` is the mean over its knocks of the piece's PEAK speed in
        // the quarter second after each one: the impulse over the mass,
        // which is what the mechanic is. How far it then slides is the
        // ground's -- on v30's spawn, a shore, the bole slid further per
        // knock than a half of it did, and a margin on distance went
        // red one run in two.
        auto bump_run = [&](bool longest, float gait, int times, float& moved, int& landed,
                            float& mass, float& len, float& speed, float& kick) -> bool {
            uint64_t key = 0;
            float mid[3], dir[3], first[3];
            if (!find_piece(longest, key, mid, dir, len)) return false;
            if (!piece_mid(key, first)) return false;
            landed = 0;
            mass = 0.0f;
            speed = 0.0f;
            kick = 0.0f;
            int kicks = 0;
            for (int i = 0; i < times; ++i) {
                if (!find_piece(longest, key, mid, dir, len)) break;
                // Back off far enough to be up to speed on arrival.
                const float reach = piece_r + 0.45f + 0.35f * gait;
                const float stand[3] = {mid[0] - dir[0] * reach, 0.0f, mid[2] - dir[2] * reach};
                g_physics.place_character(stand[0], wg.height(stand[0], stand[2]) + 0.4f, stand[2]);
                settle(0.35f);
                for (float e = 0.0f; e < 1.0f; e += 1.0f / 60.0f) {
                    step(1.0f / 60.0f, dir[0] * gait, dir[2] * gait);
                    bool got = false;
                    for (const engine::PhysicsWorld::Bump& b : g_physics.bumps()) {
                        ++landed;
                        mass = b.mass;
                        speed = b.speed;
                        got = true;
                    }
                    // Stop pushing the moment it connects. Holding
                    // forward into a log a third of a metre across
                    // CLIMBS it -- Jolt's step-up is 0.4 m and
                    // clambering is allowed -- which is a different
                    // mechanic and was swallowing the jog's knock
                    // entirely now that the subject is a 3.4 m half
                    // rather than a short round.
                    if (got) break;
                }
                // What the knock handed it: the peak speed of its middle
                // over the next fifteen frames, the player standing still.
                {
                    float prev[3], peak = 0.0f;
                    if (piece_mid(key, prev)) {
                        for (int q = 0; q < 15; ++q) {
                            step(1.0f / 60.0f, 0.0f, 0.0f);
                            float cur[3];
                            if (!piece_mid(key, cur)) break;
                            const float vx = (cur[0] - prev[0]) * 60.0f, vz = (cur[2] - prev[2]) * 60.0f;
                            peak = (std::max)(peak, std::sqrt(vx * vx + vz * vz));
                            for (int c = 0; c < 3; ++c) prev[c] = cur[c];
                        }
                        kick += peak;
                        ++kicks;
                    }
                }
                settle(0.6f);           // let it slide to a stop
            }
            if (kicks > 0) kick /= float(kicks);
            float after[3];
            if (!piece_mid(key, after)) return false;
            const float dx = after[0] - first[0], dz = after[2] - first[2];
            moved = std::sqrt(dx * dx + dz * dz);
            return true;
        };
        // ... and the sustained heave, which is a different regime and
        // still earns its stamina against anything too big to clamber.
        auto lean_on = [&](bool longest, float seconds, float& moved, float& spent,
                           int& leaning) -> bool {
            uint64_t key = 0;
            float mid[3], dir[3], len = 0.0f;
            if (!find_piece(longest, key, mid, dir, len)) return false;
            const float reach = piece_r + 0.60f;
            const float stand[3] = {mid[0] - dir[0] * reach, 0.0f, mid[2] - dir[2] * reach};
            g_physics.place_character(stand[0], wg.height(stand[0], stand[2]) + 0.4f, stand[2]);
            const bool was_running = g_surv_run;
            g_surv_run = true;
            settle(0.5f);
            float before[3];
            if (!piece_mid(key, before)) { g_surv_run = was_running; return false; }
            fell_woodcut_xp = woodcut_xp();    // before new_game takes it back to 0
            new_game(14.0f);            // a full bar to measure against
            const float stam0 = g_surv.stamina();
            leaning = 0;
            for (float e = 0.0f; e < seconds; e += 1.0f / 60.0f) {
                step(1.0f / 60.0f, dir[0] * 2.0f, dir[2] * 2.0f);
                if (g_physics.push().on) ++leaning;
            }
            float after[3];
            const bool ok = piece_mid(key, after);
            if (ok) {
                const float dx = after[0] - before[0], dz = after[2] - before[2];
                moved = std::sqrt(dx * dx + dz * dz);
            }
            spent = stam0 - g_surv.stamina();
            g_surv_run = was_running;
            return ok;
        };

        // 4. The whole bole: jogged into six times, then leaned on.
        // Three hundred kilos takes a knock and barely notices, and
        // leaning on it costs stamina and gets nowhere.
        float log_speed = 0.0f, log_kick = 0.0f;
        const bool got_log = bump_run(true, 5.0f, 6, log_moved, log_bumps, log_mass, log_len,
                                      log_speed, log_kick);
        const bool leaned = lean_on(true, 2.0f, log_lean_moved, log_spent, log_lean);
        std::fprintf(f, "4. the whole bole, %.1f m and %.0f kg: jogged into %d times at %.1f m/s\n"
                        "   it went %.2f m in all (%.0f N s a knock); leaned on for 2 s it went\n"
                        "   %.2f m for %.0f stamina, %d frames of contact (heave %.0f N)\n",
                     log_len, log_mass, log_bumps, log_speed, log_moved,
                     70.0f * log_speed * g_items.tuning.bump_transfer,
                     log_lean_moved, log_spent, log_lean, g_items.tuning.heave_newtons);

        const float axe = g_felling.tuning().chop_damage;
        engine::TreeFelling::Blow b;
        float eye[3], dir[3];
        // The axe's wedge takes any bush beside the trunk with it, and each
        // leaves a loose branch: off the ground before the firewood, which
        // is what the phases from here count.
        {
            std::vector<uint32_t> loose;
            for (const engine::Drops::Drop& d : g_world.drops().drops())
                if (d.shape == engine::Drops::Shape::Branch) loose.push_back(d.id);
            for (uint32_t id : loose) g_world.drops().take(id, 1000);
            if (!loose.empty()) std::fprintf(f, "   (%zu bushes went with it; their branches cleared)\n", loose.size());
        }
        // 5. The whole log, chopped through.
        for (int i = 0; i < 40 && !split_ok; ++i) {
            if (!look_at(0, eye, dir)) break;
            const int r = g_felling.chop(eye, dir, tsim, axe, &b);
            if (r == engine::TreeFelling::kChopNothing) break;
            ++split_swings;
            if (r == engine::TreeFelling::kChopSplit) split_ok = true;
            settle(0.25f);
        }
        settle(1.5f);
        const size_t after_split = own_pieces();
        std::fprintf(f, "5. the log, chopped through: %d swings, %zu pieces (two halves wanted): %s\n",
                     split_swings, after_split, split_ok && after_split == 2 ? "SPLIT" : "FAILED");
        split_ok = split_ok && after_split == 2;

        // 6. One half, chopped through: rounds of firewood.
        const engine::TreeFelling::FxStats fx_before = g_felling.fx();
        float pop_first = 2.0f, pop_last = 2.0f;
        for (int i = 0; i < 40 && !billet_ok; ++i) {
            if (!look_at(0, eye, dir)) break;
            const int r = g_felling.chop(eye, dir, tsim, axe, &b);
            if (r == engine::TreeFelling::kChopNothing) break;
            ++billet_swings;
            if (r == engine::TreeFelling::kChopBilleted) {
                billet_ok = true;
                wood_made = b.wood;
                // The frame the bundles are set down: they POP in, from
                // under full size (drops.h kPopS).
                step(1.0f / 60.0f, 0.0f, 0.0f);
                for (const engine::Drops::Drop& d : g_world.drops().drops())
                    pop_first = (std::min)(pop_first, d.pop);
            }
            settle(0.25f);
        }
        settle(1.5f);
        for (const engine::Drops::Drop& d : g_world.drops().drops())
            pop_last = (std::min)(pop_last, d.pop);
        // ...and the rounds burst as they went: splinters and bark round
        // the axis, and sawdust over the fade (felling.cpp firewood_burst).
        const engine::TreeFelling::FxStats& fxa = g_felling.fx();
        const int fw_rounds = fxa.firewood_rounds - fx_before.firewood_rounds;
        const int fw_splinters = fxa.splinters - fx_before.splinters;
        const int fw_bark = fxa.bark_flakes - fx_before.bark_flakes;
        const int fw_dust = fxa.sawdust - fx_before.sawdust;
        const bool burst_ok = fw_rounds > 0 && fw_splinters > 0 && fw_bark > 0 && fw_dust > 0;
        const bool pop_ok = pop_first < 0.5f && pop_last >= 1.0f;
        std::fprintf(f, "   the rounds coming apart: %d rounds threw %d splinters, %d bark flakes and %d\n"
                        "   sawdust: %s; the bundles popped in (smallest %.2f of the way the frame\n"
                        "   they landed, %.2f after 1.5 s): %s\n",
                     fw_rounds, fw_splinters, fw_bark, fw_dust, burst_ok ? "ok" : "FAIL", pop_first,
                     pop_last, pop_ok ? "ok" : "FAIL");
        // The rounds themselves are gone by now: a billeted log leaves
        // BUNDLES OF WOOD, not rounds (ADR-009 decision 12b), and the
        // rounds fade out over kBilletFade. So what is counted is what
        // is lying on the ground, which is also what the player sees.
        billets_made = int(g_world.drops().drops().size());
        // A bundle is a STATIC prop, not scenery and not a loose body:
        // a ray straight down onto it must hit a prop, the way the
        // rocks' probe does in --walk. Without this nothing would
        // notice if the collider stopped being made.
        bool bundle_solid = false;
        float bundle_hit = -1.0f;
        if (!g_world.drops().drops().empty()) {
            const engine::Drops::Drop& b0 = g_world.drops().drops()[0];
            const float from[3] = {b0.pos[0], b0.pos[1] + 1.0f, b0.pos[2]};
            const float down[3] = {0.0f, -1.0f, 0.0f};
            int prop = 0;
            bundle_hit = g_physics.probe_ray(from, down, 1.6f, prop);
            bundle_solid = bundle_hit > 0.0f && prop != 0 && bundle_hit < 1.0f;
        }
        std::fprintf(f, "6. a half, chopped through: %d swings, %d bundles of wood worth %d wood "
                        "(%zu trunk pieces left, the other half): %s\n"
                        "   a ray down onto a bundle hits a static prop %.2f m down "
                        "(it is %.2f m over the ground): %s\n",
                     billet_swings, billets_made, wood_made, own_pieces(),
                     billet_ok ? "FIREWOOD" : "FAILED",
                     bundle_hit, 1.0f, bundle_solid ? "solid" : "NOT SOLID");
        billet_ok = billet_ok && billets_made >= 2 && wood_made >= 1 && own_pieces() == 1 &&
                    bundle_solid && burst_ok && pop_ok;

        // 7. E on a bundle: it goes, and the wood is in the inventory.
        // Aimed as the player aims it -- the camera stood off the
        // bundle and Drops::aim run from the eye -- not take() called
        // behind the aim, which would prove the layer and not the
        // reach.
        int bundles_before = 0;
        // PICK-UP REACH held off through this phase (ADR-019): walking up
        // to one bundle would sweep its neighbours into the bag, which is
        // the feature working and not what this phase counts -- E on ONE.
        const bool reach_was = g_skills_ok;
        g_skills_ok = false;
        {
            const int item = g_items.find(g_felling.tuning().wood_item);
            const int had = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
            bundles_before = int(g_world.drops().drops().size());
            // Through PICK_UP, the window's own E, with the camera
            // aimed as a player aims it -- not Drops::aim called
            // behind it. The layer already has a test; what has never
            // had one is the caller, and that is exactly how the
            // particles went silent with every check green.
            std::string prompt_seen;
            const bool was_captured = g_captured;
            g_captured = true;                     // update_prompt only runs captured
            for (int w = 0; w < 8 && wood_taken == 0; ++w) {
                if (w >= int(g_world.drops().drops().size())) break;
                const float tgt[3] = {g_world.drops().drops()[size_t(w)].pos[0],
                                      g_world.drops().drops()[size_t(w)].pos[1],
                                      g_world.drops().drops()[size_t(w)].pos[2]};
                // WALK UP TO IT. The reach is measured from the
                // player's head (chop_origin), not from the camera,
                // which in third person is four metres further back --
                // so moving only the camera proves nothing and was the
                // first thing this check caught.
                const float stand[3] = {tgt[0] + 0.95f, 0.0f, tgt[2] + 0.95f};
                g_physics.place_character(stand[0], wg.height(stand[0], stand[2]) + 0.5f, stand[2]);
                settle(0.5f);
                float head[3];
                chop_origin(head);
                for (int k = 0; k < 3; ++k) dir[k] = tgt[k] - head[k];
                const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                for (int k = 0; k < 3; ++k) dir[k] /= dl;
                g_camera.yaw = std::atan2(dir[0], dir[2]);
                g_camera.pitch = std::asin(dir[1]);
                // THIRD PERSON, which is how the game opens: the eye
                // is g_cam_dist BEHIND the player, so a bundle at
                // their feet is five metres along the camera's ray
                // while being one from their hand. Putting the camera
                // at the head instead is first person, and a check
                // written that way passed while the thing could not
                // be picked up in play at all.
                g_camera.x = head[0] - dir[0] * g_cam_dist;
                g_camera.y = head[1] - dir[1] * g_cam_dist;
                g_camera.z = head[2] - dir[2] * g_cam_dist;
                const int before_pick = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
                update_prompt();
                if (prompt_seen.empty()) prompt_seen = g_prompt;
                pick_up();
                finish_pulls();
                const int after_pick = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
                wood_taken = after_pick - before_pick;
            }
            g_captured = was_captured;
            settle(0.5f);
            const int now = g_surv_ok ? g_surv.inventory().count_of(item) : 0;
            const int left = int(g_world.drops().drops().size());
            pick_ok = wood_taken > 0 && (!g_surv_ok || now - had == wood_taken) &&
                      left == bundles_before - 1;
            // ... and the bundles through a save: they are world state
            // now, like the edits and the felled trees, and nothing
            // else would notice if the format drifted.
            engine::Drops dcheck;
            std::string derr;
            bool dmis = false;
            const bool saved = g_world.drops().save("build/fell_drops.bin", wg.field_id(), derr);
            const bool rt = saved &&
                            dcheck.load("build/fell_drops.bin", wg.field_id(), derr, dmis) &&
                            dcheck.drops().size() == g_world.drops().drops().size() &&
                            !dcheck.drops().empty() &&
                            dcheck.drops()[0].count == g_world.drops().drops()[0].count;
            // The prompt is what a player sees before they press E, so
            // it is asserted too: a bundle you cannot aim at, with a
            // silent crosshair, is the failure this phase exists for.
            const bool prompted = prompt_seen.find("[E]") != std::string::npos &&
                                  prompt_seen.find("ood") != std::string::npos;
            // ... and it was a THIRD-PERSON eye. Asserted, because the
            // bug this phase exists for only happens when the camera
            // is behind the player, and a check that quietly became
            // first person would go green with the game broken.
            const bool third = g_cam_dist > 1.0f;
            pick_ok = pick_ok && rt && prompted && third;
            std::fprintf(f, "7. E on a bundle, through the window's own pick_up, from a\n"
                            "   third-person eye %.1f m behind the player: the crosshair said\n"
                            "   \"%s\"; +%d %s in the inventory (%d -> %d),\n"
                            "   %d bundles left of %d, %zu back through a save: %s\n",
                         g_cam_dist, prompt_seen.c_str(),
                         wood_taken, item >= 0 ? g_items[item].name.c_str() : "wood", had, now,
                         left, bundles_before, dcheck.drops().size(),
                         pick_ok ? "picked up" : "FAILED");
        }
        g_skills_ok = reach_was;

        // 8. A PIECE of the log, walked into at each of the three
        // gaits -- the remaining half, since the rounds are wood on
        // the ground now (ADR-009 decision 12b) and a bundle is not a
        // body to shove. The
        // distance goes as the SQUARE of the approach speed, because
        // the impulse is linear in it and the slide that follows is
        // v^2 / 2a -- so a walk barely marks it and a sprint sends it.
        float sp_w = 0.0f, sp_j = 0.0f, sp_s = 0.0f, k_w = 0.0f, k_j = 0.0f, k_s = 0.0f;
        int bw = 0, bj = 0, bs = 0;
        const bool got_w = bump_run(false, 1.4f, 2, round_walk, bw, round_mass, round_len, sp_w, k_w);
        const bool got_j = bump_run(false, 5.0f, 5, round_jog, bj, round_mass, round_len, sp_j, k_j);
        const bool got_s = bump_run(false, 8.0f, 2, round_sprint, bs, round_mass, round_len, sp_s, k_s);
        const bool got_round = got_w && got_j && got_s;
        round_bumps = bw + bj + bs;
        round_moved = round_walk + round_jog + round_sprint;
        std::fprintf(f, "8. a piece, %.1f m, %.2f m thick and %.0f kg, walked into twice at each gait, five times at a jog:\n"
                        "   walk %.2f m (%d knocks), jog %.2f m (%d), sprint %.2f m (%d)\n",
                     round_len, 2.0f * piece_r, round_mass, round_walk, bw, round_jog, bj, round_sprint, bs);
        // What the arithmetic says each knock should be worth: the
        // impulse over the mass, then stopped by the prism's rolling
        // threshold (tan(pi/8) g) or by sliding friction (mu g).
        {
            const float m = round_mass > 1.0f ? round_mass : 1.0f;
            const float roll_a = 0.414f * 9.81f, slide_a = 0.7f * 9.81f;
            for (int k = 0; k < 3; ++k) {
                const float v = k == 0 ? 1.4f : (k == 1 ? 5.0f : 8.0f);
                const float dv = 70.0f * v * g_items.tuning.bump_transfer / m;
                std::fprintf(f, "   %-6s a knock is %5.0f N s -> %.2f m/s -> %.2f m rolling, "
                                "%.2f m sliding\n",
                             k == 0 ? "walk" : (k == 1 ? "jog" : "sprint"),
                             70.0f * v * g_items.tuning.bump_transfer, dv,
                             dv * dv / (2.0f * roll_a), dv * dv / (2.0f * slide_a));
            }
        }
        // What is asserted: that every walk-in lands a knock, that the
        // knocks move the round and that they scale with the approach
        // -- and that the same six knocks barely trouble a bole three
        // times its weight. How far a piece then slides is the
        // ground's business, so the margins are wide on purpose.
        // Per KNOCK, not per attempt: a sprint sends the round metres
        // away and the next run-up can slide past its end, so one of
        // the two is allowed to miss.
        const bool landed = log_bumps >= 5 && bw >= 2 && bj >= 2 && bs >= 1;
        const float per_w = bw ? round_walk / float(bw) : 0.0f;
        const float per_j = bj ? round_jog / float(bj) : 0.0f;
        const float per_s = bs ? round_sprint / float(bs) : 0.0f;
        // On the KICK (the speed a knock hands the piece), not on the
        // distance it then slides: see bump_run.
        const bool scales = k_s > k_j && k_j > k_w;
        // PER KNOCK, not per attempt. Phase 4 lands six on the bole and
        // this lands two on a piece, so the totals answer different
        // questions -- they only agreed while this phase bumped a
        // 111 kg round, and a half is 191 kg. What is meant is that the
        // lighter piece shifts where the whole log hardly does.
        const float per_log = log_bumps ? log_moved / float(log_bumps) : 0.0f;
        // Twice the mass takes half the speed from the same knock. Where on the
        // log each lands moves it: over two knocks the ratio was 1.5 to 2.6, so
        // five are averaged, and the bar stands between mass ignored (1) and 2.
        const bool gradient = k_j > log_kick * 1.35f;
        // The sustained heave is NOT asserted here: this tree's bole is
        // 0.33 m across, so the player climbs it rather than leaning on
        // it, which is now allowed. It still earns its stamina against
        // something too tall to clamber -- a big oak's bole is 0.7 m --
        // and the line above reports what little it got here.
        push_ok = got_log && got_round && leaned && landed && scales && gradient;
        std::fprintf(f, "   per knock: walk %.2f m, jog %.2f m, sprint %.2f m "
                        "(the whole bole: %.2f m)\n"
                        "   what a knock hands it (peak speed, asserted): walk %.2f m/s, jog %.2f, sprint %.2f "
                        "(the whole bole at a jog: %.2f)\n"
                        "   every walk-in landed a knock %s, they scale with the gait %s, and\n"
                        "   a jog shifts this piece far more than the whole bole %s: %s\n",
                     per_w, per_j, per_s, per_log, k_w, k_j, k_s, log_kick,
                     landed ? "yes" : "NO", scales ? "yes" : "NO", gradient ? "yes" : "NO",
                     push_ok ? "yes" : "FAILED");

        // The firewood, from where the player stood to pick it up.
        if (look_at(0, eye, dir)) {
            engine::Camera c = g_camera;
            c.x = eye[0] + 2.0f; c.y = eye[1] + 1.0f; c.z = eye[2] + 2.0f;
            c.yaw = std::atan2(eye[0] - c.x, eye[2] - c.z);
            c.pitch = -0.45f;
            RECT cr;
            GetClientRect(hwnd, &cr);
            engine::ViewConstants v = {};
            fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
            std::string err;
            g_renderer.capture(v, "build/fell_wood.bmp", err);
        }
        // ... and ONE BUNDLE, close enough to judge. The wide shot has
        // it four pixels across, which is no way to look at the thing
        // a player walks up to.
        if (!g_world.drops().drops().empty()) {
            const engine::Drops::Drop& b = g_world.drops().drops()[0];
            engine::Camera c = g_camera;
            c.x = b.pos[0] + 1.45f; c.y = b.pos[1] + 0.95f; c.z = b.pos[2] + 1.45f;
            c.yaw = std::atan2(b.pos[0] - c.x, b.pos[2] - c.z);
            c.pitch = -0.52f;
            RECT cr;
            GetClientRect(hwnd, &cr);
            engine::ViewConstants v = {};
            fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), tsim, v);
            std::string err;
            g_renderer.capture(v, "build/fell_bundle.bmp", err);
            std::fprintf(f, "   build/fell_bundle.bmp is one bundle up close (%d wood)\n", b.count);
        }
    }
    // `wall_ok` is NOT here: phase 10 is inside phase 9, which runs
    // after this line, so a flag set there and read here is always
    // false. It goes with the crush verdict below.
    if (!(split_ok && billet_ok && pick_ok && push_ok)) verdict_fail = 1;

    // 9. STANDING IN THE WAY. A tree that comes down on the woodcutter
    //    hits them with the blow it would have dealt a sapling -- the
    //    mass its body met at the point that touched, the closing speed
    //    there, impact_per_chop joules to a chop (felling.h) -- and the
    //    axe's currency is the player's, so a crown is worth several
    //    times a fresh one's health. Dying to the first tree you fell
    //    is a rite of passage.
    bool crush_ok = false;
    float t9 = 30.0f;   // phases 4-8 kept their own clock inside their block
    {
        // Another tree near the first, big enough to matter, with a
        // direction it can go in where there is room to stand at the
        // reach of its crown and the ground is not a cliff.
        const std::vector<worldgen::TreeInstance> now = g_world.tree_field().standing();
        const worldgen::TreeInstance* vic = nullptr;
        float vh = 0.0f, vr = 0.0f, vbase[3] = {0, 0, 0}, vdir[3] = {1, 0, 0};
        float stand[3] = {0, 0, 0}, nearest = 1e30f;
        for (size_t i = 0; i < now.size(); ++i) {
            float b2[3], h2 = 0.0f, r2 = 0.0f;
            int n2 = 0;
            if (!g_felling.tree_info(now[i].id, b2, h2, r2, n2)) continue;
            if (h2 < 10.0f || r2 < 0.15f) continue;
            const float dx = now[i].x - tree.x, dz = now[i].z - tree.z;
            const float d2 = dx * dx + dz * dz;
            if (d2 > 60.0f * 60.0f || d2 >= nearest) continue;
            // THE WAY IT LEANS, and no other. A tree goes over the way it
            // already leans (felling.cpp's topple_lean): a KNOCKED one is
            // a free body given a spin, and thrown across its own lean it
            // rolls back over toward it. This phase used to try sixteen
            // headings and take the first with room to stand, and on
            // v28's spawn that one was across the lean -- the tree came
            // down 77 degrees off and never nearer the player than 5 m.
            float ux = 0.0f, uz = 0.0f;
            if (!tree_lean(now[i], ux, uz)) continue;
            {
                // Under the crown, well out along the trunk, where the
                // blow is worth something.
                const float sx = now[i].x + ux * 0.62f * h2, sz = now[i].z + uz * 0.62f * h2;
                const float g = wg.height(sx, sz);
                if (std::fabs(g - b2[1]) > 2.0f) continue;
                // The whole fall clear, not only where they stand: a
                // trunk in the way is exactly how this phase went red
                // when the spawn moved -- the tree came down 77 degrees
                // off and never nearer than 5 m to the player.
                if (!fall_clear(now, i, ux, uz, h2, 3.0f)) continue;
                nearest = d2;
                vic = &now[i];
                vh = h2; vr = r2;
                for (int c = 0; c < 3; ++c) vbase[c] = b2[c];
                vdir[0] = ux; vdir[1] = 0.0f; vdir[2] = uz;
                stand[0] = sx; stand[1] = g; stand[2] = sz;
            }
        }
        if (!vic) {
            std::fprintf(f, "9. standing in the way: NO SECOND TREE with room to stand under it\n");
        } else {
            const float ph = 2.0f * g_physics.character_half_extent();
            const float pr = g_physics.character_radius();
            // Everything in the list so far came from phases 4-8, where
            // the player spent twenty seconds walking into logs and
            // shoving them about. None of it should have hurt: a log
            // the player pushes is going AWAY from them.
            float shove_dmg = 0.0f;
            for (size_t i = 0; i < g_felling.player_hits().size(); ++i)
                shove_dmg += g_felling.player_hits()[i].damage;
            g_felling.clear_player_hits();
            // 10. AND A WALL IN THE SAME FALL (ADR-009 phase 4). The
            // player is held where they stand; a 2 x 2 wall goes two
            // metres further along the same line, so one tree is
            // measured against both. Its health is in the axe's own
            // currency, so no second scale of damage is needed and
            // none exists.
            uint32_t wall10 = 0;
            float wall10_hp = 0.0f;
            int wood10 = 0;
            for (size_t i = 0; i < g_world.drops().drops().size(); ++i)
                if (g_world.drops().drops()[i].item == "wood")
                    wood10 += g_world.drops().drops()[i].count;
            const int t_w10 = g_build_ok ? g_pieces.find("wood_wall_2x2") : -1;
            if (t_w10 >= 0) {
                // BESIDE THE PLAYER, two metres further along the
                // fall: that is where the tree demonstrably arrives
                // (phase 9 measures the blow there), and past the
                // bole's own length it arrives nowhere -- the crown
                // sheds at about eighty degrees, so the tip of the
                // STANDING tree is not where the FALLEN one reaches.
                // v51: 1.5 m IN FRONT of them, not 2 m past. Past them
                // was past the bole on v51's ground: the crown landed
                // first (and came off) and the 9 m bole left reached
                // nothing at 11.8 m.
                const float wx = stand[0] - vdir[0] * 1.5f;
                const float wz = stand[2] - vdir[2] * 1.5f;
                const float wyh = wg.height(wx, wz);
                const float wpos[3] = {wx, wyh, wz};
                // Square to the fall, so the tree meets its face.
                const float yaw10 = std::atan2(vdir[0], vdir[2]);
                const float wrot[4] = {0.0f, std::sin(0.5f * yaw10), 0.0f,
                                       std::cos(0.5f * yaw10)};
                wall10 = g_structures.place(t_w10, wpos, wrot, 0.0);
                g_renderer.set_structures(&g_structures);
                build_world_changed();
                // ALREADY WEAKENED, down to one chop's worth. A 2 x 2
                // wall is 320 health and one tree landing on it is
                // worth about sixty -- which is the right answer for
                // the game (a tree damages a hut, it does not flatten
                // it) and no test of DESTRUCTION at all. So the
                // subject is a wall that has already taken its
                // beating, and the tree finishes it through the same
                // path a player would see.
                if (const engine::build::Placed* wq = g_structures.find(wall10)) {
                    wall10_hp = wq->health;
                    g_structures.damage(wall10, wall10_hp - 15.0f);
                    wall10_hp = 15.0f;
                }
            }

            g_physics.place_character(stand[0], stand[1] + 0.05f, stand[2]);
            g_physics.character_position(g_feet);
            // CUT, not knocked: hinged at the stump, as the axe leaves
            // it, down its own lean (vdir, above). Knocked -- a free body
            // on its stump -- this tree's butt rolled off the stump's
            // rounded top at 45 degrees and the trunk swung 86 degrees
            // round; the phase is about felling a tree onto yourself,
            // which is a cut.
            const bool dropped = g_felling.fell_toward(vic->id, vdir, false);
            float worst = 0.0f, worst_mass = 0.0f, worst_speed = 0.0f, total = 0.0f;
            int blows = 0;
            bool shot9 = false;
            // WHERE THE TREE WENT, so a miss can be read rather than
            // guessed at: its log's closest approach to the player's
            // body, when, and the heading it finally lies along against
            // the one it was thrown along.
            float near9 = 1e30f, near9_t = -1.0f, tip9[3] = {0, 0, 0}, butt9[3] = {0, 0, 0};
            bool seen9 = false;
            std::vector<engine::TreeFelling::Shape> sh9;
            for (float e = 0.0f; e < 6.0f; e += 1.0f / 60.0f) {
                t9 += 1.0f / 60.0f;
                sync_physics_terrain();
                sync_sea(t9);
                // Held where they stand -- a test of the blow, not of
                // whether the capsule is shoved out of the way.
                g_physics.place_character(stand[0], stand[1] + 0.05f, stand[2]);
                g_physics.step_player(1.0f / 60.0f, 0.0f, 0.0f, false, 0.0f);
                g_physics.character_position(g_feet);
                g_felling.set_player(g_feet, ph, pr);
                bodies_frame(1.0f / 60.0f);
                felling_frame(g_feet[0], g_feet[2]);
                // Never drained, so felling keeps adding to one entry
                // per log: the totals are read once it is over.
                blows = int(g_felling.player_hits().size());
                g_felling.shapes(sh9);
                for (size_t q = 0; q < sh9.size(); ++q) {
                    const engine::TreeFelling::Shape& lg = sh9[q];
                    if (!lg.capsule) continue;
                    const float bx = lg.a[0] - vbase[0], bz = lg.a[2] - vbase[2];
                    if (bx * bx + bz * bz > 6.0f * 6.0f) continue;   // not the victim's
                    seen9 = true;
                    for (int c = 0; c < 3; ++c) { butt9[c] = lg.a[c]; tip9[c] = lg.b[c]; }
                    if (std::getenv("BIOMES_FELL_TRACE") && int(e * 60.0f + 0.5f) % 15 == 0) {
                        const float hx = lg.b[0] - lg.a[0], hy = lg.b[1] - lg.a[1], hz = lg.b[2] - lg.a[2];
                        const float hl = std::sqrt(hx * hx + hz * hz);
                        const float hd = hl > 1e-3f ? (hx * vdir[0] + hz * vdir[2]) / hl : 0.0f;
                        std::fprintf(f, "   t %.2f  butt (%+.2f, %+.2f, %+.2f) from the base  tilt %.0f deg  "
                                        "heading %.0f deg off  r %.2f  %s\n",
                                     double(e), double(lg.a[0] - vbase[0]), double(lg.a[1] - vbase[1]),
                                     double(lg.a[2] - vbase[2]),
                                     double(std::atan2(hl, hy) * 57.29578f),
                                     double(std::acos((std::max)(-1.0f, (std::min)(1.0f, hd))) * 57.29578f),
                                     double(lg.r), lg.resting ? "resting" : "moving");
                    }
                    for (int k = 0; k <= 40; ++k) {
                        const float u = float(k) / 40.0f;
                        const float px = lg.a[0] + (lg.b[0] - lg.a[0]) * u;
                        const float py = lg.a[1] + (lg.b[1] - lg.a[1]) * u;
                        const float pz = lg.a[2] + (lg.b[2] - lg.a[2]) * u;
                        const float cy = (std::max)(g_feet[1], (std::min)(g_feet[1] + ph, py));
                        const float dd = std::sqrt((px - g_feet[0]) * (px - g_feet[0]) + (py - cy) * (py - cy) +
                                                   (pz - g_feet[2]) * (pz - g_feet[2])) - lg.r - pr;
                        if (dd < near9) { near9 = dd; near9_t = e; }
                    }
                }
                if (blows > 0 && !shot9) {
                    // The moment it reaches them, from the side.
                    shot9 = true;
                    engine::Camera c = g_camera;
                    c.x = stand[0] - vdir[2] * 9.0f;
                    c.z = stand[2] + vdir[0] * 9.0f;
                    c.y = wg.height(c.x, c.z) + 2.6f;
                    c.yaw = std::atan2(stand[0] - c.x, stand[2] - c.z);
                    c.pitch = -0.05f;
                    RECT cr;
                    GetClientRect(hwnd, &cr);
                    engine::ViewConstants v = {};
                    fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), t9, v);
                    std::string err;
                    g_renderer.capture(v, "build/fell_crush.bmp", err);
                }
                frame(t9);
            }
            if (t_w10 >= 0) {
                const engine::build::Placed* wq = g_structures.find(wall10);
                const float left = wq ? wq->health : 0.0f;
                const bool gone = wq == nullptr;
                int wood = 0;
                for (size_t i = 0; i < g_world.drops().drops().size(); ++i)
                    if (g_world.drops().drops()[i].item == "wood")
                        wood += g_world.drops().drops()[i].count;
                // THE REFUND IS THE OTHER HALF OF THE RULE (decision
                // 12): whatever took the piece down, exactly what it
                // takes to rebuild comes back -- and onto the GROUND,
                // because a tree can flatten a roof with the player
                // two hundred metres away.
                wall_ok = gone && wood >= wood10 + 2;
                std::fprintf(f, "10. a wall in the fall, already down to %.0f health: %.0f "
                                "left%s; wood on the ground %d -> %d -- %s\n",
                             double(wall10_hp), double(left), gone ? " (IT CAME DOWN)" : "",
                             wood10, wood, wall_ok ? "ok" : "FAIL");
            }
            const std::vector<engine::TreeFelling::PlayerHit>& hs = g_felling.player_hits();
            for (size_t i = 0; i < hs.size(); ++i) {
                total += hs[i].damage;
                if (hs[i].energy <= worst) continue;
                worst = hs[i].energy;
                worst_mass = hs[i].mass;
                worst_speed = hs[i].speed;
            }
            const float base_hp = g_items.tuning.base_health;
            crush_ok = blows > 0 && total > 0.0f && shove_dmg <= 0.0f;
            std::fprintf(f, "9. standing in the way: a %.1f m tree (%08x) felled onto the player\n"
                            "   %.1f m out along it, %s\n",
                         vh, vic->id, 0.62f * vh, dropped ? "cut" : "NOT CUT");
            std::fprintf(f, "   %d log%s hit them: hardest %.1f m/s on %.0f kg = %.0f J; %.0f damage in all,\n"
                            "   against a fresh player's %.0f health -- %s\n",
                         blows, blows == 1 ? "" : "s", worst_speed, worst_mass, worst, total, base_hp,
                         total >= base_hp ? "IT KILLS THEM" : "they live");
            {
                const float hx = tip9[0] - butt9[0], hz = tip9[2] - butt9[2];
                const float hl = std::sqrt(hx * hx + hz * hz);
                const float dot = hl > 1e-3f ? (hx * vdir[0] + hz * vdir[2]) / hl : 0.0f;
                std::fprintf(f, "   its log %s: closest to the player's body %.2f m (at %.2f s); it ended lying "
                                "%.0f degrees off the way it was thrown, its tip %.1f m up, %.1f m from where they stand\n",
                             seen9 ? "was tracked" : "was NEVER FOUND", double(near9), double(near9_t),
                             double(std::acos((std::max)(-1.0f, (std::min)(1.0f, dot))) * 57.29578f),
                             double(tip9[1] - stand[1]),
                             double(std::sqrt((tip9[0] - stand[0]) * (tip9[0] - stand[0]) +
                                              (tip9[2] - stand[2]) * (tip9[2] - stand[2]))));
            }
            std::fprintf(f, "   the twenty seconds of shoving logs about before this cost them\n"
                            "   %.0f damage (0 wanted: a log the player pushes goes AWAY from them)\n"
                            "   build/fell_crush.bmp\n", shove_dmg);
        }
    }
    if (!crush_ok || !wall_ok) verdict_fail = 1;

    // 11. A LOG ROLLING (2026-12-14). What it trails is paid for by the
    //     energy it LOSES to the ground (felling.cpp's roll_frame), so a
    //     log lying still -- in contact every frame -- must throw nothing,
    //     and the same log set rolling must throw grit and dust. The
    //     control comes first: it is the half that catches a trail keyed
    //     to contact rather than to loss.
    if (!do_verify) {
        float t11 = t9 + 40.0f;
        auto step11 = [&](float dt_s) {
            t11 += dt_s;
            sync_physics_terrain();
            sync_sea(t11);
            g_physics.step_player(dt_s, 0.0f, 0.0f, false, 0.0f);
            g_physics.character_position(g_feet);
            bodies_frame(dt_s);
            felling_frame(g_feet[0], g_feet[2]);
            frame(t11);
        };
        // WAIT FOR REST, not for a fixed time. Whether the half has
        // fully settled after a fixed 1.5 s was the physics' own
        // run-to-run variance, and a log still creeping over kRestSpeed
        // owes a burst -- correctly -- which failed the control one run
        // in three. Every piece asleep (rest_body's verdict, the
        // navmesh's `resting`), up to 12 s, then a second of quiet.
        std::vector<engine::TreeFelling::Shape> sh11;
        float waited11 = 0.0f;
        bool settled11 = false;
        for (; waited11 < 12.0f; waited11 += 1.0f / 60.0f) {
            sh11.clear();
            g_felling.shapes(sh11);
            bool all = true;
            for (size_t i = 0; i < sh11.size(); ++i)
                if (sh11[i].capsule && !sh11[i].resting) { all = false; break; }
            if (all && waited11 >= 0.5f) { settled11 = true; break; }
            step11(1.0f / 60.0f);
        }
        g_felling.reset_fx();
        for (float e = 0.0f; e < 1.0f; e += 1.0f / 60.0f) step11(1.0f / 60.0f);
        const int rest_bursts = g_felling.fx().roll_bursts;
        // 7 m/s, not 4: a 137 kg half rolling at 4 m/s carries about
        // 1.1 kJ, under one burst's 1200 J, so it only ever threw on a
        // slope steep enough to feed it -- v51's ground moved the slope.
        // At 7 it has about 5 kJ to lose on level ground.
        const float kick11 = 7.0f;
        // The half phase 6 left, or -- the tree of phase 9 breaks up a log it comes down
        // on -- whatever is still a log.
        const bool kicked = g_felling.roll_piece(tree.id, kick11) || g_felling.roll_piece(0, kick11);
        for (float e = 0.0f; e < 2.5f; e += 1.0f / 60.0f) step11(1.0f / 60.0f);
        const engine::TreeFelling::FxStats& rf = g_felling.fx();
        const bool roll_ok = settled11 && kicked && rest_bursts == 0 && rf.roll_bursts > 0 && rf.roll_grit > 0 &&
                             rf.roll_dust > 0;
        std::fprintf(f, "\n11. a log rolling: every piece asleep after %.2f s%s; at rest for a second\n"
                        "   it threw %d bursts (0 wanted); set rolling at %.0f m/s%s it lost %.0f J to the ground and threw %d\n"
                        "   bursts -- %d grit, %d dust: %s\n",
                     double(waited11), settled11 ? "" : " (NEVER SETTLED)",
                     rest_bursts, double(kick11), kicked ? "" : " (NO PIECE TO ROLL)", rf.roll_joules,
                     rf.roll_bursts, rf.roll_grit, rf.roll_dust, roll_ok ? "ok" : "FAIL");
        if (!roll_ok) verdict_fail = 1;
    }

    // A picture of it: from 10 m back, looking at the log's middle.
    {
        const float ux = 2.0f * (rot[0] * rot[1] - rot[3] * rot[2]);
        const float uz = 2.0f * (rot[1] * rot[2] + rot[3] * rot[0]);
        const float mx = pos[0] + ux * 0.4f * height, mz = pos[2] + uz * 0.4f * height;
        engine::Camera c = g_camera;
        c.x = mx - 9.0f; c.z = mz - 9.0f;
        c.y = wg.height(c.x, c.z) + 3.5f;
        c.yaw = std::atan2(mx - c.x, mz - c.z);
        c.pitch = -0.22f;
        RECT cr;
        GetClientRect(hwnd, &cr);
        engine::ViewConstants v = {};
        fill_view(c, float(cr.right - cr.left), float(cr.bottom - cr.top), 20.0f, v);
        std::string err;
        g_renderer.capture(v, "build/fell.bmp", err);
    }
    // SOUND (docs/adr-020-audio.md): what the game POSTED while this
    // mode drove it through the window's own paths -- the walk, the
    // swings, the fall, the bundles picked up. No device opens here; the
    // posts are counted either way, so this says the CALLERS ask, which
    // is the half --audio-test cannot see.
    if (!do_verify && g_audio_table_ok) {
        // Footsteps are --walk's: this mode moves the body without
        // publish_character, which is where a step is decided.
        const char* want[] = {"axe_swing", "chop_wood", "tree_fall", "log_land", "pickup"};
        std::string line;
        bool all = true;
        for (const char* id : want) {
            const uint32_t n = sound_posts(id);
            line += std::string(" ") + id + " " + std::to_string(n);
            all = all && n > 0;
        }
        std::fprintf(f, "%s  sounds posted:%s\n", all ? "PASS" : "FAIL", line.c_str());
        if (!all) verdict_fail = 1;
    }
    // WOODCUTTING (docs/adr-019-skills.md): every swing above went
    // through land_swing, so every bite trained it.
    if (!do_verify && g_skills_ok && g_surv_ok) {
        const double x = fell_woodcut_xp >= 0.0 ? fell_woodcut_xp : woodcut_xp();
        std::fprintf(f, "%s  woodcutting: %.1f XP from the felling, splitting and billeting\n", x > 0.0 ? "PASS" : "FAIL", x);
        if (x <= 0.0) verdict_fail = 1;
    }
    std::fprintf(f, "\n%s\n", verdict_fail ? "FAIL" : "PASS");
    std::fclose(f);
    g_renderer.shutdown();
    g_physics.shutdown();
    return verdict_fail;
}

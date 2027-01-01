// --map-test (ADR-016 phase 1): the map's picture, which way it is up, and
// a still of it. build/map_test.txt, exit code = failures. Sections C and D
// (exploring, marks) arrive with ADR-016's phases 2 and 4.
//
// THE ORIENTATION IS CHECKED TWICE, and the second time is the one with
// teeth: the C++ arithmetic (map_view.h) can be right while the shader's
// copy of it is mirrored, so the still is read back and compared, point by
// point, against the painted image looked up through that arithmetic -- and
// against the same image MIRRORED, which must agree far worse.
int run_map_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    namespace mp = engine::map;
    std::remove("build/map_test.txt");
    FILE* f = std::fopen("build/map_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto num = [](const char* fmt, double a, double b = 0.0, double c = 0.0, double d = 0.0) {
        char buf[240];
        std::snprintf(buf, sizeof buf, fmt, a, b, c, d);
        return std::string(buf);
    };
    const engine::SeedGround& wg = g_world.ground();
    std::fprintf(f, "map test: seed world, spawn (%.0f, %.0f), radius %.0f m\n\n", g_spawn.x, g_spawn.z,
                 wg.params().radius);

    // --- A. the paint ------------------------------------------------------
    std::fprintf(f, "A. the paint\n");
    std::vector<float> rgb;
    std::string err;
    check(mp::load_map_colours(wg.table(), "worldgen/data/archetypes.json", rgb, err),
          "every biome has a map colour " + err);
    mp::MapImage a, b;
    const int hw = int((std::max)(1u, std::thread::hardware_concurrency()));
    const bool pa = mp::paint_map(wg.world(), wg.params(), wg.table(), rgb, kMapSize, hw, a);
    const bool pb = mp::paint_map(wg.world(), wg.params(), wg.table(), rgb, kMapSize, (std::max)(1, hw / 3), b);
    check(pa && pb, num("painted twice: %.0f ms on %.0f threads, %.0f ms on %.0f", a.ms, a.threads, b.ms, b.threads));
    check(a.rgba == b.rgba, "the same bytes both times, on different thread counts: a pure function of the seed");
    const int N = a.size;
    auto texel = [&](float x, float z) -> const uint8_t* {
        int i = int((x / a.extent + 0.5f) * N), j = int((z / a.extent + 0.5f) * N);
        i = std::clamp(i, 0, N - 1);
        j = std::clamp(j, 0, N - 1);
        return &a.rgba[(size_t(j) * N + i) * 4];
    };
    {
        const uint8_t* c = texel(g_spawn.x, g_spawn.z);
        check(c[1] > c[2], num("the spawn's texel is land-coloured: rgb (%.0f, %.0f, %.0f)", c[0], c[1], c[2]));
        // Water: march out along the spawn's own bearing to deep sea.
        const worldgen::SeedWorld& w = wg.world();
        const worldgen::WorldParams& wp = wg.params();
        float sx = 0.0f, sz = 0.0f;
        bool found = false;
        const float len = std::sqrt(g_spawn.x * g_spawn.x + g_spawn.z * g_spawn.z);
        const float ux = len > 1.0f ? g_spawn.x / len : 1.0f, uz = len > 1.0f ? g_spawn.z / len : 0.0f;
        for (float r = len; r < wp.radius * 0.995f && !found; r += 20.0f) {
            const float x = ux * r, z = uz * r;
            if (worldgen::terrain_height(w, wp, wg.table(), x, z, r / wp.radius) < wg.table().sea_level - 30.0f) {
                sx = x; sz = z; found = true;
            }
        }
        const uint8_t* d = texel(sx, sz);
        check(found && d[2] > d[1] && d[1] > d[0],
              num("deep water %.0f m out along the spawn's bearing is sea-coloured: rgb (%.0f, %.0f, %.0f)",
                  std::sqrt(sx * sx + sz * sz), d[0], d[1], d[2]));
        // North-up for looking at, the raw paint (not the draw pass).
        std::vector<uint8_t> out(size_t(N) * N * 3);
        for (int row = 0; row < N; ++row)
            for (int col = 0; col < N; ++col) {
                const uint8_t* t = &a.rgba[(size_t(row) * N + col) * 4];   // +x right, as the map reads
                for (int q = 0; q < 3; ++q) out[(size_t(row) * N + col) * 3 + q] = t[q];
            }
        write_bmp24("build/map_paint.bmp", N, N, out);
        std::fprintf(f, "      build/map_paint.bmp: the whole paint, north-up, %d px\n", N);
    }

    // --- B. orientation, the arithmetic --------------------------------------
    std::fprintf(f, "\nB. orientation: the map follows the 3D view\n");
    {
        // NOT against a naming. The first version asserted "east is right"
        // with east taken as -x from the sky's naming, passed, and was the
        // mirror image of the game: a player saw the arrow turn the wrong
        // way. The truth is Camera::basis -- what is on the player's right in
        // the view must be on the right of the arrow on the map.
        mp::MapView v;
        v.x = 100; v.y = 50; v.w = 1280; v.h = 720;
        v.cx = g_spawn.x; v.cz = g_spawn.z; v.mpp = 5.0f;
        float px0, py0;
        mp::world_to_screen(v, g_spawn.x, g_spawn.z, px0, py0);
        check(std::fabs(px0 - 740.0f) < 1e-3f && std::fabs(py0 - 410.0f) < 1e-3f,
              num("the centre lands at the rect's middle: (%.2f, %.2f)", px0, py0));
        engine::Camera cam;
        cam.pitch = 0.0f;
        cam.yaw = 3.14159265f;   // facing -z: the arrow points UP
        float fwd[3], right[3], up[3];
        cam.basis(fwd, right, up);
        float fx, fy, rx, ry;
        mp::world_to_screen(v, g_spawn.x + fwd[0] * 1000.0f, g_spawn.z + fwd[2] * 1000.0f, fx, fy);
        mp::world_to_screen(v, g_spawn.x + right[0] * 1000.0f, g_spawn.z + right[2] * 1000.0f, rx, ry);
        check(fy < py0 - 199.0f && std::fabs(fx - px0) < 1e-2f,
              num("facing -z, 1 km AHEAD is 200 px UP: %+.1f px", fy - py0));
        check(rx > px0 + 199.0f && std::fabs(ry - py0) < 1e-2f,
              num("and 1 km to the VIEW's RIGHT (Camera::basis) is 200 px to the MAP's right: %+.1f px", rx - px0));
        // Turning right with the mouse: CLAUDE.md, +yaw turns LEFT on
        // screen, so a turn to the right LOWERS the yaw -- and the arrow
        // must go clockwise, its tip moving right from straight up.
        engine::Camera turned = cam;
        turned.yaw -= 0.3f;
        float tf[3], tr[3], tu[3];
        turned.basis(tf, tr, tu);
        float tx, ty;
        mp::world_to_screen(v, g_spawn.x + tf[0] * 1000.0f, g_spawn.z + tf[2] * 1000.0f, tx, ty);
        check(tx > px0 + 50.0f && ty < py0,
              num("turning right (yaw - 0.3) swings the heading CLOCKWISE: its tip %+.0f px right of up", tx - px0));
        // THE SKY AGREES (2026-12-10): it named +x west, so the sun rose on
        // the LEFT of a player facing north and on the map's west side. The
        // morning sun must be on the view's right facing -z, and so on the
        // map's right; the evening's on the left.
        {
            float sun6[3], moon6[3], sun18[3], moon18[3];
            engine::Sky::light_dirs(6.0f, sun6, moon6);
            engine::Sky::light_dirs(18.0f, sun18, moon18);
            const float r6 = sun6[0] * right[0] + sun6[2] * right[2];
            const float r18 = sun18[0] * right[0] + sun18[2] * right[2];
            float sx6, sy6, sx18, sy18;
            mp::world_to_screen(v, g_spawn.x + sun6[0] * 1000.0f, g_spawn.z + sun6[2] * 1000.0f, sx6, sy6);
            mp::world_to_screen(v, g_spawn.x + sun18[0] * 1000.0f, g_spawn.z + sun18[2] * 1000.0f, sx18, sy18);
            check(r6 > 0.5f && r18 < -0.5f && sx6 > px0 + 100.0f && sx18 < px0 - 100.0f,
                  num("the sun rises on the RIGHT of a player facing north (%.2f) and sets on the left (%.2f); on the map, %+.0f px and %+.0f px",
                      r6, r18, sx6 - px0, sx18 - px0));
        }
        float worst = 0.0f;
        for (int k = 0; k < 64; ++k) {
            const float x = g_spawn.x + float((k * 37) % 400 - 200) * 7.0f, z = g_spawn.z + float((k * 53) % 400 - 200) * 7.0f;
            float px, py, bx, bz;
            mp::world_to_screen(v, x, z, px, py);
            mp::screen_to_world(v, px, py, bx, bz);
            worst = (std::max)(worst, (std::max)(std::fabs(bx - x), std::fabs(bz - z)));
        }
        check(worst < 0.01f, num("screen_to_world inverts world_to_screen: worst %.4f m over 64 points", worst));
    }

    // --- C. exploring ------------------------------------------------------
    // Through publish_character, which is the frame's own path; ADR-016 says
    // "through update_character's own path", and update_character publishes.
    std::fprintf(f, "\nC. exploring\n");
    float dirx = g_spawn.dirx, dirz = g_spawn.dirz;
    {
        const float l = std::sqrt(dirx * dirx + dirz * dirz);
        if (l > 1e-3f) { dirx /= l; dirz /= l; } else { dirx = 1.0f; dirz = 0.0f; }
    }
    const float perpx = -dirz, perpz = dirx;
    const float R = g_map_tuning.explore_radius_m;
    {
        const bool saved_reveal = g_map_reveal_cmdline;
        g_map_reveal_cmdline = false;
        ensure_explored();
        g_map_tuning.reveal_all = false;
        g_explored.clear();
        check(g_explored.seen_share(wg.params().radius) == 0.0, "a fresh character has seen nothing");
        g_walk = true;
        g_explore_have_last = false;
        for (int k = 0; k <= 200; ++k) {
            g_feet[0] = g_spawn.x + dirx * float(k);
            g_feet[2] = g_spawn.z + dirz * float(k);
            g_feet[1] = g_spawn.ground;
            publish_character();
        }
        auto at = [&](float along, float side) {
            return g_explored.at(g_spawn.x + dirx * along + perpx * side, g_spawn.z + dirz * along + perpz * side);
        };
        bool path = true;
        for (int k = 0; k <= 200; k += 10) path = path && at(float(k), 0.0f) >= 1.0f;
        check(path, "walking 200 m reveals every point of the path");
        // A texel's own width of slack each way: a reveal is graded over the
        // fade and read back at a texel, so the 6 m this used to be was a
        // texel at R 10 km (9.8 m) and less than one at 12 km (11.7 m) --
        // and failed on a v40 spawn whose path crossed the grid at the
        // wrong phase.
        const float texel = 2.0f * wg.params().radius / float(g_explored.size() > 0 ? g_explored.size() : 2048);
        const float in = R - 0.5f * g_map_tuning.explore_fade_m - texel;
        const float out = R + 0.5f * g_map_tuning.explore_fade_m + texel;
        check(at(100.0f, in) >= 1.0f && at(100.0f, -in) >= 1.0f,
              num("%.0f m either side of it is revealed: %.2f and %.2f", in, at(100.0f, in), at(100.0f, -in)));
        check(at(100.0f, out) == 0.0f && at(100.0f, -out) == 0.0f && at(200.0f + out, 0.0f) == 0.0f &&
                  at(-out, 0.0f) == 0.0f,
              num("%.0f m to the side, past the end and behind the start is not", out));
        const double share = g_explored.seen_share(wg.params().radius);
        std::fprintf(f, "      revealed: %.4f%% of the disc (a %.0f m band 200 m long is %.4f%%)\n", 100.0 * share,
                     2.0 * R, 100.0 * (2.0 * R * 200.0 + 3.14159 * R * R) / (3.14159 * wg.params().radius * wg.params().radius));
        // Flying is not anybody.
        g_walk = false;
        g_feet[0] = g_spawn.x - dirx * 1000.0f;
        g_feet[2] = g_spawn.z - dirz * 1000.0f;
        g_camera.x = g_feet[0];
        g_camera.z = g_feet[2];
        for (int k = 0; k < 10; ++k) publish_character();
        check(g_explored.at(g_feet[0], g_feet[2]) == 0.0f && g_explored.seen_share(wg.params().radius) == share,
              "flying 1 km away reveals nothing");
        // The save: beside the character, one file per world.
        const std::string cp = "build/map_test_save/tester.txt";
        const std::string dir = engine::map::explored_dir_for(cp);
        const uint32_t fid = wg.field_id();
        std::remove(engine::map::ExploredMask::file_for(dir, fid).c_str());
        std::remove(engine::map::ExploredMask::file_for(dir, fid ^ 0x5A5A5A5Au).c_str());
        std::string serr;
        const std::vector<uint8_t> before(g_explored.data(), g_explored.data() + size_t(kMapSize) * kMapSize);
        // Two statements: never read an out-parameter beside the call that
        // sets it (CLAUDE.md) -- the reason printed empty the first time.
        const bool saved = explored_save(cp, serr);
        check(saved, "the mask saves beside the character: " + dir + " " + serr);
        FILE* sz = std::fopen(engine::map::ExploredMask::file_for(dir, fid).c_str(), "rb");
        long bytes = 0;
        if (sz) { std::fseek(sz, 0, SEEK_END); bytes = std::ftell(sz); std::fclose(sz); }
        std::fprintf(f, "      the file is %ld bytes (the mask is %d KB raw)\n", bytes, kMapSize * kMapSize / 1024);
        g_explored.clear();
        explored_load(cp);
        const std::vector<uint8_t> after(g_explored.data(), g_explored.data() + size_t(kMapSize) * kMapSize);
        check(before == after, "and loads back to the byte");
        // Another world's mask: written under another field id, it is not
        // this world's, and loading this world leaves it on disk.
        {
            engine::map::ExploredMask other;
            other.init(kMapSize, g_explored.extent());
            other.fill();
            std::string oerr;
            const bool osaved = other.save(dir, fid ^ 0x5A5A5A5Au, oerr);
            check(osaved, "another world's mask saved beside it " + oerr);
            explored_load(cp);
            const std::vector<uint8_t> again(g_explored.data(), g_explored.data() + size_t(kMapSize) * kMapSize);
            check(again == before && engine::saves::file_exists(engine::map::ExploredMask::file_for(dir, fid ^ 0x5A5A5A5Au)),
                  "loading this world shows this world's, and the other world's file is kept");
            // A file named for this world that holds another is refused.
            std::rename(engine::map::ExploredMask::file_for(dir, fid).c_str(),
                        (dir + "/keep.bin").c_str());
            std::rename(engine::map::ExploredMask::file_for(dir, fid ^ 0x5A5A5A5Au).c_str(),
                        engine::map::ExploredMask::file_for(dir, fid).c_str());
            engine::map::ExploredMask probe;
            probe.init(kMapSize, g_explored.extent());
            std::string perr;
            const bool loaded = probe.load(dir, fid, perr);
            check(!loaded, "a file holding another world's mask is refused: " + perr);
            std::remove(engine::map::ExploredMask::file_for(dir, fid).c_str());
            std::rename((dir + "/keep.bin").c_str(), engine::map::ExploredMask::file_for(dir, fid).c_str());
        }
        g_map_reveal_cmdline = saved_reveal;
    }

    // --- D. marks (phase 4) ---------------------------------------------------
    std::fprintf(f, "\nD. marks: discovery, clues, pins, the death mark\n");
    uint32_t d_far_site = 0;   // D4's second clue's shrine (the pip check below no longer uses it: see there)
    if (!g_surv_ok || !g_progress_ok) {
        check(false, "the item table and progression.lua are up (D needs both)");
    } else {
        using MB = engine::player::Survival::MarkBy;
        const uint32_t fid = wg.field_id();
        auto marks_now = [&]() { return g_surv.marks(fid); };
        auto mark_of_site = [&](uint32_t site) -> const engine::player::Survival::MapMark* {
            static std::vector<engine::player::Survival::MapMark> keep;
            keep = marks_now();
            for (const engine::player::Survival::MapMark& m : keep)
                if (m.site == site) return &m;
            return nullptr;
        };
        auto stand_at = [&](float x, float z) {
            g_walk = true;
            g_feet[0] = x;
            g_feet[2] = z;
            g_feet[1] = wg.height(x, z);
            g_explore_have_last = false;
            publish_character();
        };
        // COPIED out of the list: D5 brings the shipping script back, and
        // init_progression builds the list again, so a pointer into the old one
        // read freed memory (D6 then stood wherever that said).
        const engine::progress::SiteInfo* found = nearest_site("satyr_shrine", g_spawn.x, g_spawn.z);
        const engine::progress::SiteInfo shrine_is = found ? *found : engine::progress::SiteInfo();
        const engine::progress::SiteInfo* shrine = found ? &shrine_is : nullptr;
        if (!shrine) {
            check(false, "this world has a satyr shrine");
        } else {
            new_game(14.0f);
            const float R = g_map_tuning.discover_m;
            // D1. DISCOVERY: within discover_m, once.
            stand_at(shrine->x + R + 10.0f, shrine->z);
            const bool at110 = g_surv.discovered(fid, shrine->id) || mark_of_site(shrine->id);
            stand_at(shrine->x + R - 10.0f, shrine->z);
            const engine::player::Survival::MapMark* pin = mark_of_site(shrine->id);
            check(!at110 && g_surv.discovered(fid, shrine->id) && pin && pin->kind == "shrine" && pin->by == MB::Player,
                  num("discovery: %.0f m from the shrine nothing, %.0f m in it is pinned with its icon, as the player's own",
                      R + 10.0f, R - 10.0f));
            // D2. A pin the player deletes stays gone.
            const bool removed = pin && g_surv.remove_player_mark(fid, pin->id);
            stand_at(shrine->x + 400.0f, shrine->z);
            stand_at(shrine->x + 5.0f, shrine->z);
            check(removed && !mark_of_site(shrine->id), "removed, it does not come back on a second approach");

            // D3. A CLUE: the shipping scrap, through Survival::give -- the
            // path a find, a craft or a Gift takes.
            const int scrap = g_items.find("shrine_map_scrap");
            new_game(14.0f);
            std::vector<float> seen_before;
            const std::vector<engine::progress::SiteInfo>& all = g_site_info;
            for (const engine::progress::SiteInfo& si : all) seen_before.push_back(g_explored.at(si.x, si.z));
            if (scrap < 0) {
                check(false, "items.json has the shrine_map_scrap clue");
            } else {
                g_surv.give(scrap, 1);
                std::vector<engine::player::Survival::MapMark> m1 = marks_now();
                const engine::player::Survival::MapMark* c1 = nullptr;
                for (const auto& m : m1) if (m.site) c1 = &m;
                check(c1 && c1->kind == "shrine" && c1->by == MB::Script,
                      "a clue item handed over marks a shrine, as the script's");
                const uint32_t s1 = c1 ? c1->site : 0u;
                check(c1 && !g_surv.remove_player_mark(fid, c1->id), "and the player cannot remove a script's mark");
                bool same_ground = true;
                for (size_t i = 0; i < all.size(); ++i)
                    same_ground = same_ground && g_explored.at(all[i].x, all[i].z) == seen_before[i];
                check(same_ground, "the reveal explores nothing: they know where, not the way");
                // D4. Seeded: the same clue in a fresh character is the same
                // site; a second one skips what is already marked.
                new_game(14.0f);
                g_surv.give(scrap, 1);
                uint32_t again = 0;
                for (const auto& m : marks_now()) if (m.site) again = m.site;
                g_surv.give(scrap, 1);
                std::vector<uint32_t> got;
                for (const auto& m : marks_now()) if (m.site) got.push_back(m.site);
                check(again == s1 && got.size() == 2 && got[0] != got[1],
                      num("seeded: the same clue gives the same shrine (%u) to a fresh character, and a second "
                          "clue another (%u)", double(again), got.size() == 2 ? double(got[1]) : 0.0));
                d_far_site = got.size() == 2 ? got[1] : s1;
            }
            // D5. sites.reveal itself, on a fixture script: eight clue names
            // spread over the candidates, and "nearest" is the nearest.
            {
                const std::string sp = "build/map_test_reveal.lua";
                write_text(sp,
                           "local P = {}\n"
                           "function P.on_item_received(item, count, player)\n"
                           "  for _, c in ipairs({'a','b','c','d','e','f','g','h'}) do\n"
                           "    local s = sites.reveal('satyr_shrine', {player = player, clue = c})\n"
                           "    world_state.set('rv.' .. c, s and s.id or -1)\n"
                           "  end\n"
                           "  local n = sites.reveal('satyr_shrine', {player = player, pick = 'nearest'})\n"
                           "  world_state.set('rv.nearest', n and n.id or -1)\n"
                           "  world_state.set('rv.none', sites.reveal('no_such_kind') == nil)\n"
                           "end\n"
                           "return P\n");
                std::string e;
                new_game(14.0f);
                g_walk = true;
                g_feet[0] = g_spawn.x; g_feet[2] = g_spawn.z;
                const bool up = g_progress.init(sp, &g_site_meanings, &g_site_info, &g_world_state, progression_verbs(), e);
                g_surv.give(g_items.find("wood"), 1);
                std::set<double> distinct;
                for (const char* c : {"a", "b", "c", "d", "e", "f", "g", "h"}) {
                    const engine::progress::WorldState::Value* v = g_world_state.get(std::string("rv.") + c);
                    if (v) distinct.insert(v->num);
                }
                const engine::progress::WorldState::Value* nv = g_world_state.get("rv.nearest");
                const engine::progress::WorldState::Value* none = g_world_state.get("rv.none");
                const engine::progress::SiteInfo* ns = nearest_site("satyr_shrine", g_spawn.x, g_spawn.z);
                check(up && distinct.size() >= 2 && !distinct.count(-1.0),
                      num("eight clue names spread over %.0f different shrines", double(distinct.size())) + e);
                check(nv && ns && uint32_t(nv->num) == ns->id, "\"nearest\" is the nearest shrine to the player");
                check(none && none->b, "a kind with no sites reveals nil");
                init_progression();   // the shipping script back
            }
            // D6. The save: marks with their kinds and owners, and what has
            // been discovered, beside the character.
            {
                new_game(14.0f);
                stand_at(shrine->x + 5.0f, shrine->z);           // a pin, the player's
                if (scrap >= 0) g_surv.give(scrap, 1);           // a mark, the script's
                const std::vector<engine::player::Survival::MapMark> before = marks_now();
                const std::string cp = "build/map_test_save/marks.txt";
                std::string e;
                const bool saved = save_character(cp, e);
                new_game(14.0f);
                const bool loaded = load_character(cp, e);
                const std::vector<engine::player::Survival::MapMark> after = marks_now();
                bool same = before.size() == after.size() && before.size() >= 2;
                for (size_t i = 0; same && i < before.size(); ++i)
                    same = before[i].id == after[i].id && before[i].kind == after[i].kind &&
                           before[i].by == after[i].by && before[i].site == after[i].site &&
                           before[i].label == after[i].label;
                check(saved && loaded && same && g_surv.discovered(fid, shrine->id),
                      num("%.0f marks and the discovery come back through a save, kind, owner and site ", double(before.size())) + e);
            }
            // D7. Where they fell: the engine's mark, one a world.
            {
                g_walk = true;
                // The survival rules only run in play (g_surv_run): the
                // death below goes through the frame's own path.
                const bool was_run = g_surv_run;
                g_surv_run = true;
                for (int k = 0; k < 2; ++k) {
                    // 180 m and 360 m out: far enough that the full map's
                    // still shows the icon clear of the player's arrow, which
                    // is drawn OVER marks and would hide one beside it.
                    g_feet[0] = g_spawn.x + 180.0f * float(k + 1);
                    g_feet[2] = g_spawn.z;
                    g_physics.place_character(g_feet[0], wg.height(g_feet[0], g_feet[2]) + 0.2f, g_feet[2]);
                    g_surv.damage(10000.0f);
                    survival_frame(1.0f / 60.0f, false, false);
                }
                g_surv_run = was_run;
                int deaths = 0;
                float dx = 0.0f;
                for (const auto& m : marks_now())
                    if (m.kind == "death") { ++deaths; dx = m.pos[0] - g_spawn.x; }
                check(deaths == 1 && std::fabs(dx - 360.0f) < 1.0f,
                      num("dying twice leaves ONE death mark, at the second place (%.0f m out)", dx));
            }
            g_walk = false;
        }
    }

    // --- E. the still -----------------------------------------------------
    std::fprintf(f, "\nE. the still\n");
    {
        g_walk = false;
        g_camera.x = g_spawn.x;
        g_camera.z = g_spawn.z;
        g_camera.y = g_spawn.ground + 40.0f;
        g_camera.yaw = 1.5707963f;   // facing +x: the arrow must point RIGHT (B says why)
        g_camera.pitch = -0.4f;
        g_display.forced = true;
        setup_ui(hwnd);
        const bool painted = wait_map_paint();
        check(painted, "the window's own paint finished " + g_map_job.error);
        check(g_ui.ready(), "the UI came up (build/ui_log.txt)");
        if (g_ui.ready() && painted) {
            g_ui.run("map.open()");
            for (int k = 0; k < 4; ++k) g_ui.update(0.25f);
            const engine::ui::MapInfo info = g_host.map_info();
            check(info.ready && g_map_draw.shown(), "map.open() shows the map");
            g_renderer.set_capture_overlay(true);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            // C's still: what section C revealed, from the spawn, the rest fog.
            {
                const bool ok = g_renderer.capture(v, "build/map_explored.bmp", err);
                int W = 0, H = 0;
                std::vector<uint8_t> px;
                if (ok && read_bmp24("build/map_explored.bmp", W, H, px)) {
                    const mp::MapView mv = g_map_draw.resolved();
                    auto is_fog = [&](float wx, float wz) {
                        float sx, sy;
                        mp::world_to_screen(mv, wx, wz, sx, sy);
                        const int x = std::clamp(int(sx), 0, W - 1), y = std::clamp(int(sy), 0, H - 1);
                        const uint8_t* c = &px[(size_t(y) * W + x) * 3];
                        bool fog = true;
                        for (int q = 0; q < 3; ++q)
                            fog = fog && std::fabs(float(c[q]) - g_map_tuning.fog[q] * 255.0f) < 3.0f;
                        return fog;
                    };
                    int path_fog = 0, far_fog = 0;
                    for (int k = 20; k <= 200; k += 20)
                        if (is_fog(g_spawn.x + dirx * float(k) + perpx * 30.0f, g_spawn.z + dirz * float(k) + perpz * 30.0f)) ++path_fog;
                    for (int k = 0; k < 10; ++k)
                        if (is_fog(g_spawn.x + perpx * (300.0f + 60.0f * k), g_spawn.z + perpz * (300.0f + 60.0f * k))) ++far_fog;
                    check(path_fog == 0 && far_fog == 10,
                          num("build/map_explored.bmp: the walked band is drawn (%.0f of 10 points fogged), 300-840 m off it is fog (%.0f of 10)",
                              path_fog, far_fog));
                } else {
                    check(false, "build/map_explored.bmp " + err);
                }
            }
            // The rest of E sees the whole map.
            g_explored.fill();
            const double t0 = engine::startup_now_ms();
            const bool ok = g_renderer.capture(v, "build/map_full.bmp", err);
            check(ok, num("build/map_full.bmp (%.0f ms) ", engine::startup_now_ms() - t0) + err);
            int W = 0, H = 0;
            std::vector<uint8_t> px;
            if (ok && read_bmp24("build/map_full.bmp", W, H, px)) {
                const mp::MapView mv = g_map_draw.resolved();
                // Compare the still to the paint, through the arithmetic and
                // through its mirror image. Away from the chrome and the arrow.
                double good = 0.0, bad = 0.0;
                int n = 0;
                for (int gy = 0; gy < 24; ++gy)
                    for (int gx = 0; gx < 32; ++gx) {
                        const float sx = float(W) * (0.12f + 0.76f * (gx + 0.5f) / 32.0f);
                        const float sy = float(H) * (0.18f + 0.66f * (gy + 0.5f) / 24.0f);
                        if (std::fabs(sx - W * 0.5f) < 40.0f && std::fabs(sy - H * 0.5f) < 40.0f) continue;
                        float wx, wz;
                        mp::screen_to_world(mv, sx, sy, wx, wz);
                        const float mx = 2.0f * mv.cx - wx;   // the mirror: east and west swapped
                        const uint8_t* s0 = &px[(size_t(int(sy)) * W + int(sx)) * 3];
                        const uint8_t* t = texel(wx, wz);
                        const uint8_t* m = texel(mx, wz);
                        for (int q = 0; q < 3; ++q) {
                            good += std::fabs(double(s0[q]) - double(t[q]));
                            bad += std::fabs(double(s0[q]) - double(m[q]));
                        }
                        ++n;
                    }
                good /= (std::max)(1, n * 3);
                bad /= (std::max)(1, n * 3);
                check(n > 500 && good < 12.0 && bad > 2.0 * good,
                      num("the still IS the paint, north-up: %.1f levels off it against %.1f off its mirror image, %.0f points",
                          good, bad, n));
                // The arrow, facing west: its yellow reaches further LEFT of the
                // player's pixel than right.
                float ax, ay;
                mp::world_to_screen(mv, info.x, info.z, ax, ay);
                // Measured from PIXEL CENTRES (x + 0.5): truncating the
                // arrow's centre to a whole pixel biased one side by a pixel,
                // which the first margin happened to absorb one way round
                // and not the other. Tip 11 px out, base 7 px back.
                float left = 0.0f, right = 0.0f;
                int yellow = 0, ahead = 0, behind = 0;   // more than 3 px either side
                for (int y = int(ay) - 20; y <= int(ay) + 20; ++y)
                    for (int x = int(ax) - 20; x <= int(ax) + 20; ++x) {
                        if (x < 0 || y < 0 || x >= W || y >= H) continue;
                        const uint8_t* c = &px[(size_t(y) * W + x) * 3];
                        if (c[0] > 220 && c[1] > 180 && c[2] < 130) {
                            ++yellow;
                            left = (std::max)(left, ax - (float(x) + 0.5f));
                            right = (std::max)(right, (float(x) + 0.5f) - ax);
                            if ((float(x) + 0.5f) - ax > 3.0f) ++ahead;
                            if (ax - (float(x) + 0.5f) > 3.0f) ++behind;
                        }
                    }
                // A triangle's tip is narrow and its base wide: pointing
                // right, it reaches further right AND holds about twice as
                // many pixels on its left (its base) as on its right.
                check(yellow > 40 && right > left + 1.0f && behind > ahead + ahead / 3,
                      num("the DRAWN arrow points RIGHT for a camera facing +x: reaches %.1f px right, %.1f left; %.0f px behind its centre, %.0f ahead",
                          right, left, behind, ahead));
                std::fprintf(f, "      view: centre (%.0f, %.0f), %.2f m a pixel, %d x %d\n", mv.cx, mv.cz, mv.mpp, W, H);
                // AN ICON ON THE FULL MAP (phase 4): the death mark D left,
                // at its own place through the same arithmetic, in its own
                // colours (map.json's death icon is a light cross on dark).
                {
                    int found = 0, on = 0;
                    for (const engine::player::Survival::MapMark& m : g_surv.marks(wg.field_id())) {
                        if (m.kind != "death") continue;
                        float sx, sy;
                        mp::world_to_screen(mv, m.pos[0], m.pos[2], sx, sy);
                        if (sx < 0 || sy < 0 || sx >= W || sy >= H) continue;
                        ++on;
                        int light = 0, dark = 0;
                        for (int y = int(sy) - 12; y <= int(sy) + 12; ++y)
                            for (int x = int(sx) - 12; x <= int(sx) + 12; ++x) {
                                if (x < 0 || y < 0 || x >= W || y >= H) continue;
                                const uint8_t* c = &px[(size_t(y) * W + x) * 3];
                                if (c[0] > 215 && c[1] > 215 && c[2] > 215) ++light;
                                if (c[0] < 30 && c[1] < 34 && c[2] < 40) ++dark;
                            }
                        if (light > 8 && dark > 20) ++found;
                    }
                    check(on > 0 && found == on, num("the death mark's icon is drawn where it is (%.0f of %.0f on screen)",
                                                     double(found), double(on)));
                }
            } else if (ok) {
                check(false, "read build/map_full.bmp back");
            }
            // The minimap (phase 3): the full map closed and nothing over the
            // play view, so the HUD's corner shows it. The same comparison,
            // over its own rect.
            g_ui.run("map.close()");
            for (int k = 0; k < 4; ++k) g_ui.update(0.25f);
            check(g_map_draw.mini_shown() && !g_map_draw.shown(),
                  "with the map closed the minimap is shown, and the full map is not");
            {
                // The biome's name: every row has one, the start reads as the
                // calmest, and a walk out to the forest changes it once (the
                // hysteresis), never back and forth.
                const std::vector<std::string> titles =
                    mp::load_biome_titles(wg.table(), "worldgen/data/archetypes.json");
                bool titled = titles.size() == wg.table().size();
                for (size_t q = 0; q < titles.size(); ++q) titled = titled && titles[q] != wg.table().biomes[q].name;
                check(titled, "every biome has a title of its own");
                const worldgen::SpawnPoint& sp = wg.world().spawn;
                const std::string here = g_host.map_info().biome;
                check(sp.biome >= 0 && here == titles[size_t(sp.biome)], "the minimap names the start's biome: " + here);
                int changes = -1;
                float reached = 0.0f;
                for (int k = 0; k < 64 && changes < 0; ++k) {
                    const float ang = float(k) * 0.0981748f, ux = std::cos(ang), uz = std::sin(ang);
                    float to = 0.0f;
                    for (float t = 20.0f; t <= 720.0f && to == 0.0f; t += 10.0f) {
                        const float px = sp.x + ux * t, pz = sp.z + uz * t;
                        if (wg.height(px, pz) < wg.params().sea_level) break;
                        if (biome_weight_at(px, pz, sp.biome + 1) > 0.8f) to = t;
                    }
                    if (to == 0.0f) continue;
                    BiomeNamer walk;
                    std::string last = walk.at(sp.x, sp.z);
                    changes = 0;
                    for (float t = 0.0f; t <= to; t += 0.6f) {
                        const std::string s = walk.at(sp.x + ux * t, sp.z + uz * t);
                        if (s != last) ++changes;
                        last = s;
                    }
                    reached = last == titles[size_t(sp.biome + 1)] ? to : -1.0f;
                }
                check(changes >= 1 && changes <= 2 && reached > 0.0f,
                      num("a walk of %.0f m to the forest renames it (%.0f change)", reached, double(changes)));
            }
            {
                const mp::MapView mm = g_map_draw.mini();
                const bool ok = g_renderer.capture(v, "build/map_mini.bmp", err);
                int W = 0, H = 0;
                std::vector<uint8_t> px;
                if (ok && read_bmp24("build/map_mini.bmp", W, H, px)) {
                    double good = 0.0, bad = 0.0;
                    int n = 0;
                    for (int gy = 0; gy < 16; ++gy)
                        for (int gx = 0; gx < 16; ++gx) {
                            const float sx = mm.x + mm.w * (0.06f + 0.88f * (gx + 0.5f) / 16.0f);
                            const float sy = mm.y + mm.h * (0.06f + 0.88f * (gy + 0.5f) / 16.0f);
                            if (std::fabs(sx - (mm.x + 0.5f * mm.w)) < 14.0f && std::fabs(sy - (mm.y + 0.5f * mm.h)) < 14.0f)
                                continue;   // the arrow
                            float wx, wz;
                            mp::screen_to_world(mm, sx, sy, wx, wz);
                            const uint8_t* s0 = &px[(size_t(int(sy)) * W + int(sx)) * 3];
                            const uint8_t* t = texel(wx, wz);
                            const uint8_t* m = texel(2.0f * mm.cx - wx, wz);
                            for (int q = 0; q < 3; ++q) {
                                good += std::fabs(double(s0[q]) - double(t[q]));
                                bad += std::fabs(double(s0[q]) - double(m[q]));
                            }
                            ++n;
                        }
                    good /= (std::max)(1, n * 3);
                    bad /= (std::max)(1, n * 3);
                    check(n > 200 && good < 12.0 && bad > 2.0 * good,
                          num("build/map_mini.bmp: the minimap IS the paint, north-up: %.1f levels off against %.1f off its mirror, %.0f points",
                              good, bad, n));
                    std::fprintf(f, "      minimap: %.0f x %.0f px at (%.0f, %.0f), %.0f m across, centre (%.0f, %.0f)\n",
                                 mm.w, mm.h, mm.x, mm.y, mm.w * mm.mpp, mm.cx, mm.cz);
                    // THE EDGE PIP (phase 4): a shrine well outside the frame is
                    // a pip on its edge, on the line from the middle to it --
                    // map.lua's clamp, worked out again here.
                    // A site the character has MARKED NOW and that is off the
                    // frame. It was D's second clue's shrine, which by this
                    // point is no longer marked -- the save round trip and
                    // the death marks replaced the list -- and the check
                    // passed only while the world's seeded pick happened to
                    // land on a shrine that still was (v32 moved it).
                    const engine::progress::SiteInfo* pipsite = nullptr;
                    for (const engine::player::Survival::MapMark& m : g_surv.marks(wg.field_id())) {
                        if (!m.site || pipsite) continue;
                        float qx, qy;
                        mp::world_to_screen(mm, m.pos[0], m.pos[2], qx, qy);
                        if (qx >= mm.x && qx <= mm.x + mm.w && qy >= mm.y && qy <= mm.y + mm.h) continue;
                        for (const engine::progress::SiteInfo& si : g_site_info)
                            if (si.id == m.site) pipsite = &si;
                    }
                    (void)d_far_site;
                    if (pipsite) {
                        float sx, sy;
                        mp::world_to_screen(mm, pipsite->x, pipsite->z, sx, sy);
                        const float cx = mm.x + 0.5f * mm.w, cy = mm.y + 0.5f * mm.h;
                        const float dx = sx - cx, dy = sy - cy, pad = 8.0f;
                        const float k = (std::min)((0.5f * mm.w - pad) / (std::max)(std::fabs(dx), 1e-3f),
                                                   (0.5f * mm.h - pad) / (std::max)(std::fabs(dy), 1e-3f));
                        const float ex = cx + dx * k, ey = cy + dy * k;
                        int cream = 0;
                        for (int y = int(ey) - 12; y <= int(ey) + 12; ++y)
                            for (int x = int(ex) - 12; x <= int(ex) + 12; ++x) {
                                if (x < 0 || y < 0 || x >= W || y >= H) continue;
                                const uint8_t* c = &px[(size_t(y) * W + x) * 3];
                                if (c[0] > 200 && c[1] > 190 && c[2] > 160 && c[2] < 225) ++cream;
                            }
                        check(cream > 6, num("a shrine %.0f m off is a PIP on the minimap's edge, toward it at (%.0f, %.0f): %.0f px of it",
                                             std::hypot(pipsite->x - mm.cx, pipsite->z - mm.cz), ex, ey, double(cream)));
                    } else {
                        check(false, "D left a shrine marked for the minimap to point at");
                    }
                } else {
                    check(false, "build/map_mini.bmp " + err);
                }
            }
            g_ui.run("map.mini_zoom(1)");
            for (int k = 0; k < 2; ++k) g_ui.update(0.25f);
            const float span_in = g_map_draw.mini().w * g_map_draw.mini().mpp;
            g_ui.run("map.mini_zoom(-1) map.mini_zoom(-1)");
            for (int k = 0; k < 2; ++k) g_ui.update(0.25f);
            const float span_out = g_map_draw.mini().w * g_map_draw.mini().mpp;
            check(span_in < span_out, num("numpad + and - step its span: %.0f m in, %.0f m out", span_in, span_out));
            g_ui.run("inventory.open()");
            for (int k = 0; k < 2; ++k) g_ui.update(0.25f);
            check(!g_map_draw.mini_shown(), "the inventory hides it");
            g_ui.run("inventory.close()");

            // --- F. the marker editor and the ping, by the window's own messages --
            std::fprintf(f, "\nF. the marker editor and the ping (real mouse and keyboard messages)\n");
            {
                using Mark = engine::player::Survival::MapMark;
                const uint32_t fid = wg.field_id();
                RECT cr;
                GetClientRect(hwnd, &cr);
                const float kx = float(cr.right - cr.left) / float((std::max)(1u, g_renderer.width()));
                const float ky = float(cr.bottom - cr.top) / float((std::max)(1u, g_renderer.height()));
                auto tick = [&](float s) { for (int k = 0; k < 2; ++k) g_ui.update(0.5f * s); };
                auto press = [&](UINT down, UINT up, float sx, float sy) {
                    const LPARAM at = MAKELPARAM(WORD(int(sx * kx + 0.5f)), WORD(int(sy * ky + 0.5f)));
                    g_ui.on_message(hwnd, WM_MOUSEMOVE, 0, at, false);
                    g_ui.on_message(hwnd, down, 0, at, false);
                    g_ui.on_message(hwnd, up, 0, at, false);
                    tick(0.02f);
                };
                auto key = [&](WPARAM vk, wchar_t c) {
                    const bool took = g_ui.on_message(hwnd, WM_KEYDOWN, vk, 0, false);
                    if (c) g_ui.on_message(hwnd, WM_CHAR, c, 0, false);
                    g_ui.on_message(hwnd, WM_KEYUP, vk, 0, false);
                    tick(0.02f);
                    return took;
                };
                auto type = [&](const char* t) {
                    bool all = true;
                    for (; *t; ++t) all = key(WPARAM(std::toupper(*t)), wchar_t(*t)) && all;
                    return all;
                };
                auto newest = [&]() { const std::vector<Mark> m = g_surv.marks(fid); return m.empty() ? Mark() : m.back(); };
                auto count = [&]() { return g_surv.marks(fid).size(); };
                g_ui.run("map.open()");
                tick(0.1f);
                const float W = float(g_renderer.width()), H = float(g_renderer.height());
                const size_t n0 = count();
                const float px = 0.3f * W, py = 0.6f * H;
                press(WM_RBUTTONDOWN, WM_RBUTTONUP, px, py);
                check(count() == n0 + 1 && newest().kind == "pin" && g_ui.typing(),
                      "right click puts a marker down and its name field has the keyboard");
                // M, J and 1 are the map's, the journal's and the hotbar's keys.
                // Every OTHER mark's element is tagged first, to see that naming
                // this one leaves them alone (rebuilt, they flickered).
                const std::string others = "local n = 0 for _, m in ipairs(engine.map_marks()) do if m.id ~= " +
                                           std::to_string(newest().id) +
                                           " then for _, d in ipairs(rmlui.contexts['main'].documents) do "
                                           "local e = d:GetElementById('mk' .. m.id) if e then n = n + 1 ";
                const bool tagged = g_ui.run(others + "e:SetAttribute('probe', '1') end end end end assert(n > 0)");
                const bool took = type("Satyr jam 1");
                check(took && newest().label == "Satyr jam 1" && g_map_draw.shown() && g_ui.typing(),
                      "typed: \"" + newest().label + "\", and M, J and 1 did nothing else");
                g_ui.run("for _, d in ipairs(rmlui.contexts['main'].documents) do local e = d:GetElementById('edit-icons') "
                         "if e then e.child_nodes[5]:Click() end end");
                tick(0.02f);
                check(newest().kind == "cave" && g_ui.typing(), "the fifth icon clicked: " + newest().kind);
                check(tagged && g_ui.run(others + "assert(e:GetAttribute('probe') == '1') end end end end assert(n > 0)"),
                      "and no other marker's element was rebuilt meanwhile");
                check(g_renderer.capture(v, "build/map_edit.bmp", err), "build/map_edit.bmp " + err);
                key(VK_RETURN, L'\r');
                const Mark cave = newest();
                check(!g_ui.typing() && g_map_draw.shown() && cave.label == "Satyr jam 1" && cave.kind == "cave",
                      "Enter keeps it and closes the box");
                float mx, my;
                mp::world_to_screen(g_map_draw.resolved(), cave.pos[0], cave.pos[2], mx, my);
                press(WM_RBUTTONDOWN, WM_RBUTTONUP, mx, my);
                type("zz");
                const std::string during = newest().label;
                key(VK_ESCAPE, 0);
                check(count() == n0 + 1 && during == "zz" && newest().label == "Satyr jam 1" && g_map_draw.shown(),
                      "right click on it edits it (\"" + during + "\"), and Escape puts the name back with the map still open");
                press(WM_RBUTTONDOWN, WM_RBUTTONUP, 0.7f * W, 0.6f * H);
                const size_t with = count();
                key(VK_ESCAPE, 0);
                check(with == n0 + 2 && count() == n0 + 1, "Escape on a new marker leaves none");
                // Only their own, only kinds on offer.
                const float at[3] = {0.0f, 0.0f, 0.0f};
                const uint32_t script = g_surv.add_mark(fid, at, "a reveal", "shrine");
                check(!g_host.map_edit(script, "mine", "pin") && !g_host.map_edit(cave.id, "x", "no_such_icon"),
                      "a script's mark and an unknown icon are refused");
                // The save: a full field of two-byte letters, and an unnamed one.
                std::string wide;
                for (int k = 0; k < 40; ++k) wide += "\xC3\xA9";
                const uint32_t bare = g_host.map_pin(10.0f, 10.0f);
                g_host.map_edit(cave.id, wide, "boat");
                std::string e;
                const bool io = save_character("build/map_test_save/marks.txt", e) &&
                                load_character("build/map_test_save/marks.txt", e);
                bool back = false, none = false;
                for (const engine::ui::MapMarkView& m : g_host.map_marks()) {
                    back = back || (m.id == cave.id && m.label == wide && m.kind == "boat");
                    none = none || (m.id == bare && m.label.empty() && m.kind == "pin");
                }
                check(io && back && none, "40 accented letters, the icon and an unnamed marker come back through a save " + e);
                g_host.map_edit(cave.id, "Satyr jam 1", "cave");
                tick(0.02f);
                press(WM_RBUTTONDOWN, WM_RBUTTONUP, mx, my);
                g_ui.run("map.edit_delete()");
                bool gone = true;
                for (const Mark& m : g_surv.marks(fid)) gone = gone && m.id != cave.id;
                check(gone && !g_ui.typing(), "Delete takes it off the map");

                // THE PING. East of the camera, which faces east: ahead.
                float cx0, cy0;
                mp::world_to_screen(g_map_draw.resolved(), g_camera.x + 120.0f, g_camera.z, cx0, cy0);
                press(WM_MBUTTONDOWN, WM_MBUTTONUP, cx0, cy0);
                for (int k = 0; k < 40; ++k) g_ui.update(0.5f);   // 20 s spent reading the map
                g_ui.run("map.close()");
                g_ui.update(0.1f);
                g_ui.update(0.1f);
                const float yaw0 = g_camera.yaw;
                auto cyan = [&](const char* path, float fx, float fy, float r) {
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    int w = 0, h = 0, hits = 0;
                    std::vector<uint8_t> px2;
                    if (!g_renderer.capture(v, path, err) || !read_bmp24(path, w, h, px2)) return -1;
                    for (int y = (std::max)(0, int(fy - r)); y < (std::min)(h, int(fy + r)); ++y)
                        for (int x = (std::max)(0, int(fx - r)); x < (std::min)(w, int(fx + r)); ++x) {
                            const uint8_t* c = &px2[(size_t(y) * w + x) * 3];
                            hits += c[0] < 130 && c[1] > 200 && c[2] > 220;
                        }
                    return hits;
                };
                const engine::ui::ViewPoint ahead = g_host.view_point(g_camera.x + 120.0f, g_camera.z);
                const int c1 = cyan("build/map_ping.bmp", ahead.sx * W, ahead.sy * H, 0.03f * H);
                check(ahead.on && std::fabs(ahead.sx - 0.5f) < 0.02f && c1 > 40,
                      num("20 s on the map spent none of its time; ahead at (%.2f, %.2f), %.0f m, %.0f px of it",
                          ahead.sx, ahead.sy, ahead.dist, double(c1)));
                const mp::MapView mm = g_map_draw.mini();
                float qx, qy;
                mp::world_to_screen(mm, g_camera.x + 120.0f, g_camera.z, qx, qy);
                const int c2 = cyan("build/map_ping.bmp", qx, qy, 12.0f);
                check(c2 > 10, num("and on the minimap at (%.0f, %.0f): %.0f px", qx, qy, double(c2)));
                // Turned to the LEFT (+yaw, CLAUDE.md), it is off to the right.
                g_camera.yaw = yaw0 + 1.5707963f;
                tick(0.02f);
                const engine::ui::ViewPoint side = g_host.view_point(g_camera.x + 120.0f, g_camera.z);
                // On ping.lua's ellipse (0.44 of the view), toward the place.
                const float ek = 0.44f / std::hypot(side.sx - 0.5f, side.sy - 0.5f);
                const int c3 = cyan("build/map_ping_edge.bmp", (0.5f + (side.sx - 0.5f) * ek) * W,
                                    (0.5f + (side.sy - 0.5f) * ek) * H, 0.03f * H);
                check(!side.on && side.sx > 1.0f && c3 > 20,
                      num("turned a quarter left it is an arrow at the right edge: %.0f px (sx %.1f)", double(c3), side.sx));
                g_camera.yaw = yaw0 + 3.0f;
                const engine::ui::ViewPoint behind = g_host.view_point(g_camera.x + 120.0f, g_camera.z);
                check(!behind.on && (behind.sx < 0.0f || behind.sx > 1.0f), num("behind, it points to a side (sx %.1f)", behind.sx));
                g_camera.yaw = yaw0;
                for (int k = 0; k < 32; ++k) g_ui.update(0.5f);
                const int c4 = cyan("build/map_ping_gone.bmp", ahead.sx * W, ahead.sy * H, 0.03f * H);
                check(c4 >= 0 && c4 < c1 / 10, num("and it goes after its %.0f s in view (%.0f px left)", g_map_tuning.ping_s, double(c4)));
            }

            // --- F2. friends, and what they point out -------------------------------------
            std::fprintf(f, "\nF2. friends on the map\n");
            {
                static engine::player::Player pals[2];
                const char* const names[2] = {"Theseus", "Ariadne"};
                for (int i = 0; i < 2; ++i) {
                    pals[i].id = 2 + i;
                    pals[i].name = names[i];
                    pals[i].on_foot = true;
                    pals[i].yaw = i ? 0.0f : 1.5707963f;                     // east, and south
                    pals[i].feet[0] = g_camera.x + (i ? 700.0f : 60.0f);
                    pals[i].feet[1] = g_spawn.ground;
                    pals[i].feet[2] = g_camera.z + (i ? 100.0f : 40.0f);
                    join_world(pals[i]);
                }
                auto tick = [&] { people_frame(0.05f); for (int k = 0; k < 3; ++k) g_ui.update(0.05f); };
                for (int i = 0; i < 2; ++i) g_looks.set(pals[i].id, person_state(pals[i]), 0.0);
                tick();
                auto amber = [&](const std::vector<uint8_t>& px2, int w, int h, float fx, float fy, float r) {
                    int hits = 0;
                    for (int y = (std::max)(0, int(fy - r)); y < (std::min)(h, int(fy + r)); ++y)
                        for (int x = (std::max)(0, int(fx - r)); x < (std::min)(w, int(fx + r)); ++x) {
                            const uint8_t* c = &px2[(size_t(y) * w + x) * 3];
                            hits += c[0] > 225 && c[1] > 135 && c[1] < 200 && c[2] < 120;
                        }
                    return hits;
                };
                auto shot = [&](const char* path, std::vector<uint8_t>& px2, int& w, int& h) {
                    fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                    return g_renderer.capture(v, path, err) && read_bmp24(path, w, h, px2);
                };
                std::vector<uint8_t> px2;
                int w = 0, h = 0;
                g_ui.run("map.open()");
                tick();
                float ax, ay, bx, by;
                check(shot("build/map_friends.bmp", px2, w, h), "build/map_friends.bmp " + err);
                mp::world_to_screen(g_map_draw.resolved(), pals[0].feet[0], pals[0].feet[2], ax, ay);
                mp::world_to_screen(g_map_draw.resolved(), pals[1].feet[0], pals[1].feet[2], bx, by);
                const int a1 = amber(px2, w, h, ax, ay, 14.0f), b1 = amber(px2, w, h, bx, by, 14.0f);
                check(a1 > 15 && b1 > 15 && g_ui.run("local d = 0 for _, k in ipairs(rmlui.contexts['main'].documents) do local e = k:GetElementById('mknfriend2') if e and e.inner_rml:find('Theseus') then d = 1 end end assert(d == 1)"),
                      num("both are on it where they are, named: %.0f and %.0f px", double(a1), double(b1)));
                g_ui.run("map.close()");
                tick();
                check(shot("build/map_friends_mini.bmp", px2, w, h), "build/map_friends_mini.bmp " + err);
                const mp::MapView mm = g_map_draw.mini();
                mp::world_to_screen(mm, pals[0].feet[0], pals[0].feet[2], ax, ay);
                const int a2 = amber(px2, w, h, ax, ay, 9.0f), b2 = amber(px2, w, h, mm.x + mm.w - 8.0f, mm.y + 0.5f * mm.h + 100.0f / 700.0f * 0.5f * mm.w, 9.0f);
                check(a2 > 8 && b2 > 8, num("on the minimap one at %.0f px, and one past its edge as a dot on it (%.0f)", double(a2), double(b2)));
                // Would rather not be seen.
                pals[1].hidden = true;
                tick();
                check(g_host.friends().size() == 1 && g_host.friends()[0].name == "Theseus", "Ariadne turns it off, and is on nobody's");
                pals[1].hidden = false;
                // ... and this player's own, from the map's bar.
                g_ui.run("map.open()");
                tick();
                const float shown0 = person_state(g_me).hidden ? 1.0f : 0.0f;
                g_ui.run("engine.set('on_map', 0)");
                const bool hid = person_state(g_me).hidden;
                g_ui.run("engine.set('on_map', 1)");
                check(shown0 == 0.0f && hid && !person_state(g_me).hidden, "and this player's own goes out with how they look");
                g_ui.run("map.close()");
                // THEIR PINGS, one each, with whose it is.
                g_ui.run("ping.clear()");
                const float p1[3] = {g_camera.x + 90.0f, 0.0f, g_camera.z}, p2[3] = {g_camera.x + 90.0f, 0.0f, g_camera.z + 25.0f}, p3[3] = {g_camera.x + 90.0f, 0.0f, g_camera.z - 25.0f};
                ping_seen(2, p1);
                ping_seen(2, p2);
                ping_seen(3, p3);
                tick();
                check(g_ui.run("local a = ping.all() assert(#a == 2 and a[1].name == 'Theseus' and a[2].name == 'Ariadne' and ping.at() == nil)"), "a second ping of Theseus's takes the place of his first; Ariadne's is her own");
                check(shot("build/map_friends_ping.bmp", px2, w, h), "build/map_friends_ping.bmp " + err);
                auto blue = [&](float fx, float fy, float r) {
                    int hits = 0;
                    for (int y = (std::max)(0, int(fy - r)); y < (std::min)(h, int(fy + r)); ++y)
                        for (int x = (std::max)(0, int(fx - r)); x < (std::min)(w, int(fx + r)); ++x) { const uint8_t* c = &px2[(size_t(y) * w + x) * 3]; hits += c[0] < 130 && c[1] > 200 && c[2] > 220; }
                    return hits;
                };
                const engine::ui::ViewPoint s2 = g_host.view_point(p2[0], p2[2]), s3 = g_host.view_point(p3[0], p3[2]);
                const int n2 = blue(s2.sx * W, s2.sy * H, 0.03f * H), n3 = blue(s3.sx * W, s3.sy * H, 0.03f * H);
                check(n2 > 40 && n3 > 40, num("both stand in the play view: %.0f and %.0f px", double(n2), double(n3)));
                for (int k = 0; k < 40; ++k) g_ui.update(0.5f);
                check(g_ui.run("assert(#ping.all() == 0)"), "and both go after their time");
                for (engine::player::Player& p : pals) leave_world(p);
                people_frame(0.05f);
            }

            // --- G. the inventory's mouse and keys, by the window's own messages ---
            std::fprintf(f, "\nG. the inventory (real mouse and keyboard messages)\n");
            {
                RECT cr;
                GetClientRect(hwnd, &cr);
                const float kx = float(cr.right - cr.left) / float((std::max)(1u, g_renderer.width()));
                const float ky = float(cr.bottom - cr.top) / float((std::max)(1u, g_renderer.height()));
                auto tick = [&] { for (int k = 0; k < 2; ++k) g_ui.update(0.02f); };
                auto is_open = [&] { return g_ui.run("assert(inventory.is_open())"); };
                auto press = [&](UINT down, UINT up, float sx, float sy) {
                    const LPARAM at = MAKELPARAM(WORD(int(sx * kx + 0.5f)), WORD(int(sy * ky + 0.5f)));
                    g_ui.on_message(hwnd, WM_MOUSEMOVE, 0, at, false);
                    const bool took = g_ui.on_message(hwnd, down, 0, at, false);
                    g_ui.on_message(hwnd, up, 0, at, false);
                    tick();
                    return took;
                };
                auto key = [&](WPARAM vk, bool repeat) {
                    const bool took = g_ui.on_message(hwnd, WM_KEYDOWN, vk, repeat ? (1 << 30) : 0, g_captured);
                    tick();
                    return took;
                };
                const int axe = g_items.find("stone_axe");
                check(g_surv_ok && axe >= 0, "there is a bag, and an axe to put in it");
                if (g_surv_ok && axe >= 0) {
                    g_surv.give(axe, 1);
                    int slot = -1;
                    for (int k = 0; k < 32 && slot < 0; ++k)
                        if (g_surv.inventory().at(k).item == axe) slot = k;
                    if (g_surv.equipped() == slot) g_surv.use_slot(slot);
                    set_capture(hwnd, false);
                    g_ui.run("inventory.open()");
                    tick();
                    float x = 0, y = 0;
                    const std::string id = "is" + std::to_string(slot + 1);
                    const bool found = g_ui.centre_of(id.c_str(), x, y);
                    const bool took = found && press(WM_RBUTTONDOWN, WM_RBUTTONUP, x, y);
                    check(took && g_surv.equipped() == slot && is_open() && !g_captured,
                          "right click on the axe equips it, the bag stays open and the mouse stays free");
                    const bool again = press(WM_RBUTTONDOWN, WM_RBUTTONUP, x, y);
                    check(again && g_surv.equipped() != slot && is_open(), "again, without moving, puts it away; still open");
                    check(!key('E', false) && is_open(), "opened by hand, E does not close it");
                    {
                        engine::player::Inventory& bag = g_surv.inventory();
                        auto over = [&](int k) {
                            float hx = 0, hy = 0;
                            g_ui.centre_of(("is" + std::to_string(k + 1)).c_str(), hx, hy);
                            press(WM_NULL, WM_NULL, hx, hy);
                        };
                        const int wood = g_items.find("wood");
                        for (int k = 0; k < 32; ++k) bag.at(k) = engine::player::Slot();
                        bag.add_at(12, axe, 1);
                        bag.add_at(4, wood, 7);
                        tick();
                        over(12);
                        key('5', false);
                        check(bag.at(4).item == axe && bag.at(12).item == wood && bag.at(12).count == 7 && is_open(),
                              "5 over an axe in the bag puts it in slot 5, the wood there taking its place");
                        over(20);
                        const int hand0 = g_surv.equipped();
                        key('5', false);
                        check(bag.at(4).item == axe && hand0 != 4 && g_surv.equipped() == 4, "over an empty slot, 5 equips it as in play");
                        over(12);
                        press(WM_NULL, WM_NULL, 6.0f, 6.0f);   // off the panel: the wood was only the LAST thing hovered
                        key('3', false);
                        check(bag.at(12).item == wood && bag.at(2).empty(), "with the mouse off the slots, 3 moves nothing");
                        g_surv.use_slot(4);   // 3 was an empty slot, which empties the hand
                        over(4);
                        key('1', false);
                        check(bag.at(0).item == axe && g_surv.equipped() == 0, "the axe in hand moves to slot 1 and stays in hand");
                        g_surv.use_slot(0);

                        // DRAGGING: press, move, let go, each a message of its own.
                        const float mid_y = 0.5f * float(g_renderer.height());
                        auto at = [&](const char* id) {
                            std::array<float, 2> c = {0.0f, 0.0f};
                            g_ui.centre_of(id, c[0], c[1]);
                            return c;
                        };
                        auto drag = [&](std::array<float, 2> a, std::array<float, 2> b, WPARAM vk = 0) {
                            auto send = [&](UINT m, const std::array<float, 2>& c) {
                                g_ui.on_message(hwnd, m, 0, MAKELPARAM(WORD(int(c[0] * kx + 0.5f)), WORD(int(c[1] * ky + 0.5f))), false);
                            };
                            BYTE ks[256];
                            GetKeyboardState(ks);
                            const BYTE was = ks[vk];
                            send(WM_MOUSEMOVE, a);
                            send(WM_LBUTTONDOWN, a);   // and moved before a frame is drawn
                            send(WM_MOUSEMOVE, {0.5f * (a[0] + b[0]), 0.5f * (a[1] + b[1])});
                            tick();
                            send(WM_MOUSEMOVE, b);
                            if (vk) { ks[vk] = 0x80; SetKeyboardState(ks); }
                            send(WM_LBUTTONUP, b);
                            if (vk) { ks[vk] = was; SetKeyboardState(ks); }
                            tick();
                        };
                        drag(at("is13"), at("is21"));
                        check(bag.at(20).item == wood && bag.at(20).count == 7 && bag.at(12).empty(), "dragged to an empty slot, the wood is there");
                        drag(at("is21"), at("is1"));
                        check(bag.at(0).item == wood && bag.at(20).item == axe, "dragged onto the axe, they change places");
                        drag(at("is1"), at("is10"), VK_SHIFT);
                        check(bag.at(0).count == 3 && bag.at(9).count == 4 && bag.at(9).item == wood, "with Shift, half of it goes");
                        drag(at("is1"), at("is10"));
                        check(bag.at(9).count == 7 && bag.at(0).empty(), "and onto its own kind, it joins them");
                        drag(at("is10"), {6.0f, mid_y});
                        auto lies = [&] { int n = 0; for (const engine::Drops::Drop& d : g_world.drops().drops()) n += d.tossed && d.item == "wood" ? d.count : 0; return n; };
                        check(bag.at(9).empty() && lies() == 7 && is_open(), "let go beside the panel, it is thrown down and the bag stays open");
                        bag.add_at(9, wood, 7);
                        tick();
                        drag(at("is10"), {6.0f, mid_y}, VK_SHIFT);
                        check(bag.at(9).count == 3 && lies() == 11, "... with Shift, half of it");
                        bag.add_at(9, wood, 4);
                        tick();
                        drag(at("is10"), at("crafttitle"));
                        check(bag.at(9).count == 7 && is_open(), "let go on the panel but on no slot, it goes back");
                        g_ui.run("inventory.assign(3)");
                        check(bag.at(9).count == 7, "... with nothing left in the hand");
                        // A shaky click is a click: taken, and the next one places it.
                        const std::array<float, 2> c10 = at("is10"), c13 = at("is13");
                        drag(c10, {c10[0] + 3.0f, c10[1]});
                        check(bag.at(9).count == 7, "a press that shakes by 3 pixels moves nothing");
                        press(WM_LBUTTONDOWN, WM_LBUTTONUP, c13[0], c13[1]);
                        check(bag.at(12).item == wood && bag.at(9).empty(), "... it took the stack, and the next click puts it down");
                        // Clothes, on and off.
                        const int tunic = g_items.find("wool_tunic"), cap = g_items.find("leather_cap"), other = g_items.find("leather_tunic");
                        bag.add_at(8, tunic, 1);
                        bag.add_at(9, other, 1);
                        tick();
                        drag(at("is9"), at("wp1"));
                        check(g_surv.worn(engine::player::kWearChest) == tunic && bag.at(8).empty(), "a tunic dragged onto the body, by any of its slots, is worn");
                        drag(at("wp2"), at("is10"));
                        check(g_surv.worn(engine::player::kWearChest) == other && bag.at(9).item == tunic, "dragged onto another tunic, the two change places");
                        drag(at("wp2"), at("is31"));
                        check(g_surv.worn(engine::player::kWearChest) < 0 && bag.at(30).item == other, "dragged into the bag, it comes off into that slot");
                        drag(at("is13"), at("wp1"));
                        check(bag.at(12).item == wood && bag.at(12).count == 7, "wood is not worn");
                        bag.add_at(8, cap, 1);
                        g_surv.use_slot(8);
                        tick();
                        const std::array<float, 2> head = at("wp1");
                        press(WM_LBUTTONDOWN, WM_LBUTTONUP, head[0], head[1]);
                        check(cap >= 0 && g_surv.worn(engine::player::kWearHead) < 0 && g_surv.inventory().count_of(cap) == 1, "a plain click on a worn cap takes it off");
                        const std::array<float, 2> c1 = at("is13");
                        x = c1[0];
                        y = c1[1];
                    }
                    press(WM_LBUTTONDOWN, WM_LBUTTONUP, x, y);
                    press(WM_LBUTTONDOWN, WM_LBUTTONUP, 6.0f, 0.5f * float(g_renderer.height()));
                    check(is_open(), "a click outside with a stack taken puts it back, no more");
                    press(WM_LBUTTONDOWN, WM_LBUTTONUP, 6.0f, 0.5f * float(g_renderer.height()));
                    check(!is_open() && g_captured, "and with nothing taken closes the bag");
                    set_capture(hwnd, false);
                    g_surv.set_at_station("workbench");
                    g_ui.run("inventory.open_station()");
                    tick();
                    // WHAT IS LISTED: the learned recipes of the place in use alone.
                    {
                        auto lists = [&](const char* recipe) {
                            return g_ui.run(std::string("local s for _, d in ipairs(rmlui.contexts['main'].documents) do "
                                                        "local e = d:GetElementById('craftlist') if e then s = e.inner_rml end end "
                                                        "assert(s and s:find('craft%.hover%([^%a]*") + recipe + "[^%a_]'))");
                        };
                        for (const char* id : {"wood", "stone", "skin"}) g_surv.give(g_items.find(id), 1);
                        tick();
                        check(lists("stone_axe") && !lists("leather") && !lists("hammer"),
                              "the workbench lists the stone axe, not the rack's leather nor what the hands make");
                        check(!lists("horn_pick") && g_recipes.find("horn_pick") >= 0 && !g_surv.known(g_recipes.find("horn_pick")),
                              "nor a pick whose horns were never held");
                        g_surv.set_at_station("tanning_rack");
                        tick();
                        check(lists("leather") && !lists("stone_axe"), "the tanning rack lists leather and no axe");
                        g_surv.set_at_station("");
                        tick();
                        check(lists("hammer") && !lists("stone_axe") && !lists("leather"), "by hand, only what the hands make");
                        g_surv.set_at_station("workbench");
                        tick();
                    }
                    check(key('E', false) && !is_open() && g_captured && g_surv.at_station().empty(),
                          "at a station, E closes it and gives the mouse back");
                    check(key('E', true), "... and held, E does not go on to use the station again");
                    check(!key('E', false), "pressed afresh, it is the game's");
                    set_capture(hwnd, false);
                }
            }
            g_renderer.flush();
            g_renderer.set_overlay(nullptr);
            g_ui.shutdown();
        }
    }
    std::fprintf(f, "\n%s: %d failure%s\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

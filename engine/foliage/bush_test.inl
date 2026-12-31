// --bush-test: THE UNDERGROWTH (engine/foliage/undergrowth.h), into
// build/bush_test.txt, exit code = failures. A, where it grows: the same on
// every visit, on the real ground, clear of trunks, off dug and built ground.
// B, breaking a bush through the window's own swing (land_swing): the fist's
// count of blows, the leaves, exactly one loose branch worth one wood, E on
// it, an axe's one blow. C, that it is gone for good: after its tile has been
// dropped and placed again, and through a save. Stills: build/bush_before.bmp,
// bush_break.bmp (the leaves in the air), bush_after.bmp.
int run_bush_test(const engine::TestRun&) {
    // The share of two stills' middle halves that differ by over 24 levels.
    auto bmp_diff = [](const char* a, const char* b) -> float {
        auto rd = [](const char* p) {
            std::vector<uint8_t> v;
            if (FILE* q = std::fopen(p, "rb")) {
                std::fseek(q, 0, SEEK_END);
                v.resize(size_t(std::ftell(q)));
                std::fseek(q, 0, SEEK_SET);
                if (std::fread(v.data(), 1, v.size(), q) != v.size()) v.clear();
                std::fclose(q);
            }
            return v;
        };
        const std::vector<uint8_t> A = rd(a), B = rd(b);
        if (A.size() != B.size() || A.size() < 54) return 0.0f;
        int32_t w = 0, h = 0;
        uint32_t off = 0;
        uint16_t bpp = 0;
        std::memcpy(&off, A.data() + 10, 4);
        std::memcpy(&w, A.data() + 18, 4);
        std::memcpy(&h, A.data() + 22, 4);
        std::memcpy(&bpp, A.data() + 28, 2);
        h = std::abs(h);
        const size_t px = bpp / 8, row = (size_t(w) * px + 3) / 4 * 4;
        if (A.size() < off + row * size_t(h)) return 0.0f;
        size_t n = 0;
        for (int y = h / 4; y < 3 * h / 4; ++y)
            for (int x = w / 4; x < 3 * w / 4; ++x) {
                const size_t o = off + size_t(y) * row + size_t(x) * px;
                int m = 0;
                for (int c = 0; c < 3; ++c) m = (std::max)(m, std::abs(int(A[o + c]) - int(B[o + c])));
                n += m > 24;
            }
        return float(n) / float(size_t(w) * size_t(h));
    };
    using engine::Undergrowth;
    FILE* f = std::fopen("build/bush_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto num = [](const char* t, double a, double b = 0.0, double c = 0.0) {
        char buf[320];
        std::snprintf(buf, sizeof buf, t, a, b, c);
        return std::string(buf);
    };
    Undergrowth& U = g_renderer.undergrowth();
    const engine::SeedGround& wg = g_world.ground();
    const float range = g_renderer.foliage_settings().range();
    const float at[3] = {g_spawn.x, wg.height(g_spawn.x, g_spawn.z), g_spawn.z};

    std::fprintf(f, "A. where it grows (seed %llu)\n", static_cast<unsigned long long>(engine::SeedGround::world_seed));
    check(U.ready() && U.kind_count() > 0, num("%.0f kinds", U.kind_count()));
    check(U.has_cards(), "the baked cards are there (tools/textures/build_foliage.py)");
    const auto t0 = std::chrono::steady_clock::now();
    U.update(at[0], at[2], range, true);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::vector<Undergrowth::Inst> first;
    U.each([&](const Undergrowth::Inst& i) { first.push_back(i); });
    std::fprintf(f, "      %zu plants in %zu tiles, placed in %.0f ms on two workers\n", first.size(), U.tiles(), ms);
    {
        std::vector<int> per(size_t(U.kind_count()), 0);
        for (const auto& i : first) ++per[i.kind];
        for (int k = 0; k < U.kind_count(); ++k)
            if (per[size_t(k)]) std::fprintf(f, "      %-12s %d%s\n", U.kind(k).name.c_str(), per[size_t(k)], U.kind(k).bush() ? "  (a bush)" : "");
    }
    {
        // The real surface is air above the foot and rock below it.
        int off = 0, wet = 0, close = 0, bushes = 0;
        const float tc = wg.table().trees.cell;
        for (const auto& i : first) {
            if (wg.density(i.x, i.y + 0.12f, i.z, 0.0f) > 0.0f || wg.density(i.x, i.y - 0.12f, i.z, 0.0f) <= 0.0f) ++off;
            if (i.y < wg.params().sea_level + U.kind(i.kind).sea_m[0] - 0.15f) ++wet;
            if (!U.kind(i.kind).bush()) continue;
            ++bushes;
            std::vector<worldgen::TreeInstance> ts;
            worldgen::trees_in_cells(wg.world(), wg.params(), wg.table(), int(std::floor((i.x - 1.0f) / tc)), int(std::floor((i.z - 1.0f) / tc)),
                                     int(std::floor((i.x + 1.0f) / tc)) + 1, int(std::floor((i.z + 1.0f) / tc)) + 1, ts);
            for (const auto& t : ts) if (std::hypot(t.x - i.x, t.z - i.z) < 0.75f) { ++close; break; }
        }
        check(bushes > 0, num("%.0f bushes within reach of the spawn", bushes));
        check(off == 0, num("every plant stands on the real surface (%.0f do not)", off));
        check(wet == 0, num("none grows below the height its kind keeps over the sea (%.0f do)", wet));
        check(close == 0, num("no bush grows through a trunk (%.0f do)", close));
    }
    auto same = [&](const std::vector<Undergrowth::Inst>& a) {
        std::unordered_map<uint64_t, Undergrowth::Inst> m;
        U.each([&](const Undergrowth::Inst& i) { m[i.id] = i; });
        if (m.size() != a.size()) return false;
        for (const auto& i : a) {
            const auto q = m.find(i.id);
            if (q == m.end() || q->second.x != i.x || q->second.y != i.y || q->second.z != i.z || q->second.variant != i.variant) return false;
        }
        return true;
    };
    U.update(at[0] + 900.0f, at[2], range, true);
    U.update(at[0], at[2], range, true);
    check(same(first), "leaving and coming back finds every plant where it stood");

    std::fprintf(f, "\nB. breaking one\n");
    // A bush with no other near it, so what falls is its own.
    Undergrowth::Inst bush = {}, second = {};
    bool have = false, have2 = false;
    float bd = 1e30f, bd2 = 1e30f;
    for (const auto& i : first) {
        if (!U.kind(i.kind).bush()) continue;
        bool lone = true;
        for (const auto& o : first) if (o.id != i.id && U.kind(o.kind).bush() && std::hypot(o.x - i.x, o.z - i.z) < 6.0f) lone = false;
        if (!lone) continue;
        const float d = std::hypot(i.x - at[0], i.z - at[2]);
        if (d < bd) { bd2 = bd; second = bush; have2 = have; bd = d; bush = i; have = true; }
        else if (d < bd2) { bd2 = d; second = i; have2 = true; }
    }
    check(have && have2, "two bushes standing alone");
    const int wood = g_surv_ok ? g_items.find("wood") : -1;
    check(g_surv_ok && wood >= 0, "items.json, and wood in it");
    if (have && have2 && wood >= 0) {
        const bool was_run = g_surv_run;
        g_surv_run = true;
        new_game(14.0f);
        auto look_at = [&](float px, float py, float pz, float back, float up_m) {
            // From the uphill side, so no rise of the ground is in the way.
            float gx = wg.height(px + 1.0f, pz) - wg.height(px - 1.0f, pz), gz = wg.height(px, pz + 1.0f) - wg.height(px, pz - 1.0f);
            const float l = std::sqrt(gx * gx + gz * gz);
            if (l < 1e-3f) { gx = 1.0f; gz = 0.0f; } else { gx /= l; gz /= l; }
            g_camera.x = px + gx * back;
            g_camera.z = pz + gz * back;
            g_camera.y = wg.height(g_camera.x, g_camera.z) + up_m;
            const float dx = px - g_camera.x, dy = py - g_camera.y, dz = pz - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        };
        auto still = [&](const Undergrowth::Inst& b, const char* path, float t) {
            // t: a broken bush collapses on the frame's own clock.
            look_at(b.x, b.y + 0.45f * U.height_of(b), b.z, 3.4f, 1.6f);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, t, v);
            std::string err;
            check(g_renderer.capture(v, path, err), std::string(path) + " " + err);
        };
        auto swing = [&](const engine::player::ToolStats& tool) {
            g_swing.clear();
            g_swing.begin(tool);
            for (int fr = 0; fr < 90; ++fr) if (g_swing.update(1.0f / 60.0f)) { land_swing(0.0f); break; }
            g_swing.clear();
        };
        const Undergrowth::Kind& K = U.kind(bush.kind);
        std::fprintf(f, "      %s, %.2f m tall, at (%.2f, %.2f, %.2f), %.0f m from the spawn\n", K.name.c_str(), U.height_of(bush), bush.x, bush.y, bush.z, bd);
        still(bush, "build/bush_before.bmp", 0.0f);
        const float reach = g_surv.tuning().fist.reach_m;
        look_at(bush.x, bush.y + 0.5f * U.height_of(bush), bush.z, 0.7f * reach + 0.4f, 1.6f);
        const int need = int(std::ceil(K.health / g_surv.tuning().fist.damage - 1e-4f));
        g_bush_leaves = g_bushes_broken = 0;
        const uint32_t rustle0 = sound_posts("bush_rustle"), break0 = sound_posts("bush_break");
        check(bare_handed(), "empty hands");
        for (int k = 0; k + 1 < need; ++k) swing(hand_tool());
        check(!U.broken(bush.id) && (need == 1 || g_bush_leaves > 0),
              num("after %.0f of %.0f punches it stands, %.0f leaves shaken out of it", need - 1, need, g_bush_leaves));
        const int shaken = g_bush_leaves;
        swing(hand_tool());
        check(U.broken(bush.id) && g_bushes_broken == 1, num("punch %.0f breaks it", need));
        check(g_bush_leaves - shaken >= 120, num("it bursts: %.0f leaves and twigs thrown", g_bush_leaves - shaken));
        check(sound_posts("bush_rustle") > rustle0 && sound_posts("bush_break") > break0, "and is heard doing it");
        // The burst as it is seen, a third of a second in: sixteen frames of the still's own.
        g_renderer.set_post_dt_override(0.02f);
        still(bush, "build/bush_break.bmp", 0.3f);
        g_renderer.set_post_dt_override(-1.0f);
        auto sticks = [&](const Undergrowth::Inst& b) {
            std::vector<engine::Drops::Drop> v;
            for (const engine::Drops::Drop& d : g_world.drops().drops())
                if (std::hypot(d.pos[0] - b.x, d.pos[2] - b.z) < 1.5f) v.push_back(d);
            return v;
        };
        const auto got = sticks(bush);
        check(got.size() == 1 && got[0].item == "wood" && got[0].count == 1 && got[0].shape == engine::Drops::Shape::Branch,
              num("it leaves one loose branch, worth one wood (%.0f on the ground)", double(got.size())));
        const int leaves = g_bush_leaves;
        look_at(bush.x, bush.y + 0.5f * U.height_of(bush), bush.z, 0.7f * reach + 0.4f, 1.6f);
        swing(hand_tool());
        check(g_bush_leaves == leaves && sticks(bush).size() == 1, "a swing where it stood finds nothing, and gives nothing more");
        if (!got.empty()) {
            look_at(got[0].pos[0], got[0].pos[1], got[0].pos[2], 1.2f, 1.3f);
            pick_up();
            finish_pulls();
            check(g_surv.inventory().count_of(wood) == 1, num("E picks it up: %.0f wood", g_surv.inventory().count_of(wood)));
        }
        const int axe = g_items.find("axe");
        check(axe >= 0, "the wooden axe is in items.json");
        if (axe >= 0) {
            g_bushes_broken = 0;
            look_at(second.x, second.y + 0.5f * U.height_of(second), second.z, 1.6f, 1.6f);
            swing(g_items[axe].tool);
            check(U.broken(second.id) && g_bushes_broken == 1 && sticks(second).size() == 1,
                  num("a wooden axe (%.0f damage) takes one down in a swing, for the same one wood", g_items[axe].tool.damage));
        }
        // Only a bush can be struck.
        std::vector<Undergrowth::Shape> ss;
        U.strike_shapes(at, 60.0f, ss);
        bool only = !ss.empty();
        for (const auto& q : ss) only = only && U.kind(q.kind).bush() && !U.broken(q.id);
        check(only, num("a swing sees standing bushes and nothing else of it (%.0f about)", double(ss.size())));
        still(bush, "build/bush_after.bmp", 30.0f);
        {
            // Out of the picture, not only out of the list: the pixels where it stood.
            const float gone = bmp_diff("build/bush_before.bmp", "build/bush_after.bmp");
            check(gone > 0.01f, num("and it has left the picture (%.1f%% of the frame changed)", 100.0 * gone));
        }
        g_surv_run = was_run;

        std::fprintf(f, "\nC. gone for good\n");
        U.update(at[0] + 900.0f, at[2], range, true);
        U.update(at[0], at[2], range, true);
        Undergrowth::Inst n = {};
        const float bp[3] = {bush.x, bush.y, bush.z};
        check(U.broken(bush.id) && U.nearest(bp, -1, n) && n.id != bush.id, "its tile placed again, it does not stand");
        const uint64_t fid = wg.field_id();
        std::string err;
        const size_t was = U.broken_count();
        check(U.save("build/bush_test.bin", fid, err), "saved " + err);
        U.forget();
        check(!U.broken(bush.id), "forgotten, it stands again");
        check(U.load("build/bush_test.bin", fid, err) && U.broken(bush.id) && U.broken_count() == was, num("and is broken again from the save (%.0f of them) ", double(was)) + err);
        check(!U.load("build/bush_test.bin", fid ^ 1ull, err) && U.broken_count() == was, "another world's save is refused, and changes nothing");
        std::remove("build/bush_test_none.bin");
        check(U.load("build/bush_test_none.bin", fid, err) && U.broken_count() == 0, "a world with no save of them is one where none is broken");

        std::fprintf(f, "\nD. dug ground\n");
        auto stands = [&](uint64_t id) { bool s = false; U.each([&](const Undergrowth::Inst& i) { s = s || (i.id == id && !i.hidden); }); return s; };
        const bool stood = stands(second.id);
        g_world.dig(second.x, second.y, second.z, 1.5f, 1.0f, 0);
        check(stood && !stands(second.id), "a hole dug under a bush takes it with it");
        check(stands(bush.id), "and leaves the others");
    }
    std::fprintf(f, "\n%d failures\n", fails);
    std::fclose(f);
    return fails;
}

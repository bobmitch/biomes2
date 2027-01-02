// --sponge-test: SPONGES AND THE WEED ROUND THEM (engine/props/sea_beds.h, the
// forage layer, the undergrowth's weeds), build/sponge_test.txt, exit code =
// failures. A, where they are: on the real sea floor at their depth, the same
// every time, ids that say whose they are. B, the weed: under the water whole,
// thick round a bed, moved by the sea. C, the dive, through the window's own
// physics: a breath is not enough without Naiad's Breath and is with it. D, E on
// one: through memory and down a bad line, once each. E, what came of it: the
// stub, the regrowth, the save, and a friend's copy of the world.
// Stills: build/sponge_bed.bmp, sponge_cut.bmp, sponge_weed.bmp.
int run_sponge_test(const engine::TestRun&) {
    std::remove("build/sponge_test.txt");
    FILE* f = std::fopen("build/sponge_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    auto num = [](const char* t, double a = 0.0, double b = 0.0, double c = 0.0) {
        char buf[400];
        std::snprintf(buf, sizeof buf, t, a, b, c);
        return std::string(buf);
    };
    engine::Forage& F = g_world.forage();
    const engine::SeedGround& G = g_world.ground();
    const float sea = G.params().sea_level, dt = 1.0f / 60.0f;
    int sp = -1;
    for (size_t k = 0; k < F.sea().size(); ++k) if (F.species(F.sea_species(int(k))).item == "sponge") sp = int(k);
    const int item = g_items.find("sponge");
    check(sp >= 0 && item >= 0, "a sea floor species that gives sponge, and sponge in items.json");
    if (sp < 0 || item < 0) { std::fclose(f); return fails; }
    const engine::SeaSpecies& S = F.sea()[size_t(sp)];
    const int species = F.sea_species(sp);

    std::fprintf(f, "\nA. where they are (seed %llu)\n", static_cast<unsigned long long>(engine::SeedGround::world_seed));
    float bed[2] = {0, 0};
    {
        const int ci = int(std::floor(g_spawn.x / S.cell)), cj = int(std::floor(g_spawn.z / S.cell)), n = int(2500.0f / S.cell);
        std::vector<worldgen::ForageInstance> all;
        int beds = 0;
        float best = 1e30f;
        for (int j = cj - n; j <= cj + n; ++j)
            for (int i = ci - n; i <= ci + n; ++i) {
                const size_t was = all.size();
                engine::sea_bed_plants(G.world(), G.params(), G.table(), S, sp, species, i, j, all);
                if (all.size() == was) continue;
                ++beds;
                const float d = std::hypot(all[was].x - g_spawn.x, all[was].z - g_spawn.z);
                if (d < best && all.size() - was >= 3) { best = d; bed[0] = all[was].x; bed[1] = all[was].z; }
            }
        std::fprintf(f, "      %d beds, %zu sponges within 2.5 km of the spawn; the nearest of three or more %.0f m off, at (%.1f, %.1f)\n", beds, all.size(),
                     double(best), double(bed[0]), double(bed[1]));
        check(beds >= 5, num("there are beds to find (%.0f)", beds));
        int off = 0, deep = 0, id = 0, close = 0;
        std::unordered_set<uint32_t> ids;
        for (size_t k = 0; k < all.size(); ++k) {
            const worldgen::ForageInstance& q = all[k];
            if (G.density(q.x, q.y + 0.12f, q.z, 0.0f) > 0.0f || G.density(q.x, q.y - 0.12f, q.z, 0.0f) <= 0.0f) ++off;
            if (sea - q.y < S.depth[0] - 0.01f || sea - q.y > S.depth[1] + 0.01f) ++deep;
            float at[2];
            if (!ids.insert(q.id).second || F.species_of(q.id) != species || !F.cell_of(q.id, at) || std::fabs(at[0] - q.x) > 0.5f * S.cell ||
                std::fabs(at[1] - q.z) > 0.5f * S.cell) ++id;
            if (k && all[k - 1].id >> 13 == q.id >> 13 && std::hypot(all[k - 1].x - q.x, all[k - 1].z - q.z) < S.spacing - 0.01f) ++close;
        }
        check(off == 0, num("each stands on the real sea floor (%.0f do not)", off));
        check(deep == 0, num("each has %.0f to %.0f m of water over it", S.depth[0], S.depth[1]) + num(" (%.0f do not)", deep));
        check(id == 0, num("each has an id of its own that says what it is and where (%.0f do not)", id));
        check(close == 0, "and room");
    }
    check(F.species_of(worldgen::forage_id(0, 0, 0, 0)) == 0, "layer 10's ids are what they were");

    // There. The character floats over it while the world comes in.
    g_creatures.clear();
    g_creature_table.spawns.clear();
    g_renderer.set_vsync(false);
    g_walk = g_surv_run = g_captured = true;
    new_game(12.0f);
    g_world.set_game_time(g_clock.seconds());
    g_world.set_sea_state(0.3f);
    g_world.set_rain(0.0f);
    g_cam_dist = g_cam_dist_now = 0.0f;
    const float floor0 = G.height(bed[0], bed[1]);
    g_mirror_checked = true;      // or nobody wants it, and it is shut
    mirror_open();
    g_link_live = true;
    float t = 0.0f;
    g_physics.place_character(bed[0], sea - 1.3f, bed[1]);
    g_physics.character_position(g_feet);
    load_world_for_test_at(bed[0], bed[1], floor0);
    std::vector<worldgen::ForageInstance> here;
    auto look_at = [&](float x, float y, float z) {
        const float dx = x - g_camera.x, dy = y - g_camera.y, dz = z - g_camera.z;
        g_camera.yaw = std::atan2(dx, dz);
        g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
    };
    auto frame = [&](bool up, float swim) {
        link_frame(t, dt);
        sync_physics_terrain();
        sync_sea(t);
        g_physics.update(dt, 0.0f, 0.0f, up, swim);
        g_physics.character_position(g_feet);
        g_camera.x = g_feet[0]; g_camera.y = g_feet[1] + kEyeAboveFeet; g_camera.z = g_feet[2];
        bodies_frame(dt);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, t, v);
        g_renderer.render(v);
        t += dt;
    };
    auto still = [&](const char* path, float when) {
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, when, v);
        std::string err;
        check(g_renderer.capture(v, path, err), std::string(path) + " " + err);
    };
    for (int i = 0; i < 120; ++i) frame(false, 0.0f);
    for (const worldgen::ForageInstance& q : F.plants())
        if (q.species == species && std::hypot(q.x - bed[0], q.z - bed[1]) < 2.1f * S.patch_radius) here.push_back(q);
    check(here.size() >= 3, num("the layer has the bed there: %.0f sponges", double(here.size())));
    if (here.size() < 3) { std::fclose(f); return fails; }

    std::fprintf(f, "\nB. the weed\n");
    {
        engine::Undergrowth& U = g_renderer.undergrowth();
        int weeds = 0, out = 0, astray = 0, tall = 0, on = 0;
        U.each([&](const engine::Undergrowth::Inst& i) {
            const engine::Undergrowth::Kind& K = U.kind(i.kind);
            if (!K.weed()) { if (i.y < sea + K.sea_m[0] - 0.5f) ++astray; return; }
            ++weeds;
            if (i.y + U.height_of(i) > sea - 0.2f) ++out;
            if (i.y - sea < K.sea_m[0] - 0.01f || i.y - sea > K.sea_m[1] + 0.01f) ++astray;
            if (K.beds_m > 0.0f && std::hypot(i.x - bed[0], i.z - bed[1]) < K.beds_m + S.patch_radius) ++tall;
            for (const worldgen::ForageInstance& q : here) if (std::hypot(i.x - q.x, i.z - q.z) < 0.5f) { ++on; break; }
        });
        check(weeds > 0 && out == 0, num("%.0f weeds about, every one under the water to its tip (%.0f are not)", weeds, out));
        check(astray == 0, num("weed at its depths, and nothing of the land's down here (%.0f astray)", astray));
        check(tall >= 4, num("tall weed stands round the bed (%.0f within reach of it)", tall));
        check(on == 0, num("and none on a sponge (%.0f)", on));
        // It moves: one view, two moments, against the same with no weed.
        const engine::Camera was = g_camera;
        g_camera.x = bed[0] + 9.0f; g_camera.z = bed[1]; g_camera.y = G.height(g_camera.x, g_camera.z) + 3.0f;
        look_at(bed[0], floor0 + 3.0f, bed[1]);
        g_renderer.set_ev100_fixed(6.0f);
        auto moved = [&]() {
            still("build/sponge_weed_b.bmp", 2.0f);
            still("build/sponge_weed.bmp", 0.0f);
            std::vector<uint8_t> a[2];
            const char* const paths[2] = {"build/sponge_weed.bmp", "build/sponge_weed_b.bmp"};
            for (int k = 0; k < 2; ++k)
                if (FILE* q = std::fopen(paths[k], "rb")) {
                    std::fseek(q, 0, SEEK_END);
                    a[k].resize(size_t(std::ftell(q)));
                    std::fseek(q, 0, SEEK_SET);
                    if (std::fread(a[k].data(), 1, a[k].size(), q) != a[k].size()) a[k].clear();
                    std::fclose(q);
                }
            if (a[0].empty() || a[0].size() != a[1].size()) return -1.0;
            size_t n = 0;
            for (size_t k = 54; k < a[0].size(); ++k) n += std::abs(int(a[0][k]) - int(a[1][k])) > 6;
            return 100.0 * double(n) / double(a[0].size());
        };
        U.look.density = 0.0f;
        const double bare = moved();
        U.look.density = 1.0f;
        const double with = moved();
        check(bare >= 0.0 && with > bare + 0.3, num("the sea moves it: %.2f%% of the picture in two seconds, %.2f%% with no weed there", with, bare));
        g_renderer.set_ev100_fixed(-1000.0f);
        g_camera = was;
    }

    std::fprintf(f, "\nC. the dive\n");
    {
        auto dive = [&](const char* how, bool gift) {
            engine::player::Survival B;
            B.init(&g_items);
            B.new_character();
            if (gift) B.give(g_items.find("naiads_breath"), 1);
            const worldgen::ForageInstance& q = here[0];
            g_physics.place_character(q.x + 0.9f, sea - 1.3f, q.z);
            engine::player::Motion air;
            air.body = true;
            for (int i = 0; i < 60; ++i) frame(false, 0.0f);
            for (int i = 0; i < 60 * 15; ++i) B.update(dt, air);      // a full breath, whatever a full one is
            auto step = [&](bool up, float swim) {
                frame(up, swim);
                engine::player::Motion mo;
                mo.body = true;
                mo.swimming = g_physics.medium() == engine::Medium::Swimming;
                mo.in_water = g_physics.medium() != engine::Medium::Dry;
                mo.grounded = g_physics.character_supported();
                mo.feet_y = g_feet[1];
                mo.head_under = g_physics.sea_present() && g_physics.water_surface() > g_feet[1] + g_physics.character_height();
                B.update(dt, mo);
                return mo.head_under;
            };
            // Down until a hand reaches it, a second to cut it, and up.
            const float t0 = t, hp = B.max_health();
            float least = B.health();
            auto reach = [&]() { return std::hypot(std::hypot(q.x - g_feet[0], q.z - g_feet[2]), q.y + 0.2f - g_feet[1] - kEyeAboveFeet) < kPickReach - 0.1f; };
            while (!reach() && t - t0 < 60.0f && !B.dead()) { step(false, -1.0f); least = (std::min)(least, B.health()); }
            const float down = t - t0;
            const bool there = reach();
            for (int i = 0; i < 60 && !B.dead(); ++i) { step(false, 0.0f); least = (std::min)(least, B.health()); }
            const float left = B.breath();
            while (!B.dead() && step(true, 0.0f) && t - t0 < 120.0f) least = (std::min)(least, B.health());
            std::fprintf(f, "      %s: a hand on it in %.1f s, back in the air after %.1f s; %.1f s of breath left on the bottom, %.1f of %.0f health at the worst%s\n", how,
                         double(down), double(t - t0), double(left), double(least), double(hp), B.dead() ? ", and drowned" : "");
            return std::array<float, 3>{{there ? t - t0 : -1.0f, left, B.dead() ? 0.0f : least / hp}};
        };
        const auto a = dive("a 20 s breath", false);
        check(a[2] < 0.99f, "without Naiad's Breath a sponge costs health: there and back is more than a breath");
        const auto b = dive("with Naiad's Breath", true);
        check(b[0] > 0.0f && b[2] >= 0.999f, "with it the dive costs none");
        check(b[1] - 0.5f * b[0] > 8.0f, num("and leaves time to look about down there (%.0f s past the way back)", b[1] - 0.5f * b[0]));
    }

    std::fprintf(f, "\nD. E on one\n");
    size_t cut = 0;
    auto wait = [&]() { for (int i = 0; i < 720 && g_link.waiting(); ++i) frame(false, 0.0f); };
    auto beside = [&](const worldgen::ForageInstance& q) {
        // On the floor, a step back from it on the side away from the others.
        float ax = q.x - bed[0], az = q.z - bed[1];
        const float l = std::hypot(ax, az);
        if (l < 0.3f) { ax = 1.0f; az = 0.0f; } else { ax /= l; az /= l; }
        const float x = q.x + 1.3f * ax, z = q.z + 1.3f * az;
        g_physics.place_character(x, g_world.ground_below(x, z, q.y + 4.0f) + 0.1f, z);
        frame(false, 0.0f);
        look_at(q.x, q.y + 0.18f * F.scale_of(q), q.z);
    };
    beside(here[0]);
    still("build/sponge_bed.bmp", t);
    for (const auto& L : {std::array<float, 2>{{0.0f, 0.0f}}, std::array<float, 2>{{0.15f, 0.02f}}}) {
        const worldgen::ForageInstance q = here[cut++];
        g_link.rough(L[0], L[1]);
        beside(q);
        update_prompt();
        check(g_prompt == "[E] Pick a sponge", "the prompt: " + g_prompt);
        const int had = g_surv.inventory().count_of(item);
        pick_up();
        const int at_once = g_surv.inventory().count_of(item) - had;
        pick_up();                                            // and again before it is answered
        wait();
        const int got = g_surv.inventory().count_of(item) - had;
        const engine::Forage::Species& sy = F.species(species);
        check(got >= sy.yield_min && got <= sy.yield_max && (L[0] > 0.0f ? at_once == 0 : at_once == got),
              num(L[0] > 0.0f ? "down a line of 150 ms with 2%% lost, %.0f sponge, once, when it is answered" : "%.0f sponge in the bag, there and then", got));
        check(!F.ripe(q.id, g_world.game_time()), "and it is cut");
        for (int i = 0; i < 20; ++i) frame(false, 0.0f);
        look_at(q.x, q.y + 0.18f * F.scale_of(q), q.z);
        update_prompt();
        check(g_prompt.find("sponge") == std::string::npos, "nothing more to pick of it");
    }
    g_link.rough(0.0f, 0.0f);
    beside(here[0]);
    still("build/sponge_cut.bmp", t);

    std::fprintf(f, "\nE. what came of it\n");
    {
        const double now = g_world.game_time(), again = F.ripe_at(here[0].id);
        const double days = (again - now) / 86400.0;
        check(days > 0.0 && days <= double(F.species(species).regrow_days) && !F.ripe(here[0].id, again - 1.0) && F.ripe(here[0].id, again),
              num("it grows again in %.1f game days, and not before", days));
        // A friend's copy: told of both, and its own beds are these.
        for (int i = 0; i < 240; ++i) frame(false, 0.0f);
        int told = 0;
        engine::Forage::Done d;
        for (size_t k = 0; g_mirror && k < cut; ++k) told += g_mirror->world.forage().done(here[k].id, d) && d.picked ? 1 : 0;
        check(told == int(cut), num("a player who has joined is told of them (%.0f of %.0f)", told, double(cut)));
        check(g_mirror && !g_mirror->world.forage().done(here[cut].id, d), "and of no other");
        std::vector<std::string> how;
        const float at[2] = {bed[0], bed[1]};
        const size_t n = g_mirror ? sv::differences(world_stores(), g_mirror->stores, at, 150.0f, 8, how) : 1;
        check(n == 0, num("the two worlds are the same (%.0f differences)", double(n)) + (how.empty() ? "" : ": " + how[0]));
        std::string err;
        const uint64_t fid = G.field_id();
        const size_t was = F.picked_count();
        check(F.save("build/sponge_test.bin", fid, err), "saved " + err);
        F.forget_picks();
        check(F.ripe(here[0].id, now), "forgotten, it stands again");
        check(F.load("build/sponge_test.bin", fid, err) && !F.ripe(here[0].id, now) && !F.ripe(here[1].id, now) && F.ripe(here[cut].id, now) && F.picked_count() == was,
              "and is cut again out of the world's save " + err);
    }
    std::fprintf(f, fails ? "\nFAILED: %d failed\n" : "\nALL PASSED: %d failed\n", fails);
    std::fclose(f);
    return fails;
}

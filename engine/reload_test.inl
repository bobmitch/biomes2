// --- --reload-test (ADR-015 phase 0's guard) --------------------------------
// A reload feature usually ships with half a test: "press the key, the game
// did not crash". The half that matters is the other one -- that live state
// SURVIVES the swap, and that a table which will not load is REFUSED with
// the old one still running. Both are asserted here, on the shipping tables
// and then on broken ones this mode writes itself.
//
// It drives `reload_data`, the same function F12 does, so what is tested is
// the caller and not a stand-in for it (ADR-008's own lesson: a test that
// calls the layer directly tests everything except the caller).
namespace {

// A table written to a scratch path and swapped in for the real one, so the
// refusal can be exercised without a broken file ever being committed.
struct SwappedFile {
    std::string path, keep;
    bool held = false;
    // Save what is there and write `text` in its place.
    bool put(const char* p, const std::string& text) {
        path = p;
        FILE* f = std::fopen(p, "rb");
        if (!f) return false;
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        keep.resize(size_t(n));
        if (n > 0 && std::fread(&keep[0], 1, size_t(n), f) != size_t(n)) { std::fclose(f); return false; }
        std::fclose(f);
        held = true;
        FILE* w = std::fopen(p, "wb");
        if (!w) return false;
        std::fwrite(text.data(), 1, text.size(), w);
        std::fclose(w);
        return true;
    }
    ~SwappedFile() {
        if (!held) return;
        if (FILE* w = std::fopen(path.c_str(), "wb")) {
            std::fwrite(keep.data(), 1, keep.size(), w);
            std::fclose(w);
        }
    }
};

}  // namespace

int run_reload_test(const engine::TestRun&) {
    FILE* f = std::fopen("build/reload_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        std::fprintf(f, "  [%s] %s\n", ok ? "ok" : "FAIL", what);
        if (!ok) ++fails;
    };
    std::fprintf(f, "--reload-test: ADR-015 phase 0, the F12 reload\n");
    std::fprintf(f, "It drives reload_data() -- the window's own path -- not the loaders under it.\n");

    // --- A: the reachability check, on tables it writes itself -------------
    // On a table of its own, so retuning recipes.json moves nothing here:
    // --craft-test's rule, for the same reason.
    std::fprintf(f, "\nA. reachability (RecipeTable::reachable), on tables written here\n");
    {
        const char* ip = "build/reload_items.json";
        const char* rp = "build/reload_recipes.json";
        if (FILE* w = std::fopen(ip, "w")) {
            std::fprintf(w,
                         "{\"items\":["
                         "{\"id\":\"wood\",\"name\":\"Wood\"},"
                         "{\"id\":\"plank\",\"name\":\"Plank\"},"
                         "{\"id\":\"beam\",\"name\":\"Beam\"}],"
                         "\"start\":[]}\n");
            std::fclose(w);
        }
        engine::player::ItemTable it;
        std::string e;
        check(it.load(ip, e), "the item table loads");
        // A straight chain: wood is a primary, so both rows are reached.
        if (FILE* w = std::fopen(rp, "w")) {
            std::fprintf(w,
                         "{\"recipes\":["
                         "{\"id\":\"plank\",\"item\":\"plank\",\"cost\":[{\"item\":\"wood\"}]},"
                         "{\"id\":\"beam\",\"item\":\"beam\",\"cost\":[{\"item\":\"plank\"}]}]}\n");
            std::fclose(w);
        }
        engine::player::RecipeTable rt;
        check(rt.load(rp, it, e), "a straight chain from a primary is reachable");
        // A CYCLE: each needs the other's output and neither is a primary.
        if (FILE* w = std::fopen(rp, "w")) {
            std::fprintf(w,
                         "{\"recipes\":["
                         "{\"id\":\"plank\",\"item\":\"plank\",\"cost\":[{\"item\":\"beam\"}]},"
                         "{\"id\":\"beam\",\"item\":\"beam\",\"cost\":[{\"item\":\"plank\"}]}]}\n");
            std::fclose(w);
        }
        engine::player::RecipeTable cyc;
        const bool refused = !cyc.load(rp, it, e);
        check(refused, "a cycle is REFUSED");
        std::fprintf(f, "       %s\n", e.c_str());
        check(refused && e.find("can never be made") != std::string::npos,
              "...and the refusal names the row and what it waits for");
        // A STATION reached only after the recipes that need it: the row
        // that builds the station needs the thing the station makes.
        if (FILE* w = std::fopen(rp, "w")) {
            std::fprintf(w,
                         "{\"recipes\":["
                         "{\"id\":\"plank\",\"item\":\"plank\",\"station\":\"mill\","
                         "\"cost\":[{\"item\":\"wood\"}]},"
                         "{\"id\":\"mill\",\"piece\":\"mill\",\"cost\":[{\"item\":\"plank\"}]}]}\n");
            std::fclose(w);
        }
        engine::player::RecipeTable st;
        const bool st_refused = !st.load(rp, it, e);
        check(st_refused, "a station nothing can build in time is REFUSED");
        std::fprintf(f, "       %s\n", e.c_str());
        // ...and the shipping table passes it, which is the thing a
        // designer breaks by accident.
        engine::player::ItemTable si;
        engine::player::RecipeTable sr;
        std::string se;
        const bool ship = si.load("game/data/items.json", se) &&
                          sr.load("game/data/recipes.json", si, se);
        check(ship, "game/data/recipes.json is reachable as it ships");
        if (!ship) std::fprintf(f, "       %s\n", se.c_str());
    }

    // --- B: the file watch --------------------------------------------------
    std::fprintf(f, "\nB. the watch: only what MOVED is reloaded\n");
    {
        engine::FileWatch w;
        const char* a = "build/reload_watch_a.txt";
        const char* b = "build/reload_watch_b.txt";
        auto put = [](const char* p, const char* s) {
            if (FILE* h = std::fopen(p, "wb")) { std::fwrite(s, 1, std::strlen(s), h); std::fclose(h); }
        };
        put(a, "one");
        put(b, "one");
        w.watch("a", a);
        w.watch("b", b);
        check(w.moved("a") && w.moved("b"), "a file never seen counts as moved");
        w.accept("a");
        w.accept("b");
        check(!w.moved("a") && !w.moved("b"), "...and not after accept");
        put(a, "two and longer");
        check(w.moved("a") && !w.moved("b"), "only the edited file moves");
        const std::vector<std::string> keys = w.moved_keys();
        check(keys.size() == 1 && keys[0] == "a", "moved_keys names it, once");
        w.touch_all();
        check(w.moved("a") && w.moved("b"), "touch_all moves everything");
        std::remove(a);
        std::remove(b);
    }

    // --- C: the shipping tables through the window's own path ---------------
    // Live state is set up first, then every key is reloaded with nothing
    // edited: an id-for-id reload of the same table must be the identity.
    std::fprintf(f, "\nC. a reload of the UNCHANGED tables keeps everything\n");
    const engine::SeedGround& wg = g_world.ground();
    {
        // A bag with something in it, a tool in hand, and a hut standing.
        const int wood = g_items.find("wood");
        const int axe = g_items.find("axe");
        check(wood >= 0 && axe >= 0, "the shipping table has wood and an axe");
        g_surv.give(wood, 17);
        const int hand = g_items.find("torch");
        if (hand >= 0) g_surv.give(hand, 1);
        // Equip whatever slot the torch landed in, so `equipped` is live.
        for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
            if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == hand)
                g_surv.use_slot(i);
        const int held_before = int(g_surv.held_items().size());
        const int wood_before = g_surv.inventory().count_of(wood);
        const int equipped_before = g_surv.equipped();
        int known_before = 0;
        for (int i = 0; i < g_recipes.size(); ++i) known_before += g_surv.known(i) ? 1 : 0;

        // A hut of a few pieces on the ground at the spawn.
        size_t placed_before = 0;
        std::string wall_id;
        if (g_build_ok) {
            const int type = g_pieces.find("wood_wall_2x2");
            if (type >= 0) {
                wall_id = g_pieces[type].id;
                for (int k = 0; k < 4; ++k) {
                    const float pos[3] = {g_spawn.x + 2.0f * k, g_spawn.ground, g_spawn.z + 6.0f};
                    const float rot[4] = {0, 0, 0, 1};
                    g_structures.place(type, pos, rot, 0.0);
                }
            }
            placed_before = g_structures.pieces().size();
        }
        // A creature, so a kind index is live across the swap.
        uint32_t mob = 0;
        int mob_kind = -1;
        if (g_creatures_ok && !g_creature_table.kinds.empty()) {
            mob_kind = 0;
            const float at[3] = {g_spawn.x + 10.0f, g_spawn.ground, g_spawn.z};
            mob = g_creatures.spawn_at(mob_kind, at, 0.0f, 0.0);
        }
        const size_t live_before = g_creatures.live().size();
        const UINT pool_before = g_renderer.particles().pool_size();

        // THE RELOAD, through reload_data: nothing on disk has changed, so
        // the watch is told everything has, which is what the first press
        // after a start does anyway.
        watch_data_files();
        g_watch.touch_all();
        std::vector<std::string> lines;
        const double t0 = engine::startup_now_ms();
        const int bad = reload_data(lines);
        const double ms = engine::startup_now_ms() - t0;
        for (size_t i = 0; i < lines.size(); ++i) std::fprintf(f, "       %s\n", lines[i].c_str());
        std::fprintf(f, "       %zu keys in %.0f ms\n", lines.size(), ms);
        check(bad == 0, "every key reloaded");
        check(lines.size() >= 5, "items, pieces, creatures, particles and the scripts all ran");

        check(g_surv.inventory().count_of(wood) == wood_before, "the bag kept its wood");
        check(g_surv.equipped() == equipped_before, "the equipped slot is the same slot");
        check(int(g_surv.held_items().size()) == held_before, "the held set is untouched");
        int known_after = 0;
        for (int i = 0; i < g_recipes.size(); ++i) known_after += g_surv.known(i) ? 1 : 0;
        check(known_after == known_before, "the same recipes are known");
        check(g_structures.pieces().size() == placed_before, "every placed piece came back");
        if (!wall_id.empty() && !g_structures.pieces().empty()) {
            const int t = g_structures.pieces()[0].type;
            check(t >= 0 && t < g_pieces.size() && g_pieces[t].id == wall_id,
                  "...and a piece's TYPE still means the same piece");
        }
        check(g_creatures.live().size() == live_before, "the live creature is still live");
        if (mob) {
            const engine::mobs::Mob* m = g_creatures.find_live(mob);
            check(m && m->kind >= 0 && size_t(m->kind) < g_creature_table.kinds.size(),
                  "...and its kind index is in range");
        }
        check(g_renderer.particles().pool_size() == pool_before, "the particle pool is the size it was");
        check(g_renderer.particles().ready(), "...and the layer is up");
    }

    // --- D: a broken table is REFUSED and the old one stays -----------------
    // The half of this phase that a reload usually ships without.
    std::fprintf(f, "\nD. a table that will not load changes nothing\n");
    {
        const int wood = g_items.find("wood");
        const int items_before = g_items.size();
        const int recipes_before = g_recipes.size();
        const int wood_before = g_surv.inventory().count_of(wood);
        {
            SwappedFile bad_items;
            check(bad_items.put("game/data/items.json", "{ this is not json"), "a broken items.json is in place");
            g_watch.touch_all();
            std::vector<std::string> lines;
            const int nbad = reload_data(lines);
            for (size_t i = 0; i < lines.size(); ++i) std::fprintf(f, "       %s\n", lines[i].c_str());
            check(nbad >= 1, "the reload reports a failure");
            check(g_items.size() == items_before, "the item table is the one it was");
            check(g_recipes.size() == recipes_before, "...and so is the recipe table");
            check(g_surv.inventory().count_of(wood) == wood_before, "...and the bag still has its wood");
            check(g_surv_ok, "...and survival is still on");
        }
        // ...and the good file comes back with the SwappedFile, so a second
        // reload is clean again. That is the recovery a player needs.
        g_watch.touch_all();
        std::vector<std::string> lines;
        const int nbad = reload_data(lines);
        check(nbad == 0, "the fixed file reloads cleanly");
        check(g_items.size() == items_before, "the table is back to its size");
    }

    // --- E: every index MOVES and the bag does not --------------------
    // The remap's own rule, and the one a naive reload gets wrong: a slot
    // holds an INDEX. Done by inserting a row at the FRONT of the item
    // array -- a new id no recipe mentions -- which shifts every existing
    // index by one while every id stays exactly where it was. Removing a
    // row was tried first and is the wrong instrument: the only rows safe
    // to remove are the ones no recipe outputs, and in the shipping table
    // those sit after the item the bag holds, so nothing moved.
    std::fprintf(f, "\nE. every item index MOVES and the bag follows its id\n");
    {
        const int wood_before = g_items.find("wood");
        const int wood_count = g_surv.inventory().count_of(wood_before);
        const int equipped = g_surv.equipped();
        const std::string hand_id =
            engine::player::Inventory::valid(equipped) && !g_surv.inventory().at(equipped).empty()
                ? g_items[g_surv.inventory().at(equipped).item].id
                : std::string();
        std::string text;
        if (FILE* r = std::fopen("game/data/items.json", "rb")) {
            std::fseek(r, 0, SEEK_END);
            const long n = std::ftell(r);
            std::fseek(r, 0, SEEK_SET);
            text.resize(size_t(n));
            if (n > 0 && std::fread(&text[0], 1, size_t(n), r) != size_t(n)) text.clear();
            std::fclose(r);
        }
        const size_t at = text.find("\"items\": [");
        bool did = false;
        if (at != std::string::npos) {
            const size_t ins = at + std::strlen("\"items\": [");
            const std::string probe =
                "\n    {\"id\": \"reload_probe\", \"name\": \"Probe\", \"kind\": \"resource\"},";
            SwappedFile one;
            did = one.put("game/data/items.json", text.substr(0, ins) + probe + text.substr(ins));
            if (did) {
                g_watch.touch_all();
                std::vector<std::string> lines;
                const int nbad = reload_data(lines);
                for (size_t i = 0; i < lines.size(); ++i)
                    if (lines[i].find("items") != std::string::npos)
                        std::fprintf(f, "       %s\n", lines[i].c_str());
                check(nbad == 0, "a table with a row inserted at the front loads");
                const int wood_now = g_items.find("wood");
                std::fprintf(f, "       wood was index %d, is now %d\n", wood_before, wood_now);
                check(wood_now == wood_before + 1, "every index after the insert MOVED by one");
                check(g_surv.inventory().count_of(wood_now) == wood_count,
                      "...and the bag's wood followed its ID, not its index");
                check(g_surv.inventory().count_of(wood_before) != wood_count || wood_count == 0,
                      "...and is NOT where the old index points");
                const bool hand_ok =
                    hand_id.empty() ||
                    (engine::player::Inventory::valid(g_surv.equipped()) &&
                     !g_surv.inventory().at(g_surv.equipped()).empty() &&
                     g_items[g_surv.inventory().at(g_surv.equipped()).item].id == hand_id);
                check(hand_ok, "...and what is in hand is still the same item");
            }
        }
        if (!did) std::fprintf(f, "       (skipped: no items array found)\n");
        // Back to the shipping table, so nothing after this runs on the probe.
        g_watch.touch_all();
        std::vector<std::string> lines;
        check(reload_data(lines) == 0, "the shipping table comes back");
        check(g_items.find("reload_probe") < 0, "...without the probe");
        check(g_items.find("wood") == wood_before, "...and wood is back at its own index");
        check(g_surv.inventory().count_of(g_items.find("wood")) == wood_count,
              "...with the bag's wood still in it");
    }

    // --- F: the same, for PIECE types, which is the hardest path ---------
    // A Placed holds a type INDEX, and a reload of the piece table rebuilds
    // the per-type meshes, the scan rows and the surface cache's atlas as
    // well. Section C cannot see any of that: with the table unchanged the
    // indices are the same, so "a piece's type still means the same piece"
    // would pass with the remap deleted. Here a row is inserted at the
    // FRONT, every type index after it moves, and the hut standing must
    // come back as the same pieces in the same places.
    std::fprintf(f, "\nF. every piece type index MOVES and the hut does not\n");
    if (g_build_ok && !g_structures.pieces().empty()) {
        const int wall_before = g_pieces.find("wood_wall_2x2");
        const size_t placed = g_structures.pieces().size();
        // What is standing, by id and position, before anything moves.
        std::vector<std::string> ids;
        std::vector<float> at;
        for (size_t i = 0; i < g_structures.pieces().size(); ++i) {
            const engine::build::Placed& q = g_structures.pieces()[i];
            ids.push_back(g_pieces[q.type].id);
            at.push_back(q.pos[0]);
            at.push_back(q.pos[1]);
            at.push_back(q.pos[2]);
        }
        std::string text;
        if (FILE* r = std::fopen("game/data/pieces.json", "rb")) {
            std::fseek(r, 0, SEEK_END);
            const long n = std::ftell(r);
            std::fseek(r, 0, SEEK_SET);
            text.resize(size_t(n));
            if (n > 0 && std::fread(&text[0], 1, size_t(n), r) != size_t(n)) text.clear();
            std::fclose(r);
        }
        const size_t pa = text.find("\"pieces\": [");
        bool did = false;
        if (pa != std::string::npos) {
            const size_t ins = pa + std::strlen("\"pieces\": [");
            const std::string probe =
                "\n    {\"id\": \"reload_probe_piece\", \"material\": \"wood\","
                " \"name\": \"Probe\", \"category\": \"walls\","
                " \"shape\": {\"kind\": \"wall\", \"w\": 1.0, \"h\": 1.0, \"thickness\": 0.12},"
                " \"colour\": \"#7a5230\", \"health\": 200},";
            SwappedFile one;
            did = one.put("game/data/pieces.json", text.substr(0, ins) + probe + text.substr(ins));
            if (did) {
                g_watch.touch_all();
                std::vector<std::string> lines;
                const int nbad = reload_data(lines);
                for (size_t i = 0; i < lines.size(); ++i)
                    if (lines[i].find("pieces") != std::string::npos)
                        std::fprintf(f, "       %s\n", lines[i].c_str());
                check(nbad == 0, "a piece table with a row inserted at the front loads");
                const int wall_now = g_pieces.find("wood_wall_2x2");
                std::fprintf(f, "       wood_wall_2x2 was type %d, is now %d\n", wall_before, wall_now);
                check(wall_now == wall_before + 1, "every type index after the insert MOVED by one");
                check(g_structures.pieces().size() == placed, "every placed piece is still standing");
                bool same = g_structures.pieces().size() == placed;
                for (size_t i = 0; same && i < ids.size(); ++i) {
                    const engine::build::Placed& q = g_structures.pieces()[i];
                    same = q.type >= 0 && q.type < g_pieces.size() && g_pieces[q.type].id == ids[i] &&
                           std::fabs(q.pos[0] - at[i * 3 + 0]) < 1e-3f &&
                           std::fabs(q.pos[1] - at[i * 3 + 1]) < 1e-3f &&
                           std::fabs(q.pos[2] - at[i * 3 + 2]) < 1e-3f;
                }
                check(same, "...each the same piece in the same place, by id");
                // One body per build cell, as phase 2 asserts: the collision
                // is derived from the map and has to have been rebuilt.
                check(g_structures.cells() > 0, "the merged collision came back");
            }
        }
        if (!did) std::fprintf(f, "       (skipped: no pieces array found)\n");
        g_watch.touch_all();
        std::vector<std::string> lines;
        check(reload_data(lines) == 0, "the shipping piece table comes back");
        check(g_pieces.find("reload_probe_piece") < 0, "...without the probe");
        check(g_pieces.find("wood_wall_2x2") == wall_before, "...and the wall is back at its own type");
        check(g_structures.pieces().size() == placed, "...with the hut still standing");
    } else {
        std::fprintf(f, "       (skipped: no building)\n");
    }

    std::fprintf(f, "\n%s: %d failure%s\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

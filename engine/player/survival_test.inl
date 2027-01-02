// --survival-test: the player's rules and the forage layer, headless.
// build/survival_test.txt says PASS or FAIL per check; the run's exit code
// is the number of failures. Three parts:
//   A. the rules (engine/player/survival.h) on a TEST item table it writes
//      itself (build/survival_test_items.json: four foods and an axe), so a
//      retuned items.json moves nothing here;
//   B. the shipping seed's forage round the spawn: streamed, the nearest
//      plant picked, ripe again exactly regrow_days later, picks saved and
//      loaded;
//   C. stills: that plant before and after the pick (build/forage_ripe.bmp,
//      build/forage_picked.bmp), and the HUD and the inventory over the
//      world with a few foods eaten (build/survival_hud.bmp,
//      build/survival_inventory.bmp).
int run_survival_test(const engine::TestRun& args) {
    const HWND hwnd = args.hwnd;
    using namespace engine::player;
    std::remove("build/survival_test.txt");
    FILE* f = std::fopen("build/survival_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    auto num = [](const char* fmt, double a, double b = 0.0, double c = 0.0) {
        char buf[200];
        std::snprintf(buf, sizeof buf, fmt, a, b, c);
        return std::string(buf);
    };
    auto close_to = [](double a, double b, double tol) { return std::fabs(a - b) <= tol; };

    // --- A. the rules -----------------------------------------------------
    std::fprintf(f, "A. the rules, on build/survival_test_items.json\n");
    {
        FILE* jf = std::fopen("build/survival_test_items.json", "w");
        std::fprintf(jf, "{\"player\": {\"base_health\": 25, \"base_stamina\": 50, \"regen_interval_s\": 10, "
                         "\"stamina_regen\": 6, \"stamina_regen_delay_s\": 1, \"sprint_drain\": 10, \"swim_drain\": 6, "
                         "\"jump_cost\": 10, \"drown_damage\": 5, \"fall_safe_m\": 4, \"fall_lethal_m\": 20, "
                         "\"fall_max_damage\": 100, \"food_slots\": 3, \"food_decay_power\": 0.3, \"food_refresh_at\": 0.5, "
                         "\"breath_s\": 20, \"dive_breath_s\": 100, \"breath_refill\": 5,\n"
                         "  \"dodge\": {\"jog_m\": 4, \"time_s\": 0.6},\n"
                         "  \"loads\": [{\"name\": \"light\", \"to_kg\": 6}, {\"name\": \"medium\", \"to_kg\": 14, \"speed\": 0.9, \"regen\": 0.5}, "
                         "{\"name\": \"heavy\", \"speed\": 0.8, \"regen\": 0.25, \"dodge\": {\"jog_m\": 3}}]},\n"
                         " \"clock\": {\"day_length_min\": 30},\n"
                         " \"capabilities\": {\"dive\": \"you can dive\", \"grapple\": \"you can climb\"},\n"
                         " \"start\": [{\"item\": \"axe\", \"slot\": 0}],\n"
                         " \"items\": [\n"
                         "  {\"id\": \"a\", \"name\": \"A\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 10, \"stamina\": 20, \"regen\": 2, \"duration_s\": 100}},\n"
                         "  {\"id\": \"b\", \"name\": \"B\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 20, \"stamina\": 10, \"regen\": 1, \"duration_s\": 200}},\n"
                         "  {\"id\": \"c\", \"name\": \"C\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 5, \"stamina\": 5, \"regen\": 1, \"duration_s\": 50}},\n"
                         "  {\"id\": \"d\", \"name\": \"D\", \"kind\": \"food\", \"stack\": 50, \"food\": {\"health\": 8, \"stamina\": 8, \"regen\": 1, \"duration_s\": 100}},\n"
                         "  {\"id\": \"axe\", \"name\": \"Axe\", \"kind\": \"tool\", \"use\": \"axe\"},\n"
                         "  {\"id\": \"light\", \"name\": \"Light\", \"kind\": \"wear\", \"wear\": {\"slot\": \"chest\", \"armor\": 1, \"weight_kg\": 2}},\n"
                         "  {\"id\": \"heavy\", \"name\": \"Heavy\", \"kind\": \"wear\", \"wear\": {\"slot\": \"chest\", \"armor\": 6, \"weight_kg\": 14, \"noise_db\": 4}},\n"
                         "  {\"id\": \"hat\", \"name\": \"Hat\", \"kind\": \"wear\", \"wear\": {\"slot\": \"head\", \"armor\": 2, \"weight_kg\": 5, \"noise_db\": 1}},\n"
                         "  {\"id\": \"boot\", \"name\": \"Boot\", \"kind\": \"wear\", \"wear\": {\"slot\": \"feet\", \"armor\": 0.25, \"weight_kg\": 1}},\n"
                         "  {\"id\": \"salve\", \"name\": \"Salve\", \"kind\": \"remedy\", \"stack\": 20, \"remedy\": {\"heal_s\": 1, \"duration_s\": 30}},\n"
                         "  {\"id\": \"gift\", \"name\": \"Gift\", \"stack\": 1, \"grants\": [\"dive\"]}\n"
                         " ]}\n");
        std::fclose(jf);
        ItemTable T;
        std::string err;
        const bool loaded = T.load("build/survival_test_items.json", err);
        check(loaded, "test table loads " + err);
        if (!loaded) { std::fclose(f); return 1; }
        const int A = T.find("a"), B = T.find("b"), C = T.find("c"), D = T.find("d"), AXE = T.find("axe");
        Survival s;
        s.init(&T);
        engine::progress::WorldClock day;
        day.set_day_length(T.day_length_s);
        day.set(8.0 * 3600.0);
        s.set_clock(&day);
        s.new_character();
        Motion idle;
        auto run = [&](float secs, const Motion& m) {
            for (float t = 0.0f; t < secs - 1e-4f; t += 0.1f) {
                day.run((std::min)(0.1f, secs - t));
                s.update((std::min)(0.1f, secs - t), m);
            }
        };
        check(s.health() == 25.0f && s.max_health() == 25.0f && s.stamina() == 50.0f, "a new game: 25 health, 50 stamina");
        check(s.inventory().at(0).item == AXE, "the axe starts in slot 1");
        check(day.day() == 1 && close_to(day.hour(), 8.0, 1e-3), "day 1, 08:00: a new character does not move it");
        s.give(A, 3);
        check(s.inventory().at(1).item == A && s.inventory().at(1).count == 3, "three A land in slot 2 (the first free)");
        s.use_slot(1);
        check(s.foods().size() == 1 && close_to(s.max_health(), 35, 1e-3) && close_to(s.health(), 35, 1e-3) &&
              close_to(s.stamina(), 70, 1e-3) && s.inventory().at(1).count == 2,
              num("eating A: max health %.1f (35), stamina %.1f (70), two left", s.max_health(), s.stamina()));
        s.use_slot(1);
        check(s.foods().size() == 1 && s.inventory().at(1).count == 2, "A again at full time: refused, none eaten");
        run(51.0f, idle);
        {
            const float v = s.food_value(s.foods()[0]);
            check(close_to(v, std::pow(0.49, 0.3), 2e-3) && close_to(s.max_health(), 25 + 10 * v, 1e-3),
                  num("51 s of 100: value %.3f ((0.49)^0.3 = %.3f), max health %.2f", v, std::pow(0.49, 0.3), s.max_health()));
            check(close_to(day.day(), 1, 0) && close_to(day.hour(), 8.0 + 51.0 * 48.0 / 3600.0, 1e-3),
                  num("the clock ran 48x: %.4f h (%.4f)", day.hour(), 8.0 + 51.0 * 48.0 / 3600.0));
        }
        s.use_slot(1);
        check(s.foods().size() == 1 && close_to(s.food_share(s.foods()[0]), 1.0, 1e-4) && s.inventory().at(1).count == 1,
              "A again under half its time: refreshed");
        s.give(B, 2);
        s.give(C, 2);
        s.give(D, 2);
        s.eat(B);
        s.use_slot(s.inventory().at(3).item == C ? 3 : 4);
        check(s.foods().size() == 3, num("A, B, C eaten: %.0f foods", double(s.foods().size())));
        check(s.eat(D) == EatResult::TooFull, "D with three foods all over half: too full");
        run(30.0f, idle);
        {
            const EatResult r = s.eat(D);
            bool has_c = false, has_d = false;
            for (const ActiveFood& a : s.foods()) { has_c |= a.item == C; has_d |= a.item == D; }
            check(r == EatResult::Replaced && !has_c && has_d && s.foods().size() == 3,
                  "30 s on, C is under half: D replaces it");
        }
        run(101.0f, idle);
        check(s.foods().size() == 1 && s.foods()[0].item == B, num("101 s later A and D have worn off, B is left (%.0f foods)", double(s.foods().size())));
        bool wore = false;
        for (const std::string& m : s.take_messages()) wore |= m.find("wore off") != std::string::npos;
        check(wore, "a food wearing off says so");
        {
            s.damage(15.0f);
            const float h0 = s.health();
            run(10.0f, idle);
            check(close_to(s.health() - h0, 1.0, 1e-3), num("10 s with B: +%.2f health (B's regen 1)", s.health() - h0));
        }
        {
            run(5.0f, idle);
            const float st0 = s.max_stamina();
            check(close_to(s.stamina(), st0, 1e-3), "stamina fills to its max at rest");
            s.spend(10.0f);
            const float a = s.stamina();
            run(0.5f, idle);
            const float b = s.stamina();
            run(1.0f, idle);
            check(close_to(b, a, 1e-4) && s.stamina() > b + 2.0f,
                  num("after a spend: %.2f held for the delay, then %.2f", b, s.stamina()));
            Motion sprint;
            sprint.body = true; sprint.moving = true; sprint.sprinting = true; sprint.grounded = true;
            const float c = s.stamina();
            run(1.0f, sprint);
            check(close_to(c - s.stamina(), 10.0, 0.05), num("a second of sprint: -%.2f (10)", c - s.stamina()));
            run(20.0f, sprint);
            check(s.stamina() == 0.0f && !s.can_sprint() && !s.spend(10.0f), "sprinted out: 0, no sprint, no jump");
            Motion swim;
            swim.body = true; swim.moving = true; swim.swimming = true; swim.in_water = true;
            const float h0 = s.health();
            run(2.0f, swim);
            // One regeneration tick (B's +1) can fall inside the two seconds.
            const float lost = h0 - s.health();
            check((close_to(lost, 10.0, 0.05) || close_to(lost, 9.0, 0.05)) && s.stamina() == 0.0f,
                  num("2 s swimming with none: -%.2f health (drowning, 5 a second, less a regen tick)", lost));
        }
        {
            run(30.0f, idle);
            auto fall = [&](float from, bool water) {
                Motion g;
                g.body = true; g.grounded = true; g.feet_y = 0.0f;
                s.update(0.016f, g);
                Motion a = g;
                a.grounded = false;
                for (int k = 0; k <= 10; ++k) { a.feet_y = from * float(k) / 10.0f; s.update(0.016f, a); }
                for (int k = 10; k >= 1; --k) { a.feet_y = from * float(k) / 10.0f; s.update(0.016f, a); }
                g.in_water = water;
                g.grounded = !water;
                s.update(0.016f, g);
            };
            const float h0 = s.health();
            fall(7.0f, false);
            check(close_to(s.last_fall(), 7.0, 0.2) && close_to(s.last_fall_damage(), 18.75, 1.5) &&
                      close_to(h0 - s.health(), s.last_fall_damage(), 0.2) && !s.dead(),
                  num("a 7 m fall: %.1f m, %.1f damage (18.75), health %.1f", s.last_fall(), s.last_fall_damage(), s.health()));
            const float h1 = s.health();
            fall(15.0f, true);
            check(close_to(s.health(), h1, 0.2), "15 m into water: no damage");
            fall(30.0f, false);
            check(s.dead(), "30 m onto ground: dead");
            s.respawn();
            check(!s.dead() && s.health() == 25.0f && s.foods().empty(), "respawned: 25 health, no food");
        }
        {
            s.use_slot(0);
            check(s.hand() == ToolUse::Axe && s.equipped() == 0, "slot 1: the axe in hand");
            s.move_slot(0, 12);
            check(s.equipped() == 12 && s.hand() == ToolUse::Axe, "moving it keeps it in hand");
            s.use_slot(12);
            check(s.hand() == ToolUse::None, "using it again puts it away");
            Inventory& inv = s.inventory();
            const int had = inv.count_of(A);
            const int left = s.give(A, 120);
            check(left == 0 && inv.count_of(A) == had + 120, num("120 more A fit in stacks of 50 (%.0f left over, %.0f had)", left, had));
            int stacks = 0;
            for (int i = 0; i < Inventory::kSlots; ++i) stacks += inv.at(i).item == A ? 1 : 0;
            check(stacks == 3, num("as three stacks (%.0f)", stacks));
            int full = -1, empty = -1;
            for (int i = 0; i < Inventory::kSlots; ++i) {
                if (full < 0 && inv.at(i).item == A && inv.at(i).count == 50) full = i;
                if (empty < 0 && inv.at(i).empty()) empty = i;
            }
            s.split_slot(full, empty);
            check(inv.at(full).count == 25 && inv.at(empty).count == 25, "splitting 50: 25 and 25");
        }
        {
            s.eat(B);
            s.give(D, 3);
            std::string e2;
            const bool saved = s.save("build/survival_test_player.txt", e2);
            Survival r;
            r.init(&T);
            r.new_character();
            const bool loaded2 = r.load("build/survival_test_player.txt", e2);
            bool same = saved && loaded2 && close_to(r.health(), s.health(), 1e-3) && close_to(r.stamina(), s.stamina(), 1e-3) &&
                        r.foods().size() == s.foods().size();
            for (int i = 0; i < Inventory::kSlots && same; ++i)
                same = r.inventory().at(i).item == s.inventory().at(i).item && r.inventory().at(i).count == s.inventory().at(i).count;
            check(same, "a player save loads back as it was " + e2);
            // ...and WITHOUT the clock, which is the world's (ADR-015 decision 10).
            bool has_clock = false;
            if (FILE* pf = std::fopen("build/survival_test_player.txt", "r")) {
                char pl[512];
                while (std::fgets(pl, sizeof pl, pf)) has_clock = has_clock || std::strncmp(pl, "clock", 5) == 0;
                std::fclose(pf);
            } else has_clock = true;
            check(!has_clock, "the character save does not carry the clock (the world's)");
        }

        // --- A1b. clothing: armour, and the stamina it costs ---------------
        std::fprintf(f, "\nA1b. clothing (light: chest 1 armour, 2 kg; heavy: chest 6, 14 kg; hat: head 2, 5 kg; loads to 6 and 14 kg)\n");
        {
            using engine::player::kWearChest;
            using engine::player::kWearHead;
            check(close_to(Survival::armor_reduce(8, 0), 8, 1e-4) && close_to(Survival::armor_reduce(8, 2), 6, 1e-4) &&
                      close_to(Survival::armor_reduce(8, 6), 64.0 / 24.0, 1e-4) &&
                      close_to(Survival::armor_reduce(10, 5), 5, 1e-4) && close_to(Survival::armor_reduce(10, 4.999f), 5.001, 1e-3),
                  "Valheim's curve: under half the blow armour comes straight off, over it dmg^2 / 4a, and the two "
                  "meet at half (8 vs 2 -> 6, 8 vs 6 -> 2.67, 10 vs 5 -> 5)");
            Survival w;
            w.init(&T);
            w.new_character();
            const int LIGHT = T.find("light"), HEAVY = T.find("heavy"), HAT = T.find("hat");
            check(LIGHT >= 0 && HEAVY >= 0 && HAT >= 0 && T[HEAVY].kind == engine::player::ItemKind::Wear &&
                      T[HEAVY].wear.slot == kWearChest && T[HEAVY].stack == 1,
                  "the table's garments load as wear, one to a stack");
            w.give(HEAVY, 1);
            w.give(LIGHT, 1);
            w.give(HAT, 1);
            int sh = -1, sl = -1, st = -1;
            for (int i = 0; i < Inventory::kSlots; ++i) {
                if (w.inventory().at(i).empty()) continue;
                if (w.inventory().at(i).item == HEAVY) sh = i;
                if (w.inventory().at(i).item == LIGHT) sl = i;
                if (w.inventory().at(i).item == HAT) st = i;
            }
            check(w.armor() == 0.0f && w.worn_kg() == 0.0f && w.load().name == "light" && w.worn(kWearChest) < 0,
                  "carried is not worn: armour 0, no weight, a light load");
            // Stamina back over a second, past the delay, at the load worn.
            auto back = [&]() {
                Motion still;
                w.drain(1000.0f);
                for (int i = 0; i < 11; ++i) w.update(0.1f, still);
                const float a = w.stamina();
                for (int i = 0; i < 10; ++i) w.update(0.1f, still);
                return w.stamina() - a;
            };
            check(close_to(back(), 6.0, 1e-2), "light: 6 stamina back a second");
            w.use_slot(sh);
            char b2[200];
            std::snprintf(b2, sizeof b2, "put on the heavy one: on the chest and OUT of the bag, armour %.1f, %.0f kg, a %s load",
                          w.armor(), w.worn_kg(), w.load().name.c_str());
            check(w.worn(kWearChest) == HEAVY && w.inventory().count_of(HEAVY) == 0 && w.inventory().at(sh).empty() && close_to(w.armor(), 6, 1e-4) && w.load().name == "medium" && w.load().speed == 0.9f, b2);
            check(close_to(back(), 3.0, 1e-2), "on the line is still medium: half the stamina back");
            for (int i = 0; i < 100; ++i) w.update(0.1f, Motion());
            const float s0 = w.stamina();
            check(w.spend(10.0f) && close_to(s0 - w.stamina(), 10.0, 1e-3), "a 10-stamina action still costs 10 in it");
            w.use_slot(st);
            check(w.load().name == "heavy" && close_to(back(), 1.5, 1e-2) && w.load().dodge.jog_m == 3.0f && w.load().dodge.time_s == 0.6f &&
                      T.tuning.loads[1].dodge.jog_m == 4.0f && close_to(w.worn_noise(), 5, 1e-4),
                  "the hat with it: heavy, a quarter back, its dodge the common one but for what it changes, 5 dB");
            w.take_off(kWearHead);
            check(w.worn(kWearHead) < 0 && w.inventory().count_of(HAT) == 1, "the hat off: back in the bag");
            w.use_slot(sl);
            check(w.worn(kWearChest) == LIGHT && w.inventory().at(sl).item == HEAVY && w.inventory().count_of(LIGHT) == 0 && close_to(w.armor(), 1, 1e-4) && w.load().name == "light",
                  "putting on the light one leaves the heavy in the slot it came from (one garment a part)");
            for (int i = 0; i < Inventory::kSlots; ++i) if (w.inventory().at(i).item == HAT) st = i;
            w.use_slot(st);
            check(w.worn(kWearHead) == HAT && close_to(w.armor(), 3, 1e-4) && w.load().name == "medium",
                  "a hat on top: armour 3, 7 kg, medium");
            {
                // Feet are a part like the rest, through a save too.
                Survival v;
                v.init(&T);
                v.new_character();
                const char* ids[] = {"hat", "light", "boot"};
                for (const char* id : ids) {
                    v.give(T.find(id), 1);
                    for (int i = 0; i < Inventory::kSlots; ++i) if (v.inventory().at(i).item == T.find(id)) v.use_slot(i);
                }
                check(v.worn(engine::player::kWearFeet) >= 0 && close_to(v.armor(), 3.25, 1e-4) && close_to(v.worn_kg(), 8, 1e-4),
                      "a hat, a chest and boots at once: armour 3.25, 8 kg");
                std::string e5;
                v.save("build/survival_test_worn5.txt", e5);
                Survival u;
                u.init(&T);
                u.new_character();
                check(u.load("build/survival_test_worn5.txt", e5) && u.worn(engine::player::kWearFeet) == v.worn(engine::player::kWearFeet) && close_to(u.armor(), 3.25, 1e-4),
                      "and all of it back through a save " + e5);
            }
            const float h0 = w.health();
            const float took = w.hit(8.0f);
            check(close_to(took, 5, 1e-4) && close_to(h0 - w.health(), 5, 1e-4), "an 8-point blow through armour 3 takes 5");
            {
                // A full bag: a swap still fits, taking off does not, and loses nothing.
                Survival v = w;
                for (int i = 0; i < Inventory::kSlots; ++i) if (v.inventory().at(i).empty()) v.inventory().add_at(i, HAT, 1);
                const std::string no = v.take_off(kWearChest);
                check(no == "Your inventory is full" && v.worn(kWearChest) == LIGHT, "with the bag full it stays on: " + no);
                v.use_slot(sl);
                check(v.worn(kWearChest) == HEAVY && v.inventory().at(sl).item == LIGHT, "... and a change of clothes still fits");
                const int bag_hats = v.inventory().count_of(HAT);
                int bag = 0, all = 0, hats = 0, heavies = 0;
                for (int i = 0; i < Inventory::kSlots; ++i) bag += v.inventory().at(i).count;
                for (const auto& g : v.strip_inventory()) {
                    all += g.count;
                    if (g.item == "hat") hats += g.count;
                    if (g.item == "heavy") heavies += g.count;
                }
                check(all == bag + 2 && hats == bag_hats + 1 && heavies == 1 && v.worn(kWearHead) < 0 && v.worn(kWearChest) < 0,
                      "a grave holds the bag and what was worn, nothing twice");
            }
            {
                // A save from when worn things were bag slots, marked.
                if (FILE* old = std::fopen("build/survival_test_oldworn.txt", "w")) {
                    std::fprintf(old, "player 1\nhealth 20\nequipped -1\nworn 0 5\nworn 1 9\nworn 2 3\nslot 5 hat 1\nslot 9 light 1\nslot 3 heavy 1\n");
                    std::fclose(old);
                }
                Survival o;
                o.init(&T);
                o.new_character();
                std::string eo;
                check(o.load("build/survival_test_oldworn.txt", eo) && o.worn(kWearHead) == HAT && o.worn(kWearChest) == LIGHT && o.inventory().at(5).empty() &&
                          o.inventory().at(9).empty() && o.worn(engine::player::kWearLegs) < 0 && o.inventory().at(3).item == HEAVY,
                      "an older save's marked clothes move out of the bag; a mark on the wrong part stays in it " + eo);
            }
            std::string e3;
            const bool saved3 = w.save("build/survival_test_worn.txt", e3);
            Survival r3;
            r3.init(&T);
            r3.new_character();
            const bool loaded3 = r3.load("build/survival_test_worn.txt", e3);
            check(saved3 && loaded3 && r3.worn(kWearHead) == HAT && r3.worn(kWearChest) == LIGHT && r3.inventory().count_of(HAT) == 0 && r3.inventory().count_of(HEAVY) == 1 && close_to(r3.armor(), 3, 1e-4),
                  "what is worn comes back through a save " + e3);
            // What it SHOWS is apart from what it wears, and moves no number.
            const float a0 = w.armor(), p0 = w.poise_max();
            check(w.shown(kWearHead) == HAT && w.set_look(kWearHead, "-") && w.shown(kWearHead) == -1 && w.worn(kWearHead) == HAT &&
                      w.armor() == a0 && w.poise_max() == p0,
                  "the hat hidden: nothing to draw, still worn, armour and poise as they were");
            check(w.set_look(kWearChest, "heavy") && w.shown(kWearChest) == HEAVY && w.armor() == a0, "the light one showing the heavy's look: only the look");
            check(!w.set_look(kWearChest, "hat") && !w.set_look(kWearChest, "nothing") && w.look(kWearChest) == "heavy",
                  "a hat is no look for a chest, nor is an id the table has not got");
            const bool saved4 = w.save("build/survival_test_worn.txt", e3);
            r3.new_character();
            const bool fresh = r3.look(kWearHead).empty() && r3.look(kWearChest).empty();
            const bool loaded4 = r3.load("build/survival_test_worn.txt", e3);
            check(saved4 && loaded4 && fresh && r3.look(kWearHead) == "-" && r3.shown(kWearHead) == -1 && r3.shown(kWearChest) == HEAVY,
                  "both come back through a save, and a new character has neither");
            w.set_look(kWearHead, "");
            check(w.shown(kWearHead) == HAT, "shown again");
            w.set_look(kWearHead, "-");
            w.take_off(kWearChest);
            check(w.worn(kWearChest) < 0 && close_to(w.armor(), 2, 1e-4), "taken off");
            check(w.shown(kWearChest) == -1, "... and a look over nothing shows nothing");
            w.strip_inventory();
            check(w.look(kWearHead) == "-", "a death leaves the choice alone");
            check(w.worn(kWearHead) < 0 && w.armor() == 0.0f, "a death's grave takes what was worn with everything else");
            // Tables that must not load.
            const struct { const char* what; const char* json; } bad[] = {
                {"the old stamina_cost", "{\"items\": [{\"id\": \"x\", \"name\": \"X\", \"kind\": \"wear\", \"wear\": {\"slot\": \"head\", \"stamina_cost\": 0.1}}]}"},
                {"loads out of order", "{\"player\": {\"loads\": [{\"name\": \"a\", \"to_kg\": 9}, {\"name\": \"b\", \"to_kg\": 5}, {\"name\": \"c\"}]}, \"items\": []}"},
                {"a last load with a limit", "{\"player\": {\"loads\": [{\"name\": \"a\", \"to_kg\": 9}]}, \"items\": []}"}};
            for (const auto& b : bad) {
                FILE* bf = std::fopen("build/survival_test_bad.json", "w");
                std::fputs(b.json, bf);
                std::fclose(bf);
                ItemTable X;
                std::string why;
                const bool took_it = X.load("build/survival_test_bad.json", why);
                check(!took_it && !why.empty(), std::string("refused, ") + b.what + ": " + why);
            }
        }
    }

    // --- A1d. a remedy: healing over time, until a blow (items.json `remedy`) ---
    std::fprintf(f, "\nA1d. a remedy (1 a second for 30 s, until a blow)\n");
    {
        ItemTable T;
        std::string err;
        T.load("build/survival_test_items.json", err);
        const int SALVE = T.find("salve");
        check(SALVE >= 0 && T[SALVE].kind == ItemKind::Remedy, "the table's remedy loads");
        Motion idle;
        auto run = [&](Survival& s, float secs, const Motion& m) {
            for (float t = 0.0f; t < secs - 1e-4f; t += 0.1f) s.update((std::min)(0.1f, secs - t), m);
        };
        int at = -1;
        // Somebody at 5 of a most of 55 (B and A eaten), with `n` salves and one at work.
        auto hurt = [&](Survival& s, int n) {
            s.init(&T);
            s.new_character();
            s.eat(T.find("b"));
            s.eat(T.find("a"));
            s.damage(s.health() - 5.0f);
            s.give(SALVE, n);
            for (int i = 0; i < Inventory::kSlots; ++i) if (s.inventory().at(i).item == SALVE && !s.inventory().at(i).empty()) at = i;
            s.use_slot(at);
            s.take_messages();
        };
        {
            Survival s;
            s.init(&T);
            s.new_character();
            s.give(SALVE, 2);
            for (int i = 0; i < Inventory::kSlots; ++i) if (!s.inventory().at(i).empty() && s.inventory().at(i).item == SALVE) at = i;
            const std::string no = s.use_slot(at);
            check(s.remedy().item < 0 && s.inventory().count_of(SALVE) == 2, "unhurt: refused, none used (" + no + ")");
        }
        Survival s;
        hurt(s, 3);
        check(s.remedy().item == SALVE && s.inventory().count_of(SALVE) == 2, "hurt: one used, and at work");
        const float h0 = s.health();
        s.update(0.0f, idle);
        check(s.health() == h0 && s.remedy().time_left == 30.0f, "paused, nothing runs");
        run(s, 9.5f, idle);
        check(close_to(s.health() - h0, 9.5, 1e-2), num("9.5 s: +%.2f health", s.health() - h0));
        const std::string still = s.use_slot(at);
        check(s.inventory().count_of(SALVE) == 2 && close_to(s.remedy().time_left, 20.5, 1e-2), "a second while it is at work: refused, none used (" + still + ")");
        {
            Survival r;
            std::string e;
            const bool ok = s.save("build/survival_test_remedy.txt", e);
            r.init(&T);
            r.new_character();
            check(ok && r.load("build/survival_test_remedy.txt", e) && r.remedy().item == SALVE && close_to(r.remedy().time_left, 20.5, 1e-2), "through a save, its time with it " + e);
            r.new_character();
            check(r.remedy().item < 0, "a new character has none");
        }
        {
            Survival q = s;
            run(q, 40.0f, idle);
            bool told = false;
            for (const std::string& m : q.take_messages()) told = told || m.find("is spent") != std::string::npos;
            // 20.5 more of it, and four ticks of A's and B's regen, 3 each.
            check(q.remedy().item < 0 && told && close_to(q.health() - s.health(), 20.5 + 12.0, 0.1), num("it stops after its 30 s, and says so: +%.1f more, 12 of it the food's", q.health() - s.health()));
        }
        {
            Survival q = s;
            q.damage(2.0f);
            check(q.remedy().item == SALVE, "bleeding and burning (damage, no blow) leave it at work");
            Motion under;
            under.body = true; under.swimming = true; under.in_water = true; under.head_under = true;
            run(q, 21.0f, under);
            Survival w = s;
            for (int i = 0; i < 205 && w.remedy().item >= 0 && w.breath() > 0.0f; ++i) w.update(0.1f, under);
            w.update(0.1f, under);
            check(w.remedy().item == SALVE && w.breath() <= 0.0f, "so does drowning");
        }
        {
            Survival q = s;
            const float was = q.health();
            q.hit(1.0f);
            bool told = false;
            for (const std::string& m : q.take_messages()) told = told || m.find("knocked loose") != std::string::npos;
            check(q.remedy().item < 0 && told && close_to(was - q.health(), 1.0, 1e-3), "any blow, however small, ends it, and it says so");
            const float h = q.health();
            run(q, 0.4f, idle);
            check(close_to(q.health(), h, 1e-3), "... and no more comes of it");
            q.use_slot(at);
            check(q.remedy().item == SALVE && q.inventory().count_of(SALVE) == 1, "... but another can be used at once");
            q.hit(0.0f);
            check(q.remedy().item == SALVE, "a blow of nothing (parried) is no blow");
        }
        {
            Survival q = s;
            Motion g;
            g.body = true; g.grounded = true;
            q.update(0.016f, g);
            g.grounded = false; g.feet_y = 3.0f;
            q.update(0.016f, g);
            g.grounded = true; g.feet_y = 0.0f;
            q.update(0.016f, g);
            const bool low = q.remedy().item == SALVE;
            g.grounded = false; g.feet_y = 6.0f;
            q.update(0.016f, g);
            g.grounded = true; g.feet_y = 0.0f;
            q.update(0.016f, g);
            check(low && q.last_fall_damage() > 0.0f && q.remedy().item < 0, "a 3 m drop leaves it, a fall that hurts ends it");
        }
        {
            Survival q = s;
            q.damage(1000.0f);
            const bool gone = q.dead() && q.remedy().item < 0;
            const std::string dead = q.use_slot(at);
            check(gone && dead.empty() && q.inventory().count_of(SALVE) == 2, "death ends it, and the dead use none");
            q.respawn();
            check(q.remedy().item < 0, "nor is it there on waking");
        }
        {
            Survival q = s;
            q.rest();
            run(q, 1.0f, idle);
            check(q.remedy().item == SALVE && q.health() <= q.max_health() + 1e-3f, "healed meanwhile, it runs on and never past the most");
        }
        FILE* bf = std::fopen("build/survival_test_bad.json", "w");
        std::fputs("{\"items\": [{\"id\": \"x\", \"name\": \"X\", \"kind\": \"remedy\", \"remedy\": {\"heal_s\": 0, \"duration_s\": 5}}]}", bf);
        std::fclose(bf);
        ItemTable X;
        std::string why;
        const bool took = X.load("build/survival_test_bad.json", why);
        check(!took && !why.empty(), "refused, a remedy that heals nothing: " + why);
    }

    // --- A1c. breath, and the capabilities a Gift grants (ADR-015 decision 0) --
    std::fprintf(f, "\nA1c. breath (20 s, 100 s with `dive`, refilled 5x) and capabilities\n");
    {
        ItemTable T;
        std::string err;
        T.load("build/survival_test_items.json", err);
        const int GIFT = T.find("gift");
        Survival w;
        w.init(&T);
        w.new_character();
        Motion under;
        under.body = true;
        under.swimming = true;
        under.in_water = true;
        under.head_under = true;
        Motion above = under;
        above.head_under = false;
        auto run = [&](Survival& s, float secs, const Motion& m) {
            for (float t = 0.0f; t < secs - 1e-4f; t += 0.1f) s.update((std::min)(0.1f, secs - t), m);
        };
        check(close_to(w.max_breath(), 20, 1e-4) && close_to(w.breath(), 20, 1e-4), "a new character holds 20 s of breath");
        check(!w.has_capability("dive") && w.has_capability(""), "and cannot dive (a need of nothing is always met)");
        const float h0 = w.health();
        run(w, 10.0f, under);
        check(close_to(w.breath(), 10, 1e-3) && close_to(w.health(), h0, 1e-4),
              num("10 s with the head under: %.2f s of breath left, no harm", w.breath()));
        run(w, 12.0f, under);
        check(w.breath() == 0.0f && close_to(h0 - w.health(), 10.0, 0.6),
              num("22 s under: out of breath, and 2 s of drowning at 5 a second took %.2f", h0 - w.health()));
        run(w, 2.0f, above);
        check(close_to(w.breath(), 10, 1e-3), num("2 s at the surface brings back %.2f s (5x)", w.breath()));
        const size_t j0 = w.journal().entries().size();
        w.give(GIFT, 1);
        check(w.has_capability("dive") && close_to(w.max_breath(), 100, 1e-4),
              "holding the Gift: `dive`, and 100 s of breath");
        bool toast = false;
        for (size_t i = j0; i < w.journal().entries().size(); ++i)
            toast = toast || w.journal().entries()[i].text.find("you can dive") != std::string::npos;
        check(toast, "the journal says what it gave");
        const std::vector<std::string> caps = w.capabilities();
        check(caps.size() == 1 && caps[0] == "dive", "capabilities() lists dive and nothing else");
        w.inventory().remove(GIFT, 1);
        check(w.has_capability("dive"), "dropping it keeps it: a Gift is HELD (the held set), not carried");
        std::string e2;
        const bool saved = w.save("build/survival_test_breath.txt", e2);
        Survival r;
        r.init(&T);
        r.new_character();
        const bool loaded = r.load("build/survival_test_breath.txt", e2);
        check(saved && loaded && r.has_capability("dive"), "and it comes back through a save " + e2);
        const float rh = r.health();
        check(close_to(r.breath(), 100, 1e-3), "a character loaded holding it comes up with 100 s");
        run(r, 60.0f, under);
        check(close_to(r.breath(), 40, 1e-3) && r.health() >= rh - 1e-3,
              num("with it, a minute under costs no health (%.1f s left)", r.breath()));
        // A grant naming no capability is refused, by name.
        {
            FILE* bf = std::fopen("build/survival_test_badcap.json", "w");
            std::fprintf(bf, "{\"capabilities\": {\"dive\": \"\"}, \"items\": [{\"id\": \"x\", \"name\": \"X\", \"grants\": [\"fly\"]}]}\n");
            std::fclose(bf);
            ItemTable B;
            std::string be;
            const bool refused = !B.load("build/survival_test_badcap.json", be);
            check(refused && be.find("fly") != std::string::npos,
                  "a table granting an unknown capability is refused: " + be);
        }
    }

    // --- A2. stealth and perception (ADR-007) ---------------------------------
    // The default tuning (stealth.h), not items.json's, so retuning the data
    // moves nothing here; and the satyr's numbers from the ADR.
    std::fprintf(f, "\nA2. the player as heard and seen, against the satyr (range 20 m, 34 dB; 50 m, 45 deg)\n");
    {
        namespace pc = engine::perception;
        using engine::player::Stealth;
        using engine::player::StealthInput;
        Stealth st;
        const float kHear = 20.0f, kThr = 34.0f, kView = 50.0f, kCone = 45.0f;
        check(st.gait_level(0.0f, false, false, false) <= pc::kSilent, "standing still is silent");
        check(close_to(st.gait_level(1.4f, true, false, false), 35, 1e-3) &&
                  close_to(st.gait_level(1.4f, false, false, false), 50, 1e-3) &&
                  close_to(st.gait_level(5.0f, false, false, false), 60, 1e-3) &&
                  close_to(st.gait_level(8.0f, false, false, false), 70, 1e-3),
              "gaits: crouch walk 35, walk 50, jog 60, sprint 70 dB");
        check(close_to(st.gait_level(1.4f, false, false, true), 54, 1e-3) &&
                  close_to(st.gait_level(2.0f, false, true, false), 55, 1e-3) &&
                  close_to(st.gait_level(0.0f, false, true, false), 40, 1e-3),
              "wading walk 54, swimming 55, treading water 40 dB");
        // Hearing: inverse square against the threshold, inside the range.
        check(pc::hears(60, 19.9f, kHear, kThr) && !pc::hears(60, 20.5f, kHear, kThr),
              num("a jog is heard to the range's edge: %.1f m", pc::hear_distance(60, kHear, kThr)));
        check(pc::hears(50, 6.0f, kHear, kThr) && !pc::hears(50, 6.6f, kHear, kThr),
              num("a walk is heard to %.2f m (6.31)", pc::hear_distance(50, kHear, kThr)));
        check(pc::hears(35, 1.0f, kHear, kThr) && !pc::hears(35, 1.3f, kHear, kThr),
              num("a crouch walk is heard to %.2f m (1.12)", pc::hear_distance(35, kHear, kThr)));
        check(pc::hears(82, 20.0f, kHear, kThr) && !pc::hears(82, 21.0f, kHear, kThr) && !pc::hears(82, 5.0f, 0.0f, kThr),
              "the axe is heard to the range and no further; a deaf creature hears nothing");
        // Spikes and their decay; no footsteps in the air.
        {
            StealthInput in;
            in.body = true;
            in.grounded = true;
            in.jumped = true;
            st.update(1.0f / 60.0f, in);
            const float j = st.level_db();
            in.jumped = false;
            for (int i = 0; i < 60; ++i) st.update(1.0f / 60.0f, in);
            const float later = st.level_db();
            check(close_to(j, 62, 1e-3) && close_to(later, 32, 0.6),
                  num("a jump 62 dB, a second later %.1f (decays 30 dB/s)", later));
            in.landed_m = 5.0f;
            st.update(1.0f / 60.0f, in);
            check(close_to(st.level_db(), 74, 1e-3), num("landing after 5 m: %.1f dB (64 + 2/m)", st.level_db()));
            for (int i = 0; i < 240; ++i) st.update(1.0f / 60.0f, StealthInput());
            in = StealthInput();
            in.body = true;
            in.grounded = false;
            in.speed = 5.0f;
            st.update(1.0f / 60.0f, in);
            check(st.level_db() <= pc::kSilent, "a jog's footsteps stop in the air");
            {
                // What is worn is heard on every step, and only on a step.
                Stealth q;
                StealthInput w;
                w.body = true;
                w.wear_db = 6.0f;
                q.update(0.1f, w);
                const float still = q.level_db();
                w.speed = 1.4f;
                q.update(0.1f, w);
                const float walk = q.level_db();
                w.crouching = true;
                q.update(0.1f, w);
                const float sneak = q.level_db();
                w.crouching = false;
                w.swimming = true;
                q.update(0.1f, w);
                check(still <= pc::kSilent && close_to(pc::hear_distance(walk, kHear, kThr), 12.6, 0.1) &&
                          close_to(pc::hear_distance(sneak, kHear, kThr), 2.24, 0.05) && close_to(q.level_db(), 55, 1e-3),
                      num("6 dB worn: a walk heard to %.1f m, a crouch walk to %.2f; standing and swimming as they were",
                          pc::hear_distance(walk, kHear, kThr), pc::hear_distance(sneak, kHear, kThr)));
            }
            in.grounded = true;
            in.swung = true;
            st.update(1.0f / 60.0f, in);
            check(close_to(st.level_db(), 82, 1e-3), "a swing of the axe: 82 dB over a jog's 60");
        }
        // Sight.
        check(close_to(st.gait_visibility(0, true, false), 0.35, 1e-4) &&
                  close_to(st.gait_visibility(1.4f, true, false), 0.50, 1e-4) &&
                  close_to(st.gait_visibility(1.4f, false, false), 0.85, 1e-4) &&
                  close_to(st.gait_visibility(8.0f, false, false), 1.0, 1e-4),
              "visibility: crouched 0.35 / 0.5, walking 0.85, sprinting 1");
        const pc::LightCurve lc;
        const float l10 = pc::light_factor(10.0f, 1.0f, lc), l60 = pc::light_factor(60.0f, 1.0f, lc);
        const float lmoon = pc::light_factor(0.19f, 1.0f, lc), lnv = pc::light_factor(0.19f, 100.0f, lc);
        check(pc::light_factor(1e5f, 1.0f, lc) == 1.0f && pc::light_factor(400.0f, 1.0f, lc) == 1.0f &&
                  close_to(l10, 0.59, 0.01) && close_to(l60, 0.79, 0.01) && close_to(lmoon, 0.15, 0.01) &&
                  pc::light_factor(0.001f, 1.0f, lc) == lc.floor,
              num("light: day 1, 10 lx %.2f, torch 60 lx %.2f, moon %.2f, cave the floor", l10, l60, lmoon));
        check(lnv > 0.6f, num("night vision (gain 100) by moonlight: %.2f", lnv));
        const float eye[3] = {0, 1.6f, 0}, fwd[3] = {0, 0, 1};
        auto at = [&](float deg, float d, float out[3]) {
            const float r = deg * 0.017453293f;
            out[0] = std::sin(r) * d; out[1] = 1.2f; out[2] = std::cos(r) * d;
        };
        float p20[3], p25[3], pb[3], p42[3], p43[3];
        at(20, 30, p20); at(25, 30, p25); at(180, 5, pb); at(0, 42, p42); at(0, 43, p43);
        check(pc::sees(eye, fwd, p20, kView, kCone, 1, 1, true) && !pc::sees(eye, fwd, p25, kView, kCone, 1, 1, true) &&
                  !pc::sees(eye, fwd, pb, kView, kCone, 1, 1, true),
              "the 45 degree cone: 20 off seen, 25 off and behind not");
        check(pc::sees(eye, fwd, p42, kView, kCone, 0.85f, 1, true) && !pc::sees(eye, fwd, p43, kView, kCone, 0.85f, 1, true) &&
                  !pc::sees(eye, fwd, p20, kView, kCone, 1, 1, false),
              "a walker by day is seen to 42.5 m; a blocked ray sees nothing");
        check(close_to(pc::sight_range(kView, 0.5f, 1), 25, 1e-3) && close_to(pc::sight_range(kView, 1, lmoon), 7.5, 0.5),
              num("a crouched walker by day: 25 m; a sprinter by moonlight: %.1f m", pc::sight_range(kView, 1, lmoon)));
    }

    // --- B. the world's forage ---------------------------------------------
    std::fprintf(f, "\nB. forage round the spawn (seed %llu)\n", static_cast<unsigned long long>(engine::SeedGround::world_seed));
    engine::Forage& fo = g_world.forage();
    bool have_plant = false;
    worldgen::ForageInstance plant = {};
    double t0 = 14.0 * 3600.0;
    {
        check(g_surv_ok, "game/data/items.json loads");
        check(fo.ready() && fo.species_count() > 0, num("forage species: %.0f", fo.species_count()));
        fo.update({engine::StreamAt{g_spawn.x, g_spawn.z, engine::Forage::kStreamRadius}}, true);
        const std::vector<worldgen::ForageInstance>& ps = fo.plants();
        std::vector<uint32_t> patches;
        int within = 0;
        for (const worldgen::ForageInstance& p : ps) {
            const float dx = p.x - g_spawn.x, dz = p.z - g_spawn.z;
            if (dx * dx + dz * dz > 150.0f * 150.0f) continue;
            ++within;
            const uint32_t cell = p.id & ~(3u << 26);
            if (std::find(patches.begin(), patches.end(), cell) == patches.end()) patches.push_back(cell);
        }
        std::fprintf(f, "      %zu tiles, %zu plants resident; within 150 m of spawn %d plants in %zu patches\n",
                     fo.tiles(), ps.size(), within, patches.size());
        check(within > 0, "some plants within 150 m of the spawn");
        // The nearest PICKED kind (a berry plant): saplings and branches
        // have their own section below.
        float bd = 1e30f;
        for (const worldgen::ForageInstance& p : ps) {
            if (fo.species(p.species).form != engine::Forage::Form::Plant) continue;
            const float dx = p.x - g_spawn.x, dz = p.z - g_spawn.z;
            if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; plant = p; have_plant = true; }
        }
        if (have_plant) {
            const float dx = plant.x - g_spawn.x, dz = plant.z - g_spawn.z;
            std::fprintf(f, "      nearest: %08x (%s, plant %u of its patch) at (%.2f, %.2f, %.2f), %.0f m from spawn\n",
                         plant.id, fo.species(plant.species).name.c_str(), unsigned(plant.plant), plant.x, plant.y, plant.z,
                         std::sqrt(dx * dx + dz * dz));
            const float ge = g_world.edited_density(plant.x, plant.y + 0.05f, plant.z);
            const float gr = g_world.edited_density(plant.x, plant.y - 0.05f, plant.z);
            check(ge <= 0.0f && gr > 0.0f, num("it stands on the ground (density %.3f over, %.3f under)", ge, gr));
        }
        check(have_plant, "a ripe plant to test with");
    }
    if (have_plant) {
        const engine::Forage::Species& sp = fo.species(plant.species);
        const double regrow = double(sp.regrow_days) * 86400.0;
        const int n = fo.pick(plant.id, t0);
        check(n >= sp.yield_min && n <= sp.yield_max, num("picked: %.0f (%.0f to %.0f)", n, sp.yield_min, sp.yield_max));
        check(fo.pick(plant.id, t0) == 0 && !fo.ripe(plant.id, t0), "picked again at once: nothing");
        check(!fo.ripe(plant.id, t0 + regrow - 60.0) && fo.ripe(plant.id, t0 + regrow),
              num("bears again after %.1f game days (%.0f real minutes), not a minute before", sp.regrow_days,
                  regrow / 48.0 / 60.0));
        std::string err;
        const uint64_t fid = g_world.ground().field_id();
        const bool saved = fo.save("build/survival_test_forage.bin", fid, err);
        fo.forget_picks();
        const bool back = fo.ripe(plant.id, t0);
        const bool loaded = fo.load("build/survival_test_forage.bin", fid, err);
        check(saved && back && loaded && !fo.ripe(plant.id, t0), "picks save and load " + err);
        check(!fo.load("build/survival_test_forage.bin", fid ^ 1ull, err), "another world's picks are refused");
        fo.forget_picks();
    }

    // --- B2. wood before the axe: saplings and fallen branches ---------------
    // Through the WINDOW'S OWN PATH: the swing begun with hand_tool() (the
    // FIST, empty hands), flown to its impact and landed by land_swing; the
    // wood it drops picked up by pick_up(), as E does. A test that called
    // Forage::strike itself would prove the layer and not the caller.
    std::fprintf(f, "\nB2. saplings and fallen branches (wood before the axe)\n");
    bool have_sapling = false, have_branch = false;
    worldgen::ForageInstance sapling = {}, branch = {};
    {
        float bs = 1e30f, bb = 1e30f;
        int nsap = 0, nbr = 0;
        for (const worldgen::ForageInstance& p : fo.plants()) {
            const engine::Forage::Form fm = fo.species(p.species).form;
            const float dx = p.x - g_spawn.x, dz = p.z - g_spawn.z, d2 = dx * dx + dz * dz;
            if (fm == engine::Forage::Form::Sapling) {
                if (d2 < 150.0f * 150.0f) ++nsap;
                if (d2 < bs) { bs = d2; sapling = p; have_sapling = true; }
            } else if (fm == engine::Forage::Form::Branch) {
                if (d2 < 150.0f * 150.0f) ++nbr;
                if (d2 < bb) { bb = d2; branch = p; have_branch = true; }
            }
        }
        std::fprintf(f, "      within 150 m of spawn: %d saplings, %d fallen branches; nearest %.0f m and %.0f m\n",
                     nsap, nbr, std::sqrt(bs), std::sqrt(bb));
        check(have_sapling && have_branch, "a sapling and a fallen branch near the spawn");
        // Every branch lies under a tree: within near_trees_m (7) of a trunk.
        if (have_branch) {
            // Layer 8 asked directly: nothing streams trees in this mode.
            const engine::SeedGround& wg = g_world.ground();
            const float tc = wg.table().trees.cell;
            std::vector<worldgen::TreeInstance> ts;
            worldgen::trees_in_cells(wg.world(), wg.params(), wg.table(), int(std::floor((branch.x - 10.0f) / tc)),
                                     int(std::floor((branch.z - 10.0f) / tc)), int(std::floor((branch.x + 10.0f) / tc)) + 1,
                                     int(std::floor((branch.z + 10.0f) / tc)) + 1, ts);
            float trunk_d = 1e30f;
            for (const worldgen::TreeInstance& t : ts) {
                const float dx = t.x - branch.x, dz = t.z - branch.z;
                trunk_d = (std::min)(trunk_d, std::sqrt(dx * dx + dz * dz));
            }
            check(trunk_d <= 7.05f && trunk_d >= 1.35f, num("the branch lies %.2f m from a trunk (1.4 to 7)", trunk_d));
        }
    }
    const int wood = g_items.find("wood");
    if (have_sapling && g_surv_ok && wood >= 0) {
        new_game(14.0f);
        g_world.set_game_time(t0);
        check(g_surv.inventory().count_of(wood) == 0 && bare_handed(), "a new game: no wood, and empty hands");
        // Stand 1.1 m off the sapling at eye height, looking at its stem.
        auto look_at = [&](float px, float py, float pz, float back, float eye_h) {
            const float a = 0.7f;
            g_camera.x = px - std::sin(a) * back;
            g_camera.z = pz - std::cos(a) * back;
            g_camera.y = py + eye_h;
            const float dx = px - g_camera.x, dy = (py + 0.02f) - g_camera.y, dz = pz - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        };
        // A still of it first, standing: 3.5 m off, looking at its middle.
        {
            look_at(sapling.x, sapling.y + 1.0f, sapling.z, 3.5f, 0.6f);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            check(g_renderer.capture(v, "build/forage_sapling.bmp", err), "build/forage_sapling.bmp " + err);
            std::fprintf(f, "      sapling at (%.2f, %.2f, %.2f): --cam %.2f %.2f %.2f %.4f %.4f\n", sapling.x, sapling.y,
                         sapling.z, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch);
        }
        // A sapling's stem at 0.6 of its height; a little lower is within it.
        const engine::Forage::Species& ss = fo.species(sapling.species);
        look_at(sapling.x, sapling.y + 0.9f, sapling.z, 1.1f, 0.6f);
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
        engine::Forage::Hit h;
        const bool aimed = g_world.aim_forage_strike(eye, fwd, eye, g_surv.tuning().fist.reach_m, h);
        check(aimed && h.id == sapling.id, "the crosshair is on the sapling (aim_strike)");
        const bool was_run = g_surv_run;
        g_surv_run = true;
        // NOTHING SAYS a sapling gives wood: the prompt is empty facing one.
        {
            const bool was_cap = g_captured, was_pause = g_paused;
            g_captured = true;
            g_paused = false;
            update_prompt();
            check(g_prompt.empty(), "facing the sapling, no prompt: " + g_prompt);
            g_captured = was_cap;
            g_paused = was_pause;
        }
        const size_t drops_before = g_world.drops().drops().size();
        g_sapling_leaves = 0;
        for (int k = 0; k < ss.strikes + 2; ++k) {
            g_swing.clear();
            check(k > 0 || hand_tool().anim == g_surv.tuning().fist.anim, "empty hands swing the FIST");
            g_swing.begin(hand_tool());
            for (int fr = 0; fr < 60; ++fr)
                if (g_swing.update(1.0f / 60.0f)) { land_swing(float(t0)); break; }
        }
        g_swing.clear();
        g_surv_run = was_run;
        const bool gone = !fo.ripe(sapling.id, t0) && !fo.ripe(sapling.id, t0 + 1000.0 * 86400.0);
        check(gone, num("after %.0f punches the sapling is gone, and never grows back", ss.strikes));
        check(g_sapling_leaves > 0, num("each blow shakes leaves out of its crown: %.0f thrown", g_sapling_leaves));
        // The wood: ONE BRANCH a blow at its foot, each a loose stick worth
        // one wood -- never merged into a pile.
        std::vector<engine::Drops::Drop> sticks;
        for (const engine::Drops::Drop& d : g_world.drops().drops()) {
            const float dx = d.pos[0] - sapling.x, dz = d.pos[2] - sapling.z;
            if (d.item == ss.item && dx * dx + dz * dz < 1.5f * 1.5f) sticks.push_back(d);
        }
        bool all_branch = !sticks.empty();
        int on_ground = 0;
        for (const engine::Drops::Drop& d : sticks) {
            all_branch = all_branch && d.shape == engine::Drops::Shape::Branch && d.count == 1;
            on_ground += d.count;
        }
        check(all_branch && int(sticks.size()) == ss.strikes * ss.yield_min &&
                  g_world.drops().drops().size() == drops_before + sticks.size(),
              num("%.0f branches on the ground at its foot, one wood each, none merged", double(sticks.size())));
        // A still of them, before they are picked up.
        if (!sticks.empty()) {
            look_at(sapling.x, sapling.y, sapling.z, 2.2f, 1.5f);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            check(g_renderer.capture(v, "build/forage_sticks.bmp", err), "build/forage_sticks.bmp " + err);
        }
        // E, at each in turn, through pick_up() as the window does.
        for (const engine::Drops::Drop& d : sticks) {
            look_at(d.pos[0], d.pos[1], d.pos[2], 1.2f, 1.2f);
            pick_up();
            finish_pulls();
        }
        check(g_surv.inventory().count_of(wood) == on_ground && on_ground > 0,
              num("E picks them up one at a time: %.0f wood in the bag", g_surv.inventory().count_of(wood)));
    }
    if (have_branch && g_surv_ok && wood >= 0) {
        const int before = g_surv.inventory().count_of(wood);
        {
            const float a = 0.7f;
            g_camera.x = branch.x - std::sin(a) * 1.2f;
            g_camera.z = branch.z - std::cos(a) * 1.2f;
            g_camera.y = branch.y + 1.2f;
            const float dx = branch.x - g_camera.x, dy = (branch.y + 0.03f) - g_camera.y, dz = branch.z - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        }
        {
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            std::string err;
            check(g_renderer.capture(v, "build/forage_branch.bmp", err), "build/forage_branch.bmp " + err);
            std::fprintf(f, "      branch at (%.2f, %.2f, %.2f): --cam %.2f %.2f %.2f %.4f %.4f\n", branch.x, branch.y,
                         branch.z, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch);
        }
        pick_up();
        const engine::Forage::Species& bs = fo.species(branch.species);
        check(g_surv.inventory().count_of(wood) == before + bs.yield_min && !fo.ripe(branch.id, t0),
              num("E picks up the fallen branch: +%.0f wood", g_surv.inventory().count_of(wood) - before));
        const double regrow = double(bs.regrow_days) * 86400.0;
        check(!fo.ripe(branch.id, t0 + regrow - 60.0) && fo.ripe(branch.id, t0 + regrow),
              num("another lies there %.1f game days later", bs.regrow_days));
        // ... and the recipes that wood teaches: the axe among them.
        const int axe_r = g_recipes.find("axe");
        check(axe_r >= 0 && g_surv.known(axe_r), "holding wood teaches the axe");
        fo.forget_picks();
    }

    // --- B3. stones: picked with E, and gone for good ------------------------
    // Through pick_up() and update_prompt(), the window's own path.
    std::fprintf(f, "\nB3. stones\n");
    {
        bool have_stone = false;
        worldgen::ForageInstance stone = {};
        float bd = 1e30f;
        int nst = 0;
        for (const worldgen::ForageInstance& p : fo.plants()) {
            if (fo.species(p.species).form != engine::Forage::Form::Stone) continue;
            const float dx = p.x - g_spawn.x, dz = p.z - g_spawn.z, d2 = dx * dx + dz * dz;
            if (d2 < 150.0f * 150.0f) ++nst;
            if (d2 < bd) { bd = d2; stone = p; have_stone = true; }
        }
        std::fprintf(f, "      within 150 m of spawn: %d stones; nearest %.0f m\n", nst, std::sqrt(bd));
        check(nst >= 40, num("stones are common: %.0f within 150 m of the spawn (40 or more)", nst));
        const int stone_it = g_items.find("stone");
        check(stone_it >= 0, "items.json lists a stone");
        if (have_stone && stone_it >= 0 && g_surv_ok) {
            const float a = 0.7f;
            g_camera.x = stone.x - std::sin(a) * 1.3f;
            g_camera.z = stone.z - std::cos(a) * 1.3f;
            g_camera.y = stone.y + 1.3f;
            const float dx = stone.x - g_camera.x, dy = (stone.y + 0.05f) - g_camera.y, dz = stone.z - g_camera.z;
            g_camera.yaw = std::atan2(dx, dz);
            g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            {
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                std::string err;
                check(g_renderer.capture(v, "build/forage_stone.bmp", err), "build/forage_stone.bmp " + err);
                std::fprintf(f, "      stone at (%.2f, %.2f, %.2f): --cam %.2f %.2f %.2f %.4f %.4f\n", stone.x, stone.y,
                             stone.z, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch);
            }
            {
                const bool was_cap = g_captured, was_pause = g_paused;
                g_captured = true;
                g_paused = false;
                update_prompt();
                check(g_prompt == "[E] Pick up a stone", "facing it, the prompt says so: " + g_prompt);
                g_captured = was_cap;
                g_paused = was_pause;
            }
            const int before = g_surv.inventory().count_of(stone_it);
            pick_up();
            check(g_surv.inventory().count_of(stone_it) == before + 1, "E picks it up: +1 stone");
            check(!fo.ripe(stone.id, t0) && !fo.ripe(stone.id, t0 + 1000.0 * 86400.0),
                  "...and it never comes back, not in a thousand days");
            const int sa = g_recipes.find("stone_axe"), cf = g_recipes.find("campfire");
            check(sa >= 0 && g_surv.known(sa) && cf >= 0 && g_surv.known(cf),
                  "holding stone and wood teaches the stone axe and the campfire");
            if (sa >= 0)
                check(g_recipes[sa].station == "workbench", "the stone axe is made at a workbench");
            fo.forget_picks();
        }
    }

    // --- B4. a campfire's fuel ------------------------------------------------
    // Burns a wood a game day from the four it was built with, holds ten,
    // goes out and takes its light with it, and E with wood relights it.
    std::fprintf(f, "\nB4. a campfire's fuel\n");
    if (g_build_ok && g_surv_ok && wood >= 0) {
        const int type = g_pieces.find("campfire");
        check(type >= 0 && g_pieces[type].fuelled(), "pieces.json's campfire is fuelled");
        const int cfr = g_recipes.find("campfire");
        check(cfr >= 0 && g_recipes[cfr].station.empty(), "a campfire needs no workbench");
        if (type >= 0 && g_pieces[type].fuelled()) {
            const engine::build::PieceDef& d = g_pieces[type];
            check(d.fuel_start == 4 && d.fuel_max == 10 && d.fuel_per_day == 1.0f && d.fuel_item == "wood",
                  num("4 wood to start, 10 at most, one a day (%.0f, %.0f, %.2f)", d.fuel_start, d.fuel_max, d.fuel_per_day));
            const double day = engine::build::Structures::kFuelDay;
            const float at[3] = {g_spawn.x + 3.0f, g_spawn.ground, g_spawn.z + 3.0f};
            const float rot[4] = {0, 0, 0, 1};
            g_world.set_game_time(t0);
            // Dry, whatever the weather does on the day it is relit: in the rain a
            // fire in the open will not light. The rain has its own checks below.
            const float rain_was = g_world.rain_override();
            g_world.set_rain(0.0f);
            const uint32_t id = g_structures.place(type, at, rot, t0, true);
            check(id != 0, "a campfire goes up");
            build_world_changed();   // as build_place does: the grass under it goes
            auto lit_now = [&](double t) {
                g_world.set_game_time(t);
                g_sim.step_fires(0.0f);
                build_lights_frame();
                return g_piece_light.count(id) > 0;
            };
            check(std::fabs(g_structures.fuel_left(id, t0) - 4.0f) < 1e-3f && lit_now(t0), "lit, with 4 wood in it");
            check(lit_now(t0 + 3.9 * day) && std::fabs(g_structures.fuel_left(id, t0 + 3.9 * day) - 0.1f) < 1e-3f,
                  "3.9 days on: still burning, a tenth of a wood left");
            check(!lit_now(t0 + 4.01 * day) && g_structures.fuel_left(id, t0 + 4.01 * day) == 0.0f,
                  "4 days on: out, and its light has gone with it");
            // E, aimed at it, as the window does.
            const double tout = t0 + 4.5 * day;
            {
                const float a = 0.5f;
                g_camera.x = at[0] - std::sin(a) * 1.6f;
                g_camera.z = at[2] - std::cos(a) * 1.6f;
                g_camera.y = at[1] + 1.5f;
                const float dx = at[0] - g_camera.x, dy = (at[1] + 0.2f) - g_camera.y, dz = at[2] - g_camera.z;
                g_camera.yaw = std::atan2(dx, dz);
                g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
            }
            // Stills of it lit and gone out, from where E is pressed. The
            // out one is taken FIVE times and the last kept: a capture
            // carries the mist's history from the one before, so the first
            // out still glowed where the fire had stood -- under a night
            // exposure, the 7% the history still held after two captures
            // read as a halo (max red 200 against 24 after five).
            for (int k = 0; k < 6; ++k) {
                lit_now(k == 0 ? t0 : tout);
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                std::string err;
                const char* path = k == 0 ? "build/campfire_lit.bmp" : "build/campfire_out.bmp";
                if (k > 0 && k < 5) { g_renderer.capture(v, path, err); continue; }
                check(g_renderer.capture(v, path, err), std::string(path) + " " + err);
            }
            g_world.set_game_time(tout);
            const bool was_cap = g_captured, was_pause = g_paused;
            g_captured = true;
            g_paused = false;
            while (g_surv.inventory().count_of(wood) > 0) g_surv.inventory().remove(wood, 1);
            update_prompt();
            check(g_prompt.find("out") != std::string::npos && g_prompt.find("no wood") != std::string::npos,
                  "out and nothing to feed it: " + g_prompt);
            g_surv.give(wood, 14);
            update_prompt();
            check(g_prompt.rfind("[E] Add wood", 0) == 0, "with wood in the bag: " + g_prompt);
            pick_up();
            check(lit_now(tout) && std::fabs(g_structures.fuel_left(id, tout) - 1.0f) < 1e-3f &&
                      g_surv.inventory().count_of(wood) == 13,
                  "E relights it: 1 wood in, lit, 13 left in the bag");
            for (int k = 0; k < 12; ++k) pick_up();
            check(std::fabs(g_structures.fuel_left(id, tout) - 10.0f) < 1e-3f && g_surv.inventory().count_of(wood) == 4,
                  num("twelve more presses: it holds %.2f (10 at most) and took 9 (%.0f left in the bag)",
                      g_structures.fuel_left(id, tout), g_surv.inventory().count_of(wood)));
            update_prompt();
            check(g_prompt.find("full") != std::string::npos, "full: " + g_prompt);
            g_captured = was_cap;
            g_paused = was_pause;
            // Burning down by the clock, whatever it was doing in between.
            check(std::fabs(g_structures.fuel_left(id, tout + 2.5 * day) - 7.5f) < 1e-3f,
                  "two and a half days later: 7.5 left");
            // A save keeps the fuel; a pre-fuel save loads.
            std::string err;
            bool mm = false;
            const uint64_t fid = g_world.ground().field_id();
            const double before_until = g_structures.find(id)->burns_until;
            const bool saved = g_structures.save("build/survival_test_build.bin", fid, err);
            const bool loaded = g_structures.load("build/survival_test_build.bin", fid, err, mm);
            double after_until = -1.0;
            for (const engine::build::Placed& q : g_structures.pieces())
                if (q.type == type) after_until = q.burns_until;
            check(saved && loaded && after_until == before_until, "the fuel saves and loads " + err);
            // Taken down, the stones come back and only what is unburnt of the wood.
            const engine::player::RecipeDef& r = g_recipes[cfr];
            int stones = -1, woods = -1, fresh = -1, burnt = -1;
            for (size_t c = 0; c < r.cost.size(); ++c) {
                if (r.cost[c].item == "stone") stones = returned_count(r, c, 7.5f);
                if (r.cost[c].item == "wood") { woods = returned_count(r, c, 7.5f); fresh = returned_count(r, c, 4.0f); burnt = returned_count(r, c, 0.0f); }
            }
            check(stones == 4 && woods == 7 && fresh == 4 && burnt == 0,
                  num("taken down: 4 stones, and the unburnt wood (%.0f at 7.5 left, %.0f fresh, %.0f burnt out)", woods, fresh, burnt));
            g_structures.clear();
            build_lights_frame();
            g_world.set_game_time(t0);
            g_world.set_rain(rain_was);

            // RAIN: through the simulation's own step_fires, a thirtieth of a
            // second at a time, in full rain unless said.
            {
                const float rain0 = g_world.rain_override();
                const float need = g_pieces.cover().douse_s;
                // On the ground where it stands: at the spawn's own height a fire
                // 3 m off is buried in a rise, and rock really is over it.
                const float at[3] = {g_spawn.x + 3.0f, g_world.ground_below(g_spawn.x + 3.0f, g_spawn.z + 3.0f, g_spawn.ground + 3.0f),
                                     g_spawn.z + 3.0f};
                uint32_t fid2 = 0;
                auto rain_for = [&](float k, float secs) {
                    g_world.set_rain(k);
                    float t = 0.0f;
                    while (t < secs && !g_structures.find(fid2)->out) { g_sim.step_fires(1.0f / 30.0f); t += 1.0f / 30.0f; }
                    return t;
                };
                auto is_out = [&] { return g_structures.find(fid2)->out; };
                fid2 = g_structures.place(type, at, rot, t0, true);
                rain_for(0.0f, 60.0f);
                check(!is_out(), "a minute of dry weather: the fire in the open burns on");
                rain_for(1.0f, need * 0.6f);
                rain_for(0.0f, 1.0f);
                rain_for(1.0f, need * 0.6f);
                check(!is_out(), "two short showers with a dry spell between: it burns on");
                rain_for(0.0f, 1.0f);
                const float took = rain_for(1.0f, 60.0f);
                build_lights_frame();
                check(is_out() && std::fabs(took - need) < 0.5f && !g_piece_light.count(fid2),
                      num("full rain puts it out in %.1f s (douse_s %.0f), and its light with it", took, need));
                check(std::fabs(g_structures.fuel_left(fid2, t0 + 9.0 * day) - 4.0f) < 1e-3f,
                      "nine days on, its 4 wood is still in it unburnt");
                check(fire_fuel_left(fid2) >= 3.999f, "and taken down it would give it back");
                bool mm2 = false;
                std::string e2;
                g_structures.save("build/survival_test_build.bin", fid, e2);
                g_structures.load("build/survival_test_build.bin", fid, e2, mm2);
                fid2 = g_structures.pieces().empty() ? 0 : g_structures.pieces()[0].id;
                check(fid2 && g_structures.find(fid2)->doused && is_out() &&
                          std::fabs(g_structures.fuel_left(fid2, t0 + 9.0 * day) - 4.0f) < 1e-3f,
                      "saved and loaded: still put out, still 4 wood " + e2);
                // E: not in the rain, then lit again for nothing.
                {
                    const float dx = at[0] - g_camera.x, dy = at[1] + 0.2f - (at[1] + 1.5f), dz = at[2] - g_camera.z;
                    g_camera.y = at[1] + 1.5f;
                    g_camera.yaw = std::atan2(dx, dz);
                    g_camera.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
                }
                g_captured = true;
                g_paused = false;
                const int w0 = g_surv.inventory().count_of(wood);
                update_prompt();
                pick_up();
                check(is_out() && g_prompt.find("will not light") != std::string::npos, "E in the rain: " + g_prompt);
                g_world.set_rain(0.0f);
                update_prompt();
                const std::string pr = g_prompt;
                pick_up();
                check(!is_out() && pr.rfind("[E] Light it again", 0) == 0 && g_surv.inventory().count_of(wood) == w0 &&
                          std::fabs(g_structures.fuel_left(fid2, g_world.game_time()) - 4.0f) < 1e-3f,
                      "E once it is dry, no wood spent: " + pr);
                g_captured = was_cap;
                g_paused = was_pause;
                // Covered as the workbench is, or the world's own: never.
                std::vector<uint32_t> room = test_shelter(at, 3, true);
                rain_for(1.0f, 60.0f);
                check(!is_out(), "under a roof with three walls it burns through a minute of rain");
                test_unshelter(room);
                room = test_shelter(at, 4, false);
                rain_for(1.0f, 60.0f);
                {
                    const engine::build::Placed& fq = *g_structures.find(fid2);
                    const engine::build::Cover cv = cover_of(fq);
                    char cb[160];
                    std::snprintf(cb, sizeof cb, "with four walls and no roof it does not (roof %.0f%%, walls %.0f%%, soaked %.2f, %.2f wood left)",
                                  cv.roof * 100.0f, cv.walls * 100.0f, fq.soak, g_structures.fuel_left(fid2, g_world.game_time()));
                    check(is_out(), cb);
                }
                test_unshelter(room);
                g_structures.relight(fid2, g_world.game_time());
                g_structures.set_world_owned(fid2);
                rain_for(1.0f, 60.0f);
                check(!is_out(), "the world's own fire is never put out");
                // ROCK is cover: a fire on the floor of a dug chamber, and what
                // the measurement costs (rock is the dear half of it).
                const float cave[3] = {at[0] + 14.0f, g_world.ground().height(at[0] + 14.0f, at[2]) - 7.0f, at[2]};
                g_world.dig(cave[0], cave[1], cave[2], 3.0f, -4.0f, 1);
                const float floor_at[3] = {cave[0], g_world.ground_below(cave[0], cave[2], cave[1]), cave[2]};
                fid2 = g_structures.place(type, floor_at, rot, t0, true);
                const double ms0 = engine::startup_now_ms();
                const engine::build::Cover cc = cover_of(*g_structures.find(fid2));
                const double ms = engine::startup_now_ms() - ms0;
                rain_for(1.0f, 60.0f);
                check(cc.ok() && !is_out(), num("in a chamber dug 7 m down it is covered by rock (walls %.0f%%, measured in %.2f ms)",
                                                cc.walls * 100.0, ms));
                g_world.set_rain(rain0);
                g_structures.clear();
                build_lights_frame();
                g_world.set_game_time(t0);
            }
        }
    }

    // --- B5. a drop made late in a world stays put ----------------------------
    // Drops::add never stamped a new drop's spawn time, so it stayed 0 and
    // everything set down after `despawn_days` of game time -- felled wood,
    // a struck sapling's branches, a refund -- was already "expired" and
    // faded out within a second. Every other test runs on day 1, under the
    // threshold, which is how it lived from the first drop to a player's
    // day-five save. Asked here at day six, through add and update as
    // drops_frame calls them.
    std::fprintf(f, "\nB5. a drop made late in a world\n");
    if (g_world.drops().ready()) {
        engine::Drops& D = g_world.drops();
        const double late = 5.0 * 86400.0 + 10.0 * 3600.0;
        const double life = double(g_items.drops.despawn_days) * 86400.0;
        const float at[3] = {g_spawn.x + 3.0f, g_spawn.ground, g_spawn.z + 3.0f};
        const uint32_t id = D.add("wood", 2, at, late);
        auto state = [&](bool& going) {
            for (const engine::Drops::Drop& d : D.drops())
                if (d.id == id) { going = d.going; return true; }
            return false;
        };
        for (int i = 0; i < 120; ++i) D.update(1.0f / 60.0f, late + double(i) / 60.0);
        bool going = true;
        const bool there = state(going);
        std::fprintf(f, "      wood set down at day 6, 2 s later: %s%s\n", there ? "there" : "GONE",
                     there && going ? " (fading)" : "");
        check(there && !going, "wood set down on day 6 is still there 2 s later, not fading");
        // ... and it still goes when its own time is up.
        D.update(1.0f / 60.0f, late + life + 60.0);
        going = false;
        check(state(going) && going, "... and starts to go despawn_days after it was set down");
        for (int i = 0; i < 120; ++i) D.update(1.0f / 60.0f, late + life + 61.0);
    }

    // --- B6. mining: a pick breaks a copper node (ADR-015 decision 5) -------
    // Through the window's own swing (g_swing, land_swing), at the copper
    // node nearest the spawn: an axe rings off it, the horn pick breaks it a
    // chunk at a time, throwing ore, the node drawn smaller until it is gone
    // for good; and the record comes back through a save.
    std::fprintf(f, "\nB6. mining\n");
    if (g_surv_ok && g_renderer.rocks().ready()) {
        const engine::RockRenderer& RR = g_renderer.rocks();
        // Every harvest block against the item table and the capabilities.
        int ores = 0;
        bool items_ok = true, needs_ok = true;
        for (size_t k = 0; k < RR.looks().size(); ++k) {
            const engine::RockKindLook& lk = RR.looks()[k];
            if (lk.item.empty()) continue;
            ++ores;
            if (g_items.find(lk.item) < 0) { items_ok = false; std::fprintf(f, "      no item %s\n", lk.item.c_str()); }
            if (!lk.needs.empty() && !g_items.is_capability(lk.needs)) {
                needs_ok = false;
                std::fprintf(f, "      `needs` %s is no capability\n", lk.needs.c_str());
            }
        }
        check(ores >= 10 && items_ok, num("every ore kind's harvest item is in items.json (%.0f kinds)", ores));
        check(needs_ok, "every ore's `needs` is a capability in items.json");
        const int horn = g_items.find("horn_pick"), cu = g_items.find("copper_ore"), axe = g_items.find("axe");
        check(horn >= 0 && g_items[horn].use == engine::player::ToolUse::Pick && g_items[horn].tool.tier == 1,
              "the horn pick is a tier 1 pick");
        // The copper kind is the one whose harvest is copper ore.
        int cu_kind = -1;
        for (size_t k = 0; k < RR.looks().size(); ++k)
            if (RR.looks()[k].item == "copper_ore") cu_kind = int(k);
        check(cu_kind >= 0 && cu >= 0 && axe >= 0, "a rock kind gives copper ore");
        // The nearest copper node, from the placement itself.
        worldgen::RockInstance node = {};
        bool found = false;
        if (cu_kind >= 0) {
            const engine::SeedGround& W = g_world.ground();
            const float cell = W.table().rocks.kinds[size_t(cu_kind)].cell;
            const int ci = int(std::floor(g_spawn.x / cell)), cj = int(std::floor(g_spawn.z / cell));
            float best = 1e30f;
            for (int ring = 0; ring <= 40 && (!found || float(ring - 1) * cell < std::sqrt(best)); ++ring) {
                std::vector<worldgen::RockInstance> got;
                for (int j = cj - ring; j <= cj + ring; ++j)
                    for (int i = ci - ring; i <= ci + ring; ++i) {
                        if (std::abs(i - ci) != ring && std::abs(j - cj) != ring) continue;
                        worldgen::rocks_in_cells(W.world(), W.params(), W.table(), cu_kind, i, j, i + 1, j + 1, got);
                    }
                for (const worldgen::RockInstance& r : got) {
                    const float dx = r.x - g_spawn.x, dz = r.z - g_spawn.z;
                    if (dx * dx + dz * dz < best) { best = dx * dx + dz * dz; node = r; found = true; }
                }
            }
            std::fprintf(f, "      the nearest copper node: %.0f m from the spawn, %.2f m across, at (%.1f, %.1f, %.1f)\n",
                         std::sqrt(best), node.size, node.x, node.y, node.z);
        }
        check(found, "a copper node within 4.8 km of the spawn");
        if (found) {
            const engine::RockKindLook& lk = RR.looks()[size_t(cu_kind)];
            const float health = engine::Mining::node_health(lk, node.size);
            const int chunks = engine::Mining::node_chunks(lk, node.size);
            int ore_due = 0;
            for (int c = 0; c < chunks; ++c) ore_due += engine::Mining::chunk_yield(lk, node.id, c);
            std::fprintf(f, "      health %.0f, %d chunks, %d ore in it\n", health, chunks, ore_due);
            // Stream the rocks round it.
            engine::RockField& RF = g_world.rock_field();
            for (int i = 0; i < 2000; ++i) {
                RF.update(node.x, node.z, 120.0f);
                if (RF.settled() && i > 2) break;
                Sleep(2);
            }
            auto live = [&](worldgen::RockInstance& out) {
                for (const worldgen::RockInstance& r : RF.rocks())
                    if (r.id == node.id) { out = r; return true; }
                return false;
            };
            worldgen::RockInstance now = {};
            check(live(now) && close_to(now.size, node.size, 1e-4), "it is resident, whole");
            const engine::RockModel& m = RR.model(engine::rock_model(RR.kind_family(node.kind), node.variant));
            // Stand off its face towards the spawn and look at its middle.
            float eye_lift = -1.0e9f;   // most the eye was raised to stand on the ground
            auto aim = [&](const worldgen::RockInstance& r) {
                float dx = g_spawn.x - r.x, dz = g_spawn.z - r.z;
                const float l = std::sqrt(dx * dx + dz * dz);
                dx /= l; dz /= l;
                const float top = r.y + m.height * r.size;
                const float ty = (std::max)(r.ground, r.y) + 0.5f * (top - (std::max)(r.ground, r.y));
                const float off = m.radius * r.size + 0.9f;
                g_camera.x = r.x + dx * off;
                g_camera.z = r.z + dz * off;
                // AN EYE STANDS ON THE GROUND. Half a metre over the node's
                // middle was under the ground beside a node worn down to a
                // metre once v49's micro-relief put hummocks round it, so the
                // swing began inside the hillside and every ray was stopped
                // by the ground (60 swings, one chunk). A standing eye is at
                // least 1.5 m over the edited ground where the player stands.
                const float gy = g_world.ground_below(g_camera.x, g_camera.z, ty + 20.0f);
                g_camera.y = (std::max)(ty + 0.5f, gy + 1.5f);
                eye_lift = (std::max)(eye_lift, gy + 1.5f - (ty + 0.5f));
                const float ax = r.x - g_camera.x, ay = ty - g_camera.y, az = r.z - g_camera.z;
                g_camera.yaw = std::atan2(ax, az);
                g_camera.pitch = std::atan2(ay, std::sqrt(ax * ax + az * az));
            };
            auto ore_lying = [&]() {
                int n = 0;
                for (const engine::Drops::Drop& d : g_world.drops().drops())
                    if (d.item == "copper_ore" && !d.going) n += d.count;
                return n;
            };
            auto give_hand = [&](int item) {
                if (g_surv.inventory().count_of(item) == 0) g_surv.give(item, 1);
                for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                    if (g_surv.inventory().at(i).item == item) {
                        if (g_surv.equipped() != i) g_surv.use_slot(i);
                        break;
                    }
            };
            auto swing = [&]() {
                g_swing.clear();
                g_swing.begin(hand_tool());
                for (int fr = 0; fr < 90; ++fr)
                    if (g_swing.update(1.0f / 60.0f)) { land_swing(float(t0)); break; }
                g_swing.clear();
            };
            const bool was_walk = g_walk, was_run = g_surv_run;
            g_walk = false;     // the eye is the camera (chop_origin)
            g_surv_run = true;  // hand_tool() reads the bag only while survival runs
            aim(now);
            {
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                std::string err;
                check(g_renderer.capture(v, "build/mine_before.bmp", err), "build/mine_before.bmp " + err);
                std::fprintf(f, "      --cam %.2f %.2f %.2f %.4f %.4f\n", g_camera.x, g_camera.y, g_camera.z,
                             g_camera.yaw, g_camera.pitch);
            }
            g_mining.clear();
            const int ore0 = ore_lying();
            const size_t voxels_b6 = g_world.edits().edited_voxels();
            // An axe rings off it, and says what it wants.
            give_hand(axe);
            g_hud_msgs.clear();
            swing();
            const std::string said = g_hud_msgs.empty() ? std::string() : g_hud_msgs.back();
            check(g_mining.taken(node.id) == 0.0f && said.find("pick") != std::string::npos,
                  "an axe takes nothing off it: \"" + said + "\"");
            // A pick of too low a tier rings off it too, and names the pick.
            {
                engine::player::ToolStats weak = g_items[horn].tool;
                weak.tier = 0;
                g_hud_msgs.clear();
                const float at[3] = {now.x, now.y + 0.5f, now.z};
                const float fw[3] = {0.0f, 0.0f, 1.0f};
                const int r0 = strike_ore(now, at, fw, weak, engine::player::ToolUse::Pick, true);
                check(r0 == 2 && g_mining.taken(node.id) == 0.0f &&
                          !g_hud_msgs.empty() && g_hud_msgs.back().find("horn pick") != std::string::npos,
                      "a pick under its tier is refused and the horn pick named: \"" +
                          (g_hud_msgs.empty() ? std::string() : g_hud_msgs.back()) + "\"");
            }
            // A capability it needs, which the miner has not got: the
            // look's `needs` for a moment.
            {
                std::vector<engine::RockKindLook> saved = RR.looks();
                std::vector<engine::RockKindLook> tmp = saved;
                tmp[size_t(cu_kind)].needs = "dive";
                g_renderer.rocks().set_looks(tmp);
                const bool had = g_surv.has_capability("dive");
                const float at[3] = {now.x, now.y + 0.5f, now.z};
                const float fw[3] = {0.0f, 0.0f, 1.0f};
                if (!had) {
                    const int r1 = strike_ore(now, at, fw, g_items[horn].tool, engine::player::ToolUse::Pick, true);
                    check(r1 == 2 && g_mining.taken(node.id) == 0.0f,
                          "a node that needs `dive` refuses a miner without it");
                }
                g_renderer.rocks().set_looks(saved);
            }
            // The horn pick: swing until it is gone.
            give_hand(horn);
            check(g_surv.hand() == engine::player::ToolUse::Pick, "the horn pick is in hand");
            const float xp0 = g_surv.skills().value(g_surv.skill_for(engine::player::Action::Mine));
            const int two = g_surv.skill_id("two_handed");
            const float two0 = g_surv.skills().value(two);
            int swings = 0;
            bool half_shot = false;
            float smallest = now.size;
            const uint64_t chunks0 = g_ore_chunks;
            for (; swings < 60; ++swings) {
                worldgen::RockInstance cur = {};
                if (!live(cur)) break;
                smallest = (std::min)(smallest, cur.size);
                aim(cur);
                swing();
                if (!half_shot && g_mining.left(node.id) < 0.55f && g_mining.left(node.id) > 0.0f) {
                    worldgen::RockInstance h = {};
                    if (live(h)) {
                        aim(h);
                        engine::ViewConstants v = {};
                        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                        std::string err;
                        g_renderer.capture(v, "build/mine_half.bmp", err);
                        half_shot = true;
                    }
                }
            }
            for (int i = 0; i < 120; ++i) g_world.drops().update(1.0f / 60.0f, t0);
            const int ore1 = ore_lying();
            worldgen::RockInstance cur = {};
            const bool gone = !live(cur);
            const int want = int(std::ceil(health / g_items[horn].tool.damage - 1e-3f));
            std::fprintf(f, "      %d swings of the horn pick (%.0f a swing; %d by arithmetic), %d ore thrown, "
                            "drawn down to %.2f m before it went\n",
                         swings, double(g_items[horn].tool.damage), want, ore1 - ore0, smallest);
            std::fprintf(f, "      the eye raised by up to %.2f m to stand on the ground beside the node\n",
                         double((std::max)(eye_lift, 0.0f)));
            check(gone && g_mining.left(node.id) == 0.0f, "the node is worked out: gone from the field");
            check(swings == want, num("it took %.0f swings, health / damage = %.0f", swings, want));
            check(int(g_ore_chunks - chunks0) == chunks && ore1 - ore0 == ore_due,
                  num("%.0f chunks came off it and %.0f ore lies on the ground", double(g_ore_chunks - chunks0), ore1 - ore0));
            check(smallest < node.size * 0.9f, "it was drawn smaller as it broke");
            check(two >= 0 && g_surv.skills().value(two) > two0, "... and two-handed with it");
            check(g_surv.skills().value(g_surv.skill_for(engine::player::Action::Mine)) > xp0,
                  "the swings trained the pick's skill");
            check(half_shot, "build/mine_half.bmp");
            // Recipes: copper ore teaches the furnace; the furnace smelts it.
            g_surv.give(cu, 1);
            g_surv.give(g_items.find("stone"), 1);
            const int fr = g_recipes.find("furnace"), sm = g_recipes.find("smelt_copper");
            check(fr >= 0 && !g_surv.known(fr) && sm >= 0 && !g_surv.known(sm),
                  "copper ore alone teaches neither the furnace nor smelting (ADR-028)");
            g_surv.give(g_items.find("hephaestus_tongs"), 1);
            check(fr >= 0 && g_surv.known(fr) && g_recipes[fr].builds(), "with Hephaestus' tongs it teaches the furnace");
            check(sm >= 0 && g_surv.known(sm) && g_recipes[sm].station == "furnace",
                  "and copper, smelted AT a furnace");
            // Save, clear, load: still gone. Another world's is refused.
            std::string err;
            bool mm = false;
            const uint32_t fid = g_world.ground().field_id();
            const bool saved = g_mining.save("build/survival_test_mined.bin", fid, err);
            g_mining.clear();
            apply_mined();
            check(live(cur), "with the record cleared the node is back");
            const bool loaded = g_mining.load("build/survival_test_mined.bin", fid, err, mm);
            apply_mined();
            check(saved && loaded && !live(cur), "through a save it stays worked out " + err);
            check(!g_mining.load("build/survival_test_mined.bin", fid ^ 1u, err, mm) && mm,
                  "another world's record is refused");
            g_mining.load("build/survival_test_mined.bin", fid, err, mm);
            g_mining.clear();
            apply_mined();
            check(g_world.edits().edited_voxels() == voxels_b6,
                  num("swinging the pick at the node dug no ground (%.0f voxels edited)",
                      double(g_world.edits().edited_voxels() - voxels_b6)));
            g_walk = was_walk;
            g_surv_run = was_run;
        }
    }

    // --- B6b. a clean bite (docs/adr-019) ----------------------------------------
    // The wooden axe on a real tree through land_swing, on swing counts whose roll
    // is known: nothing under 25, double at 25 on the roll, plain off it.
    std::fprintf(f, "\nB6b. a clean bite\n");
    if (g_surv_ok && g_skills_ok) {
        const int axe = g_items.find("axe"), wc = g_surv.skill_for(engine::player::Action::Chop);
        uint32_t tree = 0;
        float base[3] = {}, height = 0.0f, tr = 0.0f, best = 1e30f, dirx = 0.0f, dirz = 0.0f;
        for (const worldgen::TreeInstance& t : g_world.tree_field().standing()) {
            float b[3], h, r;
            int hits;
            if (!g_felling.tree_info(t.id, b, h, r, hits) || g_felling.species_hardness(int(t.species)) > g_items[axe].tool.tier) continue;
            const float d = std::hypot(t.x - g_spawn.x, t.z - g_spawn.z);
            if (float(hits) * g_felling.tuning().chop_damage < 100.0f || d >= best) continue;
            // A level side to stand on, with no other trunk near.
            for (int k = 0; k < 8; ++k) {
                const float a = 0.785398f * float(k), x = t.x + std::sin(a) * (r + 1.4f), z = t.z + std::cos(a) * (r + 1.4f);
                bool ok = std::fabs(g_world.ground().height(x, z) - t.y) < 0.4f;
                for (const worldgen::TreeInstance& o : g_world.tree_field().standing())
                    if (o.id != t.id && std::hypot(o.x - x, o.z - z) < 3.0f) { ok = false; break; }
                if (!ok) continue;
                best = d; tree = t.id; tr = r; dirx = std::sin(a); dirz = std::cos(a);
                std::memcpy(base, b, sizeof base);
                break;
            }
        }
        check(tree != 0 && wc >= 0, "a tree the wooden axe can bite near the spawn");
        if (tree != 0 && wc >= 0) {
            const bool was_walk = g_walk, was_run = g_surv_run;
            g_surv_run = true;          // or the hand holds the reference axe
            const int level0 = g_surv.skills().level(wc);
            g_walk = false;             // the eye is the camera
            if (g_surv.inventory().count_of(axe) == 0) g_surv.give(axe, 1);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (g_surv.inventory().at(i).item == axe && g_surv.equipped() != i) { g_surv.use_slot(i); break; }
            g_camera.x = base[0] + dirx * (tr + 1.4f);
            g_camera.y = base[1] + 1.4f;
            g_camera.z = base[2] + dirz * (tr + 1.4f);
            g_camera.yaw = std::atan2(-dirx, -dirz);
            g_camera.pitch = 0.0f;
            uint64_t lucky = 0, plain = 0;
            for (uint64_t n = 5000; n < 9000 && !(lucky && plain); ++n) {
                const float roll = swing_roll((n + 1) ^ 0xC1EA4B17Eull);
                if (!lucky && roll < 0.05f) lucky = n;
                if (!plain && roll > 0.5f) plain = n;
            }
            const struct { const char* what; int level; bool roll; float mult; } rows[] = {
                {"at 24 on a clean roll", 24, true, 1.0f}, {"at 25 off it", 25, false, 1.0f}, {"at 25 on a clean roll", 25, true, 2.0f}};
            for (const auto& r : rows) {
                g_surv.skills().set(wc, r.level);
                const float want = g_items[axe].tool.damage * (1.0f + 0.006f * float(r.level)) * r.mult;
                const float was = g_felling.tree_damage(tree);
                g_hud_msgs.clear();
                g_swing_count = r.roll ? lucky : plain;
                g_swing.clear();
                g_swing.begin(hand_tool());
                for (int fr = 0; fr < 90; ++fr) if (g_swing.update(1.0f / 60.0f)) { land_swing(float(t0)); break; }
                g_swing.clear();
                const float took = g_felling.tree_damage(tree) - was;
                bool said = false;
                for (const std::string& m : g_hud_msgs) said = said || m == "A clean bite!";
                check(std::fabs(took - want) < 0.05f && said == (r.mult > 1.0f),
                      std::string(r.what) + num(": the tree takes %.2f (want %.2f)", took, want) + (said ? ", and it says so" : ""));
            }
            check(close_to(g_surv.skills().effect_at(wc, engine::player::Effect::CritChance, 25.0f), 0.10, 1e-4) &&
                      close_to(g_surv.skills().effect_at(wc, engine::player::Effect::CritChance, 100.0f), 0.25, 1e-4),
                  "one swing in ten at 25, one in four at 100");
            g_surv.skills().set(wc, level0);
            g_walk = was_walk;
            g_surv_run = was_run;
        }
    }

    // --- B6c. every garment was cut (engine/character/garment.h) ----------------
    if (!g_garments.empty() && g_renderer.character().ready()) {
        int want = 0, cut = 0;
        std::string none;
        for (int i = 0; i < g_items.size(); ++i) {
            if (!g_items[i].wear.look.has) continue;
            ++want;
            if (!g_garments[size_t(i)].mesh.indices.empty()) ++cut; else none += " " + g_items[i].id;
        }
        check(want >= 12 && cut == want, num("%.0f garments of %.0f cut for this body", cut, want) + none);
        // The trousers go into the boots, and over the wraps.
        const int legs = g_items.find("leather_trousers"), boots = g_items.find("leather_boots"), wraps = g_items.find("wool_wraps");
        if (legs >= 0 && boots >= 0 && wraps >= 0) {
            const engine::Garment& B = g_garments[size_t(boots)];
            const engine::Garment& L = g_garments[size_t(legs)];
            float most = 0.0f;
            int moved = 0;
            for (engine::CharacterVertex v : L.mesh.vertices) {
                const float was[3] = {v.pos[0], v.pos[1], v.pos[2]};
                if (B.tuck) B.tuck(v.pos);
                const float d = std::sqrt((v.pos[0] - was[0]) * (v.pos[0] - was[0]) + (v.pos[1] - was[1]) * (v.pos[1] - was[1]) + (v.pos[2] - was[2]) * (v.pos[2] - was[2]));
                moved += d > 1e-4f;
                most = (std::max)(most, d);
            }
            check(B.tuck && moved > 100 && most < 0.05f && !g_garments[size_t(wraps)].tuck && B.sole > 0.0f,
                  num("the boots draw %.0f points of the trousers in, by %.1f cm at most; the wraps none", moved, 100.0f * most));
        }
    }

    // --- B7. the pick digs the ground -----------------------------------------
    // Through the window's own swing (g_swing, land_swing): a pick whose swing
    // strikes nothing else takes the lattice point under the crosshair, from
    // a third-person eye; the reach is the hand's, not the camera's; and it
    // digs no deeper than its `dig.depth_m` below the ORIGINAL surface -- a
    // shaft dug straight down stops at 2 m with the horn pick, names the
    // copper pick, and goes on to 4 m with that. Past the soil a dig may
    // throw a stone. The edits are put back afterwards.
    std::fprintf(f, "\nB7. the pick digs\n");
    if (g_surv_ok && g_world.forage().ready()) {
        const int horn = g_items.find("horn_pick"), cup = g_items.find("copper_pick");
        check(horn >= 0 && cup >= 0 && g_items[horn].tool.dig_depth_m > 0.0f &&
                  g_items[cup].tool.dig_depth_m > g_items[horn].tool.dig_depth_m,
              num("the horn pick digs to %.1f m and the copper pick deeper", horn >= 0 ? g_items[horn].tool.dig_depth_m : 0.0));
        std::string err;
        bool mm = false;
        const bool kept = g_world.save_edits("build/survival_test_edits.bin", err);
        // A patch of open ground near the spawn: no trunk within 5 m, no
        // sapling or plant the swing could strike, dry and gentle.
        float px = 0.0f, pz = 0.0f, py = 0.0f;
        bool found = false;
        for (int ring = 2; ring < 60 && !found; ++ring)
            for (int k = 0; k < 16 && !found; ++k) {
                const float a = 6.2831853f * float(k) / 16.0f;
                const float x = std::floor((g_spawn.x + std::cos(a) * float(ring) * 4.0f) / engine::kEditVoxel) * engine::kEditVoxel;
                const float z = std::floor((g_spawn.z + std::sin(a) * float(ring) * 4.0f) / engine::kEditVoxel) * engine::kEditVoxel;
                const float y = g_world.ground_below(x, z, g_world.ground().height(x, z) + 30.0f, false);
                if (y < 6.0f) continue;
                bool clear = true;
                for (const worldgen::TreeInstance& tr : g_world.tree_field().standing())
                    if ((tr.x - x) * (tr.x - x) + (tr.z - z) * (tr.z - z) < 25.0f) { clear = false; break; }
                if (!clear) continue;
                std::vector<engine::Forage::StrikeShape> ss;
                const float p[3] = {x, y, z};
                g_world.forage().strike_shapes(p, 6.0f, g_world.game_time(), ss);
                if (!ss.empty()) continue;
                // Gentle: the ground a metre and a half out each way within 0.6 m.
                float lo = y, hi = y;
                for (int s = 0; s < 4; ++s) {
                    const float ox = s == 0 ? 1.5f : s == 1 ? -1.5f : 0.0f, oz = s == 2 ? 1.5f : s == 3 ? -1.5f : 0.0f;
                    const float h = g_world.ground_below(x + ox, z + oz, y + 10.0f, false);
                    lo = (std::min)(lo, h); hi = (std::max)(hi, h);
                }
                if (hi - lo > 0.6f) continue;
                px = x; pz = z; py = y; found = true;
            }
        check(found, "a patch of open ground near the spawn");
        std::fprintf(f, "      at (%.1f, %.1f, %.1f)\n", px, py, pz);
        auto give_hand = [&](int item) {
            if (g_surv.inventory().count_of(item) == 0) g_surv.give(item, 1);
            for (int i = 0; i < engine::player::Inventory::kSlots; ++i)
                if (g_surv.inventory().at(i).item == item) {
                    if (g_surv.equipped() != i) g_surv.use_slot(i);
                    break;
                }
        };
        auto swing_with = [&](const engine::player::ToolStats& tool) {
            g_swing.clear();
            g_swing.begin(tool);
            for (int fr = 0; fr < 90; ++fr)
                if (g_swing.update(1.0f / 60.0f)) { land_swing(float(t0)); break; }
            g_swing.clear();
        };
        if (found && horn >= 0 && cup >= 0) {
            const bool was_walk = g_walk, was_run = g_surv_run;
            const float was_feet[3] = {g_feet[0], g_feet[1], g_feet[2]};
            const float was_dist = g_cam_dist;
            g_surv_run = true;
            give_hand(horn);
            check(g_surv.hand() == engine::player::ToolUse::Pick, "the horn pick is in hand");
            // 1. THIRD PERSON: the feet at the patch, the camera 4.5 m behind
            // and over the head, the crosshair on the ground 1.6 m ahead.
            g_walk = true;
            g_cam_dist = 4.5f;
            const float ahead = 1.6f;
            auto stand_and_aim = [&](float reach_out) {
                g_feet[0] = px - ahead; g_feet[1] = g_world.ground_below(px - ahead, pz, py + 10.0f); g_feet[2] = pz;
                const float tx = g_feet[0] + reach_out, tz = pz;
                const float ty = g_world.ground_below(tx, tz, py + 10.0f);
                g_camera.x = g_feet[0] - 4.2f; g_camera.z = pz; g_camera.y = g_feet[1] + kEyeAboveFeet + 1.4f;
                const float ax = tx - g_camera.x, ay = ty - g_camera.y, az = tz - g_camera.z;
                g_camera.yaw = std::atan2(ax, az);
                g_camera.pitch = std::atan2(ay, std::sqrt(ax * ax + az * az));
            };
            stand_and_aim(ahead);
            const size_t v0 = g_world.edits().edited_voxels();
            const uint64_t d0 = g_pick_digs;
            // The window's frames, so the ground here is streamed and in
            // PHYSICS before the dig: the pebbles below must land on it.
            auto play_frame = [&](float tsim) {
                MSG msg = {};
                while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
                step_window_physics(1.0f / 60.0f, tsim, 0.0f, 0.0f, false, 0.0f);
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, tsim, v);
                g_renderer.render(v);
            };
            {
                const float keep[3] = {g_feet[0], g_feet[1], g_feet[2]};
                for (int fr = 0; fr < 90; ++fr) play_frame(float(fr) / 60.0f);
                for (int k = 0; k < 3; ++k) g_feet[k] = keep[k];
                stand_and_aim(ahead);
            }
            const uint64_t pb0 = g_pick_pebbles, dust0 = g_pick_dust;
            const size_t live0 = g_world.drops().pebbles();
            const engine::Drops::PebbleEnds ends0 = g_world.drops().pebble_ends();
            swing_with(hand_tool());
            const size_t v1 = g_world.edits().edited_voxels();
            const float d_here = g_world.edited_density(g_last_dig_centre[0], g_last_dig_centre[1], g_last_dig_centre[2]);
            const float ex = g_last_dig_centre[0] - px, ey = g_last_dig_centre[1] - g_world.ground_below(px, pz, py + 10.0f, false),
                        ez = g_last_dig_centre[2] - pz;
            const float off_aim = std::sqrt(ex * ex + ey * ey + ez * ez);
            float hand[3];
            chop_origin(hand);
            const float cdx = g_camera.x - hand[0], cdz = g_camera.z - hand[2];
            std::fprintf(f, "      third person: camera %.1f m behind the hand, %zu voxels written, \"%s\"\n",
                         std::sqrt(cdx * cdx + cdz * cdz), v1 - v0, g_tree_msg);
            check(std::sqrt(cdx * cdx + cdz * cdz) > 3.0f, "the eye is metres behind the hand (third person)");
            check(g_pick_digs == d0 + 1 && v1 > v0, "a swing at the ground 1.6 m ahead digs it");
            check(d_here < 0.0f && off_aim < 1.0f,
                  num("the lattice point it took, %.2f m from where the crosshair met the ground, is now air", off_aim));
            {
                // WHAT IT KNOCKED LOOSE: a puff of dig_dust and 3-4 pebbles
                // as physics bodies, which come to rest beside the hole and
                // fade -- flown through the window's own physics step.
                const int thrown = int(g_pick_pebbles - pb0);
                check(thrown >= 3 && thrown <= 4 && g_world.drops().pebbles() == live0 + size_t(thrown),
                      num("the dig threw %.0f pebbles as physics bodies", thrown));
                check(g_pick_dust > dust0, num("and a puff of dust (%.0f elements)", double(g_pick_dust - dust0)));
                {
                    const float from[3] = {g_last_dig_centre[0] - 0.6f, g_last_dig_centre[1] + 2.0f, g_last_dig_centre[2]};
                    const float down[3] = {0.0f, -1.0f, 0.0f};
                    float n[3];
                    std::fprintf(f, "      physics ground beside the hole: %.2f m under a point 2 m up\n",
                                 double(g_physics.static_ray(from, down, 6.0f, n)));
                }
                float gone_s = -1.0f;
                const double tp = g_world.game_time();
                for (int fr = 0; fr < 60 * 12 && gone_s < 0.0f; ++fr) {
                    const float keep[3] = {g_feet[0], g_feet[1], g_feet[2]};
                    play_frame(1.5f + float(fr) / 60.0f);
                    for (int k = 0; k < 3; ++k) g_feet[k] = keep[k];
                    if (fr == 14) {
                        // Mid-flight, from beside the hole (not checked: to look at).
                        const engine::Camera was_cam = g_camera;
                        const float cx = g_last_dig_centre[0], cy = g_last_dig_centre[1], cz = g_last_dig_centre[2];
                        g_camera.x = cx - 0.5f; g_camera.y = cy + 1.3f; g_camera.z = cz + 0.8f;
                        const float ax = cx - g_camera.x, ay = cy + 0.3f - g_camera.y, az = cz - g_camera.z;
                        g_camera.yaw = std::atan2(ax, az);
                        g_camera.pitch = std::atan2(ay, std::sqrt(ax * ax + az * az));
                        engine::ViewConstants v = {};
                        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                        std::string e3;
                        g_renderer.capture(v, "build/pick_debris.bmp", e3);
                        g_camera = was_cam;
                    }
                    if (g_world.drops().pebbles() <= live0) gone_s = float(fr + 1) / 60.0f;
                }
                const engine::Drops::PebbleEnds& e = g_world.drops().pebble_ends();
                std::fprintf(f, "      pebbles: %d thrown, all fading by %.2f s -- %d came to rest, %d went too far, "
                                "%d ran out of life\n",
                             thrown, gone_s, e.rested - ends0.rested, e.too_far - ends0.too_far, e.aged - ends0.aged);
                check(gone_s > 0.0f && gone_s < 6.0f && e.rested - ends0.rested >= 1,
                      num("they came to rest and faded, the last by %.2f s", gone_s));
            }
            // Out of the HAND's reach, though well within the camera's: nothing.
            stand_and_aim(5.0f);
            const size_t v2 = g_world.edits().edited_voxels();
            swing_with(hand_tool());
            check(g_world.edits().edited_voxels() == v2 && g_pick_digs == d0 + 1,
                  "the ground 5 m ahead is out of the hand's reach: nothing dug");
            // 2. A SHAFT straight down at the patch, the eye 1.2 m over its
            // bottom each swing (first person: the eye is the camera), until
            // the pick refuses. The horn pick with its yield made certain, so
            // the yield's rule is seen; then the copper pick as shipped.
            g_walk = false;
            const float sx = px + 2.0f, sz = pz;
            const float sy0 = g_world.ground_below(sx, sz, py + 10.0f, false);
            auto dig_shaft = [&](const engine::player::ToolStats& tool, int max_swings, float& deepest, int& yields_past,
                                 int& yields_soil, std::string& refusal) {
                for (int s = 0; s < max_swings; ++s) {
                    const float bottom = g_world.ground_below(sx, sz, sy0 + 2.0f);
                    g_camera.x = sx; g_camera.z = sz; g_camera.y = bottom + 1.2f;
                    g_camera.yaw = 0.0f; g_camera.pitch = -1.5707f;
                    const uint64_t digs = g_pick_digs, refused = g_pick_dig_refusals, yields = g_pick_dig_yields;
                    g_hud_msgs.clear();
                    swing_with(tool);
                    if (g_pick_dig_refusals > refused) {
                        std::fprintf(f, "        refused: (%.2f, %.2f, %.2f), %.2f m from the original air (surface %.2f)\n",
                                     g_last_dig_centre[0], g_last_dig_centre[1], g_last_dig_centre[2], g_last_dig_depth, sy0);
                        refusal = g_hud_msgs.empty() ? std::string() : g_hud_msgs.back();
                        return;
                    }
                    if (g_pick_digs == digs) { refusal = "nothing dug"; return; }
                    deepest = (std::max)(deepest, g_last_dig_depth);
                    std::fprintf(f, "        dig %d: (%.2f, %.2f, %.2f), %.2f m from the original air, the bottom %.2f m down\n", s,
                                 g_last_dig_centre[0], g_last_dig_centre[1], g_last_dig_centre[2], g_last_dig_depth,
                                 sy0 - g_world.ground_below(sx, sz, sy0 + 2.0f));
                    if (g_pick_dig_yields > yields) (g_last_dig_depth >= tool.dig_below_m - 1e-3f ? yields_past : yields_soil) += 1;
                }
                refusal = "never refused";
            };
            give_hand(horn);
            // Certain in the TABLE, which is what the host goes by.
            float& chance = const_cast<float&>(g_items[horn].tool.dig_chance);
            const float chance_was = chance;
            chance = 1.0f;
            const engine::player::ToolStats sure = hand_tool();
            float deep_h = 0.0f;
            int yp = 0, ys = 0;
            std::string why_h;
            const uint64_t digs_h0 = g_pick_digs;
            dig_shaft(sure, 60, deep_h, yp, ys, why_h);
            const double refuse_ms_h = g_last_dig_ms;
            const float floor_h = g_world.ground_below(sx, sz, sy0 + 2.0f);
            std::fprintf(f, "      horn pick: %d digs, the deepest %.2f m from the original air, the shaft %.2f m deep; "
                            "refused with \"%s\" (%.2f ms with the search); %d stones past the soil, %d in it\n",
                         int(g_pick_digs - digs_h0), deep_h, sy0 - floor_h, why_h.c_str(), refuse_ms_h, yp, ys);
            chance = chance_was;
            const float hr = g_items[horn].tool.dig_depth_m, rr = g_items[horn].tool.dig_radius_m;
            // The depth search's grid is exact to 2 m and coarser beyond,
            // leaning to let a dig through: the floor within half a metre
            // over the limit, and never more than a metre short of it.
            check(deep_h <= hr - rr + 1e-3f && sy0 - floor_h <= hr + 0.51f && sy0 - floor_h >= hr - 1.0f,
                  num("the horn pick lowered the ground %.2f m, within half a metre of its %.1f m", sy0 - floor_h, hr));
            check(why_h.find("copper pick") != std::string::npos, "then it refused, naming the copper pick: \"" + why_h + "\"");
            check(yp > 0 && ys == 0, num("with its yield made certain, a stone for each dig past the soil (%.0f) and none in it", yp));
            give_hand(cup);
            float deep_c = 0.0f;
            int yc = 0, ycs = 0;
            std::string why_c;
            const uint64_t digs_c0 = g_pick_digs, yields_c0 = g_pick_dig_yields;
            dig_shaft(hand_tool(), 60, deep_c, yc, ycs, why_c);
            const double refuse_ms_c = g_last_dig_ms;
            const float floor_c = g_world.ground_below(sx, sz, sy0 + 2.0f);
            std::fprintf(f, "      copper pick: %d more digs, the deepest %.2f m, the shaft %.2f m deep; refused with \"%s\" "
                            "(%.2f ms with the search); %d stones at its own 15%%\n",
                         int(g_pick_digs - digs_c0), deep_c, sy0 - floor_c, why_c.c_str(), refuse_ms_c,
                         int(g_pick_dig_yields - yields_c0));
            const float cr = g_items[cup].tool.dig_depth_m;
            check(deep_c <= cr - rr + 1e-3f && sy0 - floor_c <= cr + 0.51f && sy0 - floor_c >= cr - 1.0f,
                  num("the copper pick went on to lower it %.2f m, within half a metre of its %.1f m", sy0 - floor_c, cr));
            check(why_c.find("Too deep") != std::string::npos, "and refused there: \"" + why_c + "\"");
            check(refuse_ms_c < 6.0, num("a refusal at %.1f m, the whole search on one core, costs %.2f ms", cr, refuse_ms_c));
            {
                // The same swing again: the answer is remembered.
                float d2 = 0.0f;
                int y2 = 0, y3 = 0;
                std::string why2;
                dig_shaft(hand_tool(), 1, d2, y2, y3, why2);
                check(why2.find("Too deep") != std::string::npos && g_last_dig_ms < 1.0,
                      num("refused again at the same floor in %.3f ms (remembered)", g_last_dig_ms));
            }
            {
                // The shaft and the third person's dimple beside it, from
                // over the patch, trees left in.
                g_camera.x = sx + 2.6f; g_camera.z = sz - 2.6f; g_camera.y = sy0 + 2.4f;
                const float ax = (sx - 1.0f) - g_camera.x, ay = (sy0 - 1.0f) - g_camera.y, az = sz - g_camera.z;
                g_camera.yaw = std::atan2(ax, az);
                g_camera.pitch = std::atan2(ay, std::sqrt(ax * ax + az * az));
                engine::ViewConstants v = {};
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                std::string e2;
                check(g_renderer.capture(v, "build/pick_dig.bmp", e2), "build/pick_dig.bmp " + e2);
                std::fprintf(f, "      --cam %.2f %.2f %.2f %.4f %.4f\n", g_camera.x, g_camera.y, g_camera.z,
                             g_camera.yaw, g_camera.pitch);
            }
            g_walk = was_walk;
            g_surv_run = was_run;
            g_cam_dist = was_dist;
            for (int k = 0; k < 3; ++k) g_feet[k] = was_feet[k];
        }
        // The ground put back as it was before this section.
        if (kept) g_world.load_edits("build/survival_test_edits.bin", err, mm);
        for (int i = 0; i < 600; ++i) g_world.drops().update(1.0f / 60.0f, t0);
    }

    // --- C. stills ------------------------------------------------------------
    std::fprintf(f, "\nC. stills\n");
    if (have_plant) {
        // 2.2 m from the plant, its eye 1.3 m over the plant's foot, looking at it.
        const float dir[2] = {0.6f, 0.8f};
        g_camera.x = plant.x - dir[0] * 2.2f;
        g_camera.z = plant.z - dir[1] * 2.2f;
        g_camera.y = plant.y + 1.3f;
        g_camera.yaw = std::atan2(dir[0], dir[1]);
        g_camera.pitch = -std::atan2(1.15f, 2.2f);
        g_world.set_game_time(t0);
        engine::ViewConstants v = {};
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        std::string err;
        bool ok = g_renderer.capture(v, "build/forage_ripe.bmp", err);
        std::fprintf(f, "      --cam %.2f %.2f %.2f %.4f %.4f   %zu plants drawn\n", g_camera.x, g_camera.y, g_camera.z,
                     g_camera.yaw, g_camera.pitch, g_renderer.forage_draw().drawn());
        fo.pick(plant.id, t0);
        if (ok) ok = g_renderer.capture(v, "build/forage_picked.bmp", err);
        check(ok, "build/forage_ripe.bmp and build/forage_picked.bmp " + err);
        fo.forget_picks();
    }
    if (g_surv_ok) {
        // The HUD over the world: two foods eaten, a few things carried.
        new_game(16.5f);
        const int straw = g_items.find("strawberry"), mush = g_items.find("glow_mushroom");
        if (straw >= 0) { g_surv.give(straw, 7); g_surv.eat(straw); }
        if (mush >= 0) { g_surv.give(mush, 3); g_surv.eat(mush); }
        g_surv.use_slot(0);
        g_surv.damage(12.0f);
        const int salve = g_items.find("oiled_sponge");
        if (salve >= 0) {
            g_surv.give(salve, 2);
            for (int i = 0; i < Inventory::kSlots; ++i) if (!g_surv.inventory().at(i).empty() && g_surv.inventory().at(i).item == salve) g_surv.use_slot(i);
            for (int i = 0; i < 80; ++i) g_surv.update(0.1f, Motion());
            check(g_surv.remedy().item == salve && close_to(g_surv.remedy().time_left, 22.0, 0.05), "the oiled sponge at work, for the HUD");
        }
        g_surv.spend(25.0f);
        g_surv.take_messages();
        hud_say("+3 Strawberries");
        hud_say("Ate strawberries");
        g_prompt = "[E] Pick strawberries";
        g_walk = true;
        // Crouch-walking, in the light where the camera is: the stealth meter.
        g_crouch = true;
        {
            engine::player::StealthInput si;
            si.body = true;
            si.crouching = true;
            si.speed = 1.4f;
            si.grounded = true;
            const float at[3] = {g_camera.x, g_camera.y, g_camera.z};
            si.lux = g_renderer.illuminance_at(at);
            g_stealth.update(1.0f / 60.0f, si);
            std::fprintf(f, "      stealth in the HUD still: %.0f dB, visibility %.2f, %.0f lux, light %.2f\n",
                         g_stealth.level_db(), g_stealth.visibility(), g_stealth.lux(), g_stealth.light());
        }
        g_display.forced = true;
        setup_ui(hwnd);
        std::string err;
        if (g_ui.ready()) {
            g_ui.run("");
            for (int k = 0; k < 4; ++k) g_ui.update(0.25f);
            g_renderer.set_capture_overlay(true);
            engine::ViewConstants v = {};
            fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
            bool ok = g_renderer.capture(v, "build/survival_hud.bmp", err);
            g_ui.run("inventory.open()");
            for (int k = 0; k < 4; ++k) g_ui.update(0.25f);
            if (ok) ok = g_renderer.capture(v, "build/survival_inventory.bmp", err);
            check(ok, "build/survival_hud.bmp and build/survival_inventory.bmp " + err);
            g_renderer.flush();
            g_renderer.set_overlay(nullptr);
            g_ui.shutdown();
        } else {
            check(false, "the UI came up for the HUD stills (build/ui_log.txt)");
        }
    }
    std::fprintf(f, "\n%s: %d failed\n", fails ? "FAILED" : "ALL PASSED", fails);
    std::fclose(f);
    return fails;
}

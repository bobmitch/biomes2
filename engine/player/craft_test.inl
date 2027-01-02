// --craft-test (ADR-009 phase 1): recipes, discovery and the journal, on a
// TABLE IT WRITES ITSELF -- so retuning game/data/recipes.json moves nothing
// here -- and then once over the SHIPPING tables, which is the only thing
// that can catch a typo in the data everybody actually plays.
// build/craft_test.txt says PASS or FAIL per check; the exit code is the
// number of failures. No device, no window, no world: pure CPU.
int run_craft_test(const engine::TestRun&) {
    using namespace engine::player;
    std::remove("build/craft_test.txt");
    FILE* f = std::fopen("build/craft_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };

    const char* kItems = "build/craft_test_items.json";
    const char* kRecipes = "build/craft_test_recipes.json";
    const char* kSave = "build/craft_test_player.txt";

    std::fprintf(f, "A. the rules, on tables this test writes\n");
    ItemTable T;
    RecipeTable R;
    // `wood` IS FLAGGED `world` HERE ON PURPOSE. This fixture has a
    // `planks` recipe that OUTPUTS wood, so wood is not a primary by the
    // reachability check's own guess -- and the bench that planks needs
    // costs wood, which is a cycle. In the game wood comes off a tree; in
    // the table that is one key (engine/player/items.h, ItemDef::world).
    // This test is what found the guess, which is why the comment is here.
    {
        FILE* jf = std::fopen(kItems, "w");
        std::fprintf(jf, "{\"player\": {\"base_health\": 25, \"base_stamina\": 50},\n"
                         " \"start\": [{\"item\": \"knife\", \"slot\": 0}],\n"
                         " \"items\": [\n"
                         "  {\"id\": \"wood\", \"name\": \"Wood\", \"world\": true, \"stack\": 50},\n"
                         "  {\"id\": \"stone\", \"name\": \"Stone\", \"stack\": 50},\n"
                         "  {\"id\": \"flint\", \"name\": \"Flint\", \"stack\": 50},\n"
                         "  {\"id\": \"knife\", \"name\": \"Knife\", \"kind\": \"tool\", \"use\": \"weapon\"},\n"
                         "  {\"id\": \"mallet\", \"name\": \"Mallet\", \"kind\": \"tool\", \"use\": \"hammer\"},\n"
                         "  {\"id\": \"spade\", \"name\": \"Spade\", \"kind\": \"tool\", \"use\": \"dig\"},\n"
                         "  {\"id\": \"pick\", \"name\": \"Pick\", \"kind\": \"tool\", \"use\": \"axe\"}\n"
                         " ]}\n");
        std::fclose(jf);
        std::string err;
        check(T.load(kItems, err), "test item table loads " + err);
        if (T.size() == 0) { std::fclose(f); return 1; }
    }
    auto write_recipes = [&](bool with_late) {
        FILE* jf = std::fopen(kRecipes, "w");
        std::fprintf(jf, "{\"recipes\": [\n"
                         "  {\"id\": \"mallet\", \"name\": \"Mallet\", \"item\": \"mallet\", "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 3}]},\n"
                         "  {\"id\": \"spade\", \"name\": \"Spade\", \"item\": \"spade\", "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 2}, {\"item\": \"stone\", \"count\": 1}]},\n"
                         "  {\"id\": \"bench\", \"name\": \"Bench\", \"piece\": \"bench\", "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 4}]},\n"
                         "  {\"id\": \"shed\", \"name\": \"Shed\", \"piece\": \"shed\", "
                         "\"station\": \"bench\", \"cost\": [{\"item\": \"wood\", \"count\": 2}]},\n"
                         "  {\"id\": \"planks\", \"name\": \"Planks\", \"item\": \"wood\", \"count\": 2, "
                         "\"station\": \"bench\", \"cost\": [{\"item\": \"stone\", \"count\": 1}]},\n"
                         "  {\"id\": \"secret\", \"name\": \"Secret\", \"item\": \"pick\", \"hidden\": true, "
                         "\"cost\": [{\"item\": \"wood\", \"count\": 1}]}%s\n"
                         " ]}\n",
                     with_late ? ",\n  {\"id\": \"late\", \"name\": \"Late\", \"item\": \"pick\", "
                                 "\"cost\": [{\"item\": \"wood\", \"count\": 1}]}"
                               : "");
        std::fclose(jf);
    };
    write_recipes(false);
    {
        std::string err;
        check(R.load(kRecipes, T, err), "test recipe table loads " + err);
        if (R.size() == 0) { std::fclose(f); return 1; }
    }
    const int WOOD = T.find("wood"), STONE = T.find("stone"), MALLET = T.find("mallet");
    const int r_mallet = R.find("mallet"), r_spade = R.find("spade"),
              r_bench = R.find("bench"), r_planks = R.find("planks"), r_secret = R.find("secret"),
              r_shed = R.find("shed");

    // The loader refuses what it promised to refuse (decision 2).
    {
        auto refuses = [&](const char* body, const char* what) {
            FILE* jf = std::fopen("build/craft_test_bad.json", "w");
            std::fprintf(jf, "%s", body);
            std::fclose(jf);
            RecipeTable bad;
            std::string err;
            check(!bad.load("build/craft_test_bad.json", T, err), std::string("refused: ") + what);
        };
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"nope\", \"cost\": [{\"item\": \"wood\"}]}]}",
                "an unknown output item");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"cost\": [{\"item\": \"nope\"}]}]}",
                "an unknown ingredient");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"wood\", \"cost\": [{\"item\": \"wood\"}]}]}",
                "a recipe that costs its own output");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"cost\": []}]}",
                "a recipe with no cost at all");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"piece\": \"p\", "
                "\"cost\": [{\"item\": \"wood\"}]}]}", "a recipe that makes both an item and a piece");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"cost\": [{\"item\": \"wood\"}]},"
                "{\"id\": \"x\", \"item\": \"spade\", \"cost\": [{\"item\": \"stone\"}]}]}", "one id twice");
        refuses("{\"recipes\": [{\"id\": \"x\", \"item\": \"mallet\", \"station\": \"nowhere\", "
                "\"cost\": [{\"item\": \"wood\"}]}]}", "a station no recipe builds");
    }

    Survival s;
    s.init(&T);
    s.set_recipes(&R);
    s.new_character();

    // Discovery is a property of MATERIALS (decision 3).
    check(!s.known(r_mallet) && !s.known(r_spade), "knowing nothing at the start");
    check(s.held("knife") && !s.held("wood"), "the start item is held, nothing else is");
    check(s.journal().take_toasts().empty(), "a new game announces nothing");

    s.give(WOOD, 10);
    check(s.known(r_mallet), "holding wood teaches the mallet");
    check(!s.known(r_spade), "... and not the spade, which also wants stone");
    {
        const std::vector<JournalEntry> t = s.journal().take_toasts();
        check(t.size() == 1, "one toast for the group, however many it unlocked");
        check(t.size() == 1 && t[0].text.find("Mallet") != std::string::npos &&
                  t[0].text.find("Wood") != std::string::npos,
              t.empty() ? std::string("(no toast)") : "the toast names the material and the recipe: " + t[0].text);
    }
    // A hidden recipe is known and never announced.
    check(s.known(r_secret), "a hidden recipe is known like any other");
    {
        bool mentioned = false;
        for (const JournalEntry& e : s.journal().entries())
            if (e.subject == "secret" || e.text.find("Secret") != std::string::npos) mentioned = true;
        check(!mentioned, "... and is in neither the journal nor a toast");
    }

    s.give(STONE, 2);
    check(s.known(r_spade), "stone completes the spade");
    check(s.journal().take_toasts().size() == 1, "a second material, a second toast");

    // Crafting spends exactly the cost, and nothing else.
    const int wood_before = s.inventory().count_of(WOOD);
    check(s.craft(r_mallet) == CraftResult::Ok, "the mallet is made");
    check(s.inventory().count_of(WOOD) == wood_before - 3, "it spent exactly three wood");
    check(s.inventory().count_of(MALLET) == 1, "... and the mallet is in the bag");
    check(s.held("mallet"), "making a thing counts as holding it");
    {
        bool logged = false;
        for (const JournalEntry& e : s.journal().entries())
            if (e.cat == JournalCat::Craft && e.subject == "mallet") logged = true;
        check(logged, "the journal records what was made");
    }

    // A station recipe cannot be made with no station in reach, and can
    // with one. A build recipe is never crafted at all.
    check(s.can_craft(r_planks) == CraftResult::NoStation, "no bench, no planks");
    {
        std::vector<std::pair<std::string, int> > st;
        st.push_back(std::make_pair(std::string("bench"), 1));
        s.set_stations(st);
        // MADE AT the bench, not near it: in reach is not enough until the
        // player uses it (E on it: Survival::set_at_station).
        check(s.can_craft(r_planks) == CraftResult::AtStation,
              "a bench in reach but not in use: the planks are made AT it (" + s.craft_why(r_planks, s.can_craft(r_planks)) + ")");
        check(s.can_craft(r_mallet) != CraftResult::AtStation, "... while what the hands make needs no station");
        s.set_at_station("bench");
        check(s.can_craft(r_planks) == CraftResult::Ok, "using the bench, and the planks can be made");
        s.set_at_station("loom");
        check(s.can_craft(r_planks) == CraftResult::AtStation, "... and not while using some other station");
        s.set_at_station("bench");
        s.set_stations(std::vector<std::pair<std::string, int> >());
        check(s.can_craft(r_planks) == CraftResult::NoStation, "... and not once it is out of reach again");
        s.set_at_station("");
    }
    check(s.can_craft(r_bench) == CraftResult::NeedsBuilding, "a piece is built, not crafted");

    // ... and the BUILD MENU asks the other question of the same row
    // (can_build): the same gates on the cost and the station, no room
    // check -- the output goes into the WORLD -- and neither question
    // ever answers the other's, which is what greys a tile correctly.
    check(s.can_build(r_bench) == CraftResult::Ok, "... and the build menu can build it");
    check(s.can_build(r_mallet) == CraftResult::NoRecipe, "an item cannot be built");
    check(s.can_build(r_shed) == CraftResult::NoStation, "no bench, no shed");
    {
        std::vector<std::pair<std::string, int> > st;
        st.push_back(std::make_pair(std::string("bench"), 1));
        s.set_stations(st);
        check(s.can_build(r_shed) == CraftResult::Ok, "a bench in reach, and the shed can go up");
        const int wood = s.inventory().count_of(WOOD);
        check(s.take_for_build(r_shed) == CraftResult::Ok, "taking its cost for a placement");
        check(s.inventory().count_of(WOOD) == wood - 2, "... spent exactly two wood");
        check(!s.held("shed"), "... and put nothing in the bag: a piece goes into the WORLD");
        s.refund(r_shed);
        check(s.inventory().count_of(WOOD) == wood, "... and taking it back down refunds in full");
        s.set_stations(std::vector<std::pair<std::string, int> >());
    }
    {
        const int wood = s.inventory().count_of(WOOD);
        s.inventory().remove(WOOD, wood);
        check(s.can_build(r_bench) == CraftResult::Missing, "no wood, no bench");
        check(s.take_for_build(r_bench) == CraftResult::Missing, "... and the hammer is refused too");
        check(s.inventory().count_of(WOOD) == 0, "... having spent nothing");
        s.give(WOOD, wood);
    }

    // Not enough, and nothing moves.
    {
        const int wood = s.inventory().count_of(WOOD), stone = s.inventory().count_of(STONE);
        s.inventory().remove(WOOD, wood);      // spend it all
        check(s.craft(r_mallet) == CraftResult::Missing, "no wood, no mallet");
        check(s.inventory().count_of(STONE) == stone, "a refused craft spends nothing");
        check(s.known(r_mallet), "... and the recipe is still known with the bag empty");
        s.give(WOOD, wood);
    }

    // A save's round trip: the held set and the journal, and the known list
    // DERIVED from the first rather than stored.
    const size_t entries = s.journal().size();
    {
        std::string e2;
        check(s.save(kSave, e2), "the player saves " + e2);
        Survival r2;
        r2.init(&T);
        r2.set_recipes(&R);
        r2.new_character();
        check(r2.load(kSave, e2), "... and loads back " + e2);
        check(r2.held("wood") && r2.held("stone") && r2.held("mallet"), "the held set came back");
        check(r2.known(r_mallet) && r2.known(r_spade), "the recipes are known again");
        check(r2.journal().size() == entries, "the journal came back whole");
        check(r2.journal().take_toasts().empty(), "... and reading a save raises no toasts");
    }

    // The point of deriving: a recipe added to the table LATER is known in
    // a save written before it existed.
    {
        write_recipes(true);
        RecipeTable R2;
        std::string e2;
        check(R2.load(kRecipes, T, e2), "a table with one more recipe loads " + e2);
        Survival r3;
        r3.init(&T);
        r3.set_recipes(&R2);
        r3.new_character();
        check(r3.load(kSave, e2), "the OLD save loads against it " + e2);
        const int r_late = R2.find("late");
        check(r3.known(r_late), "a recipe added after the save was written is known retroactively");
        check(r3.journal().take_toasts().empty(), "... silently, with no toast storm on load");
        write_recipes(false);
    }

    // --- B. the shipping tables ------------------------------------------
    std::fprintf(f, "\nB. game/data/items.json and game/data/recipes.json\n");
    {
        ItemTable SI;
        RecipeTable SR;
        std::string err;
        const bool items_ok = SI.load("game/data/items.json", err);
        check(items_ok, "the shipping item table loads " + err);
        const bool rec_ok = items_ok && SR.load("game/data/recipes.json", SI, err);
        check(rec_ok, "the shipping recipe table loads " + err);
        if (rec_ok) {
            Survival sp;
            sp.init(&SI);
            sp.set_recipes(&SR);
            sp.new_character();
            const int r_hammer = SR.find("hammer"), r_club = SR.find("club");
            check(r_hammer >= 0 && r_club >= 0, "the hammer and the club are in the table");
            check(!sp.known(r_hammer), "a new game does not know the hammer yet");
            check(sp.hand() == ToolUse::None, "and starts with empty hands");
            const int w = SI.find("wood");
            sp.give(w, 8);
            check(sp.known(r_hammer) && sp.known(r_club), "picking up wood teaches the hammer and the club");
            const std::vector<JournalEntry> t = sp.journal().take_toasts();
            check(t.size() == 1, "one toast for both");
            check(sp.craft(r_hammer) == CraftResult::Ok, "the hammer is made from the hands");
            check(sp.craft(r_club) == CraftResult::Ok, "and the club, from what is left");
            check(sp.inventory().count_of(w) == 1, "8 wood less 3 and 4 leaves 1");
            // A NEW GAME STARTS WITH NOTHING (v32): wood before the axe,
            // and the axe made from it by hand.
            check(SI.start.empty(), "a new game starts with nothing");
            const int r_axe = SR.find("axe");
            check(r_axe >= 0 && SR[r_axe].station.empty(), "the axe is a recipe, made by hand");
            // The jackhammer is a testing tool: in no recipe and not in the
            // start kit, so it is only ever given (--give jackhammer).
            check(SR.find("jackhammer") < 0, "the jackhammer is given, not a recipe");
            const int jh = SI.find("jackhammer");
            check(jh >= 0 && SI[jh].use == ToolUse::Dig, "... and it is a digging tool");
            // Equipping it is what moves digging off the mouse button.
            if (jh >= 0) sp.give(jh, 1);
            int slot = -1;
            for (int i = 0; i < Inventory::kSlots; ++i)
                if (!sp.inventory().at(i).empty() && sp.inventory().at(i).item == jh) slot = i;
            check(slot >= 0, "given, the jackhammer is in the bag");
            if (slot >= 0) {
                sp.use_slot(slot);
                check(sp.hand() == ToolUse::Dig, "equipped, the hands dig");
            }
            const int axe = SI.find("axe");
            check(axe >= 0 && engine::player::swings(SI[axe].use), "the axe swings");
            const int club = SI.find("club");
            check(club >= 0 && engine::player::swings(SI[club].use), "so does the club");
            check(jh >= 0 && !engine::player::swings(SI[jh].use), "the jackhammer does not");

            // STATIONS ARE USED, NOT STOOD NEAR: the stone axe is made AT
            // the workbench, and a skin teaches the tanning rack and the
            // leather made at it.
            const int r_sa = SR.find("stone_axe"), r_leather = SR.find("leather"), r_rack = SR.find("tanning_rack");
            const int stone = SI.find("stone"), skin = SI.find("skin"), leather = SI.find("leather");
            check(r_sa >= 0 && r_leather >= 0 && r_rack >= 0 && stone >= 0 && skin >= 0 && leather >= 0,
                  "the stone axe, leather and the tanning rack, and skin, are in the tables");
            if (r_sa >= 0 && r_leather >= 0 && r_rack >= 0 && stone >= 0 && skin >= 0 && leather >= 0) {
                sp.give(w, 12);
                sp.give(stone, 2);
                std::vector<std::pair<std::string, int> > st;
                st.push_back(std::make_pair(std::string("workbench"), 1));
                sp.set_stations(st);
                const CraftResult by = sp.can_craft(r_sa);
                check(by == CraftResult::AtStation,
                      "beside a workbench but not using it, the stone axe says: " + sp.craft_why(r_sa, by));
                sp.set_at_station("workbench");
                check(sp.craft(r_sa) == CraftResult::Ok, "using the workbench (E), the stone axe is made");
                check(!sp.known(r_leather) && !sp.known(r_rack), "with no skin ever held, no leather and no rack");
                sp.give(skin, 2);
                check(sp.known(r_leather) && sp.known(r_rack), "a skin teaches the tanning rack and leather");
                check(SR[r_rack].builds() && SR[r_rack].station == "workbench" && sp.can_build(r_rack) == CraftResult::Ok,
                      "the rack is BUILT within reach of a workbench");
                const CraftResult nr = sp.can_craft(r_leather);
                check(nr == CraftResult::NoStation, "no rack in reach: " + sp.craft_why(r_leather, nr));
                st.push_back(std::make_pair(std::string("tanning_rack"), 1));
                sp.set_stations(st);
                const CraftResult wb = sp.can_craft(r_leather);
                check(wb == CraftResult::AtStation, "a rack in reach, still using the workbench: " + sp.craft_why(r_leather, wb));
                sp.set_at_station("tanning_rack");
                check(sp.craft(r_leather) == CraftResult::Ok && sp.inventory().count_of(leather) == 1 &&
                          sp.inventory().count_of(skin) == 1,
                      "using the rack, a skin becomes leather");
                sp.set_at_station("");

                // OLIVES, THE PRESS AND THE OIL: the press is built, and the oil is made
                // at a workbench that has one beside it (pieces.json `upgrades`: level 2).
                const int r_oil = SR.find("olive_oil"), r_press = SR.find("olive_press"), olives = SI.find("olives"), oil = SI.find("olive_oil");
                check(r_oil >= 0 && r_press >= 0 && olives >= 0 && oil >= 0, "olives, their oil and the press are in the tables");
                if (r_oil >= 0 && r_press >= 0 && olives >= 0 && oil >= 0) {
                    check(!sp.known(r_oil) && SI[olives].kind == engine::player::ItemKind::Food, "with no olive ever held, no oil; and an olive is food");
                    sp.give(olives, 9);
                    sp.give(w, 10);
                    sp.give(stone, 8);
                    check(sp.known(r_oil) && SR[r_press].builds() && sp.can_build(r_press) == CraftResult::Ok, "olives teach the oil, and the press can be built by a workbench");
                    sp.set_at_station("workbench", 1);
                    const CraftResult low = sp.craft(r_oil);
                    check(low == CraftResult::LowStation && sp.inventory().count_of(olives) == 9, "a plain workbench: " + sp.craft_why(r_oil, low));
                    check(sp.can_craft(r_sa) != CraftResult::LowStation, "... which is no less good for the rest");
                    std::vector<std::pair<std::string, int> > two = {{"workbench", 2}};
                    sp.set_stations(two);
                    check(sp.can_craft(r_oil) == CraftResult::LowStation, "nor by a better one further off");
                    sp.set_at_station("workbench", 2);
                    check(sp.craft(r_oil) == CraftResult::Ok && sp.inventory().count_of(olives) == 5 && sp.inventory().count_of(oil) == 1, "at that one, four olives are an oil");
                    sp.set_at_station("");
                    sp.set_stations(st);
                    sp.inventory().remove(olives, 5);
                    sp.inventory().remove(oil, 1);
                }

                // CLOTHING AND THE SPEAR, made at the workbench: leather is
                // a medium load, wool a light one, and the trade between
                // them is armour against weight.
                const int wool = SI.find("wool");
                const char* heavy[] = {"leather_cap", "leather_tunic", "leather_trousers", "leather_boots"};
                const char* light[] = {"wool_hood", "wool_tunic", "wool_leggings", "wool_wraps"};
                float ha = 0.0f, hs = 0.0f, la = 0.0f, ls = 0.0f;
                bool rows = wool >= 0 && SR.find("spear") >= 0;
                for (int k = 0; k < engine::player::kWearCloth; ++k) {
                    const int a = SI.find(heavy[k]), b = SI.find(light[k]);
                    const int ra = SR.find(heavy[k]), rb = SR.find(light[k]);
                    rows = rows && a >= 0 && b >= 0 && ra >= 0 && rb >= 0 && SR[ra].station == "workbench" &&
                           SR[rb].station == "workbench" && SI[a].kind == engine::player::ItemKind::Wear &&
                           SI[b].kind == engine::player::ItemKind::Wear && SI[a].wear.slot == k && SI[b].wear.slot == k;
                    if (a >= 0) { ha += SI[a].wear.armor; hs += SI[a].wear.weight_kg; }
                    if (b >= 0) { la += SI[b].wear.armor; ls += SI[b].wear.weight_kg; }
                }
                char b3[240];
                std::snprintf(b3, sizeof b3,
                              "all four parts of each, made at the workbench: leather armour %.2f at %.1f kg "
                              "(%s), wool armour %.2f at %.1f kg (%s)",
                              ha, hs, SI.tuning.load_for(hs).name.c_str(), la, ls, SI.tuning.load_for(ls).name.c_str());
                check(rows && ha > la && SI.tuning.load_for(hs).name == "medium" && SI.tuning.load_for(ls).name == "light" &&
                          std::fabs(ha - 6.0f) < 1e-3f && std::fabs(la - 2.5f) < 1e-3f, b3);
                if (rows) {
                    check(sp.known(SR.find("leather_tunic")) && sp.known(SR.find("spear")),
                          "holding leather teaches the leather clothes and the spear");
                    check(!sp.known(SR.find("wool_tunic")), "... and not the wool ones");
                    const int r_sh = SR.find("wooden_shield"), i_sh = SI.find("wooden_shield");
                    check(r_sh >= 0 && sp.known(r_sh) && SR[r_sh].station == "workbench" && SI[i_sh].wear.slot == engine::player::kWearShield &&
                              SI[i_sh].durability > 0.0f,
                          "... and the wooden shield, at the workbench");
                    sp.give(wool, 4);
                    check(sp.known(SR.find("wool_tunic")), "holding wool teaches the wool clothes");
                    sp.set_at_station("workbench");
                    const int sk = SI.find("spear");
                    sp.give(stone, 2);   // the stone axe spent the first two
                    check(sp.craft(SR.find("wool_tunic")) == CraftResult::Ok, "a wool tunic, made at the bench");
                    sp.give(leather, 1);
                    check(sp.craft(SR.find("spear")) == CraftResult::Ok && sp.inventory().count_of(sk) == 1 &&
                              SI[sk].use == ToolUse::Weapon,
                          "a leather-wrapped spear, made at the bench, swings as a weapon");
                    sp.set_at_station("");
                    // PADDED WOOL: each wool piece made over with two sponges, at a bench
                    // that has a press beside it. More of everything, and still light.
                    const int sponge = SI.find("sponge"), oil2 = SI.find("olive_oil");
                    const char* pads[] = {"padded_hood", "padded_tunic", "padded_leggings", "padded_wraps"};
                    float pa = 0.0f, pk = 0.0f, pp = 0.0f, lp = 0.0f, through = 0.0f, plain = 0.0f;
                    bool padded = sponge >= 0 && oil2 >= 0;
                    for (int k = 0; k < engine::player::kWearCloth && padded; ++k) {
                        const int a = SI.find(pads[k]), b = SI.find(light[k]), ra = SR.find(pads[k]);
                        padded = a >= 0 && b >= 0 && ra >= 0 && SR[ra].station == "workbench" && SR[ra].station_level == 2 && SI[a].wear.slot == k && SR[ra].cost.size() == 2 &&
                                 SR[ra].cost[0].item == light[k] && SR[ra].upgrade_of == light[k] && SR[ra].cost[1].item == "sponge" && SR[ra].cost[1].count == 2 && SI[a].wear.look.quilt_m > 0.0f && SI[a].durability > SI[b].durability;
                        if (!padded) break;
                        pa += SI[a].wear.armor; pk += SI[a].wear.weight_kg; pp += SI[a].wear.poise; lp += SI[b].wear.poise;
                        through += SI.wear.body[k] * SI[a].wear.takes.by[engine::kBlunt];
                        plain += SI.wear.body[k] * SI[b].wear.takes.by[engine::kBlunt];
                    }
                    std::snprintf(b3, sizeof b3, "padded wool: armour %.2f (wool %.2f), poise %.1f (%.1f), blunt x%.2f of wool's, %.1f kg, a %s load", pa, la, pp, lp, through / (std::max)(plain, 1e-3f), pk, SI.tuning.load_for(pk).name.c_str());
                    check(padded && std::fabs(pa - 1.6f * la) < 1e-3f && std::fabs(pp - 2.0f * lp) < 1e-3f && std::fabs(through / plain - 0.7f) < 0.02f && std::fabs(pk - 5.0f) < 1e-3f && SI.tuning.load_for(pk).name == "light", b3);
                    if (padded) {
                        const int r_pt = SR.find("padded_tunic"), t_wool = SI.find("wool_tunic"), t_pad = SI.find("padded_tunic");
                        check(!sp.known(r_pt), "with no sponge ever held, no padding");
                        sp.give(sponge, 3);
                        check(sp.known(r_pt), "a wool tunic and a sponge teach the padded one");
                        sp.set_stations({{"workbench", 2}});
                        sp.set_at_station("workbench", 1);
                        check(sp.craft(r_pt) == CraftResult::LowStation, "not at a plain bench");
                        sp.set_at_station("workbench", 2);
                        check(sp.craft(r_pt) == CraftResult::Ok && sp.inventory().count_of(t_wool) == 0 && sp.inventory().count_of(sponge) == 1 && sp.inventory().count_of(t_pad) == 1,
                              "with the press beside it: the wool tunic and two sponges are a padded tunic");
                        const Survival::RepairRule mend = sp.repair_rule(t_pad);
                        check(mend.item == wool && mend.station == "workbench", "and it is mended with wool, at any bench");
                        sp.set_at_station("");
                    }
                    // What the oil is for, all by hand.
                    sp.give(oil2, 3);
                    const int r_os = SR.find("oiled_sponge"), os = SI.find("oiled_sponge");
                    check(r_os >= 0 && os >= 0 && SI[os].kind == engine::player::ItemKind::Remedy && SI[os].remedy.heal_s == 1.0f && SI[os].remedy.duration_s == 30.0f &&
                              sp.craft(r_os) == CraftResult::Ok && sp.inventory().count_of(os) == 2 && sp.inventory().count_of(sponge) == 0 && sp.inventory().count_of(oil2) == 2,
                          "a sponge and an oil are two oiled sponges, made by hand");
                    const char* meats[][2] = {{"cooked_mutton", "oiled_mutton"}, {"cooked_goat", "oiled_goat"}};
                    for (const auto& m : meats) {
                        const int raw = SI.find(m[0]), oiled = SI.find(m[1]), rm = SR.find(m[1]);
                        bool good = raw >= 0 && oiled >= 0 && rm >= 0;
                        if (good) sp.give(raw, 1);
                        good = good && sp.craft(rm) == CraftResult::Ok && sp.inventory().count_of(raw) == 0 && sp.inventory().count_of(oiled) == 1;
                        const engine::player::FoodStats p0 = good ? SI[raw].food : engine::player::FoodStats(), p1 = good ? SI[oiled].food : engine::player::FoodStats();
                        std::snprintf(b3, sizeof b3, "%s, by hand: health %.0f (plain %.0f), stamina %.0f (%.0f), %.0f min", m[1], p1.health, p0.health, p1.stamina, p0.stamina, p1.duration_s / 60.0f);
                        check(good && std::fabs(p1.health - 1.25f * p0.health) <= 0.5f && std::fabs(p1.stamina - 1.25f * p0.stamina) <= 0.5f && p1.duration_s == 1500.0f, b3);
                    }
                    const int r_ob = SR.find("olives_and_berries"), ob = SI.find("olives_and_berries");
                    sp.give(SI.find("olives"), 3);
                    sp.give(SI.find("strawberry"), 4);
                    check(r_ob >= 0 && ob >= 0 && sp.craft(r_ob) == CraftResult::Ok && sp.inventory().count_of(SI.find("olives")) == 0 && sp.inventory().count_of(SI.find("strawberry")) == 0 &&
                              SI[ob].food.health == 12.0f && SI[ob].food.stamina == 28.0f && SI[ob].food.duration_s == 900.0f,
                          "three olives and four berries, by hand: 12 health, 28 stamina, 15 min");
                }
            }
        }
    }

    std::fprintf(f, "\nC. wear and repair (docs/adr-034), on a table this test writes\n");
    {
        FILE* jf = std::fopen("build/craft_test_wear.json", "w");
        std::fprintf(jf, "{\"wear\": {\"dull_from\": 0.5, \"dull_damage\": 0.6, \"warn_at\": 0.2, \"repair_units\": 2, \"station\": \"bench\"},"
                         " \"items\": ["
                         "{\"id\": \"wood\", \"name\": \"Wood\", \"world\": true, \"stack\": 50},"
                         "{\"id\": \"hide\", \"name\": \"Hide\", \"world\": true, \"stack\": 50},"
                         "{\"id\": \"hatchet\", \"name\": \"Hatchet\", \"kind\": \"tool\", \"use\": \"axe\", \"durability\": 10},"
                         "{\"id\": \"rod\", \"name\": \"Rod\", \"kind\": \"tool\", \"use\": \"weapon\"},"
                         "{\"id\": \"jerkin\", \"name\": \"Jerkin\", \"kind\": \"wear\", \"durability\": 10, "
                         "\"wear\": {\"slot\": \"chest\", \"armor\": 4, \"poise\": 5, \"takes\": {\"blunt\": 0.5, \"slash\": 1.5}}},"
                         "{\"id\": \"relic\", \"name\": \"Relic\", \"kind\": \"tool\", \"use\": \"axe\", \"durability\": 10, "
                         "\"repair\": {\"item\": \"hide\", \"units\": 4, \"station\": \"altar\"}}]}\n");
        std::fclose(jf);
        jf = std::fopen("build/craft_test_wear_recipes.json", "w");
        std::fprintf(jf, "{\"recipes\": ["
                         "{\"id\": \"bench\", \"name\": \"Bench\", \"piece\": \"bench\", \"cost\": [{\"item\": \"wood\", \"count\": 4}]},"
                         "{\"id\": \"hatchet\", \"name\": \"Hatchet\", \"item\": \"hatchet\", \"cost\": [{\"item\": \"hide\", \"count\": 1}, {\"item\": \"wood\", \"count\": 3}]},"
                         "{\"id\": \"jerkin\", \"name\": \"Jerkin\", \"item\": \"jerkin\", \"station\": \"bench\", \"cost\": [{\"item\": \"hide\", \"count\": 1}]}]}\n");
        std::fclose(jf);
        ItemTable W;
        RecipeTable WR;
        std::string e;
        const bool ok = W.load("build/craft_test_wear.json", e) && WR.load("build/craft_test_wear_recipes.json", W, e);
        check(ok, "the tables load " + e);
        if (ok) {
            const int wood = W.find("wood"), hide = W.find("hide"), hatchet = W.find("hatchet"), jerkin = W.find("jerkin");
            Survival p;
            p.init(&W);
            p.set_recipes(&WR);
            p.new_character();
            auto near_to = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
            p.give(hatchet, 1);
            p.use_slot(0);
            p.wear_hand(4.0f);
            check(near_to(p.condition(hatchet, p.inventory().at(0).wear), 0.6f) && p.equipped() == 0, "4 of 10 points: at 60%, still in hand");
            check(near_to(W.wear.strength(0.6f), 1.0f) && near_to(W.wear.strength(0.5f), 1.0f) && near_to(W.wear.strength(0.25f), 0.8f) &&
                      near_to(W.wear.strength(0.0f), 0.6f), "its damage: all of it to half worn, 80% at a quarter left, 60% at nothing");
            p.take_messages();
            p.wear_hand(4.0f);
            check(p.take_messages().size() == 1 && !p.take_broke(), "told once as it passes 20%");
            p.wear_hand(5.0f);
            check(p.take_broke() && !p.take_broke() && p.equipped() == -1 && p.inventory().at(0).item == hatchet, "broken: out of the hand, still in the bag");
            p.use_slot(0);
            check(p.equipped() == -1, "and it cannot be taken up");
            // Mending.
            check(p.repairs().empty() && !p.mends_here(), "nothing is mended by hand");
            p.set_at_station("altar");
            check(p.repairs().empty() && p.mends_here(), "nor at a station it was not made for");
            p.set_at_station("bench");
            p.give(wood, 1);
            std::vector<Survival::Repair> r = p.repairs();
            check(r.size() == 1 && r[0].material == wood && r[0].need == 2 && r[0].have == 1 && near_to(r[0].after, 0.5f),
                  "from broken it wants 2 of the wood it is mostly made of; with 1, half");
            check(p.repair(0) == CraftResult::Ok && near_to(p.inventory().at(0).wear, 0.5f) && p.inventory().count_of(wood) == 0, "1 wood: at 50%");
            check(p.repair(0) == CraftResult::Missing && near_to(p.inventory().at(0).wear, 0.5f), "no wood: refused, and nothing changed");
            p.give(wood, 5);
            r = p.repairs();
            check(r.size() == 1 && r[0].need == 1 && p.repair(0) == CraftResult::Ok && p.inventory().at(0).wear == 0.0f &&
                      p.inventory().count_of(wood) == 4, "half worn it wants 1, and is whole");
            check(p.repairs().empty() && p.repair(0) == CraftResult::NothingToMend && p.inventory().count_of(wood) == 4, "whole, there is nothing to mend or pay");
            check(p.repair_rule(jerkin).units == 1 && p.repair_rule(jerkin).item == hide, "never more than a new one takes: the jerkin's one hide");
            const Survival::RepairRule rr = p.repair_rule(W.find("relic"));
            check(rr.item == hide && rr.units == 4 && rr.station == "altar" && p.repair_rule(W.find("rod")).item < 0,
                  "an item's own `repair` row is what mends it; what never wears has none");
            // Clothes.
            int at = p.inventory().at(1).empty() ? 1 : 2;
            p.give(jerkin, 1);
            for (int i = 0; i < Inventory::kSlots; ++i) if (p.inventory().at(i).item == jerkin) at = i;
            p.use_slot(at);
            p.wear_garment(kWearHead, 100.0f);
            check(p.worn(kWearChest) == jerkin && p.worn_wear(kWearChest) == 0.0f, "a blow on the head leaves the chest's alone");
            p.wear_garment(kWearChest, 9.0f);
            check(near_to(p.armor(), 4.0f) && near_to(p.poise_max(), W.tuning.poise.base + 5.0f), "nearly through, it turns a blow as when it was new");
            // Types: the chest is 40% of the body, so half of a blunt blow there is 80%.
            engine::DamageMix blunt, slash;
            slash.share[engine::kBlunt] = 0.0f;
            slash.share[engine::kSlash] = 1.0f;
            {
                Survival v = p;
                check(near_to(v.takes().by[engine::kBlunt], 0.8f) && near_to(v.takes().by[engine::kSlash], 1.2f) && near_to(v.takes().by[engine::kPierce], 1.0f),
                      "a jerkin that halves blunt on 40% of the body: 80% gets through; slash 120%, pierce all");
                check(near_to(v.hit(20.0f, blunt), 12.0f) && near_to(v.hit(20.0f, slash), 20.0f), "20 blunt: 16, less armour 4; 20 slash: 24, less 4");
                v.wear_garment(kWearChest, 5.0f);
                check(near_to(v.takes().by[engine::kBlunt], 1.0f), "broken, it turns no type either");
            }
            check(engine::damage_mix_words(blunt) == "blunt" && engine::damage_takes_words(W[jerkin].wear.takes) == "slash +50%, blunt -50%",
                  "in words: " + engine::damage_takes_words(W[jerkin].wear.takes));
            const char* wrong[][2] = {
                {"a type there is not", "\"types\": {\"slash\": 0.5, \"magic\": 0.5}"}, {"shares under 1", "\"types\": {\"slash\": 0.5}"}};
            for (const auto& x : wrong) {
                FILE* bf = std::fopen("build/craft_test_bad_types.json", "w");
                std::fprintf(bf, "{\"items\": [{\"id\": \"x\", \"name\": \"X\", \"kind\": \"tool\", \"use\": \"axe\", \"tool\": {%s}}]}", x[1]);
                std::fclose(bf);
                ItemTable B;
                std::string why;
                const bool took = B.load("build/craft_test_bad_types.json", why);
                check(!took, std::string("refused: ") + x[0] + " (" + why + ")");
            }
            p.save("build/craft_test_wear.txt", e);
            Survival q;
            q.init(&W);
            q.set_recipes(&WR);
            q.new_character();
            check(q.load("build/craft_test_wear.txt", e) && near_to(q.worn_wear(kWearChest), 0.9f), "worn through a save " + e);
            q.take_off(kWearChest);
            bool kept = false;
            for (int i = 0; i < Inventory::kSlots; ++i) kept = kept || (q.inventory().at(i).item == jerkin && near_to(q.inventory().at(i).wear, 0.9f));
            check(kept, "and off into the bag as worn as it was");
            Survival full = p;
            for (int i = 0; i < Inventory::kSlots; ++i) if (full.inventory().at(i).empty()) full.inventory().add_at(i, wood, 50);
            full.wear_garment(kWearChest, 5.0f);
            check(full.worn(kWearChest) == jerkin && full.armor() == 0.0f && near_to(full.poise_max(), W.tuning.poise.base),
                  "broken with the bag full: it stays on and turns nothing");
            p.wear_garment(kWearChest, 5.0f);
            kept = false;
            for (int i = 0; i < Inventory::kSlots; ++i)
                if (p.inventory().at(i).item == jerkin) { kept = true; p.use_slot(i); }
            check(kept && p.worn(kWearChest) < 0 && p.armor() == 0.0f, "broken: off, in the bag, and not to be put on");
            float carried = 0.0f;
            for (const Carried& c : p.strip_inventory()) if (c.item == "jerkin") carried = c.wear;
            check(carried == 1.0f, "a grave keeps it broken");
        }
        ItemTable S;
        RecipeTable SR2;
        std::string es;
        if (S.load("game/data/items.json", es) && SR2.load("game/data/recipes.json", S, es)) {
            Survival p;
            p.init(&S);
            p.set_recipes(&SR2);
            bool all = true;
            for (int i = 0; i < S.size(); ++i) {
                if (S[i].durability <= 0.0f) continue;
                const Survival::RepairRule rr = p.repair_rule(i);
                std::fprintf(f, "      %-26s %4.0f points, mended with %d %s at %s\n", S[i].name.c_str(), S[i].durability, rr.units,
                             rr.item >= 0 ? S[rr.item].id.c_str() : "NOTHING", rr.station.c_str());
                all = all && rr.item >= 0 && S[rr.item].kind == ItemKind::Resource && SR2.find(rr.station) >= 0;
            }
            check(all, "everything in the shipping table that wears can be mended, at a station that can be built");
        } else check(false, "the shipping tables load " + es);
    }

    std::fprintf(f, "\nD. a thing made over from another (upgrade_of), on a table this test writes\n");
    {
        FILE* jf = std::fopen("build/craft_test_upgrade.json", "w");
        std::fprintf(jf, "{\"items\": ["
                         "{\"id\": \"wood\", \"name\": \"Wood\", \"world\": true, \"stack\": 50},"
                         "{\"id\": \"coat\", \"name\": \"Coat\", \"kind\": \"wear\", \"durability\": 10, \"wear\": {\"slot\": \"chest\", \"armor\": 1}},"
                         "{\"id\": \"mail\", \"name\": \"Mail\", \"kind\": \"wear\", \"durability\": 40, \"wear\": {\"slot\": \"chest\", \"armor\": 3}},"
                         "{\"id\": \"hat\", \"name\": \"Hat\", \"kind\": \"wear\", \"durability\": 10, \"wear\": {\"slot\": \"head\", \"armor\": 1}},"
                         "{\"id\": \"axe\", \"name\": \"Axe\", \"kind\": \"tool\", \"use\": \"axe\", \"durability\": 10},"
                         "{\"id\": \"good_axe\", \"name\": \"Good axe\", \"kind\": \"tool\", \"use\": \"axe\", \"durability\": 20}]}\n");
        std::fclose(jf);
        ItemTable U;
        RecipeTable UR;
        std::string e;
        const auto rows = [&](const std::string& body, RecipeTable& out) {
            FILE* rf = std::fopen("build/craft_test_upgrade_recipes.json", "w");
            std::fprintf(rf, "{\"recipes\": [%s]}\n", body.c_str());
            std::fclose(rf);
            e.clear();
            return out.load("build/craft_test_upgrade_recipes.json", U, e);
        };
        const bool ok = U.load("build/craft_test_upgrade.json", e) &&
            rows("{\"id\": \"mail\", \"item\": \"mail\", \"upgrade_of\": \"coat\", \"cost\": [{\"item\": \"coat\"}, {\"item\": \"wood\", \"count\": 1}]},"
                 "{\"id\": \"good_axe\", \"item\": \"good_axe\", \"upgrade_of\": \"axe\", \"cost\": [{\"item\": \"axe\"}, {\"item\": \"wood\", \"count\": 1}]},"
                 "{\"id\": \"hat\", \"item\": \"hat\", \"cost\": [{\"item\": \"coat\"}]}", UR);
        check(ok, "the tables load " + e);
        if (ok) {
            const int wood = U.find("wood"), coat = U.find("coat"), mail = U.find("mail"), axe = U.find("axe"), good = U.find("good_axe");
            const int r_mail = UR.find("mail"), r_good = UR.find("good_axe"), r_hat = UR.find("hat");
            auto near_to = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
            const auto fresh = [&](Survival& p) { p.init(&U); p.set_recipes(&UR); p.new_character(); p.give(wood, 5); };
            Survival p;
            fresh(p);
            p.give(coat, 1);
            p.use_slot(1);
            p.wear_garment(kWearChest, 5.0f);
            check(p.worn(kWearChest) == coat && p.have_for(r_mail, coat) == 1 && p.at_hand(coat) == 0 && p.short_of(r_mail).empty() && p.can_craft(r_mail) == CraftResult::Ok,
                  "the coat they have on counts towards what it is made over into");
            check(p.have_for(r_hat, coat) == 0 && p.craft(r_hat) == CraftResult::Missing && p.worn(kWearChest) == coat, "... and towards nothing else: a hat is not cut from it");
            {
                Survival q = p;                 // a whole spare in the bag
                q.give(coat, 1);
                check(q.craft(r_mail) == CraftResult::Ok && q.worn(kWearChest) == mail && near_to(q.worn_wear(kWearChest), 0.5f) && q.inventory().count_of(coat) == 1 &&
                          q.inventory().count_of(mail) == 0 && q.inventory().count_of(wood) == 4,
                      "half worn, it is half worn mail, on them; the spare is left alone");
                check(q.armor() == 3.0f, "and it turns blows as mail does");
            }
            {
                Survival q = p;                 // a bag with no room at all
                for (int i = 0; i < Inventory::kSlots; ++i) if (q.inventory().at(i).empty()) q.inventory().add_at(i, axe, 1);
                check(q.craft(r_mail) == CraftResult::Ok && q.worn(kWearChest) == mail, "with the bag full it wants no room");
            }
            {
                Survival q = p;
                q.inventory().remove(wood, 5);
                check(q.craft(r_mail) == CraftResult::Missing && q.worn(kWearChest) == coat && near_to(q.worn_wear(kWearChest), 0.5f), "short of the rest, nothing changes");
            }
            {
                Survival q;                     // none on: the least worn in the bag
                fresh(q);
                q.give(coat, 1, 0.75f);
                q.give(coat, 1, 0.25f);
                float wear = -1.0f, left = -1.0f;
                const bool made = q.craft(r_mail) == CraftResult::Ok;
                for (int i = 0; i < Inventory::kSlots; ++i) {
                    if (q.inventory().at(i).item == mail) wear = q.inventory().at(i).wear;
                    if (q.inventory().at(i).item == coat) left = q.inventory().at(i).wear;
                }
                check(made && q.worn(kWearChest) < 0 && near_to(wear, 0.25f) && near_to(left, 0.75f), "with none on, the less worn of two in the bag, and it stays in the bag");
            }
            {
                Survival q;                     // the one out of a chest, a worn one in the bag's stead
                fresh(q);
                q.give(coat, 1);
                q.inventory().remove(coat, 1);
                std::vector<int> held(size_t(U.size()), 0);
                held[size_t(coat)] = 1;
                q.set_chests(held);
                const Survival::Holding lack = q.short_of(r_mail);
                check(q.can_craft(r_mail) == CraftResult::Ok && lack.size() == 1 && lack[0].first == coat && q.craft(r_mail, lack) == CraftResult::Ok && q.inventory().count_of(mail) == 1,
                      "with none on and none in the bag, the one in a chest");
            }
            {
                Survival q;                     // a tool, in the hand, with a spare before it in the bag
                fresh(q);
                q.give(axe, 1);
                q.give(axe, 1);
                q.use_slot(2);
                q.wear_hand(4.0f);
                check(q.craft(r_good) == CraftResult::Ok && q.equipped() == 2 && q.inventory().at(2).item == good && near_to(q.inventory().at(2).wear, 0.4f) &&
                          q.inventory().at(1).item == axe && q.inventory().at(1).wear == 0.0f, "the axe in hand, not the spare, and the better one is in hand");
            }
            check(p.repair_rule(mail).item == wood, "it is mended with what went into it, not with another coat");
            {
                Survival q = p;
                q.set_free_materials(true);
                check(q.craft(r_mail) == CraftResult::Ok && q.worn(kWearChest) == coat && q.inventory().count_of(mail) == 1, "with free materials nothing is taken, off them or otherwise");
            }
            const char* wrong[][2] = {
                {"an upgrade of what is not in its cost", "{\"id\": \"x\", \"item\": \"mail\", \"upgrade_of\": \"coat\", \"cost\": [{\"item\": \"wood\"}]}"},
                {"an upgrade of two", "{\"id\": \"x\", \"item\": \"mail\", \"upgrade_of\": \"coat\", \"cost\": [{\"item\": \"coat\", \"count\": 2}]}"},
                {"an upgrade worn somewhere else", "{\"id\": \"x\", \"item\": \"hat\", \"upgrade_of\": \"coat\", \"cost\": [{\"item\": \"coat\"}]}"},
                {"an upgrade of a tool into a garment", "{\"id\": \"x\", \"item\": \"hat\", \"upgrade_of\": \"axe\", \"cost\": [{\"item\": \"axe\"}]}"},
                {"an upgrade that makes two", "{\"id\": \"x\", \"item\": \"mail\", \"count\": 2, \"upgrade_of\": \"coat\", \"cost\": [{\"item\": \"coat\"}]}"}};
            for (const auto& x : wrong) {
                RecipeTable B;
                const bool took = rows(x[1], B);
                check(!took, std::string("refused: ") + x[0] + " (" + e + ")");
            }
        }
    }

    std::fprintf(f, "\n%d failure%s\n", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

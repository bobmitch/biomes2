// --skills-test (docs/adr-019-skills.md): the skills' rules, with no device.
// A. the curve on the shipping table; B. a table it writes itself -- the
// effects, a perk, level-ups, death, a save's round trip; C. what the loader
// refuses; D. the drains and the toasts through Survival; E. sneaking in
// the stealth model; F. the shipping tables agree with each other. The
// swing, the crit and pick-up reach go through the window's own paths in
// --wildlife-test W14, and woodcutting through --fell.
int run_skills_test(const engine::TestRun&) {
    using namespace engine::player;
    std::remove("build/skills_test.txt");
    FILE* f = std::fopen("build/skills_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) ++fails;
    };
    char buf[400];
    auto close_to = [](double a, double b, double tol) { return std::fabs(a - b) <= tol; };

    // --- A. the shipping curve ------------------------------------------
    std::fprintf(f, "A. the curve, game/data/skills.json\n");
    SkillTable S;
    std::string err;
    const bool sok = S.load("game/data/skills.json", err);
    check(sok, "skills.json loads " + err);
    if (!sok) { std::fclose(f); return 1; }
    double total = 0.0, to10 = 0.0, to50 = 0.0;
    for (int l = 0; l < 100; ++l) {
        total += S.need(l);
        if (l < 10) to10 += S.need(l);
        if (l < 50) to50 += S.need(l);
    }
    std::snprintf(buf, sizeof buf, "need: level 0 %.2f, 9 %.2f, 49 %.2f, 99 %.2f; total to 10 %.0f, to 50 %.0f, to 100 %.0f XP",
                  S.need(0), S.need(9), S.need(49), S.need(99), to10, to50, total);
    check(close_to(S.need(0), 1.0, 1e-4) && S.need(99) > S.need(49) && S.need(49) > S.need(9) && S.need(100) == 0.0f, buf);
    check(to10 < to50 / 10.0, "fast at first: the first 10 levels cost under a tenth of the first 50");

    // --- B. a table of its own -------------------------------------------
    std::fprintf(f, "\nB. the rules, on build/skills_test.json\n");
    {
        FILE* jf = std::fopen("build/skills_test.json", "w");
        std::fprintf(jf, "{\"curve\": {\"base\": 1, \"scale\": 0, \"power\": 1}, \"xp_scale\": 1,\n"
                         " \"xp\": {\"sprint_per_s\": 1, \"jump\": 1, \"sneak_per_s\": 1, \"swim_per_s\": 1, \"chop\": 1, \"pickup\": 1, \"hit\": 1},\n"
                         " \"actions\": {\"sprint\": \"run\"},\n"
                         " \"skills\": [ {\"_note\": \"a comment row\"},\n"
                         "  {\"id\": \"run\", \"name\": \"Run\", \"effects\": [{\"effect\": \"stamina_mult\", \"at0\": 1, \"at100\": 0.5},\n"
                         "     {\"effect\": \"crit_chance\", \"from\": 50, \"start\": 0.1, \"end\": 0.3, \"name\": \"crits\"}]},\n"
                         "  {\"id\": \"fast\", \"name\": \"Fast\", \"rate\": 2}\n"
                         " ]}\n");
        std::fclose(jf);
        SkillTable T;
        const bool tok = T.load("build/skills_test.json", err);
        check(tok && T.size() == 2, "the test table loads, a _note row skipped " + err);
        if (!tok) { std::fclose(f); return 1; }
        Skills k;
        k.set_table(&T);
        const int run = T.find("run"), fast = T.find("fast");
        check(T.skill_for(Action::Sprint) == run && T.skill_for(Action::Jump) < 0, "actions bind sprint to run, and jump to nothing");
        check(k.effect(run, Effect::StaminaMult) == 1.0f && k.effect(run, Effect::CritChance) == 0.0f &&
                  k.effect(run, Effect::DamageMult) == 1.0f && k.effect(-1, Effect::StaminaMult) == 1.0f,
              "at 0: every effect neutral, and an effect it has not got, and no skill at all");
        check(close_to(k.effect_at(run, Effect::StaminaMult, 50.0f), 0.75, 1e-5) &&
                  close_to(k.effect_at(run, Effect::StaminaMult, 100.0f), 0.5, 1e-5),
              "stamina_mult 1 -> 0.5: 0.75 at 50, 0.5 at 100");
        check(k.effect_at(run, Effect::CritChance, 49.9f) == 0.0f && close_to(k.effect_at(run, Effect::CritChance, 50.0f), 0.1, 1e-5) &&
                  close_to(k.effect_at(run, Effect::CritChance, 75.0f), 0.2, 1e-5) && close_to(k.effect_at(run, Effect::CritChance, 100.0f), 0.3, 1e-5),
              "a perk from 50: nothing at 49.9, 0.1 at 50, 0.2 at 75, 0.3 at 100");
        // One XP a level on this curve: 2.5 XP is level 2 and halfway.
        const int ups = k.add_xp(run, 2.5f);
        std::snprintf(buf, sizeof buf, "2.5 XP: level %d, progress %.2f, value %.2f, %d level-ups", k.level(run), k.progress(run), k.value(run), ups);
        check(ups == 2 && k.level(run) == 2 && close_to(k.progress(run), 0.5, 1e-5) && close_to(k.value(run), 2.5, 1e-5), buf);
        k.add_xp(fast, 1.0f);
        check(k.level(fast) == 2, "rate 2: one XP is two levels");
        k.take_level_ups();
        k.add_xp(run, 47.5f);
        const std::vector<Skills::LevelUp> u = k.take_level_ups();
        bool perk50 = false;
        for (const Skills::LevelUp& x : u) perk50 = perk50 || (x.level == 50 && x.perk == "crits");
        check(k.level(run) == 50 && perk50, "the level-up to 50 names the perk that unlocked");
        k.add_xp(run, 0.7f);
        k.on_death();
        check(k.level(run) == 50 && k.progress(run) == 0.0f && k.level(fast) == 2,
              "death: every level kept, the progress toward the next gone");
        k.add_xp(run, 1000.0f);
        check(k.level(run) == 100 && k.progress(run) == 0.0f && k.add_xp(run, 5.0f) == 0 && k.value(run) == 100.0f,
              "capped at 100: no progress, no more levels");
        // A save's round trip through the character file, on the shipping
        // item table and this skill table.
        ItemTable I;
        const bool iok = I.load("game/data/items.json", err);
        check(iok, "items.json loads " + err);
        if (iok) {
            Survival a;
            a.init(&I);
            a.set_skill_table(&T);
            a.new_character();
            a.skills().set(run, 37, 0.6f);
            a.skills().set(fast, 4, 0.25f);
            check(a.save("build/skills_test_char.txt", err), "a character with skills saves " + err);
            // An unknown skill in the file is dropped, not refused.
            if (FILE* af = std::fopen("build/skills_test_char.txt", "a")) {
                std::fprintf(af, "skill gone_now 12 0.5\n");
                std::fclose(af);
            }
            Survival b;
            b.init(&I);
            b.set_skill_table(&T);
            b.new_character();
            const bool lok = b.load("build/skills_test_char.txt", err);
            std::snprintf(buf, sizeof buf, "loaded back: run %d + %.2f, fast %d + %.2f", b.skills().level(run), b.skills().progress(run),
                          b.skills().level(fast), b.skills().progress(fast));
            check(lok && b.skills().level(run) == 37 && close_to(b.skills().progress(run), 0.6, 1e-3) && b.skills().level(fast) == 4 &&
                      close_to(b.skills().progress(fast), 0.25, 1e-3), buf);
            b.respawn();
            check(b.skills().level(run) == 37 && b.skills().progress(run) == 0.0f, "Survival::respawn is a death: progress gone, level kept");
            b.new_character();
            check(b.skills().level(run) == 0, "a new character starts at 0");
            // The table changes under the live character (F12): a row added
            // at the FRONT moves every index; the levels come back by id.
            SkillTable T2 = T;
            SkillDef extra;
            extra.id = "new_first";
            T2.skills.insert(T2.skills.begin(), extra);
            Skills live;
            live.set_table(&T);
            live.set(run, 21, 0.3f);
            const SkillTable prev = T;
            live.retable(&T2, prev);
            check(live.level(T2.find("run")) == 21 && live.level(T2.find("new_first")) == 0, "a reload with every index moved: the levels by id");
        }
    }

    // --- C. what the loader refuses --------------------------------------
    std::fprintf(f, "\nC. refusals\n");
    {
        struct Bad { const char* why; const char* json; };
        const Bad bad[] = {
            {"an unknown effect", "{\"skills\": [{\"id\": \"a\", \"effects\": [{\"effect\": \"luck\", \"at100\": 1}]}]}"},
            {"an unknown action", "{\"skills\": [{\"id\": \"a\"}], \"actions\": {\"fly\": \"a\"}}"},
            {"an action naming no skill", "{\"skills\": [{\"id\": \"a\"}], \"actions\": {\"jump\": \"b\"}}"},
            {"a skill twice", "{\"skills\": [{\"id\": \"a\"}, {\"id\": \"a\"}]}"},
            {"a row with no id", "{\"skills\": [{\"name\": \"A\"}]}"},
            {"an effect twice", "{\"skills\": [{\"id\": \"a\", \"effects\": [{\"effect\": \"radius_m\", \"at100\": 1}, {\"effect\": \"radius_m\", \"at100\": 2}]}]}"},
            {"a perk from 100", "{\"skills\": [{\"id\": \"a\", \"effects\": [{\"effect\": \"crit_chance\", \"from\": 100, \"end\": 1}]}]}"},
            {"an unknown xp key", "{\"skills\": [{\"id\": \"a\"}], \"xp\": {\"swimming\": 1}}"},
        };
        for (const Bad& b : bad) {
            FILE* jf = std::fopen("build/skills_test_bad.json", "w");
            std::fputs(b.json, jf);
            std::fclose(jf);
            SkillTable T;
            std::string e;
            const bool loaded = T.load("build/skills_test_bad.json", e);
            check(!loaded && T.size() == 0, std::string("refused: ") + b.why + " -- " + e);
        }
    }

    // --- D. the drains and the toasts, through Survival --------------------
    std::fprintf(f, "\nD. Survival: the sprint drain, its XP and the toast\n");
    {
        ItemTable I;
        if (I.load("game/data/items.json", err)) {
            Survival s;
            s.init(&I);
            s.set_skill_table(&S);
            s.new_character();
            s.journal().take_toasts();
            Motion m;
            m.body = m.moving = m.sprinting = m.grounded = true;
            // XP gathered in all, whatever level it reached.
            auto total = [&](int sk) {
                double x = s.skills().progress(sk);
                for (int l = 0; l < s.skills().level(sk); ++l) x += S.need(l);
                return x;
            };
            const float s0 = s.stamina();
            for (int i = 0; i < 25; ++i) s.update(0.1f, m);
            const float drop0 = s0 - s.stamina();
            const int spr = S.skill_for(Action::Sprint);
            const int lvl = s.skills().level(spr);
            std::vector<JournalEntry> t = s.journal().take_toasts();
            bool toast = false;
            for (const JournalEntry& e : t) toast = toast || (e.cat == JournalCat::Skill && e.text.find("Sprinting rose to 1") != std::string::npos);
            std::snprintf(buf, sizeof buf, "2.5 s sprinting from level 0: stamina -%.2f (%.0f), %.2f XP, sprinting level %d, toast %s", drop0,
                          I.tuning.sprint_drain * 2.5f, total(spr), lvl, toast ? "raised" : "MISSING");
            check(close_to(drop0, I.tuning.sprint_drain * 2.5f, 0.15) && close_to(total(spr), S.xp_sprint_s * 2.5, 1e-3) && lvl >= 1 && toast, buf);
            s.skills().set(spr, 100);
            const float s1 = s.stamina();
            for (int i = 0; i < 25; ++i) s.update(0.1f, m);
            const float drop100 = s1 - s.stamina();
            const float k100 = S.skills[size_t(spr)].effects[0].end;
            std::snprintf(buf, sizeof buf, "2.5 s sprinting at 100: stamina -%.2f (%.2f, x%.2f)", drop100, I.tuning.sprint_drain * 2.5f * k100, k100);
            check(close_to(drop100, I.tuning.sprint_drain * 2.5f * k100, 0.05), buf);
            // Sneaking: moving crouched trains it, faster with a creature near.
            const int sn = S.skill_for(Action::Sneak);
            Motion c;
            c.body = c.moving = c.grounded = c.crouching = true;
            s.update(1.0f, c);
            const double alone = total(sn);
            s.skills().set(sn, 0);
            c.creature_near = true;
            s.update(1.0f, c);
            const double near_x = total(sn);
            std::snprintf(buf, sizeof buf, "a second sneaking: %.2f XP alone, %.2f with a creature near", alone, near_x);
            check(alone > 0.0f && close_to(near_x, alone * S.sneak_near_mult, 1e-3), buf);
        } else {
            check(false, "items.json loads " + err);
        }
    }

    // --- E. sneaking in the stealth model ---------------------------------
    std::fprintf(f, "\nE. sneaking: quieter and harder to see, crouched only\n");
    {
        ItemTable I;
        I.load("game/data/items.json", err);
        Skills k;
        k.set_table(&S);
        const int sn = S.skill_for(Action::Sneak);
        Stealth st;
        st.set_tuning(I.stealth);
        StealthInput in;
        in.body = in.grounded = in.crouching = true;
        in.speed = 1.2f;
        in.lux = 1000.0f;
        st.update(0.016f, in);
        const float db0 = st.level_db(), v0 = st.visibility();
        k.set(sn, 100);
        in.sneak_db = k.effect(sn, Effect::NoiseDb);
        in.sneak_vis = k.effect(sn, Effect::VisibilityMult);
        st.update(0.016f, in);
        const float db1 = st.level_db(), v1 = st.visibility();
        in.crouching = false;
        st.update(0.016f, in);
        const float stand = st.level_db();
        std::snprintf(buf, sizeof buf, "crouch walk: %.1f dB, vis %.2f at 0; %.1f dB, vis %.2f at 100; standing at 100 %.1f dB (walk %.1f)",
                      db0, v0, db1, v1, stand, I.stealth.walk_db);
        check(close_to(db1, db0 + in.sneak_db, 1e-3) && close_to(v1, v0 * in.sneak_vis, 1e-4) && in.sneak_db < 0.0f &&
                  close_to(stand, I.stealth.walk_db, 0.5), buf);
        const float heard0 = engine::perception::hear_distance(db0, 20.0f, 34.0f);
        const float heard1 = engine::perception::hear_distance(db1, 20.0f, 34.0f);
        std::snprintf(buf, sizeof buf, "the satyr hears a crouch walk to %.2f m at sneaking 0, %.2f m at 100", heard0, heard1);
        check(heard1 < heard0, buf);
    }

    // --- F. the shipping tables agree ----------------------------------------
    std::fprintf(f, "\nF. the shipping tables\n");
    {
        ItemTable I;
        I.load("game/data/items.json", err);
        const std::string bad = skills_unknown(S, I);
        check(bad.empty(), "every tool's skill and use is in skills.json " + bad);
        check(S.find(I.tuning.fist.skill) >= 0, "the fist trains " + I.tuning.fist.skill);
        for (Action a : {Action::Sprint, Action::Jump, Action::Sneak, Action::Swim, Action::Chop, Action::Pickup})
            check(S.skill_for(a) >= 0, std::string("the action '") + action_name(a) + "' trains " +
                                           (S.skill_for(a) >= 0 ? S[S.skill_for(a)].id : std::string("NOTHING")));
        const int pk = S.skill_for(Action::Pickup);
        Skills k;
        k.set_table(&S);
        std::snprintf(buf, sizeof buf, "pick-up reach: %.2f m at 0, %.2f m at 50, %.2f m at 100", k.effect_at(pk, Effect::RadiusM, 0.0f),
                      k.effect_at(pk, Effect::RadiusM, 50.0f), k.effect_at(pk, Effect::RadiusM, 100.0f));
        check(close_to(k.effect_at(pk, Effect::RadiusM, 0.0f), 0.5, 1e-4) && close_to(k.effect_at(pk, Effect::RadiusM, 100.0f), 5.0, 1e-4), buf);
        const int th = S.find("thrown");
        check(th >= 0 && S[th].hidden_at_zero, "thrown is in the table and hidden while nothing trains it");
        int axe = I.find("axe");
        const int ax = axe >= 0 ? S.find(I[axe].tool.skill) : -1;
        k.set(ax, 100);
        std::snprintf(buf, sizeof buf, "axes at 100: damage x%.2f, crit %.0f%% at x%.1f; at 49: crit %.0f%%",
                      k.effect(ax, Effect::DamageMult), k.effect(ax, Effect::CritChance) * 100.0f, k.effect(ax, Effect::CritMult),
                      k.effect_at(ax, Effect::CritChance, 49.0f) * 100.0f);
        check(ax >= 0 && k.effect(ax, Effect::DamageMult) > 1.0f && k.effect(ax, Effect::CritChance) > 0.0f &&
                  k.effect_at(ax, Effect::CritChance, 49.0f) == 0.0f, buf);
    }

    std::fprintf(f, "\n%d failure%s\n", fails, fails == 1 ? "" : "s");
    std::fclose(f);
    return fails;
}

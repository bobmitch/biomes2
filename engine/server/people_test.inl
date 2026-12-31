// --copy-test people (docs/adr-036 phase 3): SOMEBODY ELSE'S BODY through the window's own
// functions. Two friends do the same things side by side: one the host moves itself, one at
// another machine (a Player and a Voice of its own here, heard of by the queue alone), and
// each is drawn in the host's world and in a copy of it, at 0 and at 150 ms with 2% lost.
// What is drawn is held against a body posed from what they really did.
// build/people_test.txt, exit code = failures; stills build/people_<host|copy>_<ms>_<what>.bmp.
// Included by main.cpp.

int run_copy_people() {
    using engine::player::Player;
    // BIOMES_PEOPLE_LINE=0..3: that one of the four alone, into a report of its own, so that
    // they can be run beside each other.
    const char* one = std::getenv("BIOMES_PEOPLE_LINE");
    const int only = one ? std::atoi(one) : -1;
    FILE* f = std::fopen(one ? ("build/people_test_" + std::string(one) + ".txt").c_str() : "build/people_test.txt", "w");
    if (!f) return 1;
    int fails = 0;
    char buf[600];
    auto check = [&](bool ok, const std::string& what) {
        std::fprintf(f, "%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
        std::fflush(f);
        if (!ok) ++fails;
    };
    const float dt = 1.0f / 60.0f;
    static float tsim = 0.0f;
    std::string err;
    g_creatures.clear();
    g_creature_table.spawns.clear();
    g_walk = g_surv_run = g_captured = true;
    new_game(11.0f);
    g_world.set_game_time(g_clock.seconds());
    g_world.set_sea_state(0.0f);
    g_world.set_rain(0.0f);
    g_renderer.set_vsync(false);
    g_renderer.set_ev100_fixed(14.0f);
    g_cam_dist = g_cam_dist_now = 4.5f;
    g_link_live = true;

    Player host_friend, twin;             // the one here, and what the host has of the one who is not
    ElsewhereFriend far_friend;
    host_friend.id = 2;
    host_friend.name = "Theseus";
    join_world(host_friend);
    twin.id = 3;
    twin.name = "Ariadne";
    twin.elsewhere = true;
    join_world(twin);
    Player& theirs = far_friend.p;
    far_friend.open(3, "Ariadne");
    g_feed.join(3);
    Player* both[2] = {&host_friend, &theirs};
    host_friend.on_foot = theirs.on_foot = true;

    // The pose they are really in, by their own animators: hand, other hand and head, from the feet.
    typedef std::array<float, 9> Pose;
    struct Of {
        sv::People real;
        engine::CharacterAnimator anim;
        std::vector<Pose> was, seen;          // a frame each
        std::vector<int> begun, seen_begun;
        int missing = 0, cuts = 0;
        uint32_t cuts0 = 0;
        size_t begun_at = 0;
        float late = 0.0f;
    } of[2];
    const engine::CharacterModel& man = g_renderer.character().model();
    const int joints[3] = {man.find("hand_r"), man.find("hand_l"), man.find("Head")};
    auto pose_of = [&](const engine::CharacterAnimator& a, const float feet[3], float yaw) {
        Pose p;
        for (int j = 0; j < 3; ++j) {
            float w[3] = {0, 0, 0};
            a.joint_world(joints[j], feet, yaw, w);
            for (int k = 0; k < 3; ++k) p[size_t(j * 3 + k)] = w[k] - feet[k];
        }
        return p;
    };
    double real_t = 0.0;
    size_t frames = 0;
    bool noting = false;
    std::function<void(Player&, float)> script;       // what they do, a frame of it
    auto tick = [&](float step) {
        MSG msg = {};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        real_t += double(step);
        for (int i = 0; i < 2; ++i) {
            Player& p = *both[i];
            p.flinched += i ? step : 0.0f;            // the one here is counted with everybody
            friend_clocks(p, step);
            if (script) script(p, step);
        }
        far_friend.speak(step);
        link_frame(tsim, step);
        step_window_physics(step, tsim, 0.0f, 0.0f, false, 0.0f);
        update_character(step, tsim, 0.0f, 0.0f);
        others_frame(step);
        g_clock.run(step);
        g_world.set_game_time(g_clock.seconds());
        place_walk_camera(step);
        publish_character();
        felling_frame(g_feet[0], g_feet[2]);
        drops_frame(step);
        thrown_frame(step);
        build_frame(step);
        build_lights_frame();
        creatures_frame(step, false, float(g_res_w) / float(g_res_h));
        copy_host_frame(tsim);
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), drawn_time(tsim), v);
        g_renderer.render(v);
        if (g_nav_ok) g_nav.update(g_feet[0], g_feet[2], kNavRadius);
        tsim += step;
        ++frames;
        for (int i = 0; i < 2; ++i) {
            const Player& p = *both[i];
            Of& o = of[i];
            o.real.begin();
            o.real.see(p.id, body_place(p), real_t, false, person_state(p), g_items, step);
            o.real.end();
            if (o.real.all().empty()) continue;
            const sv::Person& r = o.real.all()[0];
            if (!o.anim.ready()) { o.anim.bind(&man, g_anim.clips() ? &g_anim_lib : nullptr); o.anim.set_scale(g_anim.scale()); }
            // As its own machine poses it: the same rules, with the clip begun where it is.
            engine::LocomotionInput in;
            in.dt = step;
            int item = -1;
            fellow_input(r, in, item);
            if (r.began && r.act == sv::Act::Swing && !in.move) {
                const engine::player::ToolStats& t = g_items.valid(r.with) ? g_items[r.with].tool : g_items.tuning.fist;
                o.anim.trigger_action(t.anim.c_str(), t.anim_s);
            }
            if (r.began && r.act == sv::Act::Flinch) o.anim.trigger_action("Hit_Chest", 0.0f);
            if (r.stagger >= 0.0f || r.act == sv::Act::Dodge || r.act == sv::Act::Guard) o.anim.set_action_time(-1.0f);
            o.anim.update(in);
            const auto fw = g_fellows.find(p.id);
            const sv::Person* s = nullptr;
            for (const sv::Person& q : drawn_people()) if (q.id == p.id) s = &q;
            if (!noting) continue;
            o.was.push_back(pose_of(o.anim, p.feet, p.yaw));
            if (r.began) { o.begun.push_back(int(r.act)); o.begun_at = o.was.size(); }
            if (!s || fw == g_fellows.end()) { ++o.missing; o.seen.push_back(Pose()); continue; }
            o.seen.push_back(pose_of(fw->second.anim, fw->second.at, fw->second.yaw));
            if (s->began) { o.seen_begun.push_back(int(s->act)); o.late = (std::max)(o.late, float(o.was.size() - o.begun_at) * step); }
            o.cuts = int(s->cuts - o.cuts0);
        }
    };
    auto run = [&](float s) { for (float t = 0.0f; t < s; t += dt) tick(dt); };
    auto ground = [&](float x, float z) { return friend_ground(x, z); };
    // A frame is seen part of the way between two of theirs: from the straight line of the two.
    auto off_line = [](const std::vector<Pose>& path, size_t k, const Pose& q) {
        if (k + 1 >= path.size()) return 9.0f;
        const Pose &a = path[k], &b = path[k + 1];
        float ab = 0.0f, aq = 0.0f;
        for (size_t j = 0; j < 9; ++j) { ab += (b[j] - a[j]) * (b[j] - a[j]); aq += (q[j] - a[j]) * (b[j] - a[j]); }
        const float u = ab > 1.0e-9f ? (std::max)(0.0f, (std::min)(1.0f, aq / ab)) : 0.0f;
        float m = 0.0f;
        for (size_t j = 0; j < 9; j += 3) {
            float d = 0.0f;
            for (size_t c = j; c < j + 3; ++c) { const float e = q[c] - a[c] - (b[c] - a[c]) * u; d += e * e; }
            m = (std::max)(m, std::sqrt(d));
        }
        return m;
    };
    g_physics.place_character(g_spawn.x, g_spawn.ground + 0.3f, g_spawn.z);
    want_copy(false);
    script = nullptr;
    run(1.0f);
    // Where they stand: beside each other, ahead of the player, looking across the view.
    const float base[2] = {g_feet[0], g_feet[2] + 4.0f};
    auto place = [&](Player& p, float along) {
        p.feet[0] = base[0] + (p.id == 2 ? -1.1f : 1.1f);
        p.feet[2] = base[1] + along;
        p.feet[1] = ground(p.feet[0], p.feet[2]);
        p.yaw = 3.6f;
    };
    for (Player* p : both) {
        place(*p, 0.0f);
        for (const char* id : {"wool_tunic", "wool_leggings", "leather_boots", "leather_cap"}) friend_wear(*p, id);
    }
    auto see = [&](const std::string& path) {
        const engine::Camera was = g_camera;
        float mid[3] = {base[0], 0.0f, base[1]};
        for (int k = 0; k < 3; k += 2) mid[k] = 0.5f * (host_friend.feet[k] + theirs.feet[k]);
        mid[1] = ground(mid[0], mid[2]) + 0.95f;
        g_camera.x = mid[0] - 0.3f;
        g_camera.z = mid[2] - 3.7f;
        g_camera.y = mid[1] + 0.55f;
        g_camera.yaw = std::atan2(mid[0] - g_camera.x, mid[2] - g_camera.z);
        g_camera.pitch = -0.12f;
        g_renderer.character().set_pose(std::vector<float>(), false);      // the player's own is behind the camera
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), drawn_time(tsim), v);
        if (!g_renderer.capture(v, path.c_str(), err)) check(false, path + ": " + err);
        g_camera = was;
    };

    // One thing after another. `go` begins it, `keep` is a frame of it, and `still` is when
    // they are to be looked at, seconds after it began: the one elsewhere is seen that much later.
    const std::vector<FriendThing> things = friend_things();
    const struct { float ping, loss; const char* name; float late; } lines[] = {{0.0f, 0.0f, "0", 0.30f}, {0.15f, 0.02f, "150", 0.75f}};
    size_t shots = 0;
    for (const auto& L : lines) for (int copy = 0; copy < 2; ++copy) {
        if (only >= 0 && only != int(&L - lines) * 2 + copy) continue;
        const char* world = copy ? "copy" : "host";
        std::fprintf(f, "\n%s, at %s ms and %.0f%% lost\n", copy ? "A copy of the world" : "The host's world", L.name, double(L.loss) * 100.0);
        g_link.rough(L.ping, L.loss);
        script = nullptr;
        for (Player* p : both) { friend_quiet(*p); place(*p, 0.0f); }
        g_feed.let_jump(2);
        g_feed.let_jump(3);
        want_copy(copy != 0);
        for (int i = 0; i < 4000 && !copy_caught_up(); ++i) tick(dt);
        run(2.6f);                             // one who stands is heard of by the second, each way
        check(drawing_copy() == (copy != 0) && g_fellows.size() == 2 && g_renderer.character().creatures() >= 2, "two people are drawn, and not the player among them");
        // Its stills: of a copy at 150 ms and of the host's world with nothing in the way.
        const bool shoot = (copy != 0) == (L.ping > 0.0f);
        const float behind = L.ping > 0.0f ? 0.45f : 0.20f;
        for (Of& o : of) { o.was.clear(); o.seen.clear(); o.begun.clear(); o.seen_begun.clear(); o.missing = o.cuts = 0; o.late = 0.0f; }
        for (const sv::Person& q : drawn_people()) if (q.id == 2 || q.id == 3) of[q.id - 2].cuts0 = q.cuts;
        noting = true;
        std::string worst_name[2];
        float worst[2] = {0.0f, 0.0f}, unseen[2] = {0.0f, 0.0f};
        std::string lamp, plates;
        bool walked = false;                   // the thing before this one had their feet going round
        for (const FriendThing& th : things) {
            const size_t from = of[0].was.size();
            float t = 0.0f;
            host_friend.surv.respawn();            // burning is real to the one here
            for (Player* p : both) { friend_quiet(*p); if (th.poses) p->yaw = 3.6f; th.go(*p); }
            script = [&](Player& p, float step) { th.keep(p, t, step); };
            bool shot = false;
            const float all = th.length + behind + 0.3f;
            for (; t < all; t += dt) {
                tick(dt);
                if (shoot && !shot && t >= th.still + 0.5f * behind) {
                    shot = true;
                    noting = false;
                    see(std::string("build/people_") + world + "_" + L.name + "_" + th.name + ".bmp");
                    noting = true;
                    ++shots;
                }
                if (std::string(th.name) == "torch" && t > 1.0f && lamp.empty()) {
                    int lit = 0;
                    for (int id : {2, 3}) {
                        const auto fw = g_fellows.find(id);
                        float hand[3];
                        if (fw == g_fellows.end() || !fw->second.anim.joint_world(joints[0], fw->second.at, fw->second.yaw, hand)) continue;
                        for (const engine::LocalLight& l : g_renderer.lights())
                            if (l.id == fw->second.torch) lit += std::hypot(std::hypot(l.pos[0] - hand[0], l.pos[1] - hand[1]), l.pos[2] - hand[2]) < 0.9f ? 1 : 0;
                    }
                    lamp = std::to_string(lit);
                }
            }
            const bool after = walked;
            walked = !th.poses;
            if (!th.poses) continue;
            // Every pose they were in is seen within a moment, and none is seen that they were not in.
            const size_t back = size_t(L.late / dt) + 1;
            for (int i = 0; i < 2; ++i) {
                const Of& o = of[i];
                const size_t end = from + size_t(th.length / dt);
                for (size_t k = from + 12 + (after ? back : 0); k < end && k < o.was.size(); ++k) {
                    float best = 9.0f, had = 9.0f;
                    for (size_t j = k; j < o.seen.size() && j <= k + back; ++j) best = (std::min)(best, off_line(o.seen, j, o.was[k]));
                    for (size_t j = k > back ? k - back : 0; j <= k; ++j) had = (std::min)(had, off_line(o.was, j, o.seen[k]));
                    if (best > unseen[i]) { unseen[i] = best; worst_name[i] = th.name; }
                    worst[i] = (std::max)(worst[i], had);
                }
            }
        }
        noting = false;
        for (int i = 0; i < 2; ++i) {
            const Of& o = of[i];
            const char* who = i ? "the one elsewhere" : "the one here";
            std::snprintf(buf, sizeof buf, "%s: in all of %zu frames (%d without), every pose of the hands and head is seen, to %.0f cm (%s), and none that was not theirs, to %.0f", who, o.seen.size(), o.missing,
                          double(unseen[i]) * 100.0, worst_name[i].c_str(), double(worst[i]) * 100.0);
            check(o.missing == 0 && unseen[i] < 0.14f && worst[i] < 0.14f, buf);
            std::string b;
            for (int a : o.seen_begun) b += std::to_string(a) + " ";
            std::snprintf(buf, sizeof buf, "... each thing they begin is begun once (%zu of %zu: %s), at most %.2f s after; and they are never put anywhere (%d)", o.seen_begun.size(), o.begun.size(), b.c_str(),
                          double(o.late), o.cuts);
            check(o.seen_begun == o.begun && o.begun.size() >= 7 && o.late < L.late && o.cuts == 0, buf);
        }
        check(lamp == "2", "a torch in each one's hand is a light there (" + lamp + ")");
        // What is worn and held, and the name over them.
        {
            for (Player* p : both) { friend_quiet(*p); friend_hold(*p, "stone_axe"); }
            script = nullptr;
            run(behind + 0.6f);
            const float to[2] = {base[0] - g_camera.x, base[1] - g_camera.z};
            g_camera.yaw = std::atan2(to[0], to[1]);
            place_walk_camera(0.0f);
            g_camera.pitch = -0.05f;
            const std::vector<engine::ui::PersonView> v = person_views();
            for (const engine::ui::PersonView& n : v) plates += n.name + " ";
            size_t burning = 0;
            int right = 0;
            for (const sv::Person& q : drawn_people()) {
                if (q.id != 2 && q.id != 3) continue;
                burning += q.is.burning || q.is.lit ? 1 : 0;
                right += q.is == person_state(*both[q.id - 2]) ? 1 : 0;
            }
            size_t lights = 0;
            for (const auto& fw : g_fellows) lights += (fw.second.torch ? 1u : 0u) + (fw.second.shown.light ? 1u : 0u);
            std::snprintf(buf, sizeof buf, "they look what they are (%d of 2), with their names over them (%s), and the torch and the fire are out (%zu, %zu lights)", right, plates.c_str(), burning, lights);
            check(g_fellows[2].clothes == 4 && g_fellows[3].clothes == 4 && g_fellows[2].holds == 2 && g_fellows[3].holds == 2, "... and are drawn in four garments, with an axe and a shield");
            check(right == 2 && v.size() == 2 && plates.find("Theseus") != std::string::npos && plates.find("Ariadne") != std::string::npos && burning == 0 && lights == 0, buf);
        }
        // They die and wake elsewhere with nothing of theirs: the one here as the host has it,
        // a grave and all, the other as their own machine would.
        {
            const uint64_t bodies[2] = {g_fellows[2].body, g_fellows[3].body};
            float between = 0.0f, from[2][2];
            for (int i = 0; i < 2; ++i) { from[i][0] = both[i]->feet[0]; from[i][1] = both[i]->feet[2]; }
            host_friend.surv.damage(1000.0f);
            theirs.surv.strip_inventory();
            place(theirs, 8.0f);
            g_feed.let_jump(3);
            int there[2] = {0, 0}, dressed = 0;
            for (int i = 0; i < 90; ++i) {
                tick(dt);
                for (const sv::Person& q : drawn_people()) {
                    if (q.id != 2 && q.id != 3) continue;
                    const int w = q.id - 2;
                    const float d0 = std::hypot(q.at[0] - from[w][0], q.at[2] - from[w][1]), d1 = std::hypot(q.at[0] - both[w]->feet[0], q.at[2] - both[w]->feet[2]);
                    between = (std::max)(between, (std::min)(d0, d1));
                    if (i <= 60 || d1 > 0.1f) continue;
                    ++there[w];
                    dressed += q.is.wears[0] >= 0 || q.is.hand >= 0 ? 1 : 0;
                }
            }
            const float went = std::hypot(host_friend.feet[0] - from[0][0], host_friend.feet[2] - from[0][1]);
            std::snprintf(buf, sizeof buf, "they die and wake elsewhere (%.1f and 8 m off): there with nothing between (%.2f m), another body to the renderer, and with nothing on (%d of %d and %d)", double(went), double(between), dressed, there[0], there[1]);
            check(went > 2.0f && between < 0.05f && there[0] == 29 && there[1] == 29 && dressed == 0 && g_fellows[2].clothes + g_fellows[3].clothes + g_fellows[2].holds + g_fellows[3].holds == 0 && g_fellows[2].body != bodies[0] && g_fellows[3].body != bodies[1], buf);
            if (shoot) { for (Player* p : both) { place(*p, 0.0f); g_feed.let_jump(p->id); } run(behind + 0.3f); see(std::string("build/people_") + world + "_" + L.name + "_woke.bmp"); ++shots; }
            for (Player* p : both)
                for (const char* id : {"wool_tunic", "wool_leggings", "leather_boots", "leather_cap"}) friend_wear(*p, id);
        }
    }

    // SWIMMING, in the sea nearest: the player in it with them.
    {
        const float sea = g_world.ground().table().sea_level;
        float at[2] = {0, 0};
        bool found = false;
        for (float r = 10.0f; r < 700.0f && !found; r += 6.0f)
            for (int k = 0; k < 48 && !found; ++k) {
                const float a = 0.1309f * float(k), x = g_spawn.x + r * std::sin(a), z = g_spawn.z + r * std::cos(a);
                found = g_world.ground().height(x, z) < sea - 3.0f && g_world.ground().height(x, z + 5.0f) < sea - 3.0f;
                if (found) { at[0] = x; at[1] = z; }
            }
        g_physics.place_character(at[0], sea - 1.2f, at[1]);
        for (Player* p : both) {
            friend_quiet(*p);
            friend_hold(*p, nullptr);
            p->swimming = true;
            p->grounded = false;
            p->yaw = 1.2f;
            p->feet[0] = at[0] - 1.0f;
            p->feet[1] = sea - 1.35f;
            p->feet[2] = at[1] + (p->id == 2 ? 3.4f : 5.0f);
            g_feed.let_jump(p->id);
        }
        script = [&](Player& p, float step) { p.speed = 0.9f; p.feet[0] += 0.9f * std::sin(p.yaw) * step; p.feet[2] += 0.9f * std::cos(p.yaw) * step; };
        run(2.5f);
        const engine::Camera was = g_camera;
        g_camera.x = at[0];
        g_camera.z = at[1];
        g_camera.y = sea + 1.3f;
        g_camera.yaw = 0.15f;
        g_camera.pitch = -0.30f;
        g_renderer.character().set_pose(std::vector<float>(), false);
        engine::ViewConstants v = {};
        fill_view(g_camera, float(g_res_w), float(g_res_h), drawn_time(tsim), v);
        if (!g_renderer.capture(v, "build/people_copy_150_swim.bmp", err)) check(false, "people_swim: " + err);
        g_camera = was;
        int swims = 0;
        for (const sv::Person& q : drawn_people()) swims += q.id != g_me.id && q.swimming ? 1 : 0;
        check(found && swims == 2, "they swim, and are seen to");
    }
    // They leave.
    leave_world(twin);
    leave_world(host_friend);
    script = nullptr;
    for (int i = 0; i < 90; ++i) {
        link_frame(tsim, dt);
        creatures_frame(dt, false, 1.7f);
        tsim += dt;
    }
    check(g_fellows.empty() && g_looks.all.size() == 1, "they leave, and nobody is drawn");
    g_link.rough(0.0f, 0.0f);
    want_copy(false);
    link_frame(tsim, dt);
    g_link_live = false;
    std::fprintf(f, "\n%s: %d failed; %zu frames, %zu stills\n", fails ? "FAILURES" : "ALL PASSED", fails, frames, shots);
    std::fclose(f);
    return fails;
}

int run_copy_test(const engine::TestRun& args) {
    const std::string& hl = args.hl;
    // --copy-test world, or people, for the one half of it.
    const bool halves[2] = {hl.find("--copy-test people") == std::string::npos, hl.find("--copy-test world") == std::string::npos};
    return (halves[0] ? run_copy_world() : 0) + (halves[1] ? run_copy_people() : 0);
}

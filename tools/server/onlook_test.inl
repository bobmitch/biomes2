// `server --self-test onlook`, included by server.cpp.
//
// SEEN AND HEARD OF OTHERS (engine/server/onlook.h). Somebody at another machine works
// through everything a player can do near others, and what their own machine shows of it, written
// down beside each act here as main.cpp has it, is held against what is shown
//   - on the machine of a third, who stands by and is told nothing but messages (a guest),
//   - on the host's own, whose request of him it was,
//   - and on their own again, where not one of it may be shown twice.
// BIOMES_ONLOOK=0 leaves the onlookers out, and must fail.

void onlook_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    using engine::TreeFelling;
    using engine::player::ItemTable;
    using engine::player::ToolStats;
    char line[900];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->settle();
    const char* off_env = std::getenv("BIOMES_ONLOOK");
    const bool off = off_env && off_env[0] == '0';
    Simulation& S = s->sim;
    S.watched = true;
    const ItemTable& items = s->items;
    const float home[2] = {s->people[0].feet[0], s->people[0].feet[2]};

    // The host's own player (1), the one who does it all (2), one who stands by (3).
    for (int id = 2; id <= 3; ++id) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        p.look.there = true;
        s->stand(p, home[0] + 3.0f * float(id), home[1]);
        s->people.push_back(p);
    }
    std::map<int, std::unique_ptr<Friend> > friends;
    std::map<int, std::unique_ptr<Picture> > pics;
    std::map<int, std::unique_ptr<Onlook> > eyes;
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Arrived || !friends.count(id)) arrives(id, e); else friends[id]->mirror.hear(e); };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool from_them, const Places& p) { if (from_them) up(id, from_them, p); else if (friends.count(id)) friends[id]->mirror.hear(p); };
    int arrows = 0;
    auto joins = [&](int id) {
        std::unique_ptr<Friend>& f = friends[id];
        f.reset(new Friend);
        if (!f->open(*s, id, err)) { check(false, err.c_str()); return false; }
        pics[id].reset(new Picture);
        pics[id]->init(f->stores, f->mirror);
        pics[id]->drops.set_tuning(items.drops);
        eyes[id].reset(new Onlook);
        Onlook& o = *eyes[id];
        o.init(f->stores, S.props, false);
        o.me = id;
        if (id == 3) o.arrow = [&](const engine::server::Person&, int, float) { ++arrows; };
        if (!off) f->mirror.before = [&o](const Event& e) { o.told(e); };
        s->feed.join(id);
        return true;
    };
    People host_people;
    eyes[1].reset(new Onlook);
    eyes[1]->init(s->stores(), S.props, true);
    eyes[1]->me = 1;
    if (!off) {
        s->host.asked = [&](const Request& q) { eyes[1]->asked(q); };
        s->host.did = [&](const Request& q, const Answer& a) { eyes[1]->did(q, a); };
    }

    // THE ONE WHO DOES IT, as their own machine has them.
    Person own = *s->person(2), third = *s->person(3);
    Shows truth;
    struct Doing { Act act = Act::None; double since = 0.0; int with = -1; float length = 0.0f, lands = -1.0f; std::function<void()> then; } doing;
    double worst_ms = 0.0;
    auto frame = [&](float walk) {
        const float dt = float(kStep);
        if (doing.act != Act::None) {
            const float t = float(s->t - doing.since);
            if (doing.then && t >= doing.lands) { const auto then = doing.then; doing.then = nullptr; then(); }
            if (t >= doing.length) doing = Doing();
        }
        own.act = doing.act;
        own.act_t = doing.act != Act::None ? float(s->t - doing.since) : 0.0f;
        own.with = doing.act != Act::None ? doing.with : -1;
        own.speed = walk;
        if (walk > 0.0f) s->stand(own, own.feet[0] + walk * dt * std::sin(own.yaw), own.feet[2] + walk * dt * std::cos(own.yaw));
        for (Person* p : {&own, &third}) {
            if (!friends.count(p->id)) continue;
            friends[p->id]->mirror.me(Server::body(*p));
            friends[p->id]->mirror.voice.look(p->look);
        }
        s->step(kStep);
        for (auto& f : friends) {
            f.second->world.stream_trees(own.feet[0], own.feet[2], 64.0f, false);
            f.second->world.stream_rocks(own.feet[0], own.feet[2], 64.0f, false);
            f.second->world.stream_forage(own.feet[0], own.feet[2], 64.0f, false);
            f.second->mirror.update(dt);
            pics[f.first]->update(dt, float(s->t));
            f.second->felling.fall_on(pics[f.first]->falling());
            if (!off) eyes[f.first]->update(dt, third.feet, pics[f.first]->people.all(), pics[f.first].get());
            pics[f.first]->take_deaths();
        }
        host_people.begin();
        for (int id = 2; id <= 3; ++id) {
            Tracks::Seen at;
            PersonState is;
            if (s->feed.bodies.drawn(id, at, is)) host_people.see(id, at.p, at.at, at.cut, is, items, dt);
        }
        host_people.end();
        const auto began = std::chrono::steady_clock::now();
        if (!off) eyes[1]->update(dt, third.feet, host_people.all(), nullptr);
        worst_ms = (std::max)(worst_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
    };
    auto wait = [&](float seconds) { for (float t = 0.0f; t < seconds; t += float(kStep)) frame(0.0f); };
    auto quiet = [&] { truth.tally.clear(); for (auto& e : eyes) e.second->shows.tally.clear(); arrows = 0; };
    // To where they are to stand, with the third six metres off, and all of it streamed in.
    auto go = [&](float x, float z) {
        s->stand(own, x, z);
        s->stand(third, x + 4.0f, z + 4.5f);
        s->feed.let_jump(2);
        s->feed.let_jump(3);
        *s->person(2) = own;
        *s->person(3) = third;
        // Waited for, and again after: word of where they were before is still on its way, and
        // sends what stands here off to be fetched again, by threads that keep no step with this.
        auto all_in = [&] {
            s->stream(true);
            for (auto& f : friends) {
                f.second->world.stream_trees(x, z, 64.0f, true);
                f.second->world.stream_rocks(x, z, 64.0f, true);
                f.second->world.stream_forage(x, z, 64.0f, true);
            }
        };
        all_in();
        wait(1.2f);
        all_in();
        quiet();
    };
    auto eye = [&](float e[3]) { for (int k = 0; k < 3; ++k) e[k] = own.feet[k]; e[1] += 1.6f; };
    auto fwd = [&](float f[3]) { const float cp = std::cos(own.pitch); f[0] = cp * std::sin(own.yaw); f[1] = std::sin(own.pitch); f[2] = cp * std::cos(own.yaw); };
    auto face = [&](float x, float y, float z) {
        float e[3];
        eye(e);
        own.yaw = std::atan2(x - e[0], z - e[2]);
        own.pitch = std::atan2(y - e[1], std::hypot(x - e[0], z - e[2]));
    };
    auto tool = [&](int item) -> const ToolStats& { return items.valid(item) ? items[item].tool : items.tuning.fist; };
    // A SWING at a place, and what it does as it lands: as main.cpp's land_swing_now has it.
    auto swing = [&](int item, const std::function<void(const float at[3], const float way[3])>& lands, const float to[3]) {
        own.look.hand = item;
        face(to[0], to[1], to[2]);
        wait(0.25f);
        doing.act = Act::Swing;
        doing.since = s->t;
        doing.with = item;
        doing.length = act_length(items, Act::Swing, item);
        doing.lands = tool(item).impact_s;
        const std::array<float, 3> at = {{to[0], to[1], to[2]}};
        doing.then = [&, item, lands, at] {
            float e[3], w[3];
            eye(e);
            fwd(w);
            truth.swung(e, w, !items.valid(item));
            if (lands) lands(at.data(), w);
        };
        wait(doing.length + 0.1f);
    };
    auto ask = [&](Request q, const std::function<void(const Answer&)>& then = nullptr) {
        eyes[2]->mine(q);
        s->link.ask(2, q, [&, q, then](const Answer& a) { eyes[2]->mine(q, a); if (then) then(a); });
    };
    auto asks = [&](Ask a, uint64_t target, const float at[3], const float way[3], int item) {
        Request q = s->asking(own, a);
        q.target = target;
        for (int k = 0; k < 3; ++k) { q.point[k] = at[k]; q.dir[k] = way[k]; }
        q.damage = tool(item).damage;
        q.tier = tool(item).tier;
        return q;
    };
    static const float kUp[3] = {0.0f, 1.0f, 0.0f};

    int failed = 0, logs = 0;
    std::string how = "";
    const char* only = std::getenv("BIOMES_ONLOOK_ONLY");
    auto text = [](const std::map<std::string, int>& t) { std::string o; for (const auto& k : t) o += (o.empty() ? "" : ", ") + k.first + " " + std::to_string(k.second); return o.empty() ? std::string("nothing") : o; };
    // What they showed against what was shown of it. `alike`: how far apart a count may be.
    // `guest_only`: rows that a host's own machine is told of otherwise (Simulation::Effects).
    auto same = [&](const char* what, int alike = 0, const std::vector<const char*>& guest_only = {}) {
        for (int k = 0; k < 2; ++k) {
            const int id = k == 0 ? 3 : 1;
            std::map<std::string, int> want = truth.tally, got = eyes[id]->shows.tally;
            if (id == 1) for (const char* g : guest_only) { want.erase(g); got.erase(g); }
            bool ok = true;
            for (const auto& w : want) ok = ok && std::abs(w.second - (got.count(w.first) ? got[w.first] : 0)) <= alike && (w.second == 0 || got.count(w.first));
            for (const auto& g : got) ok = ok && (want.count(g.first) || g.second == 0);
            std::snprintf(line, sizeof line, "%s, %s: by who did it %s%s%s", how.c_str(), what, text(want).c_str(), k == 0 ? "; by one who stands by " : "; by the host ", ok ? "the same" : text(got).c_str());
            check(ok, line);
            failed += ok ? 0 : 1;
        }
        // Their own again: only what no request of theirs did.
        std::map<std::string, int> twice = eyes[2]->shows.tally;
        for (const char* g : guest_only) twice.erase(g);
        if (!twice.empty()) {
            std::snprintf(line, sizeof line, "%s, %s: they themselves are shown %s of it again", how.c_str(), what, text(twice).c_str());
            check(false, line);
        }
        quiet();
    };
    auto want = [&](const char* scene) { return !only || std::string(only) == scene; };

    // Nothing else to strike within `r` of a place.
    auto alone = [&](float x, float z, float r, uint32_t but) {
        for (const TreeInstance& t : s->world.tree_field().standing()) if (t.id != but && std::hypot(t.x - x, t.z - z) < r) return false;
        for (const worldgen::RockInstance& t : s->world.rock_field().rocks()) if (t.id != but && std::hypot(t.x - x, t.z - z) < r + t.size) return false;
        for (const worldgen::ForageInstance& t : s->world.forage().plants())
            if (t.id != but && s->world.forage().struck_kind(t.species) && std::hypot(t.x - x, t.z - z) < r) return false;
        const float at[3] = {x, s->world.ground().height(x, z), z};
        std::vector<TreeFelling::WoodShape> wood;
        S.felling.wood_near(at, r, wood);
        for (const TreeFelling::WoodShape& w : wood) if (w.piece || uint32_t(w.key) != but) return false;
        return at[1] > s->world.ground().params().sea_level + 1.0f && S.slope(x, z) < 0.35f;
    };
    // Open ground, fresh each time.
    std::vector<std::array<float, 2> > used;
    auto open_ground = [&](float to[2]) {
        for (float r = 6.0f; r < 90.0f; r += 4.0f)
            for (int a = 0; a < 24; ++a) {
                const float x = home[0] + r * std::cos(0.2618f * float(a)), z = home[1] + r * std::sin(0.2618f * float(a));
                bool fresh = true;
                for (const auto& u : used) fresh = fresh && std::hypot(u[0] - x, u[1] - z) > 7.0f;
                if (!fresh || !alone(x, z, 5.0f, 0) || !alone(x, z + 1.5f, 5.0f, 0)) continue;
                used.push_back({{x, z}});
                to[0] = x;
                to[1] = z;
                return true;
            }
        return false;
    };
    std::set<uint32_t> felled;
    auto a_tree = [&](int hardness, TreeInstance& out) {
        float best = 90.0f;
        for (const TreeInstance& t : s->world.tree_field().standing()) {
            const float d = std::hypot(t.x - home[0], t.z - home[1]);
            if (d < best && d > 6.0f && t.height > 8.0f && !felled.count(t.id) && S.props.species[size_t(t.species)].hardness == hardness && alone(t.x, t.z, 4.0f, t.id)) { best = d; out = t; }
        }
        if (best < 90.0f) felled.insert(out.id);
        return best < 90.0f;
    };
    auto trunk = [&](const TreeInstance& t, float at[3]) {        // the near side of it, at the chest
        const float d[2] = {own.feet[0] - t.x, own.feet[2] - t.z}, l = std::hypot(d[0], d[1]);
        at[0] = t.x + 0.2f * d[0] / l;
        at[1] = own.feet[1] + 1.2f;
        at[2] = t.z + 0.2f * d[1] / l;
    };

    const int axe = items.find("stone_axe"), soft = items.find("axe"), club = items.find("club"), pick = items.find("horn_pick"), hammer = items.find("hammer"),
              spear = items.find("spear"), bow = items.find("bow");
    check(axe >= 0 && soft >= 0 && club >= 0 && pick >= 0 && hammer >= 0 && spear >= 0 && bow >= 0, "there are axes, a club, a pick, a hammer, a spear and a bow");

    // BEFORE ANYBODY CAME: a tree struck, ground dug, and one who is in the middle of it as they
    // arrive. Not one of it is news.
    if (!joins(2)) return;
    how = "before they came";
    {
        TreeInstance t;
        if (!a_tree(1, t) && !a_tree(2, t)) { check(false, "there is a tree by itself"); return; }
        go(t.x + 1.5f, t.z);
        float at[3];
        trunk(t, at);
        own.look.hand = axe;
        face(at[0], at[1], at[2]);
        Request q = asks(Ask::StrikeWood, t.id, at, kUp, axe);
        ask(q);
        wait(0.6f);
        doing.act = Act::Swing;                                  // and at it again, as the third comes in
        doing.since = s->t;
        doing.with = axe;
        doing.length = 6.0f;
        wait(1.0f);
        if (!joins(3)) return;
        for (int i = 0; i < 600 && !friends[3]->mirror.whole(); ++i) frame(0.0f);
        wait(1.5f);
        const std::map<std::string, int>& got = eyes[3]->shows.tally;
        std::snprintf(line, sizeof line, "one who has just come sees and hears of what was over before (%s), and of a swing that had landed", text(got).c_str());
        check(got.empty() && friends[3]->mirror.whole(), line);
        doing = Doing();
        felled.erase(t.id);
        wait(0.5f);
        quiet();
    }

    const struct { const char* name; float ping, loss; } lines[] = {{"through memory", 0.0f, 0.0f}, {"at 150 ms and 2% loss", 0.15f, 0.02f}, {"at 150 ms and 15% loss", 0.15f, 0.15f}};
    for (const auto& L : lines) {
        how = L.name;
        s->link.rough(L.ping, L.loss);
        wait(1.0f);
        const float late = L.ping + (L.loss > 0.05f ? 1.6f : 0.8f);       // seconds until all of it has been told

        // --- WOOD ---
        TreeInstance t;
        if (want("wood") && (a_tree(2, t) || a_tree(1, t))) {
            const bool oak = S.props.species[size_t(t.species)].hardness == 2;
            go(t.x + 1.5f, t.z);
            float at[3];
            trunk(t, at);
            auto chop = [&](int item, float damage, bool hard, bool& fell) {
                return [&, item, damage, hard](const float p[3], const float w[3]) {
                    truth.knock(p, hard);
                    Request q = asks(Ask::StrikeWood, t.id, p, w, item);
                    q.damage = damage;
                    const std::array<float, 3> to = {{p[0], p[1], p[2]}};
                    ask(q, [&, to](const Answer& a) { if (a.result == TreeFelling::kChopFelled) { fell = true; truth.tree_falls(to.data()); } });
                    if (!hard) truth.bite(p, w, kUp, true);
                };
            };
            bool fell = false;
            swing(axe, chop(axe, 15.0f, false, fell), at);
            swing(axe, chop(axe, 15.0f, false, fell), at);
            wait(late);
            same("two blows of an axe at a tree");
            if (oak) {
                swing(soft, chop(soft, 15.0f, true, fell), at);
                wait(late);
                same("one too soft for it");
            }
            swing(club, [&](const float p[3], const float*) { truth.knock(p, true); }, at);
            wait(late);
            same("a club against the trunk");
            swing(axe, chop(axe, 1000.0f, false, fell), at);
            wait(late);
            check(fell && truth.tally["tree_fall"] == 1, "... and the last blow fells it");
            same("the blow that fells it");
            // The log, once it lies.
            for (int i = 0; i < 60 * 25; ++i) {
                frame(0.0f);
                TreeFelling::LogState l;
                std::vector<uint64_t> none;
                (void)none;
                if (i > 600 && i % 60 == 0) {
                    std::vector<TreeFelling::WoodShape> wood;
                    S.felling.wood_near(own.feet, 30.0f, wood);
                    bool still = false;
                    for (const TreeFelling::WoodShape& w : wood) if (w.piece && S.felling.log_state(w.key, l) && l.tree == t.id) still = true;
                    if (still) break;
                }
            }
            std::vector<TreeFelling::WoodShape> wood;
            S.felling.wood_near(own.feet, 30.0f, wood);
            for (const TreeFelling::WoodShape& w : wood) {
                TreeFelling::LogState l;
                if (!w.piece || !S.felling.log_state(w.key, l) || l.tree != t.id) continue;
                float mid[3], side[2] = {-(w.b[2] - w.a[2]), w.b[0] - w.a[0]};
                for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (w.a[k] + w.b[k]);
                const float sl = (std::max)(0.01f, std::hypot(side[0], side[1]));
                // With nothing else in reach of the axe, or it would bite that as well.
                bool room = false;
                for (int k = 0; k < 10 && !room; ++k) {
                    const float u = 0.3f + 0.1f * float(k / 2), way = k & 1 ? -1.5f : 1.5f;
                    float m[3];
                    for (int i = 0; i < 3; ++i) m[i] = w.a[i] + u * (w.b[i] - w.a[i]);
                    room = true;
                    for (const TreeInstance& q : s->world.tree_field().standing()) room = room && std::hypot(q.x - m[0] - way * side[0] / sl, q.z - m[2] - way * side[1] / sl) > 3.4f;
                    if (!room) continue;
                    for (int i = 0; i < 3; ++i) mid[i] = m[i];
                    go(mid[0] + way * side[0] / sl, mid[2] + way * side[1] / sl);
                }
                if (!room) break;
                ++logs;
                swing(axe, [&](const float p[3], const float v[3]) {
                    truth.knock(p, false);
                    Request q = asks(Ask::StrikeWood, w.key, p, v, axe);
                    q.piece = true;
                    q.damage = 15.0f;
                    ask(q);
                    truth.bite(p, v, kUp, false);
                }, mid);
                wait(late);
                same("an axe at the log it left");
                break;
            }
        }

        // --- A SAPLING, with bare hands ---
        if (want("sapling")) {
            engine::Forage& F = s->world.forage();
            worldgen::ForageInstance plant = {};
            float best = 100.0f;
            for (const worldgen::ForageInstance& f : F.plants()) {
                const float d = std::hypot(f.x - home[0], f.z - home[1]);
                if (F.struck_kind(f.species) && F.ripe(f.id, s->clock.seconds()) && d < best && alone(f.x, f.z, 3.5f, f.id)) { best = d; plant = f; }
            }
            if (best < 100.0f) {
                go(plant.x + 1.1f, plant.z);
                const float at[3] = {plant.x, plant.y + 1.2f, plant.z};
                for (int k = 0; k < F.species(plant.species).strikes; ++k)
                    swing(-1, [&](const float p[3], const float w[3]) {
                        truth.sapling(p);
                        ask(asks(Ask::StrikeSapling, plant.id, p, w, -1));
                    }, at);
                wait(late);
                same("a sapling stripped with bare hands");
            } else check(false, "there is a sapling by itself");
        }

        // --- ORE ---
        if (want("ore")) {
            const std::vector<worldgen::RockKind>& kinds = s->world.ground().table().rocks.kinds;
            std::vector<worldgen::RockInstance> all;
            for (size_t k = 0; k < kinds.size(); ++k) {
                const engine::RockKindLook& look = S.props.rock_looks[k];
                if (look.item.empty() || !look.needs.empty() || look.tool_tier > tool(pick).tier) continue;
                const int ci = int(std::floor(home[0] / kinds[k].cell)), cj = int(std::floor(home[1] / kinds[k].cell)), n = int(1500.0f / kinds[k].cell);
                worldgen::rocks_in_cells(s->world.ground().world(), s->world.ground().params(), s->world.ground().table(), int(k), ci - n, cj - n, ci + n, cj + n, all);
            }
            const worldgen::RockInstance* r = nullptr;
            float best = 1.0e9f;
            for (const worldgen::RockInstance& q : all) {
                const float d = std::hypot(q.x - home[0], q.z - home[1]);
                if (s->mining.left(q.id) >= 1.0f && q.y > s->world.ground().params().sea_level + 1.0f && d < best) { best = d; r = &q; }
            }
            if (r) {
                const worldgen::RockInstance rock = *r;
                go(rock.x + 0.45f * rock.size + 1.2f, rock.z);
                const float at[3] = {rock.x + 0.4f * rock.size, rock.y + 0.3f * rock.size, rock.z};
                int broken = 0;
                for (int k = 0; k < 2; ++k)
                    swing(pick, [&](const float p[3], const float w[3]) {
                        truth.ore_hit(p, w, true);
                        const std::array<float, 3> a0 = {{p[0], p[1], p[2]}}, w0 = {{w[0], w[1], w[2]}};
                        ask(asks(Ask::StrikeOre, rock.id, p, w, pick), [&, a0, w0](const Answer& a) { broken += a.broken; truth.ore_breaks(a0.data(), w0.data(), a.broken); });
                    }, at);
                wait(late);
                std::snprintf(line, sizeof line, "a pick at ore, %d lumps off", broken);
                { const std::string what = line; same(what.c_str()); }
            } else check(false, "there is ore");
        }

        // --- THE AIR, and THE GROUND ---
        float at[2];
        if (want("ground") && open_ground(at)) {
            go(at[0], at[1]);
            const float high[3] = {own.feet[0], own.feet[1] + 3.5f, own.feet[2] + 2.0f};
            swing(axe, nullptr, high);
            swing(-1, nullptr, high);
            wait(late);
            same("an axe and a fist through the air");
            const float low[3] = {own.feet[0], own.feet[1] - 0.2f, own.feet[2] + 1.3f};
            auto dig = [&](const float*, const float w[3]) {
                float e[3];
                eye(e);
                const GameWorld::AimedDig a = friends[2]->world.dig_target(e, w, tool(pick).reach_m + 0.25f);
                if (!a.hit) return;
                truth.dug(a.hit_pos, w);
                Request q = asks(Ask::Dig, 0, a.centre, w, pick);
                for (int k = 0; k < 3; ++k) q.hit[k] = a.hit_pos[k];
                q.radius = tool(pick).dig_radius_m;
                q.item = pick;
                ask(q);
            };
            for (int k = 0; k < 3; ++k) swing(pick, dig, low);
            wait(late);
            check(truth.tally["dig"] >= 2, "... and a pick into the ground");
            same("digs with a pick");
        }
        if (want("deep") && open_ground(at)) {
            // At the bottom of a pit as deep as the pick goes.
            const float ground = s->world.ground().height(at[0], at[1]);
            for (float y = 0.0f; y < 5.0f; y += 2.0f) s->world.dig(at[0], ground - y, at[1], 3.0f, -4.0f, 1);
            go(at[0], at[1]);
            const float low[3] = {own.feet[0], own.feet[1] - 0.3f, own.feet[2] + 0.8f};
            swing(pick, [&](const float p[3], const float w[3]) { truth.dig_refused(p, w); }, low);
            wait(late);
            same("a pick at ground too deep for it");
        }

        // --- WHAT IS BUILT ---
        if (want("built") && open_ground(at)) {
            go(at[0], at[1]);
            own.look.hand = hammer;
            const int bench = s->pieces.find("workbench");
            uint64_t made[2] = {0, 0};
            float pos[2][3];
            for (int k = 0; k < 2; ++k) {
                Request q = s->asking(own, Ask::Place);
                q.type = bench;
                q.point[0] = own.feet[0] + (k ? 1.7f : -1.7f);
                q.point[2] = own.feet[2] + 0.4f;
                q.point[1] = s->world.ground_below(q.point[0], q.point[2], own.feet[1] + 2.0f);
                for (int i = 0; i < 3; ++i) pos[k][i] = q.point[i];
                ask(q, [&, k](const Answer& a) { made[k] = a.ok ? a.target : 0; });
                truth.placed(q.point);
                wait(0.3f);
            }
            wait(late);
            check(made[0] && made[1], "... two benches go up");
            same("two pieces put up");
            const float mid[3] = {pos[0][0] + 0.3f, pos[0][1] + 0.6f, pos[0][2]};
            for (int k = 0; k < 2; ++k)
                swing(axe, [&, k](const float p[3], const float w[3]) {
                    truth.piece_hit(p, w);
                    Request q = asks(Ask::StrikePiece, made[0], p, w, axe);
                    q.damage = k ? 5000.0f : 10.0f;
                    ask(q);
                }, mid);
            wait(late);
            same("a piece struck, and struck down");
            own.look.hand = hammer;
            wait(late);
            truth.taken_down(pos[1]);
            ask(asks(Ask::TakeDown, made[1], pos[1], kUp, hammer));
            wait(late);
            same("a piece taken down");
        }

        // --- CREATURES ---
        if (want("creatures") && open_ground(at)) {
            for (int k = 0; k < 3; ++k) {
                // Struck, struck so that it staggers, and killed.
                go(at[0], at[1]);
                const float x = own.feet[0], z = own.feet[2] + 1.5f;
                const float p0[3] = {x, s->world.ground_below(x, z, own.feet[1] + 2.0f), z};
                const uint32_t id = S.creatures.spawn_at(S.table.find("satyr"), p0, 3.14159f, s->clock.seconds());
                S.creatures.find_live(id)->health = k == 2 ? 1.0f : 500.0f;
                wait(0.2f + L.ping + 0.3f);
                quiet();
                const float mid[3] = {S.creatures.find_live(id)->pos[0], p0[1] + 1.1f, S.creatures.find_live(id)->pos[2]};
                swing(club, [&](const float p[3], const float w[3]) {
                    const engine::mobs::Mob* m = S.creatures.find_live(id);
                    if (!m) return;
                    truth.blood(p, w);
                    truth.flesh(p);
                    if (k == 1) truth.creature_staggers(m->pos);
                    Request q = asks(Ask::StrikeCreature, id, p, w, club);
                    q.serial = m->serial;
                    q.damage = 12.0f;
                    q.poise = k == 1 ? 1000.0f : 0.0f;
                    ask(q);
                }, mid);
                wait(late);
                S.creatures.remove(id);
                same(k == 0 ? "a club at a satyr" : k == 1 ? "... which makes it stagger" : "... which kills it", 0, {"creature_stagger"});
                wait(0.3f);
                quiet();
            }
        }

        // --- WHAT A BODY DOES ---
        if (want("body") && open_ground(at)) {
            go(at[0], at[1]);
            own.look.hand = spear;
            own.pitch = 0.0f;
            wait(0.3f);
            auto does = [&](Act a, int with, float length) {
                doing = Doing();
                doing.act = a;
                doing.since = s->t;
                doing.with = with;
                doing.length = length;
            };
            does(Act::Aim, spear, 0.4f);
            wait(0.45f);
            does(Act::Thrown, spear, act_length(items, Act::Thrown, spear));
            truth.threw(own.feet);
            wait(0.6f);
            own.look.hand = bow;
            wait(0.3f);
            does(Act::Draw, bow, 0.7f);
            truth.drew(own.feet);
            wait(0.7f);
            does(Act::Loosed, bow, act_length(items, Act::Loosed, bow));
            truth.loosed(own.feet);
            wait(0.6f);
            does(Act::Dodge, 1, act_length(items, Act::Dodge, 1));
            truth.leapt(own.feet);
            wait(0.8f + late);
            std::snprintf(line, sizeof line, "%s, one arrow is loosed for the eye (%d)", how.c_str(), arrows);
            check(arrows == 1, line);
            same("a throw, a bow drawn and loosed, a dodge");
            // What is done to them. The host has been told of it, and shows it himself.
            does(Act::Flinch, -1, 0.5f);
            truth.hurt(own.feet);
            wait(1.0f);
            own.stagger = 0.5f;
            for (; own.stagger > 0.0f; own.stagger -= float(kStep)) frame(0.0f);
            own.stagger = 0.0f;
            truth.staggered(own.feet);
            wait(0.5f);
            own.look.hand = club;
            // A guard up for a second, met; then one raised as the blow comes.
            for (int k = 0; k < 2; ++k) {
                const double up_at = s->t, met_at = up_at + (k ? 0.08 : 1.0);
                for (float g = 0.0f; g < 1.5f; g += float(kStep)) {
                    doing = Doing();
                    doing.act = Act::Guard;
                    doing.with = club;
                    doing.length = 100.0f;
                    doing.since = s->t < met_at ? s->t - double(kActMost) : met_at;
                    frame(0.0f);
                }
                doing = Doing();
                truth.guarded(own.feet, own.yaw, k == 1);
                wait(0.6f);
            }
            wait(late);
            same("hurt, staggered, a blow blocked and one parried", 0, {"player_hurt", "player_stagger", "block", "parry", "spark", "wood_chip"});
            // A jump, and a walk: a step every 0.8 m where nobody has their stride.
            const float floor_y = own.feet[1];
            float v = 4.5f, y = 0.0f;
            own.look.hand = -1;
            truth.leapt(own.feet);
            for (; y >= 0.0f; v -= 9.81f * float(kStep)) { y += v * float(kStep); own.feet[1] = floor_y + (std::max)(0.0f, y); own.grounded = false; frame(0.0f); }
            own.grounded = true;
            own.feet[1] = floor_y;
            truth.landed(own.feet, 1.0f);
            wait(late);
            same("a jump", 0);
            own.yaw = 0.0f;
            float walked = 0.0f;
            for (; walked < 5.0f; walked += 4.0f * float(kStep)) frame(4.0f);
            for (int k = 0; k < int(walked / 0.8f); ++k) truth.step(own.feet, kUp, 60.0f, false);
            wait(late);
            same("a run of five metres", 1);
        }
        s->link.rough(0.0f, 0.0f);
        wait(0.5f);
    }

    check(!want("wood") || logs > 0, "a log lay where it could be got at");

    // WHAT IT COSTS, with eight of them at a tree. Every blow of theirs lands in the one frame.
    TreeInstance t;
    if (want("cost") && !off && (a_tree(2, t) || a_tree(1, t))) {
        go(t.x + 1.5f, t.z);
        for (int guest = 0; guest < 2; ++guest) {
            Onlook o;
            o.init(guest ? friends[3]->stores : s->stores(), S.props, !guest);
            double most = 0.0, sum = 0.0;
            const int n = 600;
            int landed = 0;
            for (int i = 0; i < n; ++i) {
                std::vector<engine::server::Person> eight;
                for (int k = 0; k < 8; ++k) {
                    engine::server::Person p = pics[3]->people.all().empty() ? engine::server::Person() : pics[3]->people.all()[0];
                    p.id = 10 + k;
                    const float a = 0.785398f * float(k);
                    p.at[0] = t.x + 1.5f * std::cos(a);
                    p.at[1] = own.feet[1];
                    p.at[2] = t.z + 1.5f * std::sin(a);
                    p.yaw = std::atan2(t.x - p.at[0], t.z - p.at[2]);
                    p.act = Act::Swing;
                    p.act_t = float(i % 60) / 60.0f;
                    p.began = i % 60 == 0;
                    p.with = axe;
                    p.is.hand = axe;
                    eight.push_back(p);
                }
                const auto began = std::chrono::steady_clock::now();
                o.update(float(kStep), own.feet, eight, guest ? pics[3].get() : nullptr);
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
                most = (std::max)(most, ms);
                sum += ms;
            }
            landed = o.shows.tally["axe_swing"];
            std::snprintf(line, sizeof line, "eight of them at one tree, all their blows in the same frame, on %s: %.3f ms a frame, %.2f in the worst (%d blows)", guest ? "a guest's machine" : "the host's", sum / n, most, landed);
            check(landed == 80 && sum / n < 0.3 && most < 12.0, line);
        }
    }
}

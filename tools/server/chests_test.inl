// A CHEST IS ONE PERSON'S WHILE THEY HAVE IT OPEN, and nobody can keep one they are no
// longer at (docs/adr-038-tossing-and-chests.md; Host::chest, tend). Included by server.cpp:
// two guests, over three lines.
void chests_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    char line[300];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->sim.table.spawns.clear();
    const int chest_t = s->pieces.find("chest"), wood = s->items.find("wood");
    check(chest_t >= 0 && wood >= 0, "there are chests, and wood");
    if (chest_t < 0 || wood < 0) return;
    const float home[3] = {s->at[0], s->world.ground().height(s->at[0], s->at[1]), s->at[1]};
    for (int k = 0; k < 3; ++k) s->people[0].feet[k] = home[k];
    for (int id = 2; id <= 3; ++id) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        for (int k = 0; k < 3; ++k) p.feet[k] = home[k];
        s->people.push_back(p);
    }
    const float none[4] = {0, 0, 0, 1}, a_at[3] = {home[0] + 1.0f, home[1], home[2] + 1.0f}, b_at[3] = {home[0] - 1.0f, home[1], home[2] + 1.0f};
    const uint32_t A = s->builds.place(chest_t, a_at, none, 0.0, true), B = s->builds.place(chest_t, b_at, none, 0.0, true);
    s->settle();
    std::map<int, std::unique_ptr<Friend> > friends;
    const auto arrives = s->link.on_event;
    s->link.on_event = [&](int id, const Event& e) { if (e.tell == Tell::Arrived || !friends.count(id)) arrives(id, e); else friends[id]->mirror.hear(e); };
    for (int id = 2; id <= 3; ++id) {
        friends[id].reset(new Friend);
        if (!friends[id]->open(*s, id, err)) { check(false, err.c_str()); return; }
        s->feed.join(id);
    }
    float feet[4][3];
    for (auto& f : feet) for (int k = 0; k < 3; ++k) f[k] = home[k];
    // Whose machine says again and again that they have it: as main.cpp's chest_frame does.
    std::map<int, uint32_t> keeps;
    float since = 0.0f;
    auto make = [&](int id, Ask a, uint64_t target) { Request q; q.ask = a; q.target = target; for (int k = 0; k < 3; ++k) q.from[k] = feet[id][k]; return q; };
    auto run = [&](float secs) {
        for (float t = 0.0f; t < secs; t += float(kStep)) {
            for (Person& p : s->people) if (p.id > 1) for (int k = 0; k < 3; ++k) p.feet[k] = feet[p.id][k];
            s->step(kStep);
            for (auto& f : friends) f.second->mirror.update(float(kStep));
            if ((since += float(kStep)) < Host::kChestAgain) continue;
            since = 0.0f;
            for (const auto& k : keeps) { Request q = make(k.first, Ask::Chest, k.second); q.count = 1; s->link.ask(k.first, q, nullptr); }
        }
    };
    struct Got { bool any = false; Answer a; };
    auto asks = [&](int id, Request q) {
        auto g = std::make_shared<Got>();
        s->link.ask(id, q, [g](const Answer& a) { g->any = true; g->a = a; });
        return g;
    };
    auto wait = [&](const std::shared_ptr<Got>& g) { for (int i = 0; i < 400 && !g->any; ++i) run(0.05f); return g->a; };
    auto lift = [&](int id, uint32_t c, int on) { Request q = make(id, Ask::Chest, c); q.count = on; return asks(id, q); };
    auto put = [&](int id, uint32_t c) { Request q = make(id, Ask::StorePut, c); q.slot = -1; q.stacks = {{wood, 5, 0.0f}}; return wait(asks(id, q)); };
    auto user = [&](uint32_t c) { const engine::build::Placed* p = s->builds.find(c); return p ? p->used_by : -1; };
    auto seen = [&](int id, uint32_t c) { const engine::build::Placed* p = friends[id]->builds.find(c); return p ? p->used_by : -1; };

    const struct { const char* name; float ping, loss, late; } lines[] = {
        {"through memory", 0.0f, 0.0f, 0.4f}, {"at 150 ms and 2% loss", 0.15f, 0.02f, 1.0f}, {"at 150 ms and 25% loss", 0.15f, 0.25f, 3.0f}};
    for (const auto& L : lines) {
        std::printf("  chests %s\n", L.name);
        s->link.rough(L.ping, L.loss);
        for (int id = 2; id <= 3; ++id) for (int k = 0; k < 3; ++k) feet[id][k] = home[k];
        run(1.0f + L.late);

        // BOTH AT ONCE.
        const auto g2 = lift(2, A, 1), g3 = lift(3, A, 1);
        wait(g2); wait(g3);
        const int one = g2->a.ok ? 2 : 3, other = 5 - one;
        keeps[one] = A;
        check(g2->a.ok != g3->a.ok && (one == 2 ? g3 : g2)->a.why == Why::Taken && user(A) == one, "two open it at once: one has it, the other is told somebody is in it");
        run(L.late);
        check(seen(one, A) == one && seen(other, A) == one, "and both see whose it is");

        // NOTHING OF IT IS THE OTHER'S.
        check(put(one, A).ok, "who has it open puts five wood in it");
        Request take = make(other, Ask::StoreTake, A), move = make(other, Ask::StoreMove, A), draw = make(other, Ask::Draw, 0);
        take.stacks = draw.stacks = {{wood, 5, 0.0f}};
        take.slot = move.slot = 0;
        move.into = 4;
        const Why w[] = {put(other, A).why, wait(asks(other, take)).why, wait(asks(other, move)).why, wait(asks(other, make(other, Ask::TakeDown, A))).why, wait(asks(other, draw)).why};
        check(w[0] == Why::Taken && w[1] == Why::Taken && w[2] == Why::Taken && w[3] == Why::Taken && w[4] == Why::NotThere && s->builds.find(A),
              "the other can put nothing in it, take nothing out, sort nothing, take it down or make things out of it");
        check(wait(lift(other, B, 1)).ok && user(B) == other && user(A) == one, "the one beside it is free to them");
        check(!wait(lift(other, A, 0)).ok && user(A) == one, "nor can they shut it");

        // SHUT, and the next one's.
        keeps.clear();
        wait(lift(one, A, 0));
        check(user(A) == 0 && wait(lift(other, A, 1)).ok && user(A) == other && user(B) == 0, "shut, it is the other's to open, who has only the one open");
        check(wait(asks(other, take)).ok, "and the wood is theirs to take");
        wait(lift(other, A, 0));

        // KEPT as long as they say so; not when they say nothing.
        wait(lift(one, A, 1));
        keeps[one] = A;
        run(2.5f * Host::kChestSilent);
        check(user(A) == one, "looked into for twenty seconds it is still theirs");
        keeps.clear();
        float t = 0.0f;
        while (user(A) == one && t < 30.0f) { run(0.25f); t += 0.25f; }
        std::snprintf(line, sizeof line, "not another word from them, and it is free after %.1f s", double(t));
        check(user(A) == 0 && t <= Host::kChestSilent + L.late, line);

        // WALKED OFF from it without shutting it.
        wait(lift(one, A, 1));
        keeps[one] = A;
        feet[one][0] += 25.0f;
        s->feed.let_jump(one);
        run(0.5f);
        check(user(A) == 0, "twenty-five metres off, they have it no longer");
        keeps.clear();
        feet[one][0] = home[0];
        s->feed.let_jump(one);
        run(1.0f);

        // GONE, with it open and no word.
        wait(lift(one, A, 1));
        const bool had = user(A) == one;
        s->host.forget(one);
        const bool at_once = user(A) == 0;
        s->link.forget(one);
        check(had && at_once, "their line lost, it is free that moment");
        check(wait(lift(other, A, 1)).ok && user(A) == other, "and the other opens it");
        // BROKEN under whoever has it.
        wait(lift(other, A, 0));
        run(L.late);
        check(seen(2, A) == 0 && seen(3, A) == 0, "shut again, in everybody's eyes");
    }
    s->link.rough(0.0f, 0.0f);
    wait(lift(2, A, 1));
    const char* path = "build/chests_test.bin";
    bool mismatch = false;
    const bool kept = s->builds.save(path, 7u, err) && s->builds.load(path, 7u, err, mismatch);
    int shut = 0, n = 0;
    for (const engine::build::Placed& p : s->builds.pieces()) if (int(p.type) == chest_t) { ++n; shut += p.used_by == 0 ? 1 : 0; }
    check(kept && n == 2 && shut == 2, "a world saved with one open has them all shut when it is loaded");
    run(0.1f);
    wait(lift(3, s->builds.pieces()[0].id, 1));
    s->sim.take_blow(s->builds.pieces()[0].id, 1.0e6f);
    run(0.2f);
    check(s->builds.pieces().size() == 1, "one broken while it is open is gone, and the host goes on");
}

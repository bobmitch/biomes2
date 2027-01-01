// A LOG ANSWERS WHOEVER IS AT IT AT ONCE, and everybody has it in the same place after
// (engine/server/logs.h). Included by server.cpp. Two guests, each with physics, ground and
// a body of his own, as the game gives him: what they push they push by walking into it.
// BIOMES_LOGS_LINE=0..2 is one of its three lines alone.

struct Pusher {
    static void by(const float q[4], const float v[3], float out[3]) {
        const float t[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]), 2.0f * (q[0] * v[1] - q[1] * v[0])};
        out[0] = v[0] + q[3] * t[0] + q[1] * t[2] - q[2] * t[1];
        out[1] = v[1] + q[3] * t[1] + q[2] * t[0] - q[0] * t[2];
        out[2] = v[2] + q[3] * t[2] + q[0] * t[1] - q[1] * t[0];
    }
    int id = 0;
    Friend is;
    engine::PhysicsWorld physics;
    engine::server::GroundWorld ground;
    engine::server::OwnLogs own;
    engine::server::Picture pic;
    Person body;
    float v[2] = {0.0f, 0.0f}, swim = 0.0f;
    // Since it was last cleared: the first moment he was against a log, and the first it gave.
    float met = -1.0f, gave = -1.0f;
    float at_met[3] = {0, 0, 0};
    // What he sees of every log: the furthest one went in a frame.
    std::map<uint64_t, std::array<float, 3> > saw;
    float jump = 0.0f;

    ~Pusher() { own.clear(); is.felling.clear(); ground.shutdown(); physics.shutdown(); }
    bool open(Server& s, int player, const engine::RockMeshes& rocks, std::string& err) {
        id = player;
        if (!is.open(s, player, err) || !physics.init(err)) return false;
        is.felling.init(&is.world, &s.sim.props, &physics);
        is.felling.set_told(true);
        physics.set_column_height([this](float x, float z) { return is.world.ground().height(x, z); });
        ground.init(&is.world, &physics, &s.sim.props, rocks, 2);
        pic.init(is.stores, is.mirror);
        own.init(is.felling, physics, player);
        own.told = [this](uint64_t k, engine::server::Tracks::Seen& at) { return is.mirror.tracks.drawn(engine::server::Place::Of::Log, k, at); };
        own.moment = [this] { return is.mirror.tracks.now(); };
        own.ask = [&s, this](engine::server::Request q, const std::function<void(const engine::server::Answer&)>& then) {
            for (int k = 0; k < 3; ++k) q.from[k] = body.feet[k];
            q.from[1] += 1.55f;
            s.link.ask(id, q, then);
        };
        pic.ours = [this](uint64_t k, float p[3], float r[4]) { return own.ours(k) && own.drawn(k, p, r); };
        is.mirror.tracks.ours = [this](const engine::server::Tracks::Key& k) { return k.first == int(engine::server::Place::Of::Log) && own.ours(k.second); };
        physics.set_push_strength(s.items.tuning.heave_newtons);
        physics.set_bump_transfer(s.items.tuning.bump_transfer);
        body.id = player;
        body.look.there = true;
        body.look.name = "One";
        return true;
    }
    void stand(float x, float y, float z) {
        physics.place_character(x, y, z);
        body.feet[0] = x; body.feet[1] = y; body.feet[2] = z;
        v[0] = v[1] = 0.0f;
    }
    void stream(bool wait) {
        const std::vector<std::array<float, 2> > r = {{{body.feet[0], body.feet[2]}}};
        is.world.keep_round(r);
        is.world.stream_rocks(0.0f, 0.0f, 0.0f, wait);
        is.world.stream_trees(0.0f, 0.0f, 0.0f, wait);
        is.felling.stream(r);
        ground.update({{{body.feet[0], body.feet[1], body.feet[2]}}}, wait);
    }
    // Before the host's step, and after it.
    void says() {
        is.mirror.voice.me(Server::body(body));
        is.mirror.voice.look(body.look);
        std::vector<engine::server::Place> logs;
        own.places(logs);
        is.mirror.voice.logs(logs);
    }
    void frame(float now) {
        const float h = float(kStep);
        is.mirror.update(h);
        pic.update(h, now);
        stream(false);
        engine::SeaParams sea;
        sea.on = true;
        sea.level = is.world.ground().params().sea_level;
        sea.sea = is.world.sea();
        sea.swash = is.world.swash();
        sea.time = float(is.mirror.play_time());
        physics.set_sea(sea);
        physics.step_player(h, v[0], v[1], false, swim);
        physics.character_position(body.feet);
        own.frame(h, body.feet);
        physics.update_bodies(h, h);
        own.step(h);
        engine::TreeFelling::Solid s;
        std::vector<uint64_t> all;
        is.felling.logs(all);
        for (uint64_t k : all) {
            float p[3], r[4];
            if (!is.felling.solid(k, s)) continue;
            // Its middle, as it is drawn: its own origin is metres off the end of it.
            float mid[3], own_mid[3];
            const float back[4] = {-s.rot[0], -s.rot[1], -s.rot[2], s.rot[3]};
            for (int c = 0; c < 3; ++c) { mid[c] = 0.5f * (s.a[c] + s.b[c]) - s.pos[c]; p[c] = s.pos[c]; }
            for (int c = 0; c < 4; ++c) r[c] = s.rot[c];
            is.felling.drawn(k, p, r);
            by(back, mid, own_mid);
            by(r, own_mid, mid);
            for (int c = 0; c < 3; ++c) p[c] += mid[c];
            const auto was = saw.find(k);
            const float leap = was == saw.end() ? 0.0f : std::hypot(std::hypot(p[0] - was->second[0], p[1] - was->second[1]), p[2] - was->second[2]);
            if (leap > 0.3f && std::getenv("BIOMES_LOGS_TELL")) std::printf("        %.2f: %d sees log %llu leap %.2f m, held by %d%s\n", double(now), id, static_cast<unsigned long long>(k), double(leap), s.held, own.ours(k) ? ", his" : "");
            jump = (std::max)(jump, leap);
            saw[k] = {{p[0], p[1], p[2]}};
            if (met < 0.0f) for (const engine::PhysicsWorld::Met& m : physics.met()) if (m.pressed && m.body == s.body) { met = now; for (int c = 0; c < 3; ++c) at_met[c] = p[c]; }
            if (met >= 0.0f && gave < 0.0f && std::hypot(p[0] - at_met[0], p[2] - at_met[2]) > 0.01f) gave = now;
        }
    }
    void clear() { met = gave = -1.0f; jump = 0.0f; saw.clear(); }
};

struct LogLine { const char* name; float ping, loss, late; };
void logs_line(const std::function<void(bool, const char*)>& check, const LogLine& L) {
    using namespace engine::server;
    using engine::TreeFelling;
    char line[500];
    std::string err;
    std::unique_ptr<Server> s(new Server);
    if (!s->open(0, err)) { check(false, err.c_str()); return; }
    s->clock.set(12.0 * 3600.0);
    s->world.set_game_time(s->clock.seconds());
    s->world.set_rain(0.0f);
    s->sim.table.spawns.clear();
    s->people[0].feet[1] += 60.0f;               // in nobody's way
    s->settle();
    TreeFelling& W = s->sim.felling;
    engine::RockMeshes rocks;
    { engine::PropShapes unused; if (!unused.build(s->world.ground().table(), "worldgen/data/archetypes.json", &rocks, err)) { check(false, err.c_str()); return; } }
    std::map<int, std::unique_ptr<Pusher> > guests;
    s->link.on_event = [&](int id, const Event& e) {
        if (!guests.count(id)) return;
        if (e.tell == Tell::Lean) guests[id]->own.leant(e); else guests[id]->is.mirror.hear(e);
    };
    const auto up = s->link.on_places;
    s->link.on_places = [&](int id, bool theirs, const Places& p) { if (theirs) up(id, theirs, p); else if (guests.count(id)) guests[id]->is.mirror.hear(p); };
    std::function<void()> keep;                  // what goes on meanwhile
    auto run = [&](float secs, const std::function<void()>& each = nullptr) {
        for (float t = 0.0f; t < secs; t += float(kStep)) {
            for (auto& g : guests) g.second->says();
            s->step(kStep);
            for (auto& g : guests) g.second->frame(float(s->t));
            if (each) each(); else if (keep) keep();
        }
    };
    // BIOMES_LOGS_TELL=1: every refusal, and every leap seen.
    const bool tells = std::getenv("BIOMES_LOGS_TELL") != nullptr;
    if (tells) s->host.answered = [&](const Answer& a) { if (!a.ok && a.ask != Ask::Look) std::printf("        %.2f: %s: %s\n", s->t, ask_name(a.ask), why_text(a.why)); };
    auto logs = [&] { std::vector<uint64_t> k; W.logs(k); std::sort(k.begin(), k.end()); return k; };
    auto rests = [&](float most) {
        for (float t = 0.0f; t < most; t += 0.25f) {
            run(0.25f);
            bool busy = s->lent.lent() > 0;
            for (uint64_t k : logs()) { TreeFelling::LogState l; busy = busy || (W.log_state(k, l) && l.moving); }
            if (!busy) return t;
        }
        return most;
    };

    // Two halves of a tree, to begin with.
    float lean[3] = {0, 0, 0}, tall = 0.0f, trunk = 0.0f;
    TreeInstance tree;
    if (!tree_with_room(*s, tree, lean, tall, trunk, true, 0.27f)) { check(false, "a tree near the start with room to fall"); return; }
    // A thick one: a thin log he would step up on as soon as push.
    s->people[0].feet[0] = tree.x; s->people[0].feet[2] = tree.z;
    s->settle();
    s->people[0].feet[1] += 60.0f;
    W.fell_toward(tree.id, lean, false);
    for (int i = 0; i < 60 * 12; ++i) s->step(kStep);
    for (uint64_t k : logs()) { TreeFelling::WoodShape w; w.piece = true; w.key = k; W.chop_wood(w, 0.0f, 1.0e6f); }
    for (int i = 0; i < 60 * 6; ++i) s->step(kStep);
    const std::vector<uint64_t> halves = logs();
    check(halves.size() == 2, "a tree is down, in two halves");
    if (tells) std::printf("        its trunk is %.2f m through\n", double(2.0f * trunk));
    if (halves.size() != 2) return;
    const float sea = s->world.ground().params().sea_level;
    // Water deep enough to swim in, as near as there is any.
    float deep[2] = {0, 0};
    bool found = false;
    for (float r = 40.0f; r < 4000.0f && !found; r += 20.0f)
        for (int i = 0; i < 24 && !found; ++i) {
            const float x = s->at[0] + r * std::cos(0.2618f * float(i)), z = s->at[1] + r * std::sin(0.2618f * float(i));
            bool open = true;
            for (float q = 0.0f; q <= 40.0f && open; q += 10.0f)
                for (int k = 0; k < 8 && open; ++k) open = s->world.ground().height(x + q * std::cos(0.7854f * float(k)), z + q * std::sin(0.7854f * float(k))) < sea - 4.0f;
            if (open) { deep[0] = x; deep[1] = z; found = true; }
        }
    check(found, "there is water to float one in");
    // A clearing: level, and nothing standing within reach of what is done there.
    float field[3] = {0, 0, 0};
    float flattest = 1.0e9f;
    for (float dx = -60.0f; dx <= 60.0f; dx += 4.0f)
        for (float dz = -60.0f; dz <= 60.0f; dz += 4.0f) {
            const float x = s->at[0] + dx, z = s->at[1] + dz, y = s->world.ground_below(x, z, s->world.ground().height(x, z) + 3.0f);
            float rough = 0.0f;
            for (int i = 0; i < 8; ++i)
                for (float r : {3.0f, 6.0f}) rough = (std::max)(rough, std::fabs(s->world.ground_below(x + r * std::cos(0.7854f * float(i)), z + r * std::sin(0.7854f * float(i)), y + 3.0f) - y) / r);
            for (const TreeInstance& t : s->world.tree_field().standing()) if (std::hypot(t.x - x, t.z - z) < 8.0f) rough += 1.0f;
            for (const worldgen::RockInstance& t : s->world.rock_field().rocks()) if (std::hypot(t.x - x, t.z - z) < 8.0f + t.size) rough += 1.0f;
            if (y > sea + 1.0f && rough < flattest) { flattest = rough; field[0] = x; field[1] = y; field[2] = z; }
        }
    for (int id = 2; id <= 3; ++id) {
        Person p;
        p.id = id;
        p.elsewhere = true;
        p.judges = true;
        for (int k = 0; k < 3; ++k) p.feet[k] = field[k];
        s->people.push_back(p);
        guests[id].reset(new Pusher);
        if (!guests[id]->open(*s, id, rocks, err)) { check(false, err.c_str()); return; }
        guests[id]->stand(field[0] + 6.0f * float(id - 2), field[1] + 0.5f, field[2] + 7.0f);
        guests[id]->stream(true);
        s->feed.join(id);
        s->feed.let_jump(id);
    }
    // LAID there, along x, with nobody at it.
    const uint64_t one = halves[0], two = halves[1];
    auto lay = [&](uint64_t k, float x, float y, float z) {
        run(0.4f + L.late);                      // the host's ground is where he has them
        s->ground.update(s->round(), true);
        TreeFelling::Solid o;
        W.solid(k, o);
        // The model runs up its own y: laid over to x.
        const float q[4] = {0.0f, 0.0f, -0.70710678f, 0.70710678f}, none[3] = {0, 0, 0};
        float len = 0.0f, from = 0.0f;
        for (int c = 0; c < 3; ++c) { len += (o.b[c] - o.a[c]) * (o.b[c] - o.a[c]); from += (o.a[c] - o.pos[c]) * (o.b[c] - o.a[c]); }
        len = std::sqrt(len);
        const float p[3] = {x - from / len - 0.5f * len, y + o.r, z};
        W.put_there(k, p, q, none, none);
    };
    auto middle = [&](const TreeFelling& F, uint64_t k, float m[3]) { TreeFelling::Solid o; const bool ok = F.solid(k, o); for (int c = 0; c < 3; ++c) m[c] = 0.5f * (o.a[c] + o.b[c]); return ok; };
    // How far apart three machines have it, at worst.
    auto apart_by = [&](uint64_t k) {
        float h[3], g[3], d = 0.0f;
        middle(W, k, h);
        for (auto& f : guests) {
            if (!middle(f.second->is.felling, k, g)) return 1.0e9f;
            d = (std::max)(d, std::hypot(std::hypot(h[0] - g[0], h[1] - g[1]), h[2] - g[2]));
        }
        return d;
    };
    auto same = [&](std::string& how) {
        size_t n = 0;
        for (auto& f : guests) {
            std::vector<std::string> d;
            const float at[2] = {f.second->body.feet[0], f.second->body.feet[2]};
            n += differences(s->stores(), f.second->is.stores, at, 100.0f, 3, d);
            for (const std::string& w : d) how += " " + std::to_string(f.first) + ": " + w + ";";
        }
        return n;
    };
    auto put = [&](int id, float x, float y, float z) { guests[id]->stand(x, y, z); s->feed.let_jump(id, guests[id]->body.feet); };
    // Towards a log across the line it lies on.
    auto at_it = [&](int id, uint64_t k, float speed) {
        Pusher& P = *guests[id];
        float m[3];
        if (!middle(P.is.felling, k, m)) return;
        const float dz = m[2] - P.body.feet[2], dx = m[0] - P.body.feet[0], l = (std::max)(0.01f, std::hypot(dx, dz));
        P.v[0] = dx / l * speed;
        P.v[1] = dz / l * speed;
    };
    auto stop = [&](int id) { guests[id]->v[0] = guests[id]->v[1] = guests[id]->swim = 0.0f; };
    struct Got { bool any = false; Answer a; };
    auto asked = [&](int id, Request q) {
        auto g = std::make_shared<Got>();
        for (int k = 0; k < 3; ++k) q.from[k] = guests[id]->body.feet[k];
        s->link.ask(id, q, [g](const Answer& a) { g->any = true; g->a = a; });
        for (int i = 0; i < 400 && !g->any; ++i) run(0.05f);
        return g->a;
    };

    {
        s->link.rough(L.ping, L.loss);
        Pusher &A = *guests[2], &B = *guests[3];

        // ASHORE: one guest runs into one, and goes on pushing.
        lay(one, field[0], field[1] + 0.1f, field[2]);
        lay(two, field[0], field[1] + 0.1f, field[2] - 14.0f);
        put(2, field[0], field[1] + 0.3f, field[2] + 4.0f);
        put(3, field[0] + 7.0f, field[1] + 0.3f, field[2] + 5.0f);
        rests(8.0f);
        run(1.0f + L.late);
        float from[3], to[3];
        middle(W, one, from);
        A.clear(); B.clear();
        float host_step = 0.0f, hw[3], worst = 0.0f;
        bool any = false, held = false;
        const auto look = [&] {
            float p[3], r[4];
            if (!W.drawn(one, p, r)) return;
            if (any) host_step = (std::max)(host_step, std::hypot(std::hypot(p[0] - hw[0], p[1] - hw[1]), p[2] - hw[2]));
            for (int c = 0; c < 3; ++c) hw[c] = p[c];
            any = true;
            TreeFelling::Solid o;
            held = held || (W.solid(one, o) && o.held == 2);
            worst = (std::max)(worst, apart_by(one));
        };
        run(2.6f, [&] {
            at_it(2, one, 5.0f);
            look();
        });
        stop(2);
        run(0.5f, look);
        middle(W, one, to);
        const float went = std::hypot(to[0] - from[0], to[2] - from[2]), took = A.gave - A.met;
        std::snprintf(line, sizeof line, "a guest runs into one ashore: it gives %.3f s after he is against it and goes %.2f m, his machine moving it%s; in a frame it goes %.3f m at most for him, %.3f for the other and %.3f for the host, and they have it %.2f m apart at worst",
                      double(took), double(went), held ? "" : " NOT", double(A.jump), double(B.jump), double(host_step), double(worst));
        check(A.met >= 0.0f && A.gave >= 0.0f && took < 0.09f && went > 0.08f && held && A.jump < 0.2f && B.jump < 0.2f && host_step < 0.2f && worst < 3.5f, line);
        put(2, field[0], field[1] + 0.3f, field[2] + 9.0f);
        const float still = rests(20.0f);
        run(1.0f + L.late);
        std::string how;
        size_t n = same(how);
        std::snprintf(line, sizeof line, "left alone it is the host's again %.1f s on, and lies %.3f m apart at worst; %zu differences%s", double(still), double(apart_by(one)), n, how.c_str());
        check(still < 15.0f && s->lent.lent() == 0 && A.own.held() == 0 && apart_by(one) < 0.02f && n == 0, line);

        // INTO ANOTHER, which goes too.
        lay(one, field[0], field[1] + 0.1f, field[2]);
        lay(two, field[0], field[1] + 0.1f, field[2] - 0.45f);
        put(2, field[0], field[1] + 0.3f, field[2] + 9.0f);
        rests(8.0f);
        run(1.0f + L.late);
        float was2[3], now2[3];
        middle(W, one, from);
        middle(W, two, was2);
        put(2, from[0], from[1] + 0.3f, from[2] + 2.5f);
        run(0.5f + L.late);
        size_t both = 0;
        // (So thin a log he steps up on sooner than he drives it far: it is given the knock.)
        bool sent = false;
        run(4.0f + L.late, [&] {
            at_it(2, one, sent ? 0.0f : 3.0f);
            TreeFelling::Solid o;
            if (!sent && s->lent.lent() >= 1 && A.is.felling.solid(one, o) && A.own.ours(one)) {
                const float v[3] = {0.0f, 0.3f, -4.0f}, w[3] = {0.0f, 0.0f, 0.0f};
                A.physics.set_body_velocity(o.body, v, w);
                sent = true;
            }
            both = (std::max)(both, s->lent.lent());
        });
        stop(2);
        middle(W, two, now2);
        put(2, field[0], field[1] + 0.3f, field[2] + 9.0f);
        rests(20.0f);
        run(1.0f + L.late);
        how.clear();
        n = same(how);
        std::snprintf(line, sizeof line, "pushed into another, that goes %.2f m with it%s, %zu of them his to move; after, %zu differences%s", double(std::hypot(now2[0] - was2[0], now2[2] - was2[2])), sent ? "" : " (never knocked)", both, n, how.c_str());
        check(both == 2 && std::hypot(now2[0] - was2[0], now2[2] - was2[2]) > 0.1f && n == 0 && s->lent.lent() == 0, line);

        // TWO AT ONE, from either end of it, and one of them stronger.
        lay(one, field[0], field[1] + 0.1f, field[2]);
        lay(two, field[0], field[1] + 0.1f, field[2] - 14.0f);
        rests(8.0f);
        middle(W, one, from);
        put(2, from[0], from[1] + 0.3f, from[2] + 1.6f);
        put(3, from[0], from[1] + 0.3f, from[2] - 1.6f);
        A.physics.set_push_strength(0.0f);
        A.physics.set_bump_transfer(0.0f);
        run(1.0f + L.late);
        run(1.6f + L.late, [&] { at_it(2, one, 1.0f); });
        const uint64_t leans = s->lent.tally.leans;
        int whose[4] = {0, 0, 0, 0};
        // Back and at it again, by turns: a knock each time.
        float t3 = 0.0f;
        run(4.0f, [&] { at_it(2, one, 0.6f); at_it(3, one, std::fmod(t3, 1.0f) < 0.4f ? -4.0f : 5.0f); t3 += float(kStep); TreeFelling::Solid o; if (W.solid(one, o)) ++whose[o.held & 3]; });
        std::snprintf(line, sizeof line, "one has it and leans, the other runs at it from beyond: it stays the first one's (%d, %d and %d looks), who is told of %d pushes", whose[2], whose[3], whose[0], int(s->lent.tally.leans - leans));
        check(whose[2] > 0 && whose[3] == 0 && whose[0] == 0 && s->lent.tally.leans > leans + 3, line);
        {
            // One hard push, and what comes of it where it is moved and everywhere.
            stop(3);
            run(0.5f, [&] { at_it(2, one, 0.6f); });
            float before[3], after[3];
            middle(A.is.felling, one, before);
            put(3, before[0], before[1] + 0.3f, before[2] - 1.0f);
            run(0.3f + L.late, [&] { at_it(2, one, 0.6f); });
            middle(A.is.felling, one, before);
            Request push;
            push.ask = Ask::Lean;
            push.target = one;
            for (int k = 0; k < 3; ++k) push.point[k] = before[k];
            push.vel[1] = 60.0f;
            push.vel[2] = 600.0f;
            const Why why = asked(3, push).why;
            run(0.7f + L.late, [&] { at_it(2, one, 0.6f); });
            middle(A.is.felling, one, after);
            float host_has[3];
            middle(W, one, host_has);
            std::snprintf(line, sizeof line, "600 N s from the other move it %.2f m where it is moved, and %.2f m for the host%s", double(after[2] - before[2]), double(host_has[2] - before[2]), why == Why::None ? "" : why_text(why));
            check(why == Why::None && after[2] - before[2] > 0.04f && host_has[2] - before[2] > 0.04f, line);
        }
        // He steps away: it is the other's at once.
        A.physics.set_push_strength(s->items.tuning.heave_newtons);
        A.physics.set_bump_transfer(s->items.tuning.bump_transfer);
        {
            float m[3];
            middle(W, one, m);
            put(2, m[0], m[1] + 0.3f, m[2] + 0.8f);
            put(3, m[0], m[1] + 0.3f, m[2] - 0.8f);
            run(0.5f + L.late, [&] { at_it(2, one, 0.6f); });
            middle(W, one, m);
            stop(2);
            put(2, m[0], m[1] + 0.3f, m[2] + 9.0f);
        }
        float till = 0.0f;
        bool his = false;
        run(4.0f + L.late, [&] { at_it(3, one, 3.0f); TreeFelling::Solid o; his = his || (W.solid(one, o) && o.held == 3); if (!his) till += float(kStep); });
        std::snprintf(line, sizeof line, "the first steps away, and it is the other's %.1f s after", double(till));
        check(his && till < 2.5f + L.late, line);

        stop(3);
        put(3, field[0] + 7.0f, field[1] + 0.3f, field[2] + 7.0f);
        rests(20.0f);
        run(L.late);

        // AFLOAT.
        lay(one, deep[0], sea - 0.2f, deep[1]);
        put(2, deep[0], sea - 1.2f, deep[1] + 4.0f);
        put(3, deep[0] + 8.0f, sea - 1.2f, deep[1] + 4.0f);
        A.stream(true); B.stream(true);
        run(6.0f + L.late);
        A.clear(); B.clear();
        middle(W, one, from);
        TreeFelling::LogState bob;
        W.log_state(one, bob);
        run(5.0f, [&] { at_it(2, one, 5.0f); });
        middle(W, one, to);
        const float swam = std::hypot(to[0] - from[0], to[2] - from[2]);
        std::snprintf(line, sizeof line, "afloat, %s, he swims into one: it gives %.3f s after and goes %.2f m; in a frame %.3f m at most for him and %.3f for the other", bob.moving ? "bobbing" : "still", double(A.gave - A.met), double(swam), double(A.jump), double(B.jump));
        check(A.met >= 0.0f && A.gave >= 0.0f && A.gave - A.met < 0.09f && swam > 0.5f && A.jump < 0.2f && B.jump < (L.loss > 0.1f ? 0.45f : 0.28f), line);
        // STOOD ON, in a calm: his weight takes it down, for everybody.
        stop(2);
        const engine::Weather::Dial blew = s->world.weather().dial();
        { engine::Weather::Dial calm = blew; calm.storm = 0.0f; calm.wind = 0.0f; calm.swell = 0.0f; s->world.weather().set_dial(calm); }
        run(3.0f + L.late);
        float high[3] = {0, 0, 0}, low[3] = {0, 0, 0}, m3[3];
        int looks = 0;
        const TreeFelling* of[3] = {&W, &A.is.felling, &B.is.felling};
        run(3.0f, [&] { for (int e = 0; e < 3; ++e) { middle(*of[e], one, m3); high[e] += m3[1]; } ++looks; });
        for (float& h : high) h /= float(looks);
        middle(A.is.felling, one, m3);
        put(2, m3[0], m3[1] + 0.6f, m3[2]);
        looks = 0;
        bool on = false;
        for (float& l : low) l = 1.0e9f;
        run(2.0f + L.late, [&] {
            at_it(2, one, 0.5f);
            on = on || A.physics.character_supported();
            for (int e = 0; e < 3; ++e) { middle(*of[e], one, m3); low[e] = (std::min)(low[e], m3[1]); }
        });
        stop(2);
        std::snprintf(line, sizeof line, "stood on%s it goes down under him: %.2f m for the host, %.2f for him and %.2f for the other", on ? "" : " NOT", double(high[0] - low[0]), double(high[1] - low[1]), double(high[2] - low[2]));
        check(on && high[1] - low[1] > 0.015f && high[0] - low[0] > 0.012f && high[2] - low[2] > 0.012f, line);
        s->world.weather().set_dial(blew);
        // Left to the sea it is the host's, and nobody has it anywhere else.
        put(2, deep[0], sea - 1.2f, deep[1] + 14.0f);
        run(6.0f + L.late);
        {
            TreeFelling::Solid o;
            W.solid(one, o);
            float far_off = 0.0f;
            run(2.0f, [&] { far_off = (std::max)(far_off, apart_by(one)); });
            std::snprintf(line, sizeof line, "left to the sea it is the host's (%d), and they have it %.2f m apart at worst", o.held, double(far_off));
            check(o.held == 0 && A.own.held() == 0 && far_off < 0.45f * (1.0f + L.late), line);
        }

        // WHO HAS IT DROPS OUT, with no word.
        put(2, field[0], field[1] + 0.3f, field[2] + 2.0f);
        put(3, field[0] + 7.0f, field[1] + 0.3f, field[2] + 7.0f);
        A.stream(true); B.stream(true);
        lay(one, field[0], field[1] + 0.1f, field[2]);
        rests(8.0f);
        run(1.0f + L.late);
        run(1.5f + L.late, [&] { at_it(2, one, 3.0f); });
        TreeFelling::Solid o;
        W.solid(one, o);
        const int had = o.held;
        // First only his places stop coming: nobody vouches for it any more.
        const uint64_t silent = s->lent.tally.silent, lost = A.own.tally.lost;
        // The host waits LentLogs::kSilent, and then its word has the line to cross: at 20% loss
        // it has been seen to take 0.7 s, where a tenth is usual.
        float quit_at = -1.0f, knew_at = -1.0f, t = 0.0f;
        {
            const auto say = A.is.mirror.voice.say;
            A.is.mirror.voice.say = nullptr;
            run(LentLogs::kSilent + 1.0f + 2.0f * L.late, [&] {
                at_it(2, one, 0.5f);
                t += float(kStep);
                if (quit_at < 0.0f && s->lent.tally.silent > silent) quit_at = t;
                if (knew_at < 0.0f && A.own.tally.lost > lost) knew_at = t;
            });
            W.solid(one, o);
            A.is.mirror.voice.say = say;
        }
        std::snprintf(line, sizeof line, "the one who had it (%d) says no more: the host takes it back after %.2f s, and he knows at %.2f (-1: never; %d has it now)", had, double(quit_at), double(knew_at), o.held);
        check(had == 2 && s->lent.tally.silent > silent && A.own.tally.lost > lost, line);
        run(1.0f + L.late, [&] { at_it(2, one, 3.0f); });
        s->host.forget(2);
        W.solid(one, o);
        std::snprintf(line, sizeof line, "he is gone altogether: nobody has it (%d)", o.held);
        check(o.held == 0 && s->lent.lent() == 0, line);
        stop(2);
        // He was not really: the same line goes on, from its first request.
        put(2, field[0], field[1] + 0.3f, field[2] + 9.0f);
        s->link.forget(2);
        s->feed.leave(2);
        guests.erase(2);
        guests[2].reset(new Pusher);
        if (!guests[2]->open(*s, 2, rocks, err)) { check(false, err.c_str()); return; }
        middle(W, one, from);
        guests[2]->stand(from[0], from[1] + 0.3f, from[2] + 1.5f);
        guests[2]->stream(true);
        s->feed.join(2);
        s->feed.let_jump(2);
        run(4.0f + 2.0f * L.late);
        Pusher& C = *guests[2];

        // WHAT IS NOT BELIEVED.
        run(2.0f + L.late, [&] { at_it(2, one, 2.0f); });
        W.solid(one, o);
        check(o.held == 2, "come again, he has it as before");
        keep = [&] { at_it(2, one, 1.0f); };
        Request q;
        q.ask = Ask::Hold;
        q.count = 1;
        q.target = two;
        const Why far_away = asked(3, q).why;
        q.target = 0x1ffffffffull;
        const Why none_such = asked(3, q).why;
        q.target = one;
        q.count = 0;
        const Why not_his = asked(3, q).why;
        q.ask = Ask::Lean;
        q.target = one;
        q.vel[0] = 1000.0f;
        for (int k = 0; k < 3; ++k) q.point[k] = field[k] + 30.0f;
        const Why no_reach = asked(3, q).why;
        std::snprintf(line, sizeof line, "one 14 m off is %s, one there is not is %s, one that is another's to give back is %s, and one pushed at from afar is %s", why_text(far_away), why_text(none_such), why_text(not_his), why_text(no_reach));
        check(far_away == Why::OutOfReach && none_such == Why::NotThere && not_his == Why::NotYours && no_reach == Why::OutOfReach, line);
        {
            const uint64_t absurd = s->feed.bodies.tally.absurd, flung = s->lent.tally.flung;
            Place p;
            double when = 0.0;
            s->link.rough(L.ping, 0.0f);                              // the last word of it is not to be an old one
            run(0.5f, [&] { at_it(2, one, 1.0f); });
            // Nothing of his for a moment: so soon after a place of his (under 0.09 s) four metres up is
            // further than one falls, and is refused for that before anybody asks what threw it.
            { const auto say = C.is.mirror.voice.say; C.is.mirror.voice.say = nullptr; run(0.3f, [&] { at_it(2, one, 1.0f); }); C.is.mirror.voice.say = say; }
            const bool known = s->feed.bodies.log_at(one, p, when);
            Places lie;
            lie.when = C.is.mirror.voice.here() + 0.1;
            lie.tick = 1;
            lie.all.assign(1, p);
            s->feed.bodies.take(3, lie, s->feed.time());             // by one whose it is not
            const uint64_t a1 = s->feed.bodies.tally.absurd;
            lie.all[0].pos[0] += 60.0f;
            s->feed.bodies.take(2, lie, s->feed.time());             // further than one can have gone
            const uint64_t a2 = s->feed.bodies.tally.absurd;
            lie.all[0] = p;
            lie.all[0].pos[1] += 4.0f;                                // thrown up in the air
            s->feed.bodies.take(2, lie, s->feed.time());
            Place now;
            s->feed.bodies.log_at(one, now, when);
            std::snprintf(line, sizeof line, "nor is a place of it from another, one 60 m off, or one in the air above it (%d, %d, %d)", int(a1 - absurd), int(a2 - a1), int(s->lent.tally.flung - flung));
            s->link.rough(L.ping, L.loss);
            check(known && a1 == absurd + 1 && a2 == a1 + 1 && s->lent.tally.flung == flung + 1 && now.pos[1] == p.pos[1], line);
        }

        // SPLIT under his hands: two halves there are for everybody, and neither is his by that.
        {
            const size_t had_logs = logs().size();
            keep = nullptr;
            TreeFelling::WoodShape w;
            w.piece = true;
            w.key = one;
            run(0.3f, [&] { at_it(2, one, 1.0f); });
            stop(2);
            const int r = W.chop_wood(w, 0.0f, 1.0e6f);              // a half: it comes apart into wood
            const bool gone = s->lent.lent() == 0 || (run(0.1f), s->lent.lent() == 0);
            run(2.0f + L.late);
            how.clear();
            rests(10.0f);
            run(1.0f + L.late);
            n = same(how);
            std::snprintf(line, sizeof line, "chopped through while he has hold of it, it is gone from his hands too (%zu); %zu differences%s", C.own.held(), n, how.c_str());
            check(r == TreeFelling::kChopBilleted && gone && C.own.held() == 0 && logs().size() == had_logs - 1 && n == 0, line);
        }
    }
    if (tells) std::printf("        lent %d, taken back %d, silent %d, flung %d, leans %d; places absurd %d of %d\n", int(s->lent.tally.lent), int(s->lent.tally.taken_back), int(s->lent.tally.silent), int(s->lent.tally.flung), int(s->lent.tally.leans),
                             int(s->feed.bodies.tally.absurd), int(s->feed.bodies.tally.taken));
    s->link.rough(0.0f, 0.0f);
    for (auto& f : guests) if (f.second->is.mirror.tally.refused) check(false, "they had to refuse something they were told");
}
void logs_test(const std::function<void(bool, const char*)>& check) {
    const LogLine lines[] = {{"through memory", 0.0f, 0.0f, 0.3f}, {"at 150 ms and 2% loss", 0.15f, 0.02f, 0.7f}, {"at 150 ms and 20% loss", 0.15f, 0.20f, 1.5f}};
    const char* only = std::getenv("BIOMES_LOGS_LINE");
    for (int i = 0; i < 3; ++i) {
        if (only && std::atoi(only) != i) continue;
        std::printf("  logs %s\n", lines[i].name);
        logs_line(check, lines[i]);
    }
}

// SOMEBODY AT THE OTHER END OF A LINE, with no world of their own and no picture: what a test or a
// measurement (serve.cpp, --crowd) calls a server with. They say where they are and how they look,
// hear all they are told, and ask what they are made to.
#ifndef TOOLS_SERVER_CALLER_H
#define TOOLS_SERVER_CALLER_H

#include "engine/server/link.h"
#include "engine/server/party.h"

#include <map>
#include <string>
#include <vector>

struct Caller {
    engine::server::Link link;
    engine::server::Guest guest;
    std::string name;
    int id = 0;
    bool in = false;
    std::map<int, int> heard;                    // events, by what they tell
    std::vector<std::string> said;
    engine::server::Event last_night;
    float at[3] = {0, 0, 0}, speed = 0.0f;
    bool lit = false, swings = false, quiet = false;
    double t = 0.0;
    float next_place = 0.0f, next_look = 0.0f;
    int visits = 0;

    void enter(const float to[3]) {
        id = guest.welcome().player;
        for (int k = 0; k < 3; ++k) at[k] = to[k];
        link.on_event = [this](int, const engine::server::Event& e) {
            ++heard[int(e.tell)];
            if (e.tell == engine::server::Tell::Said) said.push_back(e.text);
            if (e.tell == engine::server::Tell::Night) last_night = e;
            if (e.tell == engine::server::Tell::Story && e.tale.deed == engine::server::Deed::Visit) ++visits;
        };
        guest.begin(link, to);
        in = true;
    }
    int got(engine::server::Tell t) const { const auto h = heard.find(int(t)); return h == heard.end() ? 0 : h->second; }
    engine::server::Request asking(engine::server::Ask a, uint64_t target = 0) const {
        engine::server::Request q;
        q.ask = a;
        q.target = target;
        for (int k = 0; k < 3; ++k) q.from[k] = q.point[k] = q.hit[k] = at[k];
        q.from[1] += 1.55f;
        return q;
    }
    void update(float dt) {
        guest.update(dt);
        link.update(dt);
        t += double(dt);
        if (!in || quiet || guest.is() != engine::server::Guest::Is::In) return;
        if ((next_look -= dt) <= 0.0f) {
            next_look = 1.0f;
            engine::server::Request q = asking(engine::server::Ask::Look);
            q.person.name = name;
            q.person.there = true;
            q.person.lit = lit;
            q.when = t;
            link.ask(id, q, nullptr);
        }
        if ((next_place -= dt) > 0.0f) return;
        next_place = 0.05f;
        engine::server::Places p;
        p.when = t;
        p.all.resize(1);
        engine::server::Place& me = p.all[0];
        me.of = engine::server::Place::Of::Person;
        me.key = uint64_t(id);
        for (int k = 0; k < 3; ++k) me.pos[k] = at[k];
        me.speed = speed;
        link.cast(id, true, p);
    }
};

#endif

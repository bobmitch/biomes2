// HOW WELL A PLAYER'S MACHINE HAS WHAT MOVES (places.h), for a test: every step of what
// the host had is noted here, and what is drawn elsewhere is held against it -- how far
// each thing is from where the host had it at the moment it is drawn at, how long ago
// that moment is, and whether it ever goes further in a frame than the host did.
#ifndef ENGINE_SERVER_WATCH_H
#define ENGINE_SERVER_WATCH_H

#include "engine/server/feed.h"
#include "engine/server/places.h"
#include "engine/server/things.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <string>

namespace engine {
namespace server {

class Watch {
public:
    // A step of the host's, as of the feed's own clock.
    void note(const Stores& s, const Feed& f) {
        Place p;
        bool moving = false;
        for (What w : {What::Creature, What::Log, What::Drop}) {
            std::vector<uint64_t> ids;
            things(s, w, ids);
            for (uint64_t k : ids) if (place_now(s, w, k, p, moving)) note(p, f.stamp(w));
        }
    }
    void note(const Place& p, double t) {
        std::deque<At>& h = had_[Tracks::Key(int(p.of), p.key)];
        if (!h.empty() && t <= h.back().t) return;
        h.push_back({t, {p.pos[0], p.pos[1], p.pos[2]}});
        while (h.size() > 600) h.pop_front();
    }

    struct Look {
        size_t looks = 0, cuts = 0;
        float  of[3] = {0, 0, 0};             // `off`, by Place::Of
        float  off = 0.0f, step = 0.0f, behind = 0.0f, still_off = 0.0f;   // the worst: metres, times the host's own speed, seconds
        // `off` against the most that hearing of it only every so often can cost: between two
        // places `gap` seconds apart, a body that never went faster than v can have been
        // v x gap / 2 off the straight way. Over 1, something else is wrong.
        float  share = 0.0f, share_off = 0.0f, share_speed = 0.0f;
        double off_sum = 0.0;
        std::string what;                     // which the worst of `off` was, and when
    } look;

    // What is drawn there now, `dt` after the last time. `now`: the host's clock.
    void at(const Tracks& t, double now, float dt) {
        std::map<Tracks::Key, Last> last;
        for (const Tracks::Key& k : t.all()) {
            Tracks::Seen s;
            const auto h = had_.find(k);
            if (k.first == int(Place::Of::Person) || h == had_.end() || !t.drawn(Place::Of(k.first), k.second, s)) continue;
            const std::deque<At>& had = h->second;
            if (s.at < had.front().t || s.at > had.back().t) continue;
            size_t i = 0;
            while (i + 1 < had.size() && had[i + 1].t <= s.at) ++i;
            // Where the host had it then, and the fastest it went about that time. Put
            // somewhere, it is told of a twentieth of a second after.
            float off = 1.0e9f, speed = 0.0f;
            bool put = false;
            for (size_t j = i; j > 0 && had[j].t > s.at - 0.4; --j) step(had[j - 1], had[j], s.at, speed, put);
            for (size_t j = i; j + 1 < had.size() && had[j].t < s.at + 0.2; ++j) step(had[j], had[j + 1], s.at, speed, put);
            if (put) { for (const At& a : had) if (std::fabs(a.t - s.at) < 0.08) off = (std::min)(off, gap(a.p, s.p.pos)); }
            else {
                float p[3];
                const float u = i + 1 < had.size() ? float((s.at - had[i].t) / (had[i + 1].t - had[i].t)) : 0.0f;
                for (int c = 0; c < 3; ++c) p[c] = had[i].p[c] + (i + 1 < had.size() ? (had[i + 1].p[c] - had[i].p[c]) * u : 0.0f);
                off = gap(p, s.p.pos);
            }
            ++look.looks;
            look.off_sum += double(off);
            look.of[k.first] = (std::max)(look.of[k.first], off);
            // (A few centimetres are the last of a thing coming to rest, the word of which was lost.)
            const float share = put ? 0.0f : (off - 0.04f) / ((std::max)(speed, 0.25f) * 0.5f * (std::max)(s.gap, kPace[s.p.pace & 3]));
            if (share > look.share) { look.share = share; look.share_off = off; look.share_speed = speed; }
            if (off > look.off) {
                look.off = off;
                char b[96];
                std::snprintf(b, sizeof b, "%s %llu at %.2f s", k.first == 0 ? "creature" : k.first == 1 ? "log" : "drop", static_cast<unsigned long long>(k.second), s.at);
                look.what = b;
            }
            // One that has stopped, the word of which was lost, waits where it is: only one
            // that has gone on since is behind.
            if (s.p.pace == 0 && gap(had.back().p, s.p.pos) > 0.05f) look.behind = (std::max)(look.behind, float(now - s.at));
            const auto was = last_.find(k);
            // Not heard of for kLost, it is put where it is next heard of: that is the rule, and
            // what a bad line does. Any other time it is wrong.
            const bool waited = was != last_.end() && s.at - was->second.since > double(kLost);
            if (s.cut) look.cuts += waited ? 0 : 1;
            else if (was != last_.end()) look.step = (std::max)(look.step, (gap(was->second.p, s.p.pos) - 0.012f) / ((std::max)(speed, 0.25f) * dt));
            Last l;
            for (int c = 0; c < 3; ++c) l.p[c] = s.p.pos[c];
            l.since = was != last_.end() && gap(was->second.p, s.p.pos) < 0.001f ? was->second.since : s.at;
            last[k] = l;
        }
        last_.swap(last);
    }

private:
    struct At { double t; float p[3]; };
    struct Last { float p[3]; double since; };         // where it was drawn, and since when
    static float gap(const float a[3], const float b[3]) { return std::hypot(std::hypot(a[0] - b[0], a[1] - b[1]), a[2] - b[2]); }
    static void step(const At& a, const At& b, double at, float& speed, bool& put) {
        const float d = gap(a.p, b.p), v = d / float(b.t - a.t);
        if (d > 1.0f && v > 60.0f) { put = put || std::fabs(b.t - at) < 0.08; return; }      // put there
        speed = (std::max)(speed, v);
    }
    std::map<Tracks::Key, std::deque<At> > had_;
    std::map<Tracks::Key, Last> last_;
};

}  // namespace server
}  // namespace engine

#endif

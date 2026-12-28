#include "engine/server/link.h"

#include <algorithm>

namespace engine {
namespace server {

void Link::rough(float ping_s, float loss) {
    settle();
    ping_ = (std::max)(0.0f, ping_s);
    loss_ = (std::max)(0.0f, (std::min)(0.9f, loss));
}

float Link::roll() {
    dice_ ^= dice_ << 13;
    dice_ ^= dice_ >> 7;
    dice_ ^= dice_ << 17;
    return float(dice_ >> 40) / 16777216.0f;
}

void Link::send(int player, bool up, const Message& m) {
    Parcel p;
    p.player = player;
    p.up = up;
    if (!encode(m, p.bytes)) { ++tally.bad; return; }
    ++tally.sent;
    tally.bytes += p.bytes.size();
    const bool twice = roll() < loss_;
    if (roll() < loss_) ++tally.lost;
    else {
        p.at = now_ + 0.5f * ping_ * (0.8f + 0.4f * roll());
        road_.push_back(p);
    }
    if (!twice) return;
    ++tally.twice;
    p.at = now_ + 0.5f * ping_ * (0.8f + 0.4f * roll());
    road_.push_back(std::move(p));
}

bool Link::ask(int player, Request q, Then then) {
    End& e = ends_[player];
    ++tally.asked;
    q.player = player;
    q.id = e.next;
    Answer no;
    no.ask = q.ask;
    no.id = q.id;
    no.why = !valid(q) ? Why::Malformed : e.waits.size() >= kAhead ? Why::TooMany : Why::None;
    if (no.why != Why::None) {
        if (then) then(no);
        return false;
    }
    ++e.next;
    if (direct()) {
        std::vector<Answer> out;
        host_->receive(q, out);
        for (const Answer& a : out)
            if (a.id == q.id && then) then(a);
        return true;
    }
    Message m;
    m.kind = Kind::Request;
    m.request = q;
    Wait w;
    w.q = std::move(q);
    w.then = std::move(then);
    e.waits[w.q.id] = std::move(w);
    send(player, true, m);
    return true;
}

void Link::tell(int player, Event ev) {
    End& e = ends_[player];
    ev.seq = ++e.told;
    if (direct()) {
        e.heard = ev.seq;
        if (on_event) on_event(player, ev);
        return;
    }
    Untold u;
    u.e = ev;
    e.untold.push_back(u);
    Message m;
    m.kind = Kind::Event;
    m.event = ev;
    send(player, false, m);
}

void Link::answered(int player, const Answer& a) {
    End& e = ends_[player];
    const auto it = e.waits.find(a.id);
    if (it == e.waits.end() || it->second.q.ask != a.ask) return;      // heard already
    const Then then = std::move(it->second.then);
    e.waits.erase(it);                     // before it is told: it may ask again
    if (then) then(a);
}

void Link::arrived(const Parcel& p) {
    Message m;
    if (!decode(p.bytes.data(), p.bytes.size(), m)) { ++tally.bad; return; }
    End& e = ends_[p.player];
    if (p.up && m.kind == Kind::Request) {
        // A connection speaks for one player.
        if (m.request.player != p.player) { ++tally.bad; return; }
        std::vector<Answer> out;
        host_->receive(m.request, out);
        for (const Answer& a : out) {
            Message r;
            r.kind = Kind::Answer;
            r.answer = a;
            send(p.player, false, r);
        }
    } else if (p.up && m.kind == Kind::Ack) {
        e.untold.erase(std::remove_if(e.untold.begin(), e.untold.end(), [&](const Untold& u) { return u.e.seq <= m.ack; }),
                       e.untold.end());
    } else if (!p.up && m.kind == Kind::Answer) {
        answered(p.player, m.answer);
    } else if (!p.up && m.kind == Kind::Event) {
        // In order: one that has overtaken another is sent again.
        const bool next = m.event.seq == e.heard + 1;
        if (next) e.heard = m.event.seq;
        if (e.heard > 0) {
            Message r;
            r.kind = Kind::Ack;
            r.ack = e.heard;
            send(p.player, true, r);
        }
        if (next && on_event) on_event(p.player, m.event);
    } else ++tally.bad;                    // the wrong way round
}

void Link::update(float dt) {
    if (direct()) return;
    now_ += dt;
    // Those due, in the order they arrive; what serving them sends is for later.
    std::vector<Parcel> due;
    for (size_t i = 0; i < road_.size();) {
        if (road_[i].at > now_) { ++i; continue; }
        due.push_back(std::move(road_[i]));
        road_.erase(road_.begin() + std::ptrdiff_t(i));
    }
    std::stable_sort(due.begin(), due.end(), [](const Parcel& a, const Parcel& b) { return a.at < b.at; });
    for (const Parcel& p : due) arrived(p);
    // Not heard of in half as long again as it should take: once more.
    const float again = 0.05f + 1.5f * ping_;
    std::vector<std::pair<int, Message> > up, down;
    for (auto& kv : ends_) {
        for (auto& w : kv.second.waits) {
            if ((w.second.since += dt) < again) continue;
            w.second.since = 0.0f;
            Message m;
            m.kind = Kind::Request;
            m.request = w.second.q;
            up.push_back(std::make_pair(kv.first, m));
        }
        for (Untold& u : kv.second.untold) {
            if ((u.since += dt) < again) continue;
            u.since = 0.0f;
            Message m;
            m.kind = Kind::Event;
            m.event = u.e;
            down.push_back(std::make_pair(kv.first, m));
        }
    }
    for (const auto& s : up) send(s.first, true, s.second);
    for (const auto& s : down) send(s.first, false, s.second);
}

bool Link::settle() {
    auto busy = [this] {
        for (const auto& kv : ends_) if (!kv.second.waits.empty() || !kv.second.untold.empty()) return true;
        return false;
    };
    for (int i = 0; i < 6000 && busy(); ++i) update(0.01f);
    return !busy();
}

void Link::clear() {
    road_.clear();
    std::map<int, End> was;
    was.swap(ends_);
    for (auto& kv : was) {
        // Both ends begin again from 1.
        host_->forget(kv.first);
        for (auto& w : kv.second.waits) {
            Answer no;
            no.ask = w.second.q.ask;
            no.id = w.first;
            no.why = Why::Refused;
            if (w.second.then) w.second.then(no);
        }
    }
}

void Link::forget(int player) {
    road_.erase(std::remove_if(road_.begin(), road_.end(), [&](const Parcel& p) { return p.player == player; }), road_.end());
    ends_.erase(player);
    host_->forget(player);
}

void Link::waiting(int player, const std::function<void(const Request&)>& f) const {
    const auto it = ends_.find(player);
    if (it != ends_.end()) for (const auto& w : it->second.waits) f(w.second.q);
}
bool Link::waiting(int player, Ask a, uint64_t target) const {
    bool any = false;
    waiting(player, [&](const Request& q) { any = any || (q.ask == a && q.target == target); });
    return any;
}
size_t Link::waiting() const {
    size_t n = 0;
    for (const auto& kv : ends_) n += kv.second.waits.size();
    return n;
}

}  // namespace server
}  // namespace engine

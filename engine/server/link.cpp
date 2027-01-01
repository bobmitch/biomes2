#include "engine/server/link.h"

#include <algorithm>
#include <chrono>
#include <thread>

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
    std::vector<uint8_t> b;
    if (!encode(m, b)) { ++tally.bad; return; }
    carry(player, up, b);
}

void Link::wire(int player, bool up, std::function<void(const std::vector<uint8_t>&)> send, std::function<float()> ping) {
    End& e = ends_[player];
    e.wire = std::move(send);
    e.wire_ping = std::move(ping);
    e.up = up;
}

bool Link::wired(int player) const {
    const auto it = ends_.find(player);
    return it != ends_.end() && it->second.wire;
}

bool Link::came(int player, const uint8_t* bytes, size_t n) {
    const auto it = ends_.find(player);
    if (it == ends_.end() || !it->second.wire || n > kMaxMessage) { ++tally.bad; return false; }
    if (!it->second.up && (it->second.words -= 1.0f) < 0.0f) { it->second.words = 0.0f; it->second.over += 1.0f; ++tally.unread; return true; }
    Parcel p;
    p.player = player;
    p.up = !it->second.up;
    p.bytes.assign(bytes, bytes + n);
    return arrived(p);
}

void Link::carry(int player, bool up, const std::vector<uint8_t>& bytes) {
    const auto it = ends_.find(player);
    if (it != ends_.end() && it->second.wire) {
        ++tally.sent;
        tally.bytes += bytes.size();
        if (!up) tally.down += bytes.size() + kWrap;
        it->second.wire(bytes);
        return;
    }
    Parcel p;
    p.player = player;
    p.up = up;
    p.bytes = bytes;
    ++tally.sent;
    tally.bytes += p.bytes.size();
    if (!up) tally.down += p.bytes.size() + kWrap;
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
    if (direct(player)) {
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

void Link::post(int player, const Event& ev) {
    End& e = ends_[player];
    ++tally.events;
    if (!direct(player)) { e.post.push_back(ev); return; }
    Event now = ev;
    now.seq = e.heard = ++e.told;
    if (on_event) on_event(player, now);
}

void Link::flush(int player) {
    const auto it = ends_.find(player);
    if (it == ends_.end() || it->second.post.empty()) return;
    End& e = it->second;
    std::vector<Event> all;
    all.swap(e.post);
    Message m;
    m.kind = Kind::Events;
    size_t full = kEventsHead;
    auto away = [&] {
        if (m.events.empty()) return;
        m.first = e.told + 1;
        for (size_t i = 0; i < m.events.size(); ++i) if (m.events[i].tell == Tell::Save) e.saves = m.first + uint32_t(i);
        e.told += uint32_t(m.events.size());
        Untold& u = e.untold[m.first];
        u.last = e.told;
        if (encode(m, u.bytes)) carry(player, false, u.bytes);
        else ++tally.bad;                  // each was weighed below: this cannot be
        m.events.clear();
        full = kEventsHead;
    };
    for (Event& ev : all) {
        const size_t n = event_bytes(ev);
        if (n == 0) { ++tally.bad; continue; }
        if (full + n > kMaxMessage || m.events.size() >= kMaxEvents) away();
        full += n;
        m.events.push_back(std::move(ev));
    }
    away();
}

void Link::cast(int player, bool up, const Places& p) {
    if (p.all.empty()) return;
    Message m;
    m.kind = Kind::Places;
    m.places.when = p.when;
    m.places.tick = ++ends_[player].cast[up];
    if (direct(player)) {
        m.places.all = p.all;
        catch_places(player, up, m.places);
        return;
    }
    size_t full = kPlacesHead;
    std::vector<uint8_t> b;
    auto away = [&] {
        if (m.places.all.empty()) return;
        if (encode(m, b)) {
            if (!up) tally.places += b.size() + kWrap;
            carry(player, up, b);
        } else ++tally.bad;                // each was weighed below: this cannot be
        m.places.all.clear();
        full = kPlacesHead;
    };
    for (const Place& q : p.all) {
        const size_t n = place_bytes(q);
        if (n == 0) { ++tally.bad; continue; }
        if (full + n > kMaxMessage || m.places.all.size() >= 255) away();
        full += n;
        m.places.all.push_back(q);
    }
    away();
}

void Link::catch_places(int player, bool up, const Places& p) {
    uint32_t& caught = ends_[player].caught[up];
    if (p.tick < caught) { ++tally.stale; return; }
    caught = p.tick;
    if (on_places) on_places(player, up, p);
}

float Link::overdue(int player) const {
    const auto it = ends_.find(player);
    float a = 0.0f;
    if (it != ends_.end()) for (const auto& u : it->second.untold) a = (std::max)(a, u.second.age);
    return a;
}

size_t Link::backlog(int player) const {
    const auto it = ends_.find(player);
    size_t n = 0;
    if (it != ends_.end()) for (const auto& u : it->second.untold) n += u.second.bytes.size();
    return n;
}

void Link::amiss(int player, What what, const std::vector<uint64_t>& keys) {
    if (direct(player)) {
        if (on_amiss) for (uint64_t k : keys) on_amiss(player, what, k);
        return;
    }
    Message m;
    m.kind = Kind::Amiss;
    m.what = what;
    for (size_t i = 0; i < keys.size(); i += kMaxMarks) {
        m.keys.assign(keys.begin() + std::ptrdiff_t(i), keys.begin() + std::ptrdiff_t((std::min)(keys.size(), i + kMaxMarks)));
        send(player, true, m);
    }
}

// Events have come. Those whose turn it is are acted on, and any that were waiting
// for them; those before their turn wait.
void Link::hear(int player, Message& m) {
    End* e = &ends_[player];
    e->acks = true;
    if (m.first > e->heard + 1) {
        if (e->ahead.size() < 4 * kMaxAhead) e->ahead[m.first] = std::move(m.events);
        return;
    }
    if (m.first <= e->heard) return;       // had already
    std::vector<Event> now = std::move(m.events);
    for (;;) {
        for (Event& ev : now) {
            ev.seq = ++e->heard;
            if (ev.tell == Tell::Save) {
                e->saving = true;
                e->save = ev;
                saved(player);
            } else if (on_event) on_event(player, ev);
            const auto it = ends_.find(player);
            if (it == ends_.end()) return; // it sent them away
            e = &it->second;
        }
        const auto next = e->ahead.find(e->heard + 1);
        if (next == e->ahead.end()) return;
        now = std::move(next->second);
        e->ahead.erase(next);
    }
}

void Link::answered(int player, const Answer& a) {
    End& e = ends_[player];
    const auto it = e.waits.find(a.id);
    if (it == e.waits.end() || it->second.q.ask != a.ask) return;      // heard already
    if (a.after > e.heard || (e.saving && a.id > e.save.upto)) return; // not yet: it will be asked for again
    const Then then = std::move(it->second.then);
    e.waits.erase(it);                     // before it is told: it may ask again
    if (then) then(a);
    saved(player);
}

// The save they have heard of, once its moment has come.
void Link::saved(int player) {
    const auto it = ends_.find(player);
    if (it == ends_.end() || !it->second.saving) return;
    End& e = it->second;
    if (!e.waits.empty() && e.waits.begin()->first <= e.save.upto) return;
    e.saving = false;
    const Event now = e.save;
    if (on_event) on_event(player, now);
}

bool Link::arrived(const Parcel& p) {
    Message m;
    if (!decode(p.bytes.data(), p.bytes.size(), m)) { ++tally.bad; return false; }
    End& e = ends_[p.player];
    if (p.up && m.kind == Kind::Request) {
        // A connection speaks for one player.
        if (!host_ || m.request.player != p.player) { ++tally.bad; return false; }
        std::vector<Answer> out;
        host_->receive(m.request, out, bool(e.wire));
        for (const Answer& a : out) {
            Message r;
            r.kind = Kind::Answer;
            r.answer = a;
            r.answer.after = ends_[p.player].saves;
            send(p.player, false, r);
        }
    } else if (p.up && m.kind == Kind::Ack) {
        for (auto it = e.untold.begin(); it != e.untold.end() && it->second.last <= m.ack;) it = e.untold.erase(it);
        for (uint32_t f : m.ahead) e.untold.erase(f);
    } else if (p.up && m.kind == Kind::Amiss) {
        if (on_amiss) for (uint64_t k : m.keys) on_amiss(p.player, m.what, k);
    } else if (!p.up && m.kind == Kind::Answer) {
        if (!lose || !lose(m.answer)) answered(p.player, m.answer);
    } else if (!p.up && m.kind == Kind::Events) {
        hear(p.player, m);
    } else if (m.kind == Kind::Places) {
        if (p.up && e.wire && (e.casts -= 1.0f) < 0.0f) { e.casts = 0.0f; return true; }
        catch_places(p.player, p.up, m.places);
    } else { ++tally.bad; return false; }  // the wrong way round
    return true;
}

void Link::update(float dt) {
    bool any = !direct();
    for (const auto& kv : ends_) any = any || kv.second.wire;
    if (!any) return;
    now_ += dt;
    if (host_) host_->tick(dt);
    for (auto& kv : ends_) {
        kv.second.words = (std::min)(kWords, kv.second.words + kWords * dt);
        kv.second.casts = (std::min)(kCasts, kv.second.casts + kCasts * dt);
        kv.second.over = (std::max)(0.0f, kv.second.over - 0.5f * kWords * dt);
    }
    // Those due, in the order they arrive; what serving them sends is for later.
    std::vector<Parcel> due;
    for (size_t i = 0; i < road_.size();) {
        if (road_[i].at > now_) { ++i; continue; }
        due.push_back(std::move(road_[i]));
        road_.erase(road_.begin() + std::ptrdiff_t(i));
    }
    std::stable_sort(due.begin(), due.end(), [](const Parcel& a, const Parcel& b) { return a.at < b.at; });
    for (const Parcel& p : due) arrived(p);
    std::vector<int> all;
    for (auto& kv : ends_) all.push_back(kv.first);
    for (int id : all) {
        flush(id);
        End& e = ends_[id];
        if (!e.acks) continue;
        // One word for all that came.
        e.acks = false;
        Message r;
        r.kind = Kind::Ack;
        r.ack = e.heard;
        for (const auto& a : e.ahead) if (r.ahead.size() < kMaxAhead) r.ahead.push_back(a.first);
        send(id, true, r);
    }
    // Not heard of in half as long again as it should take: once more. After a few of those it is
    // not lost but waited for, and asked after less and less often.
    const auto wait = [](float again, int times) { return times < 3 ? again : (std::max)(again, (std::min)(1.0f, again * float(1 << (std::min)(times - 2, 6)))); };
    std::vector<std::pair<int, Message> > up;
    std::vector<std::pair<int, std::vector<uint8_t> > > down;
    for (auto& kv : ends_) {
        const float again = 0.05f + 1.5f * (kv.second.wire ? (std::min)(2.0f, kv.second.wire_ping ? kv.second.wire_ping() : 0.2f) : ping_);
        for (auto& w : kv.second.waits) {
            if ((w.second.since += dt) < wait(again, w.second.times)) continue;
            w.second.since = 0.0f;
            ++w.second.times;
            Message m;
            m.kind = Kind::Request;
            m.request = w.second.q;
            up.push_back(std::make_pair(kv.first, m));
        }
        for (auto& u : kv.second.untold) {
            u.second.age += dt;
            if ((u.second.since += dt) < wait(again, u.second.times)) continue;
            u.second.since = 0.0f;
            ++u.second.times;
            down.push_back(std::make_pair(kv.first, u.second.bytes));
        }
    }
    for (const auto& s : up) send(s.first, true, s.second);
    tally.again += down.size();
    for (const auto& s : down) carry(s.first, false, s.second);
}

bool Link::settle() {
    auto busy = [this] {
        for (const auto& kv : ends_) if (!kv.second.wire && (!kv.second.waits.empty() || !kv.second.untold.empty() || !kv.second.post.empty())) return true;
        return false;
    };
    if (idle) {
        auto asked = [this] { for (const auto& kv : ends_) if (kv.second.wire && !kv.second.waits.empty()) return true; return false; };
        for (int i = 0; i < 150 && asked(); ++i) {
            idle();
            update(0.01f);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    for (int i = 0; i < 6000 && busy(); ++i) update(0.01f);
    return !busy();
}

void Link::clear() {
    road_.clear();
    std::map<int, End> was;
    was.swap(ends_);
    for (auto& kv : was) {
        // Both ends begin again from 1.
        if (host_) host_->forget(kv.first);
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
    if (host_) host_->forget(player);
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

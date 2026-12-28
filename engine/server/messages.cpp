#include "engine/server/messages.h"

#include <cmath>
#include <cstring>

namespace engine {
namespace server {

const char* ask_name(Ask a) {
    static const char* k[size_t(Ask::kCount)] = {"strike a creature", "strike wood", "strike a sapling", "strike ore",
        "strike a piece", "dig", "place a piece", "take a piece down", "pick up", "take", "pick a plant", "take a round",
        "empty a grave",
        "set down", "tend a fire", "take off a spit", "put on a spit"};
    return a < Ask::kCount ? k[size_t(a)] : "?";
}
const char* why_text(Why w) {
    static const char* k[size_t(Why::kCount)] = {"", "malformed", "no such player", "not there", "out of reach", "not yours",
        "full", "rain", "no fuel", "nothing to stand on", "no station", "too deep", "not ready", "refused", "too many waiting"};
    return w < Why::kCount ? k[size_t(w)] : "?";
}

namespace {

// Three things to do with a field: write it, read it, or only look at it.
class Writer {
public:
    explicit Writer(std::vector<uint8_t>& b) : b_(b) {}
    static const bool kReads = false;
    bool ok = true;
    void raw(uint64_t& v, int bytes) { for (int i = 0; i < bytes; ++i) b_.push_back(uint8_t(v >> (8 * i))); }
private:
    std::vector<uint8_t>& b_;
};
class Reader {
public:
    Reader(const uint8_t* p, size_t n) : p_(p), left_(n) {}
    static const bool kReads = true;
    bool ok = true;
    void raw(uint64_t& v, int bytes) {
        v = 0;
        if (!ok || left_ < size_t(bytes)) { ok = false; return; }
        for (int i = 0; i < bytes; ++i) v |= uint64_t(p_[i]) << (8 * i);
        p_ += bytes;
        left_ -= size_t(bytes);
    }
    bool done() const { return ok && left_ == 0; }
private:
    const uint8_t* p_;
    size_t left_;
};
struct Looker {
    static const bool kReads = false;
    bool ok = true;
    void raw(uint64_t&, int) {}
};

template <class A> void whole(A& a, uint64_t& v, uint64_t lo, uint64_t hi, int bytes) {
    if (!A::kReads && (v < lo || v > hi)) { a.ok = false; return; }
    a.raw(v, bytes);
    if (v < lo || v > hi) a.ok = false;
}
template <class A> void u64(A& a, uint64_t& v, uint64_t lo = 0) { whole(a, v, lo, ~0ull, 8); }
template <class A> void u32(A& a, uint32_t& v, uint32_t lo = 0) {
    uint64_t w = v;
    whole(a, w, lo, 0xFFFFFFFFull, 4);
    if (A::kReads) v = uint32_t(w);
}
// Any int from lo to hi, both at most 2^31 from 0: sent as how far over lo it is.
template <class A> void num(A& a, int& v, int lo, int hi) {
    uint64_t w = uint64_t(int64_t(v) - int64_t(lo));      // under lo wraps, and is refused
    const uint64_t span = uint64_t(int64_t(hi) - int64_t(lo));
    whole(a, w, 0, span, span < 256 ? 1 : span < 65536 ? 2 : 4);
    if (A::kReads && a.ok) v = int(int64_t(w) + lo);
}
template <class A> void flag(A& a, bool& v) {
    uint64_t w = v ? 1 : 0;
    whole(a, w, 0, 1, 1);
    if (A::kReads) v = w == 1;
}
template <class A, class E> void pick(A& a, E& e) {
    uint64_t w = uint64_t(e);
    whole(a, w, 0, uint64_t(E::kCount) - 1, 1);
    if (A::kReads && a.ok) e = E(w);
}
template <class A> void byte(A& a, uint8_t& v, uint8_t hi) {
    uint64_t w = v;
    whole(a, w, 0, hi, 1);
    if (A::kReads) v = uint8_t(w);
}
template <class A> void real(A& a, float& v, float lo, float hi) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    uint64_t w = bits;
    a.raw(w, 4);
    if (A::kReads) { bits = uint32_t(w); std::memcpy(&v, &bits, 4); }
    if (!(v >= lo && v <= hi)) a.ok = false;              // no number at all fails both
}
template <class A> void point(A& a, float p[3]) { for (int k = 0; k < 3; ++k) real(a, p[k], -kFarthest, kFarthest); }
// A direction: a unit vector, or near enough to be made one.
template <class A> void way(A& a, float d[3]) {
    for (int k = 0; k < 3; ++k) real(a, d[k], -1.01f, 1.01f);
    const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (!(l2 > 0.9f && l2 < 1.1f)) a.ok = false;
}
template <class A> void stacks(A& a, std::vector<Stack>& s, size_t least) {
    uint64_t n = s.size();
    whole(a, n, least, kMaxStacks, 1);
    if (!a.ok) return;
    if (A::kReads) s.assign(size_t(n), Stack());
    for (Stack& k : s) {
        num(a, k.item, 0, 65535);
        num(a, k.count, 1, 65535);
        real(a, k.wear, 0.0f, 1.0f);
    }
}

const float kMostDamage = 100000.0f;

template <class A> void fields(A& a, Request& q) {
    pick(a, q.ask);
    num(a, q.player, 1, kMaxPlayer);
    u32(a, q.id, 1);
    point(a, q.from);
    if (!a.ok) return;
    switch (q.ask) {
    case Ask::StrikeCreature:
        u64(a, q.target, 1); u64(a, q.serial); flag(a, q.thrown); point(a, q.point); way(a, q.dir);
        real(a, q.damage, 0.0f, kMostDamage);
        for (float& s : q.types.share) real(a, s, 0.0f, 1.0f);
        for (float& b : q.builds) real(a, b, 0.0f, kMostDamage);
        real(a, q.poise, 0.0f, kMostDamage);
        real(a, q.sneak_mult, 0.0f, 100.0f);
        break;
    case Ask::StrikeWood:
        u64(a, q.target); flag(a, q.piece); point(a, q.point); real(a, q.damage, 0.0f, kMostDamage); num(a, q.tier, 0, 100);
        break;
    case Ask::StrikeSapling:
        u64(a, q.target); point(a, q.point); way(a, q.dir);
        break;
    case Ask::StrikeOre:
        u64(a, q.target); point(a, q.point); way(a, q.dir); real(a, q.damage, 0.0f, kMostDamage); num(a, q.tier, 0, 100);
        break;
    case Ask::StrikePiece:
        u64(a, q.target, 1); point(a, q.point); real(a, q.damage, 0.0f, kMostDamage);
        break;
    case Ask::Dig:
        point(a, q.point); point(a, q.hit); way(a, q.dir); real(a, q.radius, 0.05f, 16.0f); flag(a, q.fill); num(a, q.item, 0, 65535);
        break;
    case Ask::Place: {
        num(a, q.type, 0, 65535); point(a, q.point);
        for (float& t : q.turn) real(a, t, -1.01f, 1.01f);
        const float l2 = q.turn[0] * q.turn[0] + q.turn[1] * q.turn[1];
        if (!(l2 > 0.99f && l2 < 1.01f)) a.ok = false;
        break;
    }
    case Ask::TakeDown: case Ask::CookTake:
        u64(a, q.target, 1);
        break;
    case Ask::PickUp:
        u64(a, q.target, 1); num(a, q.count, 0, 65535); byte(a, q.by, 3); point(a, q.point);
        break;
    case Ask::Take:
        u64(a, q.target, 1); num(a, q.count, 0, 65535);
        break;
    case Ask::PickPlant: case Ask::TakeRound:
        u64(a, q.target);
        break;
    case Ask::TakeGrave:
        u64(a, q.target, 1); stacks(a, q.stacks, 0);
        break;
    case Ask::SetDown:
        stacks(a, q.stacks, 1); point(a, q.point);
        break;
    case Ask::Fire:
        u64(a, q.target, 1); num(a, q.count, 0, 1);
        break;
    case Ask::CookPut:
        u64(a, q.target, 1); num(a, q.item, 0, 65535);
        break;
    case Ask::kCount: a.ok = false; break;
    }
}

template <class A> void fields(A& a, Answer& r) {
    pick(a, r.ask);
    u32(a, r.id, 1);
    flag(a, r.ok);
    pick(a, r.why);
    if (!a.ok) return;
    const float most = 1.0e9f;
    switch (r.ask) {
    case Ask::StrikeCreature:
        flag(a, r.died); flag(a, r.sneak); flag(a, r.npc); real(a, r.through, 0.0f, 1000.0f);
        break;
    case Ask::StrikeWood:
        num(a, r.result, 0, 15); flag(a, r.piece); u32(a, r.tree); num(a, r.stage, 0, 15); num(a, r.hits, 0, 65535);
        num(a, r.need, 0, 65535); num(a, r.wood, 0, 65535); num(a, r.need_tier, 0, 100);
        break;
    case Ask::StrikeSapling:
        flag(a, r.gone); stacks(a, r.gives, 0);
        break;
    case Ask::StrikeOre:
        flag(a, r.gone); num(a, r.broken, 0, 255); real(a, r.left, 0.0f, most); real(a, r.whole, 0.0f, most);
        break;
    case Ask::StrikePiece:
        flag(a, r.gone); real(a, r.left, -most, most); real(a, r.whole, 0.0f, most);
        break;
    case Ask::Dig: num(a, r.voxels, 0, 1 << 30); num(a, r.broken, 0, 255); break;
    case Ask::Place: case Ask::PickUp: u64(a, r.target); break;
    case Ask::Take: flag(a, r.held); byte(a, r.by, 3); stacks(a, r.gives, 0); break;
    case Ask::TakeDown: case Ask::PickPlant: case Ask::TakeRound: case Ask::TakeGrave: case Ask::CookTake: stacks(a, r.gives, 0); break;
    case Ask::Fire: num(a, r.result, 0, 2); break;
    case Ask::CookPut: flag(a, r.lit); break;
    case Ask::SetDown: break;
    case Ask::kCount: a.ok = false; break;
    }
}

template <class A> void fields(A& a, Event& e) {
    pick(a, e.tell);
    u32(a, e.seq, 1);
    u32(a, e.drop, 1);
    num(a, e.item, 0, 65535);
    num(a, e.count, 1, 65535);
    byte(a, e.by, 3);
}

template <class A> void fields(A& a, Message& m) {
    pick(a, m.kind);
    if (!a.ok) return;
    switch (m.kind) {
    case Kind::Request: fields(a, m.request); break;
    case Kind::Answer:  fields(a, m.answer); break;
    case Kind::Event:   fields(a, m.event); break;
    case Kind::Ack:     u32(a, m.ack, 1); break;
    case Kind::kCount:  a.ok = false; break;
    }
}

}  // namespace

bool valid(const Request& q) {
    Looker a;
    Request copy = q;
    fields(a, copy);
    return a.ok;
}

bool encode(const Message& m, std::vector<uint8_t>& out) {
    out.assign(1, kProtocol);
    Writer a(out);
    Message copy = m;
    fields(a, copy);
    if (a.ok && out.size() <= kMaxMessage) return true;
    out.clear();
    return false;
}

bool decode(const uint8_t* bytes, size_t n, Message& m) {
    if (!bytes || n < 2 || n > kMaxMessage || bytes[0] != kProtocol) return false;
    Reader a(bytes + 1, n - 1);
    m = Message();
    fields(a, m);
    return a.done();
}

}  // namespace server
}  // namespace engine

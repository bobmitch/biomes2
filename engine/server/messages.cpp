#include "engine/server/messages.h"

#include "engine/svdag/brick_store.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {
namespace server {

const char* ask_name(Ask a) {
    static const char* k[size_t(Ask::kCount)] = {"strike a creature", "strike wood", "strike a sapling", "strike ore",
        "strike a piece", "dig", "place a piece", "take a piece down", "pick up", "take", "pick a plant", "take a round",
        "empty a grave",
        "set down", "tend a fire", "take off a spit", "put on a spit", "look otherwise", "wake", "leave a grave", "throw", "judge a blow",
        "go to bed", "point something out", "take or leave the tiller", "shove a vessel", "ram the shore", "take a vessel back", "take hold of a log", "push a log",
        "say what they know", "talk", "have heard", "have been visited", "use a site", "have got",
        "throw down", "open or shut a chest", "put in a chest", "take out of a chest", "sort a chest", "draw on chests"};
    return a < Ask::kCount ? k[size_t(a)] : "?";
}
const char* why_text(Why w) {
    static const char* k[size_t(Why::kCount)] = {"", "malformed", "no such player", "not there", "out of reach", "not yours",
        "full", "rain", "no fuel", "nothing to stand on", "no station", "too deep", "not ready", "refused", "too many waiting",
        "somebody is in it"};
    return w < Why::kCount ? k[size_t(w)] : "?";
}

const char* what_name(What w) {
    static const char* k[size_t(What::kCount)] = {"dug ground", "a piece", "a tree", "a log", "ore", "a plant", "a drop", "a creature", "a person", "a vessel"};
    return w < What::kCount ? k[size_t(w)] : "?";
}

bool operator==(const PersonState& a, const PersonState& b) {
    for (int k = 0; k < kWorn; ++k) if (a.wears[k] != b.wears[k]) return false;
    return a.name == b.name && a.there == b.there && a.hand == b.hand && a.lit == b.lit && a.on_arm == b.on_arm && a.bleeding == b.bleeding &&
           a.burning == b.burning && a.hidden == b.hidden;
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
template <class A> void real64(A& a, double& v, double lo, double hi) {
    uint64_t w = 0;
    std::memcpy(&w, &v, 8);
    a.raw(w, 8);
    if (A::kReads) std::memcpy(&v, &w, 8);
    if (!(v >= lo && v <= hi)) a.ok = false;
}
template <class A> void point(A& a, float p[3]) { for (int k = 0; k < 3; ++k) real(a, p[k], -kFarthest, kFarthest); }
// A yaw, as the y and w of its rotation.
template <class A> void turn_of(A& a, float t[2]) {
    for (int k = 0; k < 2; ++k) real(a, t[k], -1.01f, 1.01f);
    const float l2 = t[0] * t[0] + t[1] * t[1];
    if (!(l2 > 0.99f && l2 < 1.01f)) a.ok = false;
}
// A direction: a unit vector, or near enough to be made one.
template <class A> void way(A& a, float d[3]) {
    for (int k = 0; k < 3; ++k) real(a, d[k], -1.01f, 1.01f);
    const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (!(l2 > 0.9f && l2 < 1.1f)) a.ok = false;
}
// A rotation, near enough.
template <class A> void turned(A& a, float q[4]) {
    float l2 = 0.0f;
    for (int k = 0; k < 4; ++k) { real(a, q[k], -1.01f, 1.01f); l2 += q[k] * q[k]; }
    if (!(l2 > 0.9f && l2 < 1.1f)) a.ok = false;
}
// A number of steps from `lo`, in so many bytes: what is read is what was written, and
// written again the same.
template <class A> void steps(A& a, float& v, float lo, float step, int bytes) {
    const double top = double((1ull << (8 * bytes)) - 1), n = std::floor((double(v) - double(lo)) / double(step) + 0.5);
    if (!A::kReads && !(n >= 0.0 && n <= top)) { a.ok = false; return; }      // nor no number at all
    uint64_t w = A::kReads ? 0 : uint64_t(n);
    a.raw(w, bytes);
    if (A::kReads) v = float(double(lo) + double(w) * double(step));
}
// A number that is mostly small, seven bits at a time.
template <class A> void small(A& a, uint64_t& v) {
    uint64_t left = v, got = 0;
    for (int k = 0; k < 10; ++k) {
        uint64_t b = (left & 127) | (left > 127 ? 128 : 0);
        a.raw(b, 1);
        if (!a.ok) return;
        if (k && b == 0) { a.ok = false; return; }                            // said longer than it is
        if (k == 9 && b > 1) { a.ok = false; return; }
        got |= (b & 127) << (7 * k);
        left >>= 7;
        if (b < 128) { if (A::kReads) v = got; return; }
    }
    a.ok = false;
}
// How many follow. False, and nothing to be made of them, if that is out of its range.
template <class A, class V> bool many(A& a, V& v, size_t least, size_t most, int bytes = 1) {
    uint64_t n = v.size();
    whole(a, n, least, most, bytes);
    if (!a.ok) return false;
    if (A::kReads) v.resize(size_t(n));
    return true;
}
template <class A> void stacks(A& a, std::vector<Stack>& s, size_t least) {
    if (!many(a, s, least, kMaxStacks)) return;
    for (Stack& k : s) {
        num(a, k.item, 0, 65535);
        num(a, k.count, 1, 65535);
        real(a, k.wear, 0.0f, 1.0f);
    }
}

const float kMostDamage = 100000.0f;
const double kLongest = 1.0e12;           // of any clock, seconds: thirty thousand years

// Somebody's name: nothing in it that cannot be printed.
template <class A> void named(A& a, std::string& s, size_t most = kMaxName) {
    if (!many(a, s, 0, most)) return;
    for (char& c : s) {
        uint8_t u = uint8_t(c);
        byte(a, u, 255);
        if (u < 0x20 || u == 0x7F) a.ok = false;
        if (A::kReads) c = char(u);
    }
}
template <class A> void fields(A& a, PersonState& p) {
    named(a, p.name);
    if (!a.ok) return;
    uint8_t f = uint8_t((p.there ? 1 : 0) | (p.lit ? 2 : 0) | (p.on_arm ? 4 : 0) | (p.bleeding ? 8 : 0) | (p.burning ? 16 : 0) | (p.hidden ? 32 : 0));
    byte(a, f, 63);
    if (A::kReads) { p.there = (f & 1) != 0; p.lit = (f & 2) != 0; p.on_arm = (f & 4) != 0; p.bleeding = (f & 8) != 0; p.burning = (f & 16) != 0; p.hidden = (f & 32) != 0; }
    for (int& w : p.wears) num(a, w, -1, 65534);
    num(a, p.hand, -1, 65534);
}

template <class A> void note(A& a, Tale& t) {
    named(a, t.name, kMaxKey);
    if (!a.ok) return;
    if (t.name.empty()) a.ok = false;
    byte(a, t.is, Tale::kKinds - 1);
    if (!a.ok) return;
    if (t.is == Tale::Number) real64(a, t.num, -1.0e300, 1.0e300);
    else if (t.is == Tale::Text) named(a, t.text, kMaxSaid);
    else if (t.is == Tale::Yes) { bool b = t.num != 0.0; flag(a, b); if (A::kReads) t.num = b ? 1.0 : 0.0; }
}
template <class A> void fields(A& a, Tale& t) {
    pick(a, t.deed);
    if (!a.ok) return;
    switch (t.deed) {
    case Deed::Give: case Deed::Take: num(a, t.item, 0, 65535); num(a, t.count, 1, 65535); break;
    case Deed::Note: note(a, t); break;
    case Deed::Mark:
        named(a, t.text, kMaxSaid);
        if (!a.ok) return;
        named(a, t.name, kMaxName);
        if (!a.ok) return;
        point(a, t.at); u32(a, t.site); flag(a, t.own);
        break;
    case Deed::Journal: named(a, t.text, kMaxSaid); break;
    case Deed::Found: u32(a, t.site, 1); break;
    case Deed::Talk:
        named(a, t.name, kMaxName);
        if (!a.ok) return;
        u32(a, t.creature); point(a, t.at);
        break;
    case Deed::Visit: named(a, t.name, kMaxName); break;
    case Deed::kCount: a.ok = false; break;
    }
}
template <class A> void fields(A& a, Known& k) {
    u64(a, k.who);
    u32(a, k.upto);
    flag(a, k.last);
    if (!many(a, k.held, 0, kKnownItems)) return;
    for (int& i : k.held) num(a, i, 0, 65535);
    if (!a.ok || !many(a, k.sites, 0, kKnownSites)) return;
    for (auto& s : k.sites) { u32(a, s.first, 1); byte(a, s.second, 7); }
    if (!a.ok || !many(a, k.notes, 0, kKnownNotes)) return;
    for (Tale& t : k.notes) { if (A::kReads) t.deed = Deed::Note; if (t.deed != Deed::Note) a.ok = false; note(a, t); if (!a.ok) return; }
}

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
    case Ask::Place:
        num(a, q.type, 0, 65535); point(a, q.point); turn_of(a, q.turn); stacks(a, q.stacks, 0);
        break;
    case Ask::Helm:
        u64(a, q.target, 1); num(a, q.count, 0, 1);
        if (!a.ok || q.count == 1) break;
        point(a, q.point); turn_of(a, q.turn);
        for (float& v : q.vel) real(a, v, -30.0f, 30.0f);
        num(a, q.tier, -1, 4);
        break;
    case Ask::Hold:
        u64(a, q.target, 1); num(a, q.count, 0, 1);
        if (!a.ok || q.count == 1) break;
        point(a, q.point); turned(a, q.rot);
        for (float& v : q.vel) real(a, v, -100.0f, 100.0f);
        for (float& v : q.spin) real(a, v, -100.0f, 100.0f);
        break;
    case Ask::Lean:
        u64(a, q.target, 1); point(a, q.point);
        for (float& v : q.vel) real(a, v, -kMostPush, kMostPush);
        break;
    case Ask::Shove:
        u64(a, q.target, 1); way(a, q.dir); real(a, q.damage, 0.0f, kMostDamage);
        break;
    case Ask::Ram:
        u64(a, q.target, 1); point(a, q.point); real(a, q.damage, 0.0f, 100.0f);
        break;
    case Ask::TakeDown: case Ask::CookTake: case Ask::Haul:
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
    case Ask::Look:
        fields(a, q.person); real64(a, q.when, 0.0, kLongest);
        break;
    case Ask::Wake: case Ask::Sleep:
        u64(a, q.target); point(a, q.point);
        break;
    case Ask::Ping:
        point(a, q.point);
        break;
    case Ask::Grave:
        stacks(a, q.stacks, 0); point(a, q.point);
        break;
    case Ask::Throw:
        num(a, q.item, 0, 65535); num(a, q.count, 0, 1); real(a, q.wear, 0.0f, 1.0f); point(a, q.point);
        for (float& v : q.vel) real(a, v, -200.0f, 200.0f);
        for (float& s : q.spin) real(a, s, -200.0f, 200.0f);
        turned(a, q.rot);
        break;
    case Ask::Judge:
        u64(a, q.target, 1); u64(a, q.serial, 1); byte(a, q.by, 3); num(a, q.item, -1, 65534);
        break;
    case Ask::Know: fields(a, q.known); break;
    case Ask::Talk:
        u64(a, q.target, 1); u64(a, q.serial, 1); stacks(a, q.stacks, 0);
        break;
    case Ask::Heard:
        named(a, q.name);
        if (!a.ok) break;
        u64(a, q.target); num(a, q.count, 0, 1); stacks(a, q.stacks, 0);
        break;
    case Ask::Visited: named(a, q.name); break;
    case Ask::Site:
        u64(a, q.target, 1); num(a, q.item, -1, 65534); stacks(a, q.stacks, 0);
        break;
    case Ask::Got:
        num(a, q.item, 0, 65535); num(a, q.count, 1, 65535);
        break;
    case Ask::Toss:
        stacks(a, q.stacks, 1); point(a, q.point);
        for (float& v : q.vel) real(a, v, -20.0f, 20.0f);
        break;
    case Ask::Chest: u64(a, q.target, 1); num(a, q.count, 0, 1); break;
    case Ask::StorePut: case Ask::StoreTake:
        u64(a, q.target, 1); stacks(a, q.stacks, 1); num(a, q.slot, q.ask == Ask::StorePut ? -1 : 0, int(kMaxStore) - 1);
        break;
    case Ask::StoreMove:
        u64(a, q.target, 1); num(a, q.slot, 0, int(kMaxStore) - 1); num(a, q.into, 0, int(kMaxStore) - 1); num(a, q.count, 0, 65535);
        break;
    case Ask::Draw: stacks(a, q.stacks, 1); break;
    case Ask::kCount: a.ok = false; break;
    }
}

template <class A> void fields(A& a, Answer& r) {
    pick(a, r.ask);
    u32(a, r.id, 1);
    u32(a, r.after);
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
    case Ask::Place: case Ask::PickUp: case Ask::Throw: case Ask::Grave: case Ask::Toss: u64(a, r.target); break;
    case Ask::Take: flag(a, r.held); flag(a, r.again); byte(a, r.by, 3); stacks(a, r.gives, 0); break;
    case Ask::TakeDown: case Ask::PickPlant: case Ask::TakeRound: case Ask::TakeGrave: case Ask::CookTake: case Ask::Haul:
    case Ask::StorePut: case Ask::StoreTake: stacks(a, r.gives, 0); break;
    case Ask::Ram: real(a, r.left, 0.0f, most); real(a, r.whole, 0.0f, most); break;
    case Ask::Fire: num(a, r.result, 0, 2); break;
    case Ask::CookPut: flag(a, r.lit); break;
    case Ask::SetDown: case Ask::Look: case Ask::Wake: case Ask::Judge: case Ask::Sleep: case Ask::Ping: case Ask::Helm: case Ask::Shove: case Ask::Hold: case Ask::Lean: break;
    case Ask::Know: case Ask::Talk: case Ask::Heard: case Ask::Visited: case Ask::Site: case Ask::Got: case Ask::Chest: case Ask::StoreMove: case Ask::Draw: break;
    case Ask::kCount: a.ok = false; break;
    }
}

const float kSized = 1000.0f;

// A thing's number. Those of 32 bits go as 32.
template <class A> void key(A& a, What w, uint64_t& k) {
    if (w == What::Brick || w == What::Log || w == What::Ore) { u64(a, k); return; }
    whole(a, k, 0, 0xFFFFFFFFull, 4);
}

template <class A> void fields(A& a, ClockState& c) {
    real64(a, c.game_s, 0.0, kLongest);
    real64(a, c.play_s, 0.0, kLongest);
    real(a, c.rate, 0.0f, 1.0e6f);
    real64(a, c.start, -kLongest, kLongest);
    real(a, c.storm, -1.0f, 1.0f);
    real(a, c.wind, -1.0f, 100.0f);
    real(a, c.heading, -1.0f, 10.0f);
    real(a, c.swell, -1.0f, 100.0f);
    real(a, c.rain, -1.0f, 1.0f);
}
template <class A> void fields(A& a, DigState& d) {
    point(a, d.at);
    real(a, d.radius, 0.05f, 200.0f);
    flag(a, d.fill);
    byte(a, d.material, 255);
}
template <class A> void fields(A& a, BrickPart& b) {
    flag(a, b.first);
    flag(a, b.last);
    num(a, b.word, 0, kBrickMaskWords - 1);
    if (!a.ok || !many(a, b.mask, 1, size_t(kBrickMaskWords - b.word))) return;
    // Which of the words hold any, then those.
    size_t held = 0;
    for (size_t i = 0; i < b.mask.size(); i += 8) {
        uint8_t some = 0;
        for (size_t k = i; k < i + 8 && k < b.mask.size(); ++k) if (b.mask[k]) some = uint8_t(some | (1u << (k - i)));
        byte(a, some, 255);
        for (size_t k = i; k < i + 8; ++k) {
            const bool on = (some >> (k - i)) & 1;
            if (k >= b.mask.size()) { if (on) a.ok = false; continue; }
            if (on) u32(a, b.mask[k], 1);
            for (uint32_t m = b.mask[k]; m; m &= m - 1) ++held;
        }
    }
    if (!a.ok) return;
    // As many as the mask says, said once.
    if (A::kReads) b.density.resize(held);
    if (b.density.size() != held || held * 4 > kMaxMessage) { a.ok = false; return; }
    for (float& d : b.density) real(a, d, -1.0e6f, 1.0e6f);
    bool alike = b.material.size() <= 1;
    flag(a, alike);
    if (A::kReads) b.material.resize(alike ? (held ? 1 : 0) : held);
    if (b.material.size() != (alike ? (held ? 1u : 0u) : held)) { a.ok = false; return; }
    for (uint8_t& m : b.material) byte(a, m, 255);
}
template <class A> void fields(A& a, PieceState& p) {
    num(a, p.type, 0, 65535);
    point(a, p.pos);
    for (float& t : p.turn) real(a, t, -1.01f, 1.01f);
    const float l2 = p.turn[0] * p.turn[0] + p.turn[1] * p.turn[1];
    if (!(l2 > 0.9f && l2 < 1.1f)) a.ok = false;
    real(a, p.health, -1.0e9f, 1.0e9f);
    real64(a, p.placed_s, 0.0, kLongest);
    flag(a, p.grounded);
    flag(a, p.world);
    flag(a, p.out);
    // Most of what is built never burns and never cooks, and says so in a byte each.
    bool burns = p.burns_until != 0.0 || p.doused || p.doused_at != 0.0;
    flag(a, burns);
    if (burns) {
        real64(a, p.burns_until, -kLongest, kLongest);
        flag(a, p.doused);
        real64(a, p.doused_at, 0.0, kLongest);
    }
    bool cooks = false;
    for (int k = 0; k < 4; ++k) cooks = cooks || p.rule[k] >= 0;
    flag(a, cooks);
    if (cooks) {
        real64(a, p.cooked_at, 0.0, kLongest);
        for (int k = 0; k < 4; ++k) { num(a, p.rule[k], -1, 100); real(a, p.cooked[k], 0.0f, 1.0e9f); }
    }
    num(a, p.used, 0, kMaxPlayer);
    if (!a.ok || !many(a, p.store, 0, kMaxStore)) return;
    for (Stack& s : p.store) {
        num(a, s.item, -1, 65535);
        if (!a.ok) return;
        if (s.item >= 0) { num(a, s.count, 1, 65535); real(a, s.wear, 0.0f, 1.0f); }
    }
}
template <class A> void fields(A& a, TreeState& t) {
    real(a, t.damage, 0.0f, 1.0e9f);
    flag(a, t.felled);
    flag(a, t.stump);
    if (!a.ok || !t.stump) return;
    num(a, t.model, 0, 65535);
    real(a, t.scale, 0.0f, kSized);
    point(a, t.base);
    turned(a, t.rot);
}
template <class A> void fields(A& a, LogState& l) {
    u32(a, l.tree);
    num(a, l.model, 0, 65535);
    num(a, l.stage, 0, 2);
    flag(a, l.crowned);
    flag(a, l.moving);
    num(a, l.held, 0, kMaxPlayer);
    real(a, l.scale, 0.0f, kSized);
    real(a, l.lo, -kSized, kSized);
    real(a, l.hi, -kSized, kSized);
    real(a, l.health, -1.0e9f, 1.0e9f);
    point(a, l.pos);
    turned(a, l.rot);
}
template <class A> void fields(A& a, DropState& d) {
    num(a, d.item, -1, 65535);
    num(a, d.count, 0, 1 << 30);
    num(a, d.shape, 0, 11);
    point(a, d.pos);
    turned(a, d.rot);
    real64(a, d.spawn_s, -kLongest, kLongest);
    real(a, d.wear, 0.0f, 1.0f);
    flag(a, d.flying);
    flag(a, d.lit);
    flag(a, d.stuck);
    flag(a, d.tossed);
    num(a, d.thrower, 0, kMaxPlayer);
    flag(a, d.pulled);
    if (a.ok && d.pulled) { num(a, d.puller, 0, kMaxPlayer); byte(a, d.by, 3); }
    if (!a.ok || d.item >= 0) return;
    named(a, d.owner);
    if (!a.ok) return;
    stacks(a, d.contents, 0);
}

template <class A> void fields(A& a, CreatureState& c) {
    u32(a, c.id, 1);
    num(a, c.kind, 0, 255);
    num(a, c.stars, 0, 15);
    real(a, c.health, 0.0f, 1.0e9f);
    num(a, c.anim, 0, 3);
    flag(a, c.bleeding);
    flag(a, c.burning);
    flag(a, c.moving);
    point(a, c.pos);
    real(a, c.yaw, -1.0e4f, 1.0e4f);
}

template <class A> void fields(A& a, VesselState& v) {
    num(a, v.type, 0, 65535);
    real(a, v.health, 0.0f, 1.0e9f);
    num(a, v.helm, 0, kMaxPlayer);
    num(a, v.ladder, -1, 4);
    flag(a, v.moving);
    flag(a, v.sinking);
    flag(a, v.launching);
    if (a.ok && v.sinking) real(a, v.sink_s, 0.0f, 1.0e6f);
    for (float& x : v.at) real(a, x, -kFarthest, kFarthest);
    real(a, v.yaw, -1.0e4f, 1.0e4f);
}

const float kPlaceStep = 1.0f / 256.0f, kTurnStep = 6.2831853f / 65536.0f;
const float kAgoLeast = -3.2f, kLandsLeast = -30.0f, kActLeast = -2.0f;

// About seventeen bytes a creature, twenty-two a log, sixteen a vessel; a person sixteen, five
// more while they are at something, and one while they are on a vessel.
template <class A> void fields(A& a, Place& p) {
    // What it is of, its pace, its cuts: a byte. Whether it is still is with its flags, below.
    uint8_t head = uint8_t(uint32_t(p.of) | uint32_t(p.pace) << 3 | uint32_t(p.cuts) << 5);
    if (p.pace < 0 || p.pace > 3 || p.cuts < 0 || p.cuts >= kCuts || p.of >= Place::Of::kCount) { a.ok = false; return; }
    byte(a, head, 255);
    if ((head & 7) >= uint8_t(Place::Of::kCount)) { a.ok = false; return; }
    if (A::kReads) { p.of = Place::Of(head & 7); p.pace = (head >> 3) & 3; p.cuts = head >> 5; }
    small(a, p.key);
    if (p.of == Place::Of::Person && (p.key < 1 || p.key > uint64_t(kMaxPlayer))) a.ok = false;
    steps(a, p.ago, kAgoLeast, 1.0e-4f, 2);
    for (float& x : p.pos) { steps(a, x, -32768.0f, kPlaceStep, 3); if (!(std::fabs(x) <= kFarthest)) a.ok = false; }
    if (!a.ok) return;
    if (p.of == Place::Of::Log || p.of == Place::Of::Drop) {
        float l2 = 0.0f;
        for (float& q : p.rot) { steps(a, q, -1.0f, 1.0f / 32767.0f, 2); l2 += q * q; }
        if (!(l2 > 0.9f && l2 < 1.1f)) a.ok = false;
        flag(a, p.still);
        return;
    }
    steps(a, p.yaw, 0.0f, kTurnStep, 2);
    steps(a, p.speed, 0.0f, 0.1f, 1);
    if (p.of == Place::Of::Vessel) {
        if (!A::kReads && (p.with < -1 || p.with > 4)) { a.ok = false; return; }
        uint8_t v = uint8_t((p.still ? 1 : 0) | uint32_t(p.with + 1) << 1);
        byte(a, v, 11);
        if (A::kReads) { p.still = (v & 1) != 0; p.with = int(v >> 1) - 1; }
        return;
    }
    const bool person = p.of == Place::Of::Person;
    bool staggers = p.stagger > 0.0f;
    uint8_t f = uint8_t((p.grounded ? 1 : 0) | (p.swimming ? 2 : 0) | (staggers ? 4 : 0) | (p.fore ? 8 : 0));
    bool acts = person && p.act != Act::None;
    bool on = person && p.on != 0;
    if (person) f = uint8_t(f | (p.crouched ? 16 : 0) | (acts ? 32 : 0) | (on ? 64 : 0));
    else f = uint8_t(f | (p.blow ? 16 : 0) | (uint32_t(p.anim) & 3) << 5);
    f = uint8_t(f | (p.still ? 128 : 0));
    byte(a, f, 255);
    if (A::kReads) {
        p.grounded = (f & 1) != 0;
        p.swimming = (f & 2) != 0;
        staggers = (f & 4) != 0;
        p.fore = (f & 8) != 0;
        p.still = (f & 128) != 0;
        if (person) { p.crouched = (f & 16) != 0; acts = (f & 32) != 0; on = (f & 64) != 0; }
        else { p.blow = (f & 16) != 0; p.anim = (f >> 5) & 3; }
    }
    if (staggers) steps(a, p.stagger, 0.02f, 0.02f, 1);
    if (person) {
        if (on) {
            uint64_t v = p.on;
            small(a, v);
            if (v < 1 || v > 0xFFFFFFFFull) a.ok = false;
            if (A::kReads) p.on = uint32_t(v);
        }
        steps(a, p.pitch, -1.6f, 0.0125f, 1);
        if (!acts) return;
        pick(a, p.act);
        if (p.act == Act::None) a.ok = false;             // said to be, and is not
        steps(a, p.act_t, kActLeast, 1.0e-3f, 2);
        num(a, p.with, -1, 65534);
        return;
    }
    if (p.blow) { steps(a, p.lands, kLandsLeast, 1.0e-3f, 2); num(a, p.at, 0, kMaxPlayer); }
}

template <class A> void fields(A& a, Event& e) {
    pick(a, e.tell);
    if (!a.ok) return;
    if (e.tell == Tell::Thing || e.tell == Tell::Gone || e.tell == Tell::Marks) {
        pick(a, e.what);
        if (!a.ok) return;
        key(a, e.what, e.key);
        if (e.tell != Tell::Marks && moves(e.what)) { real64(a, e.when, 0.0, kLongest); byte(a, e.cuts, kCuts - 1); }
    }
    switch (e.tell) {
    case Tell::Arrived:
        u32(a, e.drop, 1);
        num(a, e.item, 0, 65535);
        num(a, e.count, 1, 65535);
        byte(a, e.by, 3);
        break;
    case Tell::Clock: fields(a, e.clock); break;
    case Tell::Dig: fields(a, e.dig); break;
    case Tell::Gone: if (e.what == What::Creature) flag(a, e.died); break;
    case Tell::Ready: flag(a, e.whole); break;
    case Tell::Burst: key(a, What::Creature, e.key); real64(a, e.when, 0.0, kLongest); break;
    case Tell::Said: named(a, e.text, kMaxSaid); break;
    case Tell::Save: u32(a, e.upto); break;
    case Tell::Night: num(a, e.abed, 0, kMaxPlayer); num(a, e.wanted, 0, kMaxPlayer); flag(a, e.passing); break;
    case Tell::Ping: num(a, e.player, 1, kMaxPlayer); point(a, e.at); break;
    case Tell::Story: u32(a, e.upto); flag(a, e.whole); fields(a, e.tale); break;
    case Tell::Strike: point(a, e.at); break;
    case Tell::Lean:
        key(a, What::Log, e.key); point(a, e.at);
        for (float& v : e.push) real(a, v, -kMostPush, kMostPush);
        break;
    case Tell::Marks:
        key(a, e.what, e.last);
        if (!a.ok || !many(a, e.marks, 0, kMaxMarks)) return;
        for (size_t i = 0; i < e.marks.size() && a.ok; ++i) {
            key(a, e.what, e.marks[i].first);
            u32(a, e.marks[i].second);
            // In order and in the stretch it speaks for.
            if (e.marks[i].first < e.key || e.marks[i].first > e.last || (i && e.marks[i].first <= e.marks[i - 1].first)) a.ok = false;
        }
        break;
    case Tell::Thing:
        switch (e.what) {
        case What::Brick: fields(a, e.brick); break;
        case What::Piece: fields(a, e.piece); break;
        case What::Tree: fields(a, e.tree); break;
        case What::Log: fields(a, e.log); break;
        case What::Ore: real(a, e.ore.taken, 0.0f, 1.0e9f); real(a, e.ore.left, 0.0f, 1.0f); break;
        case What::Plant: flag(a, e.plant.picked); real64(a, e.plant.when, 0.0, kLongest); num(a, e.plant.blows, 0, 255); break;
        case What::Drop: fields(a, e.lying); break;
        case What::Creature: fields(a, e.creature); break;
        case What::Person: fields(a, e.person); break;
        case What::Vessel: fields(a, e.vessel); break;
        case What::kCount: a.ok = false; break;
        }
        break;
    case Tell::kCount: a.ok = false; break;
    }
}

template <class A> void fields(A& a, Message& m) {
    pick(a, m.kind);
    if (!a.ok) return;
    switch (m.kind) {
    case Kind::Request: fields(a, m.request); break;
    case Kind::Answer:  fields(a, m.answer); break;
    case Kind::Events:
        u32(a, m.first, 1);
        if (!many(a, m.events, 1, kMaxEvents)) return;
        for (Event& e : m.events) { fields(a, e); if (!a.ok) return; }
        break;
    case Kind::Ack:
        u32(a, m.ack);
        if (!many(a, m.ahead, 0, kMaxAhead)) return;
        for (uint32_t& f : m.ahead) u32(a, f, 1);
        break;
    case Kind::Amiss:
        pick(a, m.what);
        if (!a.ok || !many(a, m.keys, 1, kMaxMarks)) return;
        for (uint64_t& k : m.keys) key(a, m.what, k);
        break;
    case Kind::Places:
        u32(a, m.places.tick, 1);
        real64(a, m.places.when, 0.0, kLongest);
        if (!many(a, m.places.all, 1, 255)) return;
        for (Place& p : m.places.all) { fields(a, p); if (!a.ok) return; }
        break;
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

size_t event_bytes(const Event& e, std::vector<uint8_t>* out) {
    std::vector<uint8_t> mine;
    std::vector<uint8_t>& to = out ? *out : mine;
    const size_t had = to.size();
    Writer a(to);
    Event copy = e;
    fields(a, copy);
    if (a.ok && to.size() - had + kEventsHead <= kMaxMessage) return to.size() - had;
    to.resize(had);
    return 0;
}

size_t place_bytes(const Place& p) {
    std::vector<uint8_t> b;
    Writer a(b);
    Place copy = p;
    fields(a, copy);
    return a.ok ? b.size() : 0;
}

void as_sent(Place& p) {
    const float turn = 6.2831853f;
    p.yaw -= turn * std::floor(p.yaw / turn);
    if (!(p.yaw < turn - 0.5f * kTurnStep)) p.yaw = 0.0f;
    p.speed = (std::max)(0.0f, (std::min)(25.5f, p.speed));
    p.stagger = p.stagger > 0.0f ? (std::max)(0.02f, (std::min)(5.1f, p.stagger)) : 0.0f;
    p.pitch = (std::max)(-1.6f, (std::min)(1.58f, p.pitch));
    p.lands = (std::max)(kLandsLeast, (std::min)(30.0f, p.lands));
    p.act_t = (std::max)(kActLeast, (std::min)(kActMost, p.act_t));
    p.ago = (std::max)(-3.2f, (std::min)(3.3f, p.ago));
    std::vector<uint8_t> b;
    Writer w(b);
    fields(w, p);
    if (!w.ok) return;                                    // it will be refused where it is sent
    Reader r(b.data(), b.size());
    Place q;
    fields(r, q);
    if (r.done()) p = q;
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

#include "engine/server/party.h"

#include "engine/server/sha256.h"
#include "engine/server/things.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

namespace engine {
namespace server {

namespace {

const uint8_t kSaid = 0, kGame = 1;       // the first byte of everything on the line: which of the two it is
const char kMark[4] = {'B', 'I', 'O', '2'};
const size_t kMostTables = 64, kMostPath = 80, kMostWhy = 300;
const float kSilence = 8.0f;              // seconds somebody may take to say who they are
const float kBuilding = 180.0f;           // ... and to build the world
const size_t kMostTries = 4096;           // addresses remembered for their wrong passwords
const int kPatience = 200;                // messages that are none, from one line

struct Out {
    std::vector<uint8_t>& b;
    void num(uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) b.push_back(uint8_t(v >> (8 * i))); }
    void text(const std::string& s, size_t most, int bytes) {
        const size_t n = (std::min)(s.size(), most);
        num(n, bytes);
        b.insert(b.end(), s.begin(), s.begin() + std::ptrdiff_t(n));
    }
};
struct In {
    const uint8_t* p;
    size_t left;
    bool ok = true;
    uint64_t num(int bytes) {
        if (!ok || left < size_t(bytes)) { ok = false; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint64_t(p[i]) << (8 * i);
        p += bytes;
        left -= size_t(bytes);
        return v;
    }
    // Nothing in it that cannot be printed.
    std::string text(size_t most, int bytes) {
        const size_t n = size_t(num(bytes));
        if (!ok || n > most || n > left) { ok = false; return std::string(); }
        std::string s(reinterpret_cast<const char*>(p), n);
        for (char c : s) if (uint8_t(c) < 0x20 || uint8_t(c) == 0x7F) ok = false;
        p += n;
        left -= n;
        return ok ? s : std::string();
    }
};

}  // namespace

uint64_t file_mark(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    uint64_t h = 0xCBF29CE484222325ull;
    uint8_t b[4096];
    for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;)
        for (size_t i = 0; i < n; ++i) if (b[i] != '\r') h = (h ^ b[i]) * 0x100000001B3ull;
    std::fclose(f);
    return h ? h : 1;
}

Terms terms_here(uint32_t generator, const std::string& world_spec) {
    Terms t;
    t.generator = generator;
    // What a message names by its place in a table, and what the world is made from.
    for (const char* p : {"game/data/items.json", "game/data/pieces.json", "game/data/recipes.json", "game/data/creatures.json", "worldgen/data/archetypes.json",
                          "game/data/dialogue.json", "game/data/guide.json", "game/data/sites.json"})
        t.tables.push_back(std::make_pair(std::string(p), file_mark(p)));
    uint64_t h = 0xCBF29CE484222325ull;
    for (char c : world_spec) h = (h ^ uint8_t(c)) * 0x100000001B3ull;
    t.tables.push_back(std::make_pair(std::string("BIOMES_L0"), h));
    return t;
}

std::string unlike(const Terms& ours, const Terms& theirs) {
    auto two = [](const char* what, uint32_t a, uint32_t b) {
        return std::string(what) + " " + std::to_string(a) + ", yours " + std::to_string(b) + ")";
    };
    if (ours.protocol != theirs.protocol) return two("the host has another version of the game (protocol", ours.protocol, theirs.protocol);
    if (ours.generator != theirs.generator) return two("the host has another version of the game (world generator", ours.generator, theirs.generator);
    for (const auto& o : ours.tables) {
        const auto t = std::find_if(theirs.tables.begin(), theirs.tables.end(), [&](const std::pair<std::string, uint64_t>& a) { return a.first == o.first; });
        if (t == theirs.tables.end()) return "your game files differ from the host's: you have no " + o.first;
        if (t->second != o.second) return "your game files differ from the host's: " + o.first;
    }
    if (theirs.tables.size() != ours.tables.size()) return "your game files differ from the host's";
    return std::string();
}

void write(const Word& w, std::vector<uint8_t>& out) {
    out.clear();
    Out o{out};
    o.num(kSaid, 1);
    out.insert(out.end(), kMark, kMark + 4);
    o.num(uint64_t(w.is), 1);
    switch (w.is) {
    case Word::Is::Hello:
        o.num(w.hello.terms.protocol, 4);
        o.num(w.hello.terms.generator, 4);
        o.num((std::min)(w.hello.terms.tables.size(), kMostTables), 1);
        for (size_t i = 0; i < w.hello.terms.tables.size() && i < kMostTables; ++i) {
            o.text(w.hello.terms.tables[i].first, kMostPath, 1);
            o.num(w.hello.terms.tables[i].second, 8);
        }
        o.text(w.hello.name, kMaxName, 1);
        break;
    case Word::Is::Welcome:
        o.num(uint64_t(w.welcome.player), 1);
        o.num(w.welcome.seed, 8);
        o.num(w.welcome.run, 8);
        o.num(w.welcome.book, 8);
        o.num(w.welcome.field, 4);
        o.text(w.welcome.world, kMaxName, 1);
        o.text(w.welcome.host, kMaxName, 1);
        break;
    case Word::Is::No: o.text(w.no, kMostWhy, 2); break;
    case Word::Is::Begin:
        for (float v : w.begin.at) { uint32_t b; std::memcpy(&b, &v, 4); o.num(b, 4); }
        break;
    case Word::Is::Locked: case Word::Is::Key: out.insert(out.end(), w.lock.begin(), w.lock.end()); break;
    case Word::Is::kCount: break;
    }
}

std::array<uint8_t, 32> key_for(const std::string& password, const std::array<uint8_t, 32>& lock) {
    return hmac_sha256(password, std::vector<uint8_t>(lock.begin(), lock.end()));
}

bool read(const uint8_t* bytes, size_t n, Word& w) {
    In in{bytes, n};
    if (in.num(1) != kSaid || !in.ok || in.left < 4 || std::memcmp(in.p, kMark, 4) != 0) return false;
    in.p += 4;
    in.left -= 4;
    const uint64_t is = in.num(1);
    if (!in.ok || is < 1 || is >= uint64_t(Word::Is::kCount)) return false;
    w = Word();
    w.is = Word::Is(is);
    switch (w.is) {
    case Word::Is::Hello: {
        w.hello.terms.protocol = uint32_t(in.num(4));
        w.hello.terms.generator = uint32_t(in.num(4));
        const size_t k = size_t(in.num(1));
        if (k > kMostTables) return false;
        for (size_t i = 0; i < k && in.ok; ++i) {
            const std::string p = in.text(kMostPath, 1);
            w.hello.terms.tables.push_back(std::make_pair(p, in.num(8)));
        }
        w.hello.name = in.text(kMaxName, 1);
        break;
    }
    case Word::Is::Welcome:
        w.welcome.player = int(in.num(1));
        w.welcome.seed = in.num(8);
        w.welcome.run = in.num(8);
        w.welcome.book = in.num(8);
        w.welcome.field = uint32_t(in.num(4));
        w.welcome.world = in.text(kMaxName, 1);
        w.welcome.host = in.text(kMaxName, 1);
        if (w.welcome.player < 2) in.ok = false;
        break;
    case Word::Is::No: w.no = in.text(kMostWhy, 2); break;
    case Word::Is::Begin:
        for (float& v : w.begin.at) {
            const uint32_t b = uint32_t(in.num(4));
            std::memcpy(&v, &b, 4);
            if (!(v >= -kFarthest && v <= kFarthest)) in.ok = false;
        }
        break;
    case Word::Is::Locked: case Word::Is::Key:
        if (in.left < w.lock.size()) return false;
        std::copy(in.p, in.p + w.lock.size(), w.lock.begin());
        in.left -= w.lock.size();
        break;
    case Word::Is::kCount: return false;
    }
    return in.ok && in.left == 0;
}

// --- the host's end ----------------------------------------------------------------------

bool Party::open(const std::string& at, Link& link, const Terms& ours, const Welcome& world, std::string& err) {
    close();
    std::unique_ptr<Transport> t(new Transport);
    if (!t->listen(at, err)) return false;
    line_ = std::move(t);
    link_ = &link;
    ours_ = ours;
    world_ = world;
    line_->opened = [this](uint32_t peer) {
        Guest g;
        g.address = line_->address(peer);
        // Nobody holds more lines open than there could be people, and nobody all of them.
        size_t waiting = 0, his = 0;
        for (const auto& o : guests_) { waiting += o.second.in ? 0 : 1; his += !o.second.in && o.second.address == g.address ? 1 : 0; }
        std::string why = door.shut ? door.shut(g.address) : std::string();
        const auto t = tries_.find(g.address);
        if (why.empty() && t != tries_.end() && t->second.wrong >= door.wrong) why = "too many wrong passwords: wait " + std::to_string(int(t->second.for_s / 60.0f) + 1) + " minutes";
        if (why.empty() && (waiting >= size_t(door.guests + 24) || his >= size_t(door.waiting_each))) why = "too many are calling";
        guests_[peer] = g;
        if (!why.empty()) no(peer, why);
    };
    line_->came = [this](uint32_t peer, const uint8_t* b, size_t n) { hear(peer, b, n); };
    line_->closed = [this](uint32_t peer, const std::string&, bool said) {
        const auto it = guests_.find(peer);
        if (it == guests_.end()) return;
        const Guest g = it->second;
        guests_.erase(it);
        if (g.in && went) went(g.player, g.name, !said);
    };
    return true;
}

void Party::close() {
    if (!line_) return;
    // Out of here first: what is told of their going may ask who is left.
    std::map<uint32_t, Guest> all;
    all.swap(guests_);
    for (const auto& g : all) line_->hang_up(g.first, "The host has closed the world");
    for (const auto& g : all) if (g.second.in && went) went(g.second.player, g.second.name, false);
    line_.reset();
}

size_t Party::here() const {
    size_t n = 0;
    for (const auto& g : guests_) n += g.second.in ? 1 : 0;
    return n;
}

void Party::say(uint32_t peer, const Word& w) {
    std::vector<uint8_t> b;
    write(w, b);
    line_->send(peer, b.data(), b.size(), true);
}

void Party::no(uint32_t peer, const std::string& why) {
    Word w;
    w.is = Word::Is::No;
    w.no = why;
    if (turned_away) turned_away(line_->whose(peer), why);
    say(peer, w);
    line_->hang_up(peer, why);
    guests_.erase(peer);
}

void Party::hear(uint32_t peer, const uint8_t* bytes, size_t n) {
    const auto it = guests_.find(peer);
    if (it == guests_.end() || n < 1) return;
    Guest& g = it->second;
    if (bytes[0] == kGame) {
        const int player = g.player;
        if (g.player == 0) { hang_up(peer, "that was not to be said now"); return; }
        // What follows a BEGIN may overtake it.
        if (g.in && link_->came(player, bytes + 1, n - 1)) return;
        // What it said may have been the end of them.
        const auto still = guests_.find(peer);
        if (still != guests_.end() && (still->second.bad += 1.0f) > float(kPatience)) hang_up(peer, "what you send cannot be read");
        return;
    }
    Word w;
    if (!read(bytes, n, w)) { no(peer, "that is no game of ours"); return; }
    if (w.is == Word::Is::Hello && g.player == 0 && !g.asked) {
        const std::string why = unlike(ours_, w.hello.terms);
        if (!why.empty()) { no(peer, why); return; }
        g.name = sendable(w.hello.name.empty() ? std::string("somebody") : w.hello.name);
        if (door.password.empty()) { seat(peer, g); return; }
        std::random_device any;
        for (uint8_t& b : g.lock) b = uint8_t(any());
        g.asked = true;
        g.silent = 0.0f;
        Word a;
        a.is = Word::Is::Locked;
        a.lock = g.lock;
        say(peer, a);
    } else if (w.is == Word::Is::Key && g.asked && g.player == 0) {
        const std::array<uint8_t, 32> want = key_for(door.password, g.lock);
        uint8_t off = 0;
        for (size_t i = 0; i < want.size(); ++i) off = uint8_t(off | (want[i] ^ w.lock[i]));
        if (off != 0) {
            if (tries_.size() >= kMostTries && !tries_.count(g.address)) tries_.erase(tries_.begin());
            Tries& t = tries_[g.address];
            ++t.wrong;
            t.for_s = door.shut_s;
            no(peer, "that is not the password");
            return;
        }
        tries_.erase(g.address);
        seat(peer, g);
    } else if (w.is == Word::Is::Begin && g.player && !g.in) {
        g.in = true;
        Transport* line = line_.get();
        link_->forget(g.player);
        link_->wire(g.player, false,
                    [line, peer](const std::vector<uint8_t>& b) {
                        std::vector<uint8_t> m(1, kGame);
                        m.insert(m.end(), b.begin(), b.end());
                        line->send(peer, m.data(), m.size(), false);
                    },
                    [line, peer] { return line->quality(peer).ping_s; });
        if (came) came(g.player, g.name, w.begin.at);
    } else no(peer, "that was not to be said now");
}

// A place, if there is one, under a name nobody there has.
void Party::seat(uint32_t peer, Guest& g) {
    int free = 0;
    for (int id = 2; id < 2 + door.guests && !free; ++id) {
        bool taken = false;
        for (const auto& o : guests_) taken = taken || o.second.player == id;
        if (!taken) free = id;
    }
    if (!free) { no(peer, "the world is full"); return; }
    auto had = [&](const std::string& n) {
        for (const auto& o : guests_) if (o.first != peer && o.second.player && o.second.name == n) return true;
        return n == world_.host && !n.empty();
    };
    const std::string own = g.name;
    for (int i = 2; had(g.name) && i < 20; ++i) g.name = own.substr(0, kMaxName - 4) + " " + std::to_string(i);
    g.player = free;
    g.silent = 0.0f;
    Word a;
    a.is = Word::Is::Welcome;
    a.welcome = world_;
    a.welcome.player = free;
    say(peer, a);
}

void Party::hang_up(uint32_t peer, const std::string& why) {
    const auto it = guests_.find(peer);
    if (it == guests_.end()) return;
    const Guest was = it->second;
    line_->hang_up(peer, why);
    guests_.erase(it);
    if (was.in && went) went(was.player, was.name, false);
}

std::string Party::address(int player) const {
    for (const auto& g : guests_) if (g.second.player == player) return g.second.address;
    return std::string();
}
const std::string& Party::name(int player) const {
    static const std::string none;
    for (const auto& g : guests_) if (g.second.player == player) return g.second.name;
    return none;
}

void Party::update(float dt) {
    if (!line_) return;
    for (auto t = tries_.begin(); t != tries_.end();) if ((t->second.for_s -= dt) <= 0.0f) t = tries_.erase(t); else ++t;
    line_->poll();
    std::vector<uint32_t> quiet;
    for (auto& g : guests_) g.second.bad = (std::max)(0.0f, g.second.bad - 2.0f * dt);
    for (auto& g : guests_)
        if (!g.second.in && (g.second.silent += dt) > (g.second.player ? kBuilding : kSilence)) quiet.push_back(g.first);
    for (uint32_t p : quiet) no(p, "you said nothing for too long");
}

void Party::send_away(int player, const std::string& why) {
    for (const auto& g : guests_) if (player > 0 && g.second.player == player) { hang_up(g.first, why); return; }
}

Transport::Quality Party::quality(int player) const {
    for (const auto& g : guests_) if (g.second.player == player) return line_->quality(g.first);
    return Transport::Quality();
}

// --- the end of one who joins ---------------------------------------------------------------

bool Guest::call(const std::string& at, const Terms& ours, const std::string& name, std::string& err, const std::string& password) {
    password_ = password;
    std::unique_ptr<Transport> t(new Transport);
    line_ = std::move(t);
    line_->opened = [this, ours, name](uint32_t peer) {
        peer_ = peer;
        Word w;
        w.is = Word::Is::Hello;
        w.hello.terms = ours;
        w.hello.name = sendable(name);
        std::vector<uint8_t> b;
        write(w, b);
        line_->send(peer, b.data(), b.size(), true);
    };
    line_->came = [this](uint32_t, const uint8_t* b, size_t n) {
        if (is_ == Is::Over || n < 1) return;
        if (b[0] == kGame) {
            if (is_ == Is::In) link_->came(welcome_.player, b + 1, n - 1);
            return;
        }
        Word w;
        if (!read(b, n, w)) return;
        if (w.is == Word::Is::No) over(w.no);
        else if (w.is == Word::Is::Locked && is_ == Is::Calling) {
            const bool again = locked_;
            locked_ = true;
            if (password_.empty() || again) { over("this world wants a password"); return; }
            Word a;
            a.is = Word::Is::Key;
            a.lock = key_for(password_, w.lock);
            std::vector<uint8_t> out;
            write(a, out);
            line_->send(peer_, out.data(), out.size(), true);
        }
        else if (w.is == Word::Is::Welcome && is_ == Is::Calling) { welcome_ = w.welcome; is_ = Is::Welcome; }
    };
    line_->closed = [this](uint32_t, const std::string& why, bool said) {
        // Said by a stranger: only what can be shown of it.
        if (is_ == Is::Over) return;
        lost_ = !said;
        over(said ? sendable(why) : why);
    };
    if (!line_->call(at, err)) { line_.reset(); return false; }
    is_ = Is::Calling;
    return true;
}

void Guest::over(const std::string& why) {
    is_ = Is::Over;
    why_ = why;
}

void Guest::utter(const std::vector<uint8_t>& bytes) {
    std::vector<uint8_t> m(1, kGame);
    m.insert(m.end(), bytes.begin(), bytes.end());
    if (line_ && peer_) line_->send(peer_, m.data(), m.size(), false);
}
void Guest::begin(Link& link, const float at[3]) {
    if (is_ != Is::Welcome) return;
    link_ = &link;
    is_ = Is::In;
    link.wire(welcome_.player, true,
              [this](const std::vector<uint8_t>& b) {
                  std::vector<uint8_t> m(1, kGame);
                  m.insert(m.end(), b.begin(), b.end());
                  if (line_) line_->send(peer_, m.data(), m.size(), false);
              },
              [this] { return quality().ping_s; });
    Word w;
    w.is = Word::Is::Begin;
    for (int k = 0; k < 3; ++k) w.begin.at[k] = at[k];
    std::vector<uint8_t> b;
    write(w, b);
    line_->send(peer_, b.data(), b.size(), true);
}

void Guest::update(float) {
    if (line_ && is_ != Is::Over) line_->poll(4096);
}

void Guest::leave() {
    if (line_ && peer_) line_->hang_up(peer_, "left");
    if (is_ != Is::Over) over("you left");
    line_.reset();
}

}  // namespace server
}  // namespace engine

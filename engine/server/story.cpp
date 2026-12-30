#include "engine/server/story.h"

#include "engine/mobs/creature_table.h"
#include "engine/mobs/creatures.h"
#include "engine/player/items.h"
#include "engine/progress/dialogue.h"
#include "engine/progress/progression.h"
#include "engine/progress/site_meanings.h"
#include "engine/server/host.h"
#include "engine/server/things.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace engine {
namespace server {

namespace {

const size_t kMostNotes = 1000;            // of one person, of one world
const size_t kMostLots = 1024;             // owed to one: nobody plays that long without a save
const size_t kMostShelves = 4096;          // characters there is anything kept for

float flat(const float a[3], const float b[3]) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2])); }
bool of_the_moment(const Tale& t) { return t.deed == Deed::Talk || t.deed == Deed::Visit; }

void write_note(progress::WorldState& w, const Tale& t) {
    progress::WorldState::Value v;
    switch (t.is) {
    case Tale::Number: v.type = progress::WorldState::Value::Number; v.num = t.num; break;
    case Tale::Text: v.type = progress::WorldState::Value::String; v.str = t.text; break;
    case Tale::Yes: v.type = progress::WorldState::Value::Bool; v.b = t.num != 0.0; break;
    default: w.erase(t.name); return;
    }
    w.set(t.name, v);
}

std::map<int, int> counted(const std::vector<Stack>& all) {
    std::map<int, int> n;
    for (const Stack& s : all) n[s.item] += s.count;
    return n;
}

}  // namespace

void Story::come(int player) { people_[player] = Person(); }
void Story::gone(int player) {
    const auto p = people_.find(player);
    if (p == people_.end()) return;
    // Nothing is owed them: their own number says where to go on from (kept), so nothing is to be remembered.
    const auto s = shelves_.find(p->second.who);
    if (s != shelves_.end() && s->second.lots.empty()) shelves_.erase(s);
    people_.erase(p);
}

const progress::SiteInfo* Story::site(uint32_t id) const {
    if (world_.sites) for (const progress::SiteInfo& s : *world_.sites) if (s.id == id) return &s;
    return nullptr;
}

// --- what they say -----------------------------------------------------------------------

Why Story::serve(const Request& q, const float at[3]) {
    Person* p = person(q.player);
    if (!p || !world_.script || !world_.script->ready() || !world_.items) return Why::NotReady;
    if (q.ask == Ask::Know) return know(q.player, *p, q.known);
    if (!p->in) return Why::NotReady;
    Why why = Why::None;
    switch (q.ask) {
    case Ask::Talk: {
        const mobs::Mob* m = world_.creatures && q.target <= 0xFFFFFFFFull ? world_.creatures->find_live(uint32_t(q.target)) : nullptr;
        if (!m || m->serial != q.serial || m->kind < 0) return Why::NotThere;
        const mobs::CreatureKind& K = world_.kinds->kinds[size_t(m->kind)];
        if (!K.npc) return Why::Refused;
        if (flat(at, m->pos) > (world_.words ? world_.words->talk_m() : 3.0f) + kBehind) return Why::OutOfReach;
        p->carries = counted(q.stacks);
        const float where[3] = {m->pos[0], m->pos[1], m->pos[2]};
        world_.script->npc_talk(K.id, m->id, q.player, where);
        break;
    }
    case Ask::Heard: {
        if (!p->talk.open || p->talk.id != q.name || p->talk.creature != q.target) return Why::NotThere;
        const auto t = p->talk;
        p->talk.open = false;
        if (q.count == 0) break;                             // they walked off: nothing comes of it
        float where[3] = {t.at[0], t.at[1], t.at[2]};
        if (t.creature) {
            const mobs::Mob* m = world_.creatures ? world_.creatures->find_live(t.creature) : nullptr;
            if (!m) return Why::NotThere;
            for (int k = 0; k < 3; ++k) where[k] = m->pos[k];
        }
        if (flat(at, where) > (world_.words ? world_.words->leave_m() : 6.0f) + kBehind) return Why::OutOfReach;
        p->carries = counted(q.stacks);
        world_.script->dialogue_done(t.id, q.player, t.creature, where);
        break;
    }
    case Ask::Visited:
        if (p->visits.erase(q.name) == 0) return Why::NotThere;
        world_.script->guide_done(q.name, q.player);
        break;
    case Ask::Site: {
        const progress::SiteInfo* s = q.target <= 0xFFFFFFFFull ? site(uint32_t(q.target)) : nullptr;
        const progress::SiteMeaning* m = s && world_.meanings ? world_.meanings->of(s->kind) : nullptr;
        if (!m) return Why::NotThere;
        const float to[3] = {s->x, s->y, s->z};
        if (flat(at, to) > (m->reach_m > 0.0f ? m->reach_m : s->radius) + kBehind) return Why::OutOfReach;
        if (m->verb == progress::SiteVerb::Read && q.item < 0) { world_.script->tablet_read(*s, q.player); break; }
        if (m->verb != progress::SiteVerb::Offer || !world_.items->valid(q.item)) return Why::Refused;
        const std::string id = (*world_.items)[q.item].id;
        p->carries = counted(q.stacks);
        if (std::find(m->accepts.begin(), m->accepts.end(), id) == m->accepts.end() || p->carries[q.item] < 1) return Why::Refused;
        take(q.player, q.item, 1);
        world_.script->offering_placed(*s, id, q.player);
        break;
    }
    case Ask::Got:
        if (!world_.items->valid(q.item)) return Why::Refused;
        p->held.insert(q.item);
        world_.script->item_received((*world_.items)[q.item].id, q.count, q.player);
        break;
    default: why = Why::Malformed; break;
    }
    flush();
    return why;
}

Why Story::know(int player, Person& p, const Known& k) {
    for (int i : k.held) if (!world_.items->valid(i)) return Why::Refused;
    for (const auto& s : k.sites) if (!site(s.first)) return Why::Refused;
    for (const Tale& t : k.notes) if (!progress::WorldState::valid_key(t.name)) return Why::Refused;
    if (p.in) {
        // What they have done to their own map since. The rest is the script's to change.
        for (const auto& s : k.sites) {
            uint8_t& was = p.sites[s.first];
            was = uint8_t((was & Known::kFound) | (s.second & (Known::kMarked | Known::kSeen)));
        }
        if (k.upto) kept(p.who, k.upto);
        return Why::None;
    }
    if (p.notes.size() + k.notes.size() > kMostNotes) return Why::Refused;
    p.held.insert(k.held.begin(), k.held.end());
    for (const auto& s : k.sites) p.sites[s.first] = s.second;
    for (const Tale& t : k.notes) write_note(p.notes, t);
    if (!k.last) return Why::None;
    // The same character twice over is a copy of a file: the book can only be one's.
    p.who = k.who;
    p.upto = k.upto;
    for (const auto& o : people_) if (o.first != player && o.second.in && o.second.who == p.who) p.who = 0;
    begin(player, p);
    return Why::None;
}

// They are in it. What they were told of and have not got, first; then whatever a session begins with.
void Story::begin(int player, Person& p) {
    p.in = true;
    if (p.who) {
        kept(p.who, p.upto);
        for (const Lot& l : shelves_[p.who].lots) {
            for (const Tale& t : l.tales) absorb(p, t);
            send(player, l.number, l.tales);
        }
    }
    world_.script->session_start(player);
    flush();
}

void Story::kept(uint64_t who, uint32_t upto) {
    if (!who) return;
    // A character's number costs nothing to make up.
    if (shelves_.size() >= kMostShelves && !shelves_.count(who))
        for (auto it = shelves_.begin(); it != shelves_.end(); ++it) {
            const uint64_t whose = it->first;
            if (std::any_of(people_.begin(), people_.end(), [whose](const std::pair<const int, Person>& q) { return q.second.who == whose; })) continue;
            shelves_.erase(it);
            break;
        }
    Shelf& s = shelves_[who];
    while (!s.lots.empty() && s.lots.front().number <= upto) s.lots.pop_front();
    // This world has gone back to a save, and they have not: no number is given twice.
    s.next = (std::max)(s.next, upto + 1);
}

// --- what is done to them ---------------------------------------------------------------

void Story::absorb(Person& p, const Tale& t) {
    switch (t.deed) {
    case Deed::Give: p.held.insert(t.item); p.carries[t.item] += t.count; break;
    case Deed::Take: p.carries[t.item] = (std::max)(0, p.carries[t.item] - t.count); break;
    case Deed::Note: write_note(p.notes, t); break;
    case Deed::Mark: if (t.site) p.sites[t.site] = uint8_t(p.sites[t.site] | Known::kMarked); break;
    case Deed::Found: p.sites[t.site] = uint8_t(p.sites[t.site] | Known::kFound); break;
    default: break;
    }
}
void Story::did(Person& p, Tale t) {
    absorb(p, t);
    p.now.push_back(std::move(t));
}

int Story::give(int player, int item, int count) {
    Person* p = person(player);
    if (!p || count <= 0) return 0;
    Tale t;
    t.deed = Deed::Give;
    t.item = item;
    t.count = (std::min)(count, 65535);
    did(*p, t);
    return t.count;
}
int Story::take(int player, int item, int count) {
    Person* p = person(player);
    const int n = p ? (std::min)(count, carries(player, item)) : 0;
    if (n <= 0) return 0;
    Tale t;
    t.deed = Deed::Take;
    t.item = item;
    t.count = (std::min)(n, 65535);
    did(*p, t);
    return t.count;
}
int Story::carries(int player, int item) const {
    const Person* p = person(player);
    const auto n = p ? p->carries.find(item) : std::map<int, int>::const_iterator();
    return p && n != p->carries.end() ? n->second : 0;
}
bool Story::held(int player, int item) const { const Person* p = person(player); return p && p->held.count(item) != 0; }
progress::WorldState* Story::notes(int player) { Person* p = person(player); return p ? &p->notes : nullptr; }
void Story::noted(int player, const std::string& key) {
    Person* p = person(player);
    if (!p) return;
    Tale t;
    t.deed = Deed::Note;
    t.name = key;
    if (const progress::WorldState::Value* v = p->notes.get(key)) {
        t.is = v->type == progress::WorldState::Value::Number ? Tale::Number : v->type == progress::WorldState::Value::Bool ? Tale::Yes : Tale::Text;
        t.num = t.is == Tale::Yes ? (v->b ? 1.0 : 0.0) : v->num;
        if (t.is == Tale::Text) t.text = sendable(v->str, kMaxSaid);
    }
    did(*p, t);
}
bool Story::marked(int player, uint32_t id) const {
    const Person* p = person(player);
    const auto s = p ? p->sites.find(id) : std::map<uint32_t, uint8_t>::const_iterator();
    return p && s != p->sites.end() && (s->second & Known::kMarked) != 0;
}
void Story::mark(int player, const float at[3], const std::string& label, const std::string& icon, uint32_t id, bool own) {
    Person* p = person(player);
    if (!p || (id && marked(player, id))) return;
    Tale t;
    t.deed = Deed::Mark;
    t.text = sendable(label, kMaxSaid);
    t.name = sendable(icon);
    std::replace(t.name.begin(), t.name.end(), ' ', '_');    // one word, in the book and in their save
    for (int k = 0; k < 3; ++k) t.at[k] = at[k];
    t.site = id;
    t.own = own;
    did(*p, t);
}
bool Story::explored(int player, const float at[3]) const {
    const Person* p = person(player);
    if (p && world_.sites)
        for (const progress::SiteInfo& s : *world_.sites) {
            const float to[3] = {s.x, s.y, s.z};
            if (flat(at, to) > 1.0f) continue;
            const auto f = p->sites.find(s.id);
            if (f != p->sites.end() && (f->second & Known::kSeen)) return true;
        }
    return false;
}
void Story::journal(int player, const std::string& text) {
    Person* p = person(player);
    if (!p) return;
    Tale t;
    t.deed = Deed::Journal;
    t.text = sendable(text, kMaxSaid);
    did(*p, t);
}
bool Story::found(int player, uint32_t id) {
    Person* p = person(player);
    if (!p || !p->in) return false;
    const auto s = p->sites.find(id);
    if (s != p->sites.end() && (s->second & Known::kFound)) return false;
    Tale t;
    t.deed = Deed::Found;
    t.site = id;
    did(*p, t);
    return true;
}
bool Story::talk(int player, const std::string& conversation, uint32_t creature, const float at[3]) {
    Person* p = person(player);
    if (!p) return false;
    p->talk.open = true;
    p->talk.id = conversation;
    p->talk.creature = creature;
    Tale t;
    t.deed = Deed::Talk;
    t.name = conversation;
    t.creature = creature;
    for (int k = 0; k < 3; ++k) t.at[k] = p->talk.at[k] = at[k];
    did(*p, t);
    return true;
}
bool Story::visit(int player, const std::string& id) {
    Person* p = person(player);
    if (!p || !p->visits.insert(id).second) return false;
    Tale t;
    t.deed = Deed::Visit;
    t.name = id;
    did(*p, t);
    return true;
}

void Story::flush() {
    for (auto& kv : people_) {
        Person& p = kv.second;
        if (p.now.empty() || !p.in) continue;
        std::vector<Tale> all;
        all.swap(p.now);
        Lot l;
        for (const Tale& t : all) if (!of_the_moment(t)) l.tales.push_back(t);
        if (p.who && !l.tales.empty()) {
            Shelf& s = shelves_[p.who];
            l.number = s.next++;
            s.lots.push_back(l);
            if (s.lots.size() > kMostLots) s.lots.pop_front();
        }
        send(kv.first, l.number, all);
    }
}

void Story::send(int player, uint32_t number, const std::vector<Tale>& tales) {
    std::vector<Event> all;
    for (const Tale& t : tales) {
        Event e;
        e.tell = Tell::Story;
        e.upto = number;
        e.tale = t;
        if (event_bytes(e) == 0) {                           // the script said what cannot be: the rest is good
            if (world_.script) world_.script->log("a deed for player " + std::to_string(player) + " could not be sent: '" + t.name + t.text + "'");
            continue;
        }
        all.push_back(e);
    }
    if (all.empty()) return;
    all.back().whole = true;
    if (tell) for (const Event& e : all) tell(player, e);
}

// --- the book ------------------------------------------------------------------------------

bool Story::save(const char* path, uint32_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "w");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    std::fprintf(f, "owed 2 %08x\nbook %016llx\n", field_id, static_cast<unsigned long long>(book_));
    for (const auto& kv : shelves_) {
        std::fprintf(f, "for %016llx %u\n", static_cast<unsigned long long>(kv.first), kv.second.next);
        for (const Lot& l : kv.second.lots) {
            std::fprintf(f, "lot %u\n", l.number);
            for (const Tale& t : l.tales) {
                switch (t.deed) {
                // By id: the table may have changed by the time it is read.
                case Deed::Give: case Deed::Take:
                    if (world_.items && world_.items->valid(t.item))
                        std::fprintf(f, "%s %s %d\n", t.deed == Deed::Give ? "give" : "take", (*world_.items)[t.item].id.c_str(), t.count);
                    break;
                case Deed::Note:
                    std::fprintf(f, "note %d %.17g %s %s\n", int(t.is), t.num, t.name.c_str(), t.text.c_str());
                    break;
                case Deed::Mark:
                    std::fprintf(f, "mark %.3f %.3f %.3f %u %d %s %s\n", double(t.at[0]), double(t.at[1]), double(t.at[2]), t.site, t.own ? 1 : 0, t.name.c_str(), t.text.c_str());
                    break;
                case Deed::Journal: std::fprintf(f, "journal %s\n", t.text.c_str()); break;
                case Deed::Found: std::fprintf(f, "found %u\n", t.site); break;
                default: break;
                }
            }
        }
    }
    std::fprintf(f, "end\n");
    const bool wrote = std::ferror(f) == 0;
    std::fclose(f);
    if (!wrote) error = std::string("could not finish writing ") + path;
    return wrote;
}

bool Story::load(const char* path, uint32_t field_id, uint64_t fresh, std::string& error, bool& mismatch) {
    FILE* f = std::fopen(path, "r");
    char line[1024];
    bool whole = true;
    if (f) {
        unsigned fid = 0, form = 0;
        if (!std::fgets(line, sizeof line, f) || std::sscanf(line, "owed %u %x", &form, &fid) != 2 || form < 1 || form > 2 || fid != field_id) {
            std::fclose(f);
            mismatch = true;
            error = std::string(path) + " is another world's";
            return false;
        }
        whole = form == 1;                                   // which said no more when it was done
    }
    shelves_.clear();
    book_ = fresh ? fresh : 1;
    if (!f) return true;
    Shelf* shelf = nullptr;
    while (std::fgets(line, sizeof line, f)) {
        size_t n = std::strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        char word[16] = "", id[128] = "";
        unsigned long long big = 0;
        unsigned a = 0;
        int b = 0, used = 0;
        if (std::sscanf(line, "%15s", word) != 1) continue;
        const std::string w = word;
        if (w == "end") { whole = true; continue; }
        if (w == "book") { if (std::sscanf(line, "%*s %llx", &big) == 1 && big) book_ = big; continue; }
        if (w == "for") {
            shelf = std::sscanf(line, "%*s %llx %u", &big, &a) == 2 && big ? &shelves_[big] : nullptr;
            if (shelf) shelf->next = (std::max)(1u, a);
            continue;
        }
        if (!shelf) continue;
        if (w == "lot") {
            if (std::sscanf(line, "%*s %u", &a) == 1) { shelf->lots.push_back(Lot()); shelf->lots.back().number = a; }
            continue;
        }
        if (shelf->lots.empty()) continue;
        Tale t;
        if (w == "give" || w == "take") {
            if (std::sscanf(line, "%*s %127s %d", id, &b) != 2 || !world_.items) continue;
            t.deed = w == "give" ? Deed::Give : Deed::Take;
            t.item = world_.items->find(id);
            t.count = b;
            if (t.item < 0) continue;                        // the table no longer has it
        } else if (w == "note") {
            int is = 0;
            if (std::sscanf(line, "%*s %d %lf %127s %n", &is, &t.num, id, &used) < 3 || used <= 0 || is < 0 || is >= Tale::kKinds) continue;
            t.deed = Deed::Note;
            t.is = uint8_t(is);
            t.name = id;
            t.text = line + used;
        } else if (w == "mark") {
            if (std::sscanf(line, "%*s %f %f %f %u %d %127s %n", &t.at[0], &t.at[1], &t.at[2], &t.site, &b, id, &used) < 6 || used <= 0) continue;
            t.deed = Deed::Mark;
            t.own = b != 0;
            t.name = id;
            t.text = line + used;
        } else if (w == "journal") {
            t.deed = Deed::Journal;
            t.text = n > 8 ? line + 8 : "";
        } else if (w == "found") {
            if (std::sscanf(line, "%*s %u", &t.site) != 1) continue;
            t.deed = Deed::Found;
        } else continue;
        shelf->lots.back().tales.push_back(t);
    }
    std::fclose(f);
    if (!whole) error = std::string(path) + " is truncated";
    return whole;
}

// --- their own end ---------------------------------------------------------------------------

void Tales::hear(const Event& e) {
    part_.push_back(e.tale);
    if (!e.whole) return;
    whole_.push_back(std::make_pair(e.upto, std::move(part_)));
    part_.clear();
    update();
}

void Tales::update() {
    while (!whole_.empty() && !(hold && hold())) {
        const std::pair<uint32_t, std::vector<Tale> > l = std::move(whole_.front());
        whole_.pop_front();
        if (l.first && l.first <= upto_) continue;           // they have had it
        if (l.first) upto_ = l.first;
        if (act) act(l.first, l.second);
    }
}

std::vector<Request> introduction(const Known& all) {
    std::vector<Request> out;
    auto part = [&]() -> Known& {
        out.push_back(Request());
        out.back().ask = Ask::Know;
        out.back().known.who = all.who;
        out.back().known.upto = all.upto;
        return out.back().known;
    };
    for (size_t i = 0; i < all.held.size(); i += kKnownItems)
        part().held.assign(all.held.begin() + std::ptrdiff_t(i), all.held.begin() + std::ptrdiff_t((std::min)(all.held.size(), i + kKnownItems)));
    for (size_t i = 0; i < all.sites.size(); i += kKnownSites)
        part().sites.assign(all.sites.begin() + std::ptrdiff_t(i), all.sites.begin() + std::ptrdiff_t((std::min)(all.sites.size(), i + kKnownSites)));
    for (size_t i = 0; i < all.notes.size(); i += kKnownNotes)
        part().notes.assign(all.notes.begin() + std::ptrdiff_t(i), all.notes.begin() + std::ptrdiff_t((std::min)(all.notes.size(), i + kKnownNotes)));
    if (out.empty()) part();
    out.back().known.last = true;
    return out;
}

}  // namespace server
}  // namespace engine

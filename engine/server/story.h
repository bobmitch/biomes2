// ---------------------------------------------------------------------------
// THE STORY FOR SOMEBODY AT ANOTHER MACHINE (docs/adr-036-multiplayer.md phase 5,
// decision 9). game/scripts/progression.lua runs on the host alone, and so does the
// world state; what a PERSON knows is their character's, on their own machine. This is
// what lies between: what the script asks about somebody is answered from what their
// machine has said of them, and what it does to them is told there and done there.
//
// ONE EVENT, ONE LOT. Whatever a hook does to a person goes as one lot (messages.h,
// Tale), which their machine does as a whole or not at all: nobody is remembered as
// having been told where the copper is and has no mark of it.
//
// NOTHING LOST AND NOTHING TWICE. A lot has a number, and their character is saved with
// the number of the last one it has had. A lot stays in the BOOK, which is saved with the
// world (owed.txt), until their machine says the character has been saved with it; if they
// come back with an older number, whatever became of the line or of either program, they
// are told of everything since. The book goes by the CHARACTER's own number
// (Survival::self), for they come back under another player's.
//
// A person is IN the story once they have said what they know (`introduction`); until
// then the script finds nobody there.
//
// Whatever they ask is checked here: that somebody who talks is there and in reach, that
// the conversation is one they are in, the visit one they were promised, the site there
// and what they lay down something it takes. What they have in their bag is their word.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_STORY_H
#define ENGINE_SERVER_STORY_H

#include "engine/progress/world_state.h"
#include "engine/server/messages.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace engine {
namespace mobs { class Creatures; class CreatureTable; }
namespace player { class ItemTable; }
namespace progress { class DialogueTable; class Progression; class SiteMeanings; struct SiteInfo; }
namespace server {

// THE HOST'S END.
class Story {
public:
    // All of it outlives this.
    struct World {
        progress::Progression* script = nullptr;
        const progress::SiteMeanings* meanings = nullptr;
        const std::vector<progress::SiteInfo>* sites = nullptr;
        const progress::DialogueTable* words = nullptr;
        const player::ItemTable* items = nullptr;
        mobs::Creatures* creatures = nullptr;
        const mobs::CreatureTable* kinds = nullptr;
    };
    void init(const World& w) { world_ = w; }
    std::function<void(int player, const Event&)> tell;

    void come(int player);
    void gone(int player);                 // what they were at is over; what they are owed is not
    bool with(int player) const { return people_.count(player) != 0; }
    bool in(int player) const { const auto p = people_.find(player); return p != people_.end() && p->second.in; }

    // One of the story's requests; `at` where the host has them.
    Why serve(const Request& q, const float at[3]);

    // --- what the script asks and does (progression.h, Verbs), of those `with` ---
    int  give(int player, int item, int count);            // how many: all of them
    int  take(int player, int item, int count);
    int  carries(int player, int item) const;              // as of the last they said
    bool held(int player, int item) const;
    progress::WorldState* notes(int player);
    void noted(int player, const std::string& key);        // one has been written
    bool marked(int player, uint32_t site) const;
    void mark(int player, const float at[3], const std::string& label, const std::string& icon, uint32_t site, bool own);
    bool explored(int player, const float at[3]) const;    // of the place of a site; nothing is known of any other
    void journal(int player, const std::string& text);
    bool found(int player, uint32_t site);                 // they have come upon it: true the first time
    bool talk(int player, const std::string& conversation, uint32_t creature, const float at[3]);
    bool visit(int player, const std::string& id);         // false: asked for already
    // The event is over: what it did to each goes to them. Verbs::after.
    void flush();

    // --- the book ---
    uint64_t book() const { return book_; }
    size_t owed(uint64_t who) const { const auto s = shelves_.find(who); return s == shelves_.end() ? 0 : s->second.lots.size(); }
    bool save(const char* path, uint32_t field_id, std::string& error) const;
    // No such file: a world nobody is owed anything in, whose book has the number `fresh`.
    bool load(const char* path, uint32_t field_id, uint64_t fresh, std::string& error, bool& mismatch);

private:
    struct Person {
        uint64_t who = 0;
        uint32_t upto = 0;
        bool in = false;
        std::set<int> held;
        std::map<int, int> carries;
        std::map<uint32_t, uint8_t> sites;
        progress::WorldState notes;
        std::set<std::string> visits;
        struct { bool open = false; std::string id; uint32_t creature = 0; float at[3] = {0, 0, 0}; } talk;
        std::vector<Tale> now;             // done to them by the event going on
    };
    struct Lot { uint32_t number = 0; std::vector<Tale> tales; };
    struct Shelf { uint32_t next = 1; std::deque<Lot> lots; };
    Person* person(int player) { const auto p = people_.find(player); return p == people_.end() ? nullptr : &p->second; }
    const Person* person(int player) const { const auto p = people_.find(player); return p == people_.end() ? nullptr : &p->second; }
    const progress::SiteInfo* site(uint32_t id) const;
    Why know(int player, Person& p, const Known& k);
    void begin(int player, Person& p);
    void kept(uint64_t who, uint32_t upto);
    static void absorb(Person& p, const Tale& t);
    void did(Person& p, Tale t);
    void send(int player, uint32_t number, const std::vector<Tale>& tales);

    World world_;
    std::map<int, Person> people_;
    uint64_t book_ = 1;
    std::map<uint64_t, Shelf> shelves_;    // by character
};

// THEIR OWN END: lots as they come, done whole, once and in order.
class Tales {
public:
    std::function<void(uint32_t number, const std::vector<Tale>&)> act;
    // They are to wait: a save the host has made without them is still to be answered here (link.h).
    std::function<bool()> hold;
    void start(uint32_t upto) { *this = Tales(std::move(act), std::move(hold), upto); }
    void hear(const Event& e);
    void update();
    uint32_t upto() const { return upto_; }       // the last that has been done
    Tales() = default;

private:
    Tales(std::function<void(uint32_t, const std::vector<Tale>&)> a, std::function<bool()> h, uint32_t upto) : act(std::move(a)), hold(std::move(h)), upto_(upto) {}
    std::vector<Tale> part_;
    std::deque<std::pair<uint32_t, std::vector<Tale> > > whole_;
    uint32_t upto_ = 0;
};

// What a character knows, as the requests that say it (Ask::Know).
std::vector<Request> introduction(const Known& all);

}  // namespace server
}  // namespace engine

#endif

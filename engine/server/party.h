// ---------------------------------------------------------------------------
// COMING IN AND GOING (docs/adr-036-multiplayer.md phase 4): what is said over a line
// (transport.h) before it carries the game, and who is at the end of each.
//
// The one who joins says HELLO: the game's protocol, the world generator's version, a mark
// of every table both have to have alike, and a name. The host answers WELCOME, with the
// number they are to go by, the seed and the world; or NO, and why, in words: another
// protocol, another generator, or WHICH table is not the same. Then they build the world,
// which takes seconds, and say BEGIN, with where they will stand; from there on the line
// carries what link.h sends, and nothing before.
//
// HELLO AND NO MUST NEVER CHANGE THEIR SHAPE, or two versions cannot tell each other that
// they are two.
//
// Every number and length here is a stranger's: one that is wrong ends the line. Somebody
// who calls and says nothing is hung up on.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_PARTY_H
#define ENGINE_SERVER_PARTY_H

#include "engine/server/link.h"
#include "engine/server/transport.h"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace engine {
namespace server {

const int kGuests = 3;                   // four with the host, where somebody plays who hosts
const int kMostGuests = 8;               // ... and on a server with nobody at it

// WHOM A HOST LETS IN, besides those whose game is the same.
struct Door {
    int guests = kGuests;
    std::string password;                                          // "": anybody
    std::function<std::string(const std::string& address)> shut;   // why nobody from there is, "" if they are
    int waiting_each = 4;                                          // from one address, not yet in
    // So many wrong passwords from one address, and it is not listened to for so long.
    int wrong = 5;
    float shut_s = 600.0f;
};

// What two copies of the game have to have alike.
struct Terms {
    uint32_t protocol = kProtocol, generator = 0;
    std::vector<std::pair<std::string, uint64_t> > tables;     // by file
};
// A file's mark, the same whichever way its lines end. 0: it is not there.
uint64_t file_mark(const std::string& path);
// Those of the game's tables, by where they are from the game's folder.
Terms terms_here(uint32_t generator, const std::string& world_spec);
// "" if they are alike; else what is not, said to whoever has `theirs`.
std::string unlike(const Terms& ours, const Terms& theirs);

struct Hello { Terms terms; std::string name; };
// `run`: this world since it was last loaded. The same one again, and the host has not gone back to a save.
// `book`: the story's (Story::book), which is the same for as long as there is this world.
struct Welcome { int player = 0; uint64_t seed = 0, run = 0, book = 0; uint32_t field = 0; std::string world, host; };
struct Begin { float at[3] = {0, 0, 0}; };

// What is said before the game, one to a message.
struct Word {
    // LOCKED: the host wants a password, and says a number nobody has had before; KEY: what
    // that number comes to with the password (HMAC-SHA256). So it is never said, and what is
    // overheard once opens nothing twice.
    enum class Is : uint8_t { Hello = 1, Welcome, No, Begin, Locked, Key, kCount };
    Is is = Is::Hello;
    Hello hello;
    Welcome welcome;
    std::string no;
    Begin begin;
    std::array<uint8_t, 32> lock{};            // Locked, Key
};
std::array<uint8_t, 32> key_for(const std::string& password, const std::array<uint8_t, 32>& lock);
void write(const Word& w, std::vector<uint8_t>& out);
bool read(const uint8_t* bytes, size_t n, Word& w);            // false for anything not wholly one

// THE HOST'S END.
class Party {
public:
    // `link` outlives this. False, and why, if it cannot listen.
    bool open(const std::string& at, Link& link, const Terms& ours, const Welcome& world, std::string& err);
    Door door;                                                 // to be set before that
    void close();
    bool is_open() const { return line_ != nullptr; }
    uint16_t port() const { return line_ ? line_->port() : 0; }

    // They are in, and are to be told of the world; and they are not any more: `lost` if
    // the line was, and not by their own leave.
    std::function<void(int player, const std::string& name, const float at[3])> came;
    std::function<void(int player, const std::string& name, bool lost)> went;
    // The world has been loaded again: those who come from now on are told so.
    void set_run(uint64_t run, uint64_t book) { world_.run = run; world_.book = book; }
    // Somebody was turned away.
    std::function<void(const std::string& whose, const std::string& why)> turned_away;

    void update(float dt);                                     // seconds of the wall's clock
    size_t here() const;                                       // those in
    size_t coming() const { return guests_.size() - here(); }
    std::string address(int player) const;                     // "" for nobody
    const std::string& name(int player) const;
    void send_away(int player, const std::string& why);
    Transport::Quality quality(int player) const;

private:
    struct Guest {
        int player = 0;
        bool in = false, asked = false;                        // asked for the password
        std::string name, address;
        std::array<uint8_t, 32> lock{};
        float silent = 0.0f;
        float bad = 0.0f;                                      // messages that were none, and forgotten in time
    };
    struct Tries { int wrong = 0; float for_s = 0.0f; };
    void seat(uint32_t peer, Guest& g);
    void hang_up(uint32_t peer, const std::string& why);
    void hear(uint32_t peer, const uint8_t* bytes, size_t n);
    void say(uint32_t peer, const Word& w);
    void no(uint32_t peer, const std::string& why);
    std::unique_ptr<Transport> line_;
    Link* link_ = nullptr;
    Terms ours_;
    Welcome world_;
    std::map<uint32_t, Guest> guests_;                         // by peer
    std::map<std::string, Tries> tries_;                       // by address
};

// THE END OF ONE WHO JOINS.
class Guest {
public:
    enum class Is { Nothing, Calling, Welcome, In, Over };
    // Calls. What comes of it is seen in `is`, by updating.
    bool call(const std::string& at, const Terms& ours, const std::string& name, std::string& err, const std::string& password = std::string());
    // He was asked for a password, whether or not he had one.
    bool locked() const { return locked_; }
    Is is() const { return is_; }
    const Welcome& welcome() const { return welcome_; }
    // Over: why, in words for whoever plays; and whether the line just went, with no word of the host's.
    const std::string& why() const { return why_; }
    bool lost() const { return lost_; }
    // The world is built, and they will stand there: the line is the link's from now on.
    void begin(Link& link, const float at[3]);
    void update(float dt);
    void leave();
    // A test's: bytes as they are, in place of a message of the game's.
    void utter(const std::vector<uint8_t>& bytes);
    Transport::Quality quality() const { return line_ && peer_ ? line_->quality(peer_) : Transport::Quality(); }

private:
    void over(const std::string& why);
    std::unique_ptr<Transport> line_;
    Link* link_ = nullptr;
    Is is_ = Is::Nothing;
    uint32_t peer_ = 0;
    Welcome welcome_;
    std::string why_;
    bool lost_ = false, locked_ = false;
    std::string password_;
};

}  // namespace server
}  // namespace engine

#endif

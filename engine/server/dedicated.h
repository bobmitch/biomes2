// ---------------------------------------------------------------------------
// THE SERVER WITH NOBODY AT IT (docs/adr-036-multiplayer.md phase 6; docs/server.md is how it
// is run). A world opened or made, a port listened on, everybody in it a guest, and all that a
// host's game does for his guests done for them: the same Simulation, Host, Feed, Company,
// Deeds and Thrown, joined up here as main.cpp joins them for the window.
//
// Everything of it is in one folder, its HOME:
//
//   server.cfg            `key = value` a line; written with a password of its own if it is not there
//   worlds/<name>/        the world, as the game saves one (engine/save/saves.h): it can be
//                         carried from one to the other, whichever system each runs on
//   bans.txt              an address a line, and why
//   logs/                 the server's own, and what the scripts say
//   tell/                 an order given while it runs (`server --tell`), and its answer
//
// WITH NOBODY IN IT THE WORLD STANDS STILL: no hour passes, nothing burns down or is born. It
// is saved every few minutes while there is somebody, as each leaves, and as it stops; and
// everybody's character with it, on their own machines (decision 8).
// ---------------------------------------------------------------------------
#ifndef ENGINE_SERVER_DEDICATED_H
#define ENGINE_SERVER_DEDICATED_H

#include "engine/build/prefabs.h"
#include "engine/build/raft.h"
#include "engine/build/structures.h"
#include "engine/physics/physics_world.h"
#include "engine/player/items.h"
#include "engine/player/player.h"
#include "engine/player/recipes.h"
#include "engine/progress/dialogue.h"
#include "engine/progress/progression.h"
#include "engine/progress/site_meanings.h"
#include "engine/progress/world_clock.h"
#include "engine/progress/world_state.h"
#include "engine/rocks/mining.h"
#include "engine/server/company.h"
#include "engine/server/deeds.h"
#include "engine/server/feed.h"
#include "engine/server/ground_world.h"
#include "engine/server/helm.h"
#include "engine/server/keep.h"
#include "engine/server/link.h"
#include "engine/server/logs.h"
#include "engine/server/simulation.h"
#include "engine/server/story.h"
#include "engine/world/game_world.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace engine {
namespace server {

struct Config {
    std::string home;                    // the folder
    std::string name = "A server";       // what those who join are told
    std::string world = "world";         // its folder in worlds/
    uint64_t seed = 0;                   // for a world that is not there yet
    int port = 7636;
    std::string address;                 // to listen on; "" all there are
    std::string password;                // "" lets anybody in who knows the address
    int players = kMostGuests;
    float autosave_min = 5.0f;
};
// Read from the home folder's server.cfg; if there is none, made, with a password nobody has
// had. False, and why, for a line it does not understand: a server is not to run otherwise
// than whoever wrote it thinks.
bool load_config(Config& c, std::string& err, bool& made);
// One of its lines.
bool set_config(Config& c, const std::string& line, std::string& err);

// That no other server runs with the same home, for as long as this lives.
class Lock {
public:
    ~Lock();
    bool take(const std::string& home, std::string& err);

private:
    std::string path_;
    std::FILE* file_ = nullptr;
};

class Dedicated {
public:
    // Opens the world, or makes it, and listens. False, and why. The world's files are not
    // touched by one that cannot read them.
    bool open(const Config& c, std::string& err);
    // `dt` seconds of the wall's clock.
    void frame(double dt);
    // Saved, everybody told, and the lines closed.
    void close();
    bool save();

    // --- orders -----------------------------------------------------------------------------
    // What `server --tell <home> "..."` can say; the answer is for whoever said it.
    std::string order(const std::string& words);
    bool stopping = false;                                   // told to stop
    bool tests = false, held = false;                        // orders a test gives: hold, go, quiet, hour, spawn, facts
    // Bytes this program has, and seconds of processor it has taken, if whoever runs it can say.
    std::function<size_t()> memory;
    std::function<double()> cpu;

    // A line for the log, with the time.
    std::function<void(const std::string&)> say;

    size_t here() const { return company.party.here(); }
    bool awake() const { return !players.empty(); }

    // In this order: what is built on something is declared after it.
    Config config;
    GameWorld world;
    PhysicsWorld physics;
    player::ItemTable items;
    player::RecipeTable recipes;
    build::PieceTable pieces;
    build::Structures builds;
    build::Rafts vessels;
    Simulation sim;
    GroundWorld ground;
    progress::WorldClock clock;
    progress::WorldState state;
    Mining mining;
    Host host;
    Link link;
    Feed feed;
    Looks looks;
    LentLogs lent;
    Story story;
    Deeds deeds;
    Helm helm;
    Hulls hulls;
    Thrown thrown;
    Company company;
    std::vector<player::Player*> players;                    // all of them elsewhere
    progress::Progression script;
    bool script_ok = false;
    double played = 0.0;                                     // seconds there has been somebody

    struct Took { float ms = 0.0f, worst = 0.0f, cores = 0.0f, kb_out = 0.0f, kb_in = 0.0f; uint64_t late = 0; } took;   // a step's, and the rest, over the last while

private:
    bool tables(std::string& err);
    void joins();
    void wires();
    void start_weather();
    void step(float dt);
    void creatures(float dt);
    void listen_for_orders(double dt);
    std::string test_order(const std::string& verb, const std::string& rest);
    void tell_all(const std::string& line);
    void note(const std::string& line);
    Files files();
    std::string dir() const;
    std::vector<std::array<float, 3> > round() const;

    Stores stores_;
    progress::SiteMeanings meanings_;
    progress::DialogueTable words_;
    build::PrefabTable prefabs_;
    std::vector<progress::SiteInfo> sites_;
    std::map<std::string, std::string> bans_;                // address, why
    double weather_t_ = 0.0;
    double since_save_ = 0.0, save_in_ = -1.0, look_ = 0.0, turned_t_ = 0.0;
    int turned_ = 0;
    bool open_ = false, was_awake_ = false;
    float ms_sum_ = 0.0f, ms_worst_ = 0.0f;
    int ms_n_ = 0;
    double cpu_was_ = 0.0, wall_was_ = 0.0;
};

// Says it to the server that runs with that home, and waits for the answer. False: none came.
bool tell_server(const std::string& home, const std::string& words, std::string& answer);

}  // namespace server
}  // namespace engine

#endif

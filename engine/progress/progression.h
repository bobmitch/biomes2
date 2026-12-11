// ---------------------------------------------------------------------------
// Progression is a SCRIPT (ADR-015 decisions 0 and 8): game/scripts/
// progression.lua decides which boss an offering summons, who gets a Gift,
// whether the breach fires and what the world remembers. C++ raises the
// events and offers the verbs, and names no boss, item or number of its own
// -- so phase 6 (the Satyr Lord, the tablet, the breach, the Gifts) is Lua
// and data, not engine code.
//
// The script returns a table of hooks, any of them absent:
//   on_offering_placed(site, item, player)   E at a site whose sites.json row
//                                            `offer`s, with an accepted item
//                                            (one is taken from the bag first)
//   on_creature_killed(kind, pos, ev)        any creature dies: ev.id, ev.killer
//                                            (a player id, or 0 for none)
//   on_tablet_read(site, player)             E at a site that `read`s
//   on_site_discovered(site, player)         the player came within map.json's
//                                            discover_m of a site: ONCE per
//                                            character per site (ADR-016)
//   on_item_received(item, count, player)    something entered their bag --
//                                            found, made, given -- which is how
//                                            a CLUE item reveals (ADR-016)
//
// The verbs (globals in the script's own Lua state):
//   world_state.get(key)              a number, string, boolean, or nil
//   world_state.set(key, value)       nil erases; saved with the WORLD
//   world_state.keys()                every key, sorted
//   players_within(pos, r)            the ids of the players within r metres
//   player_pos(player)                where they stand, or nil
//   give(player, item, count)         into their bag THROUGH DISCOVERY (so a
//                                     Gift is held, and teaches its recipes);
//                                     returns how many went in, or nil, why
//   spawn_creature(kind, pos)         a creatures.json kind; its id, or nil
//   edit.crater(pos, radius, depth[, {bolt=, blast=}])
//                                     a crater into the EDIT overlay, worked
//                                     out on a worker; Zeus' bolt and the
//                                     blast only if asked
//   edit.prepare_crater(pos, radius, depth)   plan it now (decision 7: when
//                                     the boss is SUMMONED) ...
//   edit.breach(pos[, {bolt=, blast=}])
//                                     ADR-015 phase 6: a passage BORED through
//                                     the ring at the point nearest pos -- a
//                                     crater at its outer foot (where the bolt
//                                     lands), a tunnel through the wall's root,
//                                     a crater inside -- dug over the next few
//                                     seconds. Returns the outer foot, or nil
//                                     (no ring, or a breach already boring)
//   edit.commit_crater([{bolt=, blast=}])     ... and land it at the kill.
//                                     A write in between makes the plan stale
//                                     and commit digs afresh, so it always lands
//   map.mark(pos, label[, player | {player=, kind=, site=, own=}])
//                                     a mark on the CHARACTER, keyed by this
//                                     world (every player present if no
//                                     player); `kind` is its icon (map.json's
//                                     icons), `site` the site it marks, `own`
//                                     makes it the player's to remove
//   sites.reveal(kind[, {player=, pick=, clue=, from=}])
//                                     a site of `kind` this player has NOT got
//                                     on their map, or nil: "seeded" (the
//                                     default) picks by the world and `clue`,
//                                     so one clue is one site for everyone;
//                                     "nearest" by distance from `from` (the
//                                     player). It marks nothing: the script does
//   items.clue(item)                  {kind, pick} for a clue item, or nil
//   sites.list([kind]), sites.nearest(kind, pos), sites.get(id)
//                                     placed sites: {id, kind, name, x, y, z, radius}
//   sites.meaning(kind)               that kind's whole sites.json row, or nil
//   say(player, text)                 the HUD's message line
//   journal(player, text)             an entry in their journal (a toast)
//   clock()                           game seconds since day 1, 00:00
//   log(text)                         build/progression_log.txt
// A position is any table with x, y and z (an event's pos, a site).
//
// ONE PLAYER TODAY, AND THE API IS WRITTEN FOR MANY. A player is an id
// (1 is the local one), every verb that touches a person takes one, and
// players_within answers a question rather than assuming the answer, so the
// day a host owns this script (ADR-015's open question on networking) the
// script does not change. Errors go to build/progression_log.txt and leave
// the game running.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROGRESS_PROGRESSION_H
#define ENGINE_PROGRESS_PROGRESSION_H

#include "engine/progress/site_meanings.h"
#include "engine/progress/world_state.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct lua_State;

namespace engine {
namespace progress {

// A placed site as the script sees it (built from worldgen's records by the
// caller, so this file needs nothing from worldgen).
struct SiteInfo {
    uint32_t id = 0;
    int kind = -1;
    std::string kind_name;
    float x = 0, y = 0, z = 0;
    float radius = 0;
};

// What the verbs do, provided by the caller: the host touches no engine
// global, which is what lets --progress-test drive it on fakes as well as
// on the game.
struct Verbs {
    std::function<std::vector<int>(const float pos[3], float r)> players_within;
    std::function<bool(int player, float out[3])> player_pos;
    // How many went in, or -1 and `why`.
    std::function<int(int player, const std::string& item, int count, std::string& why)> give;
    std::function<uint32_t(const std::string& kind, const float pos[3])> spawn_creature;
    std::function<bool(const float pos[3], float radius, float depth, bool bolt, bool blast)> crater;
    std::function<bool(const float pos[3], float radius, float depth)> prepare_crater;
    std::function<bool(bool bolt, bool blast)> commit_crater;
    std::function<bool(const float pos[3], bool bolt, bool blast, float out[3])> breach;
    // `own`: the mark is the PLAYER's, theirs to remove (a site they found
    // themselves); otherwise the script's, which they cannot (a reveal).
    std::function<void(int player, const float pos[3], const std::string& label, const std::string& kind,
                       uint32_t site, bool own)> mark;
    // Whether this player's map already marks that site (sites.reveal skips it).
    std::function<bool(int player, uint32_t site)> marked_site;
    // The world's field id: what "seeded" picks by.
    std::function<uint32_t()> field_id;
    // An items.json row's clue block: false if the item is no clue.
    std::function<bool(const std::string& item, std::string& kind, std::string& pick)> item_clue;
    std::function<void(int player, const std::string& text)> say;
    std::function<void(int player, const std::string& text)> journal;
    std::function<double()> clock;
};

class Progression {
public:
    ~Progression();
    // Loads the script. The tables must outlive this. False (and `error`)
    // if it will not load or does not return a table; the host is then off
    // and every event is a no-op.
    bool init(const std::string& script_path, const SiteMeanings* meanings, const std::vector<SiteInfo>* sites,
              WorldState* state, const Verbs& verbs, std::string& error);
    void shutdown();
    bool ready() const { return L_ != nullptr; }

    void offering_placed(const SiteInfo& s, const std::string& item, int player);
    void creature_killed(const std::string& kind, const float pos[3], uint32_t id, int killer);
    void tablet_read(const SiteInfo& s, int player);
    void site_discovered(const SiteInfo& s, int player);
    void item_received(const std::string& item, int count, int player);

    size_t events() const { return events_; }     // hooks actually called
    size_t errors() const { return errors_; }
    const std::string& last_error() const { return last_error_; }

    // For the verbs, which are C functions with this as their upvalue.
    const SiteMeanings* meanings() const { return meanings_; }
    const std::vector<SiteInfo>* sites() const { return sites_; }
    WorldState* state() const { return state_; }
    const Verbs& verbs() const { return verbs_; }
    void log(const std::string& s);

private:
    // Push the hook `name` and leave it on top; false (stack unchanged) if
    // the script has none.
    bool push_hook(const char* name);
    void call(int nargs, const char* hook);

    lua_State* L_ = nullptr;
    const SiteMeanings* meanings_ = nullptr;
    const std::vector<SiteInfo>* sites_ = nullptr;
    WorldState* state_ = nullptr;
    Verbs verbs_;
    size_t events_ = 0, errors_ = 0;
    std::string last_error_;
};

}  // namespace progress
}  // namespace engine

#endif

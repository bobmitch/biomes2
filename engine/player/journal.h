// ---------------------------------------------------------------------------
// The game log: one timestamped list of what has happened, and a TOAST is a
// flag on an entry rather than a system of its own
// (docs/adr-009-materials-recipes-construction.md, decision 4).
//
// `Survival::take_messages` keeps its own job -- the transient HUD line --
// and does not become this. They are different lifetimes: a message is gone
// in three seconds, an entry is forever. An entry that announced itself is
// drained once by `take_toasts` for the HUD to raise, and stays in the log.
//
// Recipes are the first category to fill it; deaths, first sightings and
// first kills cost a line each at their own call sites. The clock is
// Survival's game clock, so day and hour fall out of it and nothing here
// ticks.
//
// No GPU, no window, no files of its own: the save writes it into
// build/player.txt beside the inventory, as text, which is also the one
// thing a player might want to read outside the game.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PLAYER_JOURNAL_H
#define ENGINE_PLAYER_JOURNAL_H

#include <cstddef>
#include <string>
#include <vector>

namespace engine {
namespace player {

// Dialogue (ADR-022): every line spoken to the player, so a missed one can be
// read again.
enum class JournalCat { Recipe, Craft, Discovery, Build, Death, Combat, Milestone, Skill, Dialogue };

const char* journal_cat_name(JournalCat c);
JournalCat journal_cat_from(const std::string& name);   // Milestone if unknown

struct JournalEntry {
    double game_seconds = 0.0;
    JournalCat cat = JournalCat::Milestone;
    std::string text;      // composed already, in the player's language
    std::string subject;   // an item / recipe / creature id, for an icon
    bool toast = false;    // did it announce itself
};

class Journal {
public:
    // A ring: the oldest go when it is full. Big enough that a long game
    // keeps its whole history in practice, bounded so a save cannot grow
    // without limit.
    static const size_t kMax = 2000;

    void add(double game_s, JournalCat cat, const std::string& text,
             const std::string& subject = std::string(), bool toast = false);
    // From a save: keeps the entry exactly as it was, toast flag and all,
    // WITHOUT raising it again. Reading a save must not replay last
    // session's announcements across the screen.
    void restore(const JournalEntry& e);
    void clear();

    // Oldest first.
    const std::vector<JournalEntry>& entries() const { return e_; }
    size_t size() const { return e_.size(); }

    // What has announced itself since the last call; drained, as the HUD's
    // messages are. A toast never raised twice.
    std::vector<JournalEntry> take_toasts();

private:
    std::vector<JournalEntry> e_;
    std::vector<JournalEntry> toasts_;
};

}  // namespace player
}  // namespace engine

#endif

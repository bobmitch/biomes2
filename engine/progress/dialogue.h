// ---------------------------------------------------------------------------
// What is SAID (docs/adr-022-guide-and-hermit.md decision 1): conversations
// as rows of game/data/dialogue.json -- a speaker and a list of lines -- and
// the `npcs` block, each row handed WHOLE to progression.lua as
// dialogue.npc(kind). The engine knows what a conversation is and nothing
// about what any one is FOR: the script chooses which to start and is told
// when one ends (progression.h's on_dialogue_done), and only there does
// anything happen in the world. No branching yet.
//
// Refused, as every table in this engine refuses rather than skips: a
// conversation with no speaker or no lines, a line with a newline (the
// journal keeps one line an entry), an npc row naming a creature kind
// creatures.json has not got, an `earned_by` item items.json has not got,
// and a `rebuke` / `first` / `again` naming no conversation. Every other key
// of an npc row is the script's.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROGRESS_DIALOGUE_H
#define ENGINE_PROGRESS_DIALOGUE_H

#include "worldgen/assign/json_lite.h"

#include <string>
#include <vector>

namespace engine {
namespace player { class ItemTable; }
namespace progress {

struct Conversation {
    std::string id;
    std::string speaker;                 // the name shown over the lines
    std::vector<std::string> lines;
};

class DialogueTable {
public:
    void clear();
    // `items` and `creature_kinds` may be null (their references then go
    // unchecked). False and `error`, with the table left empty, on anything
    // refused.
    bool load(const char* path, const player::ItemTable* items, const std::vector<std::string>* creature_kinds,
              std::string& error);

    const Conversation* find(const std::string& id) const;
    // An npc row, whole; null for a kind with none.
    const jsonlite::Value* npc(const std::string& kind) const;
    size_t size() const { return rows_.size(); }
    size_t npc_count() const { return npcs_.type == jsonlite::Value::Obj ? npcs_.obj.size() : 0; }
    // How far from the speaker the player may walk before a conversation is
    // abandoned (decision 2).
    float leave_m() const { return leave_m_; }
    // How near the player must stand to an npc for E to talk to it.
    float talk_m() const { return talk_m_; }

private:
    std::vector<Conversation> rows_;
    jsonlite::Value npcs_;
    float leave_m_ = 6.0f;
    float talk_m_ = 3.0f;
};

}  // namespace progress
}  // namespace engine

#endif

// ---------------------------------------------------------------------------
// What a site MEANS (ADR-015 decisions 0 and 6): game/data/sites.json,
// keyed by the kind names layer 11 places (archetypes.json's `sites`).
// Worldgen decides WHERE a satyr shrine is, under the golden hash; this
// decides what it is FOR, outside it -- forage's split between placement
// and `item`/`yield`, one layer up.
//
// The engine reads two things out of a row and hands the WHOLE row to the
// script untouched (`sites.meaning(kind)` in progression.lua), so which boss
// an offering summons, what a ruin holds or which tablet stands where is a
// key the script reads and never a field here:
//
//   name      what the player calls it (the prompt says it)
//   interact  what E does there, from a CLOSED VOCABULARY of verbs --
//               {"verb": "offer", "prompt": "...", "accepts": [item ids]}
//                 E with one of those in the bag takes ONE and raises
//                 on_offering_placed(site, item, player)
//               {"verb": "read", "prompt": "..."}
//                 E raises on_tablet_read(site, player)
//             and `reach_m`, how close to the site's middle E works (the
//             kind's own radius when absent). A new kind of interaction is
//             a new verb in C++; a new site that offers is a row.
//
// THE LOADER REFUSES rather than skipping, for the reason the rocks table
// does: a typo in a kind name is a site that silently means nothing, and a
// typo in `accepts` is an offering that can never be made. A key starting
// with '_' is a comment. A kind with no row means nothing, and E there does
// nothing -- that is allowed, since most sites are landmarks.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROGRESS_SITE_MEANINGS_H
#define ENGINE_PROGRESS_SITE_MEANINGS_H

#include "worldgen/assign/json_lite.h"

#include <string>
#include <vector>

namespace engine {
namespace player { class ItemTable; }
namespace progress {

enum class SiteVerb { None, Offer, Read };
const char* site_verb_name(SiteVerb v);

struct SiteMeaning {
    std::string kind;          // the archetypes.json kind name
    int kind_index = -1;       // into the worldgen SiteTable
    std::string name;
    SiteVerb verb = SiteVerb::None;
    std::string prompt;
    std::vector<std::string> accepts;   // item ids, for Offer
    float reach_m = -1.0f;              // < 0: the kind's own radius
    jsonlite::Value row;                // the whole row, for the script
};

class SiteMeanings {
public:
    // `kinds` is the worldgen table's kind names, in its order; `items` may
    // be null (no item table: `accepts` is not checked against one).
    // Clears first; on failure the table is empty and `error` says why.
    bool load(const char* path, const std::vector<std::string>& kinds, const player::ItemTable* items,
              std::string& error);
    void clear() { rows_.clear(); by_kind_.clear(); }

    const SiteMeaning* of(int kind_index) const;
    const std::vector<SiteMeaning>& rows() const { return rows_; }
    size_t size() const { return rows_.size(); }

private:
    std::vector<SiteMeaning> rows_;
    std::vector<int> by_kind_;   // kind index -> row, or -1
};

}  // namespace progress
}  // namespace engine

#endif

// ---------------------------------------------------------------------------
// MINING: an ore node breaking under a pick (ADR-015 decision 5, phase 7).
//
// A node is a layer 9 rock whose kind has a `harvest` block -- a placed
// mesh, never voxels, as Valheim's copper is. It has HEALTH, the kind's
// `health` at its mean size scaled by the node's own area (size / mean)^2,
// and breaks into CHUNKS the same way: every health / chunks of damage it
// takes, a chunk comes off and throws its ore (`yield`, rolled per chunk
// from the node's id), and the rock is drawn smaller. When the last chunk
// goes, so does the node -- for good: nothing respawns, and what is left of
// a world's nodes is the record below.
//
// Pure bookkeeping, no device, no physics: the caller (main.cpp's
// strike_ore) aims the pick, throws the ore and tells the rock field how
// much of each node is left. Nodes are a pure function of the seed, so the
// only thing saved is what the player CHANGED -- damage taken, by rock id --
// which is the forage picks' shape.
// ---------------------------------------------------------------------------
#ifndef ENGINE_ROCKS_MINING_H
#define ENGINE_ROCKS_MINING_H

#include "engine/rocks/rock_look.h"
#include "engine/world/touched.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace engine {

class Mining {
public:
    // A node's health and chunks, from its kind's harvest block and size.
    static float node_health(const RockKindLook& k, float size);
    static int   node_chunks(const RockKindLook& k, float size);
    // The ore chunk `c` (0-based) of node `id` gives: a roll in
    // [yield_min, yield_max] from the id, so a node gives the same ore
    // however it is mined and whoever mines it.
    static int   chunk_yield(const RockKindLook& k, uint64_t id, int c);

    struct Strike {
        int   broken_from = 0;    // chunks that came off with this blow:
        int   broken_to = 0;      // [broken_from, broken_to)
        float left = 1.0f;        // share of the node's health left, 0 gone
        bool  gone = false;       // this blow took the last of it
    };
    // `damage` on node `id` of `health` in `chunks`.
    Strike strike(uint64_t id, float health, int chunks, float damage);

    // Damage a node has taken (0 for an untouched one), and the share of
    // it left (1 untouched, 0 mined out) -- what the rock field draws.
    struct Node { float taken = 0.0f, left = 1.0f; };
    float taken(uint64_t id) const {
        auto it = taken_.find(id);
        return it == taken_.end() ? 0.0f : it->second.taken;
    }
    float left(uint64_t id) const {
        auto it = taken_.find(id);
        return it == taken_.end() ? 1.0f : it->second.left;
    }
    const std::unordered_map<uint64_t, Node>& all() const { return taken_; }
    void clear() { taken_.clear(); touched_.everything(); }
    // One as the host has it (null: whole again), and what has changed here.
    void put(uint64_t id, const Node* n) { if (n) taken_[id] = *n; else taken_.erase(id); touched_.note(id); }
    Touched& touched() { return touched_; }

    // `mined.bin` in a world's folder, under its field id. A missing file is
    // a world where nothing has been mined (cleared, true); another world's
    // is refused.
    bool save(const char* path, uint32_t field_id, std::string& error) const;
    bool load(const char* path, uint32_t field_id, std::string& error, bool& mismatch);

private:
    std::unordered_map<uint64_t, Node> taken_;
    Touched touched_;
};

}  // namespace engine

#endif

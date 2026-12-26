// ---------------------------------------------------------------------------
// DAMAGE TYPES (docs/adr-034): how a blow hurts, and what gets through to a
// body. A blow is SHARES of the types, which add up to 1 -- what it does in all
// is its own number, that skill, wear and stars multiply. A body has what it
// TAKES of each: 1 is all of it, 0.6 is six tenths, 1.2 is a fifth more.
//
// One rule for the player and for every creature, in both directions. Frost and
// lightning are the ADR's outline. What a body has AFTER a blow is conditions.h.
// ---------------------------------------------------------------------------
#ifndef ENGINE_DAMAGE_H
#define ENGINE_DAMAGE_H

#include "worldgen/assign/json_lite.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace engine {

enum DamageType { kSlash, kPierce, kBlunt, kFire, kDamageTypes };
inline const char* damage_type_name(int t) {
    static const char* k[kDamageTypes] = {"slash", "pierce", "blunt", "fire"};
    return t >= 0 && t < kDamageTypes ? k[t] : "";
}

struct DamageMix   { float share[kDamageTypes] = {0.0f, 0.0f, 1.0f, 0.0f}; };   // blunt, when a row says nothing
struct DamageTakes { float by[kDamageTypes] = {1.0f, 1.0f, 1.0f, 1.0f}; };

// The share of a blow that gets through.
inline float damage_through(const DamageMix& m, const DamageTakes& t) {
    float k = 0.0f;
    for (int i = 0; i < kDamageTypes; ++i) k += m.share[i] * t.by[i];
    return k;
}

// {"slash": 0.7, ...} over the closed list; a typo is refused.
inline void parse_damage_row(const jsonlite::Value& v, const std::string& who, float out[kDamageTypes]) {
    for (const auto& kv : v.obj) {
        if (!kv.first.empty() && kv.first[0] == '_') continue;
        int t = 0;
        while (t < kDamageTypes && kv.first != damage_type_name(t)) ++t;
        if (t == kDamageTypes) throw std::runtime_error(who + ": '" + kv.first + "' is not slash, pierce, blunt or fire");
        out[t] = float(v.number(kv.first));
        if (out[t] < 0.0f) throw std::runtime_error(who + ": " + kv.first + " >= 0");
    }
}
inline void parse_damage_mix(const jsonlite::Value& v, const std::string& who, DamageMix& m) {
    for (float& s : m.share) s = 0.0f;
    parse_damage_row(v, who, m.share);
    float sum = 0.0f;
    for (float s : m.share) sum += s;
    if (std::fabs(sum - 1.0f) > 1e-3f) throw std::runtime_error(who + ": the shares add up to 1");
}

// In words, for the item panel: "slash 70%, blunt 30%", or just "pierce".
inline std::string damage_mix_words(const DamageMix& m) {
    std::string s;
    for (int i = 0; i < kDamageTypes; ++i) {
        if (m.share[i] <= 0.0f) continue;
        if (m.share[i] > 0.999f) return damage_type_name(i);
        if (!s.empty()) s += ", ";
        s += std::string(damage_type_name(i)) + " " + std::to_string(int(m.share[i] * 100.0f + 0.5f)) + "%";
    }
    return s;
}
// ... and what a garment changes: "blunt -15%, pierce +10%", "" for nothing.
inline std::string damage_takes_words(const DamageTakes& t) {
    std::string s;
    for (int i = 0; i < kDamageTypes; ++i) {
        const int pc = int(std::lround((t.by[i] - 1.0f) * 100.0f));
        if (pc == 0) continue;
        if (!s.empty()) s += ", ";
        s += std::string(damage_type_name(i)) + (pc > 0 ? " +" : " ") + std::to_string(pc) + "%";
    }
    return s;
}

}  // namespace engine

#endif

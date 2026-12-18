#include "engine/rocks/rock_look.h"
#include "worldgen/assign/json_lite.h"

#include <stdexcept>
#include <vector>

namespace engine {

bool load_rock_looks(const char* path, const worldgen::RockTable& rt,
                     std::vector<RockKindLook>& out, std::string& error) {
    out.assign(rt.kinds.size(), RockKindLook());
    for (size_t i = 0; i < rt.kinds.size(); ++i) {
        out[i].boulder = rt.kinds[i].form == "boulder";
        const std::string& f = rt.kinds[i].form;
        out[i].family = f == "boulder" ? 0 : f == "standing" ? 2 : f == "column" ? 3 : 1;
        out[i].mean_size = 0.5f * (rt.kinds[i].size_min + rt.kinds[i].size_max);
    }
    if (!rt.present) return true;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (!root.has("rocks")) return true;
        const jsonlite::Array& ks = root.at("rocks").array("kinds");
        // BY NAME, not by position. This is the SECOND parse of one file --
        // worldgen's loader read the same array to build `rt` -- and matching
        // by index makes the engine's half depend on the two walks agreeing
        // about what an entry IS. They stopped agreeing the moment the list
        // grew `_note` comment rows (v25): the engine refused to start with
        // "rocks.kinds moved between parses", which was the right noise for
        // the wrong reason. A name is what the two parses actually share.
        std::vector<int> seen(rt.kinds.size(), 0);
        for (size_t i = 0; i < ks.size(); ++i) {
            const jsonlite::Value& e = ks[i];
            if (!e.has("name")) {
                if (e.has("_note")) continue;
                throw std::runtime_error("a rocks.kinds entry has no name");
            }
            const std::string nm = e.string("name");
            size_t at = rt.kinds.size();
            for (size_t q = 0; q < rt.kinds.size(); ++q)
                if (rt.kinds[q].name == nm) { at = q; break; }
            if (at == rt.kinds.size())
                throw std::runtime_error("rocks.kinds has " + nm + ", which the table does not");
            seen[at] = 1;
            RockKindLook& k = out[at];
            if (e.has("look")) {
                const jsonlite::Value& l = e.at("look");
                if (l.has("tint")) {
                    const jsonlite::Array& c = l.array("tint");
                    if (c.size() != 3) throw std::runtime_error(rt.kinds[i].name + ".look.tint wants three numbers");
                    for (int q = 0; q < 3; ++q) k.tint[q] = float(c[size_t(q)].num);
                }
            }
            if (e.has("harvest")) {
                const jsonlite::Value& h = e.at("harvest");
                k.item = h.has("item") ? h.string("item") : std::string();
                k.tool = h.has("tool") ? h.string("tool") : std::string();
                k.needs = h.has("needs") ? h.string("needs") : std::string();
                k.tool_tier = h.has("tool_tier") ? int(h.number("tool_tier")) : 1;
                if (h.has("health")) k.health = float(h.number("health"));
                if (h.has("chunks")) k.chunks = int(h.number("chunks"));
                if (k.health <= 0.0f || k.chunks < 1 || k.chunks > 16)
                    throw std::runtime_error(nm + ".harvest: health > 0 and 1 <= chunks <= 16");
                if (!k.tool.empty() && k.tool != "pick")
                    throw std::runtime_error(nm + ".harvest.tool is \"pick\" (the only mining verb)");
                if (h.has("yield")) {
                    const jsonlite::Array& y = h.array("yield");
                    if (y.size() != 2) throw std::runtime_error(rt.kinds[i].name + ".harvest.yield wants [min, max]");
                    k.yield_min = int(y[0].num);
                    k.yield_max = int(y[1].num);
                    if (k.yield_min < 1 || k.yield_max < k.yield_min)
                        throw std::runtime_error(rt.kinds[i].name + ".harvest.yield wants 1 <= min <= max");
                }
            }
        }
        for (size_t q = 0; q < rt.kinds.size(); ++q)
            if (!seen[q]) throw std::runtime_error(rt.kinds[q].name + " is in the table and not in the file");
    } catch (const std::exception& e) {
        error = std::string("archetypes.json rocks: ") + e.what();
        return false;
    }
    return true;
}

}  // namespace engine

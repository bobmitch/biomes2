#include "engine/rocks/rock_look.h"
#include "worldgen/assign/json_lite.h"

#include <stdexcept>

namespace engine {

bool load_rock_looks(const char* path, const worldgen::RockTable& rt,
                     std::vector<RockKindLook>& out, std::string& error) {
    out.assign(rt.kinds.size(), RockKindLook());
    for (size_t i = 0; i < rt.kinds.size(); ++i) out[i].boulder = rt.kinds[i].form == "boulder";
    if (!rt.present) return true;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (!root.has("rocks")) return true;
        const jsonlite::Array& ks = root.at("rocks").array("kinds");
        // The loader has already read this array, so the order and the count
        // are the table's; anything else means two parses of one file have
        // disagreed, which is worth saying rather than silently indexing.
        if (ks.size() != rt.kinds.size()) throw std::runtime_error("rocks.kinds moved between parses");
        for (size_t i = 0; i < ks.size(); ++i) {
            const jsonlite::Value& e = ks[i];
            RockKindLook& k = out[i];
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
    } catch (const std::exception& e) {
        error = std::string("archetypes.json rocks: ") + e.what();
        return false;
    }
    return true;
}

}  // namespace engine

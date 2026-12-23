#pragma once
// ---------------------------------------------------------------------------
// game/data/map.json (ADR-016): the map's gameplay numbers. A missing file or
// a missing key keeps the default; a file that does not parse is refused with
// a reason, and the defaults stand.
// ---------------------------------------------------------------------------
#include "engine/player/items.h"
#include "worldgen/assign/json_lite.h"

#include <exception>
#include <string>
#include <vector>

namespace engine {
namespace map {

struct MapTuning {
    float explore_radius_m = 100.0f;
    float explore_fade_m = 20.0f;
    float explore_step_m = 4.0f;
    bool reveal_all = false;
    float fog[3] = {0.34f, 0.36f, 0.38f};
    // The minimap's zoom steps, metres across, and which one it opens at.
    std::vector<float> minimap_spans_m = {150.0f, 300.0f, 600.0f};
    int minimap_span = 1;
    // How near a site the player must come for on_site_discovered (phase 4).
    float discover_m = 100.0f;
    // A mark's icon by its kind, painted the items' way (icons.h); a kind
    // with no row is drawn as "mark".
    struct Icon {
        std::string kind;
        std::vector<engine::player::IconShape> shapes;
    };
    std::vector<Icon> icons;
    // The icons a player's own marker may take, in the order offered, the
    // first a new marker's; and how long a ping lasts in the play view.
    struct PinKind { std::string kind, name; };
    std::vector<PinKind> pin_kinds = {{"pin", "Pin"}};
    float ping_s = 15.0f;
    const Icon* icon(const std::string& kind) const {
        for (const Icon& i : icons)
            if (i.kind == kind) return &i;
        for (const Icon& i : icons)
            if (i.kind == "mark") return &i;
        return nullptr;
    }
};

inline bool load_map_tuning(const char* path, MapTuning& t, std::string& error) {
    MapTuning out;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.has("explore_radius_m")) out.explore_radius_m = float(root.number("explore_radius_m"));
        if (root.has("explore_fade_m")) out.explore_fade_m = float(root.number("explore_fade_m"));
        if (root.has("explore_step_m")) out.explore_step_m = float(root.number("explore_step_m"));
        if (root.has("reveal_all")) out.reveal_all = root.boolean("reveal_all");
        if (root.has("fog_colour")) {
            const jsonlite::Array& c = root.array("fog_colour");
            if (c.size() < 3) throw std::runtime_error("fog_colour needs three numbers");
            for (int k = 0; k < 3; ++k) out.fog[k] = float(c[k].num);
        }
        if (root.has("minimap_spans_m")) {
            const jsonlite::Array& a = root.array("minimap_spans_m");
            out.minimap_spans_m.clear();
            for (size_t k = 0; k < a.size(); ++k) {
                if (a[k].num <= 0.0) throw std::runtime_error("minimap_spans_m must be positive");
                out.minimap_spans_m.push_back(float(a[k].num));
            }
            if (out.minimap_spans_m.empty()) throw std::runtime_error("minimap_spans_m is empty");
        }
        if (root.has("minimap_span")) out.minimap_span = int(root.number("minimap_span"));
        if (root.has("discover_m")) out.discover_m = float(root.number("discover_m"));
        if (root.has("icons")) {
            const jsonlite::Value& ic = root.at("icons");
            for (const auto& kv : ic.obj) {
                if (kv.first.empty() || kv.first[0] == '_') continue;
                MapTuning::Icon icon;
                icon.kind = kv.first;
                for (size_t k = 0; k < kv.second.arr.size(); ++k)
                    icon.shapes.push_back(engine::player::parse_icon_shape(kv.second.arr[k]));
                if (icon.shapes.empty()) throw std::runtime_error("icon " + kv.first + " has no shapes");
                out.icons.push_back(icon);
            }
        }
        if (root.has("pin_kinds")) {
            out.pin_kinds.clear();
            for (const jsonlite::Value& v : root.array("pin_kinds")) {
                MapTuning::PinKind p;
                p.kind = v.string("kind");
                p.name = v.string("name");
                bool drawn = false;   // icon() would quietly fall back to "mark"
                for (const MapTuning::Icon& i : out.icons) drawn = drawn || i.kind == p.kind;
                if (!drawn) throw std::runtime_error("pin_kinds: no icon named " + p.kind);
                out.pin_kinds.push_back(p);
            }
            if (out.pin_kinds.empty()) throw std::runtime_error("pin_kinds is empty");
        }
        if (root.has("ping_s")) out.ping_s = float(root.number("ping_s"));
        if (out.ping_s <= 0.0f) throw std::runtime_error("ping_s must be positive");
        if (out.discover_m <= 0.0f) throw std::runtime_error("discover_m must be positive");
        if (out.minimap_span < 0 || out.minimap_span >= int(out.minimap_spans_m.size()))
            throw std::runtime_error("minimap_span must index minimap_spans_m");
        if (out.explore_radius_m <= 0.0f || out.explore_step_m <= 0.0f || out.explore_fade_m < 0.0f)
            throw std::runtime_error("explore_radius_m and explore_step_m must be positive, explore_fade_m not negative");
    } catch (const std::exception& e) {
        error = std::string(path) + ": " + e.what();
        return false;
    }
    t = out;
    return true;
}

}  // namespace map
}  // namespace engine

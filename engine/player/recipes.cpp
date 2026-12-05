#include "engine/player/recipes.h"
#include "worldgen/assign/json_lite.h"

#include <stdexcept>

namespace engine {
namespace player {

bool RecipeTable::load(const char* path, const ItemTable& items, std::string& error) {
    r_.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        const jsonlite::Array& list = root.array("recipes");
        for (size_t i = 0; i < list.size(); ++i) {
            const jsonlite::Value& e = list[i];
            RecipeDef d;
            d.id = e.string("id");
            d.name = e.has("name") ? e.string("name") : d.id;
            if (e.has("description")) d.description = e.string("description");
            if (e.has("item")) d.item = e.string("item");
            if (e.has("piece")) d.piece = e.string("piece");
            if (e.has("count")) d.count = int(e.number("count"));
            if (e.has("station")) d.station = e.string("station");
            if (e.has("station_level")) d.station_level = int(e.number("station_level"));
            if (e.has("category")) d.category = e.string("category");
            if (e.has("hidden")) d.hidden = e.boolean("hidden");

            if (d.item.empty() == d.piece.empty())
                throw std::runtime_error(d.id + ": a recipe makes an item OR a piece, not both and not neither");
            if (!d.item.empty() && items.find(d.item) < 0)
                throw std::runtime_error(d.id + ": unknown output item " + d.item);
            if (d.count < 1) throw std::runtime_error(d.id + ": count must be at least 1");
            if (!d.station.empty() && d.station_level < 1) d.station_level = 1;

            const jsonlite::Array& cost = e.array("cost");
            // A costless ITEM recipe would be known the instant the game
            // starts, which is not a recipe, it is a start item. A costless
            // PIECE is allowed: it is known from the first frame and free to
            // put down, which is what a campfire is until its recipe is
            // decided -- and discovery needs no special case, since a piece
            // needing nothing is a piece whose whole cost has been held.
            if (cost.empty() && d.piece.empty())
                throw std::runtime_error(d.id + ": an item recipe needs at least one ingredient");
            for (size_t k = 0; k < cost.size(); ++k) {
                Ingredient g;
                g.item = cost[k].string("item");
                g.count = cost[k].has("count") ? int(cost[k].number("count")) : 1;
                if (items.find(g.item) < 0)
                    throw std::runtime_error(d.id + ": unknown ingredient " + g.item);
                if (g.count < 1)
                    throw std::runtime_error(d.id + ": " + g.item + " count must be at least 1");
                // A recipe that eats its own output can never be learned by
                // anyone who has not already made one.
                if (g.item == d.item)
                    throw std::runtime_error(d.id + ": costs its own output " + g.item);
                for (const Ingredient& o : d.cost)
                    if (o.item == g.item) throw std::runtime_error(d.id + ": " + g.item + " twice in one cost");
                d.cost.push_back(g);
            }
            if (find(d.id) >= 0) throw std::runtime_error(d.id + " twice");
            r_.push_back(d);
        }
        // Every station named must be something a recipe can build, or no
        // one could ever reach it. (A station is a piece: ADR-009 decision
        // 10. Until the piece table exists this is the only check there is.)
        for (const RecipeDef& d : r_) {
            if (d.station.empty()) continue;
            bool made = false;
            for (const RecipeDef& o : r_)
                if (o.piece == d.station) { made = true; break; }
            if (!made) throw std::runtime_error(d.id + ": station " + d.station + " is not built by any recipe");
        }
    } catch (const std::exception& e) {
        error = std::string(path) + ": " + e.what();
        return false;
    }
    return true;
}

int RecipeTable::find(const std::string& id) const {
    for (size_t i = 0; i < r_.size(); ++i)
        if (r_[i].id == id) return int(i);
    return -1;
}

}  // namespace player
}  // namespace engine

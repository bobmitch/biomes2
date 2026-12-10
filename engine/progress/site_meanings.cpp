#include "engine/progress/site_meanings.h"

#include "engine/player/items.h"

#include <stdexcept>

namespace engine {
namespace progress {

const char* site_verb_name(SiteVerb v) {
    switch (v) {
        case SiteVerb::Offer: return "offer";
        case SiteVerb::Read: return "read";
        default: return "none";
    }
}

bool SiteMeanings::load(const char* path, const std::vector<std::string>& kinds, const player::ItemTable* items,
                        std::string& error) {
    clear();
    by_kind_.assign(kinds.size(), -1);
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.type != jsonlite::Value::Obj) throw std::runtime_error("not an object");
        const jsonlite::Value& kv = root.at("kinds");
        if (kv.type != jsonlite::Value::Obj) throw std::runtime_error("'kinds' is an object keyed by site kind");
        for (const auto& e : kv.obj) {
            if (!e.first.empty() && e.first[0] == '_') continue;   // a comment
            const jsonlite::Value& r = e.second;
            if (r.type != jsonlite::Value::Obj) throw std::runtime_error(e.first + ": a row is an object");
            SiteMeaning m;
            m.kind = e.first;
            for (size_t k = 0; k < kinds.size(); ++k)
                if (kinds[k] == m.kind) m.kind_index = int(k);
            if (m.kind_index < 0)
                throw std::runtime_error("'" + m.kind + "' is not a site kind in archetypes.json");
            m.name = r.has("name") ? r.string("name") : m.kind;
            if (r.has("reach_m")) {
                m.reach_m = float(r.number("reach_m"));
                if (m.reach_m <= 0.0f) throw std::runtime_error(m.kind + ": reach_m > 0");
            }
            if (r.has("interact")) {
                const jsonlite::Value& in = r.at("interact");
                const std::string verb = in.string("verb");
                if (verb == "offer") m.verb = SiteVerb::Offer;
                else if (verb == "read") m.verb = SiteVerb::Read;
                else throw std::runtime_error(m.kind + ": interact.verb is 'offer' or 'read', not '" + verb + "'");
                m.prompt = in.has("prompt") ? in.string("prompt")
                                            : (m.verb == SiteVerb::Offer ? "Make an offering" : "Read");
                if (m.verb == SiteVerb::Offer) {
                    for (const jsonlite::Value& a : in.array("accepts")) {
                        if (a.type != jsonlite::Value::String)
                            throw std::runtime_error(m.kind + ": accepts is a list of item ids");
                        if (items && items->find(a.str) < 0)
                            throw std::runtime_error(m.kind + ": accepts '" + a.str + "', which items.json does not list");
                        m.accepts.push_back(a.str);
                    }
                    if (m.accepts.empty()) throw std::runtime_error(m.kind + ": an offer accepts at least one item");
                }
            }
            m.row = r;
            by_kind_[size_t(m.kind_index)] = int(rows_.size());
            rows_.push_back(m);
        }
    } catch (const std::exception& ex) {
        clear();
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    return true;
}

const SiteMeaning* SiteMeanings::of(int kind_index) const {
    if (kind_index < 0 || size_t(kind_index) >= by_kind_.size()) return nullptr;
    const int r = by_kind_[size_t(kind_index)];
    return r < 0 ? nullptr : &rows_[size_t(r)];
}

}  // namespace progress
}  // namespace engine

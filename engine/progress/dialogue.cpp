#include "engine/progress/dialogue.h"

#include "engine/player/items.h"

#include <stdexcept>

namespace engine {
namespace progress {

void DialogueTable::clear() {
    rows_.clear();
    npcs_ = jsonlite::Value();
    leave_m_ = 6.0f;
    talk_m_ = 3.0f;
}

bool DialogueTable::load(const char* path, const player::ItemTable* items,
                         const std::vector<std::string>* creature_kinds, std::string& error) {
    clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.type != jsonlite::Value::Obj) throw std::runtime_error("not an object");
        if (root.has("leave_m")) leave_m_ = float(root.number("leave_m"));
        if (root.has("talk_m")) talk_m_ = float(root.number("talk_m"));
        if (leave_m_ <= 0.0f || talk_m_ <= 0.0f) throw std::runtime_error("leave_m and talk_m > 0");
        const jsonlite::Value& cv = root.at("conversations");
        if (cv.type != jsonlite::Value::Obj) throw std::runtime_error("'conversations' is an object keyed by id");
        for (const auto& e : cv.obj) {
            if (!e.first.empty() && e.first[0] == '_') continue;   // a comment
            const jsonlite::Value& r = e.second;
            if (r.type != jsonlite::Value::Obj) throw std::runtime_error(e.first + ": a conversation is an object");
            Conversation c;
            c.id = e.first;
            c.speaker = r.string("speaker");
            if (c.speaker.empty()) throw std::runtime_error(c.id + ": no speaker");
            for (const jsonlite::Value& l : r.array("lines")) {
                if (l.type != jsonlite::Value::String || l.str.empty())
                    throw std::runtime_error(c.id + ": a line is a non-empty string");
                if (l.str.find('\n') != std::string::npos || l.str.find('\r') != std::string::npos)
                    throw std::runtime_error(c.id + ": a line may not hold a newline");
                c.lines.push_back(l.str);
            }
            if (c.lines.empty()) throw std::runtime_error(c.id + ": no lines");
            rows_.push_back(c);
        }
        if (root.has("npcs")) {
            const jsonlite::Value& nv = root.at("npcs");
            if (nv.type != jsonlite::Value::Obj) throw std::runtime_error("'npcs' is an object keyed by creature kind");
            for (const auto& e : nv.obj) {
                if (!e.first.empty() && e.first[0] == '_') continue;
                const jsonlite::Value& r = e.second;
                if (r.type != jsonlite::Value::Obj) throw std::runtime_error(e.first + ": an npc row is an object");
                if (creature_kinds) {
                    bool found = false;
                    for (const std::string& k : *creature_kinds) found = found || k == e.first;
                    if (!found) throw std::runtime_error("npc '" + e.first + "' is not a kind in creatures.json");
                }
                if (r.has("earned_by"))
                    for (const jsonlite::Value& it : r.array("earned_by")) {
                        if (it.type != jsonlite::Value::String)
                            throw std::runtime_error(e.first + ": earned_by is a list of item ids");
                        if (items && items->find(it.str) < 0)
                            throw std::runtime_error(e.first + ": earned_by '" + it.str +
                                                     "', which items.json does not list");
                    }
                for (const char* key : {"rebuke", "first", "again", "show", "memory", "after", "caged", "freed", "teach", "waiting", "home"})
                    if (r.has(key) && !find(r.string(key)))
                        throw std::runtime_error(e.first + ": " + key + " names no conversation '" + r.string(key) + "'");
            }
            npcs_ = nv;
        }
    } catch (const std::exception& ex) {
        clear();
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    return true;
}

const Conversation* DialogueTable::find(const std::string& id) const {
    for (const Conversation& c : rows_)
        if (c.id == id) return &c;
    return nullptr;
}

const jsonlite::Value* DialogueTable::npc(const std::string& kind) const {
    if (npcs_.type != jsonlite::Value::Obj) return nullptr;
    auto it = npcs_.obj.find(kind);
    return it == npcs_.obj.end() ? nullptr : &it->second;
}

}  // namespace progress
}  // namespace engine

// ---------------------------------------------------------------------------
// What has happened in a WORLD (ADR-015 decision 8): bosses killed, the
// breach, tablets read, offerings made -- whatever progression.lua decides
// to remember. A flat map from a key to a number, a string or a boolean,
// written by the script through `world_state.set` and saved on the WORLD
// side of decision 10's split (world_state.txt in the world's folder), so
// it belongs to the seed and never travels with a character.
//
// THE ENGINE GIVES NO KEY A MEANING. It is the creature records' rule one
// level up: C++ keeps the record and says nothing about what is in it, so a
// rule that wants a new fact is a new key in Lua and not a new field here.
// The field function never reads it either (invariant 5): the breach reaches
// the ground through the edit overlay, as a dig does.
//
// Text, anchored to the field id like every other world file, and refused
// for another world. A key is one word (no whitespace, at most 96 bytes) so
// a line is `<type> <key> <value>`; a string value runs to the end of the
// line and so may not hold a newline -- `set` refuses rather than mangles.
// ---------------------------------------------------------------------------
#ifndef ENGINE_PROGRESS_WORLD_STATE_H
#define ENGINE_PROGRESS_WORLD_STATE_H

#include <cstdint>
#include <map>
#include <string>

namespace engine {
namespace progress {

class WorldState {
public:
    struct Value {
        enum Type { Number, String, Bool } type = Number;
        double num = 0.0;
        std::string str;
        bool b = false;
    };

    void clear() { v_.clear(); ++generation_; }
    const Value* get(const std::string& key) const;
    // False (and nothing changes) for a key that is not one word, or a
    // string with a newline in it.
    bool set(const std::string& key, const Value& v);
    bool erase(const std::string& key);
    const std::map<std::string, Value>& all() const { return v_; }
    size_t size() const { return v_.size(); }
    // Bumped by every change: what a test (or a dirty flag) compares.
    uint64_t generation() const { return generation_; }

    static bool valid_key(const std::string& key);

    bool save(const char* path, uint32_t field_id, std::string& error) const;
    // A missing file is "nothing has happened here yet": true, empty. A file
    // from another world is refused and `mismatch` set; the old state stays.
    bool load(const char* path, uint32_t field_id, std::string& error, bool& mismatch);

private:
    std::map<std::string, Value> v_;
    uint64_t generation_ = 0;
};

}  // namespace progress
}  // namespace engine

#endif

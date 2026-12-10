#include "engine/progress/world_state.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace engine {
namespace progress {

bool WorldState::valid_key(const std::string& key) {
    if (key.empty() || key.size() > 96) return false;
    for (char c : key)
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\0') return false;
    return true;
}

const WorldState::Value* WorldState::get(const std::string& key) const {
    const auto it = v_.find(key);
    return it == v_.end() ? nullptr : &it->second;
}

bool WorldState::set(const std::string& key, const Value& v) {
    if (!valid_key(key)) return false;
    if (v.type == Value::String && v.str.find_first_of("\r\n") != std::string::npos) return false;
    v_[key] = v;
    ++generation_;
    return true;
}

bool WorldState::erase(const std::string& key) {
    if (!v_.erase(key)) return false;
    ++generation_;
    return true;
}

bool WorldState::save(const char* path, uint32_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "w");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    std::fprintf(f, "world_state 1\nfield %08x\n", field_id);
    for (const auto& kv : v_) {
        const Value& v = kv.second;
        if (v.type == Value::Number) std::fprintf(f, "n %s %.17g\n", kv.first.c_str(), v.num);
        else if (v.type == Value::Bool) std::fprintf(f, "b %s %d\n", kv.first.c_str(), v.b ? 1 : 0);
        else std::fprintf(f, "s %s %s\n", kv.first.c_str(), v.str.c_str());
    }
    std::fclose(f);
    return true;
}

bool WorldState::load(const char* path, uint32_t field_id, std::string& error, bool& mismatch) {
    mismatch = false;
    FILE* f = std::fopen(path, "r");
    if (!f) {
        // Nothing has happened in this world yet, which is not an error.
        v_.clear();
        ++generation_;
        return true;
    }
    char line[4096];
    unsigned int fid = 0;
    if (!std::fgets(line, sizeof line, f) || std::strncmp(line, "world_state 1", 13) != 0 ||
        !std::fgets(line, sizeof line, f) || std::sscanf(line, "field %x", &fid) != 1) {
        std::fclose(f);
        error = std::string(path) + " is not a world state";
        return false;
    }
    if (uint32_t(fid) != field_id) {
        std::fclose(f);
        mismatch = true;
        error = std::string(path) + " belongs to another world";
        return false;
    }
    std::map<std::string, Value> next;
    while (std::fgets(line, sizeof line, f)) {
        char type[4] = "", key[128] = "";
        int used = 0;
        if (std::sscanf(line, "%3s %127s %n", type, key, &used) < 2 || used <= 0) continue;
        std::string rest = line + used;
        while (!rest.empty() && (rest.back() == '\n' || rest.back() == '\r')) rest.pop_back();
        Value v;
        if (type[0] == 'n') { v.type = Value::Number; v.num = std::strtod(rest.c_str(), nullptr); }
        else if (type[0] == 'b') { v.type = Value::Bool; v.b = std::atoi(rest.c_str()) != 0; }
        else if (type[0] == 's') { v.type = Value::String; v.str = rest; }
        else continue;
        next[key] = v;
    }
    std::fclose(f);
    v_.swap(next);
    ++generation_;
    return true;
}

}  // namespace progress
}  // namespace engine

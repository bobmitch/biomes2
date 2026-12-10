#include "engine/save/saves.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

namespace engine {
namespace saves {

std::string clean_name(const std::string& name) {
    std::string out;
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-';
        out += ok ? c : '_';
    }
    if (out.size() > 64) out.resize(64);
    return out.empty() ? std::string("default") : out;
}

std::string characters_dir() { return "build/saves/characters"; }
std::string worlds_dir() { return "build/saves/worlds"; }
std::string character_path(const std::string& name) { return characters_dir() + "/" + clean_name(name) + ".txt"; }
std::string world_dir(const std::string& name) { return worlds_dir() + "/" + clean_name(name); }

static bool is_dir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFDIR) != 0;
}

bool file_exists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && (st.st_mode & S_IFREG) != 0;
}

bool make_dirs(const std::string& path) {
    if (path.empty() || is_dir(path)) return true;
    std::string acc;
    for (size_t i = 0; i <= path.size(); ++i) {
        const char c = i < path.size() ? path[i] : '/';
        if ((c == '/' || c == '\\') && !acc.empty() && !is_dir(acc)) {
#ifdef _WIN32
            _mkdir(acc.c_str());
#else
            mkdir(acc.c_str(), 0755);
#endif
        }
        if (i < path.size()) acc += path[i];
    }
    return is_dir(path);
}

bool write_world_meta(const std::string& dir, const WorldMeta& m, std::string& error) {
    const std::string p = dir + "/world.txt";
    FILE* f = std::fopen(p.c_str(), "w");
    if (!f) { error = "cannot write " + p; return false; }
    std::fprintf(f, "world 1\n");
    std::fprintf(f, "name %s\n", m.name.c_str());
    std::fprintf(f, "seed %llu\n", static_cast<unsigned long long>(m.seed));
    std::fprintf(f, "generator %d\n", m.generator);
    std::fprintf(f, "field %08x\n", m.field_id);
    if (m.has_clock) std::fprintf(f, "clock %.3f\n", m.clock);
    std::fclose(f);
    return true;
}

bool read_world_meta(const std::string& dir, WorldMeta& m, std::string& error) {
    const std::string p = dir + "/world.txt";
    FILE* f = std::fopen(p.c_str(), "r");
    if (!f) { error = "no " + p; return false; }
    char line[512];
    if (!std::fgets(line, sizeof line, f) || std::strncmp(line, "world 1", 7) != 0) {
        std::fclose(f);
        error = p + " is not a world";
        return false;
    }
    m = WorldMeta();
    bool have_field = false;
    while (std::fgets(line, sizeof line, f)) {
        char key[32] = "";
        int used = 0;
        if (std::sscanf(line, "%31s %n", key, &used) < 1) continue;
        std::string rest = line + used;
        while (!rest.empty() && (rest.back() == '\n' || rest.back() == '\r')) rest.pop_back();
        const std::string k = key;
        if (k == "name") m.name = rest;
        else if (k == "seed") m.seed = std::strtoull(rest.c_str(), nullptr, 10);
        else if (k == "generator") m.generator = std::atoi(rest.c_str());
        else if (k == "field") { m.field_id = uint32_t(std::strtoul(rest.c_str(), nullptr, 16)); have_field = true; }
        else if (k == "clock") { m.clock = std::strtod(rest.c_str(), nullptr); m.has_clock = true; }
    }
    std::fclose(f);
    if (!have_field) { error = p + " names no field id"; return false; }
    return true;
}

}  // namespace saves
}  // namespace engine

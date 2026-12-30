#include "engine/save/saves.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <system_error>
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

static std::string& root_ref() {
    static std::string r = "build/saves";
    return r;
}
void set_root(const std::string& dir) { root_ref() = dir; }
const std::string& root() { return root_ref(); }
std::string characters_dir() { return root() + "/characters"; }
std::string worlds_dir() { return root() + "/worlds"; }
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

namespace fs = std::filesystem;

static int64_t mtime_of(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 ? int64_t(st.st_mtime) : 0;
}

bool path_exists(const std::string& path) {
    std::error_code ec;
    return fs::exists(fs::u8path(path), ec);
}

std::vector<WorldEntry> list_worlds(int generator_now) {
    std::vector<WorldEntry> out;
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(worlds_dir()), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const std::string name = it->path().filename().u8string();
        if (name.find('.') != std::string::npos) continue;
        WorldEntry e;
        e.name = name;
        const std::string dir = world_dir(name);
        std::string err;
        e.readable = read_world_meta(dir, e.meta, err);
        e.modified = mtime_of(dir + "/world.txt");
        if (!e.readable) {
            e.why = "not a world save";
        } else if (e.meta.generator != generator_now) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "made by world generator v%d; this build is v%d", e.meta.generator,
                          generator_now);
            e.why = buf;
        } else {
            e.current = true;
        }
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const WorldEntry& a, const WorldEntry& b) {
        return a.modified != b.modified ? a.modified > b.modified : a.name < b.name;
    });
    return out;
}

std::vector<CharacterEntry> list_characters() {
    std::vector<CharacterEntry> out;
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(characters_dir()), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path p = it->path();
        if (p.extension().u8string() != ".txt") continue;
        const std::string name = p.stem().u8string();
        if (name.find('.') != std::string::npos) continue;
        CharacterEntry e;
        e.name = name;
        e.modified = mtime_of(p.u8string());
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const CharacterEntry& a, const CharacterEntry& b) {
        return a.modified != b.modified ? a.modified > b.modified : a.name < b.name;
    });
    return out;
}

static std::string last_path() { return root() + "/last.txt"; }

LastSession read_last_session() {
    LastSession s;
    FILE* f = std::fopen(last_path().c_str(), "r");
    if (!f) return s;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char key[32] = "", val[128] = "";
        if (std::sscanf(line, "%31s %127s", key, val) != 2) continue;
        if (std::strcmp(key, "world") == 0) s.world = clean_name(val);
        else if (std::strcmp(key, "character") == 0) s.character = clean_name(val);
    }
    std::fclose(f);
    return s;
}

void write_last_session(const LastSession& s) {
    make_dirs(root());
    if (FILE* f = std::fopen(last_path().c_str(), "w")) {
        std::fprintf(f, "world %s\ncharacter %s\n", clean_name(s.world).c_str(), clean_name(s.character).c_str());
        std::fclose(f);
    }
}

static std::string last_join_path() { return root() + "/last_join.txt"; }

LastJoin read_last_join() {
    LastJoin s;
    FILE* f = std::fopen(last_join_path().c_str(), "r");
    if (!f) return s;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char key[32] = "", val[128] = "";
        if (std::sscanf(line, "%31s %127[^\r\n]", key, val) != 2) continue;
        if (std::strcmp(key, "password") == 0) s.password = val;
        else if (std::strcmp(key, "address") == 0) s.address = val;
        else if (std::strcmp(key, "character") == 0) s.character = clean_name(val);
    }
    std::fclose(f);
    return s;
}

void write_last_join(const LastJoin& s) {
    make_dirs(root());
    if (FILE* f = std::fopen(last_join_path().c_str(), "w")) {
        std::fprintf(f, "address %s\ncharacter %s\npassword %s\n", s.address.c_str(), clean_name(s.character).c_str(), s.password.c_str());
        std::fclose(f);
    }
}

std::string saving_dir(const std::string& dir) { return dir + ".saving"; }

bool commit_dir(const std::string& tmp, const std::string& dir, std::string& error) {
    std::error_code ec;
    const fs::path t = fs::u8path(tmp), d = fs::u8path(dir), old = fs::u8path(dir + ".old");
    if (fs::exists(d, ec)) {
        fs::remove_all(old, ec);
        ec.clear();
        fs::rename(d, old, ec);
        if (ec) { error = "cannot move " + dir + " aside: " + ec.message(); return false; }
    }
    fs::rename(t, d, ec);
    if (ec) {
        // Put the old one back rather than leave no world at all.
        std::error_code ec2;
        if (fs::exists(old, ec2)) fs::rename(old, d, ec2);
        error = "cannot move " + tmp + " into place: " + ec.message();
        return false;
    }
    return true;
}

bool commit_file(const std::string& tmp, const std::string& path, std::string& error) {
    std::error_code ec;
    const fs::path p = fs::u8path(path), old = fs::u8path(path + ".old");
    if (fs::exists(p, ec)) {
        fs::remove(old, ec);
        ec.clear();
        fs::copy_file(p, old, fs::copy_options::overwrite_existing, ec);
        ec.clear();
    }
    fs::rename(fs::u8path(tmp), p, ec);   // replaces an existing file
    if (ec) { error = "cannot move " + tmp + " into place: " + ec.message(); return false; }
    return true;
}

bool rename_path(const std::string& from, const std::string& to, std::string& error) {
    std::error_code ec;
    if (fs::exists(fs::u8path(to), ec)) { error = to + " already exists"; return false; }
    fs::rename(fs::u8path(from), fs::u8path(to), ec);
    if (ec) { error = "cannot rename " + from + ": " + ec.message(); return false; }
    return true;
}

static std::string& log_ref() { static std::string d = "build"; return d; }
void set_log_dir(const std::string& dir) { log_ref() = dir; }
std::string log_path(const std::string& name) { return log_ref() + "/" + name; }
void log_line(const std::string& name, const std::string& line) {
    const std::string p = log_path(name);
    FILE* f = std::fopen(p.c_str(), "a");
    if (!f) return;
    std::fseek(f, 0, SEEK_END);
    if (std::ftell(f) > 1024 * 1024) {
        std::fclose(f);
        std::remove((p + ".old").c_str());
        std::rename(p.c_str(), (p + ".old").c_str());
        if (!(f = std::fopen(p.c_str(), "a"))) return;
    }
    std::fprintf(f, "%s\n", line.c_str());
    std::fclose(f);
}

std::string format_time(int64_t t) {
    if (t <= 0) return "-";
    const std::time_t tt = std::time_t(t);
    std::tm lt = {};
#ifdef _WIN32
    localtime_s(&lt, &tt);
#else
    localtime_r(&tt, &lt);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &lt);
    return buf;
}

bool trash_path(const std::string& path, std::string& error) {
    std::error_code ec;
    const fs::path src = fs::u8path(path);
    if (!fs::exists(src, ec)) { error = "no " + path; return false; }
    make_dirs(root() + "/trash");
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::tm lt = {};
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &lt);
    fs::path dst = fs::u8path(root() + "/trash/" + std::string(stamp) + "-" + src.filename().u8string());
    for (int n = 2; fs::exists(dst, ec); ++n)
        dst = fs::u8path(root() + "/trash/" + std::string(stamp) + "-" + std::to_string(n) + "-" +
                         src.filename().u8string());
    fs::rename(src, dst, ec);
    if (ec) { error = "cannot move " + path + " to the trash: " + ec.message(); return false; }
    return true;
}

}  // namespace saves
}  // namespace engine

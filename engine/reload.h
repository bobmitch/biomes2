#pragma once
// ---------------------------------------------------------------------------
// WHAT CHANGED ON DISK (ADR-015 phase 0).
//
// The reload key is one key for every data file and every script, but the
// five tables cost wildly different things to swap -- recipes.json is a
// parse, pieces.json is a GPU flush, a mesh rebuild and a re-trace of every
// wall standing. Paying for all of it on every press would make the key
// something you think twice about, and a key you think twice about is not a
// key you use while tuning a number.
//
// So the press asks each watched file whether it has MOVED since the last
// one, and reloads only those. A file that has never been seen counts as
// moved, so the first press after a start reloads everything -- which is
// also what makes `--reload-test` able to drive a reload without editing
// anything (`touch_all`).
//
// Modification time AND size: a file written twice inside the clock's own
// resolution keeps its stamp, and an edit that changes the length is the
// common case. Neither catches an edit that keeps both, which no editor
// does by accident; `touch_all` is the escape for the one that does.
//
// No globals, no engine types, nothing to mock: this is the half of the
// reload that a test can drive on files it writes itself.
// ---------------------------------------------------------------------------
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>

namespace engine {

class FileWatch {
public:
    // Watch `path` under `key` -- the caller's own name for whatever it
    // reloads, which is what `moved` is asked about. Several paths may
    // share a key (the scripts' folder is one reload).
    void watch(const std::string& key, const std::string& path) {
        Entry e;
        e.key = key;
        e.path = path;
        e_.push_back(e);
    }

    // Has any file under `key` moved since the last `accept`? A path that
    // does not exist reads as unmoved: a missing optional file is not an
    // edit, and the loader is what says a required one is missing.
    bool moved(const std::string& key) const {
        for (const Entry& e : e_)
            if (e.key == key && stamp_of(e.path) != e.stamp) return true;
        return false;
    }

    // Take the current stamps for `key`: it has been reloaded (or the
    // reload was refused and we do not want to retry it every press until
    // the file moves again -- a broken file is reported ONCE).
    void accept(const std::string& key) {
        for (Entry& e : e_)
            if (e.key == key) e.stamp = stamp_of(e.path);
    }

    // Everything reads as moved: the first press, and `--reload-test`,
    // which reloads tables it has not edited.
    void touch_all() {
        for (Entry& e : e_) e.stamp = std::string();
    }

    // Every key that has moved, in the order they were watched, each once.
    std::vector<std::string> moved_keys() const {
        std::vector<std::string> out;
        for (const Entry& e : e_) {
            if (stamp_of(e.path) == e.stamp) continue;
            bool had = false;
            for (const std::string& k : out)
                if (k == e.key) { had = true; break; }
            if (!had) out.push_back(e.key);
        }
        return out;
    }

private:
    struct Entry {
        std::string key, path, stamp;
    };
    // "" for a file that is not there, which can never equal a real stamp.
    static std::string stamp_of(const std::string& path) {
        struct _stat64 st;
        if (_stat64(path.c_str(), &st) != 0) return std::string();
        char b[64];
        std::snprintf(b, sizeof b, "%lld:%lld", (long long)st.st_mtime, (long long)st.st_size);
        return b;
    }
    std::vector<Entry> e_;
};

}  // namespace engine

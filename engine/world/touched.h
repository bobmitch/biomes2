// What has changed in a store since somebody last asked, by id (docs/adr-036-
// multiplayer.md phase 3): the store notes it where it writes, and the feed that
// tells the players takes it (server/feed.h). It says only WHICH: what the thing is
// like now is read when it is sent, so one changed ten times is sent once.
// Nobody asking, as when somebody plays alone, it does not grow: past kMost it is
// simply everything.
#ifndef ENGINE_WORLD_TOUCHED_H
#define ENGINE_WORLD_TOUCHED_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine {

class Touched {
public:
    static const size_t kMost = 4096;
    void note(uint64_t id) {
        if (all_ || (!ids_.empty() && ids_.back() == id)) return;
        if (ids_.size() >= kMost) { everything(); return; }
        ids_.push_back(id);
    }
    void everything() { all_ = true; ids_.clear(); }       // loaded, or cleared
    bool any() const { return all_ || !ids_.empty(); }
    // Hands it over and begins again: true if it is everything there is.
    bool take(std::vector<uint64_t>& out) {
        out.clear();
        out.swap(ids_);
        const bool all = all_;
        all_ = false;
        return all;
    }

private:
    std::vector<uint64_t> ids_;
    bool all_ = false;
};

}  // namespace engine

#endif

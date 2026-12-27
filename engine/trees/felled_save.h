// ---------------------------------------------------------------------------
// Which trees a world's trees.bin says are down, and nothing more: the ids of
// its stumps. TreeFelling reads the whole file -- the stumps, and the logs as
// they lie -- but it measures them by the models trees are drawn with, so a
// server, which has none, reads this much (ADR-036 phase 3).
// ---------------------------------------------------------------------------
#ifndef ENGINE_TREES_FELLED_SAVE_H
#define ENGINE_TREES_FELLED_SAVE_H

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace engine {

// trees.bin's header: these two, the field id, the stumps, the pieces.
const uint32_t kTreeSaveMagic = 0x45455254u;   // "TREE"
const uint32_t kTreeSaveFormat = 3u;           // 1: logs. 2: unused. 3: stumps and pieces.

// `ids` gets the felled trees'. False with `error` if the file is not there,
// is not one, or is another world's.
inline bool read_felled(const char* path, uint32_t field_id, std::vector<uint32_t>& ids, std::string& error) {
    ids.clear();
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("could not open ") + path; return false; }
    uint32_t head[5] = {};
    bool ok = std::fread(head, 4, 5, f) == 5 && head[0] == kTreeSaveMagic && head[1] == kTreeSaveFormat;
    if (!ok) error = std::string("not a tree save: ") + path;
    if (ok && head[2] != field_id) { error = "tree save is for a different world"; ok = false; }
    for (uint32_t i = 0; ok && i < head[3]; ++i) {
        uint32_t stump[10];   // id, model, scale, base[3], rot[4]
        if (std::fread(stump, 4, 10, f) != 10) { error = "truncated tree save"; ok = false; break; }
        ids.push_back(stump[0]);
    }
    std::fclose(f);
    return ok;
}

}  // namespace engine

#endif  // ENGINE_TREES_FELLED_SAVE_H

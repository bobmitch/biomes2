#pragma once
// ---------------------------------------------------------------------------
// Where the player has been (ADR-016 decision 2): the map shows only that.
//
// One byte a texel on the map's own grid (2048^2, world-aligned like the
// paint), 0 unseen to 255 seen, so it is uploaded as it stands as an R8
// texture and the draw pass filters its edge for free. A texel is revealed
// when the player stands within `radius` of it -- a FIXED radius, with no
// bonus for height (decided 2026-12-10): the exploration fog exists so that
// a summit does not show the island, and a map that revealed more from one
// would be the same leak by another route. The edge fades over `fade`, and
// a reveal only ever RAISES a texel.
//
// It belongs to the CHARACTER, keyed by the world's field id (ADR-015
// decision 10): saved beside the character's text file, one small file per
// world, run-length encoded (an explored area is a few blobs). Loading a
// world the character has never seen leaves it empty, and the other
// worlds' files are not touched.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>

namespace engine {
namespace map {

class ExploredMask {
public:
    void init(int size, float extent);   // clears
    int size() const { return n_; }
    float extent() const { return extent_; }
    const uint8_t* data() const { return v_.data(); }

    void clear();                        // nothing seen; all dirty
    void fill();                         // everything seen (reveal_all, --map-reveal); all dirty
    // Reveals round a world point. Returns true if any texel rose.
    bool reveal(float x, float z, float radius, float fade);
    // 0..1 at a world point (the texel's value; outside the image 0).
    float at(float x, float z) const;
    // Share of the disc's texels at all seen (for reports).
    double seen_share(float disc_radius) const;

    // The texels changed since the last take, as a rect [i0, i1) x [j0, j1).
    bool take_dirty(int& i0, int& j0, int& i1, int& j1);

    // Files: `dir` is the character's mask folder, the file is named by the
    // field id. A missing file loads as empty and says true; a file for
    // another field id or another size is refused.
    bool save(const std::string& dir, uint32_t field_id, std::string& error) const;
    bool load(const std::string& dir, uint32_t field_id, std::string& error);
    static std::string file_for(const std::string& dir, uint32_t field_id);

private:
    void dirty(int i0, int j0, int i1, int j1);
    int n_ = 0;
    float extent_ = 0.0f;
    std::vector<uint8_t> v_;
    bool dirty_ = false;
    int d0i_ = 0, d0j_ = 0, d1i_ = 0, d1j_ = 0;
};

// Where a character's masks live: "build/saves/characters/player.txt" ->
// "build/saves/characters/player.explored".
std::string explored_dir_for(const std::string& character_path);

}  // namespace map
}  // namespace engine

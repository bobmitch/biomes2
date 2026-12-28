// ---------------------------------------------------------------------------
// A terrain chunk's name, and the grid of heights one carries to physics.
// Apart from the streamer and the mesher because physics needs these and
// nothing else of theirs, and physics is linked by a server with no graphics
// (ADR-036).
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHUNK_KEY_H
#define ENGINE_CHUNK_KEY_H

#include <cstddef>
#include <cstdint>

namespace engine {

// Corners a side of a chunk's grid, its ghost layer included: 32 owned cells
// and one more (chunk_mesher.h says why).
static const unsigned kChunkCorners = 34;

// One height sample per corner of the chunk, ghost layer included, so
// neighbouring shapes overlap by a cell instead of leaving a seam a character
// could fall through.
static const unsigned kHeightGrid = kChunkCorners;
static const unsigned kHeightSamples = kHeightGrid * kHeightGrid;

struct ChunkKey {
    int x, y, z, lod;
    bool operator==(const ChunkKey& o) const {
        return x == o.x && y == o.y && z == o.z && lod == o.lod;
    }
};

struct ChunkKeyHash {
    size_t operator()(const ChunkKey& k) const {
        uint64_t h = 1469598103934665603ull;
        const int v[4] = {k.x, k.y, k.z, k.lod};
        for (int i = 0; i < 4; ++i) {
            h ^= static_cast<uint64_t>(static_cast<uint32_t>(v[i]));
            h *= 1099511628211ull;
        }
        return static_cast<size_t>(h);
    }
};

}  // namespace engine

#endif  // ENGINE_CHUNK_KEY_H

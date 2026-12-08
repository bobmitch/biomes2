// ---------------------------------------------------------------------------
// GPU surface nets into a shared pool.
//
// B2 gave one chunk its own buffers. That does not scale: a resident world is
// hundreds of chunks, and sizing each one for its worst case would spend
// gigabytes on mostly-empty space. Instead there is one vertex buffer and one
// index buffer divided into fixed slots, and a chunk owns a slot while it is
// resident.
//
// Fixed slots rather than a suballocator, on purpose. Chunks come and go
// constantly as the camera moves and a variable-size allocator would fragment;
// a slot is either free or it is not. The cost is the headroom in each slot,
// and the overflow count reports when that headroom was not enough.
//
// Indices are stored SLOT-RELATIVE and the draw's BaseVertexLocation rebases
// them, so a chunk can be meshed into any slot without rewriting its indices.
//
// The counts never come back to the CPU on the draw path. One indirect
// argument entry per slot means the entire resident world is a single
// ExecuteIndirect, and adding a chunk never adds a stall.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHUNK_MESHER_H
#define ENGINE_CHUNK_MESHER_H

#include "engine/field/world_gpu.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace engine {

using Microsoft::WRL::ComPtr;

// A chunk owns 32 cells, so chunk origins are 32 voxels apart at every level.
// It meshes 33: one ghost layer on the high side, so the quad joining it to
// its neighbour exists. See the note in surface_nets.hlsl -- without it every
// chunk boundary is a one-cell crack, which at LOD 4 is eight metres of sky.
//
// The extra layer costs 34^3 = 39,304 field samples per chunk rather than the
// 33^3 = 35,937 the design document budgets. 33^3 is exactly the corners of 32
// cells with nothing spare, so the apron the doc mentions was never actually
// paid for.
static const UINT kChunkOwnedCells = 32;

// How deep the skirt curtain reaches into the solid, in voxels. Two, because
// the coarser neighbour's voxel is twice this one's and the harness bounds
// LOD disagreement at one coarse voxel. Plumbed through ChunkConstants rather
// than written twice.
static const float kSkirtVoxels = 2.0f;
static const UINT kChunkCells      = 33;
static const UINT kChunkCorners    = 34;

// A dense LOD-0 terrain chunk measured 1797 vertices and 10,056 indices at B2.
// A slot is sized at roughly 1.7x that, not at the theoretical worst case of
// one vertex per cell (32,768), which no surface reaches: a chunk holds a
// sheet through a volume, not a solid. Overflow is counted rather than assumed
// away.
// 1536. 768 ran dry on rough ground: --shot --slot-report over the hillside
// at (2420, 3390) held geometry in all 768 with 96 chunks still queued --
// holes -- and LOD swaps hold up to ~230 more while they cross-fade. The pool
// is ~450 MB at these caps against a 20 GB card; a variable-size allocator
// would recover the ~65% of each slot a typical chunk leaves empty, and is
// the thing to build if memory ever matters.
static const UINT kSlots        = 1536;
// 6144. The skirt adds a second vertex for every border cell the surface
// crosses (~130-260 a chunk), and the rough hillside's heaviest chunk wanted
// 5250 against the 4608 before this -- 4 chunks over the cap, which is
// dropped geometry. 6144 is 17% over the worst seen. Must stay under 65536:
// cs_vertices packs the surface and skirt indices into 16 bits each, and
// slot_caps packs the caps (36864 indices).
static const UINT kSlotVertices = 6144;
// Six per vertex, not a round number. A closed quad surface has about as many
// quads as vertices -- each quad owns four, each vertex is shared by four --
// so the index count tracks the vertex count at 6 per vertex, and a cap that
// does not keep that ratio overflows on geometry the vertex cap was happy
// with. Measured at 5.7 on the worst chunk of a flight, which wanted 19578
// indices against the old 16384 and silently lost the rest. Four chunks of a
// 15 s flight came out with holes in them.
static const UINT kSlotIndices  = kSlotVertices * 6;   // 36864

struct MeshVertex {
    float pos[3];
    float nrm[3];
};

// The edit overlay's pool. 2048 bricks of 16^3 is 32 MB of density and a
// megabyte of mask -- the "few tens of megabytes" the design document expects
// a heavily played world to need, and the figure a DAG would have to beat
// before it earns its complexity. 1024 until ADR-015's crater spike: a 100 m
// breach takes 561 slots on its own (--crater-test), half the old pool,
// with every dig the player has made in view competing for the rest.
static const UINT kMaxBricks = 2048;
static const UINT kBrickVoxelsGpu = 16 * 16 * 16;
static const UINT kBrickMaskWordsGpu = kBrickVoxelsGpu / 32;
// Per-dispatch brick lists, one run per chunk meshed this frame.
static const UINT kMaxBrickHeaders = 4096;
// Comfortably above what a burst of edits needs in one frame. The limit is
// still real, so record_brick_upload reports when it is hit rather than
// pretending the copy happened.
static const UINT kBrickUploadsPerFrame = 64;

// One height sample per corner of the chunk, ghost layer included, so
// neighbouring shapes overlap by a cell instead of leaving a seam a character
// could fall through.
static const UINT kHeightGrid = kChunkCorners;          // 34
static const UINT kHeightSamples = kHeightGrid * kHeightGrid;

// Three staging buffers, the design's figure. Written in frame N, read at the
// start of frame N+2: with two frames in flight the CPU has already waited on
// frame N's fence by then, so the map never blocks.
static const UINT kReadbackRing = 3;
// The most chunks the frame loop will mesh in one frame (the adaptive budget's
// ceiling, see Renderer). The readback below MUST be at least this: a chunk
// meshed past its capacity never has its heights read back, so physics never
// gets it -- and an empty chunk is only noticed through that same readback,
// so its slot is never given back and the pool slowly fills with air.
static const UINT kMeshBudgetMax = 48;
static const UINT kReadbackChunksPerFrame = kMeshBudgetMax;

// Mesh readback for the chunks a heightfield cannot represent. Two a frame,
// because one chunk's triangles are 163 KB against a height patch's 4.6 KB
// and only about one chunk in a hundred needs them.
static const UINT kMeshChunksPerFrame = 2;
static const UINT kMeshVertexBytes = kSlotVertices * sizeof(MeshVertex);
static const UINT kMeshIndexBytes = kSlotIndices * 4;
static const UINT kMeshChunkBytes = kMeshVertexBytes + kMeshIndexBytes;

// One chunk's heights, as handed to physics.
struct HeightPatch {
    UINT  slot;
    float origin[3];     // world position of sample (0,0)
    float voxel;         // metres between samples
    float h[kHeightSamples];
};

class ChunkMesher {
public:
    // timestamp_freq comes from the command queue the work will run on: ticks
    // are per-queue, so there is no device-wide answer to ask for.
    bool init(ID3D12Device* device, UINT64 timestamp_freq, std::string& error);

    // The seed whose world the kernel evaluates. Static for the run: a
    // different seed is a different world, not a different frame.
    void set_world(const WorldGpu* w) { world_ = w; }
    bool reload_shaders(ID3D12Device* device, std::string& error);

    // Mesh one chunk into one slot. The scratch buffers are shared, so these
    // serialise against each other -- see the barriers in the implementation.
    void record_mesh(ID3D12GraphicsCommandList* cmd, UINT slot,
                     const float origin[3], float voxel,
                     UINT brick_first, UINT brick_count);

    // Reset the per-frame header cursor. The lists are rebuilt every frame
    // because which bricks a chunk overlaps is cheap to recompute and stale
    // entries would point at slots that have since been reused.
    //
    // `ring` is the frame's slot among those in flight: the header table and
    // the brick staging are upload heaps the GPU reads when the frame RUNS,
    // so each frame in flight has its own half. They were one buffer: a dig
    // burst that spilled uploads into the next frame had that frame's CPU
    // overwrite the staging and headers the previous one had not executed
    // yet -- bricks copied into the wrong pool slots, marked uploaded, and
    // never corrected; dug ground drawn as if never dug.
    void begin_frame_bricks(UINT ring);
    // Append one chunk's brick list; returns where it starts. The caller
    // checks brick_header_room() first: past it this returns 0, and a chunk
    // given 0 reads the first chunk's bricks as its own.
    UINT push_brick_headers(const int* origins, const UINT* slots, UINT n);
    UINT brick_header_room() const { return kMaxBrickHeaders - brick_hdr_cursor_; }
    static const UINT kBrickRings = 2;   // frames in flight (renderer.h kFrameCount)
    // Copy one brick's contents into the pool.
    // False when this frame has no staging room left: the caller must NOT
    // record the brick as uploaded, or the pool keeps stale contents that
    // nothing will ever correct.
    bool record_brick_upload(ID3D12GraphicsCommandList* cmd, UINT slot,
                             const float* density, const UINT* mask);
    UINT bricks_uploaded_this_frame() const { return brick_uploads_; }
    // Zero a slot's draw arguments. An all-zero indirect draw is skipped.
    void record_retire(ID3D12GraphicsCommandList* cmd, UINT slot);

    // The pool is written by compute and read by the draw every frame, so it
    // changes state twice a frame.
    void record_to_draw(ID3D12GraphicsCommandList* cmd);
    void record_to_compute(ID3D12GraphicsCommandList* cmd);

    // Copies the per-slot counters for the heads-up display. Read a frame or
    // two stale on purpose rather than waited on: a stall here would be a
    // stall in the very thing B3 is measuring.
    void record_counter_copy(ID3D12GraphicsCommandList* cmd);
    // `peak_*` are the RAW counters, which the kernel keeps incrementing
    // after it stops writing -- so they say what a chunk actually needed,
    // not what it got. That is the number to size the slot from; without
    // it an overflow only says "some geometry was dropped".
    void read_counts(UINT& vertices, UINT& indices, UINT& slots_overflowed,
                     UINT& peak_vertices, UINT& peak_indices);
    UINT slot_vertex_count(UINT slot);
    // The indirect arguments as the kernel actually wrote them. Debug only.
    void read_draw_args(UINT first, UINT count, std::vector<UINT>& out);

    // The meshed vertices, on the CPU. For checking the mesh against the field
    // it came from -- not a path anything in the frame uses.
    void record_vertex_copy(ID3D12GraphicsCommandList* cmd);
    bool read_vertices(UINT slot, UINT count, std::vector<MeshVertex>& out);

    // Copy the heights of the chunks meshed this frame into one staging
    // buffer of the ring. `ring` is the frame's own slot.
    void record_height_copy(ID3D12GraphicsCommandList* cmd, UINT ring,
                            const UINT* slots, UINT count);
    // Read back what was staged `kReadbackRing - 1` frames ago. Never blocks.
    const float* mapped_heights(UINT ring, UINT count);
    void         unmap_heights(UINT ring);

    // How many columns of each staged chunk hold more than one surface. Zero
    // means a heightfield represents the chunk exactly; anything else means
    // it does not.
    void         record_flag_copy(ID3D12GraphicsCommandList* cmd, UINT ring,
                                  const UINT* slots, UINT count);
    const UINT*  mapped_flags(UINT ring, UINT count);
    void         unmap_flags(UINT ring);

    // A flagged chunk's triangles. Vertices then indices, one chunk after
    // another, so a single mapped pointer serves both.
    void         record_mesh_copy(ID3D12GraphicsCommandList* cmd, UINT ring,
                                  const UINT* slots, UINT count);
    const unsigned char* mapped_mesh(UINT ring, UINT count);
    void         unmap_mesh(UINT ring);

    // Vertex and index counts for one slot, from the counter readback. Stale
    // by the same two frames as everything else on this path, which is
    // harmless: the slot's contents do not change while it stays resident.
    void         slot_counts(UINT slot, UINT& vertices, UINT& indices);
    // Every slot's counters UNCLAMPED, (vertices, indices) pairs: a counter
    // past the cap says how far the chunk overshot, which the clamped read
    // hides. Valid after a counter copy has landed.
    void         read_all_counts(std::vector<UINT>& out);

    ID3D12Resource* vertices()  const { return vertices_.Get(); }
    // Per-vertex surface material, parallel to vertices() (surface_nets.hlsl).
    ID3D12Resource* vertex_materials() const { return vertex_mat_.Get(); }
    // Per-vertex material weights, 12 x 8 bits (surface_nets.hlsl g_vertex_wts).
    ID3D12Resource* vertex_weights() const { return vertex_wts_.Get(); }
    ID3D12Resource* indices()   const { return indices_.Get(); }
    ID3D12Resource* draw_args() const { return draw_args_.Get(); }

    // The scratch density grid of the chunk meshed last. Only for the
    // CPU-to-GPU tolerance check -- ADR-001 says agreement between the two is
    // compared within a tolerance and never by hash, and this is where that
    // comparison gets its numbers.
    void record_density_copy(ID3D12GraphicsCommandList* cmd);
    const float* mapped_density();
    long         last_map_hr() const { return last_map_hr_; }
    void         unmap_density();

    void   record_timestamp(ID3D12GraphicsCommandList* cmd, UINT which);
    void   resolve_timestamps(ID3D12GraphicsCommandList* cmd);
    void   read_timestamps();
    double last_mesh_ms() const { return last_mesh_ms_; }

private:
    long   last_map_hr_ = 0;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> pso_clear_, pso_density_, pso_vertices_,
                                pso_quads_, pso_args_, pso_retire_, pso_heights_;

    ComPtr<ID3D12Resource> density_, cell_vertex_, vertices_, indices_, vertex_mat_, vertex_wts_;
    ComPtr<ID3D12Resource> counters_, draw_args_;
    ComPtr<ID3D12Resource> counter_readback_, vertex_readback_, args_readback_;
    ComPtr<ID3D12Resource> density_readback_;
    ComPtr<ID3D12Resource> heights_, chunk_flags_;
    ComPtr<ID3D12Resource> height_readback_[kReadbackRing];
    ComPtr<ID3D12Resource> flag_readback_[kReadbackRing];
    ComPtr<ID3D12Resource> mesh_readback_[kReadbackRing];
    ComPtr<ID3D12Resource> brick_den_, brick_mask_, brick_hdr_, brick_stage_;
    int*  brick_hdr_cpu_ = nullptr;     // persistently mapped, int4 per entry
    unsigned char* brick_stage_cpu_ = nullptr;
    UINT  brick_ring_ = 0;          // which half of the header table and the staging this frame writes
    UINT  brick_hdr_cursor_ = 0;
    UINT  brick_uploads_ = 0;

    const WorldGpu* world_ = nullptr;
    ComPtr<ID3D12QueryHeap> timestamps_;
    ComPtr<ID3D12Resource>  timestamp_readback_;
    UINT64                  timestamp_freq_ = 0;
    double                  last_mesh_ms_ = 0.0;
};

}  // namespace engine

#endif  // ENGINE_CHUNK_MESHER_H

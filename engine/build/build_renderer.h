// ---------------------------------------------------------------------------
// Drawing what the player has built (ADR-009 decision 6b).
//
// INSTANCED AND CULLED, ONE DRAW PER PIECE TYPE -- merging meshes is the
// wrong answer and the arithmetic says why. A wall of four hundred panels
// is ONE DrawInstanced with four hundred instances; merging them into one
// mesh would also be one draw call, and would cost a vertex-buffer rebuild
// on every placement, the per-piece tint and fade, and a destruction path
// that has to re-split the merge. What does scale with piece count is
// vertices and overdraw, and the answer to that is the depth prepass and
// LODs, not a mesh merger.
//
// On the TERRAIN's root signature after the drops, where the rocks, the
// mushrooms and the forage already are: the frame constants, the shadow
// table, the near field's probes and the scans are bound there and a root
// signature of its own would have to re-declare all of it.
//
// The GHOST -- the piece about to be placed -- is one more instance with a
// marker tint, drawn by the same pipeline.
// ---------------------------------------------------------------------------
#ifndef ENGINE_BUILD_BUILD_RENDERER_H
#define ENGINE_BUILD_BUILD_RENDERER_H

#include "engine/build/build_lightmap.h"
#include "engine/build/piece_table.h"
#include "engine/build/placement.h"
#include "engine/build/structures.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {
namespace build {

struct BuildGpu {
    float pos[3];
    // WHICH GRAIN: the piece's own kind, so the pixel shader can lay
    // clapboard on a wall's outside, studs on its inside and planks down
    // a floor's own x. It was padding; a float of padding beside a float3
    // is exactly the room a one-value lookup needs, and the shader gets
    // nothing but this struct.
    float look;
    float rot[4];      // quaternion
    // `tint` is the colour of a PIECE and the half-extents of a MARKER.
    // There is nowhere else to put a scale -- this struct is the whole of
    // what the shader gets -- and a marker's colour comes from its mode,
    // so the field is free exactly when the scale is needed. The particle
    // layer packs its cut and draw mode into spare bits for the same
    // reason: one root SRV, one struct.
    float tint[3];
    // 0 built, 1 the ghost it may go, 2 the ghost it may not,
    // 3 the chosen joint, 4 one of the target's other edges, 5 a throw's arc.
    float mode;
    // WHAT IT GIVES OFF, linear nits (ADR-010 decision 7, phase 6). The
    // probe volume lights the ROOM from this; the draw adds it here, so
    // one number in pieces.json both lights the room and makes the piece
    // itself look lit. Nothing else would -- an emitter whose own face is
    // as dark as the wall beside it reads as light from nowhere.
    //
    // It costs this struct sixteen bytes rather than a spare bit, and
    // the bit was not there: `look` is the kind, `tint` is a colour or a
    // marker's half extents, `mode` is an enum. A megabyte at kMaxDrawn.
    float emit[3];
    // WHERE THIS PIECE'S LIGHT IS KEPT (docs/adr-012 phase 0): its tile
    // origin in the surface cache, packed oy * kW + ox, or negative for no
    // cache -- the ghost, the markers, and a piece the atlas had no room
    // for. It was `pad`, which is this struct's own precedent: the grain
    // went into a float of padding and a marker's half extents into
    // `tint`, because there is one root SRV and one struct and nowhere
    // else to put a value.
    float lm;
    // MOTION VECTORS (motion.hlsli): where it was LAST frame. A placed
    // piece never moves, so it is its own; a raft's parts are what the
    // renderer remembers of them (BuildRenderer::prepare).
    float prev_pos[3];
    // WHICH OF ITS STRAW A COVERED ROOF SHOWS (thatch.h): a bit a vertex
    // group, by what stands beside it. 0 on everything else.
    float straw;
    float prev_rot[4];
};
static_assert(sizeof(BuildGpu) == 96, "BuildInst in build.hlsl");

// A THING DRAWN AS A PIECE THAT IS NOT IN THE STRUCTURES: a raft (ADR-023),
// which moves every frame and so is never placed. Drawn with its type's own
// mesh, no surface cache (the open-ground answer), casting like any piece.
struct BuildExtra {
    int   type = -1;
    float pos[3] = {0, 0, 0};
    float rot[4] = {0, 0, 0, 1};
};

class BuildRenderer {
public:
    // This frame's extras, drawn with the pieces of their type.
    void set_extras(const std::vector<BuildExtra>& e) { extras_ = e; }
    const std::vector<BuildExtra>& extras() const { return extras_; }
    static const UINT kFrames = 2;
    static const UINT kMaxDrawn = 16384;
    static constexpr float kDrawDist = 160.0f;    // metres, flat
    // How far a block of stone keeps its fine mesh, from the eye to its middle.
    static constexpr float kStoneNear = 16.0f;
    void set_stone_near(float m) { stone_near_ = m; }

    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
              const PieceTable* table, std::string& error);
    bool ready() const { return ready_; }

    // This frame's instances: the built pieces in the frustum, then the
    // ghost if there is one.
    // Chests' lids, radians up, by the piece's id; one not in it is shut.
    struct Lid { float now = 0.0f, was = 0.0f; };
    typedef std::unordered_map<uint32_t, Lid> Lids;
    void set_lids(const Lids* l) { lids_ = l; }
    void prepare(UINT frame, const Structures& s, const float cam[3], const float view_proj[16],
                 const Ghost* ghost, const BuildLightmap* lm);
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);
    // The GHOST and its joint markers, AFTER everything opaque. The ghost
    // is alpha blended -- the piece as it will be, seen through -- so the
    // scene behind it has to be finished before it is drawn, which is the
    // rule the particles' additive pass is recorded last for. It still
    // writes depth (front faces only, and every piece is convex, so that
    // is exactly one layer), so TAA reprojects it like any surface and
    // nothing behind it shows through twice. The markers go on TOP of it,
    // opaque: they are the thing the player is meant to read, and they
    // are `scene_flat` debug colours, whose NEGATIVE alpha mark would not
    // survive being blended over.
    void record_overlay(ID3D12GraphicsCommandList* cmd, UINT frame);
    // Whether there is one at all, so the caller does not rebind the
    // terrain's root signature and constants for nothing: with no hammer
    // in hand there is no ghost, which is most of the game.
    bool has_overlay(UINT frame) const {
        return ready_ && (ghost_group_[frame] >= 0 || marker_group_[frame] >= 0);
    }
    // Into a shadow cascade or a light's face: the same instances, no ghost.
    void record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame);
    size_t drawn() const { return drawn_; }
    // Instances this frame in all: the camera's, plus the casters out of
    // its frustum that still have to reach the cascades and the lights.
    size_t instances() const { return instances_; }
    // PIECES IN RANGE THAT DID NOT FIT, which is the one number kMaxDrawn
    // never gave. It truncates with a bare `continue`, and since a piece
    // out of the frustum became a CASTER rather than nothing, what falls
    // off the end is an occluder: sun through a wall, with no guard able
    // to see it -- a silent cap in this layer has been wrong three times
    // out of three. The shot report prints it.
    size_t dropped() const { return dropped_; }
    // FOR A TEST TO REACH THE CAP. Placing 16,384 pieces to prove a
    // counter fires is not a test anybody will run, so the effective
    // cap is a runtime value; the buffer is always the full size.
    void set_max_drawn(UINT n) { max_drawn_ = n > kMaxDrawn ? kMaxDrawn : n; }
    // Each piece type's row in the scan library's table (-1: procedural
    // grain), and the switch for A/B. A built piece's instance carries its
    // row in `mode` as -(1 + row): mode is 0 for every built piece and
    // only the ghost and the markers are positive, so a negative mode is
    // unambiguous and costs the instance struct nothing.
    void set_scan_rows(const std::vector<int>& rows) { scan_rows_ = rows; }
    void set_scans(bool on) { scans_on_ = on; }
    bool scans() const { return scans_on_; }
    UINT max_drawn() const { return max_drawn_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    // Index range and base vertex; then the mesh from afar and the one a caster
    // draws, which are the same as the first for every type but a block.
    struct Model { uint32_t first, count, base, far_first, far_count, cast_first, cast_count; };
    // A PIECE OUT OF THE CAMERA'S FRUSTUM STILL CASTS A SHADOW, so one
    // range serves two passes: the instances in the frustum are written
    // FIRST, `count` of them for the camera, and `shadow` is all of them
    // (the deferred ones follow), for the cascades and the local lights'
    // faces. shadow >= count, always.
    // Of the camera's, the first `fine` draw the near mesh and the rest the far.
    struct Group { uint32_t model, first, count, shadow, fine; };
    // One more model after the piece types: a unit bar, scaled per
    // instance into the edge markers.
    uint32_t bar_model() const { return uint32_t(models_.size()) - 1; }

    bool ready_ = false;
    const PieceTable* table_ = nullptr;
    std::vector<Model> models_;
    size_t drawn_ = 0;
    size_t instances_ = 0, dropped_ = 0;
    UINT max_drawn_ = kMaxDrawn;
    std::vector<int> scan_rows_;
    bool scans_on_ = true;

    ComPtr<ID3D12Resource> vb_, ib_, inst_[kFrames];
    BuildGpu* inst_cpu_[kFrames] = {};
    D3D12_VERTEX_BUFFER_VIEW vbv_ = {};
    D3D12_INDEX_BUFFER_VIEW ibv_ = {};
    ComPtr<ID3D12PipelineState> pso_, shadow_pso_, ghost_pso_, marker_pso_;
    std::vector<Group> groups_[kFrames];
    // The straw masks, a piece's each in the map's order, worked out again
    // when the map's generation moves.
    std::vector<uint16_t> straw_;
    const Lids* lids_ = nullptr;
    float lid_of(const PieceDef& d, const Placed& q) const;
    uint64_t straw_gen_ = ~0ull;
    float stone_near_ = kStoneNear;
    std::vector<BuildGpu> mid_;        // in the frustum, past the near mesh's reach
    std::vector<BuildGpu> defer_;
    std::vector<BuildExtra> extras_;   // this model's pieces outside the frustum, appended after the rest
    // Each extra's pose as last drawn, by its place in the list: a raft's
    // parts are handed over in the same order every frame.
    std::vector<BuildExtra> prev_extras_;
    int ghost_group_[kFrames] = {-1, -1};
    int marker_group_[kFrames] = {-1, -1};
};

}  // namespace build
}  // namespace engine

#endif

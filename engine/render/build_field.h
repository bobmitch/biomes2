#pragma once
// ---------------------------------------------------------------------------
// The building's sky visibility, as a volume (ADR-009 phase 3, second
// attempt; ADR-010 decisions 4, 11 and 12 since. The arithmetic and the whole
// argument are in build_gi.h).
//
// 64 x 32 x 64 cells of 1 m round the camera, R16_FLOAT, holding the share of
// the outside still open at each cell. `cs_build_field` fills it from the
// pieces' own oriented boxes; every lit shader reads it with one trilinear
// fetch through build_gi.hlsli, in place of the rays it used to cast per
// pixel -- which cost 11.6 ms a frame at 1440p standing in a hut.
//
// The WHOLE volume is rebuilt every frame a piece is near. That is not
// laziness: a cell with no box within reach rejects every one of them in a
// couple of compares, so the pass is ~0.05 ms, and rebuilding outright
// removes a toroidal store, an incremental fill and an invalidation rule that
// would all have had to be right.
//
// IT IS NOT RE-ESTIMATED, THOUGH, and the difference is what ADR-010 phase 0
// is. Thirty-two rays is a Monte Carlo estimate, and redrawing it every frame
// with a fresh turn made a room WITH OPENINGS -- where the variance is
// maximal, a sealed room and open sky both having none -- the noisiest thing
// in the engine. The fresh estimate is blended into the previous frame's
// volume instead, through an index shift: both origins are snapped to the
// cell grid, so a cell's world position lands exactly on a cell of the old
// volume or outside it. There is still no fill to preserve and no
// invalidation rule to get wrong -- only a history to drop, which `place`,
// `remove` and `damage` already announce.
//
// Presentation only; nothing here is upstream of the golden hash.
// ---------------------------------------------------------------------------
#include "engine/render/build_gi.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <string>

namespace engine {

namespace build {
class Structures;
}

class BuildField {
public:
    // Heap: the field's SRV (t51, the lit tables' eighth range), the UAV
    // cs_build_field fills, and the history's SRV, which only the fill pass
    // reads. Absolute, like NearField's, because the trees' and the ground
    // cover's tables declare the range too and only a class constant reaches
    // them; renderer.cpp asserts they follow the trample map's, which is the
    // end of the heap.
    // Two levels (ADR-010 decision 5): the SRVs are ADJACENT so one range
    // of two descriptors reaches both, and every lit table that already
    // declared t51 gains t52 by changing a count rather than its shape.
    // AND SO ARE THE EMISSIVE VOLUMES (phase 6), for the same reason: the
    // four SRVs the lit shaders read run 129..132 (t51..t54) and the fill's
    // own UAVs and histories follow them, where nothing but this class
    // looks.
    static const UINT kSrv = 129, kSrvFine = 130, kSrvEmit = 131, kSrvEmitFine = 132,
                      kSrvEmitDir = 133, kSrvEmitDirFine = 134,
                      kUav = 135, kUavFine = 136, kUavEmit = 137, kUavEmitFine = 138,
                      kUavEmitDir = 139, kUavEmitDirFine = 140,
                      kSrvHist = 141, kSrvHistFine = 142, kSrvHistEmit = 143,
                      kSrvHistEmitFine = 144, kSrvHistEmitDir = 145, kSrvHistEmitDirFine = 146;
    // How far from the camera a piece is worth carrying. Shorter than the
    // volume's half extent (32 m), so its edge cells are always open and the
    // trilinear fetch has nothing to fall off.
    static constexpr float kGather = 20.0f;

    // `stride` is how many frames a cell waits between estimates (ADR-010
    // phase 4). The fine level's cells are all packed where the pieces
    // are, so nearly every one of them rays against nearly every box and
    // it costs four times the coarse level's per cell; the accumulation
    // is what makes spreading them over frames safe, since a cell not
    // estimated this frame carries its history rather than going stale.
    // Which heap slots this level owns. A struct because there are six of
    // them now and six positional UINTs is how a descriptor ends up in the
    // wrong place.
    struct Slots {
        UINT srv, uav, hist;                  // the open-sky volume
        UINT srv_emit, uav_emit, hist_emit;   // what the emitters put in (phase 6)
        UINT srv_dir, uav_dir, hist_dir;      // and which way it came from
    };
    bool init(ID3D12Device* device, ID3D12DescriptorHeap* heap, const Slots& slots, int nx, int ny,
              int nz, float cell, int stride, std::string& error);
    float cell() const { return cell_; }
    bool ready() const { return ready_; }

    // This frame's boxes, from the piece map. Returns how many were taken; 0
    // means nothing is built near enough to matter and `record` does nothing.
    size_t gather(const build::Structures* structures, const float cam[3], unsigned long long frame);
    // Fills the volume. Only when gather() took something.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);
    // ShadowConstants' l_build2: the volume's min corner xyz, metres a cell.
    void constants(float out[4]) const;
    bool filled() const { return filled_; }
    size_t boxes() const { return boxes_; }
    // The gathered boxes themselves, 3 float4 each (centre and cos(yaw),
    // half extents and sin(yaw), the pitch), for ADR-011 phase 1: the near
    // field tests the SAME list this frame rather than gathering its own,
    // so the measurement cannot be of two different sets of pieces.
    const float* box_data() const { return &c_.box[0][0]; }
    // How many of those boxes give light off (ADR-010 decision 7). 0 means
    // the emissive volume is not read at all: the renderer hands the
    // shaders a gain of 0 rather than clearing a volume nobody looks at.
    size_t emitters() const { return emits_; }
    // How many pieces were in range before BG_BOXES cut the list. Greater
    // than boxes() means the cap bound and a piece in reach is not in the
    // field at all (ADR-010 decision 12); the shot report prints both.
    size_t boxes_total() const { return boxes_total_; }
    bool capped() const { return boxes_total_ > boxes_; }

    // THE VOLUME'S MEMORY IS WRONG NOW: a piece was placed, removed or
    // damaged, or a save was loaded. The next fill ignores its history
    // outright rather than fading the old world out over twenty frames, and
    // the running mean starts again, so the new one is right within a few.
    // One noisy frame at the moment of a click, which is a real event.
    void invalidate() { settle_ = 0; prev_valid_ = false; cam_valid_ = false; }

    // The same scalar the shader reads, evaluated exactly at a point -- the
    // renderer uses it at the camera, for the AIR there, which no fetch of a
    // field over surfaces can give. `floor_` is what a sealed room keeps.
    // WHAT A CELL WOULD HOLD at an exact point: the share of the outside
    // still open and which way it is, before any floor, normal or gain.
    // The volume is this sampled on a grid, so the two compared is exactly
    // what the lattice costs -- which is the question phase 4 asks.
    void raw_at(const float p[3], float out[4]) const;
    // `n` is the surface's own normal and `dir` the gain on it (ADR-010
    // decision 3); a null normal is the DIRECTIONLESS answer, which is what
    // the AIR at the camera wants -- a point in the middle of a room faces
    // no way at all.
    float enclosure_at(const float p[3], float floor_, const float n[3] = nullptr,
                       float dir = 0.0f) const;
    // THE EMISSIVE ANSWER AT AN EXACT POINT, linear nits of mean radiance
    // over the ray set -- what a cell of the second volume holds. With a
    // normal it is the cosine-weighted answer instead, which is what a
    // directional payload would give and what the volume deliberately does
    // not store; `--build-test` section 24 compares the two, so the choice
    // has a number behind it.
    // THE EMISSIVE ANSWER AT AN EXACT POINT, in lux: what the volume
    // holds, read the way the shader reads it. With no normal it is the
    // directionless answer, which is what the AIR in a room wants; with
    // one it is the stored direction's own weight. `exact` instead
    // weights every ray by its cosine, which is the honest answer a
    // payload can only approach -- `--leak-test` compares the two, so
    // what the direction is worth is a number and not an opinion.
    void emit_at(const float p[3], float out[3], const float n[3] = nullptr,
                 bool exact = false) const;
    // The camera's, ACCUMULATED. One point and thirty-two rays has the same
    // variance the volume had, and it drives the haze and the mist in the
    // room, so without this the air pulses while the surfaces hold still.
    // It lags a few frames, which only the haze sees.
    float camera_enclosure(const float p[3], float floor_);

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Constants {
        float origin[4];   // min corner xyz, metres a cell
        float prev[4];     // last frame's min corner xyz, 1 if the history is usable
        float turn[4];     // cos, sin, boxes, the blend
        float misc[4];     // the largest half extent of any box, then the volume's shape
        float step[4];     // this frame's phase, the stride, how many emitters
        float box[3 * BG_BOXES][4];
        // THE EMITTERS, as (linear nits rgb, which box). Their geometry is
        // never carried twice -- an emissive piece is an ordinary box in
        // the list above, because it occludes like any other and because
        // the emissive pass has to know it is the NEAREST box along a ray
        // before it counts.
        float em[BG_EMITS][4];
    };
    bool ready_ = false, filled_ = false;
    Slots slot_ = {kSrv, kUav, kSrvHist, kSrvEmit, kUavEmit, kSrvHistEmit};
    int nx_ = BG_FX, ny_ = BG_FY, nz_ = BG_FZ;
    float cell_ = kBgCell;
    int stride_ = 1;
    float origin_[3] = {}, prev_origin_[3] = {}, turn_[2] = {1.0f, 0.0f};
    bool prev_valid_ = false;
    // Did the LAST fill have an emitter? The frame after the last lamp in
    // reach goes away still has to write the zeros over it.
    bool emit_live_ = false;
    // How many estimates the volume has gathered since it last started over.
    // The blend is 1/(n+1) until that falls below kBgBlend, so a still's own
    // warm-up frames average rather than keep the last of them.
    unsigned settle_ = 0;
    size_t boxes_ = 0, boxes_total_ = 0, emits_ = 0;
    float cam_enc_ = 1.0f;
    bool cam_valid_ = false;
    Constants c_ = {};
    ComPtr<ID3D12Device> dev_;
    ComPtr<ID3D12DescriptorHeap> heap_;
    ComPtr<ID3D12Resource> field_, hist_, emit_, emit_hist_, dir_, dir_hist_, cb_[2];
    void* cb_cpu_[2] = {};
    ComPtr<ID3D12RootSignature> root_;
    // THE EMISSIVE PASS IS A SHADER OF ITS OWN, not a branch in the fill,
    // and the reason is registers. It keeps the nearest emitter and its
    // distance for each of the thirty-two rays -- sixty-four values a cell
    // where the fill keeps one mask -- and a shader's register allocation
    // is its worst case whatever branch is taken, so folding it in would
    // have charged every build-GI frame for a feature almost no scene
    // uses. Dispatched only when something in reach actually emits.
    ComPtr<ID3D12PipelineState> pso_, emit_pso_;
};

}  // namespace engine

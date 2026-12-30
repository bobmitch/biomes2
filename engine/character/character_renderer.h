// ---------------------------------------------------------------------------
// Drawing the player's character (character_model.h poses it).
//
// The mesh and its textures go up once; each frame the caller hands over the
// bone matrices (model -> world) and the renderer copies them into this
// frame's upload buffer. GPU skinning in the vertex shader (character.hlsl),
// on the TERRAIN's root signature like the rocks: the main pass straight
// after the rocks, every cascade, and every local light's shadow faces
// (record_light_shadow) -- for the carried torch with the body round the
// flame cleared, or the hand would black out its whole light. Those faces
// are cached, so the renderer redraws the ones the body is in (or was) when
// pose_serial() changes. Not the heightfield GI's top-down map: a body is
// not terrain.
//
// CREATURES (ADR-007) draw on the same mesh: up to kMaxBodies - 1 more
// poses a frame, each a block of the bone buffer of its own (bound per draw
// by moving root SRV t0's address), its TINT in the block's last record. They
// cast into the cascades and into whatever light faces are redrawn anyway;
// the light faces' bookkeeping (pose_serial) is the player's alone. OTHER
// PLAYERS (docs/adr-036) go in among them, with clothes and all four of the
// player's holds besides (set_creature_dress).
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_RENDERER_H
#define ENGINE_CHARACTER_RENDERER_H

#include "engine/character/bones.h"
#include "engine/character/character_model.h"
#include "engine/hair/hair_system.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine {

class CharacterRenderer {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxJoints = bones::kMaxJoints;   // the last record of a block is the body's tint
    // A body's block is TWO poses: this frame's joints (and the tint record)
    // in its first kMaxJoints records, LAST frame's joints in the next
    // kMaxJoints -- what character.hlsl skins a second time for the body's
    // motion vectors (motion.hlsli).
    static const UINT kBlockRecords = 2 * kMaxJoints;
    static const UINT kMaxBodies = 128;    // the player, 31 creatures, and things thrown from the hand (ADR-027)
    // ADR-025: the record before the tint is what the body HOLDS -- the grip
    // socket's world matrix (CharacterAnimator::held_matrix) -- and a held
    // item's mesh weights every vertex to it, drawn with its body's block
    // bound, so it is skinned, shadowed, lit and given motion vectors exactly
    // as the body is. A model may have at most kHeldBone joints.
    static const UINT kHeldBone = bones::kHeld;
    static const UINT kOffBone = bones::kOff;    // ... and a shield's, the same way
    static const UINT kBowBone = bones::kBow;    // ... a bow's in the left hand
    static const UINT kNockBone = bones::kNock;   // ... and the middle of its string, which bends the mesh
    // Heap slots of the two texture arrays: t49..t50, a range of the
    // terrain's table (Renderer::create_mesh_pipeline).
    static const UINT kSrvA = 110, kSrvB = 111;

    // Loads the pack and uploads it. A missing pack is not an error for the
    // engine -- ready() stays false, note() says why and what to run.
    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
              ID3D12DescriptorHeap* heap, const std::string& pack, std::string& error);
    bool ready() const { return ready_; }
    const std::string& note() const { return note_; }
    const CharacterModel& model() const { return model_; }
    // The MALE character, whatever the player's pack is: what a satyr is built
    // from. Its materials are its layers of the texture arrays -- its own, after
    // the player's, when the player is not him. Null if his pack is not there.
    const CharacterModel* man() const { return !ready_ ? nullptr : (man_.joints.empty() ? (man_is_player_ ? &model_ : nullptr) : &man_); }

    // This frame's pose: 12 floats a joint. visible false draws nothing.
    void set_pose(const std::vector<float>& bones, bool visible);
    bool visible() const { return visible_; }
    // What the player holds this frame (ADR-025): a model from add_model whose
    // vertices are weighted to kHeldBone, and the socket's world matrix (12
    // floats); -1 / nullptr for nothing. After set_pose: it widens the
    // body's bound by the item's reach.
    void set_held(int model, const float* socket);
    void set_shield(int model, const float* place);
    void set_bow(int model, const float* place, const float* nock);
    int held() const { return held_model_[0]; }
    // The body's bounding sphere this frame; false when nothing is drawn.
    bool bounds(float c[3], float& r) const;
    // A procedural model (ADR-017: a quadruped built from numbers) drawn
    // through the same pipelines; its index for set_creatures, or -1. Model
    // 0 is the player's pack. A model is never taken away (an F12 reload
    // adds new ones): the GPU may still be drawing the old.
    int add_model(const CharacterModel& m, std::string& error);
    // The drawn height of model i (its rest pose's top), 0 if none.
    float model_height(int i) const {
        return i >= 0 && size_t(i) < meshes_.size() ? meshes_[size_t(i)].height : 0.0f;
    }
    // Whether creatures can be drawn at all (the pipelines are up), with or
    // without the player's pack.
    bool can_draw() const { return pipes_; }
    // This frame's creatures: n bodies, each its model's joints x 12 floats
    // in `bones` one after another, an RGB tint each, and a model each.
    // `fades`, if given, is one per body: the share of its pixels thrown
    // away (0 whole, 1 gone), the trees' dither -- a body that fades out
    // rather than bursting (ADR-018, the Gore slider at 0).
    // `ids`, if given, is one per body, stable from frame to frame (a
    // creature's serial): what finds a body's LAST pose for its motion
    // vectors. A body with none, or new this frame, moves with the camera.
    void set_creatures(const std::vector<float>& bones, const std::vector<float>& tints,
                       const std::vector<int>& models, size_t n, const std::vector<float>* fades = nullptr,
                       const std::vector<uint64_t>* ids = nullptr);
    size_t creatures() const { return creature_n_; }
    // STRAND HAIR (docs/adr-029). Which groom (HairSystem's index, -1 none) the
    // player and each creature wears; after set_pose / set_creatures. Then
    // hair_bodies() is what HairSystem::set_bodies wants, and strands_on() says
    // which of them really have it this frame: those bodies' SCULPTED hair is
    // left out of the draw and their scalp takes the hair's colour.
    // CLOTHES (engine/character/garment.h) on the player: models skinned to the
    // body's own joints, drawn with its block bound, and the body with what they
    // cover left out (dressed_body's; -1 the whole body).
    void set_player_worn(int body, const std::vector<int>& worn) { dressed_ = body; worn_ = worn; }
    // The pack's body without the triangles marked, as a model of its own.
    int dressed_body(const std::vector<uint8_t>& hide, std::string& error);
    void set_player_groom(int groom) { player_groom_ = groom; }
    void set_creature_grooms(const std::vector<int>& g) { creature_grooms_ = g; }
    // ... and a second groom a body, its PELT (hair.json `pelt`), -1 none.
    void set_creature_pelts(const std::vector<int>& g) { creature_pelts_ = g; }
    // What each creature holds, as set_held is for the player: a model a body
    // (-1 none) and 12 floats a body. After set_creatures.
    void set_creature_held(const std::vector<int>& models, const std::vector<float>& sockets);
    // ... and one that is a person, dressed as the player is: its model a body with
    // what the clothes cover left out (dressed_body's), the clothes over it, and
    // each of the holds below, -1 none. By body from the first, those past the end
    // with none. After set_creatures.
    struct Dress {
        std::vector<int> worn;
        int   held[4] = {-1, -1, -1, -1};
        float place[4][12] = {};
        void hold(int k, int model, const float* m) { held[k] = m ? model : -1; if (m) std::memcpy(place[k], m, sizeof place[k]); }
    };
    void set_creature_dress(const std::vector<Dress>& d);
    static const int kRight = 0, kShield = 1, kBow = 2, kString = 3;   // the last a record alone
    void hair_bodies(std::vector<HairSystem::Body>& out) const;
    void strands_on(const HairSystem& hair, const std::vector<uint32_t>& groom_rgb);
    static const uint64_t kPlayerHairId = 1;
    static uint64_t hair_id(uint64_t creature) { return creature * 2u + 16u; }   // set_creatures' id
    // Before init: the groom whose region the pack's scalp is shaded under.
    void set_scalp(const hair::GroomDef* g) { scalp_def_ = g; }
    // Whether a creature's root joint is within r of p.
    bool creature_near(const float p[3], float r) const;
    // Changes whenever a joint has moved 3 mm since the last change.
    unsigned long long pose_serial() const { return pose_serial_; }

    // Copy the pose into `frame`'s buffer. Once a frame, before recording.
    // Every body's light starts as the open air's (set_body_light).
    void prepare(UINT frame);
    // The blocks prepare() wrote: the player's is block 0, drawn or not.
    UINT bodies(UINT frame) const { return bodies_[frame]; }
    // Where block `b`'s light is worth asking about: the middle of the
    // player's body, or a creature's root lifted to its chest. False when
    // the block is not drawn.
    bool body_point(UINT frame, UINT b, float out[3]) const;
    // WHAT A BUILDING LEAVES A BODY (BuildField::body_light), into the
    // block's tint record after prepare(): the share of the sky and bounce
    // it keeps, and the lamps' light on a surface facing them in lux, from
    // the direction `dir`. The record is in an
    // upload heap the GPU reads when the frame runs, so this has to land
    // before the frame's command list is executed.
    void set_body_light(UINT frame, UINT b, float open, const float emit[3], const float dir[3]);
    // The terrain's root signature, constants, shadow CBV and table bound.
    void record(ID3D12GraphicsCommandList* cmd, UINT frame);
    void record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame);
    // A local light's face, its matrix in the bound constants. Nothing of
    // the body within `clear` metres of the light casts. Sets root
    // constants 16..19 (cam_pos, far_plane).
    void record_light_shadow(ID3D12GraphicsCommandList* cmd, UINT frame, const float light_pos[3], float clear);

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Mesh {
        ComPtr<ID3D12Resource> vb, ib;
        D3D12_VERTEX_BUFFER_VIEW vbv = {};
        D3D12_INDEX_BUFFER_VIEW ibv = {};
        UINT indices = 0;
        UINT bald = 0;        // of them, those before the sculpted hair (all, for a body with none)
        size_t joints = 0;
        float height = 0.0f;
        float reach = 0.0f;   // the furthest vertex from the model's origin
    };
    bool create_pipes(ID3D12Device* device, ID3D12RootSignature* mesh_root, std::string& error);
    void bind(ID3D12GraphicsCommandList* cmd);
    void draw_bodies(ID3D12GraphicsCommandList* cmd, UINT frame);

    bool ready_ = false, pipes_ = false, visible_ = false, drawn_[kFrames] = {false, false};
    ID3D12Device* device_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;
    std::vector<Mesh> meshes_;
    std::vector<size_t> creature_off_;
    std::vector<int> creature_models_;
    int body_model_[kFrames][kMaxBodies] = {};
    std::string note_;
    CharacterModel model_;
    std::vector<float> pose_;
    std::vector<float> creature_bones_, creature_tints_, creature_fades_;
    // Motion vectors: each body's pose as last prepared (the player's, and
    // the creatures' by id), and this frame's ids.
    std::vector<float> prev_pose_;
    // [0] the right hand's, [1] the shield, [2] the bow, [3] its string: a record
    // and nothing drawn.
    static const int kHolds = 4;
    static UINT held_bone(int k) { return kHeldBone - UINT(k); }
    void hold(int k, int model, const float* socket);
    int   held_model_[kHolds] = {-1, -1, -1, -1}, held_draw_[kFrames][kHolds] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}};
    float held_m_[kHolds][12] = {}, prev_held_[kHolds][12] = {};
    bool  prev_held_ok_[kHolds] = {false, false, false, false};
    std::unordered_map<uint64_t, std::vector<float>> prev_creature_;
    std::vector<uint64_t> creature_ids_;
    size_t creature_n_ = 0;
    int player_groom_ = -1;
    int dressed_ = -1;
    std::vector<int> worn_;
    std::vector<int> creature_grooms_, creature_pelts_;
    std::vector<int> creature_held_;
    std::vector<float> creature_sockets_;
    std::unordered_map<uint64_t, std::vector<float>> prev_sockets_;
    std::vector<Dress> dress_;
    struct WasHeld { bool ok[4]; float m[4][12]; };
    std::unordered_map<uint64_t, WasHeld> prev_dress_;
    int held_model_of_[kFrames][kMaxBodies] = {};      // by block, what its hand holds; 0 none
    CharacterModel man_;
    bool man_is_player_ = false;
    uint32_t strand_rgb_[kMaxBodies] = {};      // 0 none, else the hair's sRGB | 1
    const hair::GroomDef* scalp_def_ = nullptr;
    float room_[kMaxBodies][7] = {};            // set_body_light's, last frame's
    UINT bodies_[kFrames] = {0, 0};   // blocks written this frame (the player's is block 0)
    std::vector<float> joints_, committed_;   // joint positions, now and at the last serial
    float bound_c_[3] = {0, 0, 0}, bound_r_ = 0.0f;
    unsigned long long pose_serial_ = 0;
    ComPtr<ID3D12Resource> vb_, ib_, tex_a_, tex_b_, bones_[kFrames];
    float* bones_cpu_[kFrames] = {};
    D3D12_VERTEX_BUFFER_VIEW vbv_ = {};
    D3D12_INDEX_BUFFER_VIEW ibv_ = {};
    ComPtr<ID3D12PipelineState> pso_, shadow_pso_, light_shadow_pso_;
};

}  // namespace engine

#endif  // ENGINE_CHARACTER_RENDERER_H

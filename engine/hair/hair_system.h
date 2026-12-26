// ---------------------------------------------------------------------------
// STRAND HAIR on the GPU (docs/adr-029): the grooms' buffers, the bodies wearing
// them, and a frame's passes over each.
//
//   set_bodies      who wears what this frame, and their skinning matrices
//   prepare         on the CPU: where each groom is, how its head moved, how wet
//                   it is, how many strands it is worth, its constants
//   record_sim      guides, strands, the density volume; before any shadow map
//   record_cast     the hair as a caster, inside a pass that draws the bodies
//   record_raster   after the opaque scene: the layers, then their light
//   record_resolve  over the composited scene, colour then depth and motion
//
// Everything is bounded: bodies, strands a groom, segments a pixel, pixels.
// ---------------------------------------------------------------------------
#ifndef ENGINE_HAIR_SYSTEM_H
#define ENGINE_HAIR_SYSTEM_H

#include "engine/hair/groom.h"

#include <d3d12.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace engine {

class GpuProfiler;

class HairSystem {
public:
    static const UINT kFrames = 2;
    static const UINT kMaxBodies = 8;               // hair_sim.hlsl's 1 / 8
    static const UINT kLayers = 4;                  // HAIR_LAYERS
    static const UINT kGrid = 64, kVGrid = 24;
    static const UINT kMaxJoints = 128;             // of a body, for its surface
    static const UINT kVisPixels = 1024u * 1024u;   // of the layer buffer, at detail 0; twice that at 1
    static const UINT kCastStrands = 3000;

    struct Body {
        uint64_t id = 0;                 // stable from frame to frame; 1 the player
        int      groom = -1;             // add_groom's
        const float* bones = nullptr;    // 3 x 4 rows a joint, model -> world
        size_t   joints = 0;
        float    room[4] = {1, 0, 0, 0}; // the outside's share, the lamps' lux
        float    lamp[3] = {0, 1, 0};
        int      surface = -1;           // add_surface's: what its hair lies on
    };

    struct Settings {
        bool  on = true;
        float density = 1.0f;            // strands: the player's option
        // How many pixels hair may be drawn at before it halves its resolution to
        // fit: 0 a million, 1 two, 2 the whole screen. Only a head that fills the
        // view ever meets it.
        int   detail = 1;
        float self_shadow = 1.0f, ambient = 1.0f;
        float sheen = 1.0f;              // the sky's light through the fibre: what shapes hair with no sun on it
        float fire_day = 0.7f;           // a flame's light on it by day: 0 as cast, 1 as far as the flame itself is raised
        float wind = 1.0f;
        float water = 1.0f;              // how lively the water is round it: its slow eddies
        int   debug = 0;                 // 1 strands by colour, 2 coverage
        float wet = -1.0f;               // fixed wetness, for a still; < 0 the weather's
        bool  sim = true;                // off: the groom rides rigid
    };

    struct Frame {
        UINT  index = 0;                 // frame in flight
        unsigned long long number = 0;
        float view_proj[16] = {};        // camera relative, jittered
        float cam[3] = {}, tan_half = 0.5f, near_m = 0.2f, far_m = 16000.0f;
        UINT  w = 1, h = 1;              // render size
        float dt = 0.0f, time = 0.0f;
        bool  still = false;             // a capture: the clock stands, the hair settles
        float wind_dir[2] = {1, 0}, wind_speed = 0.0f, gust = 0.0f, drift[2] = {0, 0};
        float shelter = 1.0f;            // the share of the wind that gets in
        float rain = 0.0f;               // on a head in the open, 0..1
        float cloud[4] = {};
        std::function<float(float, float)> water_at;   // the surface's height; null for none
    };

    bool init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap,
              UINT density_srv, UINT density_uav, UINT body_srv, UINT body_uav, UINT depth_srv, UINT cloud_srv, UINT vis_probe_slot,
              const UINT air_srv[5],    // the sky table, aerial, mist, its openness, the haze's shadow
              ID3D12RootSignature* mesh_root,
              std::string& error);
    bool ready() const { return ready_; }
    const std::string& note() const { return note_; }

    // Grows nothing: uploads what groom.h made. Its index, or -1.
    int add_groom(const hair::GroomDef& def, const hair::GroomMesh& mesh, std::string& error);
    // A groom's look and physics changed (F12): its strands stand.
    void retune(int groom, const hair::GroomDef& def);
    // What a body's hair is kept out of: its skin, and whatever it wears.
    int  add_surface(const hair::BodySurface& s, std::string& error);
    // A change of clothes: this body lies on `surface` and not its own; -1 its own.
    void wear(uint64_t id, int surface);
    // A hat on this body (garment.h's HairHat); null for none.
    void set_hat(uint64_t id, const float plane[4], const float gap[4]);
    void clear_bodies();                 // every body starts again (a load, a reload)

    Settings& settings() { return set_; }
    void set_bodies(const std::vector<Body>& bodies);
    void prepare(const Frame& f);
    // The frame's jittered matrix, once it is known (the scene's constants are
    // made after the hair has moved).
    void set_view(const float view_proj[16]);
    bool any() const { return live_ > 0; }
    bool any_visible() const { for (const Inst& in : inst_) if (in.live && in.visible) return true; return false; }
    // Whether the body with this id has its strand hair this frame.
    bool wearing(uint64_t id) const;

    void record_sim(ID3D12GraphicsCommandList* cmd, GpuProfiler* prof);
    // The mesh root bound and `vp` the pass's; texel: a map texel in clip units.
    // clear and light: nothing within `clear` m of a carried torch casts.
    void record_cast(ID3D12GraphicsCommandList* cmd, const float vp[16], float texel, const float light[3] = nullptr,
                     float range = 0.0f, float clear = 0.0f);
    void record_raster(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS shadow_cb, GpuProfiler* prof);
    // side: 0 everything, 1 what is under the water, 2 what is over it.
    void record_resolve(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS shadow_cb,
                        D3D12_GPU_VIRTUAL_ADDRESS post_cb, int side,
                        D3D12_CPU_DESCRIPTOR_HANDLE scene, D3D12_CPU_DESCRIPTOR_HANDLE motion,
                        D3D12_CPU_DESCRIPTOR_HANDLE dsv);
    bool any_in_water() const;
    // The frame's command list is recorded: this frame's points are next frame's last.
    void frame_done();

    // ---- instruments
    struct Report {
        uint64_t id = 0;
        int   groom = -1, strands = 0, total = 0, stride = 1, substeps = 0;
        float px = 0.0f;                 // its radius on the screen
        int   rect[4] = {0, 0, 0, 0}, downscale = 1;
        float wet = 0.0f, wind[3] = {0, 0, 0}, accel[3] = {0, 0, 0}, origin[3] = {0, 0, 0};
        bool  fresh = false;
    };
    const std::vector<Report>& report() const { return report_; }
    UINT64 bytes() const { return bytes_; }
    // The guides of a body as the GPU has them: xyz per point, world. Waits for
    // the GPU; for tests. Rest is the same points held rigid to the head.
    bool read_guides(uint64_t id, std::vector<float>& pos, std::vector<float>& rest, int& points);
    // ... and the strands drawn: their points, world. The body's matrices with them.
    bool read_strands(uint64_t id, std::vector<float>& pos, int& points, std::vector<float>& bones);
    void set_wetness(uint64_t id, float w);
    // The groom's joint as it was last given, model -> world, 3 x 4 rows.
    bool head_matrix(uint64_t id, float out[12]) const;
    const hair::GroomMesh* mesh(int groom) const {
        return groom >= 0 && size_t(groom) < grooms_.size() ? &grooms_[size_t(groom)]->mesh : nullptr;
    }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Groom {
        hair::GroomDef def;
        hair::GroomMesh mesh;            // the CPU keeps the guides and the field
        ComPtr<ID3D12Resource> rest, info, grest, ginfo, sdf;
    };
    struct Inst {
        uint64_t id = 0;
        int  groom = -1;
        bool live = false, fresh = true, prev_ok = false;
        ComPtr<ID3D12Resource> guide, pos[2], shade, seen, palette[kFrames], joints[kFrames], cb[kFrames];
        uint8_t* palette_cpu[kFrames] = {};
        uint8_t* joints_cpu[kFrames] = {};
        int  surface = -1, field_of = -2;   // what it lies on; what its slice of body_ was last made from
        float px = 0.0f;
        uint8_t* cb_cpu[kFrames] = {};
        int  cur = 0;                    // which pos is this frame's
        float origin[3] = {}, prev_origin[3] = {}, vel[3] = {}, acc[3] = {};
        float carried[3] = {};       // the water its hair drags along with it, m/s
        float bones[16 * 12] = {}, prev_bones[16 * 12] = {};   // relative to their own origins
        int  strands = 0, prev_strands = 0;
        float wet = 0.0f, width = 0.0f, scale = 1.0f, radius = 0.25f;
        int  rect[4] = {0, 0, 0, 0}, ds = 1;
        bool visible = false, in_water = false;
        int  substeps = 0;
        float room[4], lamp[3];
        unsigned long long last_used = 0;
    };
    ComPtr<ID3D12Resource> make(UINT64 bytes, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, bool uav);
    bool read_back(ID3D12Resource* r, D3D12_RESOURCE_STATES state, UINT64 bytes, std::vector<float>& out);
    bool upload(ID3D12Resource* dst, const void* data, UINT64 bytes, std::string& error);
    bool wake(Inst& in, int groom, uint64_t id, std::string& error);
    void bind(ID3D12GraphicsCommandList* cmd, const Inst& in);
    void uav(ID3D12GraphicsCommandList* cmd);
    void record_body(ID3D12GraphicsCommandList* cmd);

    bool ready_ = false;
    std::string note_;
    ID3D12Device* device_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;
    ID3D12DescriptorHeap* heap_ = nullptr;
    ID3D12RootSignature* mesh_root_ = nullptr;
    ComPtr<ID3D12RootSignature> root_, draw_root_;
    ComPtr<ID3D12PipelineState> bclear_, bsplat_, bflood_, bresolve_, vclear_, vsplat_, sim_, strands_, dclear_, dsplat_, dresolve_, clear_, raster_, shade_;
    ComPtr<ID3D12PipelineState> draw_, draw_depth_, cast_;
    ComPtr<ID3D12Resource> density_, body_, grid_, vgrid_, vis_, near_, posed_;
    struct Surface { ComPtr<ID3D12Resource> r; UINT points = 0; };
    std::vector<Surface> surfaces_;
    std::vector<std::pair<uint64_t, int> > worn_;
    struct Hat { uint64_t id = 0; float plane[4] = {}, gap[4] = {}; };
    std::vector<Hat> hats_;
    std::vector<std::unique_ptr<Groom> > grooms_;
    Inst inst_[kMaxBodies];
    std::vector<Body> bodies_;
    std::vector<std::vector<float> > body_bones_;
    Settings set_;
    Frame frame_;
    int live_ = 0;
    UINT   vis_pixels_ = 0;                         // what vis_ holds
    struct Retired { ComPtr<ID3D12Resource> r; int frames; };
    std::vector<Retired> retired_;                  // a frame in flight may still read it
    void size_vis(UINT w, UINT h);
    UINT64 bytes_ = 0;
    std::vector<Report> report_;
};

}  // namespace engine

#endif  // ENGINE_HAIR_SYSTEM_H

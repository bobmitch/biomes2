#pragma once
// ---------------------------------------------------------------------------
// The ballistic particle system (ADR-008 phase 2, decision 4): a persistent
// GPU pool, a CPU-fed spawn queue, and one integrate pass a frame.
//
// THE POOL IS PER-KIND RING SLICES. Each kind owns a contiguous run of
// `budget` slots and a cursor that only rises; a spawn writes at
// begin + cursor % budget. Decision 3 asks that a kind over its cap drop
// the OLDEST and never the newest, so a burst always shows something --
// and a ring is exactly that, with no free list, no compaction and no
// atomics in the integrate pass.
//
// The CPU owns the cursors and rolls each burst's count, because it knows
// every spawn and allocation is then trivial and deterministic; the GPU
// does the per-particle work. Nothing here is saved or gameplay-
// authoritative: a particle is a moment, as the felling debris is.
//
// It draws nothing yet. The draw, the emit bindings and the spawn from
// land_swing are the rest of phase 2.
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "engine/particles/particle_sort.h"
#include "engine/particles/particle_table.h"
#include "engine/render/local_lights.h"

namespace engine {

class Particles {
public:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    // At most this many particles per burst, which also sets the spawn
    // dispatch's width -- nothing is stored per particle here, so it costs
    // only threads in one dispatch.
    //
    // It was 64 and a row asking for more was CLAMPED IN SILENCE, which
    // made particles.json lie about its own numbers: a dust cloud asking
    // for 112 motes got 64, and the puff it was tuned for never existed.
    // A cloud is visible only because its motes OVERLAP -- each spends a
    // sixteenth of its pixels as coverage -- so a count quietly cut in
    // half is not a smaller cloud, it is no cloud. The loader now REFUSES
    // a count over this rather than clamping it.
    static const UINT kMaxPerBurst = 256;
    static_assert(int(kMaxPerBurst) == particles::kMaxBurstCount,
                  "the loader refuses counts over kMaxBurstCount; keep them equal");
    static const UINT kMaxRequests = 256;   // bursts queued between records
    // Two frames in flight, as the renderer has: the group readback a
    // frame writes is read when that frame index comes round again, which
    // is the one place its fence is known to have been waited for.
    static const UINT kFrames = 2;
    // A burst joins an existing group if its origin is within this of the
    // group's -- a group is ONE EMITTER, and a campfire's bed is half a
    // metre across. Two fires further apart than this get a light each.
    static const float kGroupMerge;
    // ...and a group with nothing live is only free once no burst has gone
    // into it for this long, because the live count is a frame or two old
    // and a group that has just taken its first burst still reads empty.
    static const unsigned kGroupStale = 10;

    struct Frame {
        UINT index = 0;          // which of kFrames: whose readback this fills
        float dt = 0.0f;
        float time = 0.0f;
        float wind_dir[2] = {1.0f, 0.0f};
        float drift[2] = {0.0f, 0.0f};
        float wind_speed = 0.0f;
        float gust = 0.0f;
        float cover_from = 0.5f;
        float cover_to = 1.5f;
        // The near field's volume, for collision and shelter. `bound` 0
        // means no world: nothing collides and nothing is sheltered.
        int nf_origin[3] = {0, 0, 0};
        int nf_dims[3] = {128, 64, 128};
        int bound = 0;
        // The sea (ADR-026): a colliding particle that falls through its
        // still level ends there. `sea_on` false: there is no sea.
        float sea_level = 0.0f;
        bool  sea_on = false;
    };

    // `mesh_root` is the TERRAIN's root signature, which the draw runs
    // on as the rocks, mushrooms and forage do -- the frame's constants,
    // the shadow table, the local lights and the near field's probes are
    // already bound there, and the pool goes in its root SRV at t0.
    // Passing null builds the simulation only, which is what the
    // headless test wants.
    bool init(ID3D12Device* device, const particles::ParticleTable& table,
              ID3D12RootSignature* mesh_root, std::string& error);
    bool ready() const { return ready_; }
    UINT pool_size() const { return pool_size_; }
    const particles::ParticleTable& table() const { return table_; }

    // Queue a burst of `kind` at `pos` aimed along `dir`. Returns how many
    // particles it will spawn, or 0 if the request queue is full this
    // frame -- the trample map's rule: `add` stops when it is full, and
    // whoever emitted first wins.
    // `radius` scatters the origin over the EMITTER -- half a metre for a
    // campfire, a few centimetres for a torch -- so a spark leaves from
    // somewhere in the flame rather than from one point. Negative takes
    // the row's own `emit.radius_m`.
    // `size` scales the row's size_m for this burst (the emitter's, like
    // the radius: one flame row serves a campfire and a torch), and
    // `count`, when positive, replaces the row's rolled count -- for a
    // running emitter that knows its own rate.
    int emit(int kind, const float pos[3], const float dir[3], float radius = -1.0f,
             float size = 1.0f, int count = 0);
    size_t queued() const { return reqs_.size(); }
    // A JET: a burst off something MOVING, along a line, at a speed of its
    // own -- water off a stretch of a ship's bow. The row's speeds are
    // multiplied by `speed` (so a row meant for this gives them as shares),
    // every particle starts with `carry`, and the origins are scattered over
    // `span` either side of `pos`. `life` scales the row's lives.
    struct Jet {
        float pos[3] = {0, 0, 0}, dir[3] = {0, 1, 0};
        float carry[3] = {0, 0, 0}, span[3] = {0, 0, 0};
        float speed = 1.0f, life = 1.0f, radius = -1.0f, size = 1.0f;
        int   count = 1;
    };
    int emit_jet(int kind, const Jet& j);

    // Spawn, then integrate. `world` is a GPU handle to a two-entry table
    // (the occupancy SRV, then the top-surface SRV), or {0} for no world.
    void record(ID3D12GraphicsCommandList* cmd, const Frame& f,
                D3D12_GPU_DESCRIPTOR_HANDLE world);

    // For tests: copy the pool out and read it. One particle is 48 bytes,
    // laid out as particles.hlsl's `Particle`.
    struct Readback {
        float pos[3]; float life;
        float vel[3]; float size;
        unsigned kind; float life0;
        unsigned seed; unsigned pad;
    };
    // Draws every live CUTOUT particle as a camera-facing quad, lit and
    // depth-writing like any other opaque surface. The caller has the
    // terrain's root signature and its constants bound.
    void record_draw(ID3D12GraphicsCommandList* cmd);
    // ...and the ADDITIVE ones, which must be recorded after every opaque
    // pass in the scene: they write no depth, so anything drawn later
    // paints over them (particles.cpp says what that cost).
    void record_draw_additive(ID3D12GraphicsCommandList* cmd);
    // Turn the ADDITIVE pass off on its own, leaving the cutout one. For
    // the headless guard: the two passes draw into the same two targets,
    // so a pixel count over the whole layer cannot tell them apart -- and
    // that blindness is what had the additive pass filed as broken for a
    // day when it was working and merely dim.
    void set_additive(bool on) { draw_additive_ = on; }

    // --- FLAME CARDS (docs/adr-025, "The flame") ---------------------------
    // One small fire -- a carried torch, a candle -- drawn as ONE upright
    // card holding a procedural flame (shaders/flame_cards.hlsl), where a
    // column of flame particles read as separate drops. Set each frame
    // before record_draw_additive, which draws them after the additive
    // particles in the same blend. At most kMaxFlameCards; past that the
    // rest are dropped.
    struct FlameCard {
        float base[3]; float width;    // the flame's foot, its width (m)
        float lean[3]; float height;   // the tip's offset as a share of the height; the height (m)
        float seed;    float time;     // its own noise; the clock (s, wrapped)
        float nits;    float style;    // the core's luminance; 1 a candle (a blue foot), 0 a torch, -1 one of a campfire's
    };
    static const UINT kMaxFlameCards = 256;
    void set_flame_cards(const std::vector<FlameCard>& cards) { cards_ = cards; }
    size_t flame_cards() const { return cards_.size(); }

    // --- the TRANSLUCENT pass (docs/adr-013, phase 1) ----------------------
    // Soft alpha, which the two passes above cannot carry: one is
    // alpha-TESTED and the other commutes. This one draws AFTER the
    // composite, where the sea draws, so it applies its own haze and has
    // the depth copy for the soft intersection (decision 1). It owns a
    // root signature of its own because of that -- a single blended
    // target, no DSV, and the post chain's textures rather than the
    // scene's.
    struct TransFrame {
        float view_proj[16];
        float cam_pos[3], cam_fwd[3];
        float near_plane, far_plane;
        float cam_alt_km, cam_sky, fog_on, fog_near, fog_log_ratio;
        float sky_sun_dir[3], sky_moon_dir[3], sun_disk[3], moon_disk[3];
        float hfog[3][4];
        float key_dir[3], key_lux[3], sky_mean[3];   // phase 3: six-way needs light
        float key_open = 1.0f;   // the clouds' mean sunlit share (the spray pass alone)
        // THE FIRES UNDER THE PLUMES (decision 5), filled by the renderer
        // from its own light list: xyz, range, then candela. The caller
        // picks them -- this layer has no light list and wants none.
        int   emitters = 0;
        float emit_pos[kTransEmitters][4] = {};
        float emit_lux[kTransEmitters][4] = {};
        bool sixway = true;
        unsigned width, height;
    };
    // `target` is the composited scene's format. `heap_slots` names where
    // in the renderer's heap the four textures this reads live -- the depth
    // COPY, the sky-view table, the aerial perspective and the mist, in
    // that order -- which are the sea's own, so this creates no descriptor
    // of its own. Separate from init() because it is a separate pipeline in
    // a separate part of the frame, and because a renderer with no post
    // chain has no use for it.
    bool init_translucent(DXGI_FORMAT target, const UINT heap_slots[7], std::string& error);
    // Draws onto `rtv` (in RENDER_TARGET), reading `table`: the renderer's
    // heap base, with the depth copy, the sky-view table, the aerial
    // perspective and the mist at their own slots in it.
    void record_draw_translucent(ID3D12GraphicsCommandList* cmd, UINT frame,
                                 const TransFrame& f, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                                 D3D12_GPU_DESCRIPTOR_HANDLE table);
    // THE SPRAY PASS (bow spray): soft cards of torn water, drawn along their
    // own velocity, in the same place and on the same root signature as the
    // translucent pass but UNSORTED -- water is one colour, and `over` of one
    // colour with itself comes out the same in any order. So it has no cap
    // from the sort, and a sheet can be hundreds of cards. `rtvs` are the
    // scene and the REACTIVE target, which it raises to its own coverage so
    // TAA and FSR do not smear water that is gone next frame.
    void record_draw_spray(ID3D12GraphicsCommandList* cmd, UINT frame, const TransFrame& f,
                           const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2], D3D12_GPU_DESCRIPTOR_HANDLE table);
    void set_spray(bool on) { draw_spray_ = on; }
    // As any_translucent(): could any spray still be alive.
    bool any_spray() const { return draw_spray_ && spray_pso_ && spray_live_s_ > 0.0f; }
    void set_translucent(bool on) { draw_translucent_ = on; }
    bool translucent_ready() const { return trans_pso_ != nullptr; }
    // Whether anything translucent could still be ALIVE, which is what the
    // renderer gates recording the pass on.
    //
    // Gating on the TABLE alone was the first version and was measured to
    // be not enough: the pass walks the whole pool like the other two, and
    // with a translucent ROW in particles.json but nothing emitting it,
    // walking 22,600 dead slots a frame cost +0.28 ms at 1440p for a pass
    // that drew nothing at all. The CPU does not own life -- the GPU does
    // -- so this is the conservative answer: true from an emit until the
    // longest life that burst could have had has run out, false the rest
    // of the time, which in the shipping world is all of it.
    bool any_translucent() const { return any_translucent_ && (trans_always_ || trans_live_s_ > 0.0f); }
    // BIOMES_TRANS_DBG=1: flat magenta, no haze, no fade -- does the pass
    // run at all, asked before whether it is right.
    void set_translucent_debug(bool on) { trans_debug_ = on; }
    // The pass's OWN haze, off on its own: the A/B that measures
    // decision 1's claim, since the same element near and far must
    // move by very different amounts.
    void set_translucent_haze(bool on) { trans_haze_ = on; }
    // The SORT alone, leaving the pass drawing (docs/adr-013 phase 2). With
    // it off the list keeps the pool's own order, which is the mutation
    // every sorting check is measured against.
    void set_translucent_sort(bool on) { trans_sort_ = on; }
    // The shadow one element casts on ANOTHER (phase 4), alone:
    // with it off every element keeps all of the key light, which
    // is what phase 3 shipped.
    void set_translucent_group(bool on) { trans_group_ = on; }
    // Copy the sorted list back, for the guard. THE PIXELS CANNOT SEE
    // THIS: two adjacent captures of one scene differ on 193,190 pixels
    // by more than two levels on their own, which is drift and is far
    // more than two overlapping elements swapping order is worth. The
    // claim -- that the list is in non-increasing view depth -- is
    // exact and belongs in the list, not in a photograph of it.
    void set_translucent_readback(bool on) { trans_rb_ = on; }
    struct SortEntry { unsigned index; float key; };
    // The list as of the last frame that ran. Empty if it was not
    // asked for, or has not come back yet.
    bool read_translucent_list(std::vector<SortEntry>& out, unsigned& counted);
    // ...and what each kept of the key light, parallel to that list.
    bool read_translucent_shadow(std::vector<float>& out);

    // --- CPU-OWNED KINDS (docs/adr-014 decision 1) -------------------------
    // Smoke's behaviour runs on the CPU, where the flood's labels and the
    // BVH already are: "no readback, no GPU behaviour pass, no simulation
    // grid, nothing to keep in step between two copies of one truth". So
    // the CPU owns those elements outright and hands the GPU the finished
    // records each frame, and the GPU draws them like any other particle --
    // the sort, the group shadows and the six-way bake never learn that
    // anything is different.
    //
    // It is a straight COPY and not a compute pass, because a kind's slice
    // of the pool is CONTIGUOUS (the per-kind rings, ADR-008): one
    // CopyBufferRegion into `slice_begin(kind)`. `cs_integrate` leaves the
    // slice alone -- the row carries the flag in `colour.w` -- or it would
    // step what the CPU has already stepped.
    // The kind and colour WORDS a particle of this kind carries, packed
    // exactly as `cs_spawn` packs them, so a CPU-owned kind cannot drift
    // from the GPU's own packing and end up in the wrong draw pass.
    void packed_words(int kind, unsigned& kind_word, unsigned& colour_word) const;
    void write_cpu_slice(int kind, const void* records, int count);
    void record_readback(ID3D12GraphicsCommandList* cmd);
    const Readback* map_readback();

    // --- light groups (ADR-008 decision 7) ---------------------------------
    // What the reduction wrote for one group: where its live particles are
    // and how many. Matches GroupLight in particle_common.hlsli.
    struct GroupLight { float centre[3]; float alive; };

    // Take the readback this frame index last wrote. The caller must have
    // waited that frame's fence, which the renderer has by the time its
    // allocator comes back -- the same contract the light stats run on.
    void read_groups(UINT frame);
    // Every group that is alight, as ordinary local lights. They join the
    // renderer's existing importance sort (lumens over distance squared)
    // with no budget of their own, so a fire 5 m off beats a spark shower
    // 40 m off and there is no second policy to keep in step.
    void lights(std::vector<LocalLight>& out) const;
    const std::vector<GroupLight>& groups() const { return last_groups_; }
    int first_group(int kind) const { return first_group_[size_t(kind)]; }
    int slice_begin(int kind) const { return begin_[size_t(kind)]; }
    int slice_ring(int kind) const { return table_.kinds[size_t(kind)].budget; }

private:
    void pool_for_draw(ID3D12GraphicsCommandList* cmd, bool to_srv);
    // Which group a burst of `kind` at `pos` belongs to, local to the kind.
    int pick_group(int kind, const float pos[3]);

    bool ready_ = false;
    bool draw_additive_ = true;
    particles::ParticleTable table_;
    std::vector<int> begin_;        // each kind's slice start
    std::vector<unsigned> cursor_;  // ...and its ring cursor
    UINT pool_size_ = 0;
    unsigned seed_ = 0x9e3779b9u;

    struct Req {
        float pos_seed[4];
        float dir_count[4];
        unsigned kind;
        float radius;        // the emitter's own scatter; see particles.hlsl
        unsigned group;      // ...and which of its kind's light groups
        float size;          // the emitter's scale on the row's size_m
        float vel[4];        // the jet's: carried velocity, scale on speed
        float span[4];       // ... half its line, scale on life
    };
    std::vector<Req> reqs_;

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> spawn_pso_, integrate_pso_;
    ComPtr<ID3D12PipelineState> hit_reset_pso_, hit_spawn_pso_;
    ComPtr<ID3D12PipelineState> draw_pso_, draw_add_pso_;
    // The flame cards: their pipeline (the additive one's state), an upload
    // buffer per frame in flight, and which one this frame writes.
    ComPtr<ID3D12PipelineState> cards_pso_;
    ComPtr<ID3D12Resource> cards_up_[kFrames];
    FlameCard* cards_cpu_[kFrames] = {};
    UINT cards_ring_ = 0;
    std::vector<FlameCard> cards_;
    // The translucent pass's own (above): its root signature is not the
    // terrain's, because it draws after the composite.
    ComPtr<ID3D12RootSignature> trans_root_;
    ComPtr<ID3D12PipelineState> trans_pso_, spray_pso_;
    bool  draw_spray_ = true;
    float spray_live_s_ = 0.0f;
    void  fill_trans_cb(UINT frame, const TransFrame& f);
    ComPtr<ID3D12Resource> trans_cb_[kFrames];
    // One per frame in flight: the GPU copies out of it while the frame
    // runs, which is the mesher's brick-staging gotcha exactly.
    ComPtr<ID3D12Resource> cpu_up_[kFrames];
    std::vector<unsigned char> cpu_pending_;
    int cpu_kind_ = -1;
    void* trans_cb_cpu_[kFrames] = {};
    bool draw_translucent_ = true;
    bool trans_debug_ = false;
    bool trans_sort_ = true;      // --no-translucent-sort: the phase 2 A/B
    // The sorted list (docs/adr-013 phase 2): element 0 is the count, the
    // entries follow. Written by compute, read by the draw, so it changes
    // state twice a frame like the pool.
    ComPtr<ID3D12RootSignature> sort_root_;
    ComPtr<ID3D12PipelineState> clear_pso_, gather_pso_, sort_pso_, shadow_pso_;
    ComPtr<ID3D12Resource> trans_list_, trans_list_rb_;
    // Phase 4: what each element keeps of the key light once the
    // others have taken their share. One float an entry.
    ComPtr<ID3D12Resource> trans_shadow_, trans_shadow_rb_;
    bool trans_group_ = true;
    bool trans_rb_ = false;
    bool trans_haze_ = true;
    bool any_translucent_ = false;
    bool trans_always_ = false;   // BIOMES_TRANS_ALWAYS: hold the pass open
    float trans_live_s_ = 0.0f;   // how long a translucent element could still live
    ComPtr<ID3D12Resource> kinds_, pool_, readback_;
    // One a frame in flight: the GPU reads a frame's requests while the next
    // frame's are being written (CLAUDE.md's brick staging, again).
    ComPtr<ID3D12Resource> reqs_buf_[kFrames];
    ComPtr<ID3D12Resource> cursor_buf_, hits_;
    ComPtr<ID3D12PipelineState> group_pso_;
    ComPtr<ID3D12Resource> groups_, groups_rb_[kFrames];
    bool groups_pending_[kFrames] = {};
    // Where each kind's run of group slots starts, and how the CPU
    // remembers what it put in them: the EMITTER's place (for matching the
    // next burst) and when it last did, which is all the grouping needs.
    std::vector<int> first_group_;
    UINT group_count_ = 0;
    struct GroupCpu { float origin[3] = {0, 0, 0}; unsigned last = 0; bool active = false; };
    std::vector<GroupCpu> group_cpu_;
    std::vector<GroupLight> last_groups_;
    unsigned frames_ = 0;
};

}  // namespace engine

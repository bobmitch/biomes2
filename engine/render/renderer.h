// ---------------------------------------------------------------------------
// Device, swapchain, and the frame.
//
// Deliberately not a "graphics abstraction". Everything here is the minimum
// D3D12 the rest of Track B builds on -- descriptor heaps, per-frame command
// allocators, fence-value synchronisation -- and nothing is wrapped until
// there are two callers to justify the wrapper. See ADR-003 for why D3D12.
// ---------------------------------------------------------------------------
#ifndef ENGINE_RENDERER_H
#define ENGINE_RENDERER_H

#include <array>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "engine/render/fsr.h"
#include "engine/meshing/chunk_mesher.h"
#include "engine/streaming/streamer.h"
#include "engine/svdag/brick_store.h"
#include "engine/svdag/brick_pager.h"
#include "engine/field/world_gpu.h"
#include "engine/trees/tree_field.h"
#include "engine/trees/tree_renderer.h"
#include "engine/foliage/foliage_renderer.h"
#include "engine/foliage/undergrowth.h"
#include "engine/foliage/trample.h"
#include "engine/render/sky.h"
#include "engine/render/local_lights.h"
#include "engine/render/fog.h"
#include "engine/render/weather.h"
#include "engine/render/ocean_detail.h"
#include "engine/render/whitecaps.h"
#include "engine/render/wakes.h"
#include "engine/render/far_wakes.h"
#include "engine/render/clouds.h"
#include "engine/render/rain.h"
#include "engine/render/lightning.h"
#include "engine/render/trails.h"
#include "engine/render/canopy.h"
#include "engine/render/height_gi.h"
#include "engine/render/near_field.h"
#include "engine/build/build_lightmap.h"
#include "engine/render/build_field.h"
#include "engine/render/far_shadow.h"
#include "engine/render/scan_library.h"
#include "engine/render/forest_map.h"
#include "engine/render/foam_pattern.h"
#include "engine/rocks/rock_field.h"
#include "engine/rocks/rock_renderer.h"
#include "engine/particles/particles.h"
#include "engine/particles/spray_cards.h"
#include "engine/particles/sixway.h"
#include "engine/particles/ambient.h"
#include "engine/props/glow_mushrooms.h"
#include "engine/props/drops.h"
#include "engine/render/splats.h"
#include "engine/build/build_renderer.h"
#include "engine/props/forage.h"
#include "engine/character/character_renderer.h"

#include <functional>
#include <unordered_map>
#include <vector>

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <string>

namespace engine {

using Microsoft::WRL::ComPtr;

// Two frames in flight. The design's readback path wants 2-3 frames of
// latency, so this is the number that will matter later; it is here now
// because getting allocator recycling wrong is invisible until it is not.
static const UINT kFrameCount = 2;

// THREE back buffers, apart from the two frames in flight. With two, and
// vsync, a frame the GPU finishes a millisecond after the vblank has to wait
// for the one after it: anything over 16.7 ms became a locked 30 fps (a 19 ms
// frame measured exactly 30.0 by the hut in the bob1 save). A third buffer
// lets the GPU go straight on into the next frame while the last waits to be
// shown. It is worth more than that sounds, because the 30 fps lock FEEDS
// ITSELF: a GPU idle half of every frame clocks down, and the same view then
// measured 18.9 ms where it measures 12.1 running flat out -- so a frame that
// once fell to 30 stayed there. Measured at 4K on that save's walking view:
// two buffers 30.0 fps (GPU 18.9 ms), three 58.1 (GPU 12.1).
// BIOMES_BACK_BUFFERS=2 is the A/B. A waitable swap chain (frame latency 2)
// was tried on top and cost 5 fps (53.1). The frame resources stay indexed
// by `frame_` (0, 1) and only the swap chain's image by `back_`.
static const UINT kBackBuffers = 3;

// The design's cap on remeshing per frame. Without it, flying into an unloaded
// region meshes everything at once and the frame that does it is the one the
// player notices.
static const UINT kMeshBudgetPerFrame = 8;
// The cap is now a FLOOR: the budget grows while the GPU's meshing time stays
// under this, up to kMeshBudgetMax, and shrinks back when it does not. A fixed
// 8 used 0.5 ms of a 16.7 ms frame at 15 m/s and still made distant detail
// wait 30 frames. 4 ms is what leaves the 60 Hz frame room for the draw.
static const double kMeshTargetMs = 4.0;   // only with --adaptive-budget

struct ViewConstants {
    float cam_pos[3];    float time;
    float cam_fwd[3];    float aspect;
    float cam_right[3];  float tan_half_fov;
    float cam_up[3];     float pad0;
    // The character capsule, drawn by the raymarch. cap_r <= 0 means none.
    float cap_pos[3];    float cap_r;
    float cap_half;      float pad1[3];
};

// What the frame draws. Raymarch and Mesh render the same field from the same
// camera; the only intended difference is that one marches it and the other
// draws triangles built from it. Any other difference is a meshing bug, which
// is why the raymarch survives rather than being deleted once there is a mesh.
// The raymarch is not streamed -- it is the whole field, always.
// B1 had a third mode that raymarched the field directly. M1 retired it
// with the trivial field it was the only remaining caller of.
enum class Mode { Mesh, Wireframe };

struct FrameStats {
    // Readback: how many height patches came back, how stale they were, and
    // how far the surface they describe is from the field itself.
    unsigned long long patches_total = 0;
    UINT   patches_this_frame = 0;
    size_t collision_patches = 0;
    unsigned long long chunks_classified = 0;
    unsigned long long chunks_needing_mesh = 0;
    unsigned long long mesh_shapes_delivered = 0;
    size_t mesh_backlog = 0;
    size_t edit_bricks = 0;
    size_t edit_bytes = 0;
    UINT   bricks_uploaded = 0;
    size_t chunks_invalidated = 0;
    size_t edit_voxels = 0;
    size_t bricks_resident = 0;
    unsigned long long brick_evictions = 0;
    unsigned long long brick_misses = 0;
    unsigned long long brick_upload_deferrals = 0;
    UINT   readback_latency_frames = 0;
    size_t empty_resident = 0;
    float  height_residual_voxel = 0.0f;
    UINT   peak_slot_vertices = 0;
    UINT   peak_slot_indices = 0;
    float  height_residual_max = 0.0f;
    double height_residual_mean = 0.0;
    unsigned long long height_samples_checked = 0;
    size_t resident = 0, pending = 0, free_slots = 0;
    UINT   vertices = 0, indices = 0, overflowed = 0;
    UINT   meshed_this_frame = 0;
    UINT   mesh_budget = 0;        // what this frame was allowed
    double mesh_ms = 0.0;
};

// How far Renderer::original_depth will search: its table of lattice
// offsets is built out to this. Equal to player::kDigDepthMax, the most a
// tool's `dig.depth_m` may be (main.cpp asserts it).
constexpr float kOriginalDepthMax = 16.0f;

class Renderer {
public:
    // Returns false and fills `error` rather than throwing: the caller puts it
    // in a message box, which is the only diagnostic a windowed app has before
    // there is anything on screen.
    // debug_layer turns on D3D12 validation regardless of build config and
    // makes drain_debug_messages useful. Validation is the only way to see a
    // state or binding mistake: the symptom otherwise is an empty screen.
    bool init(HWND hwnd, std::string& error, bool debug_layer = false);

    // Writes every validation message produced so far to a file.
    void drain_debug_messages(const char* path);
    void dump_draw_args(const char* path);
    void render(const ViewConstants& view);
    // True once the GPU has gone (a TDR, a driver reset). The caller should
    // stop and quit: build/device_removed.txt holds what it was doing.
    bool device_is_lost() const { return device_lost_; }
    bool capture(const ViewConstants& view, const char* path, std::string& error);
    // --shake: frames recorded off screen with TAA history kept, then raw
    // captures (no warm-up, no history reset) of consecutive frames.
    void step_offscreen(const ViewConstants& view);
    void set_capture_raw(bool on) { capture_raw_ = on; }
    // --shot --ui: draw the overlay into the still as well.
    void set_capture_overlay(bool on) { capture_overlay_ = on; }
    void resize(UINT width, UINT height);
    void shutdown();

    // Recompiles every shader from disk. The whole of Track B's remaining work
    // is shader editing, so this stays reachable.
    bool reload_shaders(std::string& error);

    // --- Reloading what is DATA (ADR-015 phase 0) --------------------------
    // Both wait for the GPU before they touch anything: these rebuild
    // buffers a frame in flight may still be reading.
    //
    // game/data/particles.json. The pool's per-kind ring slices come out of
    // the table's budgets and a live particle carries its kind INDEX, so
    // the only honest answer is to throw the pool away -- which costs
    // nothing, since a particle is a moment and not a thing. On failure the
    // OLD table is put back; if even that fails the layer goes off and says
    // so, which is the one outcome this cannot make atomic.
    bool reload_particles(std::string& error);
    // game/data/pieces.json. The caller re-points Structures and Placement
    // and restores the placed pieces by id; this does the GPU half -- the
    // per-type meshes, the scan rows and the surface cache's atlas. A scan
    // name the library has not got cannot arrive this way (the texture
    // arrays are built once in init): `missing_scan` names the first such
    // and the piece draws its procedural grain until a restart.
    bool reload_builds(const build::PieceTable* table, std::string& missing_scan,
                       std::string& error);

private:
    // The passes that hang off the particle table once its pool is up.
    bool reload_particle_passes(const particles::ParticleTable& table, std::string& error);

public:

    // Off for benchmarking: with vsync on, every measurement reads 60 and
    // says nothing about how much headroom there is.
    void set_vsync(bool on) { vsync_ = on; }
    bool vsync() const { return vsync_; }
    UINT width() const { return width_; }
    UINT height() const { return height_; }
    // THE RENDER SIZE (ADR-024 phase 2): what the scene and the post chain up
    // to TAA draw at, the window's times the render scale; upscaled to the
    // window after TAA. Graphics, "Render scale"; --render-scale <k>.
    UINT render_width() const { return rw_; }
    UINT render_height() const { return rh_; }
    float render_scale() const { return render_scale_; }
    void set_render_scale(float k);
    bool upscaling() const { return rw_ != width_ || rh_ != height_; }
    // THE UPSCALER (ADR-024 phase 3): 0 our TAA, 1 AMD FSR (Graphics,
    // "Upscaler"; --fsr). FSR stands in for TAA at every render scale.
    void set_upscaler(int mode);
    int upscaler() const { return fsr_want_ ? 1 : 0; }
    bool fsr_active() const { return fsr_want_ && fsr_.ready() && !fsr_failed_ && mode_ != Mode::Wireframe; }
    // What the passes after TAA read: an image at the window's size.
    bool out_upscaled() const { return upscaling() || fsr_active(); }
    std::string upscaler_name() const;
    // What the LAST FRAME used (record_post): the report is written after
    // shutdown, which takes FSR's context away.
    const std::string& last_upscaler() const { return last_upscaler_; }
    const std::string& fsr_available() const { return fsr_.available(); }
    bool last_frame_fsr() const { return last_fsr_; }
    const std::string& upscaler_note() const { return fsr_.why(); }
    // FSR's reactive and transparency masks (ADR-024 phase 4); --no-fsr-masks.
    void set_fsr_masks(bool on) { fsr_masks_ = on; }
    bool fsr_masks() const { return fsr_masks_; }
    // For the report: FSR's loader loaded, its context made, a dispatch failed.
    void fsr_state(bool& loaded, bool& context, bool& failed) const {
        loaded = fsr_.loaded(); context = fsr_.ready(); failed = fsr_failed_;
    }

    // Drawn over the finished frame, straight onto the back buffer, in
    // render() only -- capture() never calls it, so a --shot holds no UI.
    // The callee may bind its own descriptor heap: nothing after it in the
    // command list needs the renderer's.
    using Overlay = std::function<void(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE, UINT, UINT)>;
    void set_overlay(Overlay o) { overlay_ = std::move(o); }
    // Waits until the GPU has finished everything submitted so far.
    void flush() { wait_for_gpu(); }
    bool tearing_available() const { return tearing_ok_; }
    // What the slot pool is actually holding, after a capture: per-chunk
    // vertex and index counts against the caps, and memory against the GPU.
    void slot_report(const char* path);
    void set_mode(Mode m) { mode_ = m; }
    Mode mode() const { return mode_; }

    const FrameStats& stats() const { return stats_; }

    const WorldGpu& world() const { return world_; }

    // The weather (weather.h): the wind every swaying thing shares and the sea
    // it raises. Automatic unless overridden; --sea-state and [ ] set the
    // storm dial (0 calm, 1 gale), --wind a speed. update_weather(t) is
    // called by record_scene with the frame's clock, and by anything (the
    // physics sync) that needs this frame's sea before the frame is drawn.
    void  set_sea_state(float s) { weather_.set_storm(s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s)); }
    float sea_state() const { return weather_now_.storm; }
    // Whether the last frame's eye was under the water (below the surface over
    // it: water is everything under sea level), and how far under it.
    bool  camera_underwater() const { return cam_under_; }
    float camera_water_depth() const { return cam_under_depth_; }
    Weather& weather() { return weather_; }
    const WeatherState& weather_state() const { return weather_now_; }
    const WwSea& sea() const { return sea_; }
    const WwSwash& swash() const { return swash_; }
    void  update_weather(double t);
    void  set_water(bool on) { water_ = on; }
    // Screen-space reflections on the sea (F7, --no-ssr).
    void  set_ssr(bool on) { ssr_on_ = on; }
    bool  ssr() const { return ssr_on_; }
    // The RT scene's trees lean with their meshes (tree_sway.h); off for A/B.
    float cloud_shadow_soft() const { return clouds_.settings().shadow_soft; }
    void set_cloud_shadow_soft(float m) { clouds_.set_shadow_soft(m); }
    float cloud_crisp() const { return clouds_.settings().crisp; }
    void set_cloud_crisp(float k) { crisp_set_ = k; clouds_.set_crisp(k); }
    // The high ice cloud (archetypes.json clouds.cirrus) and the stars; 0 none.
    float cloud_cirrus() const { return clouds_.settings().cirrus; }
    void set_cloud_cirrus(float k) { cirrus_set_ = k; clouds_.set_cirrus(k); }
    float stars() const { return stars_; }
    // The golden hours (archetypes.json `sky`): how many times slower the sun
    // crosses the horizon (Sky::solar_hour), and how far the picture's hues are
    // pushed while it does (post.hlsl golden_grade; 0 leaves them alone).
    float golden_stretch() const { return Sky::golden_stretch(); }
    void set_golden_stretch(float k) { golden_stretch_set_ = k; Sky::set_golden_stretch(k); }
    float golden_hues() const { return golden_hues_; }
    void set_golden_hues(float k) { golden_hues_set_ = golden_hues_ = k; }
    // This frame's push: the dial, by the sun, the cloud and the open sky.
    float golden_now() const;
    void set_stars(float k) { stars_ = k; }
    // The sky's light by the way a surface faces, and the green light through
    // the crowns (lighting.hlsli); 0 is the old one colour from everywhere.
    float sky_facing() const { return sky_facing_; }
    void set_sky_facing(float k) { sky_facing_ = k; }
    float leaf_bounce() const { return leaf_bounce_; }
    void set_leaf_bounce(float k) { leaf_bounce_ = k; }
    void set_gi_clouds(bool on) { gi_clouds_ = on; }
    void set_clouds(bool on) { clouds_on_ = on; }
    // The clouds' march: 0 a quarter of the render size each way, 1 half, 2
    // full (Graphics, "Cloud resolution"; --cloud-quality).
    void set_cloud_quality(float q);
    float cloud_quality() const { return float(clouds_.quality()); }
    bool  clouds() const { return clouds_on_; }
    const Clouds& cloud_layer() const { return clouds_; }
    // Rain (ADR-005 C3): from the clouds' precipitation, or fixed with
    // --rain <0..1> (negative: automatic). Shift+F3 / --no-rain.
    void  set_rain(float k) { rain_override_ = k; }
    float rain_override() const { return rain_override_; }
    void  set_rain_on(bool on) { rain_on_ = on; }
    bool  rain_on() const { return rain_on_; }
    float rain_intensity() const;
    // The rain that is FALLING, drawn or not: what the game's rules ask, so
    // turning the clouds or the drops off does not keep a fire dry.
    float rain_falling() const {
        const float k = rain_override_ >= 0.0f ? rain_override_ : weather_now_.rain;
        return k > 1.0f ? 1.0f : k;
    }
    // The wet world (ADR-005 C4): the surfaces' wetness and the puddles, from
    // the weather's rain history; fixed with --wet <0..1> (both at once).
    void  set_wet(float k) { wet_override_ = k; }
    float wet_override() const { return wet_override_; }
    void  wetness(float& wet, float& puddle) const;
    // How wet the crowns are: drips under the trees, after the rain too.
    float drips() const;
    // Lightning (ADR-005 C5): the strike this frame, if any. --lightning
    // <dist> <bearing_deg> forces one for a still.
    const Strike& strike() const { return strike_; }
    // How much of the sky's light a storm deck lets down (ADR-005 C5): 1
    // under anything but a heavy deck of tall cloud, 0.2 under a closed
    // cumulonimbus. Every sky term, the haze and the clouds' own ambient.
    float storm_dim() const;
    void haze_shade(float out[4]) const;   // the haze's terrain shadow constants (haze.hlsli)
    bool haze_shadow_on_ = std::getenv("BIOMES_NO_HAZE_SHADOW") == nullptr;   // A/B
    // The exploration fog (haze.hlsli): layered height fog that limits how
    // far the low land can be seen. On by default; --height-fog <k> scales it
    // (and turns it on), --no-height-fog turns it off.
    void set_height_fog(bool on) { hfog_on_ = on; }
    void set_height_fog_scale(float k) { hfog_scale_ = k; }
    bool  height_fog() const { return hfog_on_; }
    float height_fog_scale() const { return hfog_scale_; }
    // Its extinction at an altitude now (1/m), for the shot report.
    float height_fog_sigma(float y) const {
        if (!hfog_on_ || !fog_on_ || !fog_map_.built()) return 0.0f;
        return fog_map_.height_sigma(y, world_.params().sea_level,
                                     fog_map_.valley_factor(time_hours_, weather_now_.wind_speed)) *
               fog_density_ * (1.0f + 1.5f * rain_intensity()) * hfog_scale_ * height_fog_low_sun();
    }
    // Its density scale for the sun's elevation now: thinner at dawn and dusk
    // (archetypes.json fog.layers.low_sun).
    float height_fog_low_sun() const { return fog_map_.low_sun_factor(sky_frame().sun_elevation_deg); }
    float height_fog_valley() const { return fog_map_.valley_factor(time_hours_, weather_now_.wind_speed); }
    // Strikes seen since start (distinct), ground strikes among them, and
    // frames drawn with a flash lit -- the schedule's instrument.
    unsigned strikes_seen() const { return strikes_seen_; }
    double weather_time() const { return weather_t_; }
    unsigned ground_strikes_seen() const { return ground_strikes_seen_; }
    unsigned long long flash_frames() const { return flash_frames_; }
    Lightning& lightning() { return lightning_; }
    // A bolt the GAME calls down at (x, z), from the next frame: Lightning::
    // summon on the frame clock. Returns the strike's life in seconds.
    float summon_strike(float x, float z, float brightness = 1.0f) {
        lightning_.summon(x, z, weather_t_ + 1.0e-4, brightness);
        return 1.2f;
    }
    void set_lightning(bool on) { lightning_on_ = on; }
    bool lightning_on() const { return lightning_on_; }
    void  set_wave_detail(bool on) { detail_on_ = on; }
    // Wakes, ripples and splashes (ADR-026 phase 1): what presses on the
    // water this frame. Taken and cleared by the next render.
    void  set_wake_sources(const std::vector<Wakes::Source>& s) { wake_sources_ = s; }
    // THE SEA STAYS OUT OF A SHIP: up to kHullMasks planked hulls, each its
    // pose and its lines' numbers (build::HolkasLines); the sea draws no
    // pixel inside one (water.hlsl `in_hull`). A raft's deck is above the
    // water and needs none.
    struct HullMask {
        float pos[3] = {0, 0, 0};
        float q[4] = {0, 0, 0, 1};
        float beam = 3.0f, draft = 1.0f, freeboard = 0.95f, z_stern = -4.35f, z_bow = 4.45f;
    };
    static const int kHullMasks = 4;
    void  set_hull_masks(const std::vector<HullMask>& m) { hull_masks_ = m; }
    // The numbers for both windows (the fine one's derived), and where the
    // fine one is centred this frame: the player (the camera if not set).
    void  set_wake_tuning(const Wakes::Tuning& t);
    void  set_wake_focus(float x, float z) { wake_focus_[0] = x; wake_focus_[1] = z; wake_focus_set_ = true; }
    Wakes& wakes_fine() { return wakes_fine_; }
    Wakes& wakes() { return wakes_; }
    FarWakes& far_wakes() { return far_wakes_; }
    const FarWakes& far_wakes() const { return far_wakes_; }
    void set_far_wakes(bool on) { far_wakes_on_ = on; }
    // What the sea's far wake reads this frame (far_wake.h's buffer), for a
    // test to evaluate the same function on the CPU.
    FarWakes::Params far_wake_params() const;
    // The sun focused on a shallow bed (ADR-026): --no-caustics is the A/B.
    void  set_caustics(bool on) { caustics_on_ = on; }
    const Wakes& wakes() const { return wakes_; }
    bool  wave_detail() const { return detail_on_; }
    const OceanDetail& ocean() const { return ocean_; }
    // LOD transitions: hold the outgoing chunk until its replacements are
    // meshed, then dither-cross-fade over `frames`. See Streamer.
    void  set_lod_hold(bool on) { streamer_.set_lod_hold(on); }
    void  set_lod_fade_frames(int n) { streamer_.set_fade_frames(n); }
    void  set_measure_holes(bool on) { streamer_.set_measure_holes(on); }
    // Surface-first streaming (default on) and the GPU-time budget (default
    // off -- see adaptive_budget_). Both switchable for A/B.
    void  set_prioritise(bool on) { streamer_.set_prioritise(on); }
    void  set_lod_align(bool on) { streamer_.set_align(on); }
    void  set_ring_hysteresis(bool on) { streamer_.set_ring_hysteresis(on); }
    // 1 tints the skirt curtain magenta, 2 tints sharp creases cyan.
    void  set_mesh_debug(float m) { mesh_debug_ = m; }
    // Surface texture: 0 flat, 1 noise detail (default), 2 metric grid, 3 both.
    void  set_texture_mode(float m) { texture_mode_ = m; }
    float texture_mode() const { return texture_mode_; }
    void  set_adaptive_budget(bool on) {
        adaptive_budget_ = on;
        if (!on) mesh_budget_ = kMeshBudgetPerFrame;
    }
    const Streamer& streamer() const { return streamer_; }
    // 0 real shading, 1 depth, 2 foam, 3 normal, 4 displacement.
    void  set_water_debug(float m) { water_debug_ = m; }
    float water_debug() const { return water_debug_; }
    bool  water() const { return water_; }

    // Mesh one chunk and compare its density grid against the CPU generator.
    // Returns false only if the GPU work failed; disagreement is reported in
    // the numbers, not as an error.
    bool probe_field(const float origin[3], float voxel, const char* path,
                     std::string& error);

    // What residency costs: how tall the band is over each column, how much
    // of that is terrain and how much is margin, and how many chunks that
    // works out to. Reading only; it changes nothing.
    void band_report(const char* path) const;

    // Is the shading normal the surface's normal? field_normal takes a
    // central difference with a half-voxel arm, which is 0.25 m at LOD 0 and
    // 32 m at LOD 7. This meshes one chunk at each voxel size and compares
    // every stored normal against the CPU gradient taken at a SMALL arm.
    void normal_check(const char* path);

    // The edit overlay. Digging goes through here, and the renderer takes care
    // of uploading what changed and re-meshing what it touched.
    BrickStore& edits() { return edits_; }

    // Trees. The field is the authority on which trees stand (CPU, layer 8);
    // the caller adds what has been felled as extra instances -- logs and
    // stumps, posed by physics -- every frame they move.
    TreeField&             tree_field() { return tree_field_; }
    // Layer 9's rocks: placement, drawing, colliders (--no-rocks).
    RockField&             rock_field() { return rock_field_; }
    RockRenderer&          rocks() { return rocks_; }
    void set_rocks(bool on) { rocks_on_ = on; }
    bool rocks_on() const { return rocks_on_; }
    // Glowing mushrooms in the caves (engine/props/glow_mushrooms.h;
    // --no-mushrooms): populated near the camera, a light per cluster.
    GlowMushrooms&         mushrooms() { return mushrooms_; }
    // Items lying on the ground (engine/props/drops.h, ADR-009 decision
    // 12b; --no-drops): what a billeted log leaves, and later what a
    // destroyed building piece refunds.
    Drops&                 drops() { return drops_; }
    const Drops&           drops() const { return drops_; }
    void set_drops(bool on) { drops_on_ = on; }
    // Blood on the ground (docs/adr-018 phase 4): splats.h.
    Splats&                splats() { return splats_; }
    void set_splats(bool on) { splats_on_ = on; }
    // What the player has built (engine/build/, ADR-009 phase 2;
    // --no-build). The renderer owns the DRAW; the structures map itself
    // lives in the window loop, as the felling does.
    build::BuildRenderer&  builds() { return builds_; }
    // THE BUILDING'S SURFACE CACHE (docs/adr-012 phase 0). The allocator
    // and the atlas; what --build-test and the shot report read is on the
    // class itself.
    const build::BuildLightmap& build_lightmap() const { return build_lm_; }
    // The flat value phase 0 fills with: 1.0 is the identity, and anything
    // else is the mutant that proves the sample is in the shading path.
    void set_build_lightmap_fill(float v) { build_lm_.set_fill(v); }
    float build_lightmap_fill() const { return build_lm_.fill(); }
    // A/B: the pieces still draw, and the cache is not consulted.
    void set_build_lightmap(bool on) { build_lm_on_ = on; }
    // The allocation run by hand, for a test that drives the allocator
    // over a piece map of its own rather than through a frame.
    void build_lightmap_sync(const build::Structures& s) { build_lm_.sync(s); }
    // ADR-012 phase 1: the trace, leaving the atlas read and holding the
    // flat open-ground answer. The A/B for what TRACING is worth, beside
    // --no-build-lightmap's for what the whole layer is worth.
    // How many pieces are waiting to be traced: what a placement or a
    // removal re-queued, and so how long its light takes to follow.
    size_t build_lightmap_dirty() const { return build_lm_.dirty(); }
    void set_build_trace(bool on) { build_lm_.set_trace(on); }
    bool build_trace_on() const { return build_lm_.tracing(); }
    bool build_lightmap_on() const { return build_lm_on_; }
    // Built once the piece table has loaded: it needs the device and the
    // terrain's root signature, which only the renderer has.
    bool init_builds(const build::PieceTable* table, std::string& error);
    void set_build_draw(bool on) { build_on_ = on; }
    // Scan sets to load beside the terrain's and the bark's, BEFORE init:
    // the piece table is read after the renderer starts, and the texture
    // arrays are built once.
    void set_extra_scans(const std::vector<std::string>& names) { extra_scans_ = names; }
    // The built pieces' scans, for A/B (--no-build-scans): off draws the
    // procedural grain the layer had before.
    void set_build_scans(bool on) { builds_.set_scans(on); }
    bool build_scans() const { return builds_.scans(); }
    // This frame's ghost, or null: the piece about to be placed.
    void set_ghost(const build::Ghost* g) { ghost_ = g; have_ghost_ = g != nullptr; if (g) ghost_copy_ = *g; }
    // The piece map, for drawing AND for the building's own sky visibility
    // (build_gi.h). NOT for the near field or the sky-access flood any
    // more: phase 3 voxelised the pieces into their 1 m lattice and a 1 m
    // lattice cannot represent a doorway -- a 1 m door reads as sealed and
    // a 2 m one as open ground, a 72x step for one metre of width. The
    // boxes go to the shader instead, where a ray meets the geometry.
    void set_structures(const build::Structures* s) { structures_ = s; }
    // `--no-build-gi`: the pieces are still DRAWN and still collide, and
    // the lighting is not told they are there. The A/B for phase 3's
    // lighting half, and the control --leak-test measures its sealed hut
    // against.
    void set_build_gi(bool on) { build_gi_ = on; }
    bool build_gi() const { return build_gi_; }
    // A local light's bounce fill (local_lights.hlsli kLocalFill), live:
    // 0 takes it out, which is the A/B for anything that looks like a
    // second shadow round a campfire.
    void set_local_fill(float k) { local_fill_ = k; }
    // FIRE BY DAY (renderer.cpp, fire_gain): how far a flame's, a spark's,
    // an ember's and a burning piece's glow follow the eye up into daylight.
    // 0 the authored night nits at every hour, 1 as bright against the scene
    // at noon as at midnight; 0.9 ships. Live, the tuning panel's Lighting group.
    void set_fire_day(float k) { fire_day_ = k < 0.0f ? 0.0f : k; }
    float fire_day() const { return fire_day_; }
    float fire_gain() const;
    // The streaks behind what is in flight (trails.h), all of them, every frame.
    void set_trails(const std::vector<TrailSegment>& s) { trails_.set(s); }
    float local_fill() const { return local_fill_; }
    // How far towards the light the fill's visibility is tested from. 0 is
    // the direct light's own shadow, which is what ships: any reach at all
    // lights the shadow NEAR the thing casting it, which is backwards.
    void set_local_fill_reach(float m) { local_fill_reach_ = m; }
    float local_fill_reach() const { return local_fill_reach_; }
    // The cascades' normal offset, in texels: acne on rough ground against
    // light leaking along the foot of anything vertical.
    void set_shadow_normal_offset(float t) { shadow_normal_offset_ = t; }
    float shadow_normal_offset() const { return shadow_normal_offset_; }
    void set_shadow_bias(float m) { shadow_bias_ = m; }
    float shadow_bias() const { return shadow_bias_; }
    // How much of the outside a SEALED room keeps. It is 0, and has been
    // since 2026-12-03: it was 0.05 while a 1 m lattice could only say
    // "sealed", as a guard against a room metering at the display's black,
    // and once the geometry answered unaided the constant was deciding the
    // look rather than guarding it. The boards' gaps belong to a piece's
    // own transmission (ADR-012 phase 4). Reaches only the CPU evaluation
    // now -- what --leak-test and --build-test meter -- since nothing in
    // the shading knows about a building. `--build-enclosure`.
    void set_build_floor(float k) { build_floor_ = k; }
    float build_floor() const { return build_floor_; }
    // How strongly a surface's own facing modulates the enclosure
    // (ADR-010 decision 3): 0 is the scalar this layer used to be, one
    // number for every surface in a room however it faced. Since ADR-011
    // phase 4 it reaches only the CPU's own evaluation -- what
    // --build-test and --leak-test assert about the arithmetic -- because
    // a probe's rays carry the direction in their SH and need no payload.
    void set_build_dir(float k) { build_dir_ = k; }
    float build_dir() const { return build_dir_; }
    // HOW MUCH OF A ROOM'S LIGHT COMES FROM A LAMP (ADR-010 decision 7):
    // the gain on what an emissive piece puts in. 0 is `--no-build-emit`
    // -- the piece still glows, and the room it is in does not light up --
    // which is the A/B for anything that looks like light from nowhere.
    // SINCE ADR-012 PHASE 3 IT IS THE SURFACE CACHE that carries it, so the
    // dial goes there too: the gain is baked into a texel, and the cache
    // re-traces what is standing when it moves.
    void set_build_emit(float k) { build_emit_ = k; build_lm_.set_emit(k); }
    // What a STATIC local light's bounce is worth in the surface cache;
    // 0 leaves every light lit and shadowing and tells the cache
    // nothing, which is the A/B and what a decorative light does by its
    // own `bounce` flag.
    void set_build_light_bounce(float k) { build_lm_.set_light_bounce(k); }
    float build_light_bounce() const { return build_lm_.light_bounce(); }
    size_t build_bounce_lights() const { return build_lm_.bounce_lights(); }
    float build_emit() const { return build_emit_; }
    // How many pieces in reach give light off, and what one of them puts
    // on a surface at an exact point (lux). With a normal it is the
    // COSINE-WEIGHTED answer, which the volume deliberately does not
    // store; --build-test section 24 measures the two against each other.
    size_t build_emitters() const { return build_field_.emitters(); }
    void build_emit_at(const float p[3], float out[3], const float n[3] = nullptr,
                       bool exact = false) const {
        build_field_.emit_at(p, out, n, exact);
    }
    // The same scalar the field holds, evaluated EXACTLY at a point. The
    // renderer takes it at the camera every frame, for the AIR there;
    // --leak-test asks it about a hut it has just built.
    // What a cell of the build field would hold at an exact point, before
    // any floor, normal or gain: the volume is this sampled on a grid, so
    // comparing the two IS what the lattice costs (ADR-010 phase 4).
    void build_field_raw(const float p[3], float out[4]) const { build_field_.raw_at(p, out); }
    float build_enclosure_at(const float p[3], const float n[3] = nullptr) const {
        return build_field_.enclosure_at(p, build_floor_, n, build_dir_);
    }
    size_t build_boxes() const { return build_field_.boxes(); }
    // How many pieces were in reach before BG_BOXES cut the list, and
    // whether that cap bound: a piece past it is silently not in the
    // field at all (ADR-010 decision 12). The shot report prints both.
    size_t build_boxes_total() const { return build_field_.boxes_total(); }
    bool build_capped() const { return build_field_.capped(); }
    // What a building leaves of the open sky at the EYE, accumulated: the
    // scalar the haze and the mist in a room are scaled by.
    float build_cam_enclosure() const { return build_cam_enclosure_; }
    // How much of the OUTSIDE reaches the eye, for the ear (ADR-020): the
    // heightfield GI's geometric open sky there (a cave or a deep pit is
    // near 0) times what a building leaves. Geometry only, never light.
    float ear_openness() const { return (hfgi_on_ ? hfgi_.camera_open() : 1.0f) * build_cam_enclosure_; }
    // WHAT A BUILDING LEAVES THE PLAYER'S BODY this frame (light_bodies):
    // the share of the sky and bounce it keeps, and the lamps' light on it
    // in lux. 1 and 0 in the open, or with the body not drawn.
    float player_room_open() const { return player_room_[0]; }
    const float* player_room_emit() const { return player_room_ + 1; }
    // The A/B: off, every body is lit as the open air (BIOMES_NO_BODY_ROOM=1
    // at start; --no-body-room).
    void set_body_room(bool on) { body_room_ = on; }
    float body_room_ms() const { return body_room_ms_; }   // CPU, this frame
    // How much harder a flame at `p` gutters than it would in still air:
    // 1 indoors or in a dead calm, up to 2.5 in a strong wind. The weather
    // reaching a fire, sheltered by what is built. --leak-test asks it
    // either side of a wall. `id` caches the shelter per light (~0u: ask).
    float flame_draught(const float p[3], uint32_t id = ~0u) const;
    // FLAME CARDS (docs/adr-025): the small fires drawn as one procedural
    // flame each rather than as flame particles. Off falls back to the
    // particles (main.cpp's flame_frame asks). --no-flame-cards.
    void set_flame_cards(bool on) { flame_cards_on_ = on; }
    bool flame_cards_on() const { return flame_cards_on_; }
    // A BODY ON FIRE (docs/adr-034): one tongue rooted at `at`, the foot of its
    // card. `vel` is the body's, which it trails behind; `light` that body's.
    struct BodyFlame { float at[3], vel[3], width, height; uint32_t key, light; };
    void set_body_flames(const std::vector<BodyFlame>& f) { body_flames_ = f; }
    // The share of the wind that reaches a flame at `p`: 0 with built
    // pieces within 5 m along three or more of the four horizontal axes,
    // 0.5 along two, else 1.
    float flame_shelter(uint32_t id, const float p[3]) const;
    // How many of the four horizontal axes from a flame meet a built piece
    // within 5 m, and how far along each (-1: none). flame_shelter's rule.
    int flame_walls(const float p[3], float dist[4]) const;
    // Where a flame's wander has taken it at clock `t` (the GPU record's
    // `wob`), returning its draught. For the shot report.
    float flame_offset(const LocalLight& L, float t, float out[3]) const;
    // How much the wind is allowed to make a flame gutter. 1 ships; 0
    // takes the weather out of it and leaves every flame at its
    // authored flicker, which is the A/B.
    float flame_draught_gain() const { return flame_draught_; }
    void set_flame_draught(float k) { flame_draught_ = k < 0.0f ? 0.0f : k; }
    // How far a flame luminous centre wanders, which is what moves the
    // shadows it throws. 1 ships; 0 pins it and the shadows stand still.
    float flame_wander_gain() const { return flame_wander_; }
    void set_flame_wander(float k) { flame_wander_ = k < 0.0f ? 0.0f : k; }
    // A piece came or went inside this world box (ADR-009 decision 8,
    // phase 3). The same three things a dig tells, minus the terrain
    // mesher: a building is not in the field, so no chunk is remeshed.
    void build_changed(const float lo[3], const float hi[3]);
    // Something a local light could be casting changed inside this world
    // box: a dig, a piece placed or taken, a log come to rest. Every
    // shadowed light whose range reaches the box redraws its faces AT ONCE
    // rather than within four seconds (ADR-010 decision 8a).
    void shadows_changed(const float lo[3], const float hi[3]);
    // The foliage bake's `bare` mask for a tile, the build layer's half:
    // no grass grows up through a floor. (The forage's own is beside it.)
    void build_clear_tops(int sx0, int sz0, float* tops);
    // Throw a burst of `id` (a kind in game/data/particles.json) from
    // `pos`, aimed along `dir`. Returns how many were spawned, 0 if the
    // kind is unknown or the frame's queue is already full.
    int                    emit_particles(const char* id, const float pos[3], const float dir[3],
                                          float radius = -1.0f, float size = 1.0f,
                                          int count = 0);
    // ... off something moving, along a line (Particles::Jet).
    int                    emit_jet(const char* id, const Particles::Jet& j);
    // The share of the ground the sun reaches through these clouds, by their
    // cover: a mean over the sky, not the shadow at a point.
    float                  clouds_sunlit() const;
    void                   set_spray(bool on) { particles_.set_spray(on); }
    void                   set_particles(bool on) { particles_on_ = on; }
    // The additive pass alone, for the guard's third capture.
    void                   set_particles_additive(bool on) { particles_.set_additive(on); }
    // The light a lighting kind's groups cast, for A/B. The particles are
    // drawn either way: this is the ILLUMINATION, which is the thing
    // decision 7 is about and the thing a pixel count over the layer
    // cannot otherwise tell from the glow.
    void                   set_particle_lights(bool on) { particle_lights_on_ = on; }
    // Layer C (ADR-008 decision 5), for A/B and for the cost measurement.
    void                   set_ambient_field(bool on) { ambient_on_ = on; }
    const AmbientField&    ambient_field() const { return ambient_; }
    bool                   particle_lights() const { return particle_lights_on_; }
    // Copy the pool out every frame, for the headless guard: nothing else
    // can see whether a particle was drawn, and 240 KB a frame is only
    // worth paying when something is asking.
    void                   set_particle_readback(bool on) { particle_readback_ = on; }
    // The TRANSLUCENT pass alone (docs/adr-013 phase 1), leaving the other
    // two drawing: the A/B every check in --translucent-test is measured
    // against, and `--no-translucent` on the command line.
    void                   set_particles_translucent(bool on) { particles_.set_translucent(on); }
    void                   set_translucent_debug(bool on) { particles_.set_translucent_debug(on); }
    void                   set_translucent_haze(bool on) { particles_.set_translucent_haze(on); }
    void                   set_translucent_sort(bool on) { particles_.set_translucent_sort(on); }
    // SIX-WAY lighting alone (docs/adr-013 phase 3), leaving the pass
    // drawing with phase 1's flat stand-in: no self-shadowing at all.
    void                   set_sixway(bool on) { sixway_on_ = on; }
    // THE FIRE UNDER THE PLUME (ADR-013 decision 5), and its A/B: the
    // fires stay lit and the elements stay drawn, and the translucent
    // layer is not told they are there. With it off a plume over a
    // campfire at night is lit by the MOON, which is what it was until
    // 2026-12-06 -- a dark smudge over the brightest thing in frame.
    void                   set_translucent_emit_light(bool on) { trans_emit_light_ = on; }
    // How many fires the last frame handed it, for the shot report. The
    // SELECTION is the half that can break silently; the shading is in
    // plain sight in any still with a fire in it.
    int                    translucent_emitters() const { return trans_emitters_; }
    void                   set_translucent_group(bool on) { particles_.set_translucent_group(on); }
    bool                   read_translucent_shadow(std::vector<float>& out) {
        return particles_.read_translucent_shadow(out);
    }
    const SixWay&          sixway() const { return sixway_; }
    void                   set_translucent_readback(bool on) { particles_.set_translucent_readback(on); }
    bool                   read_translucent_list(std::vector<Particles::SortEntry>& out,
                                                 unsigned& counted) {
        return particles_.read_translucent_list(out, counted);
    }
    // What the live particles were doing at the last frame's readback.
    bool                   particle_stats(int& live, float& lo_y, float& hi_y, float& mean_speed);
    // ...and how many of ONE kind are alive there, -1 if the pool could not
    // be read; with `centre` given, only those within `radius` of it. The
    // place is what separates a kind's sources: a dust puff at the landing
    // site came from `on_hit` and one thrown in front of the camera did
    // not, and a bare count over the kind cannot tell them apart.
    int                    particle_live_kind(const char* id,
                                              const float centre[3] = nullptr,
                                              float radius = 0.0f);
    // The POOL as the last readback left it, so a guard can look at WHERE
    // the particles are rather than only how many. ADR-014 phase 1 asserts
    // on positions and says why: a plume in frame changes 16,196 pixels
    // over 32 levels where two captures of the same dead scene change
    // 14,755, so a pixel count cannot see smoke at all. Null unless
    // set_particle_readback(true) and the pool has come back.
    const Particles::Readback* particle_pool(unsigned& count) {
        count = particles_.pool_size();
        if (!particles_on_ || !particles_.ready()) return nullptr;
        return particles_.map_readback();
    }
    int                    particle_kind_index(const char* id) const {
        return particles_.table().find(id);
    }
    const Particles&       particles() const { return particles_; }
    Particles&             particles() { return particles_; }
    void set_mushrooms(bool on) { mushrooms_on_ = on; }
    // Picks the mushroom nearest along the camera's ray within `reach` of
    // `hand` and in front of the terrain the ray meets: true if one was.
    bool pick_mushroom(const float eye[3], const float dir[3], const float hand[3], float reach);
    // Layer 10's plants to pick (engine/props/forage.h; --no-forage):
    // streamed round the camera, ripe by the game clock below.
    Forage&                forage() { return forage_; }
    void set_forage(bool on) { forage_on_ = on; }
    bool forage_on() const { return forage_on_; }
    // The game's clock, game seconds since day 1 at 00:00 (the window loop's,
    // engine/player/survival.h): what the plants ripen by.
    void   set_game_time(double s) { game_time_ = s; }
    double game_time() const { return game_time_; }
    // The ripe plant the camera's ray is on, within `reach` of `hand`, in
    // front of whatever terrain the ray meets.
    bool aim_forage(const float eye[3], const float dir[3], const float hand[3], float reach, Forage::Hit& out);
    // The STRUCK kind (a sapling) the ray meets, in front of the terrain.
    bool aim_forage_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                           Forage::Hit& out);
    // The player's character (engine/character/): the pack is chosen before
    // init (--character), and the caller poses it every frame.
    void set_character_pack(const std::string& path) { character_pack_ = path; }
    CharacterRenderer&     character() { return character_; }
    // STRAND HAIR (docs/adr-029). The table (game/data/hair.json) is read before
    // init; hair_groom grows a groom on a model the first time it is asked for
    // (a tenth of a second or so) and gives its index, -1 with none.
    HairSystem&            hair() { return hair_; }
    const hair::HairTable& hair_table() const { return hair_table_; }
    int                    hair_groom(const std::string& id, const CharacterModel& model);
    int                    player_groom() const { return player_groom_; }
    // F12: hair.json again, the player's groom grown afresh; the creatures' are
    // asked for again by whoever keeps them. A table that fails is refused.
    bool                   reload_hair(std::string& error);
    // Before init: a groom of hair.json for the player in place of the pack's own.
    // The scan row leather clothes are shaded with (character.hlsl, class 15); -1 none.
    int                    leather_row() const { return leather_row_; }
    int                    wool_row() const { return wool_row_; }     // ... class 16
    // What the player's hair lies on: their skin and these garments. A surface for
    // wear_hair_surface, which takes -1 for the skin alone.
    int                    hair_surface_over(const std::vector<const CharacterModel*>& worn, std::string& error);
    void                   set_player_hat(const float* plane, const float* gap) { hair_.set_hat(CharacterRenderer::kPlayerHairId, plane, gap); }
    void                   wear_hair_surface(int s) { hair_.wear(CharacterRenderer::kPlayerHairId, s); }
    void                   set_hair_style(const std::string& id) { hair_style_ = id; }
    // The bodies a creature reload is about to free: no groom is kept for them.
    void                   hair_forget_bodies();
    const std::string&     hair_note() const { return hair_note_; }
    // The canopy shell past the trees' draw distance (forest_map.h; --no-forest-shell).
    void set_forest_shell(bool on) { forest_on_ = on; }
    const TreeRenderer&    trees() const { return trees_; }
    // The overdraw instrument (tree_renderer.h), for the report modes.
    bool tree_overdraw_begin(std::string& error) {
        wait_for_gpu();
        return trees_.overdraw_begin(queue_.Get(), width_, height_, error);
    }
    bool tree_overdraw_read(std::vector<uint32_t>& out, std::string& error) {
        wait_for_gpu();
        const bool ok = trees_.overdraw_read(queue_.Get(), out, error);
        trees_.overdraw_end();
        return ok;
    }
    // Per-pass GPU timing and pipeline statistics (gpu_profile.h), for
    // --gpu-profile. Off by default; while on, every pass is serialised.
    GpuProfiler& profiler() { return prof_; }
    void set_profiling(bool on) { prof_.set_enabled(on); }
    // THE LIVE READOUT (F2, game/scripts/profile.lua). Two kinds of window,
    // half a second each, taken in turn: the frame's own GPU time with no
    // barriers between passes (what the frame really costs), and then pass
    // by pass with each pass serialised behind a barrier (where it goes).
    // The second is a little slower than the first, and the readout shows
    // both so the difference is seen rather than hidden.
    struct LiveGpu {
        bool valid = false;            // a pass-by-pass window has closed
        double frame_ms = 0.0;         // the whole frame, passes overlapping
        double serial_ms = 0.0;        // the sum of the serialised passes
        std::vector<std::pair<std::string, std::pair<double, double> > > passes;   // mean, max
    };
    void set_live_profile(bool on);
    bool live_profile() const { return live_on_; }
    void live_profile_tick(double wall_dt);
    const LiveGpu& live_gpu() const { return live_gpu_; }
    TreeDrawSettings&      tree_settings() { return tree_settings_; }
    void set_trees(bool on) { trees_on_ = on; }
    // The trees' depth prepass (tree_renderer.h); on by default, --no-tree-prepass for A/B.
    void set_tree_prepass(bool on) { trees_.set_prepass(on); }
    bool tree_prepass() const { return trees_.prepass(); }
    // The ground cover's depth prepass (foliage.hlsl); --no-grass-prepass for A/B.
    void set_grass_prepass(bool on) { foliage_.set_prepass(on); }
    bool grass_prepass() const { return foliage_.prepass(); }
    // The terrain's depth prepass: each terrain pixel shaded once. On by
    // default; --no-terrain-prepass and the Terrain tunable for A/B.
    void set_terrain_prepass(bool on) { terrain_prepass_ = on; }
    bool terrain_prepass() const { return terrain_prepass_; }
    // Ground cover: the grass, and the undergrowth with it. --no-foliage and G for A/B.
    void set_foliage(bool on) { foliage_on_ = on; }
    bool foliage_on() const { return foliage_on_; }
    FoliageSettings& foliage_settings() { return foliage_settings_; }
    // Where something has stood in the ground cover (trample.h). Add this
    // frame's capsules to it; the renderer records and fades it.
    TrampleMap& trample() { return trample_; }
    // Bushes, ferns and flowers (engine/foliage/undergrowth.h). They go with
    // the ground cover's switch; --no-undergrowth takes them out alone.
    Undergrowth& undergrowth() { return undergrowth_; }
    void set_undergrowth(bool on) { undergrowth_on_ = on; }
    bool undergrowth_on() const { return undergrowth_on_; }
    // A blow at a bush: what Undergrowth::strike says, and once it is broken
    // the grass comes back under it and the lights' shadows lose it.
    Undergrowth::Blow strike_bush(uint64_t id, float damage, float push_x, float push_z);
    const FoliageRenderer& foliage() const { return foliage_; }
    // THE SWARD UNDER SOMEONE STANDING at (x, feet_y, z), for stealth:
    // FoliageRenderer::grass_at's expectation, then zero where nothing grows
    // under THEM -- feet more than half a metre off the generated ground (a
    // deck, a dug pit, a ledge, the water), an edit reaching the surface, or
    // a piece standing on the ground there. Whatever the render toggle says:
    // the grass is part of the world, not of the picture.
    void grass_at(float x, float z, float feet_y, float& height_m, float& density) const;
    bool foliage_counts(uint32_t out[4], std::string& error) {
        wait_for_gpu();
        return foliage_.read_counts(queue_.Get(), out, error);
    }
    // Sun shadows, three cascades. On by default; --no-shadows and L for A/B.
    void set_shadows(bool on) { shadows_on_ = on; }
    bool shadows() const { return shadows_on_; }
    // The post chain (post.hlsl). All on by default; Y, O and J in the window.
    void set_taa(bool on) { taa_on_ = on; hist_valid_ = false; }
    bool taa() const { return taa_on_; }
    void set_ao(bool on) { ao_on_ = on; }
    bool ao() const { return ao_on_; }
    // How dark it is, as a power of the computed openness: 1 as computed.
    void set_ao_strength(float k) { ao_strength_ = k < 0.0f ? 0.0f : (k > 4.0f ? 4.0f : k); }
    float ao_strength() const { return ao_strength_; }
    void set_contact(bool on) { contact_on_ = on; }
    bool contact() const { return contact_on_; }
    void set_post_debug(float d) { post_debug_ = d; }
    // Moving surfaces write their own motion vectors (motion.hlsli); off,
    // everything is reprojected by depth as before them (--no-motion).
    void set_motion(bool on) { motion_on_ = on; }
    bool motion() const { return motion_on_; }
    // Exposure and tonemap (ADR-004 L1). Metered by default; a fixed EV100
    // (> -100) overrides the meter. Tonemap 0 is the pre-L1 display path
    // (no exposure), 1 AgX, 2 a fitted ACES.
    void set_ev_comp(float stops) { ev_comp_ = stops; }
    float ev_comp() const { return ev_comp_; }
    void set_ev100_fixed(float ev) { ev100_fixed_ = ev; }
    float ev100_fixed() const { return ev100_fixed_; }
    // Dark vision: darkness underground and at night comes from the eye and
    // the display, never from added light. No ambient floor in any lighting:
    // it would relight sealed spaces, flatten a torch's contrast and make
    // emitters worth less. The defaults are here, not in archetypes.json:
    // there is no exposure block there, and these are the eye's, not the
    // world's. The tuning panel's Exposure group sets them live.
    struct DarkVision {
        // How far down the eye adapts (EV100) with NOTHING lighting the view,
        // by its share of open sky (camera_open): under the open sky at night,
        // and with none over it -- a tunnel, a cave. Blended between, so a
        // shaft or a cave mouth passes smoothly. These make the unlit dark;
        // they must not hold down a lit one (floor_lit, below).
        float floor_open = -0.5f;
        float floor_under = 1.5f;
        // INDOORS THE EYE KEEPS ITS DAYLIGHT, LESS THIS MANY STOPS.
        //
        // The two floors above are the TERRAIN's, and they are absolute
        // because what they describe is: a sealed cave reads 0.001 nits, so
        // +1.5 makes it black and nothing else has to be said. A sealed
        // TIMBER ROOM is a thousand times brighter than that -- about 1 nit
        // against a cave's 0.001 -- so +1.5 never comes near binding, the
        // meter keys a windowless shed at noon to middle grey, and a room
        // that is physically 150x darker than the field outside renders as
        // a comfortably lit room. That is the whole of what made a sealed
        // room "look wrong" once its light was right.
        //
        // So where the eye is enclosed BY A BUILDING (BuildField::
        // camera_enclosure: 1 in the open, 0 sealed, and a doorway in
        // between) the floor becomes THE OPEN SKY'S OWN EXPOSURE less this
        // many stops: walk in from a field and your eye does not adapt all
        // the way. It is relative rather than absolute because that is the
        // thing being modelled -- at night the sky's own exposure is low,
        // this never binds, and a lamp-lit room is the lamp's; and a cave
        // is not a building, reads 1, and nothing underground moves.
        // 0 switches it off (--indoor-stops 0).
        float indoor_stops = 8.0f;
        // A light in the view sets the exposure. The CPU sums the illuminance
        // the torch and every fire in clear view (a physics ray) put on the
        // ground under the eye -- where the player looks; at the eye itself, a
        // torch carried by a camera 22 m up counted in full and lit nothing in
        // view; between lit_lux_lo and lit_lux_hi lux that becomes a light
        // presence 0..1, which lowers the floor towards floor_lit and, in a
        // dark scene only, keys the meter on the lit part of the view -- the
        // mean of its 70th-97th percentiles `lit_key` stops over middle grey
        // -- instead of the mean of a mostly dark frame. Before this a
        // torch-lit tunnel (walls 0.05-0.2 nits) was held 1-3 stops under
        // middle grey by floor_under.
        float floor_lit = -2.0f;
        float lit_key = 1.5f;
        float lit_lux_lo = 0.03f, lit_lux_hi = 0.3f;
        // Adaptation, one time constant each way (seconds). The darkness is
        // the floors', not a wait: a slow rod phase (2 s for 4 stops, then
        // 20-40 s) took 75 s to settle a torch-lit tunnel entered from
        // daylight, and read as the eye "opening up" on an artificial dark.
        float dark = 0.8f;
        float light = 0.3f;
        // The display's dark floor (ps_final, after the tonemap): true black
        // lifted towards a dark blue-grey, this share of the display range;
        // and colour fading out below `threshold` scene nits (gone by a tenth
        // of it) -- rod vision, with the Purkinje shift's blue.
        bool  on = true;
        float lift = 0.015f;
        // A moonlit meadow is ~0.005 nits and goes grey; a torch-lit tunnel
        // is 0.05-0.2 and keeps its colour (0.05 greyed its darkest quarter,
        // 0.3 the whole wall).
        float threshold = 0.015f;
        // The player's Brightness (Graphics, saved): a display gamma, 1 none.
        float brightness = 1.0f;
    };
    DarkVision& dark_vision() { return dark_; }
    // A ray through the application's physics (terrain near the player,
    // trunks, rocks): metres to the first hit within `len`, or < 0 for none.
    // Dark vision uses it to find the ground under the eye and whether a light
    // is in clear view of it. None set: the eye's own height, every light.
    void set_ray_query(std::function<float(const float from[3], const float dir[3], float len)> f) { ray_query_ = std::move(f); }
    // Dark vision's light presence, 0..1 (DarkVision::floor_lit), and the
    // illuminance behind it (lux at the eye from visible local lights).
    float light_presence() const { return light_presence_; }
    float light_lux_at_eye() const { return light_lux_eye_; }
    // The exposure a grey card would be metered at standing in the OPEN
    // under this hour's sun and sky (EV100), from the atmosphere rather
    // than from the picture -- so it is the same number inside a room,
    // where the picture cannot say. DarkVision::indoor_stops is measured
    // down from it. The key light at a level ground's cosine plus the
    // hemisphere's own irradiance, at 18% albedo.
    float outdoor_ev100() const;
    // The illuminance on a body at `p` (lux, luminance): the key light's beam
    // if the physics ray towards it is clear, thinned by the cloud cover's
    // mean (not the shadow map at p -- that is on the GPU); the sky's light
    // times the eye's open sky (HeightGi::camera_open -- the camera's, which
    // rides the player); and every local light in clear view, the carried
    // torch always. What creatures see the player by (ADR-007).
    float illuminance_at(const float p[3]) const;
    const DarkVision& dark_vision() const { return dark_; }
    // A simulated time step for the eye's adaptation instead of the wall
    // clock's (< 0: the wall clock), so a timed test is the same curve
    // however fast it renders.
    void set_post_dt_override(float s) { post_dt_override_ = s; }
    float post_dt_override() const { return post_dt_override_; }
    // The PCSS taps' rotation (shadow.hlsli): -1 the shipping per-pixel,
    // per-frame turn (or BIOMES_PCSS), 1 FIXED -- what a test comparing two
    // stills wants, since a 16-frame still keeps some of the per-frame
    // turn's grain and it differs capture to capture.
    void set_pcss_mode(int m) { pcss_mode_ = m; }
    // Called before every frame a CAPTURE renders, warm-up included: what
    // the window loop would have run between frames and a still does not
    // (the fires' sparks and flames). With it, `warm` frames rather than
    // sixteen, so a running emitter reaches its steady state.
    void set_capture_tick(std::function<void()> f, int warm = 16) {
        capture_tick_ = std::move(f);
        capture_warm_ = warm < 16 ? 16 : warm;
    }
    // The exposure state as the GPU last left it: adapted log2 nits, the
    // exposure multiplier, EV100, this frame's target log2 nits. Read back
    // per frame, a frame or two late (immediately after step_offscreen).
    const float* live_exposure() const { return live_expo_; }
    void set_tonemap(unsigned mode) { tonemap_ = mode; }
    unsigned tonemap() const { return tonemap_; }
    // Depth of field (post.hlsl's DoF section), Valheim's kind: an autofocus
    // on what the view looks at, held between `min_focus` and `max_focus`,
    // and only what lies beyond the focus blurs. `strength` 1 blurs the
    // horizon by 1% of the screen's height whatever the focus; the blur goes
    // as 1 - F/d (Unity's built-in curve, Valheim's), half of it at twice the
    // focus. The radius is capped at `max_blur` of the screen's height.
    // Looking at the sky focuses on it whatever `max_focus` is, which limits
    // the focus on land and sea.
    struct DepthOfField {
        bool  on = true;
        float strength = 0.5f;
        float min_focus = 50.0f;     // m: Valheim's own default
        float max_focus = 6000.0f;   // m
        float focus_time = 0.3f;     // s, the focus's time constant
        float max_blur = 0.025f;     // of the screen's height
        float fixed_focus = 0.0f;    // m; 0 autofocus
    };
    DepthOfField& depth_of_field() { return dof_; }
    // Nearer than this the autofocus does not look: the player's own body,
    // between a third-person camera and what it is looking at. 0 none.
    void set_dof_ignore(float m) { dof_ignore_ = m; }
    void set_agx_saturation(float s) { agx_saturation_ = s; }
    void set_agx_power(float p) { agx_power_ = p; }
    float agx_saturation() const { return agx_saturation_; }
    float agx_power() const { return agx_power_; }
    // Time of day (ADR-004 L2), hours 0..24. The sun, the moon, the sky and
    // every light the scene uses follow it.
    void  set_time_of_day(float hours);
    float time_of_day() const { return time_hours_; }
    const SkyFrame& sky_frame() const { return sky_frame_; }

    // Local lights (ADR-004 L3). A torch carried at the camera; lights
    // placed in the world (returns the light's id); their shadows, on by
    // default, off for A/B.
    void set_carried_torch(bool on) { torch_on_ = on; }
    bool carried_torch() const { return torch_on_; }
    // Where the carried torch is held: a world point (the character's hand
    // in third person), or nullptr for beside the eye as before.
    void set_torch_anchor(const float* p) {
        torch_anchored_ = p != nullptr;
        if (p) for (int k = 0; k < 3; ++k) torch_anchor_[k] = p[k];
    }
    uint32_t add_light(const LocalLight& l) {
        lights_.push_back(l);
        lights_.back().id = next_light_id_++;
        return lights_.back().id;
    }
    // Take one away by the id `add_light` gave back. A placed piece that
    // burns owns a light for as long as it stands (ADR-010 decision 7: a
    // flame is a local light, not a surface), so something has to be able
    // to put it out.
    bool remove_light(uint32_t id) {
        for (size_t i = 0; i < lights_.size(); ++i)
            if (lights_[i].id == id) {
                lights_.erase(lights_.begin() + ptrdiff_t(i));
                return true;
            }
        return false;
    }
    // A light that moves with something (a thrown torch): false if it has gone.
    bool move_light(uint32_t id, const float pos[3]) {
        for (LocalLight& l : lights_)
            if (l.id == id) {
                for (int k = 0; k < 3; ++k) l.pos[k] = pos[k];
                return true;
            }
        return false;
    }
    void clear_lights() { lights_.clear(); }
    const std::vector<LocalLight>& lights() const { return lights_; }
    size_t light_count() const { return lights_.size() + (torch_on_ ? 1 : 0); }
    void set_light_shadows(bool on) { light_shadows_on_ = on; }
    bool light_shadows() const { return light_shadows_on_; }
    struct LightStats {
        uint32_t lights = 0;          // sent to the GPU this frame
        uint32_t shadowed = 0;        // with a shadow ready
        uint32_t faces_drawn = 0;     // shadow faces redrawn this frame
        uint32_t chunk_draws = 0;     // terrain chunk draws in those faces
        uint32_t body_redraws = 0;    // lights whose faces were redrawn for the player's body alone
        uint32_t flame_redraws = 0;   // wandering flames whose faces were redrawn this frame (their own budget)
        uint32_t body_faces = 0;      // faces the body was drawn into
        // From the cluster pass, read back a couple of frames late.
        uint32_t overflowed = 0, max_in_cluster = 0, clusters_lit = 0, cluster_items = 0;
    };
    const LightStats& light_stats() const { return light_stats_; }

    // Volumetric mist (ADR-004 L4). On by default; N in the window and
    // --no-fog for A/B; a density multiplier for tuning.
    void set_fog(bool on) { fog_on_ = on; fog_hist_valid_ = false; }
    bool fog() const { return fog_on_; }
    void set_fog_density(float k) { fog_density_ = k; }
    // Bare ground past the near field (scan_library.h GroundLook): live.
    GroundLook& ground_look() { return ground_look_; }
    // Rock (scan_library.h RockLook): live.
    RockLook& rock_look() { return rock_look_; }
    float fog_density() const { return fog_density_; }
    const FogMap& fog_map() const { return fog_map_; }
    // The fog's authored settings, live: the layers and the mist's top are
    // read every frame, so a tuning panel can move them without a rebake.
    // The per-biome density map is baked once and does NOT follow.
    FogSettings& fog_settings() { return fog_map_.settings(); }
    // GPU time of the post chain's parts, ms, smoothed over frames: the
    // atmosphere's tables, the mist's inject and integrate, the whole chain.
    // Frame-time A/B cannot resolve passes this small on a noisy machine.
    struct PostTimes { float atmosphere = 0, mist_inject = 0, mist_integrate = 0, post_total = 0; };
    const PostTimes& post_times() const { return post_times_; }

    // Hardware ray tracing (ADR-004 L5/L6: RT shadows, their denoiser, the
    // traced sky, DDGI, leaf cutouts) was REMOVED; git tag `rt-last` holds it.
    // Shadows are the cascades and PCSS, GI the heightfield's.
    // L6's canopy shade: the canopy map (canopy.h) in gi_sky_visibility.
    void set_canopy(bool on) { canopy_on_ = on; }
    bool canopy() const { return canopy_on_; }
    unsigned canopy_trees() const { return canopy_.trees_last_frame(); }
    unsigned long long canopy_builds() const { return canopy_.builds(); }
    // The screen-space bounce (ADR-004 L6's no-RT experiment): OFF by
    // default (--ssgi, X). It measured 1-2% more light in shade for 0.3 ms --
    // the bounce that matters here comes from terrain and canopy off screen
    // or behind the camera.
    void set_ssgi(bool on) { ssgi_on_ = on; if (!on) ssgi_valid_ = false; }
    // The heightfield GI (ADR-004 L6, height_gi.h): the diffuse GI
    // (--no-hfgi, Z).
    void set_hfgi(bool on) { hfgi_on_ = on; }
    // The near field (near_field.h): light under the top surface. --no-near-field for A/B.
    void set_near_field(bool on) { near_on_ = on; }
    bool near_field_on() const { return near_on_; }
    const NearField& near_field() const { return near_; }
    NearField&       near_field() { return near_; }
    NearField::Schedule& near_field_schedule() { return near_.schedule(); }
    // Parallax occlusion on the scans' height (pom.hlsli; --no-pom, P).
    void set_pom(bool on) { pom_on_ = on; }
    bool pom() const { return pom_on_; }
    // How deep the parallax reads: a multiplier on every scan set's own
    // depth_m (assets/textures/scans.json), terrain, rocks, bark and the
    // built wood alike. Graphics, "Parallax depth".
    void set_pom_depth(float k) { pom_depth_ = k < 0.05f ? 0.05f : (k > 3.0f ? 3.0f : k); }
    float pom_depth() const { return pom_depth_; }
    // The scans' anisotropic filtering (terrain, rocks, character, bark): 1
    // trilinear, 2, 4 (default), 8 or 16 -- rounded to a power of two. Live:
    // it picks which of the sampler heap's fixed samplers s5's table points
    // at. --aniso <n>, Graphics.
    void set_scan_aniso(float k);
    float scan_aniso() const { return scan_aniso_; }
    // Sun shadow quality: 0 low, 1 medium (the default), 2 high, 3 very
    // high, 4 ultra. It sets the cascades' resolution, which is what a
    // dappled wood is limited by, and with it the atlas and its memory --
    // 64, 256, 256, 576 and 1024 MB. High is the same memory as medium:
    // the near two draw into a 4096 slice either way and only use half of
    // it at medium. Above high the cost is leaf-card FILL in cascade 0,
    // not the memory -- see the table in CLAUDE.md.
    // Live: the atlas is rebuilt and every cascade redrawn.
    // --shadow-quality <0..3>, Graphics.
    void set_shadow_quality(float q);
    float shadow_quality() const { return float(shadow_quality_); }
    // Its cost in bytes, for the options screen and startup.txt.
    size_t shadow_bytes() const {
        return size_t(shadow_atlas_) * shadow_atlas_ * 4u * kCascades;
    }
    // The cascades as configured: the atlas's side, a cascade's own
    // resolution inside its slice, and the metres one of its texels covers
    // (its last fit; 0 before the first frame). The shot report prints them.
    UINT shadow_atlas_res() const { return shadow_atlas_; }
    UINT cascade_res(UINT c) const { return cascade_res_[c < kCascades ? c : 0]; }
    // Cascade 0's far edge in metres: the quality level's second axis.
    float cascade_split0() const { return cascade_split0_; }
    float cascade_texel(UINT c) const { return cascades_[c < kCascades ? c : 0].texel; }
    static UINT cascade_count() { return kCascades; }
    // The scans' sampler for the current setting, for s5's table.
    D3D12_GPU_DESCRIPTOR_HANDLE scan_sampler() const;
    bool hfgi() const { return hfgi_on_; }
    unsigned long long hfgi_rebuilds() const { return hfgi_.rebuilds(); }
    // The far terrain shadow past the cascades (far_shadow.h; --no-far-shadow).
    void set_far_shadow(bool on) { far_on_ = on; }
    bool ssgi() const { return ssgi_on_; }

    // What the meter saw in the last capture(): the histogram and the
    // exposure it chose. bins[k] covers log2 nits kLumLogMin + k * step.
    struct ExposureReport {
        bool  valid = false;
        float adapted_log2 = 0, exposure = 0, ev100 = 0, target_log2 = 0;
        float lo_nits = 0, hi_nits = 0, metered = 0;
        float dof_focus = 0, dof_target = 0, dof_samples = 0;   // the depth of field's (u_expo[3])
        float log_min = -10.0f, log_max = 18.0f;
        std::vector<unsigned> bins;
    };
    const ExposureReport& last_exposure() const { return exposure_report_; }
    // The GPU's sky-view table against the CPU's march of the same texels,
    // from the last capture() (ADR-004 L2): the atmosphere's --probe-field.
    struct SkyCheck {
        bool  valid = false;
        int   texels = 0;
        float worst_rel = 0.0f, mean_rel = 0.0f;   // relative luminance error
        float worst_at[2] = {0, 0};                // texel (x, y)
    };
    const SkyCheck& last_sky_check() const { return sky_check_; }
    // The clouds' shadow map from the last capture() (ADR-005 C2): the share
    // of its 12 x 12 km where the key light's beam gets through (T > 0.5),
    // and its mean transmittance -- how cloudy the ground's light is, over
    // far more sky than one view shows.
    struct CloudShadowReport {
        bool  valid = false;
        float sunlit = 0.0f, mean_t = 0.0f;
        float pct[5] = {0, 0, 0, 0, 0};   // the map's 10th, 25th, 50th, 75th, 90th percentiles
    };
    const CloudShadowReport& last_cloud_shadow() const { return cloud_shadow_report_; }
    // The share of the key light's beam the clouds let through to `p`, out of
    // the map the last capture() read back: cloud_shadow_at (cloud_shadow.hlsli)
    // on the CPU, for --cloud-flicker. 1 with no map.
    float cloud_beam_at(const float p[3]) const;

    ID3D12Device*       device() const { return device_.Get(); }
    ID3D12CommandQueue* queue() const { return queue_.Get(); }

    // Holes, counted by the last capture() below the horizon only.
    // `undrawn` is the definition that survives a tonemap: far depth AND both
    // HDR scene targets still at their clear values -- nothing, sea included,
    // was drawn there. Far depth alone counts the sea beyond the clipmap,
    // which writes no depth, as holes. (The old count by final sky colour
    // went with L1: the tonemap is entitled to change the sky's colour.)
    struct CrackCount {
        size_t below_horizon = 0, by_depth = 0, undrawn = 0;
        // AND, over the WHOLE frame rather than below the horizon: pixels
        // with something drawn in them whose AMBIENT target is exactly
        // zero -- the GI telling a surface that no light at all reaches
        // it. In a sealed room that is the right answer; anywhere a
        // player can see the sky from it is the artifact a tight build
        // used to make, and it is counted in nits so no exposure or
        // tonemap can hide it (--build-test 21).
        size_t drawn = 0, dark_ambient = 0;
        std::vector<std::pair<int, int> > where;   // the first undrawn pixels, for --pick
    };
    const CrackCount& last_cracks() const { return cracks_; }
    bool trees_on() const { return trees_on_; }
    void set_tree_extras(const std::vector<TreeGpuInstance>& extra) {
        tree_extras_ = extra;
        tree_dirty_ = true;
    }
    // A chop: the tree shakes for half a second from `time`.
    void tree_hit(uint32_t id, float time) { tree_hits_[id] = time; tree_dirty_ = true; }
    // Per-draw visible counts from the last frame, for reports. Waits.
    bool tree_counts(std::vector<uint32_t>& per_draw, uint32_t& overflow, std::string& error) {
        wait_for_gpu();
        return trees_.read_counts(queue_.Get(), per_draw, overflow, error);
    }
    bool dig(float x, float y, float z, float radius, float strength,
             unsigned char material);
    // A dig worked out on a WORKER: the plan (the gather, the field, the
    // roof test -- 0.2 s for a 90 m crater) off the main thread, and the
    // write, which is the cheap half, on it. False if one is in flight.
    // `finish_async_dig` applies it once it is ready (or waits for it, with
    // `wait`) and returns true on the frame it lands -- the caller then tells
    // whatever lives outside the renderer (the navmesh) from last_dig_box.
    // Every other write of the store waits for a plan in flight: dig() and
    // load_edits() finish it first, so edits stay in order.
    bool dig_async(float x, float y, float z, float radius, float strength, unsigned char material);
    bool finish_async_dig(bool wait = false);
    bool dig_in_flight() const { return async_dig_.joinable(); }
    // A crater PLANNED BEFORE IT IS NEEDED (ADR-015 decision 7: the breach is
    // prepared when the boss is summoned and committed when it dies, so the
    // kill only pays the write). `prepare_dig` is dig_async with the plan
    // HELD: finish_async_dig(false) will not apply it. `commit_prepared_dig`
    // releases it, and it lands on the next finish_async_dig. The plan is a
    // CACHE and never a promise: anything that writes the store meanwhile --
    // dig(), load_edits() -- makes it stale, so they DISCARD a held plan
    // rather than land it (a crater arriving because the player swung a
    // pick would be worse than a slow one), and commit then returns false
    // and the caller digs afresh. False from prepare if a dig is in flight.
    bool prepare_dig(float x, float y, float z, float radius, float strength, unsigned char material);
    bool commit_prepared_dig();
    bool dig_prepared() const { return async_hold_; }
    uint64_t prepared_discarded() const { return held_discarded_; }
    double async_dig_ms() const { return async_ms_; }         // the plan, on its worker
    double async_apply_ms() const { return async_apply_ms_; } // the write, on the main thread
    // Bumped by every dig that wrote anything, sync or not.
    uint64_t dig_serial() const { return dig_serial_; }
    // The world box the last dig that wrote anything actually changed:
    // what was written plus a voxel, not the sphere (a crater's sphere is
    // mostly sky). The navmesh and anything else told after a dig wants it.
    void last_dig_box(float lo[3], float hi[3]) const {
        for (int k = 0; k < 3; ++k) { lo[k] = last_dig_lo_[k]; hi[k] = last_dig_hi_[k]; }
    }

    // The terrain as LOD 0 meshes it, on the CPU: the player's value at each
    // lattice corner where one is stored, else the field at the 0.5 m voxel,
    // trilinear between. Away from any edit it is the field itself.
    float edited_density(float x, float y, float z) const;
    // Where a ray first enters the terrain (edits included), within `reach`
    // metres. False if it starts inside rock or meets nothing.
    bool aim_terrain(const float from[3], const float dir[3], float reach,
                     float hit[3], float& dist) const;
    // A dig aimed along a ray: carve a sphere of `radius` centred on the
    // nearest SOLID lattice point half a voxel past where the ray enters the
    // ground, so even the smallest dig always removes rock. `voxels` is how
    // many lattice points it wrote.
    struct AimedDig {
        bool  hit = false, dug = false;
        float dist = 0.0f;
        float hit_pos[3] = {0, 0, 0};
        float centre[3] = {0, 0, 0};
        size_t voxels = 0;
        double ms = 0.0;      // the CPU time the aim and the edit took
    };
    // `fill` is the same aim the other way: the sphere becomes rock rather
    // than air, centred on the nearest AIR lattice point just short of the
    // surface, so a hole can be put back. `edit_sphere` has always written
    // both (min(old, d - r) for a dig, the reverse for a fill); until the
    // jackhammer (ADR-009 decision 13) nothing called the fill.
    AimedDig dig_aimed(const float from[3], const float dir[3], float reach, float radius,
                       bool fill = false);
    // dig_aimed's AIM alone: the hit and the lattice point it would centre
    // on (`centre`), with nothing written -- so a caller can refuse first.
    AimedDig dig_target(const float from[3], const float dir[3], float reach, bool fill = false) const;
    // How far the lattice point at `centre` is from the nearest ORIGINAL
    // air -- a lattice point the GENERATED field calls air, edits ignored --
    // in any direction, searched out to `limit` metres (at most
    // kOriginalDepthMax). Returns a value over `limit` if there is none
    // within it. A point the field already calls air is 0. The depth limit
    // a pick digs to (ToolStats::dig_depth_m): the player's own digging
    // never moves it, so a tunnel cannot extend its own reach. EXACT
    // within 2 m and on a coarsening grid beyond (1 m, then 2 m), leaning
    // towards the shorter answer: about half a metre either way at depth.
    // Remembered by lattice point.
    float original_depth(const float centre[3], float limit) const;
private:
    float original_depth_search(int cx, int cy, int cz, float limit) const;
    // What original_depth has found, by lattice point: a depth (found), or
    // that there was none within `depth` (not found).
    struct DepthMemo { float depth = 0.0f; bool found = false; };
    mutable std::unordered_map<uint64_t, DepthMemo> depth_memo_;
public:
    // The first ground at or below `from_y` on the vertical through (x, z),
    // edits included; `from_y` itself if there is none within 200 m.
    float ground_below(float x, float z, float from_y, bool with_edits = true) const;


    // Persistence. Saving writes only the voxels the player actually edited;
    // loading throws away every resident chunk, because the terrain they were
    // meshed from has just changed underneath them.
    bool save_edits(const char* path, std::string& error) const;
    bool load_edits(const char* path, std::string& error, bool& field_mismatch);

    // Height patches that arrived through the readback ring this frame, and
    // the chunks whose patches are no longer valid. Drained by the caller and
    // handed to physics; the renderer keeps no collision state of its own.
    struct PatchEvent {
        ChunkKey key;
        float    origin[3];
        float    voxel;
        // Columns in this chunk holding more than one surface. Non-zero means
        // a heightfield cannot represent it and it needs a mesh shape.
        UINT     multi_surface_columns;
        std::vector<float> h;
    };
    // A chunk the cheap shape cannot represent, with its actual triangles.
    // Arrives four frames after the chunk was meshed: two for the
    // classification to come back, two more for the geometry.
    struct MeshPatchEvent {
        ChunkKey key;
        std::vector<float>    verts;   // xyz triples, world space
        std::vector<unsigned> idx;     // into verts
    };

    const std::vector<PatchEvent>& patches_added() const { return patches_added_; }
    const std::vector<MeshPatchEvent>& mesh_patches_added() const {
        return mesh_patches_added_;
    }
    const std::vector<ChunkKey>&   patches_removed() const { return patches_removed_; }

    // Max and mean |density| at the vertices of slot 0, in metres. A vertex on
    // the isosurface reads zero; surface nets averages edge crossings rather
    // than solving for the surface, so a small residual is expected and a
    // large one means the mesh is not the field's surface.
    bool check_against_field(float& max_err, float& mean_err, UINT& checked);

private:
    float last_dig_lo_[3] = {0.0f, 0.0f, 0.0f}, last_dig_hi_[3] = {0.0f, 0.0f, 0.0f};
    uint64_t dig_serial_ = 0;
    std::thread async_dig_;
    std::atomic<bool> async_ready_{false};
    bool async_hold_ = false;          // prepare_dig: planned, not to be applied yet
    uint64_t held_discarded_ = 0;      // held plans a write made stale
    bool async_ok_ = false;
    double async_ms_ = 0.0, async_apply_ms_ = 0.0;
    BrickStore::SpherePlan async_plan_;
    std::function<void(const int*, size_t, float*)> edit_base(bool background = false) const;
    std::function<float(float, float, float, float)> edit_air_above() const;
    void dig_done(const float lo[3], const float hi[3]);
    bool create_device(std::string& error, bool debug_layer);
    bool create_swapchain(HWND hwnd, std::string& error);
    bool create_rtvs(std::string& error);
    bool create_depth(std::string& error);
    bool create_mesh_pipeline(std::string& error);
    void record_frame(const ViewConstants& view, D3D12_CPU_DESCRIPTOR_HANDLE rtv);
    void record_scene(const ViewConstants& view, D3D12_CPU_DESCRIPTOR_HANDLE rtv);
    void wait_for_gpu();
    void next_frame();
    // --- a GPU that died (engine/render/dred.h) ----------------------------
    // Has the device gone? If it has, and this is the first time anyone
    // noticed, write build/device_removed.txt saying what it was doing and
    // set the flag below. `where` names the call that noticed.
    bool device_lost(const char* where);
    // An HRESULT on a LIVE device, checked with "is the device the reason?"
    // folded in: false on failure, with `error` set and the DRED dump
    // already written if the device has gone. renderer.cpp says why.
    bool check_hr(HRESULT hr, const char* what, std::string& error);
    // Wait for `v`, checking every couple of seconds whether the device is
    // still there. NEVER an INFINITE wait: a TDR never signals the fence,
    // so an infinite one is exactly the "freeze" a player reports -- the
    // app alive and waiting on a GPU that will never answer.
    void wait_fence(UINT64 v, const char* where);
    bool device_lost_ = false;

    ComPtr<ID3D12InfoQueue>           info_queue_;
    ComPtr<IDXGIFactory4>             factory_;
    ComPtr<ID3D12Device>              device_;
    ComPtr<ID3D12CommandQueue>        queue_;
    ComPtr<IDXGISwapChain3>           swapchain_;
    ComPtr<ID3D12DescriptorHeap>      rtv_heap_;
    ComPtr<ID3D12Resource>            targets_[kBackBuffers];
    ComPtr<ID3D12CommandAllocator>    allocators_[kFrameCount];
    ComPtr<ID3D12GraphicsCommandList> cmd_;

    ComPtr<ID3D12DescriptorHeap>   dsv_heap_;
    ComPtr<ID3D12Resource>         depth_;
    ComPtr<ID3D12RootSignature>    mesh_root_;
    ComPtr<ID3D12PipelineState>    mesh_pso_, mesh_wire_pso_;
    // The terrain's depth prepass and its EQUAL colour pass (record_scene).
    ComPtr<ID3D12PipelineState>    mesh_prepass_pso_, mesh_eq_pso_;
    bool terrain_prepass_ = true;
    ComPtr<ID3D12RootSignature> water_root_;
    ComPtr<ID3D12PipelineState> water_pso_;
    ComPtr<ID3D12Resource>      water_indices_;
    ComPtr<ID3D12Resource>      water_cb_[kFrameCount];
    ComPtr<ID3D12Resource>      fade_buf_[kFrameCount];
    void*                       fade_cpu_[kFrameCount] = {};
    void*                       water_cb_cpu_[kFrameCount] = {};
    D3D12_INDEX_BUFFER_VIEW     water_ibv_ = {};
    UINT                        water_index_count_ = 0;
    bool create_water_pipeline(std::string& error);
    // Advance the tree field and rebuild the instance list if anything moved.
    void update_trees(const ViewConstants& view, bool settle);
    // Trees the player dug out from under drop straight down to the new
    // ground under their trunk -- not physics, they stay upright and
    // choppable. `settle` lands them at once (a still).
    void settle_trees(float time, bool settle);
    // Rocks the same way, from the support under their whole footprint: a
    // rock drops by the LEAST ground lost under its middle and eight points
    // round it, so an outcrop undercut on one side stays where it is.
    void settle_rocks(float dt, bool settle);


    // --- sun shadows ---
    // Four cascades: the fourth reaches 1.6 km, where shadows used to stop
    // at 520 m. Each draws into a corner of its slice of one array, so the
    // ATLAS is the biggest cascade and the memory is atlas^2 x 4 B x 4.
    // Both are set by the shadow quality (set_shadow_quality).
    static const UINT kCascades = 4;
    struct Cascade {
        float vp[16];
        float planes[6][4];
        float right[3], up[3];
        float texel, depth_range;
        unsigned grid[2];   // the map's place in whole texels from shadow_pin_, mod 4096 (TreeShadowInputs::grid)
    };
    bool create_shadow_resources(std::string& error);
    bool create_shadow_map(std::string& error);
    // Fits the cascades `due` marks (the rest keep the matrix their map was
    // drawn with).
    void compute_cascades(const ViewConstants& view, const bool due[]);
    bool cascade_valid_[4] = {false, false, false, false};
    float shadow_pin_[3] = {1.0e9f, 0.0f, 0.0f};   // the world point the cascades' texel grids are pinned to
    // Which cascades are redrawn this frame: 0 every frame, 1 every second,
    // 2 and 3 every fourth, interleaved -- two a frame, not four.
    void cascades_due(bool due[]) const;
    void record_shadows(const ViewConstants& view);
    Cascade cascades_[kCascades];
    // The quality level (0 low .. 3 ultra) and what it sets: the atlas's
    // side and each cascade's own resolution inside its slice.
    int  shadow_quality_ = 1;
    UINT shadow_atlas_ = 4096;
    UINT cascade_res_[kCascades] = {2048, 2048, 4096, 4096};
    float cascade_split0_ = 14.0f;   // cascade 0's far edge, m (the quality level's)
    void apply_shadow_quality(int q);
    ComPtr<ID3D12Resource>       shadow_map_;
    ComPtr<ID3D12DescriptorHeap> shadow_dsv_heap_;
    // The one shader-visible heap: [0] the shadow map, [1..2] the tree
    // impostor atlases. One heap, because only one can be bound at a time
    // and the terrain and the trees both sample the shadow.
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    // The scans' samplers, trilinear and anisotropic 2x..16x (shader_heaps.h).
    static constexpr UINT kScanSamplers = 5;
    ComPtr<ID3D12DescriptorHeap> sampler_heap_;
    UINT sampler_inc_ = 0;
    ComPtr<ID3D12Resource>       shadow_cb_[kFrameCount];
    void*                        shadow_cb_cpu_[kFrameCount] = {};
    ComPtr<ID3D12PipelineState>  mesh_shadow_pso_;
    ComPtr<ID3D12PipelineState>  mesh_cascade_pso_;   // the same, depth clamped: the sun's cascades
    bool cascade_pancake_ = std::getenv("BIOMES_NO_PANCAKE") == nullptr;   // A/B
    bool shadows_on_ = true;

    // --- the post chain ---
    bool create_post_targets(std::string& error);
    bool create_post_pipelines(std::string& error);
    void record_post(D3D12_CPU_DESCRIPTOR_HANDLE backbuffer);
    ComPtr<ID3D12Resource> hdr_direct_, hdr_ambient_, scene_, ao_, history_[2];
    // The sea draws after the composite (record_water) and reads these: the
    // lit scene and depth as they were before it.
    ComPtr<ID3D12Resource> scene_copy_, depth_copy_;
    void record_water();
    bool water_pending_ = false;
    bool ssr_on_ = true;
    // The ripples: two FFT tiles a frame (ocean_detail.h). F4, --no-wave-detail.
    OceanDetail ocean_;
    Whitecaps whitecaps_;   // the foam breaking crests leave (whitecaps.h)
    Wakes wakes_;
    Wakes wakes_fine_;      // phase 3: the sub-metre window round the player
    FarWakes far_wakes_;    // phase 5: the hulls' tracks, drawn past the window
    bool far_wakes_on_ = true;
    float wake_focus_[2] = {0.0f, 0.0f};
    bool  wake_focus_set_ = false;
    std::vector<Wakes::Source> wake_sources_;
    std::vector<HullMask> hull_masks_;
    float wakes_t_ = -1.0f;
    bool  caustics_on_ = true;
    // Volumetric clouds (ADR-005, clouds.h). F3, --no-clouds.
    Clouds clouds_;
    float cirrus_set_ = -1.0f;  // --cirrus, as crisp_set_
    float stars_ = 1.0f;
    bool  gi_clouds_ = true, hfgi_clouded_ = false;
    float sky_facing_ = 1.0f, leaf_bounce_ = 1.0f;
    float crisp_set_ = -1.0f;   // --cloud-crisp, kept over the table's when it is read; negative: the table's
    bool clouds_on_ = true;
    Rain rain_;
    Lightning lightning_;
    Trails trails_;
    Strike strike_;
    bool flash_suppress_ = false;   // a still's warm-up frames, before a forced strike
    bool lightning_on_ = true;      // --no-lightning
    bool hfog_on_ = true;
    float hfog_scale_ = 0.5f;
    void height_fog_constants(float out[3][4], bool on) const;
    uint32_t last_strike_id_ = 0xFFFFFFFFu;
    unsigned strikes_seen_ = 0, ground_strikes_seen_ = 0;
    unsigned long long flash_frames_ = 0;
    void record_lightning();
    void record_trails();
    bool rain_on_ = true;
    float rain_override_ = -1.0f;
    float wet_override_ = -1.0f;
    void record_rain();
    // The particles' TRANSLUCENT pass (docs/adr-013 phase 1), onto the lit
    // scene after the sea: it applies its own haze and reads the depth
    // COPY, so it owns the transitions those need rather than relying on
    // the sea having run.
    void record_translucent();
    float clouds_cam_[3] = {1e9f, 1e9f, 1e9f};
    void record_clouds();
    bool detail_on_ = true;
    float ocean_t_ = -1.0f;
    float particles_t_ = -1.0f;   // last frame's view.time, for the particle step
    // archetypes.json's "water": what the sea's body does to light.
    struct WaterOptics {
        float extinction[3] = {0.40f, 0.11f, 0.09f};   // per metre, linear rgb
        float deep_colour[3] = {0.0012f, 0.0067f, 0.022f};   // linear
        float refraction = 0.04f;
        float storm_turbidity = 4.0f;   // extinction x (1 + this x roughness^2)
    } water_optics_;
    bool load_water_optics(const char* archetypes_path, std::string& error);
    ComPtr<ID3D12DescriptorHeap> post_rtv_heap_;
    ComPtr<ID3D12Resource> puddle_;   // the scene's third target: the puddle mask (ADR-005 C4)
    // The scene's fourth target, MOTION (scene_targets.h), and the complete
    // field cs_motion makes of it: the static pixels' camera motion filled in.
    ComPtr<ID3D12Resource> motion_, motion_full_;
    // The render size and the scale it comes from (update_render_size), and
    // the upscaled image at the window's size (cs_upscale).
    UINT  rw_ = 1, rh_ = 1;
    float render_scale_ = 1.0f;
    ComPtr<ID3D12Resource> upscaled_;
    ComPtr<ID3D12PipelineState> upscale_pso_;   // post.hlsl cs_upscale
    Fsr fsr_;                       // AMD FSR (fsr.h); loaded when first asked for
    bool fsr_want_ = false, fsr_failed_ = false, last_fsr_ = false;
    // FSR's masks (ADR-024 phase 4): the scene's reactive target, the scene
    // after the sea, and the two masks cs_fsr_masks makes for FSR.
    ComPtr<ID3D12Resource> reactive_, fsr_base_, fsr_react_, fsr_tc_;
    ComPtr<ID3D12PipelineState> fsr_masks_pso_;
    bool fsr_masks_ = true, fsr_masks_now_ = false;
    int shader_model_ = 0;          // D3D_SHADER_MODEL: 0x66 is 6.6 (FSR 4 needs it)
    std::string last_upscaler_ = "TAA";
    float fsr_jitter_[2] = {0, 0};  // this frame's, render pixels
    void update_render_size();
    void resize_render_targets();
    void write_scan_samplers();
    ComPtr<ID3D12PipelineState> motion_pso_;   // post.hlsl cs_motion
    bool  motion_on_ = true;            // moving surfaces write their own motion (--no-motion)
    bool  motion_prev_valid_ = false;   // last frame's matrices exist (record_post sets it)
    float motion_dt_ = 1.0f / 60.0f;    // the frame's step, for things moved by a velocity
    float motion_prev_time_ = 0.0f;     // last frame's clock (view.time), for the sway's motion
    ComPtr<ID3D12RootSignature> post_root_;
    ComPtr<ID3D12PipelineState> ao_pso_, composite_pso_, composite_night_pso_, taa_pso_, final_pso_, ssgi_pso_;
    // ADR-006 stage 2: the water between the eye and everything, while the
    // eye is under the sea (post.hlsl cs_underwater; cam_under_ decides).
    ComPtr<ID3D12PipelineState> underwater_pso_;
    // Depth of field: the focus, the half-res prefilter and the gather.
    ComPtr<ID3D12PipelineState> dof_focus_pso_, dof_prefilter_pso_, dof_bokeh_pso_;
    ComPtr<ID3D12Resource> dof_half_, dof_blur_;
    DepthOfField dof_;
    float dof_ignore_ = 0.0f;
    bool  cam_under_ = false;
    float cam_under_depth_ = 0.0f;   // metres of water over the eye
    ComPtr<ID3D12Resource> ssgi_;              // the screen-space bounce (L6): irradiance, distance
    HeightGi hfgi_;
    NearField near_;
    FarShadow far_;
    ScanLibrary scans_;
    ForestMap forest_;
    SprayCards spray_cards_;   // torn water, t9 in the translucent layer's table
    FoamPattern foam_;   // the sea's foam bubbles (foam_pattern.h), t7 in its table
    bool forest_on_ = true;
    bool far_on_ = true;
    void record_far(const float vp[16]);
    bool hfgi_on_ = true;
    bool near_on_ = true;
    bool pom_on_ = true;
    float pom_depth_ = 0.75f;
    float ao_strength_ = 2.0f;
    float golden_hues_ = 1.0f, golden_hues_set_ = -1.0f, golden_stretch_set_ = -1.0f;   // _set_: the command line's, < 0 none
    float scan_aniso_ = 4.0f;
    ComPtr<ID3D12PipelineState> mesh_top_pso_;
    void record_hfgi(const float vp[16]);
    static bool gi_dbg_hf_off() { return false; }
    bool ssgi_on_ = false, ssgi_valid_ = false;
    float ssgi_radius_ = 30.0f;   // the dunes' bounce comes from slopes 20-50 m off; at 6 m it found almost none
    ComPtr<ID3D12PipelineState> hist_clear_pso_, hist_pso_, expo_pso_;
    // The atmosphere (ADR-004 L2): the CPU model and this frame's light, the
    // two static tables uploaded from it, and the per-frame sky-view table
    // and aerial-perspective volume (atmosphere.hlsl).
    bool create_atmosphere(std::string& error);
    bool create_atmosphere_pipelines(std::string& error);
    void update_sky(float cam_y);
    void record_atmosphere();
    void fill_light(float out[7][4]) const;
    Sky      sky_;
    SkyFrame sky_frame_;
    float    time_hours_ = 14.0f;
    float    sky_hours_ = -1.0f, sky_cam_y_ = -1.0e9f;   // what sky_frame_ was evaluated for
    float    sky_from_[5][3] = {}, sky_to_[5][3] = {};   // its ambient terms, eased between evaluations (update_sky)
    // Volumetric mist (ADR-004 L4).
    bool create_fog(std::string& error);
    bool create_fog_pipelines(std::string& error);
    void record_fog();
    bool capture_raw_ = false;
    bool capture_overlay_ = false;
    CanopyMap canopy_;
    bool canopy_on_ = true, canopy_built_ = false;
    unsigned long long tree_list_version_ = 0;   // bumped whenever the standing trees change
    size_t tree_standing_count_ = 0, tree_extras_drawn_ = 0;   // the last list's two parts (shot report)
public:
    // The tree list as last handed to the tree renderer: standing trees,
    // what felling owns, and the instance cap the renderer cuts it to.
    void tree_list_counts(size_t& standing, size_t& felled, size_t& cap) const;
private:
    float canopy_origin_[3] = {0.0f, 0.0f, 0.0f};
    FogMap fog_map_;
    Weather      weather_;
    WeatherState weather_now_;
    WwSea        sea_ = {};
    WwSwash      swash_ = {};
    double       weather_t_ = -1.0;
    PostTimes post_times_;
    ComPtr<ID3D12QueryHeap> post_queries_;
    ComPtr<ID3D12Resource>  post_query_rb_;
    UINT64 post_query_freq_ = 0;
    bool   post_query_pending_[kFrameCount] = {};
    bool   fog_on_ = true, fog_hist_valid_ = false, fog_uploaded_ = false;
    float  fog_density_ = 0.5f;   // the mist AND, times hfog_scale_, the height fog
    GroundLook ground_look_;
    RockLook rock_look_;
    UINT   fog_cur_ = 0;
    ComPtr<ID3D12Resource> fog_map_tex_, fog_map_up_, fog_inject_[2], fog_integrated_;
    // Each froxel's share of open air's light (hfgi.hlsli nf_openness), and its
    // mean along the view ray to each slice: what lights the haze and the
    // height fog along a pixel's own path, not as the eye is lit.
    ComPtr<ID3D12Resource> fog_open_, fog_open_avg_;
    bool fog_open_avg_read_ = false;
    ComPtr<ID3D12Resource> fog_cb_[kFrameCount];
    void* fog_cb_cpu_[kFrameCount] = {};
    ComPtr<ID3D12RootSignature> fog_root_;
    ComPtr<ID3D12PipelineState> fog_inject_pso_, fog_integrate_pso_;
    // Local lights (ADR-004 L3).
    bool create_lights(std::string& error);
    bool create_lights_pipelines(std::string& error);
    void record_lights(const ViewConstants& view);
    struct ShadowSlot {
        uint32_t light = 0xFFFFFFFFu;     // light id; 0 is the carried torch
        bool     ready = false;
        float    pos[3] = {0, 0, 0};      // where its faces were drawn from (a flame's wander included)
        float    base[3] = {0, 0, 0};     // the light's own position then, without the wander
        unsigned long long drawn = 0;     // post_frame_ when its faces were drawn
        int      faces = 6;
        unsigned long long fast_until = 0;   // the near field traces its probes on the timer until then
        unsigned long long moving_until = 0; // moved (not just placed) within 60 frames: no far hits (near_field.hlsl nf_hit)
        uint32_t body_faces = 0;             // faces last drawn with the player's body in them
        unsigned long long body_serial = 0;  // the pose they were drawn with
        // WHAT THE WORLD LOOKED LIKE WHEN THESE FACES WERE DRAWN (ADR-010
        // decision 8a). A static light in a finished room is the cheapest
        // caster there is -- the light does not move and neither does the
        // room -- and it was redrawing its six faces every four seconds on
        // a timer, because nothing told it a dig or a felled tree had
        // happened. It is told now, and `dirty` is "told, at once".
        unsigned long long world_gen = 0;
        bool dirty = false;
    };
    std::vector<LocalLight> lights_;
    uint32_t next_light_id_ = 1;
    bool     torch_on_ = false, light_shadows_on_ = true;
    bool     torch_anchored_ = false;
    bool     flame_cards_on_ = true;
    std::vector<BodyFlame> body_flames_;
    // The carried torch's anchor last frame, for its flame's trail.
    float    torch_prev_[3] = {0, 0, 0};
    float    torch_prev_t_ = 0.0f;
    bool     torch_prev_ok_ = false;
    std::vector<Particles::FlameCard> build_flame_cards(const ViewConstants& view);
    float    torch_anchor_[3] = {0, 0, 0};
    ShadowSlot shadow_slots_[kMaxShadowLights];
    // A mix of every counter that says the world's DRAWN content moved --
    // the edits, what is built, chunks meshed, trees and rocks resident.
    // A cached face is refreshed on the old timer only when this differs
    // from the slot's, so a settled room costs nothing and a walk is
    // exactly what it was. Missing a source cannot leak light through a
    // wall; it can leave one face a few seconds stale, and the timer is
    // still there to catch it the moment anything else moves.
    unsigned long long world_gen_ = 0;
    unsigned long long meshed_total_ = 0;
    // BIOMES_LIGHT_POLL=1 refreshes a cached face on the timer alone, as it
    // did before the world was asked whether anything had moved: the A/B.
    const bool light_poll_ = std::getenv("BIOMES_LIGHT_POLL") != nullptr;
    // BIOMES_LIGHT_SLOTS=<n> caps how many lights may hold a shadow slot,
    // for measuring what the atlas's new tile sizes bought: 24 is what the
    // atlas held when every tile was 512 (ADR-010 decision 8b).
    const uint32_t shadow_light_cap_ = []() {
        const char* e = std::getenv("BIOMES_LIGHT_SLOTS");
        const uint32_t n = e ? uint32_t(std::atoi(e)) : kMaxShadowLights;
        return n == 0 || n > kMaxShadowLights ? kMaxShadowLights : n;
    }();
    LightFaceGpu faces_cpu_[kMaxShadowLights * 6] = {};
    float    cluster_consts_[3][4] = {};
    LightStats light_stats_;
    bool     cluster_readable_ = false;
    ComPtr<ID3D12Resource> lights_gpu_, faces_gpu_, cluster_n_, cluster_ix_, cluster_stats_, light_atlas_;
    ComPtr<ID3D12Resource> lights_up_[kFrameCount], faces_up_[kFrameCount], cluster_cb_[kFrameCount];
    ComPtr<ID3D12Resource> stats_rb_[kFrameCount];
    void* lights_up_cpu_[kFrameCount] = {};
    void* faces_up_cpu_[kFrameCount] = {};
    void* cluster_cb_cpu_[kFrameCount] = {};
    bool  stats_pending_[kFrameCount] = {};
    ComPtr<ID3D12DescriptorHeap> light_dsv_heap_;
    ComPtr<ID3D12RootSignature> cluster_root_;
    ComPtr<ID3D12PipelineState> cluster_pso_, cluster_clear_pso_;
    ComPtr<ID3D12RootSignature> atm_root_;
    ComPtr<ID3D12PipelineState> sky_view_pso_, aerial_pso_;
    ComPtr<ID3D12Resource> trans_tex_, ms_tex_, sky_view_tex_, ap_tex_;
    ComPtr<ID3D12Resource> hs_tex_;   // the haze's terrain shadow, on the aerial volume's grid (atmosphere.hlsl u_hs)
    ComPtr<ID3D12Resource> trans_up_, ms_up_;
    ComPtr<ID3D12Resource> atm_cb_[kFrameCount];
    void* atm_cb_cpu_[kFrameCount] = {};
    bool  atm_uploaded_ = false;
    ComPtr<ID3D12Resource> lumhist_, expo_;   // 256 bins; 2 float4 of exposure state
    ComPtr<ID3D12Resource> post_cb_[kFrameCount];
    void* post_cb_cpu_[kFrameCount] = {};
    float view_proj_[16] = {};      // this frame, jittered
    float view_proj_nj_[16] = {};   // this frame, unjittered
    float prev_vp_[16] = {};        // last frame, unjittered
    double vp_nj_d_[16] = {}, prev_vp_d_[16] = {};   // the same in double, for TAA's reprojection
    // The inverse of the view-projection WITHOUT the camera's translation,
    // made in double: clip space to a point RELATIVE TO THE CAMERA. Every
    // pass that turns a pixel into a ray or a position takes this and adds
    // cam_pos itself. Inverting the world matrix in float, 8 km from the
    // origin, left the rays' directions out by up to 0.34 degrees, a
    // different amount every time the camera moved: clouds 8 cm apart
    // jumped 3-8 px between stills ("the clouds move erratically").
    float inv_rel_[16] = {};        // this frame, jittered
    float vp_rel_[16] = {};         // ... and its forward matrix (the splats' boxes)
    float inv_rel_nj_[16] = {};     // this frame, unjittered
    float prev_cam_[3] = {0, 0, 0};
    float cur_cam_[3] = {0, 0, 0};
    // The camera's basis this frame, for the mist's froxels (L4).
    float cur_fwd_[3] = {0, 0, 1}, cur_right_[3] = {1, 0, 0}, cur_up_[3] = {0, 1, 0};
    float cur_tan_ = 1.0f, cur_aspect_ = 1.0f, cur_time_ = 0.0f;
    float jitter_[2] = {0, 0};
    float prev_jitter_[2] = {0, 0};   // last frame's, for the shadow denoiser's reprojection
    UINT  hist_cur_ = 0;
    bool  hist_valid_ = false;
    unsigned long long post_frame_ = 0;
    // The sun and sky last frame, for the GI's histories (record_scene).
    bool  have_prev_light_ = false;
    float prev_key_ = 0.0f, prev_sky_ = 0.0f, prev_key_dir_[3] = {0.0f, 1.0f, 0.0f};
    float light_change_ = 0.0f;
    bool  taa_on_ = true, ao_on_ = true, contact_on_ = true;
    CrackCount cracks_;
    float post_debug_ = 0.0f;
    float ev_comp_ = 0.0f, ev100_fixed_ = -1000.0f, agx_saturation_ = 1.4f, agx_power_ = 1.35f;
    DarkVision dark_;
    std::function<float(const float from[3], const float dir[3], float len)> ray_query_;
    float light_presence_ = 0.0f, light_lux_eye_ = 0.0f;
    float post_dt_override_ = -1.0f;
    int pcss_mode_ = -1;
    std::vector<std::string> extra_scans_;
    std::function<void()> capture_tick_;
    int capture_warm_ = 16;
    unsigned long long last_trample_tick_ = 0;
    float live_expo_[16] = {};   // u_expo[0] (adapted, exposure, EV100, target), [1] (the band in nits), [2], [3] (the DoF focus)
    ComPtr<ID3D12Resource> expo_live_rb_[kFrameCount];
    void* expo_live_cpu_[kFrameCount] = {};
    void read_live_exposure(UINT slot);
    unsigned tonemap_ = 1;
    bool  exposure_snap_ = false;            // a still: adapt instantly
    unsigned long long last_post_tick_ = 0;
    ExposureReport exposure_report_;
    SkyCheck sky_check_;
    CloudShadowReport cloud_shadow_report_;
    std::vector<float> cloud_map_;   // the last capture's cloud-shadow map, row by row
    TreeField        tree_field_;
    RockField        rock_field_;
    RockRenderer     rocks_;
    bool             rocks_on_ = true;
    GlowMushrooms    mushrooms_;
    Drops            drops_;
    Splats           splats_;
    bool             splats_on_ = true;
    build::BuildRenderer builds_;
    build::BuildLightmap build_lm_;
    bool build_lm_on_ = true;
    const build::Structures* structures_ = nullptr;
    float local_fill_ = 0.2f;        // kLocalFill (local_lights.hlsli), live
    float fire_day_ = 0.9f;          // fire_gain's exponent, live
    // Middle grey beside a campfire after dark, in nits: what every fire's
    // authored nits were tuned against (measured: a still at 23:00 beside
    // one meters exposure x1.35, so 0.18 / 1.35 = 0.133).
    static constexpr float kFireNightGrey = 0.15f;
    float local_fill_reach_ = 0.0f;  // kFillReach: 0, the direct light's own shadow
    float shadow_normal_offset_ = 1.5f;   // texels (cascade_pcss)
    float shadow_bias_ = 0.03f;           // metres of constant depth bias
    bool build_gi_ = true;      // --no-build-gi
    // WHAT A SEALED ROOM KEEPS OF THE OPEN SKY, and it is 0 since
    // 2026-12-03: the near field's own geometry answers 1.9% unaided, so
    // in the ONE case this constant touches -- a sealed, unlit, windowless
    // room -- it was the deciding term rather than a guard, and dark
    // unless lit is the stated goal for enclosed space. Measured: with an
    // opening the picture is the SAME IMAGE at 0.05 and at 0 (0.072 mean
    // |dLuma|, 0.01% of pixels over 2 levels), because at 13.7% of the
    // open hemispheres `max` never picks the floor. The honest cost is
    // that a timber shell really is boards with gaps, and until a piece
    // carries its own transmission (ADR-011 decision 2's machinery, the
    // `occludes_light` bit) a sealed TIMBER shed is darker here than it
    // physically should be -- where 0.05 charged a stone cellar the same
    // leak. `--build-enclosure <k>` and the Build group's dial.
    float build_floor_ = 0.0f;
    // ADR-011 phase 4: the boxes and the CPU's own evaluation of them.
    // Its volumes, its shader and its per-pixel reader are gone -- the
    // near field's probes trace the same pieces.
    BuildField build_field_;
    float build_cam_enclosure_ = 1.0f;
    bool body_room_ = true;
    float body_room_ms_ = 0.0f;
    float player_room_[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    void light_bodies(const ViewConstants& view);
    float flame_draught_ = 1.0f;
    float flame_wander_ = 1.0f;
    struct FlameShelter { float pos[3]; uint64_t gen; float open; };
    mutable std::unordered_map<uint32_t, FlameShelter> flame_shelter_;
    float build_dir_ = kBgDir;
    float build_emit_ = kBgEmit;   // --no-build-emit, and a tunable
    // The share of open sky at the eye that the AIR is lit by: the
    // heightfield GI's geometric one, less what a building encloses.
    float camera_sky_lit() const {
        return (hfgi_on_ ? hfgi_.camera_sky() : 1.0f) * build_cam_enclosure_;
    }
    const build::Ghost* ghost_ = nullptr;
    build::Ghost     ghost_copy_;
    bool             have_ghost_ = false;
    Particles        particles_;
    SixWay           sixway_;   // docs/adr-013 phase 3, baked once at startup
    bool             sixway_on_ = true;   // --no-sixway: phase 3's A/B
    bool             trans_emit_light_ = true;  // --no-emit-light: decision 5's A/B
    int              trans_emitters_ = 0;       // how many fires lit the plumes last frame
    bool             particles_on_ = true;
    bool             particle_lights_on_ = true;
    AmbientField     ambient_;
    bool             ambient_on_ = true;
    std::vector<float> ambient_weight_;   // the camera column's biome blend
    bool             particle_readback_ = false;
    bool             mushrooms_on_ = true;
    bool             drops_on_ = true;
    bool             build_on_ = true;
    Forage           forage_;
    bool             forage_on_ = true;
    double           game_time_ = 14.0 * 3600.0;
    CharacterRenderer character_;
    HairSystem       hair_;
    hair::HairTable  hair_table_;
    struct HairKey { std::string id; const CharacterModel* model; int groom; };
    std::vector<HairKey> hair_keys_;
    std::vector<uint32_t> hair_rgb_;
    std::vector<int> hair_skin_;           // by groom: the surface it lies on (HairSystem::add_surface)
    std::string      hair_note_;
    std::string      hair_style_;
    int              leather_row_ = -1, wool_row_ = -1;
    std::string      player_hair() const;   // the id the player's pack wears, empty for none
    int              player_groom_ = -1;
    float            hair_t_ = -1.0f;
    void prepare_hair(const ViewConstants& view);
    void record_hair(int side);
    std::string      character_pack_ = "assets/models/packed/male.chr";
    TreeRenderer     trees_;
    GpuProfiler      prof_;
    bool    live_on_ = false;
    bool    live_detail_ = false;
    double  live_window_ = 0.0;
    LiveGpu live_gpu_;
    bool    rendering_ = false;   // inside render(): it closes the profiled frame after the UI
    TreeDrawSettings tree_settings_;
    FoliageRenderer  foliage_;
    TrampleMap       trample_;
    Undergrowth      undergrowth_;
    bool             undergrowth_on_ = true;
    bool undergrowth_blocked(float x, float y, float z) const;
    bool undergrowth_drawn() const;
    FoliageSettings  foliage_settings_;
    bool foliage_on_ = true;
    std::vector<TreeGpuInstance> tree_extras_;
    size_t tree_extra_room_ = 0;   // the list's front block, for what felling owns
    // Motion vectors: each felled thing's position and rotation at the last
    // rebuild (update_tree_list), and whether any moved then.
    std::unordered_map<uint64_t, std::array<float, 7>> tree_extra_prev_;
    bool tree_extras_moving_ = false;
    std::unordered_map<uint32_t, float> tree_hits_;
    unsigned long long tree_field_seen_ = 0;
    struct TreeSink {
        float orig = 0.0f;     // the generated base
        float target = 0.0f;   // the ground under the trunk now
        float y = 0.0f, v = 0.0f;
        float x = 0.0f, z = 0.0f;
        uint64_t gen = 0;      // the edit generation `target` was found for
    };
    std::unordered_map<uint32_t, TreeSink> tree_sink_;
    uint64_t sink_gen_seen_ = ~0ull;
    unsigned long long sink_field_seen_ = ~0ull;
    float sink_time_ = -1.0f;
    struct RockSink {
        float target = 0.0f;   // metres it must drop
        float drop = 0.0f, v = 0.0f;
        uint64_t gen = 0;
    };
    std::unordered_map<uint64_t, RockSink> rock_sink_;
    std::unordered_set<uint64_t> rock_still_;   // asked at rock_gen_seen_, and standing
    uint64_t rock_gen_seen_ = ~0ull;
    unsigned long long rock_field_seen_ = ~0ull;
    bool tree_dirty_ = true;
    bool trees_on_ = true;
    ComPtr<ID3D12CommandSignature> cmd_sig_;

    WorldGpu    world_;
    ChunkMesher mesher_;
    Streamer    streamer_;
    UINT        mesh_budget_ = kMeshBudgetPerFrame;
    // OFF by default, measured: it took 60 m/s detail latency from 3 to 2
    // frames at the 90th percentile and the 99th-percentile frame from 21 to
    // 27 ms, with the GPU's meshing time unchanged -- a CPU cost that grows
    // with chunks per frame, not yet found. --adaptive-budget turns it on.
    bool        adaptive_budget_ = false;
    BrickStore  edits_;
    BrickPager  pager_;
    std::vector<BrickKey> dirty_bricks_;
    std::vector<BrickKey> brick_uploads_;
    std::vector<PatchEvent> patches_added_;
    std::vector<MeshPatchEvent> mesh_patches_added_;
    std::vector<ChunkKey>   patches_removed_;
    FrameStats  stats_;
    Mode        mode_ = Mode::Mesh;
    bool        water_ = true;
    float       water_debug_ = 0.0f;
    float       mesh_debug_ = 0.0f;
    float       texture_mode_ = 1.0f;

    ComPtr<ID3D12Fence> fence_;
    HANDLE              fence_event_ = nullptr;
    UINT64              fence_values_[kFrameCount] = {0, 0};
    UINT                frame_ = 0;   // the frame resources in use: 0 or 1
    UINT                back_ = 0;    // the swap chain's image being drawn: 0 .. back_count_ - 1
    UINT                back_count_ = kBackBuffers;   // BIOMES_BACK_BUFFERS=2 for the A/B

    UINT rtv_stride_ = 0;
    UINT width_ = 0, height_ = 0;
    // One record per staging buffer: what was copied into it and when, so the
    // consumer knows which chunk each patch belongs to.
    struct RingRecord {
        UINT     count = 0;
        unsigned long long frame = 0;
        ChunkKey keys[kReadbackChunksPerFrame];
        UINT     slot[kReadbackChunksPerFrame];
        float    origin[kReadbackChunksPerFrame][3];
        float    voxel[kReadbackChunksPerFrame];
    };
    RingRecord ring_[kReadbackRing];

    // The same shape again for the mesh path, which is staged a frame later
    // than the heights because it cannot start until the classification has
    // come back.
    struct MeshRingRecord {
        UINT     count = 0;
        unsigned long long frame = 0;
        ChunkKey keys[kMeshChunksPerFrame];
        UINT     slots[kMeshChunksPerFrame];
    };
    MeshRingRecord mesh_ring_[kReadbackRing];
    std::vector<ChunkKey> mesh_wanted_;

    unsigned long long frame_index_ = 0;
    void stage_heights();
    void consume_heights();
    void stage_meshes();
    void consume_meshes();

    bool ready_ = false;
    bool vsync_ = true;
    Overlay overlay_;
    bool tearing_ok_ = false;
    unsigned long long adapter_vram_ = 0;   // dedicated video memory, bytes
};

}  // namespace engine

#endif  // ENGINE_RENDERER_H

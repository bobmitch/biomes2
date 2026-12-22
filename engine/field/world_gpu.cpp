#include "engine/field/world_gpu.h"

#include "worldgen/generator_version.h"
#include "worldgen/assign/json_lite.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <stdexcept>
#include <vector>

namespace engine {

uint32_t WorldGpu::field_id_for(uint64_t seed) {
    uint64_t h = 1469598103934665603ull;
    const uint64_t parts[2] = {static_cast<uint64_t>(worldgen::kGeneratorVersion), seed};
    for (int i = 0; i < 2; ++i) {
        h ^= parts[i];
        h *= 1099511628211ull;
    }
    return static_cast<uint32_t>(h ^ (h >> 32));
}

namespace {

std::string hr_text(const char* what, HRESULT hr) {
    char buf[200];
    std::snprintf(buf, sizeof(buf), "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

bool make_default(ID3D12Device* d, UINT64 bytes, ComPtr<ID3D12Resource>& out,
                  std::string& error, const char* what) {
    if (bytes == 0) bytes = 16;   // a zero-sized buffer is not a legal resource
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    // The kernel reads these through root UAVs, and a root descriptor is not
    // bounds checked: without this flag the binding is invalid, and what it
    // cost was a hung GPU with no validation available to say why.
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const HRESULT hr = d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                  D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&out));
    if (FAILED(hr)) { error = hr_text(what, hr); return false; }
    return true;
}

}  // namespace

// One buffer: make it, stage it, copy it, leave it readable by a shader.
#define UPLOAD(res, data, bytes, what)                                              \
    do {                                                                            \
        if (!make_default(device, (bytes), res, error, what)) return false;          \
        ComPtr<ID3D12Resource> stage;                                               \
        D3D12_HEAP_PROPERTIES uhp = {};                                             \
        uhp.Type = D3D12_HEAP_TYPE_UPLOAD;                                          \
        D3D12_RESOURCE_DESC urd = {};                                               \
        urd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;                            \
        urd.Width = (bytes) ? (bytes) : 16;                                         \
        urd.Height = 1;                                                             \
        urd.DepthOrArraySize = 1;                                                   \
        urd.MipLevels = 1;                                                          \
        urd.Format = DXGI_FORMAT_UNKNOWN;                                           \
        urd.SampleDesc.Count = 1;                                                   \
        urd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;                                \
        if (FAILED(device->CreateCommittedResource(&uhp, D3D12_HEAP_FLAG_NONE, &urd,\
                                                   D3D12_RESOURCE_STATE_GENERIC_READ,\
                                                   nullptr, IID_PPV_ARGS(&stage)))) {\
            error = std::string("staging for ") + what;                             \
            return false;                                                           \
        }                                                                           \
        void* mapped = nullptr;                                                     \
        D3D12_RANGE none = {0, 0};                                                  \
        stage->Map(0, &none, &mapped);                                              \
        if ((bytes) > 0) std::memcpy(mapped, (data), (bytes));                      \
        stage->Unmap(0, nullptr);                                                   \
        cmd->CopyBufferRegion(res.Get(), 0, stage.Get(), 0, (bytes) ? (bytes) : 16); \
        D3D12_RESOURCE_BARRIER b = {};                                              \
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;                            \
        b.Transition.pResource = res.Get();                                         \
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;         \
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;                  \
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;            \
        cmd->ResourceBarrier(1, &b);                                                \
        staging_.push_back(stage);                                                  \
    } while (0)

// Floats per biome in the archetype buffer: 3 float4 of shape, 2 of
// material. real_field.hlsl's kArchRows must agree.
static const size_t kArchFloats = 28;

bool WorldGpu::diag_no_overhang = false;
uint64_t WorldGpu::world_seed = 0;

bool WorldGpu::build(ID3D12Device* device, ID3D12GraphicsCommandList* cmd,
                     uint64_t seed, std::string& error) {
    // Throws on a malformed table, naming every violated invariant at once.
    try {
        table_ = worldgen::load_archetypes("worldgen/data/archetypes.json");
    } catch (const std::exception& e) {
        error = std::string("archetypes.json: ") + e.what();
        return false;
    }
    if (table_.size() == 0) {
        error = "could not read worldgen/data/archetypes.json "
                "(is the working directory the repository root?)";
        return false;
    }
    // M2 made the version a compile-time constant in worldgen's own header,
    // so there is nothing to read and nothing that can fail. Before that this
    // parsed golden.json at startup, which put a JSON parse and a file open on
    // the path between the engine and its own world.
    field_id_ = field_id_for(seed);

    // PROTOTYPE: BIOMES_L0="key=value,..." sets the layer 0 prototype's
    // WorldParams (docs/worldgen-design.md, "Layer 0, proposed") so the engine
    // can walk a prototype world and --probe-field can check its GPU parity.
    // Unset, the world is the shipped one.
    if (const char* l0env = std::getenv("BIOMES_L0")) {
        worldgen::apply_param_spec(params_, l0env);
    }

    worldgen::AssignParams ap;
    world_ = worldgen::build_world(seed, params_, table_, ap);
    caves_ = worldgen::caves_enabled(table_);
    if (diag_no_overhang) {
        for (size_t i = 0; i < table_.size(); ++i) table_.biomes[i].overhang_strength = 0.0f;
    }

    const int ncells = static_cast<int>(world_.pts.size());
    const int nbiomes = static_cast<int>(table_.size());

    // --- cells: position and biome, one float4 each -----------------------
    std::vector<float> cells(static_cast<size_t>(ncells) * 4, 0.0f);
    for (int i = 0; i < ncells; ++i) {
        cells[size_t(i) * 4 + 0] = world_.pts[i].first;
        cells[size_t(i) * 4 + 1] = world_.pts[i].second;
        cells[size_t(i) * 4 + 2] = static_cast<float>(world_.biome[i]);
    }
    UPLOAD(cells_, cells.data(), cells.size() * 4, "cell buffer");

    // --- the bucket grid, flattened ---------------------------------------
    // A vector of vectors cannot cross to the GPU, so the same structure
    // becomes a prefix-sum offset array and one flat item array -- the shape
    // every variable-length index takes here.
    {
        const int B = world_.lookup.B;
        std::vector<unsigned> offsets(static_cast<size_t>(B) * B + 1, 0u);
        std::vector<unsigned> items;
        for (size_t i = 0; i < static_cast<size_t>(B) * B; ++i) {
            offsets[i + 1] = offsets[i] +
                static_cast<unsigned>(world_.lookup.buckets[i].size());
            for (size_t j = 0; j < world_.lookup.buckets[i].size(); ++j) {
                items.push_back(static_cast<unsigned>(world_.lookup.buckets[i][j]));
            }
        }
        UPLOAD(cell_offsets_, offsets.data(), offsets.size() * 4, "cell offsets");
        UPLOAD(cell_items_, items.data(), items.size() * 4, "cell items");
    }

    // --- archetypes: the shaping half, three float4 each, then the surface
    // material (ADR-004 L1), two more: (ground rgb linear, roughness), (rock
    // rgb linear, roughness). One extra row set after the last biome holds
    // the seabed, which is what an ocean cell's share of the blend becomes.
    // The materials are presentation and come from archetypes.json's
    // "materials" block, which worldgen never reads.
    {
        // ONE ROW SET PER BIOME, then the SEABED, then v29's RING. Both of
        // the extras are a material a share of the blend becomes rather than
        // a biome anybody is standing in, and both are read by
        // surface_nets.hlsl's terrain_material at a fixed offset from
        // w_biome_count.
        //
        // The weights ride in a uint3 -- twelve slots, and no more -- so a
        // world with more than ten biomes has nowhere to put the ring's.
        // Refused rather than silently wrapped onto a biome's slot.
        if (nbiomes + 2 > 12) {
            error = "archetypes.json: " + std::to_string(nbiomes) +
                    " biomes leaves no material slot for the seabed and the ring "
                    "(surface_nets.hlsl packs twelve in a uint3)";
            return false;
        }
        std::vector<float> a(static_cast<size_t>(nbiomes + 2) * kArchFloats, 0.0f);
        auto lin = [](double c) {
            const float x = c < 0.0 ? 0.0f : float(c);
            return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
        };
        auto put_material = [&](float* p, const jsonlite::Value& m) {
            const jsonlite::Array& g = m.array("ground");
            const jsonlite::Array& r = m.array("rock");
            for (int k = 0; k < 3; ++k) { p[12 + k] = lin(g[k].num); p[16 + k] = lin(r[k].num); }
            p[15] = float(m.number("ground_roughness"));
            p[19] = float(m.number("rock_roughness"));
        };
        try {
            const jsonlite::Value root = jsonlite::parse_file("worldgen/data/archetypes.json");
            const jsonlite::Array& mats = root.array("materials");
            for (int i = 0; i < nbiomes; ++i) {
                const uint32_t id = table_[i].material_id;
                for (size_t m = 0; m < mats.size(); ++m)
                    if (uint32_t(mats[m].number("id")) == id) put_material(&a[size_t(i) * kArchFloats], mats[m]);
            }
            put_material(&a[size_t(nbiomes) * kArchFloats], root.at("seabed"));
            // The ring's own rock. Absent, the seabed's row stands in and the
            // mesher's share of it is zero either way.
            put_material(&a[size_t(nbiomes + 1) * kArchFloats],
                         (root.has("wall") && root.at("wall").has("material"))
                             ? root.at("wall").at("material") : root.at("seabed"));
            // The seabed's row 5: how far over sea level its share of the
            // blend survives (surface_nets.hlsl terrain_material). Without
            // it an island smaller than the blend width is sand all over,
            // whatever its height -- see the comment there.
            {
                float* p = &a[size_t(nbiomes) * kArchFloats];
                p[20] = 1.0f; p[21] = 10.0f;
                const jsonlite::Value& sb = root.at("seabed");
                if (sb.has("above_sea")) {
                    const jsonlite::Array& h = sb.array("above_sea");
                    for (size_t k = 0; k < 2 && k < h.size(); ++k) p[20 + k] = float(h[k].num);
                }
                // ... and the beach's lowest and highest top (shore.h).
                if (sb.has("beach")) {
                    const jsonlite::Array& h = sb.array("beach");
                    for (size_t k = 0; k < 2 && k < h.size(); ++k) beach_[k] = float(h[k].num);
                }
                p[22] = beach_[0]; p[23] = beach_[1];
            }
        } catch (const std::exception& e) {
            error = std::string("archetypes.json materials: ") + e.what();
            return false;
        }
        for (int i = 0; i < nbiomes; ++i) {
            float* p = &a[size_t(i) * kArchFloats];
            p[0] = table_[i].base_elevation;
            p[1] = table_[i].amplitude;
            p[2] = static_cast<float>(table_[i].octaves);
            p[3] = table_[i].lacunarity;
            p[4] = table_[i].gain;
            p[5] = table_[i].ridge_blend;
            p[6] = table_[i].flatness;
            p[7] = table_[i].overhang_strength;
            p[8] = table_[i].cave_density;
            p[9] = table_[i].cave_depth_min;
            p[10] = table_[i].cave_depth_max;
            p[11] = table_[i].detail_amp;
            // Row 5: shape that did not fit in rows 0-2 (rows 3-4 are the
            // surface material, which the mesher reads at a fixed offset).
            p[20] = table_[i].detail_fine_amp;
            p[21] = table_[i].terrace_step;     // ADR-021 6d
            p[22] = table_[i].terrace_riser;
            p[23] = table_[i].terrace_fine;
            p[24] = table_[i].strata_m;          // row 6, ADR-021 6e
            p[25] = table_[i].rough_lo;          // the roughness mask's reach
            p[26] = table_[i].rough_hi;
        }
        UPLOAD(archetypes_, a.data(), a.size() * 4, "archetype buffer");
    }

    // --- rivers, flat sites, layer 11's sites, and their bins -------------
    // Layer 5b's flat sites ride in the river buffers, after the segments, as
    // entries with a NEGATIVE width: (x, z, radius, shoulder) and (-1, level).
    // The mesher's root signature has 60 of its 64 DWORDs spent, so three
    // more root UAVs would not fit, and the sites are binned on the river
    // grid's geometry anyway. real_nearest_river skips them; real_terrain_
    // height applies the ones in the point's own bin, as world.cpp does.
    //
    // ADR-015 decision 6's SITES ride after those, the same way and for the
    // same reason, and the one new thing is that a site is not two float4s:
    // it is a HEADER entry, a PARAMETER entry and one entry per polyline
    // segment, laid out consecutively, with only the header in the bin lists.
    // The marker in b.x says which an entry is -- -1 a flat site, -2 a site's
    // header, -3 a site's continuation -- so `real_nearest_river` skips all
    // of them on the sign it already tests, and the two appliers each take
    // only their own.
    //
    // The continuation marker is DEFENSIVE and nothing reads it today: only
    // headers go in the bin lists, and `real_apply_sites` walks a site's own
    // run by index from its header. It is there so that a stray entry in a
    // buffer dump says what it is, and so that binning a continuation later
    // cannot quietly make it a river segment of width zero -- which could not
    // carve, but could win the nearest-channel search and hand the caller a
    // width of zero for a channel that is really there.
    {
        // real_field.hlsl's real_apply_sites branches on these numbers
        // directly -- a shader cannot include archetypes.h -- so a reorder of
        // the enum has to fail HERE rather than silently draw a crater as a
        // pad on the GPU and as a crater on the CPU.
        static_assert(worldgen::SITE_STAMP_TRENCH == 3 && worldgen::SITE_STAMP_BOWL == 4 &&
                      worldgen::SITE_STAMP_TERRACES == 5 && worldgen::SITE_STAMP_ARCH == 6,
                      "real_field.hlsl hard-codes the SiteStamp values");
        const size_t nr = world_.rivers.size();
        const size_t nf = world_.flats.size();
        // Where each site's header lands, and how long its run is.
        // `site_stamp=0` is the A/B for what the stamps are worth, and it
        // has to take BOTH sides or it is not an A/B: it gates the CPU's
        // terrain_height, so the GPU must not upload what the CPU is not
        // applying. Measured before this line existed, the flag made the
        // cold forge's chunk disagree by 1.88 m -- the mesher stamping ground
        // the CPU had left alone, which is the very fault the flag is for
        // measuring.
        const size_t nsites = params_.site_stamp ? world_.sites.size() : 0;
        std::vector<size_t> site_at(nsites, 0);
        size_t nsite_entries = 0;
        for (size_t i = 0; i < nsites; ++i) {
            site_at[i] = nr + nf + nsite_entries;
            nsite_entries += 2 + static_cast<size_t>(world_.sites[i].seg_count);
        }
        std::vector<float> seg((nr + nf + nsite_entries) * 8, 0.0f);
        for (size_t i = 0; i < nr; ++i) {
            float* p = &seg[i * 8];
            p[0] = world_.rivers[i].ax; p[1] = world_.rivers[i].az;
            p[2] = world_.rivers[i].bx; p[3] = world_.rivers[i].bz;
            p[4] = world_.rivers[i].width; p[5] = world_.rivers[i].depth;
        }
        for (size_t i = 0; i < nf; ++i) {
            float* p = &seg[(nr + i) * 8];
            p[0] = world_.flats[i].x; p[1] = world_.flats[i].z;
            p[2] = world_.flats[i].radius; p[3] = world_.flats[i].shoulder;
            p[4] = -1.0f; p[5] = world_.flats[i].level;
            p[6] = params_.site_flatten ? 1.0f : 0.0f;   // v45: fade layer 6 over the pad
        }
        for (size_t i = 0; i < nsites; ++i) {
            const worldgen::SeedWorld::Site& si = world_.sites[i];
            const worldgen::SiteKind& k = table_.sites.kinds[static_cast<size_t>(si.kind)];
            // Every number the stamp needs, worked out HERE rather than on
            // the GPU: the shoulder comes from worldgen::site_shoulder, the
            // one expression the placement and the claim also read, so the
            // mesher cannot disagree with terrain_height about how wide a
            // site is.
            float* p = &seg[site_at[i] * 8];
            p[0] = si.x;            p[1] = si.z;
            p[2] = k.radius_m;      p[3] = worldgen::site_shoulder(k);
            p[4] = -2.0f;           p[5] = si.level;
            p[6] = si.floor_y;      p[7] = static_cast<float>(k.stamp);
            float* q = &seg[(site_at[i] + 1) * 8];
            q[0] = k.depth_m;       q[1] = k.rim_m;
            q[2] = static_cast<float>(k.steps);
            q[3] = k.rise_m;
            q[4] = -3.0f;           q[5] = k.half_width_m;
            q[6] = static_cast<float>(si.seg_count);
            // v44: whether layer 6's overhang fades over this site's floor
            // (field.h site_overhang_keep), so the flag needs no constant.
            q[7] = (params_.site_flatten && k.stamp != worldgen::SITE_STAMP_NONE &&
                    k.stamp != worldgen::SITE_STAMP_ARCH) ? 1.0f : 0.0f;
            for (int e = 0; e < si.seg_count; ++e) {
                const worldgen::SeedWorld::SiteSeg& g =
                    world_.site_segs[static_cast<size_t>(si.seg_begin + e)];
                float* t = &seg[(site_at[i] + 2 + static_cast<size_t>(e)) * 8];
                t[0] = g.ax; t[1] = g.az; t[2] = g.bx; t[3] = g.bz;
                t[4] = -3.0f;
            }
        }
        if (seg.empty()) seg.assign(8, 0.0f);
        UPLOAD(rivers_, seg.data(), seg.size() * 4, "river buffer");

        const int N = world_.rgrid_n;
        std::vector<unsigned> offsets(static_cast<size_t>(N) * N + 1, 0u);
        std::vector<unsigned> items;
        const bool have_fgrid = world_.fgrid.size() == static_cast<size_t>(N) * N;
        const bool have_sgrid = nsites > 0 && world_.sgrid.size() == static_cast<size_t>(N) * N;
        for (size_t i = 0; i < static_cast<size_t>(N) * N; ++i) {
            size_t count = world_.rgrid[i].size();
            for (size_t j = 0; j < world_.rgrid[i].size(); ++j) {
                items.push_back(static_cast<unsigned>(world_.rgrid[i][j]));
            }
            if (have_fgrid) {
                for (size_t j = 0; j < world_.fgrid[i].size(); ++j) {
                    items.push_back(static_cast<unsigned>(nr + static_cast<size_t>(world_.fgrid[i][j])));
                }
                count += world_.fgrid[i].size();
            }
            if (have_sgrid) {
                // Only the HEADER goes in a bin: the parameter entry and the
                // segments are found from it.
                for (size_t j = 0; j < world_.sgrid[i].size(); ++j) {
                    items.push_back(static_cast<unsigned>(site_at[static_cast<size_t>(world_.sgrid[i][j])]));
                }
                count += world_.sgrid[i].size();
            }
            offsets[i + 1] = offsets[i] + static_cast<unsigned>(count);
        }
        if (items.empty()) items.push_back(0u);
        UPLOAD(river_offsets_, offsets.data(), offsets.size() * 4, "river offsets");
        UPLOAD(river_items_, items.data(), items.size() * 4, "river items");
    }

    // --- entrance shafts and their bins ------------------------------------
    {
        std::vector<float> seg(world_.entrances.size() * 8, 0.0f);
        for (size_t i = 0; i < world_.entrances.size(); ++i) {
            float* p = &seg[i * 8];
            p[0] = world_.entrances[i].ax; p[1] = world_.entrances[i].ay;
            p[2] = world_.entrances[i].az; p[3] = world_.entrances[i].ra;
            p[4] = world_.entrances[i].bx; p[5] = world_.entrances[i].by;
            p[6] = world_.entrances[i].bz; p[7] = world_.entrances[i].rb;
        }
        UPLOAD(entrances_, seg.data(), seg.size() * 4, "entrance buffer");

        const int N = world_.egrid_n;
        std::vector<unsigned> offsets(static_cast<size_t>(N) * N + 1, 0u);
        std::vector<unsigned> items;
        for (size_t i = 0; i < static_cast<size_t>(N) * N; ++i) {
            offsets[i + 1] = offsets[i] + static_cast<unsigned>(world_.egrid[i].size());
            for (size_t j = 0; j < world_.egrid[i].size(); ++j) {
                items.push_back(static_cast<unsigned>(world_.egrid[i][j]));
            }
        }
        UPLOAD(entrance_offsets_, offsets.data(), offsets.size() * 4, "entrance offsets");
        UPLOAD(entrance_items_, items.data(), items.size() * 4, "entrance items");
    }

    // --- the scalars -------------------------------------------------------
    std::memset(&constants_, 0, sizeof(constants_));
    constants_.radius = params_.radius;
    constants_.continent_freq = params_.continent_freq;
    constants_.continent_octaves = params_.continent_octaves;
    constants_.centre_floor = world_.l0.centre_floor;
    constants_.edge_drop = params_.edge_drop;
    constants_.sea_level = params_.sea_level;
    constants_.land_offset = world_.l0.land_offset;   // the seed's: the knee may have moved it
    constants_.danger_w = params_.danger_w;
    constants_.danger_freq = params_.danger_freq;
    constants_.danger_octaves = params_.danger_octaves;
    constants_.warp_amp = params_.warp_amp;
    constants_.warp_freq = params_.warp_freq;
    constants_.continent_scale = params_.continent_scale;
    constants_.biome_freq = params_.biome_freq;
    constants_.blend_width = params_.blend_width;
    constants_.overhang_freq = params_.overhang_freq;
    constants_.overhang_scale = params_.overhang_scale;
    constants_.cave_freq = params_.cave_freq;
    constants_.cave_carve = params_.cave_carve;
    constants_.entrance_falloff = params_.entrance_falloff;
    constants_.s_cont = world_.s_cont;
    constants_.s_dang = world_.s_dang;
    constants_.s_wx = world_.s_wx;
    constants_.s_wz = world_.s_wz;
    constants_.s_height = world_.s_height;
    constants_.s_overhang = world_.s_overhang;
    constants_.s_cave = world_.s_cave;
    constants_.s_entrance = world_.s_entrance;
    constants_.cave_wall_amp = world_.cave_wall_amp;
    constants_.cave_wall_freq = world_.cave_wall_freq;
    // ADR-015. The dome comes from the seed's own layer 0 (the knee may have
    // moved the offset beside it); the ring is the seed's solved radius, in
    // metres here because wall_apply works in metres.
    constants_.centre_radius = world_.l0.centre_radius;
    constants_.dome_amp = world_.l0.dome_amp;
    constants_.r_wall_m = world_.r_wall * params_.radius;
    constants_.wall_half_width = 0.5f * table_.wall.width_m;
    constants_.wall_taper = table_.wall.taper;
    constants_.wall_crest = world_.wall_crest_m;
    // v27. These come from the SAME table the CPU's worldgen::wall_params
    // reads, so the two sides cannot disagree about where the ring is -- and
    // --probe-field is what says so, since a wander on one side only would
    // show as the full crest of disagreement across the face.
    // Through wall_params, so the A/B switch and the table reach the GPU by
    // the SAME path the CPU reads them on. Set from the table directly, a
    // BIOMES_L0 of wall_noise=0 would have stamped a wandering ring on the
    // GPU while the CPU drew a circle -- which is the exact fault
    // --probe-field exists to catch and the one site_stamp=0 shipped with.
    const WallParams wpar = worldgen::wall_params(world_, table_);
    constants_.wall_wander        = wpar.wander_m;
    constants_.wall_wander_period = wpar.wander_period;
    constants_.wall_crest_noise   = wpar.crest_noise_m;
    constants_.wall_crest_period  = wpar.crest_period;
    constants_.wall_face_relief   = wpar.face_relief_m;
    constants_.wall_face_period   = wpar.face_period;
    constants_.wall_face_stretch  = wpar.face_stretch;
    constants_.wall_face_keep     = wpar.face_keep;
    constants_.wall_face_octaves  = wpar.face_octaves;
    constants_.wall_strata_m      = wpar.strata_m;
    constants_.wall_strata_period = wpar.strata_period;
    constants_.wall_strata_tilt   = wpar.strata_tilt;
    constants_.wall_talus_rise    = wpar.talus_rise_m;
    constants_.wall_talus_run     = wpar.talus_run_m;
    constants_.wall_talus_curve   = wpar.talus_curve;
    constants_.wall_talus_vary    = wpar.talus_vary;
    constants_.s_wall             = wpar.seed;
    constants_.danger_invert = params_.danger_invert ? 1 : 0;
    constants_.r_land = worldgen::r_land_norm(params_);   // a share of the disc, as the field reads r
    // ADR-021 phase 2: from the seed's own layer 0, as the CPU reads them.
    constants_.land_edge = world_.l0.land_edge;
    constants_.inv_ring_r2 = world_.l0.inv_ring_r2;
    constants_.regime_bias_centre = world_.l0.bias_centre;
    constants_.regime_bias_outer = world_.l0.bias_outer;
    constants_.regime_bias_inner_t = world_.l0.bias_inner_t;
    constants_.regime_bias_outer_t = world_.l0.bias_outer_t;
    constants_.regime_bias_rim_t = world_.l0.bias_rim_t;
    constants_.l0_fine_centre = world_.l0.fine_bias_centre;
    constants_.l0_sea_bias = world_.l0.sea_bias;
    constants_.l0_sea_t0 = world_.l0.sea_bias_t0;
    {
        const ::MountainParams& m = world_.mountains;
        constants_.mt_count = m.count;
        constants_.mt_boss = m.boss;
        constants_.mt_scale = m.scale;
        constants_.mt_warp = m.warp;
        constants_.mt_spur_k = m.spur_k;
        constants_.mt_spur_depth = m.spur_depth;
        constants_.mt_crag = m.crag;
        constants_.mt_crag_period = m.crag_period;
        constants_.mt_land_margin = m.land_margin;
        constants_.mt_seed = m.seed;
        constants_.strata_period = table_.strata_period;   // ADR-021 6e
        constants_.strata_tilt = table_.strata_tilt;
        static_assert(kMountainMax == 32, "WorldConstants holds 32 massifs");
        for (int i = 0; i < kMountainMax; ++i) {
            constants_.mt_a[i][0] = m.cx[i]; constants_.mt_a[i][1] = m.cz[i];
            constants_.mt_a[i][2] = m.h[i];  constants_.mt_a[i][3] = m.rb[i];
            constants_.mt_b[i][0] = m.ax[i]; constants_.mt_b[i][1] = m.az[i];
            constants_.mt_b[i][2] = m.e[i];  constants_.mt_b[i][3] = m.asym[i];
        }
    }
    constants_.cell_buckets = world_.lookup.B;
    constants_.cell_bucket_size = world_.lookup.bucket;
    constants_.river_grid = world_.rgrid_n;
    constants_.river_bin_size = world_.rgrid_cell;
    constants_.entrance_grid = world_.egrid_n;
    constants_.entrance_bin_size = world_.egrid_cell;
    constants_.cell_count = ncells;
    constants_.biome_count = nbiomes;
    constants_.detail_period = table_.detail.period;
    constants_.detail_octaves = table_.detail.octaves;
    constants_.detail_gain = table_.detail.gain;
    constants_.s_detail = world_.s_detail;
    constants_.detail_fine_period = table_.detail.fine_period;
    constants_.detail_fine_octaves = table_.detail.fine_octaves;
    constants_.s_detail_fine = world_.s_detail_fine;
    constants_.rough_period = params_.roughness ? table_.detail.rough_period : 0.0f;
    constants_.detail_land = params_.detail_land ? kDetailLand : 0.0f;
    {
        const ::Layer0Params& l0 = world_.l0;
        constants_.fine_freq = l0.fine_freq;
        constants_.fine_octaves = l0.fine_octaves;
        constants_.fine_weight = l0.fine_weight;
        constants_.fine_regime = l0.fine_regime;
        constants_.regime_freq = l0.regime_freq;
        constants_.regime_octaves = l0.regime_octaves;
        constants_.regime_mean = l0.regime_mean;
        constants_.regime_amp = l0.regime_amp;
        constants_.regime_on = l0.regime_on;
        constants_.shelf_depth = l0.shelf_depth;
        constants_.shelf_width = l0.shelf_width;
        constants_.shelf_regime = l0.shelf_regime;
        constants_.s_fine = l0.seed_fine;
        constants_.s_regime = l0.seed_regime;
    }

    // A constant buffer's size must be a multiple of 256 bytes.
    const UINT cb_bytes = (sizeof(WorldConstants) + 255u) & ~255u;
    std::vector<unsigned char> cb(cb_bytes, 0);
    std::memcpy(cb.data(), &constants_, sizeof(constants_));
    {
        if (!make_default(device, cb_bytes, world_cb_, error, "world constants")) return false;
        ComPtr<ID3D12Resource> stage;
        D3D12_HEAP_PROPERTIES uhp = {};
        uhp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC urd = {};
        urd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        urd.Width = cb_bytes;
        urd.Height = 1;
        urd.DepthOrArraySize = 1;
        urd.MipLevels = 1;
        urd.Format = DXGI_FORMAT_UNKNOWN;
        urd.SampleDesc.Count = 1;
        urd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&uhp, D3D12_HEAP_FLAG_NONE, &urd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&stage)))) {
            error = "staging for world constants";
            return false;
        }
        void* mapped = nullptr;
        D3D12_RANGE none = {0, 0};
        stage->Map(0, &none, &mapped);
        std::memcpy(mapped, cb.data(), cb_bytes);
        stage->Unmap(0, nullptr);
        cmd->CopyBufferRegion(world_cb_.Get(), 0, stage.Get(), 0, cb_bytes);
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = world_cb_.Get();
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        cmd->ResourceBarrier(1, &b);
        staging_.push_back(stage);
    }
    return true;
}

void WorldGpu::release_staging() { staging_.clear(); }

void WorldGpu::column_band(float x0, float z0, float x1, float z1,
                           float& lo, float& hi, float* core_lo, float* core_hi) const {
    // Columns tile at whole metres (chunk sizes are 16 * 2^L), so the corner
    // and the span identify one exactly.
    const unsigned long long key =
        (static_cast<unsigned long long>(static_cast<unsigned>(int(std::floor(x0))) & 0xFFFFFu)) |
        (static_cast<unsigned long long>(static_cast<unsigned>(int(std::floor(z0))) & 0xFFFFFu) << 20) |
        (static_cast<unsigned long long>(static_cast<unsigned>(int(x1 - x0)) & 0xFFFFFu) << 40);
    float mn = 1.0e9f, mx = -1.0e9f, cave = 3.4e38f;
    std::unordered_map<unsigned long long, ColumnSpan>::const_iterator hit = column_cache_.find(key);
    if (hit != column_cache_.end()) {
        mn = hit->second.mn;
        mx = hit->second.mx;
        cave = hit->second.cave;
    } else {
        // The FULL height, not layer 0 alone. Sampling only the continent and
        // then padding by the tallest biome amplitude is what made this band
        // 610 m tall over a column whose surface moves 1.6 m -- 388 times what
        // it needed, and 37 chunks of air per column at LOD 0 against a pool
        // of 768. Measured by --band-report, which is also where the margin
        // below comes from.
        // At least 5 x 5, and never further apart than 256 m: v38's broken
        // middle rings put islets of tall biomes between the 512 m samples of
        // a LOD 7 column, and --band-report found ground 13.3 m over its band
        // (8.4 km out). LOD 0-6 sample exactly as before; LOD 7 takes 9 x 9.
        int steps = int(std::ceil((x1 - x0) / 256.0f));
        if (steps < 4) steps = 4;
        const float inv_steps = 1.0f / float(steps);
        for (int j = 0; j <= steps; ++j) {
            for (int i = 0; i <= steps; ++i) {
                const float x = x0 + (x1 - x0) * float(i) * inv_steps;
                const float z = z0 + (z1 - z0) * float(j) * inv_steps;
                const float h = height(x, z);
                if (h < mn) mn = h;
                if (h > mx) mx = h;
                // v29's face needs NOTHING here, and that is worth a line
                // because the first version did. A cut in the HEIGHT lifted a
                // column anywhere up to the crest, so the band had to reach
                // it; a cut in the DENSITY only ever removes rock, so
                // terrain_height is already the upper bound -- and the cut is
                // capped at (1 - keep) of the plan room to the foot, which
                // leaves the surface at least 48% of the ring's lift above
                // the pre-wall ground, so mn is already the lower one.
            }
        }
        // Bounded: a long flight visits columns without end. 200k is ~5 MB.
        if (column_cache_.size() > 200000) column_cache_.clear();
        // Placed caves pad only the columns that hold one (2 m for the
        // feathering and the mesher's ghost cells), where the old global
        // 64 m padded every column in the world.
        cave = worldgen::cave_bottom_in_box(world_, x0, z0, x1, z1, 2.0f);
        ColumnSpan c;
        c.mn = mn; c.mx = mx; c.cave = cave;
        column_cache_[key] = c;
    }

    // What the samples can miss between themselves, which grows with the
    // column: a coarse column is sampled every 128 m and the terrain moves in
    // between. Proportional to the relief the samples DO see, because that is
    // the only local evidence of how rough this ground is, plus a floor for
    // the columns that look flat at this spacing. --band-report checks the
    // rule against a dense grid at every level and prints what it misses.
    const float margin = 4.0f + 0.75f * (mx - mn);

    // Below: enough for the overhang displacement and, when the world has
    // caves, the shallow ones an entrance reaches. The full cave band runs to
    // cave_depth_max, several hundred metres, and covering it needs a real
    // acceleration structure rather than a wider guess -- noted here because
    // it is what caves will cost when they come back. With caves off
    // (generator_version 11) the 64 m was solid rock: chunks meshed to
    // nothing, every column, at every LOD.
    lo = mn - margin - params_.overhang_scale - (caves_ ? 64.0f : 0.0f);
    if (cave < lo) lo = cave;
    hi = mx + margin + params_.overhang_scale;
    if (core_lo) *core_lo = mn - margin;
    if (core_hi) *core_hi = mx + margin;
}

float WorldGpu::air_above(float x0, float z0, float x1, float z1) const {
    // column_band's sampling and margin, without its world-wide overhang
    // padding: layer 6 displaces the ground by the BLENDED overhang_strength
    // times overhang_scale (ridged noise, at most 1), and a blend is never
    // more than the largest strength among the cells it blends, so the
    // biomes round the column bound it. Over a meadow (strength 0) that
    // takes 30 m of sky off what a crater's dig has to write.
    float mn = 1.0e9f, mx = -1.0e9f, strength = 0.0f;
    for (int j = 0; j <= 4; ++j) {
        for (int i = 0; i <= 4; ++i) {
            const float x = x0 + (x1 - x0) * float(i) * 0.25f;
            const float z = z0 + (z1 - z0) * float(j) * 0.25f;
            const float h = height(x, z);
            mn = (std::min)(mn, h);
            mx = (std::max)(mx, h);
            if ((i | j) & 1) continue;   // the biomes at the corners, the edge middles and the centre
            int b[4];
            float w[4];
            const int n = worldgen::biome_mix(world_, params_, x, z, b, w);
            for (int k = 0; k < n; ++k)
                if (b[k] >= 0 && size_t(b[k]) < table_.size())
                    strength = (std::max)(strength, table_[size_t(b[k])].overhang_strength);
        }
    }
    return mx + 4.0f + 0.75f * (mx - mn) + strength * params_.overhang_scale;
}

void WorldGpu::band(float& lo, float& hi) const {
    // Conservative, from the pieces that set the height: the continent mask
    // scaled, plus the tallest biome profile, plus the overhang displacement.
    // Loose on purpose -- a band that is too tight hides terrain, while one
    // that is too wide only costs empty chunks.
    float amp = 0.0f;
    for (size_t i = 0; i < table_.size(); ++i) {
        const float a = table_[i].base_elevation + table_[i].amplitude;
        if (a > amp) amp = a;
        const float b = -table_[i].base_elevation - table_[i].amplitude;
        if (b > amp) amp = b;
    }
    // layer0_height runs roughly -edge_drop .. +1 before scaling; the
    // tallest massif rides on top of it.
    float mt = 0.0f;
    for (int i = 0; i < world_.mountains.count; ++i) if (world_.mountains.h[i] > mt) mt = world_.mountains.h[i];
    const float top = params_.continent_scale * 1.2f + amp + params_.overhang_scale + mt * 1.1f;
    const float bottom = -params_.continent_scale * (params_.edge_drop + 0.6f) - amp -
                         params_.overhang_scale;
    lo = bottom;
    hi = top;
}

}  // namespace engine

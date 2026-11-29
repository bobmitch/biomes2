#include "engine/particles/ambient.h"

#include "engine/render/shader_compile.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace engine {

namespace {

// Must match AmbientKind in shaders/ambient.hlsl.
struct AmbientKindGpu {
    float box_fall[4];   // box x, y, z (full extents); fall m/s
    float span[4];       // first instance, live instances, drift share, sway m
    float size[4];       // size lo, size hi, least pixels, unused
    float colour[4];     // linear rgb, unused
    float frame[4];      // the clock, radians a pixel, wind dir x, wind dir y
    float wind[4];       // wind m/s, gust, drift x, drift z
};
static_assert(sizeof(AmbientKindGpu) == 96, "AmbientKindGpu must match ambient.hlsl");

// A window with soft shoulders, so a field thins in and out instead of
// switching: 0 outside [lo, hi], 1 inside it by `ramp`.
float window(float v, float lo, float hi, float ramp) {
    if (ramp <= 0.0f) return v >= lo && v <= hi ? 1.0f : 0.0f;
    const float a = (v - lo) / ramp, b = (hi - v) / ramp;
    const float t = (std::min)((std::max)(a, 0.0f), (std::min)((std::max)(b, 0.0f), 1.0f));
    return t * t * (3.0f - 2.0f * t);
}

// ...and the same over the clock, where lo > hi means the window wraps
// midnight (a kind that is out at night).
float hour_window(float h, float lo, float hi, float ramp) {
    if (lo <= hi) return window(h, lo, hi, ramp);
    return (std::max)(window(h, lo, 24.0f, ramp), window(h, 0.0f, hi, ramp));
}

}  // namespace

bool AmbientField::init(ID3D12Device* device, const particles::ParticleTable& table,
                        const char* archetypes_path, ID3D12RootSignature* mesh_root,
                        std::string& error) {
    device_ = device;
    kinds_.clear();
    states_.clear();

    for (size_t i = 0; i < table.kinds.size(); ++i) {
        if (table.kinds[i].layer != particles::Layer::Ambient) continue;
        if (kinds_.size() >= kMaxKinds) {
            error = "ambient: more than " + std::to_string(kMaxKinds) + " ambient kinds";
            return false;
        }
        Kind k;
        k.table_index = int(i);
        k.a = table.kinds[i].ambient;
        for (int c = 0; c < 3; ++c) k.colour[c] = table.kinds[i].colour[c];
        k.size[0] = table.kinds[i].size_m.lo;
        k.size[1] = table.kinds[i].size_m.hi;
        kinds_.push_back(k);
        KindState st;
        st.id = table.kinds[i].id;
        states_.push_back(st);
    }
    if (kinds_.empty()) {
        ready_ = true;      // nothing to draw, and that is not a failure
        return true;
    }

    // WHICH BIOMES, read from the biomes' OWN rows. archetypes.json is
    // re-parsed here for the engine's presentation blocks exactly as
    // FogMap re-parses it for `fog`: worldgen's loader is untouched, so
    // nothing in this file can reach the golden hash -- and no biome is
    // named in code or in particles.json, which invariant 7 forbids.
    try {
        const jsonlite::Value root = jsonlite::parse_file(archetypes_path);
        const jsonlite::Array& bs = root.array("biomes");
        for (Kind& k : kinds_) k.per_biome.assign(bs.size(), 0.0f);
        for (size_t b = 0; b < bs.size(); ++b) {
            if (!bs[b].has("ambient")) continue;
            const jsonlite::Value& a = bs[b].at("ambient");
            for (size_t ki = 0; ki < kinds_.size(); ++ki)
                if (a.has(states_[ki].id)) kinds_[ki].per_biome[b] = float(a.number(states_[ki].id));
        }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json ambient: ") + e.what();
        return false;
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader("engine/particles/shaders/ambient.hlsl", "vs_ambient", "vs_5_1", vs, error) ||
        !compile_shader("engine/particles/shaders/ambient.hlsl", "ps_ambient", "ps_5_1", ps, error))
        return false;

    // The cutout particle draw's pipeline, to the field: alpha-tested,
    // depth-writing, three scene targets (direct, ambient, the puddle
    // mask), on the terrain's root signature.
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 3;
    pd.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RTVFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_)))) {
        error = "ambient: CreateGraphicsPipelineState failed";
        return false;
    }

    // The table the vertex shader reads, one copy per frame in flight: the
    // CPU rewrites it every frame (the density is this frame's), so a
    // single buffer would be overwritten while the previous frame runs --
    // the upload-heap trap CLAUDE.md names.
    for (UINT i = 0; i < 2; ++i) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = sizeof(AmbientKindGpu) * kMaxKinds;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                    IID_PPV_ARGS(&table_[i])))) {
            error = "ambient: table buffer creation failed";
            return false;
        }
        D3D12_RANGE none = {0, 0};
        if (FAILED(table_[i]->Map(0, &none, &table_cpu_[i]))) {
            error = "ambient: table Map failed";
            return false;
        }
        std::memset(table_cpu_[i], 0, size_t(rd.Width));
    }

    // The mutation --ambient-test is for: a field that rides along with
    // the camera instead of standing in the world (ambient.hlsl).
    follow_ = std::getenv("BIOMES_AMBIENT_FOLLOW") != nullptr;

    ready_ = true;
    return true;
}

// DECISION 5'S WHOLE MECHANISM: a density field evaluated at the camera,
// turned into a count. No spawn decision is ever made, nothing is kept,
// and zero density is zero instances and no cost.
void AmbientField::update(const Frame& f, const std::vector<float>& biome_weight) {
    live_ = 0;
    if (!ready_ || kinds_.empty()) return;
    AmbientKindGpu* out = static_cast<AmbientKindGpu*>(table_cpu_[f.index % 2]);
    if (!out) return;
    std::memset(out, 0, sizeof(AmbientKindGpu) * kMaxKinds);

    for (size_t i = 0; i < kinds_.size(); ++i) {
        const Kind& k = kinds_[i];
        float d = 0.0f;
        for (size_t b = 0; b < k.per_biome.size() && b < biome_weight.size(); ++b)
            d += biome_weight[b] * k.per_biome[b];
        // The rest of the `where`. Each is a soft window, because a field
        // that switches on at an altitude or on the hour is a field that
        // pops.
        d *= window(f.cam[1], k.a.altitude_m[0], k.a.altitude_m[1], 20.0f);
        d *= hour_window(f.hour, k.a.hours[0], k.a.hours[1], 1.0f);
        if (k.a.rain_max < 1.0f)
            d *= 1.0f - (std::min)(1.0f, (std::max)(0.0f, (f.rain - k.a.rain_max * 0.5f) /
                                                              (std::max)(k.a.rain_max * 0.5f, 0.05f)));
        d = (std::min)(1.0f, (std::max)(0.0f, d));
        states_[i].density = d;
        const UINT n = UINT(float(k.a.count) * d + 0.5f);
        states_[i].live = n;

        AmbientKindGpu& g = out[i];
        for (int c = 0; c < 3; ++c) g.box_fall[c] = k.a.box_m[c];
        g.box_fall[3] = k.a.fall_m_s;
        g.span[0] = float(live_);
        g.span[1] = float(n);
        g.span[2] = k.a.drift;
        g.span[3] = k.a.sway_m;
        g.size[0] = k.size[0];
        g.size[1] = k.size[1];
        g.size[2] = k.a.min_px;
        g.size[3] = follow_ ? 1.0f : 0.0f;
        for (int c = 0; c < 3; ++c) g.colour[c] = k.colour[c];
        g.colour[3] = 0.0f;
        g.frame[0] = f.time;
        g.frame[1] = f.pixel_angle;
        g.frame[2] = f.wind_dir[0];
        g.frame[3] = f.wind_dir[1];
        g.wind[0] = f.wind_speed;
        g.wind[1] = f.gust;
        g.wind[2] = f.drift[0];
        g.wind[3] = f.drift[1];
        live_ += n;
    }
}

void AmbientField::record_draw(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || !pso_ || !live_) return;
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // The terrain root's SRV at t0, where the ballistic pass puts the pool
    // and the rocks put their instance range.
    cmd->SetGraphicsRootShaderResourceView(1, table_[frame % 2]->GetGPUVirtualAddress());
    cmd->SetPipelineState(pso_.Get());
    cmd->DrawInstanced(6, live_, 0, 0);
}

}  // namespace engine

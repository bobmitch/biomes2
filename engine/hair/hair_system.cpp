#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/hair/hair_system.h"

#include "engine/render/gpu_profile.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"
#include "engine/render/shader_heaps.h"
#include "engine/render/wind.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const char* kSim = "engine/render/shaders/hair_sim.hlsl";
const char* kRaster = "engine/render/shaders/hair_raster.hlsl";
const char* kShade = "engine/render/shaders/hair_shade.hlsl";
const char* kDraw = "engine/render/shaders/hair_draw.hlsl";
const char* kCast = "engine/render/shaders/hair_cast.hlsl";

// hair_common.hlsli's HairInst.
struct HairCb {
    float vp[16];
    float org_cam[4], org_prev[4], origin[4], grid[4];
    uint32_t n[4], n2[4];
    int32_t rect[4];
    float screen[4], depth[4], box[4], sdf[4];
    uint32_t sdf_n[4];
    float inv[12];
    float wind[4], accel[4], stiff[4], phys[4], water[4];
    float sigma[4], af[4], ab[4], colour[4], room[4], lamp[4], cloud[4], centre[4], dial[4], flow[4], hat[4], gap[4], sky[4];
};
static_assert(sizeof(HairCb) % 16 == 0 && sizeof(HairCb) <= 1024, "HairCb is a cbuffer of float4s");
const UINT kCbBytes = 1024;

const D3D12_RESOURCE_STATES kUa = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
const D3D12_RESOURCE_STATES kRead =
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

// Under this many pixels of radius a head is its sculpted hair again.
const float kMinPx = 7.0f;
// Segments drawn a pixel of the groom's disc, at density 1. IJGC's bound is half
// a one; the quality is in how many land on the silhouette.
const float kSegsPerPx = 5.0f;
const float kSubstep = 1.0f / 120.0f;

void barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    if (a == b) return;
    D3D12_RESOURCE_BARRIER rb = {};
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    rb.Transition.pResource = r;
    rb.Transition.StateBefore = a;
    rb.Transition.StateAfter = b;
    rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &rb);
}

// Thread groups past a dimension's 65,535 go in rows of 16,384 (the shaders'
// index undoes it).
void dispatch(ID3D12GraphicsCommandList* cmd, UINT64 threads) {
    const UINT64 g = (threads + 63) / 64;
    if (g == 0) return;
    if (g <= 16384) cmd->Dispatch(UINT(g), 1, 1);
    else cmd->Dispatch(16384, UINT((g + 16383) / 16384), 1);
}

void inverse34(const float m[12], float o[12]) {
    const float* r0 = m; const float* r1 = m + 4; const float* r2 = m + 8;
    const float c00 = r1[1] * r2[2] - r1[2] * r2[1], c01 = r1[2] * r2[0] - r1[0] * r2[2], c02 = r1[0] * r2[1] - r1[1] * r2[0];
    const float det = r0[0] * c00 + r0[1] * c01 + r0[2] * c02;
    const float k = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
    const float i[9] = {c00 * k, (r0[2] * r2[1] - r0[1] * r2[2]) * k, (r0[1] * r1[2] - r0[2] * r1[1]) * k,
                        c01 * k, (r0[0] * r2[2] - r0[2] * r2[0]) * k, (r0[2] * r1[0] - r0[0] * r1[2]) * k,
                        c02 * k, (r0[1] * r2[0] - r0[0] * r2[1]) * k, (r0[0] * r1[1] - r0[1] * r1[0]) * k};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) o[r * 4 + c] = i[r * 3 + c];
        o[r * 4 + 3] = -(i[r * 3] * m[3] + i[r * 3 + 1] * m[7] + i[r * 3 + 2] * m[11]);
    }
}

void apply34(const float m[12], const float p[3], float o[3]) {
    for (int r = 0; r < 3; ++r) o[r] = m[r * 4] * p[0] + m[r * 4 + 1] * p[1] + m[r * 4 + 2] * p[2] + m[r * 4 + 3];
}

}  // namespace

Microsoft::WRL::ComPtr<ID3D12Resource> HairSystem::make(UINT64 bytes, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state,
                                                        bool uav) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = type;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = (std::max)(bytes, UINT64(16));
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (uav) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> r;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)))) return nullptr;
    if (type == D3D12_HEAP_TYPE_DEFAULT) bytes_ += d.Width;
    return r;
}

bool HairSystem::upload(ID3D12Resource* dst, const void* data, UINT64 bytes, std::string& error) {
    ComPtr<ID3D12Resource> up = make(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false);
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    if (!up || FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) ||
        FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd))) ||
        FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
        error = "hair upload";
        return false;
    }
    void* p = nullptr;
    up->Map(0, nullptr, &p);
    std::memcpy(p, data, size_t(bytes));
    up->Unmap(0, nullptr);
    cmd->CopyBufferRegion(dst, 0, up.Get(), 0, bytes);
    barrier(cmd.Get(), dst, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    cmd->Close();
    ID3D12CommandList* l[] = {cmd.Get()};
    queue_->ExecuteCommandLists(1, l);
    queue_->Signal(fence.Get(), 1);
    if (fence->GetCompletedValue() < 1) {
        HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(1, ev);
        WaitForSingleObject(ev, INFINITE);
        CloseHandle(ev);
    }
    return true;
}

bool HairSystem::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap,
                      UINT density_srv, UINT density_uav, UINT body_srv, UINT body_uav, UINT depth_srv, UINT cloud_srv, UINT vis_probe_slot,
                      const UINT air_srv[5], ID3D12RootSignature* mesh_root,
                      std::string& error) {
    ready_ = false;
    device_ = device;
    queue_ = queue;
    heap_ = heap;
    mesh_root_ = mesh_root;
    // ---- the shared buffers
    grid_ = make(UINT64(kGrid) * kGrid * kGrid * 4, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
    vgrid_ = make(UINT64(kVGrid) * kVGrid * kVGrid * 16, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
    size_vis(0, 0);
    near_ = make(UINT64(kGrid) * kGrid * kGrid * 8, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
    posed_ = make(UINT64(hair::BodySurface::kMost) * 32, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
    if (!grid_ || !vgrid_ || !vis_ || !near_ || !posed_) { error = "hair buffers"; return false; }
    // The volumes, a slice of kGrid a body: how thick the hair is, and the body it
    // lies on (which way is out, and how far).
    const struct { ComPtr<ID3D12Resource>* r; DXGI_FORMAT f; UINT64 bytes; UINT srv, uav; } vols[] = {
        {&density_, DXGI_FORMAT_R16_FLOAT, 2, density_srv, density_uav},
        {&body_, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, body_srv, body_uav}};
    for (const auto& V : vols) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        td.Width = kGrid;
        td.Height = kGrid;
        td.DepthOrArraySize = UINT16(kGrid * kMaxBodies);
        td.MipLevels = 1;
        td.Format = V.f;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, kRead, nullptr, IID_PPV_ARGS(V.r->ReleaseAndGetAddressOf())))) {
            error = "hair volumes";
            return false;
        }
        bytes_ += UINT64(kGrid) * kGrid * kGrid * kMaxBodies * V.bytes;
        const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Format = V.f;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sv.Texture3D.MipLevels = 1;
        device->CreateShaderResourceView(V.r->Get(), &sv, {h.ptr + SIZE_T(V.srv) * inc});
        D3D12_UNORDERED_ACCESS_VIEW_DESC uv = {};
        uv.Format = V.f;
        uv.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
        uv.Texture3D.WSize = kGrid * kMaxBodies;
        device->CreateUnorderedAccessView(V.r->Get(), nullptr, &uv, {h.ptr + SIZE_T(V.uav) * inc});
    }
    // ---- the root signatures. The compute one reaches the lit world through
    // the same heap slots at the same registers as the terrain's table
    // (Renderer::create_mesh_pipeline), and its own buffers in space 1.
    D3D12_STATIC_SAMPLER_DESC ss[5] = {};
    ss[0].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    ss[0].AddressU = ss[0].AddressV = ss[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    ss[0].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
    ss[0].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    ss[0].MaxLOD = D3D12_FLOAT32_MAX;
    ss[0].ShaderRegister = 1;
    ss[1].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    ss[1].AddressU = ss[1].AddressV = ss[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    ss[1].MaxLOD = D3D12_FLOAT32_MAX;
    ss[1].ShaderRegister = 3;
    ss[2].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    ss[2].AddressU = ss[2].AddressV = ss[2].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    ss[2].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
    ss[2].MaxLOD = D3D12_FLOAT32_MAX;
    ss[2].ShaderRegister = 4;
    // s0, s2: the post chain's, for the air over the strands.
    ss[3] = ss[1];
    ss[3].ShaderRegister = 0;
    ss[4] = ss[1];
    ss[4].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    ss[4].ShaderRegister = 2;
    auto root = [&](const D3D12_ROOT_PARAMETER* p, UINT n, ComPtr<ID3D12RootSignature>& out, const char* what) {
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = n;
        rsd.pParameters = p;
        rsd.NumStaticSamplers = 5;
        rsd.pStaticSamplers = ss;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
            error = std::string(what) + ": " + (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&out)))) {
            error = std::string(what) + ": CreateRootSignature";
            return false;
        }
        return true;
    };
    {
        // register, count, heap slot
        const UINT srv[][3] = {{8, 1, 0},   {20, 5, 24}, {25, 1, 38}, {26, 3, 40},        {29, 1, 45},
                               {30, 1, 0xFFFF}, {38, 5, 48}, {43, 1, 65}, {60, 1, cloud_srv}, {61, 1, depth_srv},
                               {62, 1, density_srv},  {63, 1, body_srv}};
        const int ns = int(sizeof srv / sizeof srv[0]);
        D3D12_DESCRIPTOR_RANGE r[16] = {};
        for (int k = 0; k < ns; ++k) {
            r[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            r[k].BaseShaderRegister = srv[k][0];
            r[k].NumDescriptors = srv[k][1];
            r[k].OffsetInDescriptorsFromTableStart = srv[k][2] == 0xFFFF ? vis_probe_slot : srv[k][2];
        }
        r[ns].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        r[ns].BaseShaderRegister = 8;
        r[ns].RegisterSpace = 1;
        r[ns].NumDescriptors = 1;
        r[ns].OffsetInDescriptorsFromTableStart = density_uav;
        r[ns + 1] = r[ns];
        r[ns + 1].BaseShaderRegister = 9;
        r[ns + 1].OffsetInDescriptorsFromTableStart = body_uav;
        D3D12_ROOT_PARAMETER p[22] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.RegisterSpace = 1;
        for (UINT k = 0; k < 6; ++k) {
            p[1 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[1 + k].Descriptor.ShaderRegister = k;
            p[1 + k].Descriptor.RegisterSpace = 1;
        }
        for (UINT k = 0; k < 8; ++k) {
            p[7 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            p[7 + k].Descriptor.ShaderRegister = k;
            p[7 + k].Descriptor.RegisterSpace = 1;
        }
        p[15].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[15].Descriptor.ShaderRegister = 2;
        p[16].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[16].DescriptorTable.NumDescriptorRanges = UINT(ns + 2);
        p[16].DescriptorTable.pDescriptorRanges = r;
        // The body's field: its points and all its joints, u10, u11, b3.
        for (UINT k = 0; k < 4; ++k) {
            p[17 + k].ParameterType = k < 2 ? D3D12_ROOT_PARAMETER_TYPE_SRV : D3D12_ROOT_PARAMETER_TYPE_UAV;
            p[17 + k].Descriptor.ShaderRegister = k < 2 ? 6 + k : 8 + k;
            p[17 + k].Descriptor.RegisterSpace = 1;
        }
        p[21].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[21].Constants.ShaderRegister = 3;
        p[21].Constants.RegisterSpace = 1;
        p[21].Constants.Num32BitValues = 4;
        if (!root(p, 22, root_, "hair root signature")) return false;
    }
    {
        D3D12_ROOT_PARAMETER p[9] = {};
        D3D12_DESCRIPTOR_RANGE r[6] = {};
        const UINT reg[6] = {7, 8, 9, 16, 17, 14};
        for (int k = 0; k < 6; ++k) {
            r[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            r[k].NumDescriptors = 1;
            r[k].BaseShaderRegister = reg[k];
            r[k].OffsetInDescriptorsFromTableStart = k < 5 ? air_srv[k] : cloud_srv;
        }
        p[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;   // PostConstants
        p[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[8].DescriptorTable.NumDescriptorRanges = 6;
        p[8].DescriptorTable.pDescriptorRanges = r;
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.RegisterSpace = 1;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[1].Constants.ShaderRegister = 1;
        p[1].Constants.RegisterSpace = 1;
        p[1].Constants.Num32BitValues = 4;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[2].Descriptor.ShaderRegister = 2;
        for (UINT k = 0; k < 4; ++k) {
            p[3 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[3 + k].Descriptor.ShaderRegister = k;
            p[3 + k].Descriptor.RegisterSpace = 1;
        }
        if (!root(p, 9, draw_root_, "hair draw root signature")) return false;
    }
    // ---- the kernels
    struct K { const char* file; const char* entry; ComPtr<ID3D12PipelineState>* out; };
    const K ks[] = {{kSim, "cs_body_clear", &bclear_},  {kSim, "cs_body_splat", &bsplat_},
                    {kSim, "cs_body_flood", &bflood_},  {kSim, "cs_body_resolve", &bresolve_},
                    {kSim, "cs_vgrid_clear", &vclear_}, {kSim, "cs_vgrid_splat", &vsplat_}, {kSim, "cs_sim", &sim_},
                    {kSim, "cs_strands", &strands_},    {kSim, "cs_dens_clear", &dclear_},  {kSim, "cs_dens_splat", &dsplat_},
                    {kSim, "cs_dens_resolve", &dresolve_}, {kRaster, "cs_vis_clear", &clear_}, {kRaster, "cs_raster", &raster_},
                    {kShade, "cs_shade", &shade_}};
    for (const K& k : ks) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(k.file, k.entry, "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = root_.Get();
        cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
        if (FAILED(device->CreateComputePipelineState(&cd, IID_PPV_ARGS(k.out->ReleaseAndGetAddressOf())))) {
            error = std::string("hair pso ") + k.entry;
            return false;
        }
    }
    // ---- the draws
    {
        ComPtr<ID3DBlob> vs, ps, psd, vc, pc;
        if (!compile_shader(kDraw, "vs_hair", "vs_5_1", vs, error) || !compile_shader(kDraw, "ps_hair", "ps_5_1", ps, error) ||
            !compile_shader(kDraw, "ps_hair_depth", "ps_5_1", psd, error) ||
            !compile_shader(kCast, "vs_hair_cast", "vs_5_1", vc, error) ||
            !compile_shader(kCast, "ps_hair_cast", "ps_5_1", pc, error))
            return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = draw_root_.Get();
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.SampleMask = UINT_MAX;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.SampleDesc.Count = 1;
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = scene_targets::kColour;
        D3D12_RENDER_TARGET_BLEND_DESC& b = pd.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.SrcBlend = D3D12_BLEND_ONE;
        b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        b.BlendOp = D3D12_BLEND_OP_ADD;
        b.SrcBlendAlpha = D3D12_BLEND_ZERO;
        b.DestBlendAlpha = D3D12_BLEND_ONE;
        b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&draw_)))) { error = "hair pso ps_hair"; return false; }
        pd.PS = {psd->GetBufferPointer(), psd->GetBufferSize()};
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.RTVFormats[0] = scene_targets::kMotion;
        b.BlendEnable = FALSE;
        if (FAILED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&draw_depth_)))) { error = "hair pso ps_hair_depth"; return false; }
        pd.pRootSignature = mesh_root;
        pd.VS = {vc->GetBufferPointer(), vc->GetBufferSize()};
        pd.PS = {pc->GetBufferPointer(), pc->GetBufferSize()};
        pd.NumRenderTargets = 0;
        pd.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.RasterizerState.SlopeScaledDepthBias = 1.0f;
        pd.RasterizerState.DepthBiasClamp = 0.002f;
        if (FAILED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&cast_)))) { error = "hair pso caster"; return false; }
    }
    ready_ = true;
    return true;
}

int HairSystem::add_groom(const hair::GroomDef& def, const hair::GroomMesh& m, std::string& error) {
    if (!ready_) { error = "strand hair is not up"; return -1; }
    std::unique_ptr<Groom> g(new Groom());
    g->def = def;
    g->mesh = m;
    struct B { ComPtr<ID3D12Resource>* r; const void* p; UINT64 n; };
    const B bs[] = {{&g->rest, m.rest.data(), m.rest.size() * 4},
                    {&g->info, m.info.data(), m.info.size() * 4},
                    {&g->grest, m.guide_rest.data(), m.guide_rest.size() * 4},
                    {&g->ginfo, m.guide_info.data(), m.guide_info.size() * 4},
                    {&g->sdf, m.sdf.d.data(), m.sdf.d.size() * 4}};
    for (const B& b : bs) {
        *b.r = make(b.n, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, false);
        if (!*b.r) { error = "hair groom buffers"; return -1; }
        if (!upload(b.r->Get(), b.p, b.n, error)) return -1;
    }
    g->mesh.rest.clear();
    g->mesh.rest.shrink_to_fit();
    g->mesh.info.clear();
    g->mesh.info.shrink_to_fit();
    grooms_.push_back(std::move(g));
    return int(grooms_.size()) - 1;
}

void HairSystem::retune(int groom, const hair::GroomDef& def) {
    if (groom < 0 || size_t(groom) >= grooms_.size()) return;
    grooms_[size_t(groom)]->def = def;
    hair::groom_optics(def, grooms_[size_t(groom)]->mesh);
}

int HairSystem::add_surface(const hair::BodySurface& s, std::string& error) {
    if (!ready_ || s.points.empty() || s.points.size() > hair::BodySurface::kMost) { error = "no surface for hair to lie on"; return -1; }
    Surface o;
    o.points = UINT(s.points.size());
    o.r = make(s.points.size() * sizeof s.points[0], D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, false);
    if (!o.r) { error = "hair surface"; return -1; }
    if (!upload(o.r.Get(), s.points.data(), s.points.size() * sizeof s.points[0], error)) return -1;
    surfaces_.push_back(o);
    return int(surfaces_.size()) - 1;
}

void HairSystem::wear(uint64_t id, int surface) {
    for (size_t i = worn_.size(); i-- > 0;) if (worn_[i].first == id) worn_.erase(worn_.begin() + ptrdiff_t(i));
    if (surface >= 0) worn_.push_back({id, surface});
}

void HairSystem::set_hat(uint64_t id, const float plane[4], const float gap[4]) {
    for (size_t i = hats_.size(); i-- > 0;) if (hats_[i].id == id) hats_.erase(hats_.begin() + ptrdiff_t(i));
    if (!plane || !gap) return;
    Hat h;
    h.id = id;
    std::memcpy(h.plane, plane, sizeof h.plane);
    std::memcpy(h.gap, gap, sizeof h.gap);
    hats_.push_back(h);
}

void HairSystem::clear_bodies() {
    for (Inst& in : inst_) { in.fresh = true; in.prev_ok = false; in.id = 0; in.live = false; }
    live_ = 0;
}

void HairSystem::set_bodies(const std::vector<Body>& b) {
    bodies_ = b;
    // The caller's matrices are its own scratch: keep the ones that matter.
    body_bones_.resize(b.size());
    for (size_t i = 0; i < b.size(); ++i) {
        if (b[i].bones) body_bones_[i].assign(b[i].bones, b[i].bones + b[i].joints * 12);
        else body_bones_[i].clear();
        bodies_[i].bones = body_bones_[i].data();
        for (const auto& w : worn_) if (w.first == b[i].id) bodies_[i].surface = w.second;
    }
}

bool HairSystem::wearing(uint64_t id) const {
    for (const Inst& in : inst_) if (in.live && in.id == id) return true;
    return false;
}

bool HairSystem::any_in_water() const {
    for (const Inst& in : inst_) if (in.live && in.visible && in.in_water) return true;
    return false;
}

void HairSystem::set_wetness(uint64_t id, float w) {
    for (Inst& in : inst_) if (in.id == id) in.wet = w;
}

bool HairSystem::wake(Inst& in, int groom, uint64_t id, std::string& error) {
    const hair::GroomMesh& m = grooms_[size_t(groom)]->mesh;
    if (in.groom != groom) {
        const UINT64 pts = UINT64(m.strands) * UINT64(m.points);
        in = Inst();
        in.guide = make(UINT64(m.guides) * m.points * 48, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
        for (int k = 0; k < 2; ++k) in.pos[k] = make(pts * 16, D3D12_HEAP_TYPE_DEFAULT, kRead, true);
        in.shade = make(pts * 8, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
        in.seen = make(pts * 4, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
        for (UINT f = 0; f < kFrames; ++f) {
            in.palette[f] = make(32 * 48, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false);
            in.cb[f] = make(kCbBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false);
            in.joints[f] = make(kMaxJoints * 48, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, false);
            if (!in.palette[f] || !in.cb[f] || !in.joints[f]) { error = "hair body constants"; return false; }
            in.palette[f]->Map(0, nullptr, reinterpret_cast<void**>(&in.palette_cpu[f]));
            in.joints[f]->Map(0, nullptr, reinterpret_cast<void**>(&in.joints_cpu[f]));
            in.cb[f]->Map(0, nullptr, reinterpret_cast<void**>(&in.cb_cpu[f]));
        }
        if (!in.guide || !in.pos[0] || !in.pos[1] || !in.shade || !in.seen) { error = "hair body buffers"; return false; }
        in.groom = groom;
    }
    in.id = id;
    in.fresh = true;
    in.prev_ok = false;
    in.wet = 0.0f;
    in.prev_strands = 0;
    for (int k = 0; k < 3; ++k) in.vel[k] = in.acc[k] = 0.0f;
    return true;
}

// The layer buffer, sized to the detail asked for and never shrunk below it. If it
// cannot be made the old one stays: hair is then coarser close up, not gone.
void HairSystem::size_vis(UINT w, UINT h) {
    for (size_t i = retired_.size(); i-- > 0;)
        if (--retired_[i].frames <= 0) retired_.erase(retired_.begin() + ptrdiff_t(i));
    UINT want = kVisPixels * (set_.detail <= 0 ? 1u : 2u);
    if (set_.detail >= 2) want = (std::max)(want, (w + 4) * (h + 4));
    if (want == vis_pixels_) return;
    ComPtr<ID3D12Resource> r = make(UINT64(want) * (kLayers + 1) * 4, D3D12_HEAP_TYPE_DEFAULT, kUa, true);
    if (!r) return;
    if (vis_) {
        bytes_ -= UINT64(vis_pixels_) * (kLayers + 1) * 4;
        retired_.push_back({vis_, 4});
    }
    vis_ = r;
    vis_pixels_ = want;
}

void HairSystem::prepare(const Frame& f) {
    frame_ = f;
    report_.clear();
    live_ = 0;
    for (Inst& in : inst_) in.live = false;
    if (!ready_ || !set_.on) return;
    size_vis(f.w, f.h);
    const float focal = float(f.h) * 0.5f / (std::max)(f.tan_half, 1e-3f);

    // ---- who has it: the nearest bodies whose heads are big enough to see
    struct Pick { size_t b; float px; float dist; };
    std::vector<Pick> picks;
    for (size_t i = 0; i < bodies_.size(); ++i) {
        const Body& b = bodies_[i];
        if (b.groom < 0 || size_t(b.groom) >= grooms_.size() || !b.bones) continue;
        const Groom& g = *grooms_[size_t(b.groom)];
        bool ok = true;
        for (int j : g.mesh.palette) ok = ok && size_t(j) < b.joints;
        if (!ok) continue;
        float c[3];
        const float* M = b.bones + size_t(g.mesh.palette[0]) * 12;
        apply34(M, g.mesh.centre, c);
        const float s = std::sqrt(M[0] * M[0] + M[4] * M[4] + M[8] * M[8]);
        const float d[3] = {c[0] - f.cam[0], c[1] - f.cam[1], c[2] - f.cam[2]};
        const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float px = g.mesh.radius * s * focal / (std::max)(dist, 0.1f);
        bool had = false;
        for (const Inst& in : inst_) had = had || (in.id == b.id && in.last_used + 1 == f.number);
        if (px < kMinPx * (had ? 0.85f : 1.0f)) continue;
        picks.push_back({i, px, dist});
    }
    std::sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return a.px > b.px; });
    if (picks.size() > kMaxBodies) picks.resize(kMaxBodies);

    for (const Pick& p : picks) {
        const Body& b = bodies_[p.b];
        Inst* in = nullptr;
        for (Inst& q : inst_) if (q.id == b.id && q.groom == b.groom) in = &q;
        if (!in) {
            // A slot of the same groom first (its buffers stand), then an empty
            // one, then the longest unused; never one worn this frame.
            Inst* best = nullptr;
            int score = -1;
            for (Inst& q : inst_) {
                bool wanted = false;
                for (const Pick& o : picks) wanted = wanted || (bodies_[o.b].id == q.id && q.id != 0);
                if (q.live || wanted) continue;
                const int s = q.groom == b.groom ? 3 : (q.groom < 0 ? 2 : 1);
                if (s > score || (s == score && best && q.last_used < best->last_used)) { best = &q; score = s; }
            }
            std::string err;
            // A slot being given other buffers may still be on the GPU: hold the
            // old ones until both frames are through (they are a frame old at
            // least, or this waits).
            if (!best) continue;
            if (best->groom >= 0 && best->groom != b.groom && best->last_used + kFrames + 1 > f.number) continue;
            if (!wake(*best, b.groom, b.id, err)) { note_ = err; continue; }
            in = best;
        }
        const Groom& g = *grooms_[size_t(b.groom)];
        const hair::GroomMesh& m = g.mesh;
        if (in->last_used + 1 != f.number && in->last_used != f.number) { in->fresh = true; in->prev_ok = false; }

        // ---- where the head is, and how it got there
        const float* M0 = b.bones + size_t(m.palette[0]) * 12;
        float org[3];
        apply34(M0, m.centre, org);
        in->scale = std::sqrt(M0[0] * M0[0] + M0[4] * M0[4] + M0[8] * M0[8]);
        float jump = 0.0f;
        for (int k = 0; k < 3; ++k) jump += (org[k] - in->origin[k]) * (org[k] - in->origin[k]);
        if (jump > 1.5f * 1.5f) { in->fresh = true; in->prev_ok = false; }
        const float dt = f.still ? 1.0f / 30.0f : (std::min)((std::max)(f.dt, 0.0f), 0.1f);
        for (int k = 0; k < 3; ++k) {
            in->prev_origin[k] = in->prev_ok ? in->origin[k] : org[k];
            in->origin[k] = org[k];
        }
        std::memcpy(in->prev_bones, in->bones, sizeof in->bones);
        for (size_t j = 0; j < m.palette.size(); ++j) {
            const float* src = b.bones + size_t(m.palette[j]) * 12;
            float* dst = in->bones + j * 12;
            std::memcpy(dst, src, 48);
            for (int k = 0; k < 3; ++k) dst[k * 4 + 3] = src[k * 4 + 3] - org[k];
        }
        if (in->fresh) std::memcpy(in->prev_bones, in->bones, sizeof in->bones);
        const bool step = dt > 1e-5f && set_.sim;
        in->substeps = in->fresh ? 1 : (step ? (std::min)((std::max)(int(std::ceil(dt / kSubstep - 0.25f)), 1), 5) : 0);
        if (!set_.sim) { in->substeps = 1; in->fresh = true; }
        if (step && !in->fresh) {
            // The head's velocity, eased over two or three frames: physics steps a
            // body up a stair in one, and that is not a blow to the hair.
            const float e = 1.0f - std::exp(-dt / 0.035f);
            for (int k = 0; k < 3; ++k) {
                const float v = (org[k] - in->prev_origin[k]) / dt, old = in->vel[k];
                in->vel[k] += (v - old) * e;
                in->acc[k] = (in->vel[k] - old) / dt;
            }
            const float al = std::sqrt(in->acc[0] * in->acc[0] + in->acc[1] * in->acc[1] + in->acc[2] * in->acc[2]);
            if (al > 45.0f) for (float& a : in->acc) a *= 45.0f / al;
        } else if (in->fresh) {
            for (int k = 0; k < 3; ++k) in->vel[k] = in->acc[k] = 0.0f;
        }

        // ---- the air going past it
        const float gust = wind_gust_at(org[0], org[2], f.wind_dir[0], f.wind_dir[1], f.gust, f.drift[0], f.drift[1], f.time);
        const float air = f.wind_speed * gust * f.shelter * (b.room[0] < 1.0f ? b.room[0] * b.room[0] : 1.0f) * set_.wind * 0.75f;
        // Under water: past the head goes the water it moves through -- less what the
        // hair has set moving with it, which catches up over half a second and
        // GOES ON when the head stops, so the hair drifts on past the face.
        if (in->fresh) for (float& c : in->carried) c = 0.0f;
        for (int k = 0; k < 3; ++k) in->carried[k] += (0.45f * in->vel[k] - in->carried[k]) * (1.0f - std::exp(-dt / 0.55f));
        const float wind[3] = {f.wind_dir[0] * air - in->vel[0], -in->vel[1], f.wind_dir[1] * air - in->vel[2]};

        // ---- the water, and how wet it has got
        float water = -1e6f;
        if (f.water_at) water = f.water_at(org[0], org[2]) - org[1];
        const float R = m.radius * in->scale;
        in->in_water = water > -R;
        if (set_.wet >= 0.0f) in->wet = set_.wet;
        else if (water > 0.0f) in->wet = (std::min)(1.0f, in->wet + dt * 3.0f);
        else {
            in->wet += dt * f.rain * b.room[0] / 25.0f;
            in->wet -= dt * (f.rain > 0.05f ? 0.0f : (1.0f + 0.15f * std::fabs(air)) / 90.0f);
            in->wet = (std::min)((std::max)(in->wet, 0.0f), 1.0f);
        }

        // ---- on the screen
        const float rel[3] = {org[0] - f.cam[0], org[1] - f.cam[1], org[2] - f.cam[2]};
        float clip[4];
        for (int c = 0; c < 4; ++c)
            clip[c] = rel[0] * f.view_proj[c] + rel[1] * f.view_proj[4 + c] + rel[2] * f.view_proj[8 + c] + f.view_proj[12 + c];
        const float w = clip[3], reach = R * 1.05f;
        in->visible = w > -reach;
        int x0 = 0, y0 = 0, x1 = int(f.w), y1 = int(f.h);
        if (w > reach + f.near_m) {
            // A sphere's image, a little generous.
            const float rp = reach * focal / std::sqrt((std::max)(w * w - reach * reach, 1e-4f));
            const float cx = (clip[0] / w * 0.5f + 0.5f) * float(f.w), cy = (0.5f - clip[1] / w * 0.5f) * float(f.h);
            const float grow = 1.0f + 0.35f * (std::fabs(clip[0] / w) + std::fabs(clip[1] / w));
            x0 = (std::max)(0, int(std::floor(cx - rp * grow)) - 1);
            y0 = (std::max)(0, int(std::floor(cy - rp * grow)) - 1);
            x1 = (std::min)(int(f.w), int(std::ceil(cx + rp * grow)) + 1);
            y1 = (std::min)(int(f.h), int(std::ceil(cy + rp * grow)) + 1);
        }
        if (x1 <= x0 || y1 <= y0) in->visible = false;
        in->rect[0] = x0; in->rect[1] = y0;
        in->rect[2] = (std::max)(0, x1 - x0); in->rect[3] = (std::max)(0, y1 - y0);

        // ---- how many strands that is worth
        const float area = 3.14159f * p.px * p.px * 0.7f;
        const float want = area * kSegsPerPx * set_.density / float(m.points - 1);
        in->prev_strands = in->prev_ok ? in->strands : 0;
        in->strands = (std::min)((std::max)(int(want), (std::min)(500, m.strands)),
                                 (std::max)(500, int(float(m.strands) * (std::min)(set_.density, 1.0f))));
        in->strands = (std::min)(in->strands, m.strands);
        in->width = g.def.strand_um * 1e-6f * in->scale * float(m.strands) / float(in->strands);
        in->radius = R;
        in->cur ^= 1;
        in->live = true;
        std::memcpy(in->room, b.room, sizeof in->room);
        std::memcpy(in->lamp, b.lamp, sizeof in->lamp);

        Report r;
        r.id = b.id; r.groom = b.groom; r.strands = in->strands; r.total = m.strands;
        r.px = p.px; r.wet = in->wet; r.substeps = in->substeps; r.fresh = in->fresh;
        std::memcpy(r.rect, in->rect, sizeof r.rect);
        std::memcpy(r.wind, wind, sizeof r.wind);
        std::memcpy(r.accel, in->acc, sizeof r.accel);
        std::memcpy(r.origin, org, sizeof r.origin);

        // ---- the constants (the pixels are shared out below)
        HairCb& cb = *reinterpret_cast<HairCb*>(in->cb_cpu[f.index]);
        std::memset(&cb, 0, sizeof cb);
        std::memcpy(cb.vp, f.view_proj, sizeof cb.vp);
        for (int k = 0; k < 3; ++k) {
            cb.org_cam[k] = rel[k];
            cb.org_prev[k] = in->prev_origin[k] - f.cam[k];
            cb.origin[k] = org[k];
            cb.wind[k] = wind[k];
            cb.flow[k] = in->carried[k] - in->vel[k];
            cb.accel[k] = -in->acc[k];
            cb.box[k] = m.lo[k];
            cb.sdf[k] = m.sdf.lo[k];
            cb.sigma[k] = m.sigma[k];
            cb.af[k] = m.a_f[k];
            cb.ab[k] = m.a_b[k];
            cb.colour[k] = g.def.colour[k];
            cb.lamp[k] = in->lamp[k];
        }
        cb.org_cam[3] = in->width;
        cb.org_prev[3] = in->prev_ok && !in->fresh ? 1.0f : 0.0f;
        cb.origin[3] = float(std::fmod(double(f.time), 512.0));
        cb.accel[1] -= 9.81f * g.def.gravity;
        // Never nought: a groom put on while the clock stands still is stepped once.
        cb.accel[3] = (std::max)(dt / float((std::max)(in->substeps, 1)), 1.0f / 480.0f);
        cb.wind[3] = 0.45f;
        cb.flow[3] = set_.water;
        for (const Hat& h : hats_) if (h.id == b.id) { std::memcpy(cb.hat, h.plane, sizeof cb.hat); std::memcpy(cb.gap, h.gap, sizeof cb.gap); }
        const float half = R * 1.12f + 0.01f;
        for (int k = 0; k < 3; ++k) cb.grid[k] = -half;
        cb.grid[3] = 2.0f * half / float(kGrid);
        int stride = p.px < 22.0f ? 4 : (p.px < 50.0f ? 2 : 1);
        while (stride > 1 && (m.points - 1) % stride) stride /= 2;
        r.stride = stride;
        cb.n[0] = uint32_t(in->strands); cb.n[1] = uint32_t(m.points); cb.n[2] = uint32_t(m.guides); cb.n[3] = uint32_t(stride);
        cb.n2[0] = uint32_t(in->prev_strands);
        cb.n2[2] = uint32_t(in - inst_);
        cb.n2[3] = uint32_t(f.number & 0x7FFFFFFFu) + 1u;
        const float zlo = (std::max)(w - R * 1.15f, f.near_m), zhi = (std::max)(w + R * 1.15f, zlo + 0.01f);
        cb.depth[0] = zlo; cb.depth[1] = 1.0f / (zhi - zlo); cb.depth[2] = f.near_m; cb.depth[3] = f.far_m;
        cb.box[3] = m.size;
        cb.sdf[3] = m.sdf.cell;
        cb.sdf_n[0] = uint32_t(m.sdf.nx);
        cb.sdf_n[2] = uint32_t(in->substeps);
        cb.sdf_n[3] = 3;
        inverse34(in->bones, cb.inv);
        cb.stiff[0] = g.def.stiff_root; cb.stiff[1] = g.def.stiff_tip; cb.stiff[2] = g.def.stiff_fade; cb.stiff[3] = g.def.bend;
        cb.phys[0] = g.def.drag; cb.phys[1] = g.def.friction; cb.phys[2] = in->wet; cb.phys[3] = in->scale;
        cb.water[2] = g.def.gloss;
        cb.water[0] = water; cb.water[1] = in->in_water ? 1.0f : 0.0f;
        cb.sigma[3] = g.def.roughness;
        cb.af[3] = g.def.shift_deg * 3.14159265f / 180.0f;
        cb.ab[3] = g.def.colour_var;
        cb.colour[3] = g.def.grey;
        std::memcpy(cb.room, in->room, sizeof cb.room);
        std::memcpy(cb.cloud, f.cloud, sizeof cb.cloud);
        cb.centre[3] = R;
        cb.dial[0] = set_.self_shadow; cb.dial[1] = set_.ambient; cb.dial[2] = float(set_.debug); cb.dial[3] = 1.0f;
        cb.sky[0] = set_.sheen; cb.sky[1] = set_.fire_day; cb.sky[2] = cb.sky[3] = 0.0f;

        std::memcpy(in->palette_cpu[f.index], in->bones, 16 * 48);
        std::memcpy(in->palette_cpu[f.index] + 16 * 48, in->prev_bones, 16 * 48);
        in->px = p.px;
        in->surface = b.joints <= kMaxJoints && b.surface < int(surfaces_.size()) ? b.surface : -1;
        if (in->surface >= 0) {
            float* dst = reinterpret_cast<float*>(in->joints_cpu[f.index]);
            for (size_t j = 0; j < b.joints; ++j) {
                float M[12];
                std::memcpy(M, b.bones + j * 12, sizeof M);
                for (int k = 0; k < 3; ++k) M[k * 4 + 3] -= org[k];
                std::memcpy(dst + j * 12, M, sizeof M);
            }
        }
        in->last_used = f.number;
        report_.push_back(r);
        ++live_;
    }

    // ---- the pixels: each groom its rectangle, all of them coarser until they fit
    int ds = 1;
    for (;; ds *= 2) {
        UINT64 sum = 0;
        for (const Inst& in : inst_)
            if (in.live && in.visible) sum += UINT64((in.rect[2] + ds * 2) / ds) * UINT64((in.rect[3] + ds * 2) / ds);
        if (sum <= vis_pixels_ || ds >= 16) break;
    }
    UINT at = 0;
    for (Inst& in : inst_) {
        if (!in.live) continue;
        HairCb& cb = *reinterpret_cast<HairCb*>(in.cb_cpu[f.index]);
        in.ds = ds;
        const int x0 = in.rect[0] / ds, y0 = in.rect[1] / ds;
        const int x1 = (in.rect[0] + in.rect[2] + ds - 1) / ds, y1 = (in.rect[1] + in.rect[3] + ds - 1) / ds;
        cb.rect[0] = x0; cb.rect[1] = y0; cb.rect[2] = x1 - x0; cb.rect[3] = y1 - y0;
        cb.n2[1] = at * (kLayers + 1);
        if (in.visible) at += UINT(x1 - x0) * UINT(y1 - y0);
        cb.screen[0] = float(f.w); cb.screen[1] = float(f.h); cb.screen[2] = float(ds); cb.screen[3] = focal;
        for (Report& r : report_) if (r.id == in.id) r.downscale = ds;
    }
}

void HairSystem::set_view(const float vp[16]) {
    std::memcpy(frame_.view_proj, vp, sizeof frame_.view_proj);
    for (Inst& in : inst_)
        if (in.live) std::memcpy(reinterpret_cast<HairCb*>(in.cb_cpu[frame_.index])->vp, vp, 64);
}

void HairSystem::bind(ID3D12GraphicsCommandList* cmd, const Inst& in) {
    const Groom& g = *grooms_[size_t(in.groom)];
    cmd->SetComputeRootConstantBufferView(0, in.cb[frame_.index]->GetGPUVirtualAddress());
    ID3D12Resource* s[6] = {g.rest.Get(), g.info.Get(), g.grest.Get(), g.ginfo.Get(), in.palette[frame_.index].Get(), g.sdf.Get()};
    for (UINT k = 0; k < 6; ++k) cmd->SetComputeRootShaderResourceView(1 + k, s[k]->GetGPUVirtualAddress());
    ID3D12Resource* u[8] = {in.guide.Get(), in.pos[in.cur].Get(), in.pos[in.cur].Get(), grid_.Get(),
                            vis_.Get(),     in.shade.Get(),      in.seen.Get(),        vgrid_.Get()};
    for (UINT k = 0; k < 8; ++k) cmd->SetComputeRootUnorderedAccessView(7 + k, u[k]->GetGPUVirtualAddress());
    // With no surface its points are never read, but a root buffer must be something.
    cmd->SetComputeRootShaderResourceView(17, (in.surface >= 0 ? surfaces_[size_t(in.surface)].r : g.rest)->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(18, in.joints[frame_.index]->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(19, near_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(20, posed_->GetGPUVirtualAddress());
}

// Each body as it stands this frame, before anything moves against it.
void HairSystem::record_body(ID3D12GraphicsCommandList* cmd) {
    const UINT cells = kGrid * kGrid * kGrid;
    barrier(cmd, body_.Get(), kRead, kUa);
    for (Inst& in : inst_) {
        if (!in.live) continue;
        // A head a thumbnail high does with last time's, one frame in four.
        if (in.px < 60.0f && !in.fresh && in.field_of == in.surface && (frame_.number + UINT64(&in - inst_)) % 4 != 0) continue;
        in.field_of = in.surface;
        bind(cmd, in);
        const UINT n = in.surface >= 0 ? surfaces_[size_t(in.surface)].points : 0;
        auto pass = [&](UINT from, UINT to, UINT step) {
            const UINT c[4] = {from, to, step, n};
            cmd->SetComputeRoot32BitConstants(21, 4, c, 0);
        };
        UINT from = 0;
        pass(0, 0, 0);
        if (n) {
            cmd->SetPipelineState(bclear_.Get());
            cmd->Dispatch(cells / 64, 1, 1);
            uav(cmd);
            cmd->SetPipelineState(bsplat_.Get());
            cmd->Dispatch((n + 63) / 64, 1, 1);
            uav(cmd);
            cmd->SetPipelineState(bflood_.Get());
            for (UINT step : {8u, 4u, 2u, 1u}) {
                pass(from, cells - from, step);
                cmd->Dispatch(kGrid / 4, kGrid / 4, kGrid / 4);
                uav(cmd);
                from = cells - from;
            }
            pass(from, 0, 0);
        }
        cmd->SetPipelineState(bresolve_.Get());
        cmd->Dispatch(kGrid / 4, kGrid / 4, kGrid / 4);
        uav(cmd);
    }
    barrier(cmd, body_.Get(), kUa, kRead);
}

void HairSystem::uav(ID3D12GraphicsCommandList* cmd) {
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    cmd->ResourceBarrier(1, &b);
}

void HairSystem::record_sim(ID3D12GraphicsCommandList* cmd, GpuProfiler* prof) {
    if (!ready_ || live_ == 0) return;
    bind_shader_heaps(cmd);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootDescriptorTable(16, heap_->GetGPUDescriptorHandleForHeapStart());
    record_body(cmd);
    if (prof) prof->mark(cmd, "hair: body");
    // The guides first: they read last frame's density.
    for (Inst& in : inst_) {
        if (!in.live || in.substeps == 0) continue;
        const hair::GroomMesh& m = grooms_[size_t(in.groom)]->mesh;
        bind(cmd, in);
        cmd->SetPipelineState(vclear_.Get());
        cmd->Dispatch((kVGrid * kVGrid * kVGrid * 4 + 63) / 64, 1, 1);
        uav(cmd);
        if (!in.fresh) {
            cmd->SetPipelineState(vsplat_.Get());
            cmd->Dispatch((UINT(m.guides * m.points) + 63) / 64, 1, 1);
            uav(cmd);
        }
        cmd->SetPipelineState(sim_.Get());
        cmd->Dispatch((UINT(m.guides) + 15) / 16, 1, 1);
        uav(cmd);
    }
    if (prof) prof->mark(cmd, "hair: guides");
    for (Inst& in : inst_)
        if (in.live) barrier(cmd, in.pos[in.cur].Get(), kRead, kUa);
    for (Inst& in : inst_) {
        if (!in.live) continue;
        bind(cmd, in);
        cmd->SetPipelineState(strands_.Get());
        dispatch(cmd, UINT64(in.strands) * UINT64(grooms_[size_t(in.groom)]->mesh.points));
    }
    uav(cmd);
    if (prof) prof->mark(cmd, "hair: strands");
    barrier(cmd, density_.Get(), kRead, kUa);
    for (Inst& in : inst_) {
        if (!in.live) continue;
        const int P = grooms_[size_t(in.groom)]->mesh.points;
        bind(cmd, in);
        cmd->SetPipelineState(dclear_.Get());
        cmd->Dispatch(kGrid * kGrid * kGrid / 64, 1, 1);
        uav(cmd);
        cmd->SetPipelineState(dsplat_.Get());
        cmd->Dispatch((UINT((std::min)(in.strands, 6000)) * UINT(P) + 63) / 64, 1, 1);
        uav(cmd);
        cmd->SetPipelineState(dresolve_.Get());
        cmd->Dispatch(kGrid / 4, kGrid / 4, kGrid / 4);
        uav(cmd);
    }
    barrier(cmd, density_.Get(), kUa, kRead);
    for (Inst& in : inst_)
        if (in.live) barrier(cmd, in.pos[in.cur].Get(), kUa, kRead);
    if (prof) prof->mark(cmd, "hair: density");
}

void HairSystem::record_cast(ID3D12GraphicsCommandList* cmd, const float vp[16], float texel, const float light[3],
                             float range, float clear) {
    if (!ready_ || live_ == 0) return;
    bool bound = false;
    for (Inst& in : inst_) {
        if (!in.live) continue;
        const float* o = in.origin;
        if (light && range > 0.0f) {
            const float dx = o[0] - light[0], dy = o[1] - light[1], dz = o[2] - light[2];
            if (dx * dx + dy * dy + dz * dz > (range + in.radius) * (range + in.radius)) continue;
        }
        float c[24];
        for (int r = 0; r < 3; ++r) for (int k = 0; k < 4; ++k) c[r * 4 + k] = vp[r * 4 + k];
        for (int k = 0; k < 4; ++k)
            c[12 + k] = float(double(o[0]) * vp[k] + double(o[1]) * vp[4 + k] + double(o[2]) * vp[8 + k] + vp[12 + k]);
        // Outside the view: its centre further out than its own reach.
        const float w = c[15], sx = std::sqrt(vp[0] * vp[0] + vp[4] * vp[4] + vp[8] * vp[8]),
                    sy = std::sqrt(vp[1] * vp[1] + vp[5] * vp[5] + vp[9] * vp[9]);
        if (std::fabs(c[12]) > (std::max)(w, 0.0f) + in.radius * sx * 1.6f ||
            std::fabs(c[13]) > (std::max)(w, 0.0f) + in.radius * sy * 1.6f || w < -in.radius)
            continue;
        const hair::GroomMesh& m = grooms_[size_t(in.groom)]->mesh;
        const int n = (std::min)(in.strands, int(kCastStrands));
        c[16] = in.width * float(in.strands) / float(n);
        c[17] = float(m.points);
        c[18] = 0.55f * texel;
        c[19] = clear;
        for (int k = 0; k < 3; ++k) c[20 + k] = light ? light[k] - o[k] : 0.0f;
        c[23] = 0.0f;
        if (!bound) {
            cmd->SetPipelineState(cast_.Get());
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            bound = true;
        }
        cmd->SetGraphicsRoot32BitConstants(0, 24, c, 0);
        cmd->SetGraphicsRootShaderResourceView(1, in.pos[in.cur]->GetGPUVirtualAddress());
        cmd->DrawInstanced(UINT(m.points - 1) * 6, UINT(n), 0, 0);
    }
}

void HairSystem::record_raster(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS shadow_cb, GpuProfiler* prof) {
    if (!ready_ || live_ == 0) return;
    bool any = false;
    for (const Inst& in : inst_) any = any || (in.live && in.visible);
    if (!any) return;
    bind_shader_heaps(cmd);
    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRootConstantBufferView(15, shadow_cb);
    cmd->SetComputeRootDescriptorTable(16, heap_->GetGPUDescriptorHandleForHeapStart());
    auto each = [&](const std::function<void(Inst&)>& fn) {
        for (Inst& in : inst_) if (in.live && in.visible) { bind(cmd, in); fn(in); }
    };
    each([&](Inst& in) { barrier(cmd, in.pos[in.cur].Get(), kRead, kUa); });
    cmd->SetPipelineState(clear_.Get());
    each([&](Inst& in) {
        const HairCb& cb = *reinterpret_cast<const HairCb*>(in.cb_cpu[frame_.index]);
        dispatch(cmd, UINT64(cb.rect[2]) * UINT64(cb.rect[3]));
    });
    uav(cmd);
    cmd->SetPipelineState(raster_.Get());
    each([&](Inst& in) {
        const HairCb& cb = *reinterpret_cast<const HairCb*>(in.cb_cpu[frame_.index]);
        dispatch(cmd, UINT64(in.strands) * UINT64((cb.n[1] - 1) / cb.n[3]));
    });
    uav(cmd);
    if (prof) prof->mark(cmd, "hair: raster");
    cmd->SetPipelineState(shade_.Get());
    each([&](Inst& in) { dispatch(cmd, UINT64(in.strands) * UINT64(grooms_[size_t(in.groom)]->mesh.points)); });
    uav(cmd);
    each([&](Inst& in) { barrier(cmd, in.pos[in.cur].Get(), kUa, kRead); });
    if (prof) prof->mark(cmd, "hair: shading");
}

void HairSystem::record_resolve(ID3D12GraphicsCommandList* cmd, D3D12_GPU_VIRTUAL_ADDRESS shadow_cb,
                                D3D12_GPU_VIRTUAL_ADDRESS post_cb, int side,
                                D3D12_CPU_DESCRIPTOR_HANDLE scene, D3D12_CPU_DESCRIPTOR_HANDLE motion,
                                D3D12_CPU_DESCRIPTOR_HANDLE dsv) {
    if (!ready_ || live_ == 0) return;
    // Far to near: grooms over grooms.
    std::vector<Inst*> order;
    for (Inst& in : inst_) if (in.live && in.visible && (side != 1 || in.in_water)) order.push_back(&in);
    if (order.empty()) return;
    auto d2 = [&](const Inst* i) {
        float s = 0.0f;
        for (int k = 0; k < 3; ++k) s += (i->origin[k] - frame_.cam[k]) * (i->origin[k] - frame_.cam[k]);
        return s;
    };
    std::sort(order.begin(), order.end(), [&](const Inst* a, const Inst* b) { return d2(a) > d2(b); });
    barrier(cmd, vis_.Get(), kUa, kRead);
    for (Inst* in : order) barrier(cmd, in->shade.Get(), kUa, kRead);
    D3D12_VIEWPORT vp = {};
    vp.Width = float(frame_.w);
    vp.Height = float(frame_.h);
    vp.MaxDepth = 1.0f;
    cmd->RSSetViewports(1, &vp);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    cmd->SetGraphicsRootSignature(draw_root_.Get());
    cmd->SetGraphicsRootConstantBufferView(2, shadow_cb);
    cmd->SetGraphicsRootConstantBufferView(7, post_cb);
    cmd->SetGraphicsRootDescriptorTable(8, heap_->GetGPUDescriptorHandleForHeapStart());
    const float pass[4] = {float(side), 0, 0, 0};
    cmd->SetGraphicsRoot32BitConstants(1, 4, pass, 0);
    for (Inst* in : order) {
        cmd->SetGraphicsRootConstantBufferView(0, in->cb[frame_.index]->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(3, in->pos[in->cur]->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(4, in->pos[in->cur ^ 1]->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(5, vis_->GetGPUVirtualAddress());
        cmd->SetGraphicsRootShaderResourceView(6, in->shade->GetGPUVirtualAddress());
        const D3D12_RECT sc = {in->rect[0], in->rect[1], in->rect[0] + in->rect[2], in->rect[1] + in->rect[3]};
        cmd->RSSetScissorRects(1, &sc);
        cmd->OMSetRenderTargets(1, &scene, FALSE, &dsv);
        cmd->SetPipelineState(draw_.Get());
        cmd->DrawInstanced(4, 1, 0, 0);
        cmd->OMSetRenderTargets(1, &motion, FALSE, &dsv);
        cmd->SetPipelineState(draw_depth_.Get());
        cmd->DrawInstanced(4, 1, 0, 0);
    }
    barrier(cmd, vis_.Get(), kRead, kUa);
    for (Inst* in : order) barrier(cmd, in->shade.Get(), kRead, kUa);
}

void HairSystem::frame_done() {
    for (Inst& in : inst_) if (in.live) { in.prev_ok = true; if (in.substeps > 0) in.fresh = false; }
}

bool HairSystem::head_matrix(uint64_t id, float out[12]) const {
    for (const Inst& in : inst_)
        if (in.id == id && in.groom >= 0) {
            std::memcpy(out, in.bones, 48);
            for (int k = 0; k < 3; ++k) out[k * 4 + 3] += in.origin[k];
            return true;
        }
    return false;
}

bool HairSystem::read_back(ID3D12Resource* r, D3D12_RESOURCE_STATES state, UINT64 bytes, std::vector<float>& out) {
    ComPtr<ID3D12Resource> rb = make(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, false);
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    if (!rb || FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) ||
        FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd))) ||
        FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
        return false;
    barrier(cmd.Get(), r, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cmd->CopyBufferRegion(rb.Get(), 0, r, 0, bytes);
    barrier(cmd.Get(), r, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
    cmd->Close();
    ID3D12CommandList* l[] = {cmd.Get()};
    queue_->ExecuteCommandLists(1, l);
    queue_->Signal(fence.Get(), 1);
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    fence->SetEventOnCompletion(1, ev);
    WaitForSingleObject(ev, 10000);
    CloseHandle(ev);
    const float* p = nullptr;
    if (FAILED(rb->Map(0, nullptr, reinterpret_cast<void**>(const_cast<float**>(&p))))) return false;
    out.assign(p, p + bytes / 4);
    rb->Unmap(0, nullptr);
    return true;
}

bool HairSystem::read_strands(uint64_t id, std::vector<float>& pos, int& points, std::vector<float>& bones) {
    for (Inst& in : inst_) {
        if (in.id != id || in.groom < 0) continue;
        points = grooms_[size_t(in.groom)]->mesh.points;
        const size_t n = size_t(in.strands) * size_t(points);
        std::vector<float> p;
        if (!read_back(in.pos[in.cur].Get(), kRead, UINT64(n) * 16, p)) return false;
        pos.resize(n * 3);
        for (size_t i = 0; i < n; ++i)
            for (size_t c = 0; c < 3; ++c) pos[i * 3 + c] = p[i * 4 + c] + in.origin[c];
        for (size_t b = 0; b < bodies_.size(); ++b) if (bodies_[b].id == id) bones = body_bones_[b];
        return true;
    }
    return false;
}

bool HairSystem::read_guides(uint64_t id, std::vector<float>& pos, std::vector<float>& rest, int& points) {
    for (Inst& in : inst_) {
        if (in.id != id || in.groom < 0) continue;
        const hair::GroomMesh& m = grooms_[size_t(in.groom)]->mesh;
        std::vector<float> p;
        if (!read_back(in.guide.Get(), kUa, UINT64(m.guides) * m.points * 48, p)) return false;
        const size_t n = size_t(m.guides) * size_t(m.points);
        pos.resize(n * 3);
        rest.resize(n * 3);
        points = m.points;
        for (size_t i = 0; i < n; ++i) {
            const uint32_t ji = m.guide_info[(i / size_t(m.points)) * 2], wi = m.guide_info[(i / size_t(m.points)) * 2 + 1];
            float r[3] = {0, 0, 0};
            for (int k = 0; k < 4; ++k) {
                const float w = float((wi >> (8 * k)) & 255u) / 255.0f;
                float q[3];
                apply34(in.bones + size_t((ji >> (8 * k)) & 15u) * 12, &m.guide_rest[i * 4], q);
                for (int c = 0; c < 3; ++c) r[c] += w * q[c];
            }
            for (int c = 0; c < 3; ++c) {
                pos[i * 3 + size_t(c)] = p[i * 12 + size_t(c)] + in.origin[c];
                rest[i * 3 + size_t(c)] = r[c] + in.origin[c];
            }
        }
        return true;
    }
    return false;
}

}  // namespace engine

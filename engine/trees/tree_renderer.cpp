#include "engine/trees/tree_renderer.h"
#include "engine/render/scene_targets.h"
#include "engine/render/near_field.h"   // NearField::kSrvVis
#include "engine/render/shader_compile.h"
#include "engine/render/lighting_units.h"
#include "engine/render/shader_heaps.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {
namespace {

const char* kTreeShader = "engine/render/shaders/trees.hlsl";
const char* kCullShader = "engine/render/shaders/tree_cull.hlsl";

// Impostor atlas: kFrames x kFrames views of kFramePx each, per model.
const UINT kFrames = 8;
const UINT kFramePx = 80;
const UINT kAtlas = kFrames * kFramePx;   // 640
const UINT kAtlasMips = 5;                // 640 .. 40; a frame is 5 px at the last

// Visible-list capacity per draw. LOD 0 is the nearest 60 m by
// default and 150 at the slider's top, LOD 1 out to 170 m or past it; a single model in a monoculture is the worst case for either.
const UINT kCapLod0 = 4096;
const UINT kCapLod1 = 4096;
const UINT kCapImp = 98304;
const UINT kMaxInstances = TreeRenderer::kInstanceCap;   // 20 bits of index in a visible entry

// Matches cbuffer TreeFrame in trees.hlsl (368 bytes) and tree_cull.hlsl,
// which declares the first 352 and reads nothing after them.
struct TreeFrame {
    float view_proj[16];
    float cam_pos[3];   float time;
    float sun_dir[3];   float max_dist;
    float cam_right[3]; float lod0_dist;
    float cam_up[3];    float lod1_dist;
    float cam_fwd[3];   float far_plane;
    float frustum[6][4];
    UINT  instance_count;
    UINT  model_count;
    UINT  frames;
    UINT  quad_first;
    UINT  quad_base;
    float wind;
    float cut_height;
    float debug;
    float bake_dir[3];   float bake_r;
    float bake_right[3]; float bake_centre_y;
    float bake_up[3];    float shadow_pass;
    float wind_v[4];
    float wind_drift[2];
    UINT  od_size[2];   // the overdraw counter's width and height, 0 off; in a shadow pass the texel grid's place (TreeShadowInputs::grid)
    float depth_only;   // 1: the depth prepass's constants
    float leaf_mask_on; // 1: leaves from the baked masks (leaf_mask.hlsl)
    float needle_normals; // how far a needle's roundness tilts the normal (0 off)
    float photo_leaves;   // 1: the broadleaf species' photographed leaves
    float prev_wind_v[4];      // motion vectors: the wind, its drift and the clock LAST frame
    float prev_wind_drift[2];
    float prev_time;
    float tf_pad2;
};
static_assert(sizeof(TreeFrame) == 400, "TreeFrame must match the HLSL cbuffer");
const UINT kCbStride = 512;
// Per frame in flight: the camera's constants, then one per shadow cascade.
// The main pass, four sun cascades, up to twelve local-light faces, and the
// depth prepass (the camera's, flagged depth-only).
const UINT kSunCascades = 4;
const UINT kCbPerFrame = 1 + kSunCascades + TreeRenderer::kMaxLightFaces + 1;
const UINT kPrepassCb = kCbPerFrame - 1;

struct ModelInfoGpu {
    float radius, top, bound, slice;
    UINT  first0, count0, base0;
    UINT  first1, count1, base1;
    UINT  species, pad;
};
static_assert(sizeof(ModelInfoGpu) == 48, "ModelInfo must match the HLSL struct");

struct LookGpu {
    float bark[3]; float leaf_kind;
    float leaf[3]; float bark_layer;   // the bark scan's layer, -1 procedural
    float bark_tint[3]; float bark_inv_tile;
    float bark_depth; float bend;      // the bark scan's parallax depth, metres; the wind's give (tree_sway.h)
    float needle; float card;          // the needle spray's style: 0 a frond, 1 a pine tuft (leaf.hlsli); the photographed leaves' first mask layer, -1 none
};
static_assert(sizeof(LookGpu) == 64, "SpeciesLook must match trees.hlsl");

std::string hr_text(const char* what, HRESULT hr) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

bool make_buffer(ID3D12Device* dev, UINT64 bytes, D3D12_HEAP_TYPE heap,
                 D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
                 ComPtr<ID3D12Resource>& out, std::string& error, const char* what) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes ? bytes : 16;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = flags;
    const HRESULT hr = dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state,
                                                    nullptr, IID_PPV_ARGS(&out));
    if (FAILED(hr)) { error = hr_text(what, hr); return false; }
    return true;
}

void barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r, D3D12_RESOURCE_STATES a,
             D3D12_RESOURCE_STATES b, UINT sub = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER rb = {};
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    rb.Transition.pResource = r;
    rb.Transition.StateBefore = a;
    rb.Transition.StateAfter = b;
    rb.Transition.Subresource = sub;
    cmd->ResourceBarrier(1, &rb);
}

void uav_barrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* r) {
    D3D12_RESOURCE_BARRIER rb = {};
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    rb.UAV.pResource = r;
    cmd->ResourceBarrier(1, &rb);
}

// Hemi-octahedral direction for frame (i, j); identical to the shader's.
void hemi_oct_decode(float u, float v, float out[3]) {
    const float ex = u * 2.0f - 1.0f, ey = v * 2.0f - 1.0f;
    const float x = 0.5f * (ex + ey), z = 0.5f * (ex - ey);
    const float y = 1.0f - std::fabs(x) - std::fabs(z);
    const float l = std::sqrt(x * x + y * y + z * z);
    out[0] = x / l; out[1] = y / l; out[2] = z / l;
}

void frame_basis(const float d[3], float right[3], float up[3]) {
    float w[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(d[1]) > 0.999f) { w[1] = 0.0f; w[2] = 1.0f; }
    // right = normalize(cross(w, d))
    float r[3] = {w[1] * d[2] - w[2] * d[1], w[2] * d[0] - w[0] * d[2], w[0] * d[1] - w[1] * d[0]};
    const float l = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (int k = 0; k < 3; ++k) right[k] = r[k] / l;
    // up = cross(d, right)
    up[0] = d[1] * right[2] - d[2] * right[1];
    up[1] = d[2] * right[0] - d[0] * right[2];
    up[2] = d[0] * right[1] - d[1] * right[0];
}

// Planes of the frustum from a row-vector view_proj (clip = p * M), as
// (n, d) with dot(n, p) + d >= 0 inside. D3D depth runs 0..1, so the near
// plane is the third column alone.
void frustum_planes(const float m[16], float out[6][4]) {
    auto col = [&](int c, float v[4]) { for (int r = 0; r < 4; ++r) v[r] = m[r * 4 + c]; };
    float c0[4], c1[4], c2[4], c3[4];
    col(0, c0); col(1, c1); col(2, c2); col(3, c3);
    for (int k = 0; k < 4; ++k) {
        out[0][k] = c3[k] + c0[k];
        out[1][k] = c3[k] - c0[k];
        out[2][k] = c3[k] + c1[k];
        out[3][k] = c3[k] - c1[k];
        out[4][k] = c2[k];
        out[5][k] = c3[k] - c2[k];
    }
    for (int p = 0; p < 6; ++p) {
        const float l = std::sqrt(out[p][0] * out[p][0] + out[p][1] * out[p][1] + out[p][2] * out[p][2]);
        if (l > 0.0f) for (int k = 0; k < 4; ++k) out[p][k] /= l;
    }
}

}  // namespace

bool TreeRenderer::run_and_wait(ID3D12CommandQueue* queue, std::string& error) {
    HRESULT hr = init_cmd_->Close();
    if (FAILED(hr)) { error = hr_text("tree init Close", hr); return false; }
    ID3D12CommandList* lists[] = {init_cmd_.Get()};
    queue->ExecuteCommandLists(1, lists);
    ++init_fence_value_;
    queue->Signal(init_fence_.Get(), init_fence_value_);
    if (init_fence_->GetCompletedValue() < init_fence_value_) {
        HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        init_fence_->SetEventOnCompletion(init_fence_value_, ev);
        WaitForSingleObject(ev, INFINITE);
        CloseHandle(ev);
    }
    init_alloc_->Reset();
    init_cmd_->Reset(init_alloc_.Get(), nullptr);
    return true;
}

bool TreeRenderer::create_pipelines(std::string& error) {
    // --- draw root signature: 1 + 2 * 7 + 1 + 1 (the scans' sampler) = 17 DWORDs of the 64 ---
    {
        // The impostor atlases (t5, t6) at srv_slot_, and the baked leaf
        // masks (t7) at kLeafMaskSlot in the same heap.
        D3D12_DESCRIPTOR_RANGE range2[3] = {};
        D3D12_DESCRIPTOR_RANGE& range = range2[0];
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 2;
        range.BaseShaderRegister = 5;
        range2[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range2[1].NumDescriptors = 1;
        range2[1].BaseShaderRegister = 7;
        range2[1].OffsetInDescriptorsFromTableStart = kLeafMaskSlot - srv_slot_;
        // The photographed leaves' colour (t9).
        range2[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range2[2].NumDescriptors = 1;
        range2[2].BaseShaderRegister = 9;
        range2[2].OffsetInDescriptorsFromTableStart = leaf_colour_slot_ - srv_slot_;
        // The shadow table: the sun's map at heap [0], and since ADR-004 L3
        // the local lights' buffers and atlas at [24..28] (t20..t24).
        D3D12_DESCRIPTOR_RANGE srange[9] = {};
        // The near field's probe visibility volume (t30).
        srange[8].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[8].NumDescriptors = 1;
        srange[8].BaseShaderRegister = 30;
        srange[8].OffsetInDescriptorsFromTableStart = NearField::kSrvVis;
        srange[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[0].NumDescriptors = 1;
        srange[0].BaseShaderRegister = 8;
        srange[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[1].NumDescriptors = 5;
        srange[1].BaseShaderRegister = 20;
        srange[1].OffsetInDescriptorsFromTableStart = 24;
        // ADR-004 L6: the canopy map at [38] (t25).
        srange[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[2].NumDescriptors = 1;
        srange[2].BaseShaderRegister = 25;
        srange[2].OffsetInDescriptorsFromTableStart = 38;
        // [40..42] (t26..t28): DDGI's probes until hardware RT was removed
        // (rt-last); the range stays declared, nothing reads it.
        srange[3].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[3].NumDescriptors = 3;
        srange[3].BaseShaderRegister = 26;
        srange[3].OffsetInDescriptorsFromTableStart = 40;
        // ADR-004 L6: the screen-space bounce at [45] (t29).
        srange[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[4].NumDescriptors = 1;
        srange[4].BaseShaderRegister = 29;
        srange[4].OffsetInDescriptorsFromTableStart = 45;
        // ADR-004 L6: the heightfield GI at [48..52] (t38..t42).
        srange[5].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[5].NumDescriptors = 5;
        srange[5].BaseShaderRegister = 38;
        srange[5].OffsetInDescriptorsFromTableStart = 48;
        // The far terrain shadow at [65] (t43).
        srange[6].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[6].NumDescriptors = 1;
        srange[6].BaseShaderRegister = 43;
        srange[6].OffsetInDescriptorsFromTableStart = 65;
        // The CC0 scan arrays at [67..68] (t44..t45): bark.
        srange[7].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srange[7].NumDescriptors = 2;
        srange[7].BaseShaderRegister = 44;
        srange[7].OffsetInDescriptorsFromTableStart = 67;
        D3D12_ROOT_PARAMETER p[12] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[0].Constants.ShaderRegister = 1;
        p[0].Constants.Num32BitValues = 1;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].Descriptor.ShaderRegister = 0;
        for (int k = 0; k < 5; ++k) {
            p[2 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            p[2 + k].Descriptor.ShaderRegister = k;
        }
        p[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[7].DescriptorTable.NumDescriptorRanges = 3;
        p[7].DescriptorTable.pDescriptorRanges = range2;
        p[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[8].Descriptor.ShaderRegister = 2;
        p[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[9].DescriptorTable.NumDescriptorRanges = 9;
        p[9].DescriptorTable.pDescriptorRanges = srange;
        // u0: the overdraw counter (overdraw_begin); bound only while it runs.
        p[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        p[10].Descriptor.ShaderRegister = 0;
        for (int k = 0; k < 11; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_STATIC_SAMPLER_DESC ssa[2] = {};
        D3D12_STATIC_SAMPLER_DESC& ss = ssa[0];
        ss.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        ss.MaxLOD = D3D12_FLOAT32_MAX;
        ss.ShaderRegister = 0;
        ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC& cmp = ssa[1];
        cmp.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        cmp.AddressU = cmp.AddressV = cmp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        cmp.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
        cmp.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        cmp.MaxLOD = D3D12_FLOAT32_MAX;
        cmp.ShaderRegister = 1;
        cmp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        // s3: the lit pipelines' linear sampler (shadow.hlsli g_gi_linear), visible to the vertex
        // shaders too -- trees and grass read the probes per vertex.
        D3D12_STATIC_SAMPLER_DESC lin = {};
        lin.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        lin.AddressU = lin.AddressV = lin.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        lin.MaxLOD = D3D12_FLOAT32_MAX;
        lin.ShaderRegister = 3;
        lin.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        // s4: the shadow filter's blocker search reads raw depths (shadow.hlsli).
        D3D12_STATIC_SAMPLER_DESC pt = {};
        pt.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        pt.AddressU = pt.AddressV = pt.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        pt.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
        pt.MaxLOD = D3D12_FLOAT32_MAX;
        pt.ShaderRegister = 4;
        pt.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        // s5: the scans (bark) -- a table into the renderer's sampler heap,
        // as on the terrain, so the Graphics option's anisotropy is live
        // (set_scan_sampler). One more DWORD.
        D3D12_DESCRIPTOR_RANGE scan_range = {};
        scan_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        scan_range.NumDescriptors = 1;
        scan_range.BaseShaderRegister = 5;
        p[kScanSamplerParam].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[kScanSamplerParam].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        p[kScanSamplerParam].DescriptorTable.NumDescriptorRanges = 1;
        p[kScanSamplerParam].DescriptorTable.pDescriptorRanges = &scan_range;
        const D3D12_STATIC_SAMPLER_DESC samplers[4] = {ssa[0], ssa[1], lin, pt};
        rsd.NumParameters = 12;
        rsd.pParameters = p;
        rsd.NumStaticSamplers = 4;
        rsd.pStaticSamplers = samplers;
        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) {
            error = std::string("tree root signature: ") +
                    (err ? static_cast<const char*>(err->GetBufferPointer()) : "");
            return false;
        }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                          IID_PPV_ARGS(&draw_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (trees)", hr); return false; }

        // One root constant (where the draw's visible list starts), then the
        // draw. 24 bytes per draw.
        D3D12_INDIRECT_ARGUMENT_DESC a[2] = {};
        a[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
        a[0].Constant.RootParameterIndex = 0;
        a[0].Constant.DestOffsetIn32BitValues = 0;
        a[0].Constant.Num32BitValuesToSet = 1;
        a[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        D3D12_COMMAND_SIGNATURE_DESC csd = {};
        csd.ByteStride = 24;
        csd.NumArgumentDescs = 2;
        csd.pArgumentDescs = a;
        hr = device_->CreateCommandSignature(&csd, draw_root_.Get(), IID_PPV_ARGS(&cmd_sig_));
        if (FAILED(hr)) { error = hr_text("CreateCommandSignature (trees)", hr); return false; }
    }
    // --- cull root signature: 2 * 8 = 16 DWORDs ---
    {
        D3D12_ROOT_PARAMETER p[8] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[1].Descriptor.ShaderRegister = 1;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[2].Descriptor.ShaderRegister = 3;
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[3].Descriptor.ShaderRegister = 7;
        for (int k = 0; k < 4; ++k) {
            p[4 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            p[4 + k].Descriptor.ShaderRegister = k;
        }
        for (int k = 0; k < 8; ++k) p[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 8;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) { error = "tree cull root signature"; return false; }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                          IID_PPV_ARGS(&cull_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (tree cull)", hr); return false; }
    }

    // --- compute ---
    const char* cs_entry[3] = {"cs_clear", "cs_cull", "cs_args"};
    ComPtr<ID3D12PipelineState>* cs_out[3] = {&clear_pso_, &cull_pso_, &args_pso_};
    for (int k = 0; k < 3; ++k) {
        ComPtr<ID3DBlob> cs;
        if (!compile_shader(kCullShader, cs_entry[k], "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = cull_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        const HRESULT hr = device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(cs_out[k]->GetAddressOf()));
        if (FAILED(hr)) { error = hr_text("CreateComputePipelineState (trees)", hr); return false; }
    }

    // --- graphics ---
    // Scene pipelines draw into the renderer's two HDR targets
    // (scene_out.hlsli); the bake draws into its own 8-bit atlas pair.
    auto make_pso = [&](const char* vs_e, const char* ps_e, UINT rts,
                        ComPtr<ID3D12PipelineState>& out, bool shadow = false,
                        DXGI_FORMAT fmt = DXGI_FORMAT_R16G16B16A16_FLOAT,
                        D3D12_COMPARISON_FUNC zfunc = D3D12_COMPARISON_FUNC_LESS, bool zwrite = true,
                        bool colour = true) -> bool {
        ComPtr<ID3DBlob> vs, ps;
        if (!compile_shader(kTreeShader, vs_e, "vs_5_1", vs, error)) return false;
        if (!compile_shader(kTreeShader, ps_e, "ps_5_1", ps, error)) return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = draw_root_.Get();
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        // Leaf cards are seen from both sides; bark tubes' back faces are
        // behind their front faces and lose the depth test.
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
            pd.BlendState.RenderTarget[i].RenderTargetWriteMask = colour ? D3D12_COLOR_WRITE_ENABLE_ALL : 0;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = zwrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        pd.DepthStencilState.DepthFunc = zfunc;
        pd.SampleMask = UINT_MAX;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        // Three means the scene's targets, which since the motion vectors
        // are four (scene_targets.h); anything else is the impostor bake's
        // own or a shadow pass's none.
        if (rts == 3) {
            scene_targets::declare(pd, colour);
        } else {
            pd.NumRenderTargets = rts;
            for (UINT i = 0; i < rts; ++i) pd.RTVFormats[i] = fmt;
        }
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        if (shadow) {
            pd.RasterizerState.SlopeScaledDepthBias = 2.0f;
            pd.RasterizerState.DepthBiasClamp = 0.002f;
        }
        const HRESULT hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&out));
        if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (trees)", hr); return false; }
        return true;
    };
    // The scene's three targets (direct, ambient, the puddle mask).
    if (!make_pso("vs_mesh", "ps_mesh", 3, mesh_pso_)) return false;
    if (!make_pso("vs_impostor", "ps_impostor", 3, imp_pso_)) return false;
    if (!make_pso("vs_bake", "ps_bake", 2, bake_pso_, false, DXGI_FORMAT_R8G8B8A8_UNORM)) return false;
    if (!make_pso("vs_mesh_shadow", "ps_mesh_shadow", 0, mesh_shadow_pso_, true)) return false;
    if (!make_pso("vs_impostor_shadow", "ps_impostor_shadow", 0, imp_shadow_pso_, true)) return false;
    // The overdraw instrument's variants: the same shaders, counting.
    if (!make_pso("vs_mesh", "ps_mesh_od", 3, mesh_od_pso_)) return false;
    if (!make_pso("vs_impostor", "ps_impostor_od", 3, imp_od_pso_)) return false;
    // The depth prepass (coverage only; the scene's three targets stay bound,
    // written by nothing) and the colour pass over it: EQUAL, no depth write.
    if (!make_pso("vs_mesh", "ps_mesh_depth", 3, mesh_depth_pso_, false, DXGI_FORMAT_R16G16B16A16_FLOAT,
                  D3D12_COMPARISON_FUNC_LESS, true, false)) return false;
    if (!make_pso("vs_mesh", "ps_mesh_eq", 3, mesh_eq_pso_, false, DXGI_FORMAT_R16G16B16A16_FLOAT,
                  D3D12_COMPARISON_FUNC_EQUAL, false, true)) return false;
    return true;
}

bool TreeRenderer::init(ID3D12Device* device, ID3D12CommandQueue* queue,
                        const std::vector<TreeLook>& looks, ID3D12DescriptorHeap* heap, UINT slot,
                        UINT leaf_colour_slot, std::string& error) {
    device_ = device;
    looks_ = looks;
    srv_heap_ = heap;
    srv_slot_ = slot;
    leaf_colour_slot_ = leaf_colour_slot;
    if (looks_.empty()) { ready_ = false; return true; }

    HRESULT hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&init_alloc_));
    if (FAILED(hr)) { error = hr_text("tree allocator", hr); return false; }
    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, init_alloc_.Get(), nullptr,
                                    IID_PPV_ARGS(&init_cmd_));
    if (FAILED(hr)) { error = hr_text("tree command list", hr); return false; }
    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&init_fence_));
    if (FAILED(hr)) { error = hr_text("tree fence", hr); return false; }

    if (!create_pipelines(error)) return false;

    // --- models into one vertex and one index buffer ---
    double tg0 = startup_now_ms();
    std::vector<TreeVertex> verts;
    std::vector<uint32_t> idx;
    std::vector<ModelInfoGpu> infos;
    const uint32_t ns = static_cast<uint32_t>(looks_.size());
    for (uint32_t s = 0; s < ns; ++s) {
        for (uint32_t v = 0; v < kTreeVariants; ++v) {
            models_.push_back(build_tree_model(looks_[s], s, v));
            const TreeModel& m = models_.back();
            ModelInfoGpu mi = {};
            mi.radius = m.radius;
            mi.top = m.top;
            mi.bound = (std::max)(m.radius, 0.5f * m.top) * 1.08f;
            mi.slice = float(models_.size() - 1);
            mi.species = s;
            UINT* f[2] = {&mi.first0, &mi.first1};
            UINT* c[2] = {&mi.count0, &mi.count1};
            UINT* b[2] = {&mi.base0, &mi.base1};
            // Indices are made ABSOLUTE here and every draw passes base vertex
            // 0. On this driver SV_VertexID does not include BaseVertexLocation,
            // so with per-model bases every model read model 0's vertices
            // through its own indices: LOD 0 trunks happened to line up (all
            // species build a 10-sided trunk first) and hid it, LOD 1 trunks
            // twisted, caps joined to tubes drew lines to the middle of the
            // screen, and every impostor was baked from an oak. mesh.hlsl's
            // terrain never met it because its indices were absolute already.
            for (int l = 0; l < 2; ++l) {
                *f[l] = static_cast<UINT>(idx.size());
                *c[l] = static_cast<UINT>(m.lod[l].idx.size());
                *b[l] = 0;
                const uint32_t vb = static_cast<uint32_t>(verts.size());
                verts.insert(verts.end(), m.lod[l].v.begin(), m.lod[l].v.end());
                for (size_t q = 0; q < m.lod[l].idx.size(); ++q) idx.push_back(vb + m.lod[l].idx[q]);
            }
            infos.push_back(mi);
        }
    }
    // The impostor quad: four placeholder vertices on a multiple of four, so
    // SV_VertexID & 3 is the corner whatever the driver does with bases.
    while (verts.size() % 4) verts.push_back(TreeVertex());
    quad_base_ = static_cast<UINT>(verts.size());
    for (int k = 0; k < 4; ++k) verts.push_back(TreeVertex());
    quad_first_ = static_cast<UINT>(idx.size());
    const uint32_t q[6] = {0, 1, 2, 0, 2, 3};
    for (int k = 0; k < 6; ++k) idx.push_back(quad_base_ + q[k]);
    total_vertices_ = verts.size();
    total_indices_ = idx.size();
    {
        // The vertex shader drops caps and cards by collapsing every vertex
        // of them to one point. A triangle mixing kinds would be stretched
        // to that point instead: a long line to the middle of the screen.
        size_t mixed = 0, bad_index = 0;
        for (size_t mi = 0; mi < models_.size(); ++mi) {
            for (int l = 0; l < 2; ++l) {
                const TreeMesh& tm = models_[mi].lod[l];
                for (size_t t = 0; t + 2 < tm.idx.size(); t += 3) {
                    const uint32_t a = tm.idx[t], b2 = tm.idx[t + 1], c = tm.idx[t + 2];
                    if (a >= tm.v.size() || b2 >= tm.v.size() || c >= tm.v.size()) { ++bad_index; continue; }
                    if (tm.v[a].kind != tm.v[b2].kind || tm.v[a].kind != tm.v[c].kind) ++mixed;
                }
            }
        }
        char line[160];
        std::snprintf(line, sizeof line, "trees: %zu triangles mixing vertex kinds, %zu out-of-range indices",
                      mixed, bad_index);
        startup_log().push_back(std::make_pair(std::string(line), 0.0));
    }
    {
        char line[160];
        std::snprintf(line, sizeof line, "trees: %zu models, %zu vertices, %zu indices, generated in",
                      models_.size(), total_vertices_, total_indices_);
        startup_log().push_back(std::make_pair(std::string(line), startup_now_ms() - tg0));
    }

    if (!read_leaf_pack(error)) return false;
    std::vector<LookGpu> lk(ns);
    for (uint32_t s = 0; s < ns; ++s) {
        for (int k = 0; k < 3; ++k) { lk[s].bark[k] = looks_[s].bark[k]; lk[s].leaf[k] = looks_[s].leaf[k]; }
        // Narrow leaves for the weeping form; the shader reads this, the
        // generator chose the form.
        lk[s].leaf_kind = looks_[s].form == TreeForm::Weeping ? 1.0f : 0.0f;
        // A pine's needles are tufts; every other needled form's are fronds.
        lk[s].needle = looks_[s].form == TreeForm::Pine ? 1.0f : 0.0f;
        // The photographed leaves, where the species names a card and the
        // pack is here. A name the pack has not got is a typo, not a choice.
        lk[s].card = -1.0f;
        if (!looks_[s].leaf_card.empty() && !leaf_kinds_.empty()) {
            const auto it = std::find(leaf_kinds_.begin(), leaf_kinds_.end(), looks_[s].leaf_card);
            if (it == leaf_kinds_.end()) {
                error = "tree species " + std::to_string(s) + " wants the leaf card " + looks_[s].leaf_card +
                        ", which tree_leaves.bin has not got (run tools/textures/build_tree_leaves.py)";
                return false;
            }
            lk[s].card = float(kLeafCategories * kLeafVariants + UINT(it - leaf_kinds_.begin()) * leaf_pack_variants_);
        }
        lk[s].bark_layer = looks_[s].bark_layer;
        lk[s].bark_inv_tile = looks_[s].bark_inv_tile;
        lk[s].bark_depth = looks_[s].bark_depth;
        lk[s].bend = looks_[s].bend;
        for (int k = 0; k < 3; ++k) lk[s].bark_tint[k] = looks_[s].bark_tint[k];
    }

    // Draw slots: every model's LOD 0, then every model's LOD 1, then the
    // impostor draw. Level-major, so one ExecuteIndirect draws the near level
    // whole before the far one starts: nearer first is what early depth
    // rejection wants, and per-model interleaving (the old order) drew a far
    // LOD 1 before the near LOD 0 in front of it.
    const UINT nm = static_cast<UINT>(models_.size());
    draw_count_ = nm * 2 + 1;
    std::vector<UINT> slots(size_t(draw_count_) * 2);
    UINT off = 0;
    for (UINT d = 0; d < draw_count_; ++d) {
        const UINT cap = d == nm * 2 ? kCapImp : (d < nm ? kCapLod0 : kCapLod1);
        slots[d * 2] = off;
        slots[d * 2 + 1] = cap;
        off += cap;
    }
    visible_total_ = off;

    // --- buffers ---
    const D3D12_RESOURCE_FLAGS uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    auto upload_static = [&](const void* data, size_t bytes, ComPtr<ID3D12Resource>& dst,
                             const char* what) -> bool {
        if (!make_buffer(device_, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_COPY_DEST, dst, error, what)) return false;
        ComPtr<ID3D12Resource> st;
        if (!make_buffer(device_, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_GENERIC_READ, st, error, what)) return false;
        void* p = nullptr;
        st->Map(0, nullptr, &p);
        std::memcpy(p, data, bytes);
        st->Unmap(0, nullptr);
        init_cmd_->CopyBufferRegion(dst.Get(), 0, st.Get(), 0, bytes);
        barrier(init_cmd_.Get(), dst.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        staging_.push_back(st);
        return true;
    };
    if (!upload_static(verts.data(), verts.size() * sizeof(TreeVertex), vb_, "tree vertices")) return false;
    if (!upload_static(idx.data(), idx.size() * 4, ib_, "tree indices")) return false;
    if (!upload_static(infos.data(), infos.size() * sizeof(ModelInfoGpu), model_buf_, "tree models")) return false;
    if (!upload_static(lk.data(), lk.size() * sizeof(LookGpu), look_buf_, "tree looks")) return false;
    if (!upload_static(slots.data(), slots.size() * 4, slot_buf_, "tree slots")) return false;
    // The index buffer is read by the input assembler, not a shader.
    barrier(init_cmd_.Get(), ib_.Get(),
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_INDEX_BUFFER);

    // Root UAVs: ALLOW_UNORDERED_ACCESS, or the GPU hangs (CLAUDE.md).
    if (!make_buffer(device_, UINT64(visible_total_) * 4, D3D12_HEAP_TYPE_DEFAULT, uav,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, visible_, error, "tree visible")) return false;
    if (!make_buffer(device_, UINT64(draw_count_) * 4, D3D12_HEAP_TYPE_DEFAULT, uav,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, counters_, error, "tree counters")) return false;
    if (!make_buffer(device_, UINT64(draw_count_) * 24, D3D12_HEAP_TYPE_DEFAULT, uav,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, args_, error, "tree args")) return false;
    if (!make_buffer(device_, 256, D3D12_HEAP_TYPE_DEFAULT, uav,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, stats_, error, "tree stats")) return false;
    for (int f = 0; f < 2; ++f) {
        if (!make_buffer(device_, UINT64(kMaxInstances) * sizeof(TreeGpuInstance), D3D12_HEAP_TYPE_UPLOAD,
                         D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, inst_up_[f],
                         error, "tree instances")) return false;
        inst_up_[f]->Map(0, nullptr, &inst_cpu_[f]);
        if (!make_buffer(device_, UINT64(kLocalInstances) * sizeof(TreeGpuInstance), D3D12_HEAP_TYPE_UPLOAD,
                         D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, local_up_[f],
                         error, "tree light instances")) return false;
        local_up_[f]->Map(0, nullptr, &local_cpu_[f]);
        if (!make_buffer(device_, kCbStride * kCbPerFrame, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_GENERIC_READ, frame_cb_[f], error, "tree frame cb")) return false;
        frame_cb_[f]->Map(0, nullptr, &frame_cb_cpu_[f]);
    }

    // --- the impostor atlas ---
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = kAtlas;
        td.Height = kAtlas;
        td.DepthOrArraySize = static_cast<UINT16>(nm);
        td.MipLevels = kAtlasMips;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv = {};
        cv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ComPtr<ID3D12Resource>* t[2] = {&atlas_albedo_, &atlas_normal_};
        for (int k = 0; k < 2; ++k) {
            hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                                                  D3D12_RESOURCE_STATE_RENDER_TARGET, &cv,
                                                  IID_PPV_ARGS(t[k]->GetAddressOf()));
            if (FAILED(hr)) { error = hr_text("tree atlas", hr); return false; }
        }
        atlas_bytes_ = size_t(kAtlas) * kAtlas * 4 * nm * 2 * 4 / 3;

        const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(srv_slot_) * inc;
        for (int k = 0; k < 2; ++k) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Texture2DArray.MipLevels = kAtlasMips;
            sd.Texture2DArray.ArraySize = nm;
            device_->CreateShaderResourceView(t[k]->Get(), &sd, h);
            h.ptr += inc;
        }
    }

    tg0 = startup_now_ms();
    if (!run_and_wait(queue, error)) return false;
    startup_log().push_back(std::make_pair(std::string("trees: upload"), startup_now_ms() - tg0));
    tg0 = startup_now_ms();
    if (!bake(queue, error)) return false;
    startup_log().push_back(std::make_pair(std::string("trees: impostor bake + mips"), startup_now_ms() - tg0));
    tg0 = startup_now_ms();
    if (!bake_leaf_mask(queue, error)) return false;
    startup_log().push_back(std::make_pair(std::string("trees: leaf masks baked"), startup_now_ms() - tg0));
    staging_.clear();
    ready_ = true;
    return true;
}

// THE LEAF MASKS (leaf_mask.hlsl): the procedural leaf patterns into a
// Texture2DArray, every mip baked from the pattern itself. The UAVs live in
// a small heap of their own for the bake; the draws read one SRV at
// kLeafMaskSlot in the renderer's heap.
//
// After the baked layers come the photographed leaves' (read_leaf_pack),
// copied in from the pack; the shaders pick a layer and read the same way.
bool TreeRenderer::read_leaf_pack(std::string& error) {
    leaf_pack_.clear();
    leaf_kinds_.clear();
    leaf_pack_variants_ = 0;
    FILE* f = std::fopen("assets/textures/packed/tree_leaves.bin", "rb");
    if (!f) {
        startup_log().push_back(std::make_pair(
            std::string("trees: no photographed leaves (run python -I tools/textures/build_tree_leaves.py)"), 0.0));
        return true;
    }
    char magic[4] = {};
    UINT h[4] = {};
    bool ok = std::fread(magic, 1, 4, f) == 4 && std::memcmp(magic, "TLF1", 4) == 0 && std::fread(h, 4, 4, f) == 4 &&
              h[0] == kLeafMaskSize && h[1] == kLeafMaskMips && h[2] >= 1 && h[2] <= 64 && h[3] >= 1 && h[3] <= 16;
    for (UINT k = 0; ok && k < h[2]; ++k) {
        char name[17] = {};
        ok = std::fread(name, 1, 16, f) == 16;
        leaf_kinds_.push_back(name);
    }
    if (ok) {
        size_t each = 0;
        for (UINT m = 0; m < kLeafMaskMips; ++m) each += size_t(kLeafMaskSize >> m) * (kLeafMaskSize >> m) * 4;
        leaf_pack_variants_ = h[3];
        leaf_pack_.resize(each * h[2] * h[3] * 2);
        ok = std::fread(leaf_pack_.data(), 1, leaf_pack_.size(), f) == leaf_pack_.size();
    }
    std::fclose(f);
    if (!ok) error = "assets/textures/packed/tree_leaves.bin is damaged or of another version (run python -I tools/textures/build_tree_leaves.py --rebake)";
    return ok;
}

bool TreeRenderer::bake_leaf_mask(ID3D12CommandQueue* queue, std::string& error) {
    const UINT layers = kLeafCategories * kLeafVariants;
    const UINT photo = static_cast<UINT>(leaf_kinds_.size()) * leaf_pack_variants_;
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = kLeafMaskSize;
    rd.Height = kLeafMaskSize;
    rd.DepthOrArraySize = UINT16(layers + photo);
    rd.MipLevels = UINT16(kLeafMaskMips);
    rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                  IID_PPV_ARGS(&leaf_mask_));
    if (FAILED(hr)) { error = hr_text("leaf mask texture", hr); return false; }
    leaf_mask_->SetName(L"tree leaf masks");

    // The bake's own pipeline: four root constants and one UAV table.
    if (!leaf_bake_root_) {
        D3D12_DESCRIPTOR_RANGE ur = {};
        ur.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ur.NumDescriptors = 1;
        D3D12_ROOT_PARAMETER p[2] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[0].Constants.Num32BitValues = 4;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable.NumDescriptorRanges = 1;
        p[1].DescriptorTable.pDescriptorRanges = &ur;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 2;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) { error = "leaf mask root signature"; return false; }
        hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                          IID_PPV_ARGS(&leaf_bake_root_));
        if (FAILED(hr)) { error = hr_text("CreateRootSignature (leaf mask)", hr); return false; }
        ComPtr<ID3DBlob> cs;
        if (!compile_shader("engine/render/shaders/leaf_mask.hlsl", "cs_bake", "cs_5_1", cs, error)) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = leaf_bake_root_.Get();
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        hr = device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(&leaf_bake_pso_));
        if (FAILED(hr)) { error = hr_text("CreateComputePipelineState (leaf mask)", hr); return false; }
    }
    ComPtr<ID3D12DescriptorHeap> uheap;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = kLeafMaskMips;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&uheap));
    if (FAILED(hr)) { error = hr_text("leaf mask heap", hr); return false; }
    const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (UINT m = 0; m < kLeafMaskMips; ++m) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        ud.Texture2DArray.MipSlice = m;
        ud.Texture2DArray.ArraySize = layers;
        D3D12_CPU_DESCRIPTOR_HANDLE h = uheap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(m) * inc;
        device_->CreateUnorderedAccessView(leaf_mask_.Get(), nullptr, &ud, h);
    }
    ID3D12DescriptorHeap* heaps[] = {uheap.Get()};
    init_cmd_->SetDescriptorHeaps(1, heaps);
    init_cmd_->SetComputeRootSignature(leaf_bake_root_.Get());
    init_cmd_->SetPipelineState(leaf_bake_pso_.Get());
    for (UINT m = 0; m < kLeafMaskMips; ++m) {
        const UINT size = (std::max)(1u, kLeafMaskSize >> m);
        // Every mip from the pattern itself, over its texel's footprint:
        // two samples a side at the top, eight from the third mip down.
        const UINT samples = (std::min)(8u, 2u << m);
        const UINT c[4] = {size, samples, kLeafVariants, 0};
        init_cmd_->SetComputeRoot32BitConstants(0, 4, c, 0);
        D3D12_GPU_DESCRIPTOR_HANDLE g = uheap->GetGPUDescriptorHandleForHeapStart();
        g.ptr += UINT64(m) * inc;
        init_cmd_->SetComputeRootDescriptorTable(1, g);
        init_cmd_->Dispatch((size + 7) / 8, (size + 7) / 8, layers);
    }
    // The photographed leaves: coverage into the mask's last layers, colour
    // into an array of its own (a single white-ratio texel without the pack,
    // so the descriptor is always there).
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const UINT cw = photo ? kLeafMaskSize : 1u, cm = photo ? kLeafMaskMips : 1u, cl = photo ? photo : 1u;
    rd.Width = cw;
    rd.Height = cw;
    rd.DepthOrArraySize = UINT16(cl);
    rd.MipLevels = UINT16(cm);
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;
    hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                          IID_PPV_ARGS(&leaf_colour_));
    if (FAILED(hr)) { error = hr_text("leaf colour texture", hr); return false; }
    leaf_colour_->SetName(L"tree leaf colour");
    if (!photo) leaf_pack_.assign(4, 128);
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(size_t(cl) * cm);
    UINT64 total = 0;
    device_->GetCopyableFootprints(&rd, 0, cl * cm, 0, fp.data(), nullptr, nullptr, &total);
    ComPtr<ID3D12Resource> up[2];
    barrier(init_cmd_.Get(), leaf_mask_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
    size_t src = 0;
    for (int t = photo ? 0 : 1; t < 2; ++t) {
        if (!make_buffer(device_, total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_GENERIC_READ, up[t], error, "leaf cards")) return false;
        unsigned char* p = nullptr;
        up[t]->Map(0, nullptr, reinterpret_cast<void**>(&p));
        for (UINT l = 0; l < cl; ++l)
            for (UINT m = 0; m < cm; ++m) {
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& q = fp[size_t(l) * cm + m];
                const size_t row = size_t((std::max)(1u, cw >> m)) * 4;
                for (UINT y = 0; y < (std::max)(1u, cw >> m); ++y, src += row)
                    std::memcpy(p + q.Offset + size_t(y) * q.Footprint.RowPitch, &leaf_pack_[src], row);
                D3D12_TEXTURE_COPY_LOCATION d = {}, s = {};
                d.pResource = t == 0 ? leaf_mask_.Get() : leaf_colour_.Get();
                d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                d.SubresourceIndex = m + (t == 0 ? layers + l : l) * cm;
                s.pResource = up[t].Get();
                s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                s.PlacedFootprint = q;
                init_cmd_->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
            }
        up[t]->Unmap(0, nullptr);
    }
    barrier(init_cmd_.Get(), leaf_mask_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read);
    barrier(init_cmd_.Get(), leaf_colour_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read);
    if (!run_and_wait(queue, error)) return false;
    std::vector<unsigned char>().swap(leaf_pack_);
    // Its SRV in the renderer's heap, where every tree table reads t7.
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2DArray.MipLevels = kLeafMaskMips;
    sd.Texture2DArray.ArraySize = layers + photo;
    const D3D12_CPU_DESCRIPTOR_HANDLE h0 = srv_heap_->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE h = h0;
    h.ptr += SIZE_T(kLeafMaskSlot) * inc;
    device_->CreateShaderResourceView(leaf_mask_.Get(), &sd, h);
    sd.Texture2DArray.MipLevels = cm;
    sd.Texture2DArray.ArraySize = cl;
    h = h0;
    h.ptr += SIZE_T(leaf_colour_slot_) * inc;
    device_->CreateShaderResourceView(leaf_colour_.Get(), &sd, h);
    return true;
}

bool TreeRenderer::bake(ID3D12CommandQueue* queue, std::string& error) {
    LARGE_INTEGER f0, t0, t1;
    QueryPerformanceFrequency(&f0);
    QueryPerformanceCounter(&t0);
    const UINT nm = static_cast<UINT>(models_.size());

    // RTVs for mip 0 of every slice, and one depth buffer the bake reuses.
    ComPtr<ID3D12DescriptorHeap> rtv_heap, dsv_heap;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = nm * 2;
    HRESULT hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv_heap));
    if (FAILED(hr)) { error = hr_text("bake rtv heap", hr); return false; }
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    hd.NumDescriptors = 1;
    hr = device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsv_heap));
    if (FAILED(hr)) { error = hr_text("bake dsv heap", hr); return false; }
    const UINT rinc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (UINT m = 0; m < nm; ++m) {
        for (int k = 0; k < 2; ++k) {
            D3D12_RENDER_TARGET_VIEW_DESC rv = {};
            rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
            rv.Texture2DArray.FirstArraySlice = m;
            rv.Texture2DArray.ArraySize = 1;
            D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap->GetCPUDescriptorHandleForHeapStart();
            h.ptr += SIZE_T(m * 2 + k) * rinc;
            device_->CreateRenderTargetView(k == 0 ? atlas_albedo_.Get() : atlas_normal_.Get(), &rv, h);
        }
    }
    ComPtr<ID3D12Resource> depth;
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = kAtlas; rd.Height = kAtlas; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_D32_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE cv = {};
        cv.Format = DXGI_FORMAT_D32_FLOAT;
        cv.DepthStencil.Depth = 1.0f;
        hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                              D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&depth));
        if (FAILED(hr)) { error = hr_text("bake depth", hr); return false; }
        device_->CreateDepthStencilView(depth.Get(), nullptr, dsv_heap->GetCPUDescriptorHandleForHeapStart());
    }

    // One constant block per (model, frame).
    const UINT draws = nm * kFrames * kFrames;
    ComPtr<ID3D12Resource> cbs;
    if (!make_buffer(device_, UINT64(draws) * kCbStride, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                     D3D12_RESOURCE_STATE_GENERIC_READ, cbs, error, "bake cbs")) return false;
    unsigned char* cbp = nullptr;
    cbs->Map(0, nullptr, reinterpret_cast<void**>(&cbp));

    ID3D12GraphicsCommandList* cmd = init_cmd_.Get();
    cmd->SetGraphicsRootSignature(draw_root_.Get());
    cmd->SetGraphicsRootDescriptorTable(kScanSamplerParam, scan_sampler_);
    cmd->SetPipelineState(bake_pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv.SizeInBytes = static_cast<UINT>(total_indices_ * 4);
    ibv.Format = DXGI_FORMAT_R32_UINT;
    cmd->IASetIndexBuffer(&ibv);
    cmd->SetGraphicsRoot32BitConstant(0, 0, 0);
    cmd->SetGraphicsRootShaderResourceView(2, vb_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(3, vb_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(4, vb_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(5, model_buf_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(6, look_buf_->GetGPUVirtualAddress());
    bind_shader_heaps(cmd);
    {
        const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_GPU_DESCRIPTOR_HANDLE g = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        cmd->SetGraphicsRootDescriptorTable(9, g);
        g.ptr += UINT64(srv_slot_) * inc;
        cmd->SetGraphicsRootDescriptorTable(7, g);
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_RECT sc = {0, 0, LONG(kAtlas), LONG(kAtlas)};
    cmd->RSSetScissorRects(1, &sc);

    UINT di = 0;
    for (UINT m = 0; m < nm; ++m) {
        D3D12_CPU_DESCRIPTOR_HANDLE rt[2];
        for (int k = 0; k < 2; ++k) {
            rt[k] = rtv_heap->GetCPUDescriptorHandleForHeapStart();
            rt[k].ptr += SIZE_T(m * 2 + k) * rinc;
        }
        cmd->OMSetRenderTargets(2, rt, FALSE, &dsv);
        const float zero[4] = {0, 0, 0, 0};
        cmd->ClearRenderTargetView(rt[0], zero, 0, nullptr);
        cmd->ClearRenderTargetView(rt[1], zero, 0, nullptr);
        cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        const TreeModel& tm = models_[m];
        const float bound = (std::max)(tm.radius, 0.5f * tm.top) * 1.08f;
        for (UINT j = 0; j < kFrames; ++j) {
            for (UINT i = 0; i < kFrames; ++i, ++di) {
                TreeFrame tf = {};
                tf.instance_count = m;   // vs_bake reads the model from here
                float d[3], r[3], u[3];
                hemi_oct_decode((i + 0.5f) / kFrames, (j + 0.5f) / kFrames, d);
                frame_basis(d, r, u);
                for (int k = 0; k < 3; ++k) { tf.bake_dir[k] = d[k]; tf.bake_right[k] = r[k]; tf.bake_up[k] = u[k]; }
                tf.bake_r = bound;
                tf.bake_centre_y = 0.5f * tm.top;
                std::memcpy(cbp + size_t(di) * kCbStride, &tf, sizeof tf);
                D3D12_VIEWPORT vp = {};
                vp.TopLeftX = float(i * kFramePx);
                vp.TopLeftY = float(j * kFramePx);
                vp.Width = float(kFramePx);
                vp.Height = float(kFramePx);
                vp.MaxDepth = 1.0f;
                cmd->RSSetViewports(1, &vp);
                cmd->SetGraphicsRootConstantBufferView(1, cbs->GetGPUVirtualAddress() + UINT64(di) * kCbStride);
                cmd->SetGraphicsRootConstantBufferView(8, cbs->GetGPUVirtualAddress());
                // LOD 0 of this model.
                // LOD 0 of this model; indices are absolute (see init).
                size_t f = 0;
                for (UINT q = 0; q < m; ++q) f += models_[q].lod[0].idx.size() + models_[q].lod[1].idx.size();
                cmd->DrawIndexedInstanced(UINT(tm.lod[0].idx.size()), 1, UINT(f), 0, 0);
            }
        }
    }
    // The bake's mip 0 to a readback buffer.
    D3D12_RESOURCE_DESC ad = atlas_albedo_->GetDesc();
    const UINT subs = kAtlasMips * nm;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(subs);
    std::vector<UINT> rows(subs);
    std::vector<UINT64> rowbytes(subs);
    UINT64 total = 0;
    device_->GetCopyableFootprints(&ad, 0, subs, 0, fp.data(), rows.data(), rowbytes.data(), &total);
    ComPtr<ID3D12Resource> rb[2], up[2];
    ID3D12Resource* atl[2] = {atlas_albedo_.Get(), atlas_normal_.Get()};
    for (int k = 0; k < 2; ++k) {
        if (!make_buffer(device_, total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_COPY_DEST, rb[k], error, "atlas readback")) return false;
        barrier(cmd, atl[k], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        for (UINT m = 0; m < nm; ++m) {
            const UINT sub = m * kAtlasMips;   // mip 0 of slice m
            D3D12_TEXTURE_COPY_LOCATION src = {}, dst = {};
            src.pResource = atl[k];
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex = sub;
            dst.pResource = rb[k].Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint = fp[sub];
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        barrier(cmd, atl[k], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    if (!run_and_wait(queue, error)) return false;
    cbs->Unmap(0, nullptr);

    // The mip chain, on the CPU: a 2x2 average of premultiplied values. A
    // frame's edges are multiples of 2^4 texels, so no average ever reaches
    // across into the next frame's view.
    //
    // Built in ordinary memory and copied to the upload heap in one go. The
    // first version averaged each level by READING the level above back out
    // of the upload buffer, which is write-combined memory: uncached, and
    // the whole bake took 20 s instead of a fraction of one.
    std::vector<unsigned char> work(static_cast<size_t>(total));
    for (int k = 0; k < 2; ++k) {
        if (!make_buffer(device_, total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_GENERIC_READ, up[k], error, "atlas upload")) return false;
        unsigned char* src = nullptr;
        unsigned char* upload = nullptr;
        unsigned char* dst = work.data();
        rb[k]->Map(0, nullptr, reinterpret_cast<void**>(&src));
        up[k]->Map(0, nullptr, reinterpret_cast<void**>(&upload));
        for (UINT m = 0; m < nm; ++m) {
            const UINT s0 = m * kAtlasMips;
            for (UINT y = 0; y < kAtlas; ++y) {
                std::memcpy(dst + fp[s0].Offset + y * fp[s0].Footprint.RowPitch,
                            src + fp[s0].Offset + y * fp[s0].Footprint.RowPitch, kAtlas * 4);
            }
            for (UINT mip = 1; mip < kAtlasMips; ++mip) {
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& a = fp[s0 + mip - 1];
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& b = fp[s0 + mip];
                const UINT w = b.Footprint.Width, h = b.Footprint.Height;
                for (UINT y = 0; y < h; ++y) {
                    for (UINT x = 0; x < w; ++x) {
                        for (int c = 0; c < 4; ++c) {
                            const unsigned char* p = dst + a.Offset;
                            const UINT pitch = a.Footprint.RowPitch;
                            const int sum = p[(2 * y) * pitch + (2 * x) * 4 + c] +
                                            p[(2 * y) * pitch + (2 * x + 1) * 4 + c] +
                                            p[(2 * y + 1) * pitch + (2 * x) * 4 + c] +
                                            p[(2 * y + 1) * pitch + (2 * x + 1) * 4 + c];
                            dst[b.Offset + y * b.Footprint.RowPitch + x * 4 + c] =
                                static_cast<unsigned char>((sum + 2) / 4);
                        }
                    }
                }
            }
        }
        std::memcpy(upload, work.data(), work.size());
        rb[k]->Unmap(0, nullptr);
        up[k]->Unmap(0, nullptr);
        for (UINT s = 0; s < subs; ++s) {
            D3D12_TEXTURE_COPY_LOCATION src2 = {}, dst2 = {};
            src2.pResource = up[k].Get();
            src2.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src2.PlacedFootprint = fp[s];
            dst2.pResource = atl[k];
            dst2.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst2.SubresourceIndex = s;
            init_cmd_->CopyTextureRegion(&dst2, 0, 0, 0, &src2, nullptr);
        }
        barrier(init_cmd_.Get(), atl[k], D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (!run_and_wait(queue, error)) return false;
    QueryPerformanceCounter(&t1);
    bake_ms_ = 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(f0.QuadPart);
    return true;
}

void TreeRenderer::instances_changed(size_t first, size_t count) {
    if (cpu_instances_.size() > kMaxInstances) cpu_instances_.resize(kMaxInstances);
    for (int f = 0; f < 2; ++f) {
        std::vector<std::pair<size_t, size_t> >& d = inst_dirty_[f];
        // The felled block again, or the whole list over whatever was waiting.
        d.erase(std::remove_if(d.begin(), d.end(), [&](const std::pair<size_t, size_t>& q) {
                    return q.first >= first && q.second <= first + count; }), d.end());
        bool held = false;
        for (const auto& q : d) held = held || (q.first <= first && q.second >= first + count);
        if (!held) d.push_back(std::make_pair(first, first + count));
    }
    ++cpu_version_;
}

namespace {
void fill_common(TreeFrame& tf, UINT count, UINT models, UINT quad_first, UINT quad_base,
                 const TreeDrawSettings& s) {
    tf.sun_dir[0] = s.sun_dir[0]; tf.sun_dir[1] = s.sun_dir[1]; tf.sun_dir[2] = s.sun_dir[2];
    tf.max_dist = s.max_dist;
    tf.lod0_dist = (std::min)(s.lod0_dist, s.max_dist);
    // The middle level keeps a band of its own however far the first is pushed.
    tf.lod1_dist = (std::min)((std::max)(s.lod1_dist, 1.3f * s.lod0_dist), s.max_dist);
    tf.instance_count = count;
    tf.model_count = models;
    tf.frames = kFrames;
    tf.quad_first = quad_first;
    tf.quad_base = quad_base;
    tf.wind = s.wind;
    for (int k = 0; k < 4; ++k) tf.wind_v[k] = s.wind_v[k];
    tf.wind_drift[0] = s.wind_drift[0];
    tf.wind_drift[1] = s.wind_drift[1];
    for (int k = 0; k < 4; ++k) tf.prev_wind_v[k] = s.prev_wind_v[k];
    tf.prev_wind_drift[0] = s.prev_wind_drift[0];
    tf.prev_wind_drift[1] = s.prev_wind_drift[1];
    tf.cut_height = kCutHeight;
    tf.debug = s.debug;
    tf.leaf_mask_on = s.leaf_mask ? 1.0f : 0.0f;
    tf.needle_normals = s.needle_normals;
    tf.photo_leaves = s.photo_leaves ? 1.0f : 0.0f;
}
}  // namespace

namespace {
void camera_frame(TreeFrame& tf, const TreeFrameInputs& in, const TreeDrawSettings& s, UINT count, UINT models,
                  UINT quad_first, UINT quad_base) {
    std::memcpy(tf.view_proj, in.view_proj, sizeof tf.view_proj);
    for (int k = 0; k < 3; ++k) {
        tf.cam_pos[k] = in.cam_pos[k];
        tf.cam_right[k] = in.cam_right[k];
        tf.cam_up[k] = in.cam_up[k];
        tf.cam_fwd[k] = in.cam_fwd[k];
    }
    tf.time = in.time;
    tf.prev_time = in.prev_time;
    tf.far_plane = in.far_plane;
    frustum_planes(in.view_proj, tf.frustum);
    fill_common(tf, count, models, quad_first, quad_base, s);
    tf.shadow_pass = 0.0f;
}
}  // namespace

void TreeRenderer::record_prepass(ID3D12GraphicsCommandList* cmd, UINT frame, const TreeFrameInputs& in,
                                  const TreeDrawSettings& s) {
    prepassed_ = false;
    // The counting shaders measure the un-prepassed draw: they need every
    // fragment, and EQUAL would hide all but the nearest.
    if (!ready_ || !prepass_on_ || od_on_) return;
    TreeFrame tf = {};
    camera_frame(tf, in, s, static_cast<UINT>(cpu_instances_.size()), static_cast<UINT>(models_.size()),
                 quad_first_, quad_base_);
    const UINT f = frame & 1u;
    upload_instances(f);
    write_cb(f, 0, &tf);
    TreeFrame dp = tf;
    dp.depth_only = 1.0f;
    write_cb(f, kPrepassCb, &dp);
    const bool prof = prof_ && prof_->detailed();
    cull(cmd, f, cb_address(f, 0));
    if (prof) prof_->mark(cmd, "trees cull");
    bind_draw(cmd, f, cb_address(f, kPrepassCb), in.shadow_cb);
    draw_meshes(cmd, mesh_depth_pso_.Get(), prof ? "trees prepass" : nullptr);
    // The lists stay in their draw states for record(), which draws colour
    // from them and releases them.
    prepassed_ = true;
}

void TreeRenderer::record(ID3D12GraphicsCommandList* cmd, UINT frame, const TreeFrameInputs& in,
                          const TreeDrawSettings& s) {
    if (!ready_) return;
    if (prepassed_) {
        prepassed_ = false;
        const UINT f = frame & 1u;
        const bool prof = prof_ && prof_->detailed();
        bind_draw(cmd, f, cb_address(f, 0), in.shadow_cb);
        draw_meshes(cmd, mesh_eq_pso_.Get(), prof ? "trees" : nullptr);
        draw_impostors(cmd, imp_pso_.Get(), prof ? "trees" : nullptr);
        release(cmd);
        return;
    }
    TreeFrame tf = {};
    camera_frame(tf, in, s, static_cast<UINT>(cpu_instances_.size()), static_cast<UINT>(models_.size()),
                 quad_first_, quad_base_);
    if (od_on_) { tf.od_size[0] = od_w_; tf.od_size[1] = od_h_; }
    cull_and_draw(cmd, frame, 0, &tf, false, in.shadow_cb, "trees");
}

void TreeRenderer::record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame, UINT cascade,
                                 const TreeShadowInputs& in, const TreeDrawSettings& s) {
    if (!ready_) return;
    TreeFrame tf = {};
    std::memcpy(tf.view_proj, in.view_proj, sizeof tf.view_proj);
    std::memcpy(tf.frustum, in.planes, sizeof tf.frustum);
    for (int k = 0; k < 3; ++k) {
        // The camera picks the level; the light's basis turns impostor cards
        // to face the sun.
        tf.cam_pos[k] = in.cam_pos[k];
        tf.cam_right[k] = in.light_right[k];
        tf.cam_up[k] = in.light_up[k];
    }
    tf.time = in.time;
    tf.far_plane = in.far_plane;
    fill_common(tf, static_cast<UINT>(cpu_instances_.size()), static_cast<UINT>(models_.size()),
                quad_first_, quad_base_, s);
    tf.lod0_dist = (std::min)(tf.lod0_dist, s.cast_lod0);
    // 1 + the cascade: the cull and the caster shaders both read it.
    tf.shadow_pass = 1.0f + float(cascade);
    tf.od_size[0] = in.grid[0];
    tf.od_size[1] = in.grid[1];
    // BIOMES_TREE_SHADOW_PATH=1|2 draws cascade 0's trees the way cascade 1
    // (LOD 1, cards at their average coverage) or 2 (impostors) does, so a
    // coarse path's shadow can be judged against the real leaves' in one view.
    if (cascade == 0u) {
        if (const char* e = std::getenv("BIOMES_TREE_SHADOW_PATH")) tf.shadow_pass = 1.0f + float(std::atoi(e));
    }
    static const char* kLabel[kSunCascades] = {"shadow c0 trees", "shadow c1 trees", "shadow c2 trees",
                                               "shadow c3 trees"};
    cull_and_draw(cmd, frame, 1 + cascade, &tf, true, 0, kLabel[cascade < kSunCascades ? cascade : 0]);
}

void TreeRenderer::record_light_shadow(ID3D12GraphicsCommandList* cmd, UINT frame, UINT face,
                                       const TreeShadowInputs& in, const TreeDrawSettings& s) {
    if (!ready_ || face >= kMaxLightFaces) return;
    TreeFrame tf = {};
    std::memcpy(tf.view_proj, in.view_proj, sizeof tf.view_proj);
    std::memcpy(tf.frustum, in.planes, sizeof tf.frustum);
    for (int k = 0; k < 3; ++k) {
        tf.cam_pos[k] = in.cam_pos[k];
        tf.cam_right[k] = in.light_right[k];
        tf.cam_up[k] = in.light_up[k];
    }
    tf.time = in.time;
    tf.far_plane = in.far_plane;
    const UINT f = frame & 1u;
    // This light's trees: gathered once a frame per light (its faces come
    // one after another with the same sphere). A tree reaches the sphere if
    // its base is within the range plus its own reach -- a crown leans out
    // and a felled trunk lies along the ground from its base -- for which
    // 35 m is a generous bound (the tallest trees are ~40 m and a felled
    // one's band is its height). Past the list's room, the whole list.
    bool local = in.light_range > 0.0f;
    if (local) {
        if (local_frame_ != frame) { local_frame_ = frame; local_used_ = 0; local_key_[3] = -1.0f; }
        const bool same = local_key_[3] == in.light_range && local_version_ == cpu_version_ &&
                          local_key_[0] == in.light_pos[0] && local_key_[1] == in.light_pos[1] &&
                          local_key_[2] == in.light_pos[2];
        if (!same) {
            const float r = in.light_range + 35.0f, r2 = r * r;
            TreeGpuInstance* out = static_cast<TreeGpuInstance*>(local_cpu_[f]);
            const UINT first = local_used_;
            UINT n = first;
            bool full = false;
            for (size_t i = 0; i < cpu_instances_.size(); ++i) {
                const TreeGpuInstance& t = cpu_instances_[i];
                const float dx = t.pos[0] - in.light_pos[0], dz = t.pos[2] - in.light_pos[2];
                if (dx * dx + dz * dz > r2) continue;
                if (n >= kLocalInstances) { full = true; break; }
                out[n++] = t;
            }
            for (int k = 0; k < 3; ++k) local_key_[k] = in.light_pos[k];
            local_key_[3] = in.light_range;
            local_version_ = cpu_version_;
            if (full) { local_first_ = 0; local_count_ = ~0u; }
            else { local_first_ = first; local_count_ = n - first; local_used_ = n; }
        }
        local = local_count_ != ~0u;
    }
    if (local) {
        pass_inst_ = local_up_[f]->GetGPUVirtualAddress() + UINT64(local_first_) * sizeof(TreeGpuInstance);
        pass_count_ = local_count_;
    }
    fill_common(tf, local ? pass_count_ : static_cast<UINT>(cpu_instances_.size()),
                static_cast<UINT>(models_.size()), quad_first_, quad_base_, s);
    tf.lod0_dist = (std::min)(tf.lod0_dist, s.cast_lod0);
    tf.shadow_pass = 1.0f;   // the first cascade's floor: full detail, real leaves
    cull_and_draw(cmd, frame, 1 + kSunCascades + face, &tf, true, 0, "light face trees");
    pass_inst_ = 0;
}

void TreeRenderer::upload_instances(UINT f) {
    // Instances go up once per frame in flight, whichever pass runs first --
    // the shadow cascades do, now.
    for (const auto& q : inst_dirty_[f]) {
        const size_t hi = (std::min)(q.second, cpu_instances_.size());
        if (q.first < hi)
            std::memcpy(static_cast<TreeGpuInstance*>(inst_cpu_[f]) + q.first, cpu_instances_.data() + q.first,
                        (hi - q.first) * sizeof(TreeGpuInstance));
    }
    inst_dirty_[f].clear();
}

void TreeRenderer::write_cb(UINT f, UINT cb_index, const void* frame_constants) {
    std::memcpy(static_cast<unsigned char*>(frame_cb_cpu_[f]) + size_t(cb_index) * kCbStride,
                frame_constants, sizeof(TreeFrame));
}

D3D12_GPU_VIRTUAL_ADDRESS TreeRenderer::cb_address(UINT f, UINT cb_index) const {
    return frame_cb_[f]->GetGPUVirtualAddress() + UINT64(cb_index) * kCbStride;
}

void TreeRenderer::cull(ID3D12GraphicsCommandList* cmd, UINT f, D3D12_GPU_VIRTUAL_ADDRESS cb) {
    const UINT count = pass_inst_ ? pass_count_ : static_cast<UINT>(cpu_instances_.size());
    cmd->SetComputeRootSignature(cull_root_.Get());
    cmd->SetComputeRootConstantBufferView(0, cb);
    cmd->SetComputeRootShaderResourceView(1, pass_inst_ ? pass_inst_ : inst_up_[f]->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(2, model_buf_->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(3, slot_buf_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(4, counters_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(5, visible_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(6, args_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(7, stats_->GetGPUVirtualAddress());
    cmd->SetPipelineState(clear_pso_.Get());
    cmd->Dispatch((draw_count_ + 63) / 64, 1, 1);
    uav_barrier(cmd, counters_.Get());
    if (count > 0) {
        cmd->SetPipelineState(cull_pso_.Get());
        cmd->Dispatch((count + 63) / 64, 1, 1);
    }
    uav_barrier(cmd, counters_.Get());
    cmd->SetPipelineState(args_pso_.Get());
    cmd->Dispatch((draw_count_ + 63) / 64, 1, 1);
    barrier(cmd, args_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    barrier(cmd, visible_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
}

void TreeRenderer::bind_draw(ID3D12GraphicsCommandList* cmd, UINT f, D3D12_GPU_VIRTUAL_ADDRESS cb,
                             D3D12_GPU_VIRTUAL_ADDRESS shadow_cb) {
    cmd->SetGraphicsRootSignature(draw_root_.Get());
    cmd->SetGraphicsRootDescriptorTable(kScanSamplerParam, scan_sampler_);
    bind_shader_heaps(cmd);
    cmd->SetGraphicsRootConstantBufferView(1, cb);
    cmd->SetGraphicsRootShaderResourceView(2, vb_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(3, pass_inst_ ? pass_inst_ : inst_up_[f]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(4, visible_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(5, model_buf_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(6, look_buf_->GetGPUVirtualAddress());
    {
        const UINT inc = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_GPU_DESCRIPTOR_HANDLE g = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        cmd->SetGraphicsRootDescriptorTable(9, g);           // the shadow map
        g.ptr += UINT64(srv_slot_) * inc;
        cmd->SetGraphicsRootDescriptorTable(7, g);           // the atlases
    }
    // The shadow pass never samples the shadow constants; bind something valid.
    cmd->SetGraphicsRootConstantBufferView(8, shadow_cb ? shadow_cb : cb);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv.SizeInBytes = static_cast<UINT>(total_indices_ * 4);
    ibv.Format = DXGI_FORMAT_R32_UINT;
    cmd->IASetIndexBuffer(&ibv);
}

// Every model's LOD 0, then every model's LOD 1 (the slots are level-major).
// With a label the profiler times and counts each level on its own.
void TreeRenderer::draw_meshes(ID3D12GraphicsCommandList* cmd, ID3D12PipelineState* pso, const char* label) {
    const UINT nm = static_cast<UINT>(models_.size());
    cmd->SetPipelineState(pso);
    if (!label || !prof_) {
        cmd->ExecuteIndirect(cmd_sig_.Get(), nm * 2, args_.Get(), 0, nullptr, 0);
        return;
    }
    for (UINT lvl = 0; lvl < 2; ++lvl) {
        const std::string name = std::string(label) + (lvl == 0 ? " lod0" : " lod1");
        prof_->stat_begin(cmd, name.c_str());
        cmd->ExecuteIndirect(cmd_sig_.Get(), nm, args_.Get(), UINT64(lvl) * nm * 24, nullptr, 0);
        prof_->stat_end(cmd);
        prof_->mark(cmd, name.c_str());
    }
}

void TreeRenderer::draw_impostors(ID3D12GraphicsCommandList* cmd, ID3D12PipelineState* pso, const char* label) {
    const UINT nm = static_cast<UINT>(models_.size());
    cmd->SetPipelineState(pso);
    const std::string name = std::string(label ? label : "") + " impostors";
    if (label && prof_) prof_->stat_begin(cmd, name.c_str());
    cmd->ExecuteIndirect(cmd_sig_.Get(), 1, args_.Get(), UINT64(nm) * 2 * 24, nullptr, 0);
    if (label && prof_) {
        prof_->stat_end(cmd);
        prof_->mark(cmd, name.c_str());
    }
}

void TreeRenderer::release(ID3D12GraphicsCommandList* cmd) {
    barrier(cmd, args_.Get(), D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    barrier(cmd, visible_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
}

void TreeRenderer::cull_and_draw(ID3D12GraphicsCommandList* cmd, UINT frame, UINT cb_index,
                                 const void* frame_constants, bool shadow,
                                 D3D12_GPU_VIRTUAL_ADDRESS shadow_cb, const char* label) {
    const bool prof = prof_ && prof_->detailed();
    const std::string lab = label ? label : "trees";
    const UINT f = frame & 1u;
    upload_instances(f);
    write_cb(f, cb_index, frame_constants);
    const D3D12_GPU_VIRTUAL_ADDRESS cb = cb_address(f, cb_index);
    cull(cmd, f, cb);
    if (prof) prof_->mark(cmd, (lab + " cull").c_str());
    bind_draw(cmd, f, cb, shadow_cb);
    const bool od = od_on_ && !shadow && od_buf_;
    if (od) cmd->SetGraphicsRootUnorderedAccessView(10, od_buf_->GetGPUVirtualAddress());
    draw_meshes(cmd, shadow ? mesh_shadow_pso_.Get() : (od ? mesh_od_pso_.Get() : mesh_pso_.Get()),
                prof ? lab.c_str() : nullptr);
    draw_impostors(cmd, shadow ? imp_shadow_pso_.Get() : (od ? imp_od_pso_.Get() : imp_pso_.Get()),
                   prof ? lab.c_str() : nullptr);
    release(cmd);
}

bool TreeRenderer::read_counts(ID3D12CommandQueue* queue, std::vector<uint32_t>& per_draw,
                               uint32_t& overflow, std::string& error) {
    if (!ready_) return false;
    ComPtr<ID3D12Resource> rb;
    const UINT64 bytes = UINT64(draw_count_) * 4 + 16;
    if (!make_buffer(device_, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE,
                     D3D12_RESOURCE_STATE_COPY_DEST, rb, error, "tree count readback")) return false;
    barrier(init_cmd_.Get(), counters_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(init_cmd_.Get(), stats_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    init_cmd_->CopyBufferRegion(rb.Get(), 0, counters_.Get(), 0, UINT64(draw_count_) * 4);
    init_cmd_->CopyBufferRegion(rb.Get(), UINT64(draw_count_) * 4, stats_.Get(), 0, 4);
    barrier(init_cmd_.Get(), counters_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    barrier(init_cmd_.Get(), stats_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (!run_and_wait(queue, error)) return false;
    uint32_t* p = nullptr;
    rb->Map(0, nullptr, reinterpret_cast<void**>(&p));
    per_draw.assign(p, p + draw_count_);
    overflow = p[draw_count_];
    rb->Unmap(0, nullptr);
    return true;
}

bool TreeRenderer::overdraw_begin(ID3D12CommandQueue* queue, UINT width, UINT height, std::string& error) {
    if (!ready_) return false;
    const UINT64 bytes = UINT64(width) * height * 8;
    if (!od_buf_ || od_w_ != width || od_h_ != height) {
        od_buf_.Reset(); od_zero_.Reset(); od_rb_.Reset();
        if (!make_buffer(device_, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                         D3D12_RESOURCE_STATE_COPY_DEST, od_buf_, error, "overdraw counter")) return false;
        if (!make_buffer(device_, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_GENERIC_READ, od_zero_, error, "overdraw zero")) return false;
        void* p = nullptr;
        od_zero_->Map(0, nullptr, &p);
        std::memset(p, 0, size_t(bytes));
        od_zero_->Unmap(0, nullptr);
        if (!make_buffer(device_, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE,
                         D3D12_RESOURCE_STATE_COPY_DEST, od_rb_, error, "overdraw readback")) return false;
        od_w_ = width;
        od_h_ = height;
    } else {
        barrier(init_cmd_.Get(), od_buf_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    init_cmd_->CopyBufferRegion(od_buf_.Get(), 0, od_zero_.Get(), 0, bytes);
    barrier(init_cmd_.Get(), od_buf_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (!run_and_wait(queue, error)) return false;
    od_on_ = true;
    return true;
}

bool TreeRenderer::overdraw_read(ID3D12CommandQueue* queue, std::vector<uint32_t>& out, std::string& error) {
    if (!od_buf_) return false;
    const UINT64 bytes = UINT64(od_w_) * od_h_ * 8;
    barrier(init_cmd_.Get(), od_buf_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    init_cmd_->CopyBufferRegion(od_rb_.Get(), 0, od_buf_.Get(), 0, bytes);
    barrier(init_cmd_.Get(), od_buf_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (!run_and_wait(queue, error)) return false;
    uint32_t* p = nullptr;
    od_rb_->Map(0, nullptr, reinterpret_cast<void**>(&p));
    out.assign(p, p + size_t(od_w_) * od_h_ * 2);
    D3D12_RANGE w = {0, 0};
    od_rb_->Unmap(0, &w);
    return true;
}

void TreeRenderer::overdraw_end() { od_on_ = false; }

void TreeRenderer::shutdown() {
    for (int f = 0; f < 2; ++f) {
        if (inst_up_[f] && inst_cpu_[f]) inst_up_[f]->Unmap(0, nullptr);
        if (local_up_[f] && local_cpu_[f]) local_up_[f]->Unmap(0, nullptr);
        if (frame_cb_[f] && frame_cb_cpu_[f]) frame_cb_[f]->Unmap(0, nullptr);
        inst_cpu_[f] = frame_cb_cpu_[f] = nullptr;
    }
    ready_ = false;
}

}  // namespace engine

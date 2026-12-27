// The streak behind an arrow (trails.h). The pass is the lightning bolt's.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/render/trails.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

#include "engine/render/shader_compile.h"

namespace engine {
namespace {
const char* kShader = "engine/render/shaders/trails.hlsl";
struct TrailConstants {
    float view_proj[16];
    float cam_pos[3], grey;
    float near_plane, far_plane, pixel_angle, pad;
};
}  // namespace

bool Trails::init(ID3D12Device* device, DXGI_FORMAT target, std::string& error) {
    ready_ = false;
    for (int f = 0; f < 2; ++f) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        bd.Width = 256;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&cb_[f])))) {
            error = "trail constants";
            return false;
        }
        cb_[f]->Map(0, nullptr, &cb_cpu_[f]);
        bd.Width = sizeof(TrailSegment) * kMaxSegments;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&segbuf_[f])))) {
            error = "trail segments";
            return false;
        }
        segbuf_[f]->Map(0, nullptr, &seg_cpu_[f]);
    }
    {
        D3D12_DESCRIPTOR_RANGE r = {};
        r.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        r.NumDescriptors = 1;
        r.BaseShaderRegister = 0;
        D3D12_ROOT_PARAMETER p[3] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[1].Descriptor.ShaderRegister = 1;
        p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[2].DescriptorTable.NumDescriptorRanges = 1;
        p[2].DescriptorTable.pDescriptorRanges = &r;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 3;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
            FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
            error = "trail root signature";
            return false;
        }
    }
    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kShader, "vs_trail", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kShader, "ps_trail", "ps_5_1", ps, error)) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = root_.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = FALSE;
    D3D12_RENDER_TARGET_BLEND_DESC& b = pd.BlendState.RenderTarget[0];
    b.BlendEnable = TRUE;
    b.SrcBlend = D3D12_BLEND_ONE;
    b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    b.BlendOp = D3D12_BLEND_OP_ADD;
    b.SrcBlendAlpha = D3D12_BLEND_ZERO;
    b.DestBlendAlpha = D3D12_BLEND_ONE;
    b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN |
                              D3D12_COLOR_WRITE_ENABLE_BLUE;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = target;
    pd.SampleDesc.Count = 1;
    if (FAILED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_)))) {
        error = "trail pso";
        return false;
    }
    ready_ = true;
    return true;
}

void Trails::record(ID3D12GraphicsCommandList* cmd, unsigned frame, const Frame& f, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                    D3D12_GPU_DESCRIPTOR_HANDLE depth_table) {
    if (!any()) return;
    const unsigned fi = frame & 1u, n = unsigned((std::min)(segs_.size(), size_t(kMaxSegments)));
    std::memcpy(seg_cpu_[fi], segs_.data(), n * sizeof(TrailSegment));
    TrailConstants c = {};
    std::memcpy(c.view_proj, f.view_proj, sizeof c.view_proj);
    std::memcpy(c.cam_pos, f.cam_pos, sizeof c.cam_pos);
    c.grey = f.grey;
    c.near_plane = f.near_plane;
    c.far_plane = f.far_plane;
    c.pixel_angle = f.pixel_angle;
    std::memcpy(cb_cpu_[fi], &c, sizeof c);
    D3D12_VIEWPORT vp = {0.0f, 0.0f, float(f.width), float(f.height), 0.0f, 1.0f};
    D3D12_RECT sc = {0, 0, LONG(f.width), LONG(f.height)};
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->SetGraphicsRootSignature(root_.Get());
    cmd->SetPipelineState(pso_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, cb_[fi]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(1, segbuf_[fi]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootDescriptorTable(2, depth_table);
    cmd->DrawInstanced(n * 6u, 1, 0, 0);
}

}  // namespace engine

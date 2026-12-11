#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/map/map_renderer.h"
#include "engine/map/map_paint.h"
#include "engine/map/explored.h"
#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cstring>

namespace engine {
namespace map {

namespace {

D3D12_HEAP_PROPERTIES heap_props(D3D12_HEAP_TYPE t) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = t;
    return hp;
}

const UINT kConstants = 20;   // map.hlsl's MapConstants

}  // namespace

bool MapRenderer::init(ID3D12Device* device, DXGI_FORMAT target_format, std::string& error) {
    device_ = device;
    D3D12_DESCRIPTOR_RANGE range = {};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 2;   // t0 the paint, t1 the explored mask
    D3D12_ROOT_PARAMETER params[2] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = kConstants;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC smp = {};
    smp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    smp.MaxLOD = D3D12_FLOAT32_MAX;
    smp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 2;
    rsd.pParameters = params;
    rsd.NumStaticSamplers = 1;
    rsd.pStaticSamplers = &smp;
    ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
        error = "map root signature: ";
        if (err) error += static_cast<const char*>(err->GetBufferPointer());
        return false;
    }
    if (FAILED(device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
        error = "map CreateRootSignature";
        return false;
    }
    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader("engine/render/shaders/map.hlsl", "vs_map", "vs_5_1", vs, error)) return false;
    if (!compile_shader("engine/render/shaders/map.hlsl", "ps_map", "ps_5_1", ps, error)) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = root_.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = target_format;
    pd.SampleDesc.Count = 1;
    pd.SampleMask = 0xffffffffu;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = FALSE;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_)))) {
        error = "map CreateGraphicsPipelineState";
        return false;
    }
    // The arrow's: the same quad, blended over whatever the UI drew.
    ComPtr<ID3DBlob> pa;
    if (!compile_shader("engine/render/shaders/map.hlsl", "ps_arrow", "ps_5_1", pa, error)) return false;
    pd.PS = {pa->GetBufferPointer(), pa->GetBufferSize()};
    D3D12_RENDER_TARGET_BLEND_DESC& bl = pd.BlendState.RenderTarget[0];
    bl.BlendEnable = TRUE;
    bl.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    bl.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    bl.BlendOp = D3D12_BLEND_OP_ADD;
    bl.SrcBlendAlpha = D3D12_BLEND_ONE;
    bl.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    bl.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&arrow_pso_)))) {
        error = "map arrow CreateGraphicsPipelineState";
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 2;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_)))) {
        error = "map descriptor heap";
        return false;
    }
    return true;
}

void MapRenderer::shutdown() {
    for (int k = 0; k < 3; ++k) {
        if (mask_up_[k] && mask_up_cpu_[k]) mask_up_[k]->Unmap(0, nullptr);
        mask_up_cpu_[k] = nullptr;
        mask_up_[k].Reset();
    }
    mask_tex_.Reset();
    mask_ready_ = false;
    tex_.Reset();
    upload_.Reset();
    heap_.Reset();
    pso_.Reset();
    arrow_pso_.Reset();
    root_.Reset();
}

bool MapRenderer::set_image(const MapImage& img, std::string& error) {
    if (!device_ || img.size <= 0 || img.rgba.size() < size_t(img.size) * img.size * 4) {
        error = "map: no image";
        return false;
    }
    extent_ = img.extent;
    // The mip chain, a box filter over the encoded bytes: plain is plain.
    std::vector<std::vector<uint8_t>> mips;
    mips.push_back(img.rgba);
    for (int s = img.size; s > 1; s /= 2) {
        const std::vector<uint8_t>& a = mips.back();
        const int n = s / 2;
        std::vector<uint8_t> b(size_t(n) * n * 4);
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i)
                for (int q = 0; q < 4; ++q) {
                    const int v = a[(size_t(2 * j) * s + 2 * i) * 4 + q] + a[(size_t(2 * j) * s + 2 * i + 1) * 4 + q] +
                                  a[(size_t(2 * j + 1) * s + 2 * i) * 4 + q] +
                                  a[(size_t(2 * j + 1) * s + 2 * i + 1) * 4 + q];
                    b[(size_t(j) * n + i) * 4 + q] = uint8_t((v + 2) / 4);
                }
        mips.push_back(std::move(b));
    }
    const UINT levels = UINT(mips.size());
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = UINT64(img.size);
    td.Height = UINT(img.size);
    td.DepthOrArraySize = 1;
    td.MipLevels = UINT16(levels);
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    ComPtr<ID3D12Resource> tex, up;
    D3D12_HEAP_PROPERTIES dh = heap_props(D3D12_HEAP_TYPE_DEFAULT);
    if (FAILED(device_->CreateCommittedResource(&dh, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                                nullptr, IID_PPV_ARGS(&tex)))) {
        error = "map texture";
        return false;
    }
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> foot(levels);
    std::vector<UINT> rows(levels);
    std::vector<UINT64> row_bytes(levels);
    UINT64 total = 0;
    device_->GetCopyableFootprints(&td, 0, levels, 0, foot.data(), rows.data(), row_bytes.data(), &total);
    D3D12_HEAP_PROPERTIES uh = heap_props(D3D12_HEAP_TYPE_UPLOAD);
    D3D12_RESOURCE_DESC bd = {};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = total;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device_->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                nullptr, IID_PPV_ARGS(&up)))) {
        error = "map upload buffer";
        return false;
    }
    uint8_t* dst = nullptr;
    D3D12_RANGE none = {0, 0};
    up->Map(0, &none, reinterpret_cast<void**>(&dst));
    for (UINT m = 0; m < levels; ++m) {
        const UINT w = foot[m].Footprint.Width;
        for (UINT y = 0; y < rows[m]; ++y)
            std::memcpy(dst + foot[m].Offset + size_t(y) * foot[m].Footprint.RowPitch,
                        mips[m].data() + size_t(y) * w * 4, size_t(w) * 4);
    }
    up->Unmap(0, nullptr);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = levels;
    device_->CreateShaderResourceView(tex.Get(), &sv, heap_->GetCPUDescriptorHandleForHeapStart());
    tex_ = tex;
    upload_ = up;
    foot_ = foot;
    uploaded_ = false;
    upload_age_ = 0;
    return true;
}

bool MapRenderer::upload_mask(ID3D12GraphicsCommandList* cmd) {
    if (!mask_ || mask_->size() <= 0) return false;
    const int n = mask_->size();
    // Rows of a 2048-wide R8 texture are already 256-byte aligned; each
    // buffer holds the whole mask, so a load or a fill is one copy.
    const UINT pitch = (UINT(n) + 255u) & ~255u;
    int i0 = 0, j0 = 0, i1 = n, j1 = n;
    const bool fresh = !mask_tex_;
    if (fresh) {
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = UINT64(n);
        td.Height = UINT(n);
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        D3D12_HEAP_PROPERTIES dh = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        if (FAILED(device_->CreateCommittedResource(&dh, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                                    nullptr, IID_PPV_ARGS(&mask_tex_))))
            return false;
        D3D12_HEAP_PROPERTIES uh = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = UINT64(pitch) * UINT64(n);
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        for (int k = 0; k < 3; ++k) {
            if (FAILED(device_->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd,
                                                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                        IID_PPV_ARGS(&mask_up_[k])))) {
                mask_tex_.Reset();
                return false;
            }
            D3D12_RANGE none = {0, 0};
            mask_up_[k]->Map(0, &none, reinterpret_cast<void**>(&mask_up_cpu_[k]));
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R8_UNORM;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device_->CreateShaderResourceView(mask_tex_.Get(), &sv, h);
        // A fresh texture holds nothing: its first upload is all of it,
        // whatever was dirty.
        int a, b, c, d;
        mask_->take_dirty(a, b, c, d);
    } else if (!mask_->take_dirty(i0, j0, i1, j1)) {
        return mask_ready_;
    }
    D3D12_RESOURCE_BARRIER br = {};
    br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    br.Transition.pResource = mask_tex_.Get();
    br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (!fresh) {
        br.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        br.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &br);
    }
    uint8_t* dst = mask_up_cpu_[mask_ring_];
    for (int j = j0; j < j1; ++j)
        std::memcpy(dst + size_t(j - j0) * pitch, mask_->data() + size_t(j) * n + i0, size_t(i1 - i0));
    D3D12_TEXTURE_COPY_LOCATION dl = {};
    dl.pResource = mask_tex_.Get();
    dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION sl = {};
    sl.pResource = mask_up_[mask_ring_].Get();
    sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sl.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8_UNORM;
    sl.PlacedFootprint.Footprint.Width = UINT(i1 - i0);
    sl.PlacedFootprint.Footprint.Height = UINT(j1 - j0);
    sl.PlacedFootprint.Footprint.Depth = 1;
    sl.PlacedFootprint.Footprint.RowPitch = pitch;
    cmd->CopyTextureRegion(&dl, UINT(i0), UINT(j0), 0, &sl, nullptr);
    br.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    br.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &br);
    mask_ring_ = (mask_ring_ + 1) % 3;
    mask_ready_ = true;
    return true;
}

MapView MapRenderer::resolved() const {
    MapView v = view_;
    if (v.w <= 0.0f || v.h <= 0.0f) {
        v.x = 0.0f;
        v.y = 0.0f;
        v.w = float(tw_);
        v.h = float(th_);
    }
    if (v.mpp <= 0.0f) v.mpp = 1.0f;
    return v;
}

void MapRenderer::draw(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT width, UINT height) {
    tw_ = width ? width : 1;
    th_ = height ? height : 1;
    if (!pso_) return;
    if (tex_ && !uploaded_) {
        for (UINT m = 0; m < UINT(foot_.size()); ++m) {
            D3D12_TEXTURE_COPY_LOCATION d = {};
            d.pResource = tex_.Get();
            d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            d.SubresourceIndex = m;
            D3D12_TEXTURE_COPY_LOCATION s = {};
            s.pResource = upload_.Get();
            s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            s.PlacedFootprint = foot_[m];
            cmd->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
        }
        D3D12_RESOURCE_BARRIER br = {};
        br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        br.Transition.pResource = tex_.Get();
        br.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        br.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &br);
        uploaded_ = true;
    } else if (uploaded_ && upload_ && ++upload_age_ > 4) {
        upload_.Reset();   // no frame in flight can still be copying from it
    }
    // The mask is kept current whether or not the map is open: its changes
    // are small, and a map opened later must not wait on a full upload.
    const bool masked = upload_mask(cmd);
    masked_ = masked;
    if (!tex_ || (!on_ && !mini_on_)) return;
    bind(cmd, rtv, pso_.Get());
    if (on_) draw_view(cmd, resolved(), 11.0f, masked);
    if (mini_on_ && mini_.w > 0.0f && mini_.h > 0.0f) draw_view(cmd, mini_, 7.0f, masked);
}

void MapRenderer::bind(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv, ID3D12PipelineState* pso) {
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ID3D12DescriptorHeap* heaps[] = {heap_.Get()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(root_.Get());
    cmd->SetPipelineState(pso);
    cmd->SetGraphicsRootDescriptorTable(1, heap_->GetGPUDescriptorHandleForHeapStart());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VIEWPORT vp = {0.0f, 0.0f, float(tw_), float(th_), 0.0f, 1.0f};
    cmd->RSSetViewports(1, &vp);
}

void MapRenderer::draw_arrows(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    if (!arrow_pso_ || !tex_ || (!on_ && !mini_on_)) return;
    bind(cmd, rtv, arrow_pso_.Get());
    if (on_) draw_view(cmd, resolved(), 11.0f, masked_);
    if (mini_on_ && mini_.w > 0.0f && mini_.h > 0.0f) draw_view(cmd, mini_, 7.0f, masked_);
}

void MapRenderer::draw_view(ID3D12GraphicsCommandList* cmd, const MapView& v0, float arrow_px, bool masked) {
    MapView v = v0;
    if (v.mpp <= 0.0f) v.mpp = 1.0f;
    const float c[kConstants] = {
        v.x, v.y, v.w, v.h,
        v.cx, v.cz, v.mpp, extent_,
        px_, pz_, fx_, fz_,
        1.0f / float(tw_), 1.0f / float(th_), radius_, masked ? 1.0f : 0.0f,
        fog_[0], fog_[1], fog_[2], arrow_px,
    };
    D3D12_RECT sc = {LONG(std::max(0.0f, v.x)), LONG(std::max(0.0f, v.y)),
                     LONG(std::min(float(tw_), v.x + v.w)), LONG(std::min(float(th_), v.y + v.h))};
    if (sc.right <= sc.left || sc.bottom <= sc.top) return;
    cmd->RSSetScissorRects(1, &sc);
    cmd->SetGraphicsRoot32BitConstants(0, kConstants, c, 0);
    cmd->DrawInstanced(6, 1, 0, 0);
}

}  // namespace map
}  // namespace engine

// Splats: see splats.h.
#include "engine/render/splats.h"
#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const char* kShader = "engine/render/shaders/splats.hlsl";

Microsoft::WRL::ComPtr<ID3D12Resource> upload(ID3D12Device* dev, UINT64 bytes) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> r;
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                 IID_PPV_ARGS(&r));
    return r;
}

float to_linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

}  // namespace

bool Splats::init(ID3D12Device* device, std::string& error) {
    // b0 the constants, t0 the splats, t1 the depth buffer (a table).
    D3D12_DESCRIPTOR_RANGE range = {};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 1;
    D3D12_ROOT_PARAMETER p[3] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[2].DescriptorTable.NumDescriptorRanges = 1;
    p[2].DescriptorTable.pDescriptorRanges = &range;
    p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 3;
    rsd.pParameters = p;
    Microsoft::WRL::ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
        error = "splats root signature";
        return false;
    }
    Microsoft::WRL::ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kShader, "vs_splat", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kShader, "ps_splat", "ps_5_1", ps, error)) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = root_.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    // BACK faces, so the box is drawn whether the eye is outside it or in.
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT;
    pd.RasterizerState.DepthClipEnable = FALSE;
    // A MULTIPLY: the target times what the shader writes. Direct and
    // ambient keep their alpha (the AO and contact-shadow shares); the
    // puddle's weight goes with its colour.
    pd.BlendState.IndependentBlendEnable = TRUE;
    for (int i = 0; i < 3; ++i) {
        D3D12_RENDER_TARGET_BLEND_DESC& b = pd.BlendState.RenderTarget[i];
        b.BlendEnable = TRUE;
        b.SrcBlend = D3D12_BLEND_ZERO;
        b.DestBlend = D3D12_BLEND_SRC_COLOR;
        b.BlendOp = D3D12_BLEND_OP_ADD;
        b.SrcBlendAlpha = D3D12_BLEND_ZERO;
        b.DestBlendAlpha = D3D12_BLEND_SRC_ALPHA;
        b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.RenderTargetWriteMask = i < 2 ? (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN |
                                           D3D12_COLOR_WRITE_ENABLE_BLUE)
                                        : D3D12_COLOR_WRITE_ENABLE_ALL;
    }
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 3;   // direct, ambient, the puddle mask
    for (int i = 0; i < 3; ++i) pd.RTVFormats[i] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.SampleDesc.Count = 1;
    const HRESULT hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) {
        char b[96];
        std::snprintf(b, sizeof b, "CreateGraphicsPipelineState (splats): 0x%08lx", static_cast<unsigned long>(hr));
        error = b;
        return false;
    }
    for (int f = 0; f < kFrames; ++f) {
        inst_[f] = upload(device, UINT64(kMax) * sizeof(Gpu));
        cb_[f] = upload(device, (sizeof(Constants) + 255) & ~size_t(255));
        if (!inst_[f] || !cb_[f]) { error = "splat buffers"; return false; }
        inst_[f]->Map(0, nullptr, reinterpret_cast<void**>(&inst_cpu_[f]));
        cb_[f]->Map(0, nullptr, reinterpret_cast<void**>(&cb_cpu_[f]));
    }
    ready_ = true;
    return true;
}

void Splats::add(const float pos[3], const float n[3], float size, const float srgb[3], float life_s,
                 uint32_t seed) {
    if (size <= 0.0f || life_s <= 0.0f) return;
    if (s_.size() >= size_t(kMax)) s_.erase(s_.begin());   // the oldest
    Splat s;
    const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (int k = 0; k < 3; ++k) {
        s.pos[k] = pos[k];
        s.n[k] = l > 1e-6f ? n[k] / l : (k == 1 ? 1.0f : 0.0f);
        s.colour[k] = to_linear(srgb[k]);
    }
    s.size = size;
    s.life = life_s;
    s.seed = seed;
    s_.push_back(s);
}

void Splats::update(float dt) {
    for (Splat& s : s_) s.age += dt;
    s_.erase(std::remove_if(s_.begin(), s_.end(), [](const Splat& s) { return s.age >= s.life; }), s_.end());
}

void Splats::record(ID3D12GraphicsCommandList* cmd, int frame, const float vp_rel[16], const float inv_rel[16],
                    const float cam[3], int width, int height, D3D12_GPU_DESCRIPTOR_HANDLE depth_table) {
    drawn_ = 0;
    if (!ready_ || s_.empty()) return;
    const int f = frame % kFrames;
    Gpu* g = inst_cpu_[f];
    for (const Splat& s : s_) {
        const float dx = s.pos[0] - cam[0], dy = s.pos[1] - cam[1], dz = s.pos[2] - cam[2];
        if (dx * dx + dy * dy + dz * dz > 150.0f * 150.0f) continue;
        Gpu& o = g[drawn_];
        o.centre[0] = dx; o.centre[1] = dy; o.centre[2] = dz;
        o.half = 0.5f * s.size;
        // A frame on the surface: t square to n, turned by the seed so no
        // two splats lie the same way round.
        const float a[3] = {std::fabs(s.n[1]) < 0.9f ? 0.0f : 1.0f, std::fabs(s.n[1]) < 0.9f ? 1.0f : 0.0f, 0.0f};
        float t[3] = {a[1] * s.n[2] - a[2] * s.n[1], a[2] * s.n[0] - a[0] * s.n[2], a[0] * s.n[1] - a[1] * s.n[0]};
        float tl = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        for (float& v : t) v /= tl;
        float b[3] = {s.n[1] * t[2] - s.n[2] * t[1], s.n[2] * t[0] - s.n[0] * t[2], s.n[0] * t[1] - s.n[1] * t[0]};
        const float ang = float(s.seed % 6283u) * 0.001f, c = std::cos(ang), sn = std::sin(ang);
        for (int k = 0; k < 3; ++k) {
            const float tk = t[k] * c + b[k] * sn, bk = b[k] * c - t[k] * sn;
            o.t[k] = tk;
            o.b[k] = bk;
            o.n[k] = s.n[k];
            o.colour[k] = s.colour[k];
        }
        // Thick enough to reach over the ground's own bumps, a box this side
        // of a tree trunk's curve.
        o.thick = (std::max)(0.12f, 0.3f * s.size);
        // Fresh blood fades only in the last third of its life.
        const float u = s.age / s.life;
        o.alpha = u < 0.66f ? 1.0f : (std::max)(0.0f, 1.0f - (u - 0.66f) / 0.34f);
        o.seed = float(s.seed % 997u);
        o.pad = 0.0f;
        if (++drawn_ >= kMax) break;
    }
    if (!drawn_) return;
    Constants& k = *cb_cpu_[f];
    std::memcpy(k.vp, vp_rel, sizeof k.vp);
    std::memcpy(k.inv, inv_rel, sizeof k.inv);
    k.inv_size[0] = 1.0f / float(width > 0 ? width : 1);
    k.inv_size[1] = 1.0f / float(height > 0 ? height : 1);
    cmd->SetGraphicsRootSignature(root_.Get());
    cmd->SetPipelineState(pso_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, cb_[f]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(1, inst_[f]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootDescriptorTable(2, depth_table);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(36, UINT(drawn_), 0, 0);
}

}  // namespace engine

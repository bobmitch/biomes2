#include "engine/character/character_renderer.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const char* kCharacterShader = "engine/render/shaders/character.hlsl";

std::string hr_text(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

Microsoft::WRL::ComPtr<ID3D12Resource> buffer(ID3D12Device* dev, UINT64 bytes, D3D12_HEAP_TYPE type,
                                              D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = type;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> r;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r))))
        return nullptr;
    return r;
}

}  // namespace

bool CharacterRenderer::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
                             ID3D12DescriptorHeap* heap, const std::string& pack, std::string& error) {
    ready_ = false;
    // Null views first, so the terrain's table is whole with no character.
    {
        const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Texture2DArray.MipLevels = 1;
        sv.Texture2DArray.ArraySize = 1;
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        device->CreateShaderResourceView(nullptr, &sv, {h.ptr + SIZE_T(kSrvA) * inc});
        device->CreateShaderResourceView(nullptr, &sv, {h.ptr + SIZE_T(kSrvB) * inc});
    }
    // The bodies' buffers and the pipelines first: a creature built from
    // numbers (ADR-017, engine/character/quadruped.h) draws through them
    // whether or not the player's pack is there.
    if (!create_pipes(device, mesh_root, error)) return false;
    pipes_ = true;
    device_ = device;
    queue_ = queue;
    meshes_.assign(1, Mesh());   // slot 0: the pack's, empty until it loads
    std::string why;
    if (!model_.load(pack, why)) { note_ = why; return true; }
    if (model_.joints.size() > kMaxJoints) { note_ = pack + ": too many joints"; return true; }
    // The sculpted hair last in the indices, so a body with strands stops
    // before it; and each vertex's share of scalp in its material's spare bits.
    UINT bald = UINT(model_.indices.size());
    {
        std::vector<uint8_t> tri, cover;
        hair::sculpted_hair(model_, tri);
        std::vector<uint32_t> ix, hx;
        for (size_t t = 0; t < tri.size(); ++t)
            for (int k = 0; k < 3; ++k) (tri[t] ? hx : ix).push_back(model_.indices[t * 3 + size_t(k)]);
        bald = UINT(ix.size());
        ix.insert(ix.end(), hx.begin(), hx.end());
        model_.indices.swap(ix);
        if (scalp_def_) {
            hair::scalp_cover(*scalp_def_, model_, cover);
            for (size_t i = 0; i < cover.size(); ++i) model_.vertices[i].material |= uint32_t(cover[i]) << 16;
        }
    }

    // The male pack's own materials after the player's, when they are not one.
    const size_t player_mats = model_.materials.size();
    man_ = CharacterModel();
    {
        const size_t cut = pack.find_last_of("/\\") + 1;
        man_is_player_ = pack.substr(cut) == "male.chr";
        std::string e2;
        if (!man_is_player_ && man_.load(pack.substr(0, cut) + "male.chr", e2) && man_.tex_size == model_.tex_size &&
            man_.joints.size() <= kHeldBone) {
            for (CharacterVertex& v : man_.vertices) v.material += uint32_t(player_mats);
            man_.materials.insert(man_.materials.begin(), model_.materials.begin(), model_.materials.end());
            for (size_t k = 0; k < man_.tex_a.size(); ++k) {
                model_.tex_a.push_back(std::move(man_.tex_a[k]));
                model_.tex_b.push_back(std::move(man_.tex_b[k]));
            }
            man_.release_textures();
        } else {
            man_ = CharacterModel();
        }
    }
    const UINT nm = UINT(model_.tex_a.size()), size = model_.tex_size, mips = model_.tex_mips;
    const UINT64 vbytes = model_.vertices.size() * sizeof(CharacterVertex), ibytes = model_.indices.size() * 4;
    vb_ = buffer(device, vbytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ib_ = buffer(device, ibytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!vb_ || !ib_) { error = "character mesh buffers"; return false; }

    D3D12_HEAP_PROPERTIES def = {};
    def.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = size;
    td.Height = size;
    td.DepthOrArraySize = UINT16(nm);
    td.MipLevels = UINT16(mips);
    td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    HRESULT hr = device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&tex_a_));
    if (FAILED(hr)) { error = hr_text("character albedo array", hr); return false; }
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    hr = device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                         IID_PPV_ARGS(&tex_b_));
    if (FAILED(hr)) { error = hr_text("character normal array", hr); return false; }

    // One staging buffer: mesh, then both arrays' footprints.
    const UINT subs = nm * mips;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(subs);
    std::vector<UINT> nrows(subs);
    std::vector<UINT64> row_bytes(subs);
    UINT64 tex_total = 0;
    device->GetCopyableFootprints(&td, 0, subs, 0, fp.data(), nrows.data(), row_bytes.data(), &tex_total);
    // Placed footprints must start on 512 bytes: both arrays' blocks are.
    tex_total = (tex_total + 511) & ~UINT64(511);
    const UINT64 tex_base = (vbytes + ibytes + 511) & ~UINT64(511);
    const UINT64 total = tex_base + 2 * tex_total;
    ComPtr<ID3D12Resource> up = buffer(device, total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!up) { error = "character staging"; return false; }
    uint8_t* base = nullptr;
    up->Map(0, nullptr, reinterpret_cast<void**>(&base));
    std::memcpy(base, model_.vertices.data(), size_t(vbytes));
    std::memcpy(base + vbytes, model_.indices.data(), size_t(ibytes));
    for (int t = 0; t < 2; ++t) {
        uint8_t* tb = base + tex_base + UINT64(t) * tex_total;
        for (UINT l = 0; l < nm; ++l) {
            const std::vector<uint8_t>& src = t == 0 ? model_.tex_a[l] : model_.tex_b[l];
            size_t off = 0;
            for (UINT m = 0; m < mips; ++m) {
                const UINT s = m + l * mips;
                const UINT w = (std::max)(size >> m, 1u);
                for (UINT y = 0; y < nrows[s]; ++y)
                    std::memcpy(tb + fp[s].Offset + UINT64(y) * fp[s].Footprint.RowPitch,
                                src.data() + off + size_t(y) * w * 4, size_t(w) * 4);
                off += size_t(w) * w * 4;
            }
        }
    }
    up->Unmap(0, nullptr);
    model_.release_textures();

    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (SUCCEEDED(hr)) hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));
    if (SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) { error = hr_text("character upload setup", hr); return false; }
    cmd->CopyBufferRegion(vb_.Get(), 0, up.Get(), 0, vbytes);
    cmd->CopyBufferRegion(ib_.Get(), 0, up.Get(), vbytes, ibytes);
    ID3D12Resource* dst[2] = {tex_a_.Get(), tex_b_.Get()};
    for (int t = 0; t < 2; ++t)
        for (UINT s = 0; s < subs; ++s) {
            D3D12_TEXTURE_COPY_LOCATION d = {}, sl = {};
            d.pResource = dst[t];
            d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            d.SubresourceIndex = s;
            sl.pResource = up.Get();
            sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            sl.PlacedFootprint = fp[s];
            sl.PlacedFootprint.Offset += tex_base + UINT64(t) * tex_total;
            cmd->CopyTextureRegion(&d, 0, 0, 0, &sl, nullptr);
        }
    D3D12_RESOURCE_BARRIER b[4] = {};
    ID3D12Resource* res[4] = {vb_.Get(), ib_.Get(), tex_a_.Get(), tex_b_.Get()};
    const D3D12_RESOURCE_STATES after[4] = {
        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, D3D12_RESOURCE_STATE_INDEX_BUFFER,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
    for (int k = 0; k < 4; ++k) {
        b[k].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[k].Transition.pResource = res[k];
        b[k].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b[k].Transition.StateAfter = after[k];
        b[k].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    }
    cmd->ResourceBarrier(4, b);
    cmd->Close();
    ID3D12CommandList* lists[] = {cmd.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), 1);
    if (fence->GetCompletedValue() < 1) {
        HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(1, ev);
        WaitForSingleObject(ev, INFINITE);
        CloseHandle(ev);
    }

    vbv_.BufferLocation = vb_->GetGPUVirtualAddress();
    vbv_.SizeInBytes = UINT(vbytes);
    vbv_.StrideInBytes = sizeof(CharacterVertex);
    ibv_.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv_.SizeInBytes = UINT(ibytes);
    ibv_.Format = DXGI_FORMAT_R32_UINT;

    const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    sv.Texture2DArray.MipLevels = mips;
    sv.Texture2DArray.ArraySize = nm;
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    device->CreateShaderResourceView(tex_a_.Get(), &sv, {h.ptr + SIZE_T(kSrvA) * inc});
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    device->CreateShaderResourceView(tex_b_.Get(), &sv, {h.ptr + SIZE_T(kSrvB) * inc});

    char buf[256];
    std::snprintf(buf, sizeof buf, "%s: %zu joints, %zu vertices, %zu triangles, %u materials at %u^2",
                  pack.c_str(), model_.joints.size(), model_.vertices.size(), model_.indices.size() / 3, nm, size);
    note_ = buf;
    meshes_[0].vb = vb_;
    meshes_[0].ib = ib_;
    meshes_[0].vbv = vbv_;
    meshes_[0].ibv = ibv_;
    meshes_[0].indices = UINT(model_.indices.size());
    meshes_[0].bald = bald;
    meshes_[0].joints = model_.joints.size();
    meshes_[0].height = model_.height;
    ready_ = true;
    return true;
}

bool CharacterRenderer::create_pipes(ID3D12Device* device, ID3D12RootSignature* mesh_root, std::string& error) {
    for (UINT f = 0; f < kFrames; ++f) {
        bones_[f] = buffer(device, UINT64(kMaxBodies) * kBlockRecords * 48, D3D12_HEAP_TYPE_UPLOAD,
                           D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!bones_[f]) { error = hr_text("character bone buffer (device removed?)", device->GetDeviceRemovedReason()); return false; }
        bones_[f]->Map(0, nullptr, reinterpret_cast<void**>(&bones_cpu_[f]));
    }

    // --- pipelines -----------------------------------------------------------
    HRESULT hr = S_OK;
    ComPtr<ID3DBlob> vs, ps, vss;
    if (!compile_shader(kCharacterShader, "vs_character", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kCharacterShader, "ps_character", "ps_5_1", ps, error)) return false;
    if (!compile_shader(kCharacterShader, "vs_character_shadow", "vs_5_1", vss, error)) return false;
    const D3D12_INPUT_ELEMENT_DESC layout[6] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32_UINT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.InputLayout = {layout, 6};
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    // Every material in the kit is double sided; ps_character flips a back
    // face's normal.
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.FrontCounterClockwise = TRUE;   // glTF's winding
    pd.RasterizerState.DepthClipEnable = TRUE;
    for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    scene_targets::declare(pd);   // direct, ambient, the puddle mask, motion
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (character)", hr); return false; }
    pd.VS = {vss->GetBufferPointer(), vss->GetBufferSize()};
    pd.PS = {nullptr, 0};
    pd.NumRenderTargets = 0;
    pd.RTVFormats[0] = pd.RTVFormats[1] = pd.RTVFormats[2] = pd.RTVFormats[3] = pd.RTVFormats[4] = DXGI_FORMAT_UNKNOWN;
    pd.RasterizerState.SlopeScaledDepthBias = 2.0f;
    pd.RasterizerState.DepthBiasClamp = 0.002f;
    hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&shadow_pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (character shadow)", hr); return false; }
    // A local light's faces: the same, with a pixel shader that clears the
    // body round the flame (the carried torch).
    ComPtr<ID3DBlob> vsl, psl;
    if (!compile_shader(kCharacterShader, "vs_character_light_shadow", "vs_5_1", vsl, error)) return false;
    if (!compile_shader(kCharacterShader, "ps_character_light_shadow", "ps_5_1", psl, error)) return false;
    pd.VS = {vsl->GetBufferPointer(), vsl->GetBufferSize()};
    pd.PS = {psl->GetBufferPointer(), psl->GetBufferSize()};
    hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&light_shadow_pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (character light shadow)", hr); return false; }

    return true;
}

int CharacterRenderer::add_model(const CharacterModel& m, std::string& error) {
    if (!pipes_ || !device_ || !queue_) { error = "the character pipelines are not up"; return -1; }
    if (m.joints.empty() || m.joints.size() > kMaxJoints - 1 || m.vertices.empty()) {
        error = "a model with no joints, too many or no vertices";
        return -1;
    }
    Mesh me;
    const UINT64 vbytes = m.vertices.size() * sizeof(CharacterVertex), ibytes = m.indices.size() * 4;
    me.vb = buffer(device_, vbytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    me.ib = buffer(device_, ibytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ComPtr<ID3D12Resource> up = buffer(device_, vbytes + ibytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!me.vb || !me.ib || !up) { error = "procedural model buffers"; return -1; }
    uint8_t* base = nullptr;
    up->Map(0, nullptr, reinterpret_cast<void**>(&base));
    std::memcpy(base, m.vertices.data(), size_t(vbytes));
    std::memcpy(base + vbytes, m.indices.data(), size_t(ibytes));
    up->Unmap(0, nullptr);
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    HRESULT hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (SUCCEEDED(hr)) hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));
    if (SUCCEEDED(hr)) hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) { error = hr_text("procedural model upload", hr); return -1; }
    cmd->CopyBufferRegion(me.vb.Get(), 0, up.Get(), 0, vbytes);
    cmd->CopyBufferRegion(me.ib.Get(), 0, up.Get(), vbytes, ibytes);
    D3D12_RESOURCE_BARRIER b[2] = {};
    ID3D12Resource* res[2] = {me.vb.Get(), me.ib.Get()};
    const D3D12_RESOURCE_STATES after[2] = {D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,
                                            D3D12_RESOURCE_STATE_INDEX_BUFFER};
    for (int k = 0; k < 2; ++k) {
        b[k].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[k].Transition.pResource = res[k];
        b[k].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b[k].Transition.StateAfter = after[k];
        b[k].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    }
    cmd->ResourceBarrier(2, b);
    cmd->Close();
    ID3D12CommandList* lists[] = {cmd.Get()};
    queue_->ExecuteCommandLists(1, lists);
    queue_->Signal(fence.Get(), 1);
    if (fence->GetCompletedValue() < 1) {
        HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(1, ev);
        WaitForSingleObject(ev, INFINITE);
        CloseHandle(ev);
    }
    me.vbv.BufferLocation = me.vb->GetGPUVirtualAddress();
    me.vbv.SizeInBytes = UINT(vbytes);
    me.vbv.StrideInBytes = sizeof(CharacterVertex);
    me.ibv.BufferLocation = me.ib->GetGPUVirtualAddress();
    me.ibv.SizeInBytes = UINT(ibytes);
    me.ibv.Format = DXGI_FORMAT_R32_UINT;
    me.indices = UINT(m.indices.size());
    me.bald = m.bald ? m.bald : me.indices;
    me.joints = m.joints.size();
    me.height = m.height;
    for (const CharacterVertex& v : m.vertices)
        me.reach = (std::max)(me.reach, std::sqrt(v.pos[0] * v.pos[0] + v.pos[1] * v.pos[1] + v.pos[2] * v.pos[2]));
    meshes_.push_back(me);
    return int(meshes_.size()) - 1;
}

int CharacterRenderer::dressed_body(const std::vector<uint8_t>& hide, std::string& error) {
    if (!ready_ || hide.size() != model_.indices.size() / 3) { error = "no body to dress"; return -1; }
    CharacterModel m;
    m.joints = model_.joints;
    m.vertices = model_.vertices;
    m.height = model_.height;
    for (size_t t = 0; t < hide.size(); ++t) {
        if (t * 3 == meshes_[0].bald) m.bald = uint32_t(m.indices.size());
        if (!hide[t]) m.indices.insert(m.indices.end(), model_.indices.begin() + std::ptrdiff_t(t * 3), model_.indices.begin() + std::ptrdiff_t(t * 3 + 3));
    }
    return add_model(m, error);
}

void CharacterRenderer::set_held(int model, const float* socket) { hold(0, model, socket); }
void CharacterRenderer::set_shield(int model, const float* place) { hold(1, model, place); }
void CharacterRenderer::set_bow(int model, const float* place, const float* nock) { hold(2, model, place); hold(3, model, nock); }
void CharacterRenderer::hold(int k, int model, const float* socket) {
    const bool ok = visible_ && socket && model > 0 && size_t(model) < meshes_.size() &&
                    meshes_[size_t(model)].indices > 0 && model_.joints.size() <= kNockBone;
    held_model_[k] = ok ? model : -1;
    if (!ok) return;
    std::memcpy(held_m_[k], socket, sizeof held_m_[k]);
    // The item reaches past the joints' sphere: an axe held out is most of a
    // metre past the fist, and the local lights' cached faces key on the
    // bound (decision 6). The matrix carries the body's scale.
    const float sc = std::sqrt(socket[0] * socket[0] + socket[4] * socket[4] + socket[8] * socket[8]);
    const float o[3] = {socket[3], socket[7], socket[11]};
    const float dx = o[0] - bound_c_[0], dy = o[1] - bound_c_[1], dz = o[2] - bound_c_[2];
    const float need = std::sqrt(dx * dx + dy * dy + dz * dz) + sc * meshes_[size_t(model)].reach + 0.05f;
    bound_r_ = (std::max)(bound_r_, need);
}

void CharacterRenderer::set_pose(const std::vector<float>& bones, bool visible) {
    pose_ = bones;
    visible_ = visible && ready_ && pose_.size() == model_.joints.size() * 12;
    if (!visible_) return;
    // Every joint where this pose puts it: its skinning matrix times its
    // rest position. Their box, padded for flesh past the joints (the top
    // of the head, the fingertips), is the body's bound.
    const size_t nj = model_.joints.size();
    joints_.resize(nj * 3);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (size_t j = 0; j < nj; ++j) {
        const float* m = &pose_[j * 12];
        const float* r = model_.joints[j].rest_p;
        for (int k = 0; k < 3; ++k) {
            const float* row = m + k * 4;
            const float p = row[0] * r[0] + row[1] * r[1] + row[2] * r[2] + row[3];
            joints_[j * 3 + k] = p;
            lo[k] = (std::min)(lo[k], p);
            hi[k] = (std::max)(hi[k], p);
        }
    }
    float r2 = 0.0f;
    for (int k = 0; k < 3; ++k) {
        bound_c_[k] = 0.5f * (lo[k] + hi[k]);
        r2 += (hi[k] - bound_c_[k]) * (hi[k] - bound_c_[k]);
    }
    bound_r_ = std::sqrt(r2) + 0.3f;
    // A new serial when any joint has moved 3 mm from the pose the last
    // serial stood for: what the local lights' cached faces key on.
    bool moved = committed_.size() != joints_.size();
    for (size_t i = 0; !moved && i < nj; ++i) {
        const float dx = joints_[i * 3] - committed_[i * 3], dy = joints_[i * 3 + 1] - committed_[i * 3 + 1],
                    dz = joints_[i * 3 + 2] - committed_[i * 3 + 2];
        moved = dx * dx + dy * dy + dz * dz > 9e-6f;
    }
    if (moved) {
        committed_ = joints_;
        ++pose_serial_;
    }
}

bool CharacterRenderer::bounds(float c[3], float& r) const {
    if (!visible_) return false;
    for (int k = 0; k < 3; ++k) c[k] = bound_c_[k];
    r = bound_r_;
    return true;
}

void CharacterRenderer::set_creatures(const std::vector<float>& bones, const std::vector<float>& tints,
                                      const std::vector<int>& models, size_t n, const std::vector<float>* fades,
                                      const std::vector<uint64_t>* ids) {
    if (n > kMaxBodies - 1) n = kMaxBodies - 1;
    if (!pipes_ || tints.size() < n * 3 || models.size() < n) n = 0;
    // Each body's block of `bones` is its own model's joints, in order.
    creature_off_.clear();
    creature_models_.clear();
    size_t off = 0;
    size_t k = 0;
    for (; k < n; ++k) {
        const int mi = models[k];
        if (mi < 0 || size_t(mi) >= meshes_.size() || meshes_[size_t(mi)].joints == 0) break;
        const size_t per = meshes_[size_t(mi)].joints * 12;
        if (off + per > bones.size()) break;
        creature_off_.push_back(off);
        creature_models_.push_back(mi);
        off += per;
    }
    creature_n_ = k;
    creature_grooms_.clear();
    creature_pelts_.clear();
    creature_held_.clear();
    dress_.clear();
    creature_bones_.assign(bones.begin(), bones.begin() + std::ptrdiff_t(off));
    creature_tints_.assign(tints.begin(), tints.begin() + std::ptrdiff_t(k * 3));
    creature_fades_.assign(k, 0.0f);
    creature_ids_.assign(k, 0);
    if (ids)
        for (size_t i = 0; i < k && i < ids->size(); ++i) creature_ids_[i] = (*ids)[i];
    if (fades)
        for (size_t i = 0; i < k && i < fades->size(); ++i) creature_fades_[i] = (*fades)[i];
}

void CharacterRenderer::set_creature_held(const std::vector<int>& models, const std::vector<float>& sockets) {
    creature_held_ = models;
    creature_sockets_ = sockets;
    creature_sockets_.resize(creature_held_.size() * 12, 0.0f);
    for (size_t i = 0; i < creature_held_.size(); ++i) {
        const int h = creature_held_[i];
        if (i >= creature_n_ || h <= 0 || size_t(h) >= meshes_.size() || meshes_[size_t(creature_models_[i])].joints > kHeldBone)
            creature_held_[i] = -1;
    }
}

void CharacterRenderer::set_creature_dress(const std::vector<Dress>& d) {
    dress_.assign(d.begin(), d.begin() + std::ptrdiff_t((std::min)(d.size(), creature_n_)));
    for (size_t i = 0; i < dress_.size(); ++i)
        for (int& h : dress_[i].held)
            if (h <= 0 || size_t(h) >= meshes_.size() || meshes_[size_t(h)].indices == 0 || meshes_[size_t(creature_models_[i])].joints > kNockBone) h = -1;
}

bool CharacterRenderer::creature_near(const float p[3], float r) const {
    for (size_t i = 0; i < creature_n_; ++i) {
        const float* m = &creature_bones_[creature_off_[i]];   // joint 0's rows: its translation in [3], [7], [11]
        const float dx = m[3] - p[0], dy = m[7] - p[1], dz = m[11] - p[2];
        if (dx * dx + dy * dy + dz * dz < r * r) return true;
    }
    return false;
}

void CharacterRenderer::hair_bodies(std::vector<HairSystem::Body>& out) const {
    out.clear();
    auto add = [&](UINT b, uint64_t id, int groom, const float* bones, size_t joints) {
        HairSystem::Body h;
        h.id = id;
        h.groom = groom;
        h.bones = bones;
        h.joints = joints;
        if (room_[b][4] != 0.0f || room_[b][5] != 0.0f || room_[b][6] != 0.0f) {
            std::memcpy(h.room, room_[b], sizeof h.room);
            std::memcpy(h.lamp, room_[b] + 4, sizeof h.lamp);
        }
        out.push_back(h);
    };
    if (visible_ && player_groom_ >= 0) add(0, kPlayerHairId, player_groom_, pose_.data(), model_.joints.size());
    for (size_t i = 0; i < creature_n_ && i < creature_grooms_.size(); ++i)
        if (creature_grooms_[i] >= 0 && i < creature_ids_.size() && creature_ids_[i] != 0)
            add(UINT(i + 1), hair_id(creature_ids_[i]), creature_grooms_[i], &creature_bones_[creature_off_[i]],
                meshes_[size_t(creature_models_[i])].joints);
    for (size_t i = 0; i < creature_n_ && i < creature_pelts_.size(); ++i)
        if (creature_pelts_[i] >= 0 && i < creature_ids_.size() && creature_ids_[i] != 0)
            add(UINT(i + 1), hair_id(creature_ids_[i]) + 1u, creature_pelts_[i], &creature_bones_[creature_off_[i]],
                meshes_[size_t(creature_models_[i])].joints);
}

void CharacterRenderer::strands_on(const HairSystem& hair, const std::vector<uint32_t>& rgb) {
    std::memset(strand_rgb_, 0, sizeof strand_rgb_);
    auto colour = [&](int g) { return (g >= 0 && size_t(g) < rgb.size() ? rgb[size_t(g)] : 0u) | 1u; };
    if (visible_ && player_groom_ >= 0 && hair.wearing(kPlayerHairId)) strand_rgb_[0] = colour(player_groom_);
    for (size_t i = 0; i < creature_n_ && i < creature_grooms_.size() && i < creature_ids_.size(); ++i)
        if (creature_grooms_[i] >= 0 && creature_ids_[i] != 0 && hair.wearing(hair_id(creature_ids_[i])))
            strand_rgb_[i + 1] = colour(creature_grooms_[i]);
}

void CharacterRenderer::prepare(UINT frame) {
    std::memset(room_, 0, sizeof room_);   // set_body_light's for this frame come after
    drawn_[frame] = false;
    bodies_[frame] = 0;
    if (!pipes_) return;
    const size_t block = size_t(kBlockRecords) * 12;
    // Block 0 is the player's, drawn or not; creatures from block 1.
    // `prev` is the same body's joints last frame (motion vectors): the
    // second half of its block. A body new this frame, or one that jumped
    // more than kTeleport (a respawn, a thaw), takes this frame's, and so
    // moves only with the camera.
    auto write = [&](UINT b, const float* bones, size_t per, const float tint[3], float fade = 0.0f,
                     const std::vector<float>* prev = nullptr) {
        float* dst = bones_cpu_[frame] + size_t(b) * block;
        std::memcpy(dst, bones, per * sizeof(float));
        const float* last = bones;
        if (prev && prev->size() == per && per >= 12) {
            const float* q = prev->data();
            const float dx = q[3] - bones[3], dy = q[7] - bones[7], dz = q[11] - bones[11];
            const float kTeleport = 4.0f;
            if (dx * dx + dy * dy + dz * dz < kTeleport * kTeleport) last = q;
        }
        std::memcpy(dst + size_t(kMaxJoints) * 12, last, per * sizeof(float));
        float* t = dst + size_t(kMaxJoints - 1) * 12;
        t[0] = tint[0]; t[1] = tint[1]; t[2] = tint[2];
        // The open air's light until set_body_light says otherwise: all of
        // the sky and bounce, no lamp.
        t[3] = 1.0f;
        t[4] = t[5] = t[6] = 0.0f;
        t[7] = float(strand_rgb_[b] & 0xFFFFFFu);   // r1.w: strand hair's colour under it, 0 none
        t[8] = t[10] = 0.0f;
        t[9] = 1.0f;
        t[11] = fade;      // r2.w: the share of its pixels thrown away
    };
    const float white[3] = {1.0f, 1.0f, 1.0f};
    for (int& d : held_draw_[frame]) d = -1;
    if (visible_) {
        write(0, pose_.data(), model_.joints.size() * 12, white, 0.0f, &prev_pose_);
        drawn_[frame] = true;
        prev_pose_ = pose_;
        // What the hand holds: its record this frame, and last frame's in the
        // block's second half (motion vectors), or this frame's when it was
        // not held then or has jumped.
        for (int k = 0; k < kHolds; ++k) {
            if (held_model_[k] < 0) { prev_held_ok_[k] = false; continue; }
            float* dst = bones_cpu_[frame];
            const float* now = held_m_[k];
            float* was = prev_held_[k];
            std::memcpy(dst + size_t(held_bone(k)) * 12, now, sizeof held_m_[k]);
            const float* last = now;
            if (prev_held_ok_[k]) {
                const float dx = was[3] - now[3], dy = was[7] - now[7], dz = was[11] - now[11];
                if (dx * dx + dy * dy + dz * dz < 16.0f) last = was;
            }
            std::memcpy(dst + size_t(kMaxJoints + held_bone(k)) * 12, last, sizeof held_m_[k]);
            std::memcpy(was, now, sizeof held_m_[k]);
            prev_held_ok_[k] = true;
            held_draw_[frame][k] = held_model_[k];
        }
    } else {
        prev_pose_.clear();
        for (bool& ok : prev_held_ok_) ok = false;
    }
    std::unordered_map<uint64_t, std::vector<float>> seen, sockets;
    std::unordered_map<uint64_t, WasHeld> dressed;
    held_model_of_[frame][0] = 0;
    for (size_t i = 0; i < creature_n_; ++i) {
        const size_t per = meshes_[size_t(creature_models_[i])].joints * 12;
        const float* cur = &creature_bones_[creature_off_[i]];
        const uint64_t id = i < creature_ids_.size() ? creature_ids_[i] : 0;
        const std::vector<float>* prev = nullptr;
        if (id != 0) {
            const auto it = prev_creature_.find(id);
            if (it != prev_creature_.end()) prev = &it->second;
            seen[id].assign(cur, cur + per);
        }
        write(UINT(i + 1), cur, per, &creature_tints_[i * 3],
              i < creature_fades_.size() ? creature_fades_[i] : 0.0f, prev);
        body_model_[frame][i + 1] = creature_models_[i];
        const int h = i < creature_held_.size() ? creature_held_[i] : -1;
        held_model_of_[frame][i + 1] = h > 0 ? h : 0;
        if (h > 0) {
            float* dst = bones_cpu_[frame] + (i + 1) * block;
            const float* now = &creature_sockets_[i * 12];
            const float* last = now;
            const auto it = prev_sockets_.find(id);
            if (id != 0 && it != prev_sockets_.end()) {
                const float* q = it->second.data();
                const float dx = q[3] - now[3], dy = q[7] - now[7], dz = q[11] - now[11];
                if (dx * dx + dy * dy + dz * dz < 16.0f) last = q;
            }
            std::memcpy(dst + size_t(kHeldBone) * 12, now, 48);
            std::memcpy(dst + size_t(kMaxJoints + kHeldBone) * 12, last, 48);
            if (id != 0) sockets[id].assign(now, now + 12);
        }
        if (i >= dress_.size()) continue;
        const auto was = prev_dress_.find(id);
        WasHeld keep = {};
        for (int k = 0; k < kHolds; ++k) {
            if (dress_[i].held[k] < 0) continue;
            float* dst = bones_cpu_[frame] + (i + 1) * block;
            const float* now = dress_[i].place[k];
            const float* last = now;
            if (id != 0 && was != prev_dress_.end() && was->second.ok[k]) {
                const float* q = was->second.m[k];
                const float dx = q[3] - now[3], dy = q[7] - now[7], dz = q[11] - now[11];
                if (dx * dx + dy * dy + dz * dz < 16.0f) last = q;
            }
            std::memcpy(dst + size_t(held_bone(k)) * 12, now, 48);
            std::memcpy(dst + size_t(kMaxJoints + held_bone(k)) * 12, last, 48);
            keep.ok[k] = true;
            std::memcpy(keep.m[k], now, 48);
        }
        if (id != 0) dressed[id] = keep;
    }
    prev_dress_.swap(dressed);
    prev_creature_.swap(seen);
    prev_sockets_.swap(sockets);
    body_model_[frame][0] = 0;
    bodies_[frame] = UINT(creature_n_ + 1);
}

bool CharacterRenderer::body_point(UINT frame, UINT b, float out[3]) const {
    if (b == 0) {
        if (!drawn_[frame]) return false;
        // The skinned joints' bounding sphere: the middle of the body,
        // wherever the animation has put it.
        for (int k = 0; k < 3; ++k) out[k] = bound_c_[k];
        return true;
    }
    const size_t i = size_t(b) - 1;
    if (b >= bodies_[frame] || i >= creature_n_) return false;
    const float* m = &creature_bones_[creature_off_[i]];   // joint 0's translation: the feet
    const float h = meshes_[size_t(creature_models_[i])].height;
    out[0] = m[3];
    out[1] = m[7] + (h > 0.0f ? h * 0.55f : 1.0f);
    out[2] = m[11];
    return true;
}

void CharacterRenderer::set_body_light(UINT frame, UINT b, float open, const float emit[3], const float dir[3]) {
    if (!pipes_ || b >= bodies_[frame]) return;
    float* t = bones_cpu_[frame] + size_t(b) * size_t(kBlockRecords) * 12 + size_t(kMaxJoints - 1) * 12;
    const float keep[7] = {open, emit[0], emit[1], emit[2], dir[0], dir[1], dir[2]};
    std::memcpy(room_[b], keep, sizeof keep);
    t[3] = open;
    t[4] = emit[0];
    t[5] = emit[1];
    t[6] = emit[2];
    t[8] = dir[0];
    t[9] = dir[1];
    t[10] = dir[2];
}

void CharacterRenderer::bind(ID3D12GraphicsCommandList* cmd) {
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

// Every body this frame: the player's block if it is drawn, then each
// creature's, root SRV t0 moved to the block.
void CharacterRenderer::draw_bodies(ID3D12GraphicsCommandList* cmd, UINT frame) {
    const D3D12_GPU_VIRTUAL_ADDRESS base = bones_[frame]->GetGPUVirtualAddress();
    const UINT64 stride = UINT64(kBlockRecords) * 48;
    int bound = -1;
    for (UINT b = drawn_[frame] ? 0u : 1u; b < bodies_[frame]; ++b) {
        const int mi = b == 0 && dressed_ > 0 ? dressed_ : body_model_[frame][b];
        if (mi < 0 || size_t(mi) >= meshes_.size() || meshes_[size_t(mi)].indices == 0) continue;
        const Mesh& me = meshes_[size_t(mi)];
        if (mi != bound) {
            cmd->IASetVertexBuffers(0, 1, &me.vbv);
            cmd->IASetIndexBuffer(&me.ibv);
            bound = mi;
        }
        cmd->SetGraphicsRootShaderResourceView(1, base + stride * b);
        cmd->DrawIndexedInstanced(strand_rgb_[b] ? me.bald : me.indices, 1, 0, 0, 0);
        const Dress* dress = b > 0 && size_t(b - 1) < dress_.size() ? &dress_[b - 1] : nullptr;
        const std::vector<int>* worn = b == 0 ? &worn_ : dress ? &dress->worn : nullptr;
        for (size_t k = 0; worn && k < worn->size(); ++k) {
            const int wi = (*worn)[k];
            if (wi <= 0 || size_t(wi) >= meshes_.size() || meshes_[size_t(wi)].joints != me.joints) continue;
            const Mesh& w = meshes_[size_t(wi)];
            cmd->IASetVertexBuffers(0, 1, &w.vbv);
            cmd->IASetIndexBuffer(&w.ibv);
            bound = wi;
            cmd->DrawIndexedInstanced(w.indices, 1, 0, 0, 0);
        }
        // What the hand holds, with the same block bound (ADR-025).
        for (int k = 0; k < (b == 0 || dress ? kHolds - 1 : 1); ++k) {
            const int hm = b == 0 ? held_draw_[frame][k] : dress ? dress->held[k] : (held_model_of_[frame][b] > 0 ? held_model_of_[frame][b] : -1);
            if (hm < 0 || size_t(hm) >= meshes_.size()) continue;
            const Mesh& hmesh = meshes_[size_t(hm)];
            cmd->IASetVertexBuffers(0, 1, &hmesh.vbv);
            cmd->IASetIndexBuffer(&hmesh.ibv);
            bound = hm;
            cmd->DrawIndexedInstanced(hmesh.indices, 1, 0, 0, 0);
        }
    }
}

void CharacterRenderer::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!pipes_ || (!drawn_[frame] && bodies_[frame] <= 1)) return;
    cmd->SetPipelineState(pso_.Get());
    bind(cmd);
    draw_bodies(cmd, frame);
}

void CharacterRenderer::record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!pipes_ || (!drawn_[frame] && bodies_[frame] <= 1)) return;
    cmd->SetPipelineState(shadow_pso_.Get());
    bind(cmd);
    draw_bodies(cmd, frame);
}

void CharacterRenderer::record_light_shadow(ID3D12GraphicsCommandList* cmd, UINT frame, const float light_pos[3],
                                            float clear) {
    if (!pipes_ || (!drawn_[frame] && bodies_[frame] <= 1)) return;
    // MeshConstants: cam_pos at 16, far_plane at 19 -- the light and the
    // clear radius for ps_character_light_shadow. The next face sets the
    // whole block again.
    const float c[4] = {light_pos[0], light_pos[1], light_pos[2], clear};
    cmd->SetGraphicsRoot32BitConstants(0, 4, c, 16);
    cmd->SetPipelineState(light_shadow_pso_.Get());
    bind(cmd);
    draw_bodies(cmd, frame);
}

}  // namespace engine

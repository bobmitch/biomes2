#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/props/drops.h"
#include "engine/physics/physics_world.h"
#include "engine/render/shader_compile.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const char* kShader = "engine/render/shaders/drops.hlsl";
const float kDefaultTint[3] = {0.42f, 0.29f, 0.17f};   // wood, sRGB as typed

std::string hr_text(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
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
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

void frustum_planes(const float m[16], float p[6][4]) {
    for (int i = 0; i < 4; ++i) {
        p[0][i] = m[i * 4 + 3] + m[i * 4 + 0];
        p[1][i] = m[i * 4 + 3] - m[i * 4 + 0];
        p[2][i] = m[i * 4 + 3] + m[i * 4 + 1];
        p[3][i] = m[i * 4 + 3] - m[i * 4 + 1];
        p[4][i] = m[i * 4 + 2];
        p[5][i] = m[i * 4 + 3] - m[i * 4 + 2];
    }
    for (int k = 0; k < 6; ++k) {
        const float n = std::sqrt(p[k][0] * p[k][0] + p[k][1] * p[k][1] + p[k][2] * p[k][2]);
        if (n > 0.0f) for (int i = 0; i < 4; ++i) p[k][i] /= n;
    }
}

const double kDay = 86400.0;

}  // namespace

// A bundle: three short logs in a heap, in a unit box one across and with
// its base at y = 0. "Nothing new is modelled" is the felled pieces' own
// rule and this is the same bargain -- a drop is recognisably firewood from
// three cylinders, and the tint is what says which material it is.
void Drops::build_model(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const int kSides = 12;
    const float kPi = 3.14159265f;
    const float r = 0.13f;
    // Each log lies along x. Two side by side, one across the top.
    const float logs[3][4] = {
        // cy,   cz,    yaw (about y, radians), length
        {0.13f, -0.15f, 0.00f, 0.98f},
        {0.13f,  0.15f, 0.06f, 0.92f},
        {0.37f,  0.01f, -0.22f, 0.86f},
    };
    for (int l = 0; l < 3; ++l) {
        const float cy = logs[l][0], cz = logs[l][1], yaw = logs[l][2], len = logs[l][3];
        const float cs = std::cos(yaw), sn = std::sin(yaw);
        auto place = [&](float x, float y, float z, float out[3]) {
            // turn about y, then move into the heap
            out[0] = x * cs - z * sn;
            out[1] = y + cy;
            out[2] = x * sn + z * cs + cz;
        };
        const uint32_t base = uint32_t(v.size());
        for (int s = 0; s < kSides; ++s) {
            const float a = 2.0f * kPi * float(s) / float(kSides);
            const float ny = std::cos(a), nz = std::sin(a);
            for (int e = 0; e < 2; ++e) {
                const float x = (e ? 0.5f : -0.5f) * len;
                Vertex vx = {};
                place(x, ny * r, nz * r, vx.pos);
                float n0[3];
                place(0.0f, ny, nz, n0);
                vx.nrm[0] = n0[0];
                vx.nrm[1] = n0[1] - cy;
                vx.nrm[2] = n0[2] - cz;
                v.push_back(vx);
            }
        }
        for (int s = 0; s < kSides; ++s) {
            const uint32_t a0 = base + uint32_t(s) * 2, a1 = a0 + 1;
            const uint32_t b0 = base + uint32_t((s + 1) % kSides) * 2, b1 = b0 + 1;
            idx.push_back(a0); idx.push_back(b0); idx.push_back(a1);
            idx.push_back(a1); idx.push_back(b0); idx.push_back(b1);
        }
        // The cut ends: a disc each, which is what makes a round of
        // firewood read as cut rather than as a pebble.
        for (int e = 0; e < 2; ++e) {
            const float x = (e ? 0.5f : -0.5f) * len;
            const uint32_t centre = uint32_t(v.size());
            Vertex c = {};
            place(x, 0.0f, 0.0f, c.pos);
            float ax[3];
            place(e ? 1.0f : -1.0f, 0.0f, 0.0f, ax);
            float o[3];
            place(0.0f, 0.0f, 0.0f, o);
            for (int k = 0; k < 3; ++k) c.nrm[k] = ax[k] - o[k];
            v.push_back(c);
            for (int s = 0; s < kSides; ++s) {
                const float a = 2.0f * kPi * float(s) / float(kSides);
                Vertex vx = c;
                place(x, std::cos(a) * r, std::sin(a) * r, vx.pos);
                v.push_back(vx);
            }
            for (int s = 0; s < kSides; ++s) {
                const uint32_t p0 = centre + 1 + uint32_t(s);
                const uint32_t p1 = centre + 1 + uint32_t((s + 1) % kSides);
                if (e) { idx.push_back(centre); idx.push_back(p0); idx.push_back(p1); }
                else   { idx.push_back(centre); idx.push_back(p1); idx.push_back(p0); }
            }
        }
    }
}

// A branch: one crooked stick a unit long along x, lying on the ground with
// its base at y = 0, thick at its broken butt (-x), and two twigs off it.
// Drawn at kBranchLength. The forage layer's fallen branch, near enough, in
// this layer's plainer vertex (no uv, the item's own tint).
void Drops::build_branch(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float kPi = 3.14159265f;
    const int kSides = 7;
    auto tube = [&](const float (*path)[3], int n, float r0, float r1, bool cap) {
        const uint32_t base = uint32_t(v.size());
        for (int k = 0; k < n; ++k) {
            const int a = k > 0 ? k - 1 : 0, b = k + 1 < n ? k + 1 : n - 1;
            float t[3] = {path[b][0] - path[a][0], path[b][1] - path[a][1], path[b][2] - path[a][2]};
            const float tl = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
            for (int q = 0; q < 3; ++q) t[q] /= tl;
            // A frame round the tangent: one side level, one up-ish.
            float s1[3] = {-t[2], 0.0f, t[0]};
            float sl = std::sqrt(s1[0] * s1[0] + s1[2] * s1[2]);
            if (sl < 1e-4f) { s1[0] = 1.0f; s1[2] = 0.0f; sl = 1.0f; }
            s1[0] /= sl; s1[2] /= sl;
            const float s2[3] = {t[1] * s1[2] - t[2] * s1[1], t[2] * s1[0] - t[0] * s1[2], t[0] * s1[1] - t[1] * s1[0]};
            const float r = r0 + (r1 - r0) * float(k) / float(n - 1);
            for (int s = 0; s < kSides; ++s) {
                const float ang = 2.0f * kPi * float(s) / float(kSides);
                const float c = std::cos(ang), sn = std::sin(ang);
                Vertex x = {};
                for (int q = 0; q < 3; ++q) {
                    x.nrm[q] = s1[q] * c + s2[q] * sn;
                    x.pos[q] = path[k][q] + x.nrm[q] * r;
                }
                v.push_back(x);
            }
        }
        for (int k = 0; k + 1 < n; ++k)
            for (int s = 0; s < kSides; ++s) {
                const uint32_t a0 = base + uint32_t(k * kSides + s), a1 = base + uint32_t(k * kSides + (s + 1) % kSides);
                const uint32_t b0 = a0 + kSides, b1 = a1 + kSides;
                idx.push_back(a0); idx.push_back(b0); idx.push_back(b1);
                idx.push_back(a0); idx.push_back(b1); idx.push_back(a1);
            }
        if (!cap) return;
        // The broken butt: a disc, so it reads as snapped off rather than tapering away.
        const uint32_t centre = uint32_t(v.size());
        Vertex c = {};
        for (int q = 0; q < 3; ++q) c.pos[q] = path[0][q];
        c.nrm[0] = -1.0f;
        v.push_back(c);
        for (int s = 0; s < kSides; ++s) {
            idx.push_back(centre);
            idx.push_back(base + uint32_t((s + 1) % kSides));
            idx.push_back(base + uint32_t(s));
        }
    };
    const float r0 = 0.024f, r1 = 0.009f;   // 2.6 cm at the butt at 1.1 m: the fallen branch's own
    const int N = 9;
    float main_path[N][3];
    for (int k = 0; k < N; ++k) {
        const float f = float(k) / float(N - 1);
        main_path[k][0] = -0.5f + f;
        main_path[k][1] = r0 + (r1 - r0) * f;                       // lying on the ground
        main_path[k][2] = 0.05f * std::sin(f * 5.2f) - 0.02f * f;   // crooked
    }
    tube(main_path, N, r0, r1, true);
    // Two twigs off it, flat on the ground, one to each side.
    const float twig[2][4] = {{0.38f, 1.0f, 0.18f, 0.7f}, {0.62f, -1.0f, 0.13f, 0.5f}};
    for (int w = 0; w < 2; ++w) {
        const float f = twig[w][0];
        const int k = int(f * float(N - 1));
        float tp[4][3];
        for (int q = 0; q < 4; ++q) {
            const float u = float(q) / 3.0f;
            tp[q][0] = main_path[k][0] + twig[w][2] * u * twig[w][3];
            tp[q][1] = main_path[k][1] + 0.01f * u;
            tp[q][2] = main_path[k][2] + twig[w][1] * twig[w][2] * u;
        }
        tube(tp, 4, 0.006f, 0.002f, false);
    }
}

bool Drops::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
                 std::string& error) {
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    build_model(verts, idx);
    index_count_ = uint32_t(idx.size());
    branch_first_ = uint32_t(idx.size());
    build_branch(verts, idx);
    branch_count_ = uint32_t(idx.size()) - branch_first_;

    const UINT64 vbytes = verts.size() * sizeof(Vertex), ibytes = idx.size() * 4;
    vb_ = buffer(device, vbytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ib_ = buffer(device, ibytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ComPtr<ID3D12Resource> up = buffer(device, vbytes + ibytes, D3D12_HEAP_TYPE_UPLOAD,
                                       D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!vb_ || !ib_ || !up) { error = "drop mesh buffers"; return false; }
    {
        uint8_t* p = nullptr;
        up->Map(0, nullptr, reinterpret_cast<void**>(&p));
        std::memcpy(p, verts.data(), size_t(vbytes));
        std::memcpy(p + vbytes, idx.data(), size_t(ibytes));
        up->Unmap(0, nullptr);
        ComPtr<ID3D12CommandAllocator> alloc;
        ComPtr<ID3D12GraphicsCommandList> cmd;
        ComPtr<ID3D12Fence> fence;
        HRESULT hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
        if (SUCCEEDED(hr)) hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(),
                                                          nullptr, IID_PPV_ARGS(&cmd));
        if (SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (FAILED(hr)) { error = hr_text("drop upload setup", hr); return false; }
        cmd->CopyBufferRegion(vb_.Get(), 0, up.Get(), 0, vbytes);
        cmd->CopyBufferRegion(ib_.Get(), 0, up.Get(), vbytes, ibytes);
        D3D12_RESOURCE_BARRIER b[2] = {};
        for (int k = 0; k < 2; ++k) {
            b[k].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b[k].Transition.pResource = k == 0 ? vb_.Get() : ib_.Get();
            b[k].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            b[k].Transition.StateAfter = k == 0 ? D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER
                                                : D3D12_RESOURCE_STATE_INDEX_BUFFER;
            b[k].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        }
        cmd->ResourceBarrier(2, b);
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
    }
    vbv_.BufferLocation = vb_->GetGPUVirtualAddress();
    vbv_.SizeInBytes = UINT(vbytes);
    vbv_.StrideInBytes = sizeof(Vertex);
    ibv_.BufferLocation = ib_->GetGPUVirtualAddress();
    ibv_.SizeInBytes = UINT(ibytes);
    ibv_.Format = DXGI_FORMAT_R32_UINT;

    for (UINT f = 0; f < kFrames; ++f) {
        inst_[f] = buffer(device, UINT64(kMaxDrawn) * sizeof(DropGpu), D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!inst_[f]) { error = "drop instance buffer"; return false; }
        inst_[f]->Map(0, nullptr, reinterpret_cast<void**>(&inst_cpu_[f]));
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kShader, "vs_drop", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kShader, "ps_drop", "ps_5_1", ps, error)) return false;
    const D3D12_INPUT_ELEMENT_DESC layout[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.InputLayout = {layout, 2};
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
    pd.NumRenderTargets = 3;   // direct, ambient, the puddle mask
    pd.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.RTVFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    const HRESULT hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso_));
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (drops)", hr); return false; }
    ready_ = true;
    return true;
}

void Drops::set_tint(const std::string& item, const float srgb[3]) {
    for (Tint& t : tints_)
        if (t.item == item) {
            for (int k = 0; k < 3; ++k) t.rgb[k] = srgb_to_linear(srgb[k]);
            return;
        }
    Tint t;
    t.item = item;
    for (int k = 0; k < 3; ++k) t.rgb[k] = srgb_to_linear(srgb[k]);
    tints_.push_back(t);
}

const float* Drops::tint_of(const std::string& item) const {
    for (const Tint& t : tints_)
        if (t.item == item) return t.rgb;
    static float fallback[3] = {srgb_to_linear(kDefaultTint[0]), srgb_to_linear(kDefaultTint[1]),
                                srgb_to_linear(kDefaultTint[2])};
    return fallback;
}

// Its collider: a STATIC capsule along the heap's own length. Static, not
// dynamic -- a bundle of firewood lying in a wood is scenery, and a drop
// that can be shoved is a drop that wakes up, drifts and needs a body for
// ever (the trap gaps.md records against the felled pieces).
void Drops::add_body(Drop& d) {
    if (!physics_ || d.body || d.shape != Shape::Bundle) return;
    const float yaw = 2.0f * std::atan2(d.rot[1], d.rot[3]);
    const float cs = std::cos(yaw), sn = std::sin(yaw);
    const float half = tune_.size * 0.3f, up = tune_.size * kBodyRadius;
    const float a[3] = {d.pos[0] - cs * half, d.pos[1] + up, d.pos[2] - sn * half};
    const float b[3] = {d.pos[0] + cs * half, d.pos[1] + up, d.pos[2] + sn * half};
    d.body = physics_->add_static_capsule(a, b, tune_.size * kBodyRadius);
}

uint32_t Drops::add(const std::string& item, int count, const float pos[3], double game_s, Shape shape) {
    if (count <= 0 || item.empty()) return 0;
    // Merge first: a wall of forty panels coming down must not leave forty
    // bodies, and two bundles of the same wood a hand's width apart are one
    // pile to anybody looking at them.
    const float m2 = tune_.merge_m * tune_.merge_m;
    for (Drop& d : d_) {
        if (shape != Shape::Bundle) break;   // a branch is one stick, never a pile
        if (d.going || d.item != item || d.shape != Shape::Bundle) continue;
        const float dx = d.pos[0] - pos[0], dy = d.pos[1] - pos[1], dz = d.pos[2] - pos[2];
        if (dx * dx + dy * dy + dz * dz > m2) continue;
        d.count += count;
        d.spawn_s = game_s;        // a pile kept topped up does not rot from the bottom
        return d.id;
    }
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = count;
    d.shape = shape;
    for (int k = 0; k < 3; ++k) d.pos[k] = pos[k];
    // SET DOWN ON THE GROUND, not dropped onto it. There is no falling
    // phase at all: a dynamic body would have to tumble, settle, be
    // levelled and then be swapped for this anyway, and every step of that
    // was a way for a heap of logs to come to rest standing on its ends.
    if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
    // A yaw of its own, from its id, so a row of them is not a row.
    const uint32_t h = d.id * 2654435761u;
    const float yaw = float(h & 0xFFFFu) / 65535.0f * 6.2831853f;
    d.rot[0] = 0.0f;
    d.rot[1] = std::sin(yaw * 0.5f);
    d.rot[2] = 0.0f;
    d.rot[3] = std::cos(yaw * 0.5f);
    add_body(d);
    d_.push_back(d);
    return d.id;
}

void Drops::update(float dt, double game_s) {
    const double gone_at = double(tune_.despawn_days) * kDay;
    // Nothing moves and nothing ticks: a drop is a pose, a count and a
    // static collider. All this does is notice the ones whose time is up.
    for (size_t i = 0; i < d_.size();) {
        Drop& d = d_[i];
        if (!d.going && game_s - d.spawn_s > gone_at) d.going = true;
        if (d.going) {
            d.fade -= dt / (tune_.fade_s > 0.0f ? tune_.fade_s : 1.0f);
            if (d.fade <= 0.0f) {
                if (d.body && physics_) physics_->remove_body(d.body);
                d_[i] = d_.back();
                d_.pop_back();
                continue;
            }
        }
        ++i;
    }
}

void Drops::clear() {
    if (physics_)
        for (Drop& d : d_)
            if (d.body) physics_->remove_body(d.body);
    d_.clear();
    next_id_ = 1;
}

bool Drops::aim(const float eye[3], const float dir[3], const float hand[3], float reach,
                float occluder, Pick& out) const {
    // THE REACH IS FROM THE HAND; THE RAY IS NOT CAPPED BY IT. In third
    // person the camera sits four metres behind the player, so a bundle a
    // metre from their hand is five metres along the ray -- capping the ray
    // at `reach` rejected every one of them, and the whole thing only
    // worked in first person. That read as "the player model is blocking
    // the raycast" and it is Forage::aim's shape that is right: gate on the
    // distance from the HAND, and on the terrain the ray met, never on how
    // far along the ray the thing is.
    bool found = false;
    float best = 1e30f;
    for (const Drop& d : d_) {
        if (d.going) continue;
        // Its middle: the pose is on the ground and the heap is about a
        // quarter of its own length tall; a branch lies flat, a stick long.
        const bool br = d.shape == Shape::Branch;
        const float r = br ? 0.35f : pick_radius();
        const float c[3] = {d.pos[0], d.pos[1] + (br ? 0.03f : tune_.size * 0.22f), d.pos[2]};
        const float hx = c[0] - hand[0], hy = c[1] - hand[1], hz = c[2] - hand[2];
        if (hx * hx + hy * hy + hz * hz > reach * reach) continue;
        const float ex = c[0] - eye[0], ey = c[1] - eye[1], ez = c[2] - eye[2];
        const float t = ex * dir[0] + ey * dir[1] + ez * dir[2];
        // A little past the ground the ray met: the bundle sits ON it.
        if (t <= 0.0f || (occluder > 0.0f && t > occluder + 0.5f)) continue;
        const float px = ex - dir[0] * t, py = ey - dir[1] * t, pz = ez - dir[2] * t;
        const float perp2 = px * px + py * py + pz * pz;
        if (perp2 > r * r) continue;
        // Nearest to the CROSSHAIR, not merely nearest along the ray, so
        // the one being looked at wins over one closer to the shoulder.
        const float score = t + 3.0f * std::sqrt(perp2);
        if (score >= best) continue;
        best = score;
        out.id = d.id;
        out.item = d.item;
        out.count = d.count;
        out.dist = t;
        out.branch = br;
        found = true;
    }
    return found;
}

int Drops::take(uint32_t id, int want) {
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (d.id != id || d.going) continue;
        const int give = want <= 0 || want >= d.count ? d.count : want;
        d.count -= give;
        if (d.count <= 0) {
            if (d.body && physics_) physics_->remove_body(d.body);
            d_[i] = d_.back();
            d_.pop_back();
        }
        return give;
    }
    return 0;
}

void Drops::prepare(UINT frame, const float cam[3], const float view_proj[16]) {
    counts_[frame] = 0;
    drawn_ = 0;
    if (!ready_ || d_.empty()) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    DropGpu* out = inst_cpu_[frame];
    UINT n = 0, nb = 0;
    // Bundles first, then branches: one draw each, the second's instances
    // following the first's.
    for (int pass = 0; pass < 2; ++pass) {
    const Shape want = pass == 0 ? Shape::Bundle : Shape::Branch;
    const float bound = want == Shape::Bundle ? tune_.size * 0.8f : kBranchLength * 0.6f;
    for (const Drop& d : d_) {
        if (n >= kMaxDrawn) break;
        if (d.shape != want) continue;
        const float dx = d.pos[0] - cam[0], dz = d.pos[2] - cam[2];
        if (dx * dx + dz * dz > (kDrawDist + 2.0f) * (kDrawDist + 2.0f)) continue;
        bool in = true;
        for (int p = 0; p < 6 && in; ++p)
            if (planes[p][0] * d.pos[0] + planes[p][1] * d.pos[1] + planes[p][2] * d.pos[2] +
                planes[p][3] < -bound) in = false;
        if (!in) continue;
        DropGpu g = {};
        for (int k = 0; k < 3; ++k) g.pos[k] = d.pos[k];
        g.scale = want == Shape::Bundle ? tune_.size : kBranchLength;
        for (int k = 0; k < 4; ++k) g.rot[k] = d.rot[k];
        const float* t = tint_of(d.item);
        for (int k = 0; k < 3; ++k) g.tint[k] = t[k];
        g.fade = d.fade;
        out[n++] = g;
        if (pass == 1) ++nb;
    }
    }
    counts_[frame] = n - nb;
    branches_[frame] = nb;
    drawn_ = n;
}

void Drops::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || counts_[frame] + branches_[frame] == 0) return;
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    if (counts_[frame]) {
        cmd->SetGraphicsRootShaderResourceView(1, va);
        cmd->DrawIndexedInstanced(index_count_, counts_[frame], 0, 0, 0);
    }
    if (branches_[frame]) {
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(counts_[frame]) * sizeof(DropGpu));
        cmd->DrawIndexedInstanced(branch_count_, branches_[frame], branch_first_, 0, 0);
    }
}

bool Drops::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    const char magic[8] = {'D', 'R', 'O', 'P', 'S', '0', '0', '2'};   // 002: a shape byte
    std::fwrite(magic, 1, 8, f);
    std::fwrite(&field_id, 8, 1, f);
    uint32_t n = 0;
    for (const Drop& d : d_) if (!d.going) ++n;
    std::fwrite(&n, 4, 1, f);
    for (const Drop& d : d_) {
        if (d.going) continue;
        const uint32_t len = uint32_t(d.item.size());
        std::fwrite(&len, 4, 1, f);
        std::fwrite(d.item.data(), 1, len, f);
        const int32_t c = d.count;
        std::fwrite(&c, 4, 1, f);
        std::fwrite(d.pos, 4, 3, f);
        std::fwrite(d.rot, 4, 4, f);
        std::fwrite(&d.spawn_s, 8, 1, f);
        const uint8_t shape = uint8_t(d.shape);
        std::fwrite(&shape, 1, 1, f);
    }
    std::fclose(f);
    return true;
}

bool Drops::load(const char* path, uint64_t field_id, std::string& error, bool& mismatch) {
    mismatch = false;
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("no ") + path; return false; }
    char magic[8] = {};
    uint64_t id = 0;
    uint32_t n = 0;
    if (std::fread(magic, 1, 8, f) != 8 ||
        (std::memcmp(magic, "DROPS001", 8) != 0 && std::memcmp(magic, "DROPS002", 8) != 0)) {
        std::fclose(f);
        error = std::string(path) + " is not a drops save";
        return false;
    }
    if (std::fread(&id, 8, 1, f) != 1 || std::fread(&n, 4, 1, f) != 1) {
        std::fclose(f);
        error = std::string(path) + " is truncated";
        return false;
    }
    if (id != field_id) {
        std::fclose(f);
        mismatch = true;
        error = std::string(path) + " belongs to another world";
        return false;
    }
    clear();
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t len = 0;
        if (std::fread(&len, 4, 1, f) != 1 || len > 128) break;
        std::string item(len, '\0');
        if (len && std::fread(&item[0], 1, len, f) != len) break;
        int32_t c = 0;
        Drop d;
        if (std::fread(&c, 4, 1, f) != 1) break;
        if (std::fread(d.pos, 4, 3, f) != 3) break;
        if (std::fread(d.rot, 4, 4, f) != 4) break;
        if (std::fread(&d.spawn_s, 8, 1, f) != 1) break;
        if (magic[7] == '2') {
            uint8_t shape = 0;
            if (std::fread(&shape, 1, 1, f) != 1) break;
            d.shape = shape == 1 ? Shape::Branch : Shape::Bundle;
        }
        d.id = next_id_++;
        d.item = item;
        d.count = c;
        // Exactly where it was set down, collider and all: no ground march
        // (the pose is the answer already) and no falling.
        add_body(d);
        d_.push_back(d);
    }
    std::fclose(f);
    return true;
}

}  // namespace engine

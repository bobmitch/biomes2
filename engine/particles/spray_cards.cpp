#include "engine/particles/spray_cards.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include <windows.h>

using Microsoft::WRL::ComPtr;

namespace engine {

namespace {

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed * 2654435761u + 12345u) {}
    float u() {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return float(s >> 8) / 16777216.0f;
    }
    float r(float a, float b) { return a + (b - a) * u(); }
    float n() {   // about a unit normal
        return (u() + u() + u() + u() - 2.0f) * 1.7320508f;
    }
};

uint32_t lattice(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 15; h *= 0x2c1b3c6du;
    h ^= h >> 12; h *= 0x297a2d39u;
    return h ^ (h >> 15);
}

float value(float x, float y, uint32_t seed) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - float(ix), fy = y - float(iy);
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    auto at = [&](int a, int b) { return float(lattice(ix + a, iy + b, seed) & 0xffffu) / 65535.0f; };
    const float a = at(0, 0) + (at(1, 0) - at(0, 0)) * fx;
    const float b = at(0, 1) + (at(1, 1) - at(0, 1)) * fx;
    return a + (b - a) * fy;
}

float fbm(float x, float y, uint32_t seed, int oct) {
    float v = 0.0f, a = 0.5f, t = 0.0f;
    for (int i = 0; i < oct; ++i) {
        v += a * value(x, y, seed + uint32_t(i) * 17u);
        t += a;
        a *= 0.5f; x *= 2.03f; y *= 2.03f;
    }
    return v / t;
}

float ss(float a, float b, float x) {
    const float t = (std::max)(0.0f, (std::min)(1.0f, (x - a) / (b - a)));
    return t * t * (3.0f - 2.0f * t);
}

const int N = SprayCards::kSize;

struct Layer {
    std::vector<float> d, k;   // thickness, how long it lasts
    Layer() : d(size_t(N) * N, 0.0f), k(size_t(N) * N, 0.0f) {}
    // A blob of water `r` texels across its half width, drawn out `tall`
    // times along the flight, laid OVER what is there; `keep` how long it
    // lasts. x across, y along the flight, both 0..1.
    void drop(float x, float y, float r, float tall, float a, float keep) {
        const float cx = x * float(N), cy = y * float(N);
        const float rx = (std::max)(r, 0.55f), ry = rx * tall;
        // Thinner than a texel: its share of one, not a fatter drop.
        a *= (std::min)(1.0f, (r / 0.55f) * (r / 0.55f));
        const int x0 = (std::max)(0, int(cx - rx - 1.5f)), x1 = (std::min)(N - 1, int(cx + rx + 1.5f));
        const int y0 = (std::max)(0, int(cy - ry - 1.5f)), y1 = (std::min)(N - 1, int(cy + ry + 1.5f));
        for (int j = y0; j <= y1; ++j)
            for (int i = x0; i <= x1; ++i) {
                const float ux = (float(i) + 0.5f - cx) / rx, uy = (float(j) + 0.5f - cy) / ry;
                const float q = std::sqrt(ux * ux + uy * uy);
                // An edge about a texel wide whatever its size.
                const float e = 1.0f / rx;
                const float c = a * (1.0f - ss(1.0f - e * 0.8f, 1.0f + e * 0.8f, q));
                if (c <= 0.0f) continue;
                float& v = d[size_t(j) * N + i];
                float& l = k[size_t(j) * N + i];
                l = (std::max)(l, keep * (std::min)(1.0f, c * 1.4f));
                v = v + (1.0f - v) * c;
            }
    }
};

// Water still hanging together: root at y = 0, flying towards y = 1.
void bake_sheet(Layer& L, uint32_t seed) {
    Rng R(seed);
    // THE MEMBRANE: a torn skin drawn out along the flight, open in holes.
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const float x = (float(i) + 0.5f) / float(N), y = (float(j) + 0.5f) / float(N);
            const float u = 2.0f * x - 1.0f;
            const float bend = 0.18f * (fbm(x * 2.0f, y * 1.5f, seed + 5u, 2) - 0.5f);
            const float env = std::exp(-(u + bend) * (u + bend) * 4.6f) * ss(0.03f, 0.22f, y) * (1.0f - ss(0.34f, 0.80f, y + 0.25f * u * u));
            const float skin = fbm(x * 9.0f + bend * 14.0f, y * 3.6f, seed + 11u, 5);
            const float rib = 1.0f - std::fabs(2.0f * fbm(x * 15.0f + bend * 22.0f, y * 3.0f, seed + 31u, 4) - 1.0f);
            const float hole = fbm(x * 7.0f, y * 4.4f, seed + 77u, 4);
            float m = env * (0.55f * ss(0.36f, 0.64f, skin) + 0.70f * ss(0.78f, 0.97f, rib));
            m *= ss(0.30f, 0.48f, hole + 0.25f * env);
            L.d[size_t(j) * N + i] = (std::min)(1.0f, m * 1.25f);
            L.k[size_t(j) * N + i] = m > 0.0f ? 0.12f + 0.42f * rib * skin * 1.5f : 0.0f;
        }
    // THE LIGAMENTS: threads fanning forward, beading as they thin, coming
    // apart towards their ends.
    struct Pt { float x, y; };
    std::vector<Pt> path;
    const int threads = 58;
    for (int t = 0; t < threads; ++t) {
        float x = 0.5f + 0.17f * R.n(), y = R.r(0.08f, 0.42f);
        const float fan = (x - 0.5f) * 1.0f + 0.16f * R.n();
        const float len = R.r(0.22f, 0.62f) * (1.0f - 0.35f * std::fabs(x - 0.5f) * 2.0f);
        const float r0 = 0.8f + 3.0f * R.u() * R.u(), phase = R.r(0.0f, 6.28f), bead = R.r(26.0f, 60.0f);
        float turn = 0.0f;
        const float ds = 1.1f / float(N);
        const int steps = int(len / ds);
        for (int k = 0; k < steps; ++k) {
            const float f = float(k) / float(steps);
            turn += 0.075f * R.n() - turn * 0.022f;
            x += (fan + turn) * ds;
            y += ds;
            if (x < 0.03f || x > 0.97f || y > 0.97f) break;
            // Beads grow on it and the necks between them part.
            const float b = 0.5f + 0.5f * std::sin(phase + float(k) * 6.28f / bead + 1.3f * std::sin(float(k) * 0.043f + phase));
            const float neck = ss(0.35f, 0.95f, f);
            const float r = r0 * (1.0f - 0.55f * f) * (1.0f - neck + neck * 1.7f * b * b);
            if (r < 0.35f + 0.5f * neck) continue;
            L.drop(x, y, r, 1.0f, 0.24f, 0.50f + 0.35f * b);
            if ((k & 7) == 0) path.push_back({x, y});
        }
        // ... and the drops off its end.
        for (int k = 0; k < 7; ++k)
            L.drop(x + 0.02f * R.n(), (std::min)(0.95f, y + R.r(0.0f, 0.12f)), r0 * R.r(0.35f, 0.95f), R.r(1.0f, 1.7f),
                   0.92f, 0.95f);
    }
    // THE DROPS between them: many fine, few big, crowded where the threads
    // are and thinning outward.
    for (int k = 0; k < 6000 && !path.empty(); ++k) {
        const Pt& p = path[size_t(R.u() * float(path.size())) % path.size()];
        const float sd = R.u() < 0.6f ? 0.035f : 0.11f;
        const float x = p.x + sd * R.n(), y = p.y + sd * 0.8f * R.n() + 0.02f;
        if (x < 0.02f || x > 0.98f || y < 0.04f || y > 0.98f) continue;
        const float r = (std::min)(3.2f, 0.40f / std::pow((std::max)(R.u(), 0.004f), 0.40f));
        L.drop(x, y, r, R.r(1.0f, 1.9f), 0.85f, 0.45f + 0.5f * (std::min)(1.0f, r / 2.5f));
    }
}

// What it breaks down to: an uneven haze, full of drops too fine to pick out.
void bake_mist(Layer& L, uint32_t seed) {
    Rng R(seed);
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const float x = (float(i) + 0.5f) / float(N), y = (float(j) + 0.5f) / float(N);
            const float u = 2.0f * x - 1.0f, v = 2.0f * y - 1.0f;
            const float q = std::sqrt(u * u + v * v);
            const float lump = fbm(x * 3.4f, y * 2.6f, seed + 3u, 5);
            const float wisp = fbm(x * 9.0f, y * 5.0f, seed + 41u, 4);
            const float body = ss(0.0f, 0.55f, 1.02f - q - 1.15f * (0.62f - lump));
            const float m = body * (0.30f + 0.75f * ss(0.32f, 0.72f, wisp));
            L.d[size_t(j) * N + i] = 0.62f * (std::min)(1.0f, m);
            L.k[size_t(j) * N + i] = 0.25f + 0.6f * lump * wisp * 2.0f;
        }
    for (int k = 0; k < 6500; ++k) {
        const float x = 0.5f + 0.19f * R.n(), y = 0.5f + 0.19f * R.n();
        const float u = 2.0f * x - 1.0f, v = 2.0f * y - 1.0f;
        if (u * u + v * v > 0.88f) continue;
        const float r = (std::min)(2.2f, 0.34f / std::pow((std::max)(R.u(), 0.004f), 0.38f));
        L.drop(x, y, r, R.r(1.0f, 1.5f), 0.7f, 0.6f + 0.35f * R.u());
    }
}

uint8_t unorm8(float v) {
    v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    return uint8_t(v * 255.0f + 0.5f);
}

std::string card_hr(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

bool SprayCards::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap, UINT slot,
                      std::string& error) {
    const auto t0 = std::chrono::steady_clock::now();
    UINT mips = 0;
    for (int s = N; s >= 1; s >>= 1) ++mips;
    // Every layer on a thread of its own, its mips with it.
    std::vector<std::vector<uint8_t>> levels(size_t(kLayers) * mips);
    std::vector<std::thread> pool;
    for (int la = 0; la < kLayers; ++la)
        pool.emplace_back([&, la] {
            Layer L;
            if (la < kSheets) bake_sheet(L, 101u + uint32_t(la) * 37u);
            else bake_mist(L, 907u + uint32_t(la) * 53u);
            std::vector<float> cur(size_t(N) * N * 4);
            // The blurred thickness: a box of N / 16, twice.
            std::vector<float> b(L.d), tmp(L.d.size());
            const int w = N / 32;
            for (int pass = 0; pass < 2; ++pass) {
                for (int j = 0; j < N; ++j) {
                    float s = 0.0f;
                    for (int i = -w; i < N; ++i) {
                        if (i + w < N) s += b[size_t(j) * N + (i + w)];
                        if (i - w - 1 >= 0) s -= b[size_t(j) * N + (i - w - 1)];
                        if (i >= 0) tmp[size_t(j) * N + i] = s / float(2 * w + 1);
                    }
                }
                for (int i = 0; i < N; ++i) {
                    float s = 0.0f;
                    for (int j = -w; j < N; ++j) {
                        if (j + w < N) s += tmp[size_t(j + w) * N + i];
                        if (j - w - 1 >= 0) s -= tmp[size_t(j - w - 1) * N + i];
                        if (j >= 0) b[size_t(j) * N + i] = s / float(2 * w + 1);
                    }
                }
            }
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i) {
                    const size_t q = size_t(j) * N + i;
                    // Nothing at the card's rim, or its edge would show.
                    const float x = (float(i) + 0.5f) / float(N), y = (float(j) + 0.5f) / float(N);
                    const float rim = ss(0.0f, 0.06f, x) * ss(0.0f, 0.06f, 1.0f - x) * ss(0.0f, 0.06f, y) * ss(0.0f, 0.05f, 1.0f - y);
                    cur[q * 4 + 0] = L.d[q] * rim;
                    cur[q * 4 + 1] = (std::min)(1.0f, L.k[q]);
                    cur[q * 4 + 2] = b[q];
                    cur[q * 4 + 3] = 1.0f;
                }
            int s = N;
            for (UINT m = 0; m < mips; ++m) {
                std::vector<uint8_t>& out = levels[size_t(la) * mips + m];
                out.resize(size_t(s) * s * 4);
                for (size_t i = 0; i < out.size(); ++i) out[i] = unorm8(cur[i]);
                if (s == 1) break;
                const int h = s / 2;
                std::vector<float> nxt(size_t(h) * h * 4);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < h; ++x) {
                        const float* p[4] = {&cur[(size_t(2 * y) * s + 2 * x) * 4], &cur[(size_t(2 * y) * s + 2 * x + 1) * 4],
                                             &cur[(size_t(2 * y + 1) * s + 2 * x) * 4], &cur[(size_t(2 * y + 1) * s + 2 * x + 1) * 4]};
                        float* o = &nxt[(size_t(y) * h + x) * 4];
                        // How long it lasts is averaged BY THE WATER: empty
                        // texels say nothing about it.
                        float wt = 1e-4f, kp = 0.0f;
                        for (const float* t : p) {
                            o[0] += 0.25f * t[0]; o[2] += 0.25f * t[2]; o[3] += 0.25f * t[3];
                            wt += t[0]; kp += t[0] * t[1];
                        }
                        o[1] = kp / wt;
                    }
                cur.swap(nxt);
                s = h;
            }
        });
    for (std::thread& t : pool) t.join();

    if (std::getenv("BIOMES_SPRAY_DUMP")) {
        // The thickness and how long it lasts, layer by layer, over black.
        const int W = N * kLayers, Hh = N * 2;
        std::vector<uint8_t> px(size_t(W) * Hh * 3);
        for (int la = 0; la < kLayers; ++la)
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i) {
                    const uint8_t* t = &levels[size_t(la) * mips][(size_t(j) * N + i) * 4];
                    for (int c = 0; c < 3; ++c) {
                        px[(size_t(j) * W + la * N + i) * 3 + c] = t[0];
                        px[(size_t(j + N) * W + la * N + i) * 3 + c] = t[1];
                    }
                }
        if (FILE* f = std::fopen("build/spray_cards.bmp", "wb")) {
            const uint32_t img = uint32_t(px.size());
            uint8_t h[54] = {'B', 'M'};
            auto put = [&](int at, uint32_t v) { std::memcpy(h + at, &v, 4); };
            put(2, 54 + img); put(10, 54); put(14, 40); put(18, uint32_t(W)); put(22, uint32_t(Hh));
            h[26] = 1; h[28] = 24; put(34, img);
            std::fwrite(h, 1, 54, f);
            std::fwrite(px.data(), 1, px.size(), f);   // W is a multiple of 4
            std::fclose(f);
        }
    }

    // --- the upload: one staging buffer, one wait -----------------------------
    D3D12_HEAP_PROPERTIES def = {}, up = {};
    def.Type = D3D12_HEAP_TYPE_DEFAULT;
    up.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = UINT64(N);
    td.Height = UINT(N);
    td.DepthOrArraySize = UINT16(kLayers);
    td.MipLevels = UINT16(mips);
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    const UINT subs = UINT(kLayers) * mips;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(subs);
    std::vector<UINT> rows(subs);
    std::vector<UINT64> row_bytes(subs);
    UINT64 total = 0;
    device->GetCopyableFootprints(&td, 0, subs, 0, fp.data(), rows.data(), row_bytes.data(), &total);
    D3D12_RESOURCE_DESC sd = {};
    sd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    sd.Width = total;
    sd.Height = 1;
    sd.DepthOrArraySize = 1;
    sd.MipLevels = 1;
    sd.SampleDesc.Count = 1;
    sd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> staging;
    HRESULT hr = device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &sd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                 nullptr, IID_PPV_ARGS(&staging));
    if (FAILED(hr)) { error = card_hr("staging", hr); return false; }
    uint8_t* p = nullptr;
    hr = staging->Map(0, nullptr, reinterpret_cast<void**>(&p));
    if (FAILED(hr)) { error = card_hr("staging Map", hr); return false; }
    for (UINT i = 0; i < subs; ++i)
        for (UINT y = 0; y < rows[i]; ++y)
            std::memcpy(p + fp[i].Offset + UINT64(y) * fp[i].Footprint.RowPitch, levels[i].data() + size_t(y) * size_t(row_bytes[i]),
                        size_t(row_bytes[i]));
    staging->Unmap(0, nullptr);
    hr = device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                         IID_PPV_ARGS(&tex_));
    if (FAILED(hr)) { error = card_hr("texture", hr); return false; }
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (SUCCEEDED(hr)) hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));
    if (SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) { error = card_hr("upload setup", hr); return false; }
    for (UINT i = 0; i < subs; ++i) {
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {};
        d.pResource = tex_.Get();
        d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        d.SubresourceIndex = i;
        s.pResource = staging.Get();
        s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        s.PlacedFootprint = fp[i];
        cmd->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
    }
    D3D12_RESOURCE_BARRIER br = {};
    br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    br.Transition.pResource = tex_.Get();
    br.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    br.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &br);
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
    const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(slot) * inc;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sv.Texture2DArray.MipLevels = mips;
    sv.Texture2DArray.ArraySize = UINT(kLayers);
    device->CreateShaderResourceView(tex_.Get(), &sv, h);
    bake_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

}  // namespace engine

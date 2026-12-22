#include "engine/render/foam_pattern.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include <windows.h>

using Microsoft::WRL::ComPtr;

namespace engine {

namespace {

std::string foam_hr(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

uint32_t cell_hash(int x, int y) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u;
    h ^= h >> 15; h *= 0x2c1b3c6du;
    h ^= h >> 12; h *= 0x297a2d39u;
    h ^= h >> 15;
    return h;
}

// One point a cell, wrapped so the tile repeats, and a roll of its own.
void cell_point(int cx, int cy, int K, float& px, float& py, float& roll) {
    const int wx = ((cx % K) + K) % K, wy = ((cy % K) + K) % K;
    const uint32_t h = cell_hash(wx + K * 131, wy);
    px = float(cx) + 0.08f + 0.84f * float(h & 1023u) / 1023.0f;
    py = float(cy) + 0.08f + 0.84f * float((h >> 10) & 1023u) / 1023.0f;
    roll = float((h >> 20) & 1023u) / 1023.0f;
}

// Value noise that repeats every K cells, -1..1.
float tile_noise(float x, float y, int K, int salt) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - float(ix), fy = y - float(iy);
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    auto at = [&](int i, int j) {
        const int wx = ((i % K) + K) % K, wy = ((j % K) + K) % K;
        return float(cell_hash(wx + salt * 977, wy) & 0xFFFFu) / 32767.5f - 1.0f;
    };
    const float a = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * fx;
    const float b = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * fx;
    return a + (b - a) * fy;
}

// One net of K cells a tile at (u, v) in tiles: 1 in its walls, falling to
// its cells' middles -- some cells filled in, so the net has patches. The
// distance to the walls is a soft minimum over the neighbours' bisectors,
// which rounds the cells and thickens the corners where three walls meet.
// `pts`: cell_point for every cell and two past each side, x, y, roll.
struct NetPoints {
    int K;
    std::vector<float> p;
    explicit NetPoints(int k) : K(k), p(size_t(k + 6) * size_t(k + 6) * 3) {
        for (int y = -3; y < K + 3; ++y)
            for (int x = -3; x < K + 3; ++x) {
                float* o = &p[(size_t(y + 3) * size_t(K + 6) + size_t(x + 3)) * 3];
                cell_point(x, y, K, o[0], o[1], o[2]);
            }
    }
    const float* at(int x, int y) const { return &p[(size_t(y + 3) * size_t(K + 6) + size_t(x + 3)) * 3]; }
};
float net(float u, float v, const NetPoints& pts) {
    const int K = pts.K;
    u -= std::floor(u);
    v -= std::floor(v);
    const float px = u * float(K), py = v * float(K);
    const int cx = int(std::floor(px)), cy = int(std::floor(py));
    float bx = 0.0f, by = 0.0f, broll = 0.0f, best = 1e9f;
    for (int k = 0; k < 9; ++k) {
        const float* q = pts.at(cx + k % 3 - 1, cy + k / 3 - 1);
        const float qx = q[0], qy = q[1];
        const float d = (px - qx) * (px - qx) + (py - qy) * (py - qy);
        if (d < best) { best = d; bx = qx; by = qy; broll = q[2]; }
    }
    float sum = 0.0f;
    for (int k = 0; k < 25; ++k) {
        const float* q = pts.at(cx + k % 5 - 2, cy + k / 5 - 2);
        const float qx = q[0], qy = q[1];
        const float ex = qx - bx, ey = qy - by;
        const float e = std::sqrt(ex * ex + ey * ey);
        if (e < 1e-4f) continue;
        const float d = ((0.5f * (qx + bx) - px) * ex + (0.5f * (qy + by) - py) * ey) / e;
        if (d < 0.75f) sum += std::exp(-11.0f * d);   // past it, nothing: most of them
    }
    const float edge = (std::max)(0.0f, -std::log((std::max)(sum, 1e-20f)) / 11.0f);
    const float wall = 1.0f - (std::min)(1.0f, edge / 0.42f);
    return wall + (1.0f - wall) * 0.55f * broll * broll;
}

uint8_t unorm8(float v) {
    v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    return uint8_t(v * 255.0f + 0.5f);
}

}  // namespace

bool FoamPattern::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap, UINT slot,
                       std::string& error) {
    const auto t0 = std::chrono::steady_clock::now();
    const int N = kSize;

    // --- the bake: level 0 in float, then a box-filtered chain ---------------
    std::vector<float> lv(size_t(N) * N * 4), raw(size_t(N) * N);
    {
        // Rows shared out over a few threads: 35 cells a net a texel.
        const int workers = (std::max)(1, (std::min)(8, int(std::thread::hardware_concurrency()) - 1));   // 8 of them: ~0.1 s
        const NetPoints n6(6), n15(15), n38(38);
        std::vector<std::thread> pool;
        for (int w = 0; w < workers; ++w)
            pool.emplace_back([&, w] {
                for (int y = w; y < N; y += workers)
                    for (int x = 0; x < N; ++x) {
                        float u = (float(x) + 0.5f) / float(N), v = (float(y) + 0.5f) / float(N);
                        const float wu = 0.030f * tile_noise(u * 5.0f, v * 5.0f, 5, 1) + 0.011f * tile_noise(u * 14.0f, v * 14.0f, 14, 2);
                        const float wv = 0.030f * tile_noise(u * 5.0f, v * 5.0f, 5, 3) + 0.011f * tile_noise(u * 14.0f, v * 14.0f, 14, 4);
                        u += wu; v += wv;
                        const float fine = net(u, v, n38);
                        raw[size_t(y) * N + x] = 0.50f * net(u, v, n6) + 0.31f * net(u, v, n15) + 0.19f * fine;
                        lv[(size_t(y) * N + x) * 4 + 3] = fine;
                    }
            });
        for (std::thread& t : pool) t.join();
    }
    // Equalised: each texel's rank.
    {
        const int B = 1 << 16;
        std::vector<uint32_t> cdf(size_t(B) + 1, 0u);
        auto bin = [&](float h) { return (std::max)(0, (std::min)(B - 1, int(h / 1.2f * float(B)))); };
        for (float h : raw) ++cdf[size_t(bin(h)) + 1];
        for (int b = 0; b < B; ++b) cdf[size_t(b) + 1] += cdf[size_t(b)];
        for (float& h : raw) {
            const int b = bin(h);
            h = 0.5f * float(double(cdf[size_t(b)]) + double(cdf[size_t(b) + 1])) / float(raw.size());
        }
    }
    double sum = 0.0;
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            auto at = [&](int i, int j) { return raw[size_t((j + N) & (N - 1)) * N + ((i + N) & (N - 1))]; };
            float* o = &lv[(size_t(y) * N + x) * 4];
            o[0] = at(x, y);
            o[1] = (at(x + 2, y) - at(x - 2, y)) * float(N) * 0.25f / 48.0f * 0.5f + 0.5f;
            o[2] = (at(x, y + 2) - at(x, y - 2)) * float(N) * 0.25f / 48.0f * 0.5f + 0.5f;
            sum += o[0];
        }
    mean_ = float(sum / double(size_t(N) * N));

    UINT mips = 0;
    for (int s = N; s >= 1; s >>= 1) ++mips;
    std::vector<std::vector<uint8_t>> levels(mips);
    {
        std::vector<float> cur = lv;
        int s = N;
        for (UINT m = 0; m < mips; ++m) {
            levels[m].resize(size_t(s) * s * 4);
            for (size_t i = 0; i < levels[m].size(); ++i) levels[m][i] = unorm8(cur[i]);
            if (s == 1) break;
            const int h = s / 2;
            std::vector<float> nxt(size_t(h) * h * 4);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < h; ++x)
                    for (int c = 0; c < 4; ++c)
                        nxt[(size_t(y) * h + x) * 4 + c] =
                            0.25f * (cur[((size_t(2 * y) * s) + 2 * x) * 4 + c] + cur[((size_t(2 * y) * s) + 2 * x + 1) * 4 + c] +
                                     cur[((size_t(2 * y + 1) * s) + 2 * x) * 4 + c] +
                                     cur[((size_t(2 * y + 1) * s) + 2 * x + 1) * 4 + c]);
            cur.swap(nxt);
            s = h;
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
    td.DepthOrArraySize = 1;
    td.MipLevels = UINT16(mips);
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(mips);
    std::vector<UINT> rows(mips);
    std::vector<UINT64> row_bytes(mips);
    UINT64 total = 0;
    device->GetCopyableFootprints(&td, 0, mips, 0, fp.data(), rows.data(), row_bytes.data(), &total);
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
    if (FAILED(hr)) { error = foam_hr("foam pattern staging", hr); return false; }
    uint8_t* p = nullptr;
    staging->Map(0, nullptr, reinterpret_cast<void**>(&p));
    for (UINT m = 0; m < mips; ++m) {
        const size_t w = size_t(N >> m) * 4;
        for (UINT y = 0; y < rows[m]; ++y)
            std::memcpy(p + fp[m].Offset + UINT64(y) * fp[m].Footprint.RowPitch, levels[m].data() + y * w, w);
    }
    staging->Unmap(0, nullptr);
    hr = device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                         IID_PPV_ARGS(&tex_));
    if (FAILED(hr)) { error = foam_hr("foam pattern texture", hr); return false; }
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (SUCCEEDED(hr)) hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));
    if (SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) { error = foam_hr("foam pattern upload setup", hr); return false; }
    for (UINT m = 0; m < mips; ++m) {
        D3D12_TEXTURE_COPY_LOCATION d = {}, s = {};
        d.pResource = tex_.Get();
        d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        d.SubresourceIndex = m;
        s.pResource = staging.Get();
        s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        s.PlacedFootprint = fp[m];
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
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sv.Texture2D.MipLevels = mips;
    device->CreateShaderResourceView(tex_.Get(), &sv, h);
    bake_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

}  // namespace engine

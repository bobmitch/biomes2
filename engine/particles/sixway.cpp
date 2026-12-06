#include "engine/particles/sixway.h"

#include "engine/render/dred.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace engine {
namespace {

// A hash and a value noise, so the blob has structure of its own rather
// than being a smooth ball with a terminator painted on it. Nothing here
// feeds the golden hash, so the usual arithmetic restrictions do not apply
// -- this is presentation, like the foam pattern and the impostors.
unsigned hash3(int x, int y, int z) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + unsigned(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
float vnoise(float x, float y, float z) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y)), iz = int(std::floor(z));
    const float fx = x - float(ix), fy = y - float(iy), fz = z - float(iz);
    auto s = [](float t) { return t * t * (3.0f - 2.0f * t); };
    const float sx = s(fx), sy = s(fy), sz = s(fz);
    float acc = 0.0f;
    for (int dz = 0; dz < 2; ++dz)
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx) {
                const float w = (dx ? sx : 1.0f - sx) * (dy ? sy : 1.0f - sy) * (dz ? sz : 1.0f - sz);
                acc += w * float(hash3(ix + dx, iy + dy, iz + dz) & 0xffffu) * (1.0f / 65535.0f);
            }
    return acc;
}
float fbm(float x, float y, float z) {
    return 0.55f * vnoise(x, y, z) + 0.30f * vnoise(x * 2.1f, y * 2.1f, z * 2.1f) +
           0.15f * vnoise(x * 4.3f, y * 4.3f, z * 4.3f);
}

// THE ELEMENT'S OWN SHAPE, and the only place it is defined. A ball that
// fades out towards its rim, broken up by the noise above so the lighting
// has something to catch. p is in [-1, 1] on each axis; the ball is
// inscribed, so the card's corners are empty and the rim comes out of the
// density rather than out of a separate analytic falloff.
float density(float x, float y, float z) {
    const float r = std::sqrt(x * x + y * y + z * z);
    if (r >= 1.0f) return 0.0f;
    // Soft all the way in: a hard core would light like a billiard ball.
    const float shell = 1.0f - r * r;
    const float n = 0.45f + 0.75f * fbm(x * 2.4f + 11.0f, y * 2.4f + 5.0f, z * 2.4f + 3.0f);
    return shell * shell * n;
}

const float kSigma = 3.4f;   // extinction, over the ball's own radius
const int kViewSteps = 40;   // along the eye ray, through the card
const int kLightSteps = 12;  // towards each of the six

}  // namespace

float SixWay::blend(const Texel& t, const float l[3]) {
    // |l| per axis, normalised: the weights sum to one for ANY direction,
    // so the result is a convex combination of the six and cannot exceed
    // them. Energy conservation by construction, not by tuning.
    const float ax = std::fabs(l[0]), ay = std::fabs(l[1]), az = std::fabs(l[2]);
    const float sum = ax + ay + az;
    if (sum <= 1e-6f) return t.dir[0];
    const float wx = ax / sum, wy = ay / sum, wz = az / sum;
    return wx * (l[0] >= 0.0f ? t.dir[0] : t.dir[1]) +
           wy * (l[1] >= 0.0f ? t.dir[2] : t.dir[3]) +
           wz * (l[2] >= 0.0f ? t.dir[4] : t.dir[5]);
}

bool SixWay::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap,
                  unsigned slot_a, double& ms, std::string& error) {
    ready_ = false;
    const LARGE_INTEGER* dummy = nullptr;
    (void)dummy;
    LARGE_INTEGER f0, t0, t1;
    QueryPerformanceFrequency(&f0);
    QueryPerformanceCounter(&t0);

    texels_.assign(size_t(kSize) * kSize, Texel());
    // The six axes of the CARD's frame: right, up, and towards the eye.
    static const float kAxis[6][3] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                      {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};

    // (std::max) in parentheses: <windows.h> defines max as a MACRO and
    // `std::max(` is then a macro call with a bad token. The same trap
    // CLAUDE.md records for `small`.
    const unsigned cores = (std::max)(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> pool;
    auto rows = [&](unsigned begin, unsigned end) {
        for (unsigned py = begin; py < end; ++py) {
            for (unsigned px = 0; px < kSize; ++px) {
                const float cx = (float(px) + 0.5f) / float(kSize) * 2.0f - 1.0f;
                const float cy = 1.0f - (float(py) + 0.5f) / float(kSize) * 2.0f;
                Texel out;
                for (int k = 0; k < 6; ++k) out.dir[k] = 0.0f;
                out.coverage = 0.0f;
                // MARCH TOWARDS THE EYE, which is +z, so start at the far
                // side and walk forward: the transmittance in front of a
                // sample is what weights its contribution, exactly as it
                // would be in a real march.
                const float dz = 2.0f / float(kViewSteps);
                float trans = 1.0f;
                float lit[6] = {0, 0, 0, 0, 0, 0};
                for (int s = kViewSteps - 1; s >= 0; --s) {
                    const float z = -1.0f + (float(s) + 0.5f) * dz;
                    const float d = density(cx, cy, z);
                    if (d <= 0.0f) continue;
                    const float dt = d * kSigma * dz;
                    const float weight = trans * (1.0f - std::exp(-dt));
                    // ...and towards each of the six, through the SAME
                    // density. That march is the self-shadowing: it is what
                    // makes the lit side bright and the far side dark, and
                    // it is the whole reason this is a bake and not a
                    // normal-mapped card.
                    for (int k = 0; k < 6; ++k) {
                        float tau = 0.0f;
                        const float ls = 2.0f / float(kLightSteps);
                        for (int m = 1; m <= kLightSteps; ++m) {
                            const float t = (float(m) - 0.5f) * ls;
                            const float sx = cx + kAxis[k][0] * t;
                            const float sy = cy + kAxis[k][1] * t;
                            const float sz = z + kAxis[k][2] * t;
                            tau += density(sx, sy, sz) * kSigma * ls;
                        }
                        lit[k] += weight * std::exp(-tau);
                    }
                    trans *= std::exp(-dt);
                }
                out.coverage = 1.0f - trans;
                // The channels are the AVERAGE light over the covered path,
                // so the draw multiplies by coverage and never by both.
                const float inv = out.coverage > 1e-4f ? 1.0f / out.coverage : 0.0f;
                for (int k = 0; k < 6; ++k) out.dir[k] = (std::min)(1.0f, lit[k] * inv);
                texels_[size_t(py) * kSize + px] = out;
            }
        }
    };
    const unsigned chunk = (kSize + cores - 1) / cores;
    for (unsigned c = 0; c < cores; ++c) {
        const unsigned b = c * chunk, e = (std::min)(kSize, b + chunk);
        if (b < e) pool.emplace_back(rows, b, e);
    }
    for (std::thread& t : pool) t.join();

    // Two RGBA8: A = (+x, -x, +y, coverage), B = (-y, +z, -z, 1).
    for (int i = 0; i < 2; ++i) rgba_[i].assign(size_t(kSize) * kSize * 4, 0);
    for (size_t i = 0; i < texels_.size(); ++i) {
        const Texel& t = texels_[i];
        auto q = [](float v) {
            const float c = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
            return static_cast<unsigned char>(c * 255.0f + 0.5f);
        };
        rgba_[0][i * 4 + 0] = q(t.dir[0]);
        rgba_[0][i * 4 + 1] = q(t.dir[1]);
        rgba_[0][i * 4 + 2] = q(t.dir[2]);
        rgba_[0][i * 4 + 3] = q(t.coverage);
        rgba_[1][i * 4 + 0] = q(t.dir[3]);
        rgba_[1][i * 4 + 1] = q(t.dir[4]);
        rgba_[1][i * 4 + 2] = q(t.dir[5]);
        rgba_[1][i * 4 + 3] = 255;
    }

    const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const UINT pitch = (kSize * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                       ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
    ComPtr<ID3D12Resource> staging[2];
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr,
                                         IID_PPV_ARGS(&cmd))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
        error = "six-way upload setup";
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = kSize;
        td.Height = kSize;
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&tex_[i])))) {
            error = "six-way texture";
            return false;
        }
        name_object(tex_[i].Get(), i ? "six-way B" : "six-way A");
        D3D12_HEAP_PROPERTIES uh = {};
        uh.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = UINT64(pitch) * kSize;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&uh, D3D12_HEAP_FLAG_NONE, &bd,
                                                   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                   IID_PPV_ARGS(&staging[i])))) {
            error = "six-way upload";
            return false;
        }
        unsigned char* p = nullptr;
        D3D12_RANGE none = {0, 0};
        staging[i]->Map(0, &none, reinterpret_cast<void**>(&p));
        for (unsigned y = 0; y < kSize; ++y)
            std::memcpy(p + size_t(y) * pitch, &rgba_[i][size_t(y) * kSize * 4], kSize * 4);
        staging[i]->Unmap(0, nullptr);

        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.pResource = tex_[i].Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        src.pResource = staging[i].Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        src.PlacedFootprint.Footprint.Width = kSize;
        src.PlacedFootprint.Footprint.Height = kSize;
        src.PlacedFootprint.Footprint.Depth = 1;
        src.PlacedFootprint.Footprint.RowPitch = pitch;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex_[i].Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &b);

        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = td.Format;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(slot_a + unsigned(i)) * inc;
        device->CreateShaderResourceView(tex_[i].Get(), &sd, h);
    }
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
    QueryPerformanceCounter(&t1);
    ms = 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(f0.QuadPart);
    ready_ = true;
    return true;
}

}  // namespace engine

#include "engine/particles/sixway.h"

#include "engine/particles/particle_table.h"
#include "engine/render/dred.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace engine {
static_assert(SixWay::kLayers == particles::kCardCount,
              "a bake layer per particle card (particle_table.h's Card)");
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
    return 0.42f * vnoise(x, y, z) + 0.26f * vnoise(x * 2.1f, y * 2.1f, z * 2.1f) +
           0.17f * vnoise(x * 4.3f, y * 4.3f, z * 4.3f) +
           0.09f * vnoise(x * 8.7f, y * 8.7f, z * 8.7f) +
           0.06f * vnoise(x * 17.1f, y * 17.1f, z * 17.1f);
}

// THE LOBES. A single ball can only ever be a DISC on screen, however it is
// shaded -- which is what a player reported seeing: "large circles/blobs".
// Five overlapping lobes smooth-unioned give a billowed silhouette with
// lumps and hollows in it, and that is the shape the erosion below then
// tears at. Fixed offsets rather than hashed, because this is ONE card and
// it wants to be a good one; the VARIETY comes from turning it per particle
// (particles_trans.hlsl), which is free and is the hex-tiling lesson --
// a turned asymmetric card reads as a different card.
// HOW HARD THE FBM TEARS AT THE LOBES, and how thick what is left is.
// Env-overridable because the right pair is a SWEEP: erosion trades the
// ragged silhouette that makes a puff read as vapour against the body that
// makes it read as anything at all, and the two have to be set together --
// tearing holes in it also takes optical depth out. 0.46 (the first try)
// took the bake's covered texels from 2203 of 4096 to 1012 and the plume
// nearly vanished.
float env_f(const char* name, float dflt) {
    const char* v = std::getenv(name);
    return v ? float(std::atof(v)) : dflt;
}
const float kErode = env_f("BIOMES_SIXWAY_ERODE", 0.22f);
const float kThick = env_f("BIOMES_SIXWAY_THICK", 2.4f);
// HOW DEEP THE BIG BITES GO. The fine erosion above tears the RIM and is
// invisible at the size these elements are actually seen: a 5 m puff six
// metres from the eye is four hundred pixels across, where the bake's
// finest octaves are a texel or two and bilinear magnification turns them
// to mush. What reads at that size is the LOW frequency, and nibbling the
// rim cannot change a round silhouette -- so this takes whole bites out of
// it instead, which is what left the first version still reading as "large
// circles" to the only instrument that counts.
// 0.30, and the two ends are measured. The bite removes VOLUME in big
// chunks rather than thinning evenly, so a line of sight through a plume
// crosses fewer elements and the column goes thin far faster than the
// mean coverage suggests: at 0.72 the card lost 28% of its coverage
// (0.380 -> 0.274) and the plume lost a FACTOR OF FOUR of its presence
// in a daylight A/B. 0.30 keeps 0.354 and still carves lumps.
const float kBite = env_f("BIOMES_SIXWAY_BITE", 0.30f);

// The radii are set so the UNION fills the card: offset + radius reaches
// ~0.92 in each lobe's own direction. The first try topped out at 0.76,
// which is 0.58 of the old ball's area and exactly where the bake's
// covered texels went (2203 -> 1286 at almost no erosion). A billowed
// shape still has to be as BIG as the disc it replaces.
const float kLobe[5][4] = {
    { 0.00f,  0.04f,  0.00f, 0.84f},
    {-0.30f,  0.22f,  0.10f, 0.64f},
    { 0.28f, -0.14f, -0.12f, 0.66f},
    { 0.10f,  0.34f, -0.22f, 0.56f},
    {-0.16f, -0.30f,  0.20f, 0.60f},
};

// THE ELEMENT'S OWN SHAPE, and the only place it is defined. A ball that
// fades out towards its rim, broken up by the noise above so the lighting
// has something to catch. p is in [-1, 1] on each axis; the ball is
// inscribed, so the card's corners are empty and the rim comes out of the
// density rather than out of a separate analytic falloff.
// THE DUST CARD (layer 1), which is what a falling tree raises and what a
// log rolling down a slope trails. Dust is not smoke: it has no buoyant
// core billowing out of itself, it is a SHEET of fine stuff thrown along
// the ground and torn by the air. So: many SMALL lobes scattered wide,
// where smoke has five big ones overlapping; bitten harder and eroded at
// a finer scale, so the silhouette is ragged at the size a puff is seen;
// and thinner, so a dozen overlapping read as a haze rather than a wall.
// Fixed offsets for the same reason as smoke's -- one good card, turned
// per particle.
const float kDustLobe[9][4] = {
    { 0.00f,  0.00f,  0.00f, 0.52f},
    {-0.46f,  0.10f,  0.08f, 0.40f},
    { 0.44f, -0.06f, -0.10f, 0.42f},
    { 0.12f,  0.44f, -0.16f, 0.36f},
    {-0.18f, -0.42f,  0.14f, 0.38f},
    { 0.40f,  0.36f,  0.10f, 0.30f},
    {-0.40f, -0.30f, -0.12f, 0.32f},
    { 0.30f, -0.44f,  0.18f, 0.30f},
    {-0.36f,  0.42f, -0.06f, 0.28f},
};

// One card's whole recipe. Smoke's numbers are the env-overridable ones the
// smoke work swept; dust's were chosen against BIOMES_SIXWAY_DUMP stills.
struct Shape {
    const float (*lobe)[4];
    int lobes;
    float erode, thick, bite, freq;
};
Shape shape_of(int layer) {
    if (layer == 1) return {kDustLobe, 9, 0.30f, 1.9f, 0.48f, 4.4f};
    return {kLobe, 5, kErode, kThick, kBite, 3.1f};
}

float density(const Shape& sh, float x, float y, float z) {
    const float r2 = x * x + y * y + z * z;
    if (r2 >= 1.0f) return 0.0f;
    // BILLOWS, smooth-unioned. `max` alone would leave a visible crease
    // where two lobes meet; the exponential blend rounds the join the way
    // two puffs of smoke actually merge.
    float d = 0.0f;
    for (int i = 0; i < sh.lobes; ++i) {
        const float dx = x - sh.lobe[i][0], dy = y - sh.lobe[i][1], dz = z - sh.lobe[i][2];
        const float rr = sh.lobe[i][3] * sh.lobe[i][3];
        const float t = 1.0f - (dx * dx + dy * dy + dz * dz) / rr;
        if (t <= 0.0f) continue;
        const float v = t * t;
        // Smooth max, k = 8: near-exact for the larger, rounded at the join.
        d = d <= 0.0f ? v : std::log(std::exp(8.0f * d) + std::exp(8.0f * v)) / 8.0f;
    }
    if (d <= 0.0f) return 0.0f;
    // THE BIG BITES, at a frequency of about one and a half across the
    // whole card, pushed through a smoothstep so it is nearly all-or-
    // nothing: a third of the volume goes to almost nothing and the rest
    // stays full, which carves lumps out of the silhouette instead of
    // thinning it evenly. An even thinning is invisible -- it only lowers
    // the alpha of a shape that is still a disc.
    {
        const float b = vnoise(x * 1.45f + 31.0f, y * 1.45f + 17.0f, z * 1.45f + 7.0f);
        const float t = (std::min)(1.0f, (std::max)(0.0f, (b - 0.34f) / 0.34f));
        d *= (1.0f - sh.bite) + sh.bite * (t * t * (3.0f - 2.0f * t));
    }
    if (d <= 0.0f) return 0.0f;
    // ERODED, NOT MODULATED, and that is the difference between a noisy
    // circle and a shape with no circle in it. The old noise MULTIPLIED --
    // 0.45 + 0.75 x fbm -- so it could vary the interior and never reach
    // zero, and the silhouette stayed exactly the ball's. Subtracting lets
    // the fbm cut holes right through and tear the rim, which is what makes
    // a puff read as vapour rather than as a sphere.
    const float n = fbm(x * sh.freq + 11.0f, y * sh.freq + 5.0f, z * sh.freq + 3.0f);
    d -= sh.erode * (1.0f - n);
    if (d <= 0.0f) return 0.0f;
    // ...and taken to nothing at the CARD's rim, so the corners are empty
    // whatever the lobes do and nothing is cut off by the quad's edge.
    const float rim = 1.0f - r2;
    return d * (std::min)(1.0f, rim * 2.2f) * sh.thick;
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

    for (int L = 0; L < kLayers; ++L) layer_[L].assign(size_t(kSize) * kSize, Texel());
    // The six axes of the CARD's frame: right, up, and towards the eye.
    static const float kAxis[6][3] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                      {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};

    // (std::max) in parentheses: <windows.h> defines max as a MACRO and
    // `std::max(` is then a macro call with a bad token. The same trap
    // CLAUDE.md records for `small`.
    const unsigned cores = (std::max)(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> pool;
    auto rows = [&](unsigned begin, unsigned end) {
      for (int L = 0; L < kLayers; ++L) {
        const Shape sh = shape_of(L);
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
                    const float d = density(sh, cx, cy, z);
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
                            tau += density(sh, sx, sy, sz) * kSigma * ls;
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
                layer_[L][size_t(py) * kSize + px] = out;
            }
        }
      }
    };
    const unsigned chunk = (kSize + cores - 1) / cores;
    for (unsigned c = 0; c < cores; ++c) {
        const unsigned b = c * chunk, e = (std::min)(kSize, b + chunk);
        if (b < e) pool.emplace_back(rows, b, e);
    }
    for (std::thread& t : pool) t.join();

    // Two RGBA8 arrays, a layer per card: A = (+x, -x, +y, coverage),
    // B = (-y, +z, -z, 1).
    const size_t layer_bytes = size_t(kSize) * kSize * 4;
    for (int i = 0; i < 2; ++i) rgba_[i].assign(layer_bytes * kLayers, 0);
    for (int L = 0; L < kLayers; ++L)
    for (size_t j = 0; j < layer_[L].size(); ++j) {
        const Texel& t = layer_[L][j];
        const size_t i = size_t(L) * (layer_bytes / 4) + j;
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
        td.DepthOrArraySize = UINT16(kLayers);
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
        bd.Width = UINT64(pitch) * kSize * kLayers;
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
        for (int L = 0; L < kLayers; ++L)
            for (unsigned y = 0; y < kSize; ++y)
                std::memcpy(p + (size_t(L) * kSize + y) * pitch,
                            &rgba_[i][size_t(L) * layer_bytes + size_t(y) * kSize * 4], kSize * 4);
        staging[i]->Unmap(0, nullptr);

        for (int L = 0; L < kLayers; ++L) {
            D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
            dst.pResource = tex_[i].Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.SubresourceIndex = UINT(L);
            src.pResource = staging[i].Get();
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint.Offset = UINT64(pitch) * kSize * UINT64(L);
            src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            src.PlacedFootprint.Footprint.Width = kSize;
            src.PlacedFootprint.Footprint.Height = kSize;
            src.PlacedFootprint.Footprint.Depth = 1;
            src.PlacedFootprint.Footprint.RowPitch = pitch;
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex_[i].Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &b);

        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = td.Format;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2DArray.MipLevels = 1;
        sd.Texture2DArray.ArraySize = UINT(kLayers);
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
    // BIOMES_SIXWAY_DUMP=1: the bake's own COVERAGE as a BMP. Written
    // because two rounds of tuning the shape were judged off a 6 m still of
    // a plume, where a dozen elements overlap and the nearest fills a third
    // of the frame -- a picture of the RESULT cannot say whether the card
    // is ragged or round. This is a picture of the card.
    if (std::getenv("BIOMES_SIXWAY_DUMP")) {
        const unsigned w = kSize * kLayers, h = kSize, stride = ((w * 3 + 3) / 4) * 4;
        std::vector<unsigned char> px(size_t(stride) * h, 0);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const float c = layer_[x / kSize][size_t(h - 1 - y) * kSize + (x % kSize)].coverage;
                const unsigned char v = (unsigned char)((std::min)(1.0f, c) * 255.0f);
                unsigned char* p = &px[size_t(y) * stride + size_t(x) * 3];
                p[0] = p[1] = p[2] = v;
            }
        if (FILE* f = std::fopen("build/sixway_card.bmp", "wb")) {
            const unsigned sz = 54 + unsigned(px.size());
            unsigned char hd[54] = {0};
            hd[0] = 'B'; hd[1] = 'M';
            std::memcpy(hd + 2, &sz, 4);
            const unsigned off = 54; std::memcpy(hd + 10, &off, 4);
            const unsigned ih = 40; std::memcpy(hd + 14, &ih, 4);
            std::memcpy(hd + 18, &w, 4); std::memcpy(hd + 22, &h, 4);
            const unsigned short pl = 1, bpp = 24;
            std::memcpy(hd + 26, &pl, 2); std::memcpy(hd + 28, &bpp, 2);
            std::fwrite(hd, 1, 54, f);
            std::fwrite(px.data(), 1, px.size(), f);
            std::fclose(f);
        }
    }
    ready_ = true;
    return true;
}

}  // namespace engine

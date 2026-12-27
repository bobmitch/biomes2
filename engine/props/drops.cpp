#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/props/drops.h"
#include "engine/render/scene_targets.h"
#include "engine/physics/physics_world.h"
#include "engine/player/throwing.h"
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

// A small integer hash to a float in [0, 1): the lumps on a haunch and a
// fleece, and a thrown drop's bearing.
float hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return float(x & 0xFFFFFFu) / 16777216.0f;
}

// A LUMPY ELLIPSOID: rings x segments, each vertex pushed out along its
// direction by up to `lump` of the radius from three low-order sines of
// the direction (seeded), which reads as flesh or a tuft rather than as a
// ball. The normal is the ellipsoid's own -- the lumps are a few per cent.
template <class V>
void lumpy(std::vector<V>& v, std::vector<uint32_t>& idx, const float c[3], const float r[3],
           float lump, uint32_t seed, float mat, int rings = 10, int segs = 14) {
    const float kPi = 3.14159265f;
    const float p0 = hash01(seed) * 6.28f, p1 = hash01(seed + 1) * 6.28f, p2 = hash01(seed + 2) * 6.28f;
    const uint32_t base = uint32_t(v.size());
    for (int i = 0; i <= rings; ++i) {
        const float th = kPi * float(i) / float(rings);
        for (int j = 0; j <= segs; ++j) {
            const float ph = 2.0f * kPi * float(j) / float(segs);
            const float d[3] = {std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)};
            const float bump = 1.0f + lump * (std::sin(d[0] * 3.1f + p0) * std::sin(d[1] * 2.7f + p1) +
                                              0.6f * std::sin(d[2] * 4.3f + d[0] * 2.0f + p2));
            V x = {};
            for (int k = 0; k < 3; ++k) {
                x.pos[k] = c[k] + d[k] * r[k] * bump;
                x.nrm[k] = d[k] / r[k];
            }
            const float nl = std::sqrt(x.nrm[0] * x.nrm[0] + x.nrm[1] * x.nrm[1] + x.nrm[2] * x.nrm[2]);
            for (int k = 0; k < 3; ++k) x.nrm[k] /= nl;
            x.mat = mat;
            v.push_back(x);
        }
    }
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < segs; ++j) {
            const uint32_t a = base + uint32_t(i * (segs + 1) + j), b = a + uint32_t(segs + 1);
            idx.push_back(a); idx.push_back(b); idx.push_back(a + 1);
            idx.push_back(a + 1); idx.push_back(b); idx.push_back(b + 1);
        }
}

// The shortest distance between segments p0-p1 and q0-q1 (Ericson 5.1.9).
float seg_seg(const float p0[3], const float p1[3], const float q0[3], const float q1[3]) {
    float d1[3], d2[3], r[3];
    for (int k = 0; k < 3; ++k) { d1[k] = p1[k] - p0[k]; d2[k] = q1[k] - q0[k]; r[k] = p0[k] - q0[k]; }
    auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const float a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-9f && e <= 1e-9f) {
    } else if (a <= 1e-9f) {
        t = std::min(std::max(f / e, 0.0f), 1.0f);
    } else {
        const float c = dot(d1, r);
        if (e <= 1e-9f) {
            s = std::min(std::max(-c / a, 0.0f), 1.0f);
        } else {
            const float b = dot(d1, d2), den = a * e - b * b;
            s = den > 1e-9f ? std::min(std::max((b * f - c * e) / den, 0.0f), 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = std::min(std::max(-c / a, 0.0f), 1.0f); }
            else if (t > 1.0f) { t = 1.0f; s = std::min(std::max((b - c) / a, 0.0f), 1.0f); }
        }
    }
    float dd = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const float x = (p0[k] + d1[k] * s) - (q0[k] + d2[k] * t);
        dd += x * x;
    }
    return std::sqrt(dd);
}

void qrot(const float q[4], const float v[3], float out[3]) {
    const float t[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]),
                        2.0f * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
    out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
    out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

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
        const float axis[3] = {cs, 0.0f, sn};   // the log's own length, for the scan's frame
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
                // Bark: ROUND the log in u and ALONG it in v, in metres --
                // a bark photograph's fissures run down the image, and down
                // a trunk -- each log starting somewhere else in the scan.
                vx.mat = 6.0f;
                for (int k = 0; k < 3; ++k) vx.ax[k] = axis[k];
                vx.uv[0] = a * r + 0.61f * float(l);
                vx.uv[1] = x + 0.37f * float(l);
                v.push_back(vx);
            }
        }
        // The seam where `around` wraps: the last face's far edge reads the
        // FIRST vertices again, whose uv is a turn behind, so the bark would
        // be squeezed into one facet. A duplicated column at a full turn
        // closes it.
        for (int e = 0; e < 2; ++e) {
            Vertex vx = v[base + uint32_t(e)];
            vx.uv[0] += 2.0f * kPi * r;
            v.push_back(vx);
        }
        for (int s = 0; s < kSides; ++s) {
            const uint32_t a0 = base + uint32_t(s) * 2, a1 = a0 + 1;
            const uint32_t b0 = base + uint32_t(s + 1) * 2, b1 = b0 + 1;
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
            // The cut end: across the disc, centred, so the rings are
            // circles about (0, 0). Shifted in the scan per log and end.
            c.mat = 7.0f;
            for (int k = 0; k < 3; ++k) c.ax[k] = axis[k];
            c.uv[0] = 0.0f;
            c.uv[1] = 0.0f;
            v.push_back(c);
            for (int s = 0; s < kSides; ++s) {
                const float a = 2.0f * kPi * float(s) / float(kSides);
                Vertex vx = c;
                place(x, std::cos(a) * r, std::sin(a) * r, vx.pos);
                vx.uv[0] = std::cos(a) * r;
                vx.uv[1] = std::sin(a) * r;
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

// A haunch: a joint of meat on a bone, a unit long along x with its base at
// y = 0. The meat is two lumpy lobes (mat 3), the bone a tube out of the
// narrow end with a knuckle of two balls on it (mat 1). Drawn at
// kHaunchSize: about a leg of mutton.
void Drops::build_haunch(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float c0[3] = {-0.14f, 0.21f, 0.0f}, r0[3] = {0.34f, 0.21f, 0.24f};
    const float c1[3] = {0.12f, 0.17f, 0.02f}, r1[3] = {0.20f, 0.15f, 0.17f};
    lumpy(v, idx, c0, r0, 0.06f, 11u, 3.0f);
    lumpy(v, idx, c1, r1, 0.07f, 23u, 3.0f);
    // The bone: a tube along x from inside the meat to the knuckle.
    const float kPi = 3.14159265f;
    const int kSides = 8;
    const float x0 = 0.15f, x1 = 0.46f, br = 0.045f, by = 0.16f;
    const uint32_t base = uint32_t(v.size());
    for (int e = 0; e < 2; ++e)
        for (int sd = 0; sd < kSides; ++sd) {
            const float a = 2.0f * kPi * float(sd) / float(kSides);
            Vertex x = {};
            x.pos[0] = e ? x1 : x0;
            x.pos[1] = by + std::cos(a) * br;
            x.pos[2] = std::sin(a) * br;
            x.nrm[1] = std::cos(a);
            x.nrm[2] = std::sin(a);
            x.mat = 1.0f;
            v.push_back(x);
        }
    for (int sd = 0; sd < kSides; ++sd) {
        const uint32_t a0 = base + uint32_t(sd), a1 = base + uint32_t((sd + 1) % kSides);
        const uint32_t b0 = a0 + kSides, b1 = a1 + kSides;
        idx.push_back(a0); idx.push_back(b0); idx.push_back(a1);
        idx.push_back(a1); idx.push_back(b0); idx.push_back(b1);
    }
    const float k0[3] = {0.48f, by + 0.03f, 0.03f}, k1[3] = {0.48f, by - 0.02f, -0.035f};
    const float kr[3] = {0.055f, 0.05f, 0.05f};
    lumpy(v, idx, k0, kr, 0.0f, 31u, 1.0f, 6, 8);
    lumpy(v, idx, k1, kr, 0.0f, 37u, 1.0f, 6, 8);
}

// A fleece: a tuft of six overlapping lumps (mat 2), about a unit across and
// flatter than it is wide, base at y = 0. Drawn at kFleeceSize.
void Drops::build_fleece(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float lumps[6][4] = {
        // x, y, z, radius
        { 0.00f, 0.22f,  0.00f, 0.28f},
        {-0.24f, 0.17f,  0.08f, 0.20f},
        { 0.22f, 0.18f, -0.06f, 0.22f},
        { 0.05f, 0.16f,  0.24f, 0.18f},
        {-0.06f, 0.15f, -0.24f, 0.19f},
        { 0.10f, 0.33f,  0.04f, 0.16f},
    };
    for (int l = 0; l < 6; ++l) {
        const float c[3] = {lumps[l][0], lumps[l][1], lumps[l][2]};
        const float r[3] = {lumps[l][3], lumps[l][3] * 0.78f, lumps[l][3]};
        lumpy(v, idx, c, r, 0.10f, 101u + uint32_t(l) * 7u, 2.0f, 8, 12);
    }
}

// A gib, a unit across and centred on its origin (it is only ever thrown,
// never set down): 0 a ragged lump of meat (two lobes, mat 3), 1 a bone
// shard (a long knobbed splinter, mat 1), 2 a clump of fleece (mat 2), 3 a
// pebble (one flattened, craggy lobe, mat 9).
void Drops::build_gib(int kind, std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    if (kind == 3) {
        const float c[3] = {0.0f, 0.0f, 0.0f}, r[3] = {0.5f, 0.32f, 0.42f};
        lumpy(v, idx, c, r, 0.22f, 503u, 9.0f, 6, 9);
        return;
    }
    if (kind == 1) {
        const float c[3] = {0.0f, 0.0f, 0.0f}, r[3] = {0.5f, 0.11f, 0.12f};
        lumpy(v, idx, c, r, 0.12f, 211u, 1.0f, 6, 10);
        const float k[3] = {0.42f, 0.03f, 0.0f}, kr[3] = {0.12f, 0.14f, 0.13f};
        lumpy(v, idx, k, kr, 0.05f, 223u, 1.0f, 6, 8);
        return;
    }
    if (kind == 2) {
        const float lumps[3][4] = {{0.0f, 0.0f, 0.0f, 0.36f}, {-0.2f, 0.05f, 0.12f, 0.26f},
                                   {0.18f, -0.04f, -0.1f, 0.28f}};
        for (int l = 0; l < 3; ++l) {
            const float c[3] = {lumps[l][0], lumps[l][1], lumps[l][2]};
            const float r[3] = {lumps[l][3], lumps[l][3] * 0.8f, lumps[l][3]};
            lumpy(v, idx, c, r, 0.14f, 307u + uint32_t(l) * 5u, 2.0f, 6, 10);
        }
        return;
    }
    const float c0[3] = {-0.1f, 0.0f, 0.0f}, r0[3] = {0.4f, 0.3f, 0.34f};
    const float c1[3] = {0.18f, 0.05f, 0.08f}, r1[3] = {0.28f, 0.22f, 0.24f};
    lumpy(v, idx, c0, r0, 0.18f, 401u, 3.0f, 8, 12);
    lumpy(v, idx, c1, r1, 0.2f, 409u, 3.0f, 6, 10);
}

// A grave: a headstone (mat 4, stone) with an arched top, 0.56 m wide,
// 0.86 m tall and 0.14 m thick, its back at z = -0.1, and a low mound of
// earth (mat 5) in front of it along +z. In metres: drawn at scale 1.
void Drops::build_grave(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float kPi = 3.14159265f;
    const float hw = 0.28f, shoulder = 0.58f, t0 = -0.10f, t1 = 0.04f;
    // The outline in x-y, anticlockwise from the bottom left: a rectangle to
    // the shoulder, then the arch.
    std::vector<float> ox, oy;
    ox.push_back(-hw); oy.push_back(-0.25f);   // sunk a quarter metre into the ground
    ox.push_back(hw);  oy.push_back(-0.25f);
    const int kArch = 12;
    for (int i = 0; i <= kArch; ++i) {
        const float a = kPi * float(i) / float(kArch);
        ox.push_back(hw * std::cos(a));
        oy.push_back(shoulder + hw * std::sin(a));
    }
    const int n = int(ox.size());
    // The two faces: a fan from the middle.
    for (int f = 0; f < 2; ++f) {
        const float z = f ? t1 : t0, nz = f ? 1.0f : -1.0f;
        const uint32_t c = uint32_t(v.size());
        Vertex m = {};
        m.pos[0] = 0.0f; m.pos[1] = 0.3f; m.pos[2] = z;
        m.nrm[2] = nz;
        m.mat = 4.0f;
        v.push_back(m);
        for (int i = 0; i < n; ++i) {
            Vertex e = m;
            e.pos[0] = ox[size_t(i)];
            e.pos[1] = oy[size_t(i)];
            v.push_back(e);
        }
        for (int i = 0; i < n; ++i) {
            const uint32_t a = c + 1 + uint32_t(i), b = c + 1 + uint32_t((i + 1) % n);
            idx.push_back(c); idx.push_back(a); idx.push_back(b);
        }
    }
    // The rim: a quad per outline edge, its normal the edge's outward one.
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        const float ex = ox[size_t(j)] - ox[size_t(i)], ey = oy[size_t(j)] - oy[size_t(i)];
        const float len = std::sqrt(ex * ex + ey * ey);
        const float nx = len > 0.0f ? ey / len : 0.0f, ny = len > 0.0f ? -ex / len : 0.0f;
        const uint32_t b = uint32_t(v.size());
        for (int k = 0; k < 4; ++k) {
            Vertex e = {};
            const int at = (k == 0 || k == 3) ? i : j;
            e.pos[0] = ox[size_t(at)];
            e.pos[1] = oy[size_t(at)];
            e.pos[2] = (k < 2) ? t0 : t1;
            e.nrm[0] = nx; e.nrm[1] = ny;
            e.mat = 4.0f;
            v.push_back(e);
        }
        idx.push_back(b); idx.push_back(b + 1); idx.push_back(b + 2);
        idx.push_back(b); idx.push_back(b + 2); idx.push_back(b + 3);
    }
    // The mound, and a couple of stones on it.
    const float mc[3] = {0.0f, -0.02f, 0.62f}, mr[3] = {0.38f, 0.16f, 0.62f};
    lumpy(v, idx, mc, mr, 0.12f, 601u, 5.0f, 8, 14);
    const float s0[3] = {-0.14f, 0.11f, 0.45f}, s0r[3] = {0.07f, 0.05f, 0.06f};
    lumpy(v, idx, s0, s0r, 0.2f, 611u, 4.0f, 5, 8);
    const float s1[3] = {0.16f, 0.09f, 0.78f}, s1r[3] = {0.06f, 0.045f, 0.07f};
    lumpy(v, idx, s1, s1r, 0.2f, 617u, 4.0f, 5, 8);
}

// A lump of ore: two craggy lobes (mat 8), a unit across, base at y = 0.
// Drawn at kLumpSize.
void Drops::build_lump(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float c0[3] = {-0.06f, 0.24f, 0.0f}, r0[3] = {0.36f, 0.26f, 0.30f};
    const float c1[3] = {0.2f, 0.2f, 0.1f}, r1[3] = {0.24f, 0.2f, 0.22f};
    lumpy(v, idx, c0, r0, 0.22f, 701u, 8.0f, 7, 10);
    lumpy(v, idx, c1, r1, 0.25f, 709u, 8.0f, 6, 9);
}

bool Drops::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
                 std::string& error) {
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    for (int sh = 0; sh < kShapes; ++sh) {
        const size_t v0 = verts.size();
        first_[sh] = uint32_t(idx.size());
        switch (Shape(sh)) {
            case Shape::Bundle: build_model(verts, idx); break;
            case Shape::Branch: build_branch(verts, idx); break;
            case Shape::Haunch: build_haunch(verts, idx); break;
            case Shape::Fleece: build_fleece(verts, idx); break;
            case Shape::GibMeat: build_gib(0, verts, idx); break;
            case Shape::GibBone: build_gib(1, verts, idx); break;
            case Shape::GibFleece: build_gib(2, verts, idx); break;
            case Shape::Grave: build_grave(verts, idx); break;
            case Shape::Lump: build_lump(verts, idx); break;
            case Shape::GibPebble: build_gib(3, verts, idx); break;
            case Shape::Held: break;   // drawn by the character renderer
        }
        count_[sh] = uint32_t(idx.size()) - first_[sh];
        // The hull and the middle, in unit space, from the same vertices:
        // what flies is what is drawn (ADR-018 decision 2). Thinned to at
        // most 96 points -- Jolt builds the hull from them, and a lumpy
        // ellipsoid's 165 vertices say nothing 96 do not.
        const size_t nv = verts.size() - v0, step = nv > 96 ? (nv + 95) / 96 : 1;
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (size_t i = v0; i < verts.size(); ++i)
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], verts[i].pos[k]);
                hi[k] = std::max(hi[k], verts[i].pos[k]);
            }
        for (size_t i = v0; i < verts.size(); i += step)
            for (int k = 0; k < 3; ++k) hull_[sh].push_back(verts[i].pos[k]);
        for (int k = 0; k < 3; ++k) mid_[sh][k] = 0.5f * (lo[k] + hi[k]);
    }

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
    const D3D12_INPUT_ELEMENT_DESC layout[5] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = mesh_root;
    pd.InputLayout = {layout, 5};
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
    scene_targets::declare(pd);   // direct, ambient, the puddle mask, motion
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

void Drops::set_shape(const std::string& item, Shape shape) {
    for (ShapeOf& t : shapes_)
        if (t.item == item) { t.shape = shape; return; }
    shapes_.push_back(ShapeOf{item, shape});
}

Drops::Shape Drops::shape_of(const std::string& item) const {
    for (const ShapeOf& t : shapes_)
        if (t.item == item) return t.shape;
    return Shape::Bundle;
}

float Drops::scale_of(Shape s) const {
    switch (s) {
        case Shape::GibMeat: case Shape::GibBone: case Shape::GibFleece: case Shape::GibPebble: return 0.12f;
        case Shape::Branch: return kBranchLength;
        case Shape::Haunch: return kHaunchSize;
        case Shape::Fleece: return kFleeceSize;
        case Shape::Lump: return kLumpSize;
        case Shape::Grave: return kGraveScale;
        case Shape::Held: return 1.0f;
        default: return tune_.size;
    }
}

// About its middle: what the aim ray and the touch catch measure against.
float Drops::radius_of(Shape s) const {
    switch (s) {
        case Shape::Branch: return 0.35f;
        case Shape::Haunch: return 0.2f + kHaunchSize * 0.3f;
        case Shape::Fleece: return 0.2f + kFleeceSize * 0.3f;
        case Shape::Lump: return 0.2f + kLumpSize * 0.3f;
        case Shape::Grave: return 0.6f * kGraveScale;
        case Shape::Held: return 0.45f;
        default: return pick_radius();
    }
}

void Drops::centre_of(const Drop& d, float c[3]) const {
    const float sc = scale_for(d);
    const float m[3] = {mid_[int(d.shape)][0] * sc, mid_[int(d.shape)][1] * sc, mid_[int(d.shape)][2] * sc};
    float r[3];
    qrot(d.rot, m, r);
    for (int k = 0; k < 3; ++k) c[k] = d.pos[k] + r[k];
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
    if (physics_ && !d.body && d.shape == Shape::Grave) {
        // The headstone: an upright capsule as wide as the stone. Not the
        // mound, which is a hand's height of earth and is walked over.
        const float yaw = 2.0f * std::atan2(d.rot[1], d.rot[3]);
        const float cs = std::cos(yaw), sn = std::sin(yaw);
        const float k = kGraveScale;
        const float bz = -0.03f * k, r = 0.1f * k, half = 0.18f * k;
        // Model +x turned by the yaw: (cos, -sin) in x and z -- the same
        // rotation qrot applies about y.
        const float ax = cs, az = -sn, fx = sn * bz, fz = cs * bz;
        const float a[3] = {d.pos[0] + fx - ax * half, d.pos[1] + 0.45f * k, d.pos[2] + fz - az * half};
        const float b[3] = {d.pos[0] + fx + ax * half, d.pos[1] + 0.45f * k, d.pos[2] + fz + az * half};
        d.body = physics_->add_static_capsule(a, b, r + 0.02f);
        return;
    }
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
    // A bundle asked for is the item's OWN shape: a spit taken down sets
    // its meat down as a joint, not as a heap of logs. A branch is only
    // ever asked for by name.
    if (shape == Shape::Bundle) shape = shape_of(item);
    // Merge first: a wall of forty panels coming down must not leave forty
    // bodies, and two bundles of the same wood a hand's width apart are one
    // pile to anybody looking at them.
    const float m2 = tune_.merge_m * tune_.merge_m;
    for (Drop& d : d_) {
        if (shape != Shape::Bundle) break;   // a branch is one stick, never a pile
        if (d.going || d.pulled || d.item != item || d.shape != Shape::Bundle) continue;
        const float dx = d.pos[0] - pos[0], dy = d.pos[1] - pos[1], dz = d.pos[2] - pos[2];
        if (dx * dx + dy * dy + dz * dz > m2) continue;
        d.count += count;
        d.spawn_s = game_s;        // a pile kept topped up does not rot from the bottom
        d.pop = (std::min)(d.pop, 0.55f);   // ...and swells a little as it grows
        return d.id;
    }
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = count;
    d.shape = shape;
    // The despawn clock starts NOW. Left at 0, every drop set down past
    // despawn_days of game time was born already expired and faded out
    // within a second (--survival-test B5).
    d.spawn_s = game_s;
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
    if (shape == Shape::Bundle) d.pop = 0.0f;
    d_.push_back(d);
    return d.id;
}

uint32_t Drops::add_grave(const std::string& owner, const std::vector<player::Carried>& contents,
                          const float pos[3], double game_s) {
    Drop d;
    d.id = next_id_++;
    d.shape = Shape::Grave;
    d.owner = owner;
    d.contents = contents;
    for (const auto& c : contents) d.count += c.count;
    d.spawn_s = game_s;
    d.own_tint = true;
    d.tint[0] = srgb_to_linear(0.46f);
    d.tint[1] = srgb_to_linear(0.46f);
    d.tint[2] = srgb_to_linear(0.44f);
    for (int k = 0; k < 3; ++k) d.pos[k] = pos[k];
    if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
    const uint32_t h = d.id * 2654435761u;
    const float yaw = float(h & 0xFFFFu) / 65535.0f * 6.2831853f;
    d.rot[1] = std::sin(yaw * 0.5f);
    d.rot[3] = std::cos(yaw * 0.5f);
    add_body(d);
    d_.push_back(d);
    return d.id;
}

std::vector<player::Carried> Drops::grave_contents(uint32_t id) const {
    for (const Drop& d : d_)
        if (d.id == id && d.shape == Shape::Grave) return d.contents;
    return std::vector<player::Carried>();
}

void Drops::set_grave_contents(uint32_t id, const std::vector<player::Carried>& contents) {
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (d.id != id || d.shape != Shape::Grave) continue;
        d.contents.clear();
        d.count = 0;
        for (const auto& c : contents)
            if (c.count > 0) { d.contents.push_back(c); d.count += c.count; }
        if (d.contents.empty()) {
            if (d.body && physics_) physics_->remove_body(d.body);
            d_[i] = d_.back();
            d_.pop_back();
        }
        return;
    }
}

size_t Drops::graves() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.shape == Shape::Grave) ++n;
    return n;
}

void Drops::set_held_body(const std::string& item, const std::vector<PhysicsWorld::HullPart>& hulls, float mass,
                          float kg_m3, float reach, float friction, float bounce) {
    HeldBody& h = held_[item];
    h.hulls = hulls;
    h.friction = friction;
    h.bounce = bounce;
    h.mass = mass;
    h.kg_m3 = kg_m3;
    h.reach = reach;
    if (physics_) h.sweep = physics_->keep_sweep_shape(hulls, h.sweep);
}

float Drops::held_sweep(const std::string& item, const float from[3], const float rot[4], const float dir[3],
                        float len) {
    const auto h = held_.find(item);
    if (h == held_.end() || !physics_) return -1.0f;
    // The items are read before there is a physics world: made when first asked for.
    if (h->second.sweep < 0) h->second.sweep = physics_->keep_sweep_shape(h->second.hulls, -1);
    return physics_->shape_sweep(h->second.sweep, from, rot, dir, len);
}

float Drops::held_reach(const std::string& item) const {
    const auto h = held_.find(item);
    return h == held_.end() ? 0.0f : h->second.reach;
}

void Drops::note_look(uint32_t id, bool held) {
    for (Drop& d : d_) if (d.id == id) d.unheld = held ? 0 : d.unheld + 1;
}

namespace {
// The turn that points the mesh's +Y along `v`.
void rot_along(const float v[3], float q[4]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l < 1e-5f) return;
    const float w = 1.0f + v[1] / l;
    if (w < 1e-4f) { q[0] = 1.0f; q[1] = q[2] = q[3] = 0.0f; return; }   // straight down
    q[0] = v[2] / l; q[1] = 0.0f; q[2] = -v[0] / l; q[3] = w;             // (0,1,0) x v, 1 + v.y
    const float n = std::sqrt(q[0] * q[0] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; ++k) q[k] /= n;
}
}  // namespace

uint32_t Drops::throw_point(const std::string& item, const float hand[3], const float pos[3], const float vel[3],
                            double game_s) {
    if (!physics_ || held_.find(item) == held_.end()) return 0;
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = 1;
    d.shape = Shape::Held;
    d.spawn_s = game_s;
    d.flying = d.point = true;
    d.stays_s = held_[item].stays;
    for (int k = 0; k < 3; ++k) {
        d.pos[k] = d.prev[k] = pos[k];
        d.tip[k] = d.tip0[k] = hand[k];
        d.fly_v[k] = vel[k];
    }
    rot_along(vel, d.rot);
    d_.push_back(d);
    return d.id;
}

void Drops::come_loose(Drop& d, const float vel[3], const float spin[3]) {
    d.point = d.stuck = false;
    d.flying = true;
    d.air_t = d.still_t = d.free_t = 0.0f;   // it falls: the throw is over
    add_flying_body(d, vel, spin);
    if (!d.body) d.flying = false;
}

// A frame of a thing flying point first: exactly along its path, its point
// swept for what it meets. It STICKS in it, but skids off a surface it meets
// at under twelve degrees; the sea takes its way off it.
void Drops::fly_point(Drop& d, float dt) {
    const float reach = held_reach(d.item);
    d.air_t += dt;
    player::throw_step_point(d.pos, d.fly_v, PhysicsWorld::kGravity, dt);
    rot_along(d.fly_v, d.rot);
    for (int k = 0; k < 3; ++k) d.tip0[k] = d.tip[k];
    player::throw_tip(d.pos, d.fly_v, reach, d.tip);
    d.swept = true;
    const float sp = std::sqrt(d.fly_v[0] * d.fly_v[0] + d.fly_v[1] * d.fly_v[1] + d.fly_v[2] * d.fly_v[2]);
    if (sp < 1e-3f) return;
    const float dir[3] = {d.fly_v[0] / sp, d.fly_v[1] / sp, d.fly_v[2] / sp};
    float n[3];
    const float t = physics_->point_ray(d.tip0, d.tip, n);
    if (t >= 0.0f) {
        float s[3] = {d.tip[0] - d.tip0[0], d.tip[1] - d.tip0[1], d.tip[2] - d.tip0[2]};
        const float l = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
        for (int k = 0; k < 3; ++k) d.tip[k] = d.tip0[k] + s[k] / l * t;
        const float into = -(n[0] * dir[0] + n[1] * dir[1] + n[2] * dir[2]);
        const bool has_n = n[0] != 0.0f || n[1] != 0.0f || n[2] != 0.0f;
        if (has_n && into < 0.2f && d.stays_s <= 0.0f) {
            float v[3];
            const float spin[3] = {dir[2] * 3.0f, 0.0f, -dir[0] * 3.0f};
            for (int k = 0; k < 3; ++k) {
                v[k] = 0.45f * (d.fly_v[k] + 1.6f * into * sp * n[k]);
                d.pos[k] = d.tip[k] - dir[k] * reach + n[k] * 0.08f;
            }
            come_loose(d, v, spin);
            return;
        }
        for (int k = 0; k < 3; ++k) d.pos[k] = d.tip[k] + dir[k] * (0.12f - reach);
        d.flying = d.point = false;
        d.stuck = true;
        d.still_t = 0.0f;
        return;
    }
    const SeaParams& sea = physics_->sea();
    if (sea.on && d.tip0[1] >= sea.level && d.tip[1] < sea.level) {
        const float v[3] = {d.fly_v[0] * 0.3f, d.fly_v[1] * 0.3f, d.fly_v[2] * 0.3f}, spin[3] = {0, 0, 0};
        come_loose(d, v, spin);
        return;
    }
    // Out past the ground physics holds: it comes down where it was going.
    if (d.air_t > 6.0f) {
        d.flying = d.point = false;
        if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 200.0f);
    }
}

uint32_t Drops::throw_held(const std::string& item, const float pos[3], const float rot[4], const float vel[3],
                           const float spin[3], bool lit, double game_s) {
    Drop d;
    d.id = next_id_;
    d.item = item;
    d.count = 1;
    d.shape = Shape::Held;
    d.spawn_s = game_s;
    d.flying = true;
    d.lit = lit;
    for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k] = pos[k];
    for (int k = 0; k < 4; ++k) d.rot[k] = rot[k];
    add_flying_body(d, vel, spin);
    if (!d.body) return 0;
    for (int k = 0; k < 3; ++k) d.fly_v[k] = vel[k];
    // No drag until it touches something: the arc shown is the arc flown.
    physics_->set_body_damping(d.body, 0.0f, 0.0f);
    ++next_id_;
    d_.push_back(d);
    return d.id;
}

void Drops::spend_blow(uint32_t id) {
    for (Drop& d : d_) {
        if (d.id != id) continue;
        d.struck = true;
        if (physics_ && (d.point || d.stuck)) {   // a spear: it drops from where it struck
            const float v[3] = {-0.05f * d.fly_v[0], 0.5f, -0.05f * d.fly_v[2]}, spin[3] = {0, 0, 0};
            for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k];
            come_loose(d, v, spin);
            return;
        }
        if (!d.body || !physics_) return;
        float lin[3] = {0, 0, 0}, ang[3] = {0, 0, 0};
        physics_->body_velocity(d.body, lin, ang);
        const float back[3] = {-0.18f * lin[0], 1.5f, -0.18f * lin[2]};
        physics_->set_body_velocity(d.body, back, ang);
        return;
    }
}

void Drops::wake_held(uint32_t id) {
    for (Drop& d : d_) {
        if (d.id != id || d.shape != Shape::Held || d.flying || d.going) continue;
        const float zero[3] = {0, 0, 0};
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        if (d.stuck) {             // drawn out of what it was in
            const float back[3] = {0.0f, -0.25f, 0.0f};
            float b[3];
            qrot(d.rot, back, b);
            for (int k = 0; k < 3; ++k) d.pos[k] += b[k];
        }
        d.unheld = 0;
        come_loose(d, zero, zero);
        return;
    }
}

float Drops::path_distance(const float a0[3], const float a1[3], const float b0[3], const float b1[3]) {
    return seg_seg(a0, a1, b0, b1);
}

void Drops::add_flying_body(Drop& d, const float vel[3], const float spin[3]) {
    if (!physics_ || d.body) return;
    if (d.shape == Shape::Held) {
        const auto h = held_.find(d.item);
        if (h == held_.end() || h->second.hulls.empty()) return;
        d.body = physics_->add_compound(h->second.hulls, d.pos, d.rot, h->second.mass, vel, spin, h->second.friction,
                                        h->second.bounce);
        if (!d.body) return;
        physics_->watch_contacts(d.body, true);
        physics_->set_float_density(d.body, h->second.kg_m3);
        return;
    }
    const std::vector<float>& h = hull_[int(d.shape)];
    const float sc = scale_for(d);
    std::vector<float> pts(h.size());
    for (size_t i = 0; i < h.size(); ++i) pts[i] = h[i] * sc;
    // Nominal masses (ADR-018 decision 2): they matter only to how far a
    // blast throws one.
    float mass = 6.0f;
    if (d.shape == Shape::Haunch) mass = 1.2f;
    else if (d.shape == Shape::Fleece) mass = 0.6f;
    else if (d.shape == Shape::Branch) mass = 0.4f;
    else if (d.shape == Shape::Lump) mass = 4.0f;
    if (d.gib) mass = 520.0f * sc * sc * sc;   // flesh: a sphere of it, near enough
    if (d.shape == Shape::GibPebble) mass = 1100.0f * sc * sc * sc;   // rock, a flattened lump of it
    d.body = physics_->add_convex(pts.data(), unsigned(pts.size() / 3), d.pos, d.rot, mass, vel, spin);
    if (d.body) {
        physics_->watch_contacts(d.body, true);
        // What it is MADE of, for the sea (ADR-026 phase 0): the mass above
        // is nominal, so the body's own mass over its hull says nothing.
        const int s = int(d.shape);
        if (s >= 0 && s < 10) physics_->set_float_density(d.body, tune_.float_kg_m3[s]);
    }
}

uint32_t Drops::throw_out(const std::string& item, int count, const float pos[3], const float vel[3],
                          const float spin[3], double game_s) {
    if (count <= 0 || item.empty()) return 0;
    if (!physics_) return add(item, count, pos, game_s, shape_of(item));
    Drop d;
    d.id = next_id_++;
    d.item = item;
    d.count = count;
    d.shape = shape_of(item);
    d.spawn_s = game_s;
    d.flying = true;
    for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k] = pos[k];
    // A random orientation of its own, so a handful thrown together do not
    // leave in step: a unit quaternion from the id (Shoemake).
    const float u1 = hash01(d.id * 3u + 1u), u2 = hash01(d.id * 3u + 2u), u3 = hash01(d.id * 3u + 3u);
    const float a = std::sqrt(1.0f - u1), b = std::sqrt(u1);
    d.rot[0] = a * std::sin(6.2831853f * u2);
    d.rot[1] = a * std::cos(6.2831853f * u2);
    d.rot[2] = b * std::sin(6.2831853f * u3);
    d.rot[3] = b * std::cos(6.2831853f * u3);
    add_flying_body(d, vel, spin);
    if (!d.body) {                   // physics would not take it: set it down
        d.flying = false;
        if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
        d.rot[0] = d.rot[2] = 0.0f;
        const float l = std::sqrt(d.rot[1] * d.rot[1] + d.rot[3] * d.rot[3]);
        d.rot[1] /= l; d.rot[3] /= l;
        add_body(d);
    }
    d_.push_back(d);
    return d.id;
}

uint32_t Drops::throw_gib(int kind, float size, const float srgb[3], const float pos[3], const float vel[3],
                          const float spin[3], float life_s, float rest_life, float max_travel) {
    if (!physics_ || size <= 0.0f) return 0;
    // Past the cap the OLDEST goes, fading out where it lies.
    size_t live = 0;
    uint32_t oldest = 0;
    for (const Drop& d : d_)
        if (d.gib && !d.going) {
            ++live;
            if (!oldest || d.id < oldest) oldest = d.id;
        }
    if (live >= size_t(max_gibs_))
        for (Drop& d : d_)
            if (d.id == oldest) d.going = true;
    Drop d;
    d.id = next_id_++;
    d.gib = true;
    d.count = 1;
    d.shape = kind == 1 ? Shape::GibBone : (kind == 2 ? Shape::GibFleece : (kind == 3 ? Shape::GibPebble : Shape::GibMeat));
    d.rest_life = rest_life;
    d.max_travel = max_travel;
    for (int k = 0; k < 3; ++k) d.origin[k] = pos[k];
    d.size = size;
    d.own_tint = true;
    for (int k = 0; k < 3; ++k) d.tint[k] = srgb_to_linear(srgb[k]);
    d.life = life_s;
    d.flying = true;
    for (int k = 0; k < 3; ++k) d.pos[k] = d.prev[k] = pos[k];
    const float u1 = hash01(d.id * 3u + 1u), u2 = hash01(d.id * 3u + 2u), u3 = hash01(d.id * 3u + 3u);
    const float a = std::sqrt(1.0f - u1), b = std::sqrt(u1);
    d.rot[0] = a * std::sin(6.2831853f * u2);
    d.rot[1] = a * std::cos(6.2831853f * u2);
    d.rot[2] = b * std::sin(6.2831853f * u3);
    d.rot[3] = b * std::cos(6.2831853f * u3);
    add_flying_body(d, vel, spin);
    if (!d.body) return 0;
    d_.push_back(d);
    return d.id;
}

size_t Drops::pebbles() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.gib && d.shape == Shape::GibPebble && !d.going) ++n;
    return n;
}

size_t Drops::gibs() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.gib && !d.going) ++n;
    return n;
}

int Drops::shove(const float c[3], float radius, float speed, float lift) {
    if (!physics_ || radius <= 0.0f) return 0;
    int n = 0;
    for (Drop& d : d_) {
        if (d.flying || d.going || d.pulled || d.shape == Shape::Grave || d.shape == Shape::Held) continue;
        float dir[3] = {d.pos[0] - c[0], d.pos[1] - c[1], d.pos[2] - c[2]};
        const float dist = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (dist > radius) continue;
        const float fall = 1.0f - dist / radius;
        if (dist > 1e-4f) for (float& x : dir) x /= dist; else { dir[0] = 0.0f; dir[1] = 1.0f; dir[2] = 0.0f; }
        const float vel[3] = {dir[0] * speed * fall, dir[1] * speed * fall + lift * fall, dir[2] * speed * fall};
        const float spin[3] = {(hash01(d.id * 7u) - 0.5f) * 12.0f, (hash01(d.id * 7u + 1u) - 0.5f) * 6.0f,
                               (hash01(d.id * 7u + 2u) - 0.5f) * 12.0f};
        if (d.body) { physics_->remove_body(d.body); d.body = 0; }
        // Lifted a hair, so a drop lying ON the ground does not start inside it.
        d.pos[1] += 0.05f;
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        d.flying = true;
        d.air_t = 0.0f;
        d.still_t = 0.0f;
        d.free_t = 1e9f;
        add_flying_body(d, vel, spin);
        if (!d.body) { d.flying = false; d.pos[1] -= 0.05f; add_body(d); continue; }
        ++n;
    }
    return n;
}

size_t Drops::flying() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.flying) ++n;
    return n;
}

// A flying drop has come to rest: it becomes the drop it always was -- a
// pose, a count, a static collider if it is a bundle -- and MERGES into a
// resting drop of the same item nearby, so a hunt leaves piles and not a
// scatter of bodies (ADR-018 decision 1). May remove d_[i].
void Drops::settle(size_t i) {
    Drop& d = d_[i];
    if (d.body && physics_) physics_->remove_body(d.body);
    d.body = 0;
    d.flying = false;
    // Fell through an edit seam, or out of the world: back onto the ground.
    if (ground_) {
        const float g = ground_(d.pos[0], d.pos[2], d.pos[1] + 2.0f);
        if (d.pos[1] < g - 0.3f) d.pos[1] = g;
    }
    if (d.gib || d.shape == Shape::Held) return;   // a gib, or a thing thrown, lies where it lands, alone
    if (d.shape != Shape::Branch) {
        const float m2 = tune_.merge_m * tune_.merge_m;
        for (size_t j = 0; j < d_.size(); ++j) {
            if (j == i) continue;
            Drop& o = d_[j];
            if (o.going || o.flying || o.pulled || o.gib || o.item != d.item || o.shape != d.shape) continue;
            const float dx = o.pos[0] - d.pos[0], dy = o.pos[1] - d.pos[1], dz = o.pos[2] - d.pos[2];
            if (dx * dx + dy * dy + dz * dz > m2) continue;
            o.count += d.count;
            if (d.spawn_s > o.spawn_s) o.spawn_s = d.spawn_s;
            d_[i] = d_.back();
            d_.pop_back();
            return;
        }
    }
    add_body(d);
}

void Drops::catches(const float a[3], const float b[3], float radius, std::vector<Catch>& out) const {
    for (const Drop& d : d_) {
        if (!d.flying || d.going || d.gib || d.shape == Shape::Held || d.air_t < tune_.catch_grace_s || d.free_t < kAirborneGap) continue;
        float c[3], pc[3];
        centre_of(d, c);
        // Swept: last frame's middle to this frame's. A joint of meat at
        // 6 m/s moves ten centimetres a frame, a third of the capsule.
        const float off[3] = {c[0] - d.pos[0], c[1] - d.pos[1], c[2] - d.pos[2]};
        for (int k = 0; k < 3; ++k) pc[k] = d.prev[k] + off[k];
        const float r = radius + 0.5f * scale_of(d.shape) * (d.shape == Shape::Branch ? 0.2f : 0.6f);
        if (seg_seg(pc, c, a, b) > r) continue;
        Catch k;
        k.id = d.id;
        k.item = d.item;
        k.count = d.count;
        out.push_back(k);
    }
}

void Drops::cues(const float from[3], float reach, size_t max, std::vector<Cue>& out) const {
    out.clear();
    const float r2 = reach * reach;
    for (const Drop& d : d_) {
        if (!reachable(d) || d.flying || d.lit) continue;   // a burning torch needs no glint
        float c[3];
        centre_of(d, c);
        const float dx = c[0] - from[0], dy = c[1] - from[1], dz = c[2] - from[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > r2) continue;
        Cue q;
        q.id = d.id;
        for (int k = 0; k < 3; ++k) q.pos[k] = c[k];
        q.radius = 0.5f * scale_for(d) * (d.shape == Shape::Branch ? 0.5f : 0.6f);
        q.d2 = d2;
        out.push_back(q);
    }
    if (out.size() > max) {
        std::partial_sort(out.begin(), out.begin() + std::ptrdiff_t(max), out.end(),
                          [](const Cue& a, const Cue& b) { return a.d2 < b.d2; });
        out.resize(max);
    }
}

float Drops::extent_of(const Drop& d) const {
    // The touch catch's own figure for a heap (0.6 of its half size); a
    // branch is a stick, so its HALF LENGTH -- a hand reaching its end is a
    // hand on it.
    return 0.5f * scale_for(d) * (d.shape == Shape::Branch ? 0.8f : 0.6f);
}

void Drops::within(const float a[3], const float b[3], float body_r, float reach, std::vector<Catch>& out) const {
    for (const Drop& d : d_) {
        if (!reachable(d) || d.shape == Shape::Held) continue;   // what they threw is taken with E
        // Still in the air: only once it has left whatever threw it, as
        // the touch catch waits (a kill's loot is not swept out of the
        // body that is throwing it).
        if (d.flying && d.air_t < tune_.catch_grace_s) continue;
        float c[3];
        centre_of(d, c);
        if (seg_seg(c, c, a, b) - body_r - extent_of(d) > reach) continue;
        Catch k;
        k.id = d.id;
        k.item = d.item;
        k.count = d.count;
        out.push_back(k);
    }
}

void Drops::set_middle(Drop& d, const float c[3]) const {
    float m[3];
    centre_of(d, m);
    for (int k = 0; k < 3; ++k) d.pos[k] += c[k] - m[k];
}

uint32_t Drops::pull(uint32_t id, int want, const float target[3], PullBy by, int player) {
    size_t i = 0;
    while (i < d_.size() && d_[i].id != id) ++i;
    if (i == d_.size() || !reachable(d_[i])) return 0;
    if (want > 0 && want < d_[i].count) {
        // Part of a pile: that much of it goes, and the pile stays a pile.
        Drop part = d_[i];
        part.id = next_id_++;
        part.count = want;
        part.body = 0;
        d_[i].count -= want;
        d_.push_back(part);
        i = d_.size() - 1;
    }
    Drop& d = d_[i];
    if (d.body && physics_) physics_->remove_body(d.body);
    d.body = 0;
    d.flying = d.point = d.stuck = d.swept = d.grounded = false;
    d.pulled = true;
    d.puller = player;
    d.by = by;
    d.pull_t = 0.0f;
    centre_of(d, d.pull_from);
    float s = 0.0f;
    for (int k = 0; k < 3; ++k) s += (target[k] - d.pull_from[k]) * (target[k] - d.pull_from[k]);
    d.pull_s = (std::min)(tune_.pull_max_s, tune_.pull_s + tune_.pull_s_per_m * std::sqrt(s));
    return d.id;
}

void Drops::pulls(float dt, const std::vector<Target>& targets, std::vector<Arrival>& out) {
    out.clear();
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (!d.pulled) continue;
        const float* target = nullptr;
        for (const Target& t : targets)
            if (t.player == d.puller) target = t.at;
        if (!target) { let_fall(d.id); continue; }
        float s = 0.0f;
        for (int k = 0; k < 3; ++k) s += (target[k] - d.pull_from[k]) * (target[k] - d.pull_from[k]);
        if (s > kPullLost * kPullLost) { let_fall(d.id); continue; }
        d.pull_t += dt;
        const float u = (std::min)(1.0f, d.pull_t / d.pull_s);
        const float e = u * u;                                    // from rest, faster all the way
        float c[3];
        for (int k = 0; k < 3; ++k) c[k] = d.pull_from[k] + (target[k] - d.pull_from[k]) * e;
        c[1] += tune_.pull_lift_m * 4.0f * u * (1.0f - u);        // up off the ground, and in
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        set_middle(d, c);
        // Smaller over the last of it, or a heap of logs swallows the body.
        d.shrink = 1.0f - (1.0f - tune_.pull_shrink) * e;
        if (u < 1.0f) continue;
        Arrival a;
        a.player = d.puller;
        a.id = d.id;
        a.item = d.item;
        a.count = d.count;
        a.by = d.by;
        a.held = d.shape == Shape::Held;
        a.wear = d.wear;
        out.push_back(a);
    }
}

void Drops::let_fall(uint32_t id, const float* target, float body_r) {
    for (Drop& d : d_) {
        if (d.id != id || !d.pulled) continue;
        d.pulled = false;
        float vel[3] = {0, 0, 0};
        const float spin[3] = {(hash01(d.id * 7u) - 0.5f) * 5.0f, 0.0f, (hash01(d.id * 7u + 2u) - 0.5f) * 5.0f};
        if (target) {
            // It is INSIDE the player: put down beside them, back the way it
            // came, or the first way round from there with nothing in it.
            const float out = body_r + extent_of(d) + 0.1f;
            float bx = d.pull_from[0] - target[0], bz = d.pull_from[2] - target[2];
            const float l = std::sqrt(bx * bx + bz * bz);
            if (l > 1e-3f) { bx /= l; bz /= l; } else { bx = 1.0f; bz = 0.0f; }
            float c[3] = {target[0], target[1], target[2]};
            for (int k = 0; k < 8; ++k) {
                static const float cs[8] = {1.0f, 0.7071f, 0.7071f, 0.0f, 0.0f, -0.7071f, -0.7071f, -1.0f};
                static const float sn[8] = {0.0f, 0.7071f, -0.7071f, 1.0f, -1.0f, 0.7071f, -0.7071f, 0.0f};
                const float x = bx * cs[k] - bz * sn[k], z = bx * sn[k] + bz * cs[k];
                const float dir[3] = {x, 0.0f, z};
                if (physics_ && physics_->static_sweep(target, dir, out, 0.15f) >= 0.0f) continue;
                c[0] = target[0] + x * out;
                c[2] = target[2] + z * out;
                vel[0] = x * 0.8f;
                vel[1] = 0.6f;
                vel[2] = z * 0.8f;
                break;
            }
            set_middle(d, c);
        }
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        come_loose(d, vel, spin);
        if (!d.body) {                   // no physics: set down, as throw_out does
            if (ground_) d.pos[1] = ground_(d.pos[0], d.pos[2], d.pos[1] + 1.0f);
            add_body(d);
        }
        return;
    }
}

void Drops::let_all_fall(int player) {
    for (size_t i = 0; i < d_.size(); ++i)
        if (d_[i].pulled && d_[i].puller == player) let_fall(d_[i].id);
}
void Drops::set_thrower(uint32_t id, int player) {
    for (Drop& d : d_)
        if (d.id == id) d.thrower = player;
}

size_t Drops::pulling() const {
    size_t n = 0;
    for (const Drop& d : d_) if (d.pulled) ++n;
    return n;
}

void Drops::update(float dt, double game_s) {
    for (Drop& d : d_) {
        d.pop = (std::min)(1.0f, d.pop + dt / kPopS);
        if (!d.pulled) d.shrink = (std::min)(1.0f, d.shrink + dt / 0.15f);   // let fall: its own size again
    }
    // Thrown drops first: pose from physics, then whether they are in the
    // air, still, or done flying.
    if (physics_) {
        const std::vector<PhysicsWorld::Touch>& touch = physics_->touches();
        for (size_t i = 0; i < d_.size();) {
            Drop& d = d_[i];
            d.swept = false;
            if (d.stuck) d.still_t += dt;      // how long it has been in there
            if (d.flying && d.point) {
                for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
                if (dt > 0.0f) fly_point(d, dt);
                ++i;
                continue;
            }
            if (!d.flying || !d.body) { ++i; continue; }
            for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
            bool active = true;
            physics_->body_pose(d.body, d.pos, d.rot, active);
            d.air_t += dt;
            bool touched = false;
            for (const PhysicsWorld::Touch& t : touch)
                if (t.body == d.body) { touched = true; break; }
            d.grounded = physics_->on_ground(d.body);
            if (d.shape == Shape::Held) touched = touched || physics_->in_contact(d.body);
            // Its velocity as well: physics reports a contact as it BEGINS and
            // leaves out a speculative one, so a fast glancing bounce was
            // never reported and the thing flew on "untouched" to its second.
            // Nothing but gravity acts on it in the air, so any other change
            // is a knock (or the water).
            if (!touched && d.shape == Shape::Held && untouched(d)) {
                float v[3] = {0, 0, 0}, w[3] = {0, 0, 0};
                physics_->body_velocity(d.body, v, w);
                touched = std::fabs(v[0] - d.fly_v[0]) > 0.25f || std::fabs(v[2] - d.fly_v[2]) > 0.25f ||
                          v[1] > d.fly_v[1] + 0.25f;
                for (int k = 0; k < 3; ++k) d.fly_v[k] = v[k];
            }
            // Lying or sliding in the grass a stick is dragged at, which stops
            // it rolling; in the air, before a bounce or after it, it is not.
            if (d.shape == Shape::Held)
                physics_->set_body_damping(d.body, d.grounded ? 0.35f : 0.0f, d.grounded ? 2.2f : 0.0f);
            d.free_t = touched ? 0.0f : d.free_t + dt;
            float lin[3] = {0, 0, 0}, ang[3] = {0, 0, 0};
            physics_->body_velocity(d.body, lin, ang);
            const float sp = std::sqrt(lin[0] * lin[0] + lin[1] * lin[1] + lin[2] * lin[2]);
            d.still_t = sp < tune_.settle_speed ? d.still_t + dt : 0.0f;
            // AFLOAT (ADR-026 phase 0): in the water and lighter than it, so
            // the sea is what holds it up. It keeps its body for as long as
            // that lasts -- settling it would freeze it, static, on a surface
            // that moves. Asleep or not: Jolt sleeps a floating body between
            // waves (physics wakes it when its water moves), and a sleeping
            // body costs nothing. One that SANK (meat, stone) is in the water
            // and not afloat, and settles on the bed as on land. Not "in the
            // water and touching nothing": Jolt reports a contact only as it
            // begins, so a stone lying on the bed touches nothing after the
            // first frame and never settled.
            if (physics_->afloat(d.body)) {
                d.still_t = 0.0f;
                d.air_t = (std::min)(d.air_t, tune_.catch_grace_s + 0.5f);
                ++i;
                continue;
            }
            // SINKING through it: meat goes down at half a metre a second,
            // so air_max_s would freeze it half way to the bed. It settles
            // once it is ON the bed -- asleep, or still and within half a
            // metre of the edited ground under it -- and not before.
            if (physics_->in_water(d.body)) {
                d.air_t = (std::min)(d.air_t, tune_.catch_grace_s + 0.5f);
                const bool on_bed = !ground_ || d.pos[1] < ground_(d.pos[0], d.pos[2], d.pos[1] + 0.5f) + 0.5f;
                if (active && !(on_bed && d.still_t >= tune_.settle_s)) { ++i; continue; }
            }
            if (!active || d.still_t >= tune_.settle_s || d.air_t >= tune_.air_max_s) {
                settle(i);          // may swap the last drop into i
                continue;
            }
            ++i;
        }
    }
    // A gib's life is seconds, not game days: it is a moment.
    for (Drop& d : d_)
        if (d.gib && !d.going) {
            const bool pebble = d.shape == Shape::GibPebble;
            d.age += dt;
            // A pebble: a moment after it stops, or once it has gone too far.
            if (!d.flying && d.rest_life >= 0.0f) {
                d.rest_t += dt;
                if (d.rest_t >= d.rest_life) {
                    d.going = true;
                    if (pebble) ++pebble_ends_.rested;
                    continue;
                }
            }
            if (d.max_travel > 0.0f) {
                const float dx = d.pos[0] - d.origin[0], dy = d.pos[1] - d.origin[1], dz = d.pos[2] - d.origin[2];
                if (dx * dx + dy * dy + dz * dz > d.max_travel * d.max_travel) {
                    d.going = true;
                    if (pebble) ++pebble_ends_.too_far;
                    continue;
                }
            }
            if (d.age >= d.life) {
                d.going = true;
                if (pebble) ++pebble_ends_.aged;
            }
        }
    const double gone_at = double(tune_.despawn_days) * kDay;
    size_t spent = 0;
    Drop* oldest = nullptr;
    for (Drop& d : d_) {
        if (d.stays_s <= 0.0f || d.going || d.point) continue;
        d.stood_s += dt;
        if (d.stood_s > d.stays_s) { d.going = true; continue; }
        ++spent;
        if (!oldest || d.stood_s > oldest->stood_s) oldest = &d;
    }
    if (spent > kMaxSpent) oldest->going = true;
    // Nothing else moves and nothing ticks: a drop is a pose, a count and a
    // static collider. All this does is notice the ones whose time is up.
    for (size_t i = 0; i < d_.size();) {
        Drop& d = d_[i];
        if (!d.going && !d.pulled && !d.gib && d.shape != Shape::Grave && d.shape != Shape::Held && game_s - d.spawn_s > gone_at) d.going = true;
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
        if (d.going || d.gib || d.pulled || d.stays_s > 0.0f) continue;
        // Its middle: the pose is on the ground and the heap is about a
        // quarter of its own length tall; a branch lies flat, a stick long.
        const bool br = d.shape == Shape::Branch;
        // A flying one gets a third more: the crosshair is chasing it.
        const float r = radius_of(d.shape) * (d.flying ? 1.33f : 1.0f);
        float c[3];
        centre_of(d, c);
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
        out.grave = d.shape == Shape::Grave;
        out.held = d.shape == Shape::Held;
        out.owner = d.owner;
        found = true;
    }
    return found;
}

int Drops::take(uint32_t id, int want) {
    for (size_t i = 0; i < d_.size(); ++i) {
        Drop& d = d_[i];
        if (d.id != id || d.going || d.shape == Shape::Grave) continue;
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
    for (int sh = 0; sh < kShapes; ++sh) counts_[frame][sh] = 0;
    drawn_ = 0;
    if (!ready_ || d_.empty()) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    DropGpu* out = inst_cpu_[frame];
    UINT n = 0;
    std::unordered_map<uint32_t, std::array<float, 8>> xf_now;
    // One range per shape, one after another: a draw each.
    for (int sh = 0; sh < kShapes; ++sh) {
        const Shape want = Shape(sh);
        if (want == Shape::Held) continue;   // the character renderer's to draw
        const float bound = scale_of(want) * 0.8f;
        UINT here = 0;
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
            // The pop: from 80% through a swell past full and back, eased.
            {
                const float t = d.pop;
                const float e = 1.0f - (1.0f - t) * (1.0f - t);
                g.scale = scale_for(d) * (0.8f + 0.2f * e + 0.09f * std::sin(3.14159265f * e)) * d.shrink;
            }
            for (int k = 0; k < 4; ++k) g.rot[k] = d.rot[k];
            const float* t = d.own_tint ? d.tint : tint_of(d.item);
            for (int k = 0; k < 3; ++k) g.tint[k] = t[k];
            g.fade = d.fade;
            // The scan row rides in the fade's integer part (DropGpu has no
            // word to spare): fade + 4 x (row + 1), so 0 means none and the
            // fade, always in [0, 1], comes back exactly.
            if (scan_row_ >= 0 && d.shape == Shape::Bundle && !d.own_tint) {
                bool sc = false;
                for (const std::string& s : scanned_) if (s == d.item) { sc = true; break; }
                if (sc) g.fade += 4.0f * float(scan_row_ + 1);
            }
            // Where it was last frame (motion vectors); new in view, here.
            {
                const auto was = prev_xf_.find(d.id);
                const float* w = was != prev_xf_.end() ? was->second.data() : nullptr;
                for (int k = 0; k < 3; ++k) g.prev_pos[k] = w ? w[k] : g.pos[k];
                g.prev_scale = w ? w[3] : g.scale;
                for (int k = 0; k < 4; ++k) g.prev_rot[k] = w ? w[4 + k] : g.rot[k];
                xf_now[d.id] = {g.pos[0], g.pos[1], g.pos[2], g.scale, g.rot[0], g.rot[1], g.rot[2], g.rot[3]};
            }
            out[n++] = g;
            ++here;
        }
        counts_[frame][sh] = here;
    }
    prev_xf_.swap(xf_now);
    drawn_ = n;
}

void Drops::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || drawn_ == 0) return;
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    UINT at = 0;
    for (int sh = 0; sh < kShapes; ++sh) {
        const UINT c = counts_[frame][sh];
        if (!c) continue;
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(at) * sizeof(DropGpu));
        cmd->DrawIndexedInstanced(count_[sh], c, first_[sh], 0, 0);
        at += c;
    }
}

bool Drops::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    // 002: a shape byte; 003: a flags byte (1: still flying, ADR-018);
    // 004: a grave's owner and contents after its flags; 005: how worn a held
    // thing is, and each thing in a grave.
    const char magic[8] = {'D', 'R', 'O', 'P', 'S', '0', '0', '5'};
    std::fwrite(magic, 1, 8, f);
    std::fwrite(&field_id, 8, 1, f);
    uint32_t n = 0;
    for (const Drop& d : d_) if (!d.going && !d.gib && d.stays_s <= 0.0f) ++n;
    std::fwrite(&n, 4, 1, f);
    for (const Drop& d : d_) {
        if (d.going || d.gib || d.stays_s > 0.0f) continue;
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
        // On its way into the bag, it is not in it: it loads falling.
        const uint8_t flags = uint8_t((d.flying || d.pulled ? 1u : 0u) | (d.lit ? 2u : 0u) | (d.stuck ? 4u : 0u));   // 2: a thrown torch, burning; 4: a spear, stuck in
        std::fwrite(&flags, 1, 1, f);
        std::fwrite(&d.wear, 4, 1, f);
        if (d.shape == Shape::Grave) {
            const uint32_t olen = uint32_t(d.owner.size());
            std::fwrite(&olen, 4, 1, f);
            std::fwrite(d.owner.data(), 1, olen, f);
            const uint32_t nc = uint32_t(d.contents.size());
            std::fwrite(&nc, 4, 1, f);
            for (const auto& c : d.contents) {
                const uint32_t il = uint32_t(c.item.size());
                std::fwrite(&il, 4, 1, f);
                std::fwrite(c.item.data(), 1, il, f);
                const int32_t cc = c.count;
                std::fwrite(&cc, 4, 1, f);
                std::fwrite(&c.wear, 4, 1, f);
            }
        }
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) { error = std::string("could not finish writing ") + path; return false; }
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
        (std::memcmp(magic, "DROPS001", 8) != 0 && std::memcmp(magic, "DROPS002", 8) != 0 &&
         std::memcmp(magic, "DROPS003", 8) != 0 && std::memcmp(magic, "DROPS004", 8) != 0 &&
         std::memcmp(magic, "DROPS005", 8) != 0)) {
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
        uint8_t flags = 0;
        if (magic[7] >= '2') {
            uint8_t shape = 0;
            if (std::fread(&shape, 1, 1, f) != 1) break;
            d.shape = shape <= uint8_t(Shape::Fleece) || shape == uint8_t(Shape::Grave) ||
                              shape == uint8_t(Shape::Lump) || shape == uint8_t(Shape::Held) ? Shape(shape) : Shape::Bundle;
        }
        if (magic[7] >= '3' && std::fread(&flags, 1, 1, f) != 1) break;
        if (magic[7] >= '5' && std::fread(&d.wear, 4, 1, f) != 1) break;
        if (d.shape == Shape::Grave) {
            if (magic[7] < '4') continue;   // cannot be: graves began with 004
            uint32_t olen = 0, nc = 0;
            if (std::fread(&olen, 4, 1, f) != 1 || olen > 128) break;
            d.owner.assign(olen, '\0');
            if (olen && std::fread(&d.owner[0], 1, olen, f) != olen) break;
            if (std::fread(&nc, 4, 1, f) != 1 || nc > 1024) break;
            bool bad = false;
            for (uint32_t k = 0; k < nc && !bad; ++k) {
                uint32_t il = 0;
                int32_t cc = 0;
                if (std::fread(&il, 4, 1, f) != 1 || il > 128) { bad = true; break; }
                std::string iid(il, '\0');
                if (il && std::fread(&iid[0], 1, il, f) != il) { bad = true; break; }
                if (std::fread(&cc, 4, 1, f) != 1) { bad = true; break; }
                float cw = 0.0f;
                if (magic[7] >= '5' && std::fread(&cw, 4, 1, f) != 1) { bad = true; break; }
                d.contents.push_back({iid, int(cc), cw});
            }
            if (bad) break;
            d.own_tint = true;
            d.tint[0] = srgb_to_linear(0.46f);
            d.tint[1] = srgb_to_linear(0.46f);
            d.tint[2] = srgb_to_linear(0.44f);
        }
        d.id = next_id_++;
        d.item = item;
        d.count = c;
        for (int k = 0; k < 3; ++k) d.prev[k] = d.pos[k];
        if (d.shape == Shape::Held) {
            d.lit = (flags & 2u) != 0;
            d.stuck = (flags & 4u) != 0;
            d.struck = true;          // a load is not a throw
        }
        if (flags & 1u) {
            // Saved mid-flight: it falls the rest of the way from where it
            // was, at rest (ADR-018 decision 4).
            d.flying = true;
            const float zero[3] = {0, 0, 0};
            add_flying_body(d, zero, zero);
            if (!d.body) d.flying = false;
        }
        // Otherwise exactly where it was set down, collider and all: no
        // ground march (the pose is the answer already) and no falling.
        if (!d.flying) add_body(d);
        d_.push_back(d);
    }
    std::fclose(f);
    return true;
}

}  // namespace engine

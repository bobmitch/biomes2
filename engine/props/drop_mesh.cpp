#include "engine/props/drop_mesh.h"

#include <algorithm>
#include <cmath>

namespace engine {

namespace {

using Vertex = DropMesh::Vertex;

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

// A bundle: three short logs in a heap, in a unit box one across and with
// its base at y = 0. "Nothing new is modelled" is the felled pieces' own
// rule and this is the same bargain -- a drop is recognisably firewood from
// three cylinders, and the tint is what says which material it is.
void build_model(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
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
void build_branch(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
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
void build_haunch(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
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
void build_fleece(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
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
void build_gib(int kind, std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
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
void build_grave(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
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
void build_lump(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float c0[3] = {-0.06f, 0.24f, 0.0f}, r0[3] = {0.36f, 0.26f, 0.30f};
    const float c1[3] = {0.2f, 0.2f, 0.1f}, r1[3] = {0.24f, 0.2f, 0.22f};
    lumpy(v, idx, c0, r0, 0.22f, 701u, 8.0f, 7, 10);
    lumpy(v, idx, c1, r1, 0.25f, 709u, 8.0f, 6, 9);
}

// A surface of revolution about +y, its outline (radius, height) pairs from the foot
// up, with `fold` of radius gathered into `folds` pleats towards the top.
void turned(std::vector<Vertex>& v, std::vector<uint32_t>& idx, const float (*out)[2], int n, float fold, int folds, float mat) {
    const int kSegs = 30;
    const uint32_t base = uint32_t(v.size());
    for (int i = 0; i < n; ++i) {
        const int a = std::max(0, i - 1), b = std::min(n - 1, i + 1);
        const float dr = out[b][0] - out[a][0], dy = out[b][1] - out[a][1];
        const float l = std::max(1e-5f, std::sqrt(dr * dr + dy * dy));
        const float up = float(i) / float(n - 1);
        for (int j = 0; j <= kSegs; ++j) {
            const float ph = 6.2831853f * float(j) / float(kSegs);
            const float r = out[i][0] * (1.0f + fold * up * up * std::cos(ph * float(folds)) + 0.05f * std::sin(ph * 2.0f + 1.0f));
            Vertex x = {};
            x.pos[0] = r * std::cos(ph);
            x.pos[1] = out[i][1];
            x.pos[2] = r * std::sin(ph);
            x.nrm[0] = dy / l * std::cos(ph);
            x.nrm[1] = -dr / l;
            x.nrm[2] = dy / l * std::sin(ph);
            x.mat = mat;
            v.push_back(x);
        }
    }
    for (int i = 0; i + 1 < n; ++i)
        for (int j = 0; j < kSegs; ++j) {
            const uint32_t a = base + uint32_t(i * (kSegs + 1) + j), b = a + uint32_t(kSegs + 1);
            idx.push_back(a); idx.push_back(b); idx.push_back(a + 1);
            idx.push_back(a + 1); idx.push_back(b); idx.push_back(b + 1);
        }
}

// A POUCH: soft leather (mat 10) drawn up at the neck, its mouth flaring over the cord,
// which is the item's colour (mat 0). A unit tall, base at y = 0.
void build_pouch(std::vector<Vertex>& v, std::vector<uint32_t>& idx) {
    const float out[][2] = {{0.02f, 0.01f}, {0.26f, 0.0f}, {0.37f, 0.07f}, {0.42f, 0.20f}, {0.41f, 0.34f}, {0.34f, 0.48f},
                            {0.22f, 0.60f}, {0.11f, 0.67f}, {0.085f, 0.71f}, {0.13f, 0.78f}, {0.20f, 0.88f}, {0.17f, 0.90f}, {0.03f, 0.76f}};
    turned(v, idx, out, int(sizeof out / sizeof out[0]), 0.16f, 9, 10.0f);
    const float cord[][2] = {{0.10f, 0.645f}, {0.155f, 0.66f}, {0.17f, 0.70f}, {0.155f, 0.74f}, {0.10f, 0.755f}};
    turned(v, idx, cord, 5, 0.0f, 1, 0.0f);
}

DropMesh build_all() {
    DropMesh m;
    for (int sh = 0; sh < Drops::kShapes; ++sh) {
        const size_t v0 = m.v.size();
        m.first[sh] = uint32_t(m.idx.size());
        switch (Drops::Shape(sh)) {
            case Drops::Shape::Bundle: build_model(m.v, m.idx); break;
            case Drops::Shape::Branch: build_branch(m.v, m.idx); break;
            case Drops::Shape::Haunch: build_haunch(m.v, m.idx); break;
            case Drops::Shape::Fleece: build_fleece(m.v, m.idx); break;
            case Drops::Shape::GibMeat: build_gib(0, m.v, m.idx); break;
            case Drops::Shape::GibBone: build_gib(1, m.v, m.idx); break;
            case Drops::Shape::GibFleece: build_gib(2, m.v, m.idx); break;
            case Drops::Shape::Grave: build_grave(m.v, m.idx); break;
            case Drops::Shape::Lump: build_lump(m.v, m.idx); break;
            case Drops::Shape::GibPebble: build_gib(3, m.v, m.idx); break;
            case Drops::Shape::Pouch: build_pouch(m.v, m.idx); break;
            case Drops::Shape::Held: break;   // drawn by the character renderer
        }
        m.count[sh] = uint32_t(m.idx.size()) - m.first[sh];
        // The hull and the middle, in unit space, from the same vertices:
        // what flies is what is drawn (ADR-018 decision 2). Thinned to at
        // most 96 points -- Jolt builds the hull from them, and a lumpy
        // ellipsoid's 165 vertices say nothing 96 do not.
        const size_t nv = m.v.size() - v0, step = nv > 96 ? (nv + 95) / 96 : 1;
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (size_t i = v0; i < m.v.size(); ++i)
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], m.v[i].pos[k]);
                hi[k] = std::max(hi[k], m.v[i].pos[k]);
            }
        for (size_t i = v0; i < m.v.size(); i += step)
            for (int k = 0; k < 3; ++k) m.hull[sh].push_back(m.v[i].pos[k]);
        for (int k = 0; k < 3; ++k) m.mid[sh][k] = 0.5f * (lo[k] + hi[k]);
    }
    return m;
}

}  // namespace

const DropMesh& drop_mesh() {
    static const DropMesh m = build_all();
    return m;
}

}  // namespace engine

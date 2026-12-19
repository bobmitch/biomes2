// ---------------------------------------------------------------------------
// A procedural body's mesh, shared by the four-legged animals (quadruped.cpp,
// ADR-017 decision 5) and the eagle (bird.cpp, ADR-022): small vector maths,
// value noise, quaternions, the PACKED MATERIAL (bit 31, a shading class in
// bits 24..30, sRGB in the low 24 -- character.hlsl reads it), and a Builder
// that adds joints with identity binds and lofts skinned TUBES of rings.
// Moved here unchanged from quadruped.cpp when the eagle needed it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_CHARACTER_PROC_BODY_H
#define ENGINE_CHARACTER_PROC_BODY_H

#include "engine/character/character_model.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace engine {
namespace proc {


const float kPi = 3.14159265f;
const uint32_t kProcMaterialBit = 0x80000000u;

struct V3 {
    float x = 0, y = 0, z = 0;
};
inline V3 v3(float x, float y, float z) { V3 r; r.x = x; r.y = y; r.z = z; return r; }
inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline V3 norm(V3 a) {
    const float l = std::sqrt(dot(a, a));
    return l > 1e-9f ? a * (1.0f / l) : v3(0, 1, 0);
}
inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smooth(float e0, float e1, float x) {
    const float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// Value noise in 3D from an integer hash: the fleece's lumps.
inline float hash3(int x, int y, int z) {
    uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ uint32_t(z) * 0xCB1AB31Fu;
    h ^= h >> 13;
    h *= 0x5BD1E995u;
    h ^= h >> 15;
    return float(h & 0xFFFFFFu) / float(0xFFFFFF);
}
inline float vnoise(V3 p) {
    const int ix = int(std::floor(p.x)), iy = int(std::floor(p.y)), iz = int(std::floor(p.z));
    const float fx = p.x - float(ix), fy = p.y - float(iy), fz = p.z - float(iz);
    const float ux = fx * fx * (3 - 2 * fx), uy = fy * fy * (3 - 2 * fy), uz = fz * fz * (3 - 2 * fz);
    float r = 0.0f;
    for (int k = 0; k < 8; ++k) {
        const int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        const float w = (dx ? ux : 1 - ux) * (dy ? uy : 1 - uy) * (dz ? uz : 1 - uz);
        r += w * hash3(ix + dx, iy + dy, iz + dz);
    }
    return r;
}

inline void mix3(const float a[3], const float b[3], float t, float out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = a[k] + (b[k] - a[k]) * t;
}

inline uint32_t pack(uint32_t cls, const float srgb[3]) {
    uint32_t c = 0;
    for (int k = 0; k < 3; ++k) {
        const int v = int(clamp01(srgb[k]) * 255.0f + 0.5f);
        c |= uint32_t(v) << (16 - 8 * k);
    }
    return kProcMaterialBit | ((cls & 0x7Fu) << 24) | c;
}

struct Builder {
    CharacterModel& m;
    explicit Builder(CharacterModel& mm) : m(mm) {}

    int joint(const char* name, int parent, V3 p) {
        CharacterJoint j;
        j.name = name;
        j.parent = parent;
        const V3 pp = parent >= 0 ? v3(m.joints[size_t(parent)].rest_p[0], m.joints[size_t(parent)].rest_p[1],
                                       m.joints[size_t(parent)].rest_p[2])
                                  : v3(0, 0, 0);
        const V3 t = p - pp;
        j.t[0] = t.x; j.t[1] = t.y; j.t[2] = t.z;
        j.rest_p[0] = p.x; j.rest_p[1] = p.y; j.rest_p[2] = p.z;
        // The bind is a pure translation (every rest rotation identity).
        const float ib[12] = {1, 0, 0, -p.x, 0, 1, 0, -p.y, 0, 0, 1, -p.z};
        std::memcpy(j.inv_bind, ib, sizeof ib);
        m.joints.push_back(j);
        return int(m.joints.size()) - 1;
    }

    // One ring of a tube: its middle, a frame (u x v = the way the tube
    // runs), radii, two joints and the second's weight.
    struct Ring {
        V3 c, u, v;
        float ru = 0.0f, rv = 0.0f;
        int j0 = 0, j1 = 0;
        float w1 = 0.0f;
    };
    // What a vertex is: its class, colour and the shader's u (fleece amount
    // or horn ridge), from the ring index, the fraction round and where it
    // is. And how far its radius is pushed out (the fleece's lumps).
    struct Look {
        uint32_t cls = 0;
        float rgb[3] = {1, 1, 1};
        float u = 0.0f;
        float v = -1.0f;      // the saddle's field (> 0 inside); -1 nowhere near
        float push = 1.0f;
    };
    template <class F>
    void tube(const std::vector<Ring>& rings, int sides, F look, bool cap0, bool cap1) {
        const uint32_t base = uint32_t(m.vertices.size());
        const int n = int(rings.size());
        for (int i = 0; i < n; ++i) {
            const Ring& r = rings[size_t(i)];
            for (int a = 0; a < sides; ++a) {
                const float ang = 2.0f * kPi * float(a) / float(sides);
                const float ca = std::cos(ang), sa = std::sin(ang);
                const V3 dir = r.u * ca + r.v * sa;
                const V3 p0 = r.c + r.u * (ca * r.ru) + r.v * (sa * r.rv);
                Look lk = look(i, ca, sa, p0);
                const V3 p = r.c + (p0 - r.c) * lk.push;
                add_vertex(p, dir, r.j0, r.j1, r.w1, lk);
            }
        }
        for (int i = 0; i + 1 < n; ++i)
            for (int a = 0; a < sides; ++a) {
                const uint32_t a0 = base + uint32_t(i * sides + a), a1 = base + uint32_t(i * sides + (a + 1) % sides);
                const uint32_t b0 = a0 + uint32_t(sides), b1 = a1 + uint32_t(sides);
                tri(a0, a1, b0);
                tri(a1, b1, b0);
            }
        auto cap = [&](int i, bool end) {
            const Ring& r = rings[size_t(i)];
            const V3 d = norm(cross(r.u, r.v));
            const float bulge = 0.5f * std::min(r.ru, r.rv);
            const V3 c = r.c + d * (end ? bulge : -bulge);
            Look lk = look(i, 0.0f, 0.0f, c);
            lk.push = 1.0f;
            const uint32_t ci = uint32_t(m.vertices.size());
            add_vertex(c, d * (end ? 1.0f : -1.0f), r.j0, r.j1, r.w1, lk);
            const uint32_t ring = base + uint32_t(i * sides);
            for (int a = 0; a < sides; ++a) {
                const uint32_t p = ring + uint32_t(a), q = ring + uint32_t((a + 1) % sides);
                if (end) tri(ci, p, q);
                else tri(ci, q, p);
            }
        };
        if (cap0) cap(0, false);
        if (cap1) cap(n - 1, true);
    }

    void add_vertex(V3 p, V3 n, int j0, int j1, float w1, const Look& lk) {
        CharacterVertex v = {};
        v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
        v.nrm[0] = n.x; v.nrm[1] = n.y; v.nrm[2] = n.z;
        v.uv[0] = lk.u;
        v.uv[1] = lk.v;
        const int wb = int(clamp01(w1) * 255.0f + 0.5f);
        v.joints[0] = uint8_t(j0);
        v.joints[1] = uint8_t(j1);
        v.weights[0] = uint8_t(255 - wb);
        v.weights[1] = uint8_t(wb);
        v.material = pack(lk.cls, lk.rgb);
        m.vertices.push_back(v);
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) {
        m.indices.push_back(a);
        m.indices.push_back(b);
        m.indices.push_back(c);
    }

    // A frame for a tube running along d: u is `hint` made square to it.
    static void frame(V3 d, V3 hint, V3& u, V3& v) {
        u = norm(hint - d * dot(hint, d));
        v = cross(d, u);   // u x (d x u) = d
    }

    // Smooth normals from the faces, over each part's own vertices.
    void normals() {
        std::vector<V3> acc(m.vertices.size());
        for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            const CharacterVertex& a = m.vertices[m.indices[i]];
            const CharacterVertex& b = m.vertices[m.indices[i + 1]];
            const CharacterVertex& c = m.vertices[m.indices[i + 2]];
            const V3 pa = v3(a.pos[0], a.pos[1], a.pos[2]), pb = v3(b.pos[0], b.pos[1], b.pos[2]),
                     pc = v3(c.pos[0], c.pos[1], c.pos[2]);
            const V3 f = cross(pb - pa, pc - pa);
            for (int k = 0; k < 3; ++k) acc[m.indices[i + size_t(k)]] = acc[m.indices[i + size_t(k)]] + f;
        }
        for (size_t i = 0; i < acc.size(); ++i) {
            const V3 n = norm(acc[i]);
            m.vertices[i].nrm[0] = n.x;
            m.vertices[i].nrm[1] = n.y;
            m.vertices[i].nrm[2] = n.z;
        }
    }
};

// Quaternions (x y z w).
inline void qaxis(float ax, float ay, float az, float a, float q[4]) {
    const float s = std::sin(a * 0.5f);
    q[0] = ax * s; q[1] = ay * s; q[2] = az * s; q[3] = std::cos(a * 0.5f);
}
inline void qmul(const float a[4], const float b[4], float o[4]) {
    const float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    std::memcpy(o, r, sizeof r);
}
inline void q_to_mat(const float q[4], float r[9]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    r[0] = 1 - 2 * (y * y + z * z); r[1] = 2 * (x * y - z * w);     r[2] = 2 * (x * z + y * w);
    r[3] = 2 * (x * y + z * w);     r[4] = 1 - 2 * (x * x + z * z); r[5] = 2 * (y * z - x * w);
    r[6] = 2 * (x * z - y * w);     r[7] = 2 * (y * z + x * w);     r[8] = 1 - 2 * (x * x + y * y);
}

}  // namespace proc
}  // namespace engine

#endif

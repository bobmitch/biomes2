#include "engine/build/furniture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace engine {
namespace build {
namespace {

struct V3 { float x, y, z; };
V3 v3(const float* p) { return {p[0], p[1], p[2]}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float len(V3 a) { return std::sqrt(dot(a, a)); }
V3 unit(V3 a, V3 or_else = {0.0f, 1.0f, 0.0f}) { const float l = len(a); return l > 1e-7f ? a * (1.0f / l) : or_else; }
float lerp(float a, float b, float t) { return a + (b - a) * t; }
V3 lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }
float sat(float x) { return (std::min)(1.0f, (std::max)(0.0f, x)); }
float smooth(float e0, float e1, float x) { const float t = sat((x - e0) / (e1 - e0)); return t * t * (3.0f - 2.0f * t); }
constexpr float kTau = 6.2831853f;

struct Rng {
    uint32_t s;
    float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
    float in(float a, float b) { return a + (b - a) * next(); }
};
float hash2(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ seed;
    h ^= h >> 13; h *= 0x5BD1E995u; h ^= h >> 15;
    return float(h & 0xFFFFFFu) / 8388607.5f - 1.0f;
}
float noise2(float x, float y, uint32_t seed) {          // -1..1
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = int(fx), iy = int(fy);
    float u = x - fx, v = y - fy;
    u = u * u * (3.0f - 2.0f * u); v = v * v * (3.0f - 2.0f * v);
    return lerp(lerp(hash2(ix, iy, seed), hash2(ix + 1, iy, seed), u),
                lerp(hash2(ix, iy + 1, seed), hash2(ix + 1, iy + 1, seed), u), v);
}

struct Maker {
    PieceDef& d;
    Rng rng;
    std::function<float(V3 p, V3 n)> shade;               // the occlusion, by place

    uint32_t vert(V3 p, V3 n, float u, float v, float tone, float mat) {
        PieceDef::Vertex x = {};
        x.pos[0] = p.x; x.pos[1] = p.y; x.pos[2] = p.z;
        x.nrm[0] = n.x; x.nrm[1] = n.y; x.nrm[2] = n.z;
        x.mat = mat;
        x.tan[0] = shade(p, n);
        x.tan[1] = tone;
        x.uv[0] = u; x.uv[1] = v;
        d.draw_verts.push_back(x);
        return uint32_t(d.draw_verts.size() - 1);
    }
    // Clockwise from outside (piece_table.cpp's add_box), by the normals given.
    void tri(uint32_t a, uint32_t b, uint32_t c) {
        const PieceDef::Vertex &A = d.draw_verts[a], &B = d.draw_verts[b], &C = d.draw_verts[c];
        const V3 n = cross(v3(C.pos) - v3(A.pos), v3(B.pos) - v3(A.pos));
        if (dot(n, n) < 1e-18f) return;
        const bool fwd = dot(n, v3(A.nrm) + v3(B.nrm) + v3(C.nrm)) >= 0.0f;
        for (uint32_t k : {a, fwd ? b : c, fwd ? c : b}) d.draw_idx.push_back(k);
    }

    // A LOFT: rings of points along a stick, smooth round and along, its ends closed
    // flat as SAWN wood. `split` names the points where the section turns a corner,
    // which are given twice. uv: along, then round.
    struct Ring { std::vector<V3> p; V3 mid; };
    void loft(const std::vector<Ring>& r, const std::vector<float>& mats, bool ends, float tone, float end_mat) {
        const int R = int(r.size()), C = int(r[0].p.size());
        const float u0 = rng.in(0.0f, 5.0f), v0 = rng.in(0.0f, 5.0f);
        const uint32_t base = uint32_t(d.draw_verts.size());
        float along = 0.0f;
        for (int i = 0; i < R; ++i) {
            if (i) along += len(r[size_t(i)].mid - r[size_t(i - 1)].mid);
            float round = 0.0f;
            for (int c = 0; c < C; ++c) {
                const V3 p = r[size_t(i)].p[size_t(c)];
                // Neighbours round, never across a doubled point (a corner).
                auto same = [&](int a, int b) { return len(r[size_t(i)].p[size_t(a)] - r[size_t(i)].p[size_t(b)]) < 1e-6f; };
                int a = c - 1, b = c + 1;
                if (a < 0) a = same(0, C - 1) ? C - 2 : 0;
                if (b >= C) b = same(0, C - 1) ? 1 : C - 1;
                if (same(a, c)) a = c;
                if (same(b, c)) b = c;
                const V3 dc = r[size_t(i)].p[size_t(b)] - r[size_t(i)].p[size_t(a)];
                const V3 dr = r[size_t((std::min)(i + 1, R - 1))].p[size_t(c)] - r[size_t((std::max)(i - 1, 0))].p[size_t(c)];
                V3 n = unit(cross(dr, dc));
                if (dot(n, p - r[size_t(i)].mid) < 0.0f) n = n * -1.0f;
                if (c) round += len(p - r[size_t(i)].p[size_t(c - 1)]);
                vert(p, n, u0 + along, v0 + round, tone, mats.size() == 1 ? mats[0] : mats[size_t(c)]);
            }
        }
        for (int i = 0; i + 1 < R; ++i)
            for (int c = 0; c + 1 < C; ++c) {
                const uint32_t a = base + uint32_t(i * C + c), b = a + 1, e = a + uint32_t(C), f = e + 1;
                tri(a, b, f);
                tri(a, f, e);
            }
        if (!ends) return;
        for (int e = 0; e < 2; ++e) {
            const Ring& q = r[size_t(e ? R - 1 : 0)];
            const V3 n = unit(r[size_t(e ? R - 1 : 0)].mid - r[size_t(e ? R - 2 : 1)].mid);
            const V3 s = unit(cross(n, std::fabs(n.y) > 0.9f ? V3{1, 0, 0} : V3{0, 1, 0})), t = cross(s, n);
            const uint32_t m = vert(q.mid, n, 0.0f, 0.0f, -0.1f - tone, end_mat);
            const uint32_t first = m + 1;
            for (int c = 0; c < C; ++c) {
                const V3 o = q.p[size_t(c)] - q.mid;
                vert(q.p[size_t(c)], n, dot(o, s), dot(o, t), -0.1f - tone, end_mat);
            }
            for (int c = 0; c + 1 < C; ++c) tri(m, first + uint32_t(c), first + uint32_t(c + 1));
        }
    }

    // A POLE as it grew: a little crooked, thinner at its top, lumpy where branches
    // came off. In its bark, unless it is given dressed.
    void pole(V3 a, V3 b, float ra, float rb, float mat = kMatBark, float bend = 0.012f, int sides = 11, int n = 9) {
        const V3 ax = unit(b - a), s = unit(cross(ax, std::fabs(ax.y) > 0.9f ? V3{1, 0, 0} : V3{0, 1, 0})), t = cross(s, ax);
        const uint32_t seed = uint32_t(rng.next() * 1e6f);
        const float bs = rng.in(-bend, bend), bt = rng.in(-bend, bend), knot = rng.in(0.25f, 0.75f), kph = rng.in(0.0f, kTau);
        std::vector<Ring> r;
        for (int i = 0; i < n; ++i) {
            const float f = float(i) / float(n - 1), arc = std::sin(3.14159265f * f);
            Ring q;
            q.mid = lerp(a, b, f) + s * (bs * arc) + t * (bt * arc);
            const float rad = lerp(ra, rb, f);
            for (int c = 0; c <= sides; ++c) {
                const float ph = kTau * float(c % sides) / float(sides);
                const float near = std::exp(-60.0f * (f - knot) * (f - knot)) * (std::max)(0.0f, std::cos(ph - kph));
                const float k = rad * (1.0f + 0.07f * noise2(1.7f * std::cos(ph) + 5.0f * f, 1.7f * std::sin(ph) + 2.0f * f, seed) + 0.16f * near * near);
                q.p.push_back(q.mid + s * (k * std::cos(ph)) + t * (k * std::sin(ph)));
            }
            r.push_back(q);
        }
        loft(r, {mat}, true, rng.in(0.05f, 0.95f), kMatHewn);
    }

    // CORD along a path of points, thin and round.
    void cord(const std::vector<V3>& p, float rad, int sides = 6) {
        std::vector<Ring> r;
        V3 nn = unit(cross(unit(p[1] - p[0]), V3{0.31f, 0.87f, 0.38f}));
        for (size_t i = 0; i < p.size(); ++i) {
            const V3 t = unit(p[(std::min)(i + 1, p.size() - 1)] - p[i ? i - 1 : 0]);
            nn = unit(nn - t * dot(nn, t));
            const V3 bb = cross(t, nn);
            Ring q;
            q.mid = p[i];
            for (int c = 0; c <= sides; ++c) {
                const float ph = kTau * float(c % sides) / float(sides);
                q.p.push_back(p[i] + nn * (rad * std::cos(ph)) + bb * (rad * std::sin(ph)));
            }
            r.push_back(q);
        }
        loft(r, {kMatCord}, true, rng.in(0.1f, 0.9f), kMatCord);
    }
    // A LASHING where pole A (along `a`, radius ra) crosses pole B, their middles at
    // `ca` and `cb`: turns both ways over the crossing, and a hitch round one of them.
    void lash(V3 ca, V3 a, float ra, V3 cb, V3 b, float rb, int turns = 4, float rad = 0.0055f) {
        a = unit(a); b = unit(b);
        const V3 out = unit(ca - cb, unit(cross(a, b)));
        for (int way = -1; way <= 1; way += 2) {
            // Each set runs on the diagonal: over A on the one side, under B on the other.
            const V3 run = unit(a + b * float(way)), side = unit(a - b * float(way));
            const float hw = (ra + rb) * 0.60f;
            std::vector<V3> p;
            const int seg = 14;
            for (int i = 0; i <= turns * seg; ++i) {
                const float ph = kTau * float(i) / float(seg), f = float(i) / float(turns * seg);
                const float c = std::cos(ph), s = std::sin(ph);
                // A rounded box about the two: wide as both, deep as both together.
                const float k = 1.0f / std::pow(std::pow(std::fabs(c), 3.0f) + std::pow(std::fabs(s), 3.0f), 1.0f / 3.0f);
                const V3 mid = (ca + out * ra + cb - out * rb) * 0.5f;
                const float deep = 0.5f * len((ca + out * ra) - (cb - out * rb)) + rad * (way > 0 ? 0.7f : 1.9f);
                const float slide = (f - 0.5f) * rad * 2.05f * float(turns);
                p.push_back(mid + run * (hw * k * c) + out * (deep * k * s) + side * slide);
            }
            cord(p, rad);
        }
        wrap(cb + b * (rb * 1.25f + 0.012f), b, rb, 3, rad);
    }
    // Turns round one pole, and a loose end.
    void wrap(V3 c, V3 ax, float r, int turns, float rad = 0.0055f) {
        ax = unit(ax);
        const V3 s = unit(cross(ax, std::fabs(ax.y) > 0.9f ? V3{1, 0, 0} : V3{0, 1, 0})), t = cross(s, ax);
        std::vector<V3> p;
        const int seg = 12;
        const float ph0 = rng.in(0.0f, kTau);
        for (int i = 0; i <= turns * seg; ++i) {
            const float ph = ph0 + kTau * float(i) / float(seg);
            p.push_back(c + s * ((r * 1.04f + rad * 0.6f) * std::cos(ph)) + t * ((r * 1.04f + rad * 0.6f) * std::sin(ph)) +
                        ax * (rad * 2.05f * float(i) / float(seg)));
        }
        const V3 e = p.back(), o = unit(e - (c + ax * dot(e - c, ax)));
        const float hang = rng.in(0.03f, 0.07f);
        for (int i = 1; i <= 4; ++i) { const float f = float(i) / 4.0f; p.push_back(e + o * (0.016f * std::sin(2.2f * f)) + V3{0.0f, -hang * f * f, 0.0f} + ax * (0.004f * f)); }
        cord(p, rad);
    }

    // HALF A LOG, split and hewn flat above: along x from x0 to x1, its flat top at
    // `y`, `w` wide at its middle and `deep` through. The edges wander as the tree did
    // and the bark is still on beneath.
    void half_log(float x0, float x1, float z, float y, float w, float deep) {
        const uint32_t seed = uint32_t(rng.next() * 1e6f);
        const int n = 26, top = 7, under = 9;
        std::vector<Ring> r;
        std::vector<float> mats;
        for (int i = 0; i < n; ++i) {
            const float f = float(i) / float(n - 1), x = lerp(x0, x1, f);
            const float l = -0.5f * w * (1.0f + 0.09f * noise2(x * 2.3f, 1.0f, seed) + 0.03f * noise2(x * 9.0f, 2.0f, seed));
            const float h = 0.5f * w * (1.0f + 0.09f * noise2(x * 2.3f, 7.0f, seed) + 0.03f * noise2(x * 9.0f, 8.0f, seed));
            const float arris = 0.009f + 0.006f * (0.5f + 0.5f * noise2(x * 14.0f, 3.0f, seed));
            Ring q;
            q.mid = {x, y - 0.4f * deep, z + 0.5f * (l + h)};
            auto add = [&](float zz, float yy, float m) { q.p.push_back({x, yy, z + zz}); if (i == 0) mats.push_back(m); };
            // The hewn top: not quite flat, and lower where the adze went in.
            for (int c = 0; c < top; ++c) {
                const float u = float(c) / float(top - 1), zz = lerp(l + arris, h - arris, u);
                const float bite = 0.0022f * noise2(x * 11.0f, zz * 9.0f, seed + 5u) + 0.0012f * noise2(x * 31.0f, zz * 17.0f, seed + 9u);
                add(zz, y + bite - 0.0015f, kMatHewn);
            }
            // Over the arris: a strip of bare wood, then the bark.
            add(h, y - arris * 0.9f, kMatHewn);
            add(h, y - arris * 0.9f, kMatBark);
            for (int c = 1; c < under; ++c) {
                const float a = 3.14159265f * float(c) / float(under), zz = lerp(h, l, 0.5f - 0.5f * std::cos(a));
                const float dd = (deep - arris) * std::pow(std::sin(a), 0.72f) * (1.0f + 0.05f * noise2(x * 5.0f, float(c) * 0.8f, seed + 3u));
                add(zz, y - arris * 0.9f - dd, kMatBark);
            }
            add(l, y - arris * 0.9f, kMatBark);
            add(l, y - arris * 0.9f, kMatHewn);
            add(l + arris, y - 0.0015f + 0.0022f * noise2(x * 11.0f, (l + arris) * 9.0f, seed + 5u) + 0.0012f * noise2(x * 31.0f, (l + arris) * 17.0f, seed + 9u), kMatHewn);
            r.push_back(q);
        }
        // Axed off, not square.
        const float sk0 = rng.in(-0.05f, 0.05f), sk1 = rng.in(-0.05f, 0.05f);
        for (V3& p : r[0].p) p.x += sk0 * (p.z - z) / w + rng.in(-0.002f, 0.002f);
        for (V3& p : r[size_t(n - 1)].p) p.x += sk1 * (p.z - z) / w + rng.in(-0.002f, 0.002f);
        loft(r, mats, true, rng.in(0.15f, 0.9f), kMatHewn);
    }

    // A SHEET over (i / NU, j / NV), smooth, drawn on both sides `thick` apart where
    // that is not 0, and its rim closed.
    void sheet(int NU, int NV, const std::function<V3(float, float)>& at, const std::function<void(float, float, float*)>& uv,
               V3 up, float thick, float tone, float mat) {
        std::vector<V3> P, N;
        for (int j = 0; j <= NV; ++j)
            for (int i = 0; i <= NU; ++i) P.push_back(at(float(i) / float(NU), float(j) / float(NV)));
        auto p = [&](int i, int j) { return P[size_t(j * (NU + 1) + i)]; };
        for (int j = 0; j <= NV; ++j)
            for (int i = 0; i <= NU; ++i) {
                V3 n = unit(cross(p((std::min)(i + 1, NU), j) - p((std::max)(i - 1, 0), j), p(i, (std::min)(j + 1, NV)) - p(i, (std::max)(j - 1, 0))), up);
                N.push_back(n);
            }
        // One sign for the whole of it, taken at the middle: a hem hangs past upright.
        if (dot(N[size_t((NV / 2) * (NU + 1) + NU / 2)], up) < 0.0f) for (V3& n : N) n = n * -1.0f;
        for (int side = 0; side < (thick > 0.0f ? 2 : 1); ++side) {
            const uint32_t base = uint32_t(d.draw_verts.size());
            for (int j = 0; j <= NV; ++j)
                for (int i = 0; i <= NU; ++i) {
                    float t[2];
                    uv(float(i) / float(NU), float(j) / float(NV), t);
                    const V3 n = N[size_t(j * (NU + 1) + i)];
                    vert(p(i, j) - n * (side ? thick : 0.0f), side ? n * -1.0f : n, t[0], t[1], tone, mat);
                }
            for (int j = 0; j < NV; ++j)
                for (int i = 0; i < NU; ++i) {
                    const uint32_t a = base + uint32_t(j * (NU + 1) + i), b = a + 1, e = a + uint32_t(NU + 1), f = e + 1;
                    tri(a, b, f);
                    tri(a, f, e);
                }
        }
        if (thick <= 0.0f) return;
        auto rim = [&](int i0, int j0, int i1, int j1, V3 out) {
            const V3 a = p(i0, j0), b = p(i1, j1), na = N[size_t(j0 * (NU + 1) + i0)], nb = N[size_t(j1 * (NU + 1) + i1)];
            float t0[2], t1[2];
            uv(float(i0) / float(NU), float(j0) / float(NV), t0);
            uv(float(i1) / float(NU), float(j1) / float(NV), t1);
            const uint32_t k = vert(a, out, t0[0], t0[1], tone, mat);
            vert(b, out, t1[0], t1[1], tone, mat);
            vert(b - nb * thick, out, t1[0] + thick, t1[1] + thick, tone, mat);
            vert(a - na * thick, out, t0[0] + thick, t0[1] + thick, tone, mat);
            tri(k, k + 1, k + 2);
            tri(k, k + 2, k + 3);
        };
        for (int i = 0; i < NU; ++i) {
            rim(i, 0, i + 1, 0, unit(p(i, 0) - p(i, 1)));
            rim(i, NV, i + 1, NV, unit(p(i, NV) - p(i, NV - 1)));
        }
        for (int j = 0; j < NV; ++j) {
            rim(0, j, 0, j + 1, unit(p(0, j) - p(1, j)));
            rim(NU, j, NU, j + 1, unit(p(NU, j) - p(NU - 1, j)));
        }
    }

    // LOOSE STRAW: a card cut into strands by the pixel shader, as thatch's are
    // (its uv: a number of its own plus how far across, and how far down).
    void straw(V3 root, V3 dir, V3 n, float l, float w, float droop) {
        const float id = std::floor(rng.next() * 400.0f), tone = rng.in(-0.4f, 0.4f);
        const V3 side = unit(cross(dir, n));
        for (int face = 0; face < 2; ++face) {
            const V3 nf = face ? n * -1.0f : n;
            const uint32_t base = uint32_t(d.draw_verts.size());
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 2; ++c) {
                    const float f = 0.5f * float(r);
                    vert(root + dir * (l * f) + V3{0.0f, -droop * f * f, 0.0f} + side * ((float(c) - 0.5f) * w), nf,
                         id + 0.001f + 0.998f * float(c), f, tone, kMatLooseStraw);
                }
            for (uint32_t r = 0; r < 2; ++r) { const uint32_t a = base + 2 * r; tri(a, a + 1, a + 3); tri(a, a + 3, a + 2); }
        }
        // Lit from above, whichever way the card itself lies.
        for (size_t k = d.draw_verts.size() - 12; k < d.draw_verts.size(); ++k) {
            const V3 up = unit(n + V3{0.0f, 0.8f, 0.0f});
            d.draw_verts[k].nrm[0] = up.x; d.draw_verts[k].nrm[1] = up.y; d.draw_verts[k].nrm[2] = up.z;
        }
    }

    // A STONE, knapped: an ellipsoid in flat facets.
    void flint(V3 c, V3 ax, V3 up, float l, float h, float t) {
        const V3 s = unit(cross(ax, up));
        up = cross(s, unit(ax));
        ax = unit(ax);
        const int sl = 9, st = 6;
        std::vector<V3> p;
        for (int i = 0; i <= st; ++i)
            for (int j = 0; j < sl; ++j) {
                const float th = 3.14159265f * float(i) / float(st), ph = kTau * (float(j) + 0.5f * float(i % 2)) / float(sl);
                const float b = i == 0 || i == st ? 1.0f : rng.in(0.84f, 1.1f);
                p.push_back(c + ax * (-std::cos(th) * l) + up * (std::sin(th) * std::cos(ph) * h * b) + s * (std::sin(th) * std::sin(ph) * t * b));
            }
        const float tone = rng.next();
        auto f3 = [&](V3 a, V3 b, V3 e) {
            V3 n = unit(cross(b - a, e - a));
            if (dot(n, (a + b + e) * (1.0f / 3.0f) - c) < 0.0f) n = n * -1.0f;
            const uint32_t k = vert(a, n, 0, 0, tone, kMatFlint);
            vert(b, n, 0, 0, tone, kMatFlint);
            vert(e, n, 0, 0, tone, kMatFlint);
            tri(k, k + 1, k + 2);
        };
        for (int i = 0; i < st; ++i)
            for (int j = 0; j < sl; ++j) {
                const V3 a = p[size_t(i * sl + j)], b = p[size_t(i * sl + (j + 1) % sl)], e = p[size_t((i + 1) * sl + j)], g = p[size_t((i + 1) * sl + (j + 1) % sl)];
                f3(a, b, e);
                f3(b, g, e);
            }
    }

    // TURNED about an upright: a profile of (radius, height), from its middle below, out,
    // up and in again. Sharp where the profile turns sharply. `rough` is how far from
    // round, a share of the radius.
    void turned(V3 c, const std::vector<std::array<float, 2> >& pr, int sides, float mat, float tone, float rough) {
        const uint32_t seed = uint32_t(rng.next() * 1e6f);
        const int S = int(pr.size()) - 1;
        auto out = [&](int i, float* n) {
            const float a = pr[size_t(i + 1)][0] - pr[size_t(i)][0], b = pr[size_t(i + 1)][1] - pr[size_t(i)][1];
            const float l = (std::max)(1e-6f, std::sqrt(a * a + b * b));
            n[0] = b / l; n[1] = -a / l;
        };
        float along = 0.0f;
        for (int i = 0; i < S; ++i) {
            float n[2], e[2][2];
            out(i, n);
            for (int k = 0; k < 2; ++k) {
                float o[2] = {n[0], n[1]};
                const int j = k ? i + 1 : i - 1;
                if (j >= 0 && j < S) out(j, o);
                if (o[0] * n[0] + o[1] * n[1] < 0.70f) { o[0] = n[0]; o[1] = n[1]; }
                e[k][0] = o[0] + n[0]; e[k][1] = o[1] + n[1];
            }
            const float da = pr[size_t(i + 1)][0] - pr[size_t(i)][0], db = pr[size_t(i + 1)][1] - pr[size_t(i)][1], l = std::sqrt(da * da + db * db);
            const float wide = (std::max)(pr[size_t(i)][0], pr[size_t(i + 1)][0]);
            const uint32_t base = uint32_t(d.draw_verts.size());
            for (int k = 0; k < 2; ++k)
                for (int q = 0; q <= sides; ++q) {
                    const float ph = kTau * float(q % sides) / float(sides), cs = std::cos(ph), sn = std::sin(ph);
                    const float* p = pr[size_t(i + k)].data();
                    const float w = rough * noise2(2.2f * cs + 7.0f * p[1], 2.2f * sn + 3.0f * p[1], seed), r = p[0] * (1.0f + w);
                    vert(c + V3{r * cs, p[1] + 0.25f * w * p[0], r * sn}, unit(V3{e[k][0] * cs, e[k][1], e[k][0] * sn}),
                         kTau * wide * float(q) / float(sides), along + l * float(k), tone, mat);
                }
            for (int q = 0; q < sides; ++q) {
                const uint32_t a = base + uint32_t(q), b = a + 1, g = a + uint32_t(sides + 1), h = g + 1;
                tri(a, b, h);
                tri(a, h, g);
            }
            along += l;
        }
    }

    // A LUMP: a rounded stone, or an olive.
    void lump(V3 c, V3 r, float mat, float tone, float rough, int NU, int NV) {
        const uint32_t seed = uint32_t(rng.next() * 1e6f), base = uint32_t(d.draw_verts.size());
        auto at = [&](int i, int j) {
            const float th = 3.14159265f * float(j) / float(NV), ph = kTau * float(i % NU) / float(NU);
            const V3 u = {std::sin(th) * std::cos(ph), -std::cos(th), std::sin(th) * std::sin(ph)};
            const float k = 1.0f + rough * (noise2(1.9f * u.x + 4.0f * u.y, 1.9f * u.z - 3.0f * u.y, seed) + 0.4f * noise2(5.0f * u.x + 3.0f * u.y, 5.0f * u.z, seed + 9u));
            return V3{u.x * r.x * k, u.y * r.y * k, u.z * r.z * k};
        };
        for (int j = 0; j <= NV; ++j)
            for (int i = 0; i <= NU; ++i) {
                const V3 p = at(i, j);
                const V3 out = unit(V3{p.x / (r.x * r.x), p.y / (r.y * r.y), p.z / (r.z * r.z)});
                V3 n = out;
                if (rough > 0.0f && j > 0 && j < NV) {
                    n = unit(cross(at(i + 1, j) - at(i + NU - 1, j), at(i, j + 1) - at(i, j - 1)), out);
                    if (dot(n, out) < 0.0f) n = n * -1.0f;
                }
                vert(c + p, n, kTau * r.x * float(i) / float(NU), 3.14159265f * r.y * float(j) / float(NV), tone, mat);
            }
        for (int j = 0; j < NV; ++j)
            for (int i = 0; i < NU; ++i) {
                const uint32_t a = base + uint32_t(j * (NU + 1) + i), b = a + 1, g = a + uint32_t(NU + 1), h = g + 1;
                tri(a, b, h);
                tri(a, h, g);
            }
    }

    // A SHAVING: a thin curl of wood lying on its side.
    void shaving(V3 c, float yaw, float w, float r0, float turns) {
        const V3 a = {std::cos(yaw), 0.0f, std::sin(yaw)}, s = {-a.z, 0.0f, a.x};
        const float tone = rng.in(0.6f, 1.0f), u0 = rng.in(0.0f, 4.0f);
        sheet(int(10.0f * turns) + 3, 1,
              [&](float u, float v) {
                  const float ph = kTau * turns * u - 1.5707963f, r = r0 * (1.0f - 0.45f * u);
                  return c + a * ((v - 0.5f) * w + 0.25f * w * u) + s * (r * std::cos(ph)) + V3{0.0f, r0 + r * std::sin(ph), 0.0f};
              },
              [&](float u, float v, float* t) { t[0] = u0 + u * kTau * turns * r0; t[1] = v * w; }, {0.0f, 1.0f, 0.0f}, 0.0011f, tone, kMatHewn);
    }
};

}  // namespace

// A WORKBENCH: three split logs across two bearers, four splayed legs in their bark,
// braces low down with a few billets on them, and somebody's work left out on it.
void build_bench(PieceDef& d) {
    const float X = 0.5f * d.w, Z = 0.5f * d.thickness, H = d.h;
    Maker m{d, Rng{0x6B3Cu}, nullptr};
    m.shade = [&](V3 p, V3 n) {
        // Under the top there is little sky, least in the middle; and grime by the ground.
        const float in = sat((std::min)(X - std::fabs(p.x), Z - std::fabs(p.z)) / 0.30f);
        const float below = p.y > H - 0.012f ? 0.0f : smooth(0.0f, 0.10f, H - p.y);
        return lerp(1.0f, lerp(0.72f, 0.40f, in), below) * (n.y < -0.5f ? 0.8f : 1.0f) * lerp(0.62f, 1.0f, smooth(-0.02f, 0.18f, p.y));
    };
    const float deep = 0.085f, ly = H - deep, rb = 0.046f;
    // The top: gaps you could lose a knife down.
    const float w[3] = {0.305f, 0.270f, 0.298f};
    float z = -Z + 0.006f;
    for (int i = 0; i < 3; ++i) {
        m.half_log(-X + m.rng.in(0.0f, 0.045f), X - m.rng.in(0.0f, 0.045f), z + 0.5f * w[i], H - 0.004f * float(i == 1), w[i], deep);
        z += w[i] + 0.008f;
    }
    // Bearers and legs, the legs outside them and lashed.
    const float bx = X - 0.235f, by = ly - rb + 0.012f;
    for (int s = -1; s <= 1; s += 2) {
        const V3 b0 = {float(s) * bx, by, -Z + 0.03f}, b1 = {float(s) * bx, by, Z - 0.03f};
        m.pole(b0, b1, rb, rb * 0.92f, kMatBark, 0.004f);
        V3 low[2];
        for (int k = -1; k <= 1; k += 2) {
            const V3 top = {float(s) * (bx + 0.083f), ly + 0.004f, float(k) * (Z - 0.135f)}, foot = {float(s) * (X - 0.045f), -0.06f, float(k) * (Z - 0.055f)};
            m.pole(foot, top, 0.050f, 0.041f, kMatBark, 0.008f);
            const float f = (by - foot.y) / (top.y - foot.y);
            const V3 at = lerp(foot, top, f);
            m.lash(at, top - foot, 0.043f, {float(s) * bx, by, at.z}, {0, 0, 1}, rb);
            low[(k + 1) / 2] = lerp(foot, top, (0.235f + 0.06f) / (top.y - foot.y));
        }
        // The brace between a pair of legs, inside them.
        const V3 in = {-0.078f * float(s), 0.0f, 0.0f}, l0 = low[0] + in + V3{0, 0, -0.075f}, l1 = low[1] + in + V3{0, 0, 0.075f};
        m.pole(l0, l1, 0.033f, 0.029f, kMatBark, 0.005f);
        for (int k = 0; k < 2; ++k) m.lash(low[k], {0, 1, 0}, 0.047f, low[k] + in, {0, 0, k ? -1.0f : 1.0f}, 0.031f, 3);
    }
    // Poles laid along on the braces, for a shelf, and what is waiting on it.
    for (int i = 0; i < 5; ++i) {
        const float pz = lerp(-0.25f, 0.25f, float(i) / 4.0f) + m.rng.in(-0.012f, 0.012f);
        m.pole({-X + 0.06f + m.rng.in(-0.03f, 0.03f), 0.292f, pz}, {X - 0.06f + m.rng.in(-0.03f, 0.03f), 0.290f, pz + m.rng.in(-0.015f, 0.015f)}, 0.026f, 0.022f, kMatBark, 0.006f, 9, 7);
    }
    m.pole({-0.42f, 0.372f, -0.15f}, {0.07f, 0.368f, -0.10f}, 0.058f, 0.054f, kMatBark, 0.006f);
    m.pole({-0.36f, 0.368f, 0.00f}, {0.10f, 0.370f, 0.03f}, 0.054f, 0.050f, kMatBark, 0.006f);
    m.pole({-0.40f, 0.462f, -0.085f}, {0.04f, 0.458f, -0.03f}, 0.050f, 0.047f, kMatBark, 0.006f);
    // A coil of cord hung from the end of a bearer.
    {
        std::vector<V3> p;
        const V3 c = {bx - 0.02f, by - 0.100f, Z - 0.012f};
        for (int i = 0; i <= 5 * 22; ++i) {
            const float ph = kTau * float(i) / 22.0f + 1.57f, f = float(i) / 110.0f;
            const float r = 0.088f + 0.007f * std::sin(5.1f * f * kTau);
            p.push_back(c + V3{0.72f * r * std::cos(ph), 1.18f * r * std::sin(ph), 0.012f + 0.010f * std::cos(13.0f * f) + 0.012f * f});
        }
        m.cord(p, 0.0060f);
    }
    // ON IT, all kept to the back and one end, so there is room to set things down.
    const float y = H;
    // A stake being dressed: its bark still on one half.
    m.pole({-0.60f, y + 0.021f, -0.275f}, {-0.12f, y + 0.021f, -0.315f}, 0.023f, 0.021f, kMatBark, 0.004f, 9, 6);
    m.pole({-0.12f, y + 0.020f, -0.315f}, {0.26f, y + 0.018f, -0.345f}, 0.019f, 0.013f, kMatHewn, 0.002f, 9, 6);
    m.pole({0.26f, y + 0.018f, -0.345f}, {0.335f, y + 0.017f, -0.351f}, 0.013f, 0.002f, kMatHewn, 0.0f, 9, 3);
    // A maul: a length of root on a stick.
    {
        const V3 h0 = {0.66f, y + 0.046f, 0.235f}, h1 = {0.425f, y + 0.018f, 0.055f}, ax = unit(h0 - h1), sd = unit(cross(ax, {0, 1, 0}));
        m.pole(h1, h0 + ax * 0.045f, 0.0155f, 0.0165f, kMatHewn, 0.002f, 9, 6);
        m.pole(h0 - sd * 0.088f, h0 + sd * 0.088f, 0.046f, 0.043f, kMatHewn, 0.0f, 12, 6);
    }
    // A hand adze: a stone blade bound in the crook of a branch.
    {
        const V3 g0 = {-0.30f, y + 0.017f, -0.02f}, g1 = {-0.635f, y + 0.022f, 0.085f}, ax = unit(g1 - g0), sd = unit(cross({0, 1, 0}, ax));
        m.pole(g0, g1, 0.0135f, 0.0165f, kMatHewn, 0.006f, 9, 7);
        m.pole(g1 - ax * 0.006f, g1 + sd * 0.085f + ax * -0.020f, 0.0185f, 0.0150f, kMatHewn, 0.0f, 9, 4);
        m.flint(g1 + sd * 0.095f + ax * -0.005f + V3{0, 0.003f, 0}, unit(sd - ax * 0.24f), {0, 1, 0}, 0.062f, 0.0125f, 0.027f);
        m.wrap(g1 + sd * 0.052f + ax * -0.014f, unit(sd - ax * 0.24f), 0.0215f, 5, 0.0032f);
    }
    // A stone knife, and what came off the stake.
    {
        const V3 k0 = {0.185f, y + 0.012f, -0.16f}, k1 = {0.085f, y + 0.012f, -0.10f}, ax = unit(k1 - k0);
        m.pole(k0, k1, 0.0125f, 0.0115f, kMatHewn, 0.0f, 9, 4);
        m.flint(k1 + ax * 0.050f, ax, {0, 1, 0}, 0.062f, 0.0048f, 0.0165f);
        m.wrap(k1 - ax * 0.018f, ax, 0.0120f, 4, 0.0026f);
    }
    for (int i = 0; i < 46; ++i) {
        const bool floor = i >= 32;
        const V3 c = floor ? V3{m.rng.in(-0.35f, 0.45f), 0.004f, m.rng.in(-0.40f, 0.40f)} : V3{0.10f + m.rng.in(-0.22f, 0.24f), y + 0.001f, -0.255f + m.rng.in(-0.075f, 0.12f)};
        m.shaving(c, m.rng.in(0.0f, kTau), m.rng.in(0.014f, 0.032f), m.rng.in(0.006f, 0.017f), m.rng.in(0.6f, 1.8f));
    }
}

// A BED: four posts and their rails, lashed; straw heaped on poles, a hide over it,
// a sack of more straw for a pillow and a homespun blanket. Its head is at -z.
void build_bed(PieceDef& d) {
    const float X = 0.5f * d.w, Z = 0.5f * d.thickness, H = d.h;
    Maker m{d, Rng{0x91E5u}, nullptr};
    const float rail = 0.215f;
    m.shade = [&](V3 p, V3 n) {
        const float in = sat((std::min)(X - std::fabs(p.x), Z - std::fabs(p.z)) / 0.25f);
        const float below = 1.0f - smooth(rail - 0.06f, rail + 0.07f, p.y);
        return lerp(1.0f, lerp(0.70f, 0.32f, in), below) * (n.y < -0.5f ? 0.8f : 1.0f) * lerp(0.60f, 1.0f, smooth(-0.02f, 0.14f, p.y));
    };
    const float px = X - 0.052f, pz = Z - 0.055f;
    for (int e = -1; e <= 1; e += 2) {
        const float top = e < 0 ? H + 0.27f : H + 0.05f;
        V3 at[2], hi[2];
        for (int s = -1; s <= 1; s += 2) {
            const V3 foot = {float(s) * (px + 0.006f), -0.05f, float(e) * (pz + 0.006f)}, head = {float(s) * (px - 0.008f), top + m.rng.in(-0.02f, 0.02f), float(e) * pz};
            m.pole(foot, head, 0.047f, 0.041f, kMatBark, 0.006f);
            at[(s + 1) / 2] = lerp(foot, head, (rail + 0.05f) / (head.y + 0.05f));
            hi[(s + 1) / 2] = lerp(foot, head, (top - 0.065f + 0.05f) / (head.y + 0.05f));
        }
        // Across each end: one under the rails, and at the head another near its top.
        const V3 off = {0, -0.060f, -0.070f * float(e)}, ov = {0.085f, 0, 0};
        m.pole(at[0] + off - ov * 0.4f, at[1] + off + ov * 0.4f, 0.034f, 0.031f, kMatBark, 0.004f);
        for (int s = 0; s < 2; ++s) m.lash(at[s] + V3{0, -0.06f, 0}, {0, 1, 0}, 0.045f, at[s] + off, {s ? -1.0f : 1.0f, 0, 0}, 0.033f, 3);
        if (e < 0) {
            const V3 o2 = {0, 0, 0.066f};
            m.pole(hi[0] + o2 - ov * 0.7f, hi[1] + o2 + ov * 0.6f, 0.031f, 0.027f, kMatBark, 0.006f);
            for (int s = 0; s < 2; ++s) m.lash(hi[s], {0, 1, 0}, 0.042f, hi[s] + o2, {s ? -1.0f : 1.0f, 0, 0}, 0.029f, 3);
            // Three uprights between them, woven in.
            for (int k = 0; k < 3; ++k) {
                const float x = lerp(-0.24f, 0.24f, 0.5f * float(k)) + m.rng.in(-0.015f, 0.015f);
                const float zz = -pz + 0.066f + 0.040f * (k == 1 ? -1.0f : 1.0f);
                m.pole({x, rail - 0.05f, zz}, {x + m.rng.in(-0.02f, 0.02f), top - 0.005f + m.rng.in(-0.02f, 0.03f), zz}, 0.019f, 0.015f, kMatBark, 0.008f, 9, 7);
            }
        }
    }
    // The side rails, and the poles the straw lies on, their ends showing over them.
    for (int s = -1; s <= 1; s += 2) m.pole({float(s) * (px - 0.066f), rail, -pz - 0.045f}, {float(s) * (px - 0.066f), rail - 0.004f, pz + 0.045f}, 0.040f, 0.035f, kMatBark, 0.006f, 11, 12);
    for (int i = 0; i < 9; ++i) {
        const float zz = lerp(-pz + 0.17f, pz - 0.14f, float(i) / 8.0f) + m.rng.in(-0.02f, 0.02f);
        m.pole({-X + 0.062f + m.rng.in(0.0f, 0.03f), rail + 0.056f, zz}, {X - 0.062f - m.rng.in(0.0f, 0.03f), rail + 0.055f, zz + m.rng.in(-0.02f, 0.02f)}, 0.021f, 0.018f, kMatBark, 0.005f, 9, 5);
    }
    // THE STRAW: a heap as long as the bed, fat at the sides and hollowed where
    // somebody lies. `over` is that height again for whatever is laid on it.
    const float base = rail + 0.070f, hx = X - 0.075f, hz = Z - 0.115f;
    auto heap = [&](float x, float z) {
        const float ex = sat(std::fabs(x) / hx), ez = sat(std::fabs(z) / hz);
        const float round = std::pow((std::max)(0.0f, 1.0f - std::pow(ex, 5.0f)), 0.42f) * std::pow((std::max)(0.0f, 1.0f - std::pow(ez, 12.0f)), 0.42f);
        const float lie = 0.020f * (1.0f - ex * ex) * (1.0f - ez * ez);
        return base + (H - base - 0.006f - lie + 0.007f * noise2(x * 6.0f, z * 6.0f, 77u) + 0.004f * noise2(x * 17.0f, z * 17.0f, 78u)) * round;
    };
    // Spread by angle towards its rim, so the steep sides get points of their own.
    auto spread = [](float u) { const float t = 2.0f * u - 1.0f; return std::sin(1.5707963f * t) * 0.35f + 0.65f * t; };
    m.sheet(26, 44, [&](float u, float v) { const float x = hx * spread(u), zz = hz * spread(v); return V3{x, heap(x, zz), zz}; },
            [&](float u, float v, float* t) {
                // Down the steep sides too, or the stalks are drawn out long there.
                const float x = hx * spread(u), zz = hz * spread(v), drop = H - heap(x, zz);
                t[0] = x + (x < 0.0f ? -drop : drop) * smooth(0.8f, 1.0f, std::fabs(x) / hx);
                t[1] = zz + (zz < 0.0f ? -drop : drop) * smooth(0.9f, 1.0f, std::fabs(zz) / hz);
            }, {0, 1, 0}, 0.0f, 0.2f, kMatStrawBed);
    for (int i = 0; i < 120; ++i) {
        // Out of its sides and its head, mostly hanging; none under the blanket.
        const bool end = m.rng.next() < 0.26f;
        const float s = end || m.rng.next() < 0.5f ? -1.0f : 1.0f, k = m.rng.in(0.90f, 0.985f);
        const V3 o = end ? V3{m.rng.in(-0.95f, 0.95f) * hx, 0, s * hz * k} : V3{s * hx * k, 0, m.rng.in(-0.97f * hz, -0.26f)};
        const V3 out = unit(end ? V3{m.rng.in(-0.7f, 0.7f), m.rng.in(-0.35f, 0.25f), s} : V3{s, m.rng.in(-0.35f, 0.25f), m.rng.in(-0.9f, 0.9f)});
        m.straw({o.x, lerp(base + 0.004f, heap(o.x, o.z), m.rng.in(0.1f, 1.0f)), o.z}, out, unit(V3{-out.x * 0.3f, 1.0f, -out.z * 0.3f}), m.rng.in(0.07f, 0.138f), m.rng.in(0.05f, 0.10f), m.rng.in(0.02f, 0.06f));
    }
    // Laid over the heap and hanging down its sides: where a point `s` metres across
    // from the middle comes to, `lift` off the straw.
    auto lay = [&](float s, float z, float lift) {
        const float edge = hx - 0.030f, a = std::fabs(s), sg = s < 0.0f ? -1.0f : 1.0f, r = 0.050f;
        const float y = heap((std::min)(a, edge - 0.03f) * sg, (std::max)(-hz + 0.05f, (std::min)(hz - 0.05f, z))) + lift;
        if (a < edge) return V3{s, y - 0.004f * smooth(edge - 0.10f, edge, a), z};
        const float t = a - edge, quarter = 1.5707963f * r;
        if (t < quarter) { const float q = t / r; return V3{sg * (edge + (r + lift) * std::sin(q)), y - 0.004f - r * (1.0f - std::cos(q)), z}; }
        return V3{sg * (edge + r + lift), y - 0.004f - r - (t - quarter), z};
    };
    // THE HIDE, hair side down, no two edges straight.
    m.sheet(30, 30,
            [&](float u, float v) {
                const float a = kTau * std::atan2(v - 0.5f, u - 0.5f) / kTau;
                const float in = 1.0f - 0.10f * (0.5f + 0.5f * noise2(3.0f * std::cos(a) + 9.0f, 3.0f * std::sin(a), 41u)) * smooth(0.25f, 0.5f, (std::max)(std::fabs(u - 0.5f), std::fabs(v - 0.5f)));
                const float s = (u - 0.5f) * 1.10f * in, z = -0.33f + (v - 0.5f) * 0.98f * in;
                return lay(s, z, 0.007f + 0.0025f * noise2(s * 8.0f, z * 8.0f, 43u));
            },
            [&](float u, float v, float* t) { t[0] = 1.1f * u; t[1] = 0.98f * v; }, {0, 1, 0}, 0.004f, 0.45f, kMatSkin);
    // THE BLANKET over the foot of it, its top turned back, its hems uneven.
    auto folds = [&](float s, float z) {
        const float hang = smooth(0.30f, 0.52f, std::fabs(s));
        return 0.0045f * noise2(s * 5.0f, z * 4.0f, 51u) + 0.0025f * noise2(s * 13.0f, z * 11.0f, 52u) + hang * 0.010f * (0.5f + 0.5f * std::sin(z * 21.0f + 2.0f * noise2(z * 3.0f, s > 0 ? 1.0f : 4.0f, 53u)));
    };
    const float zt = -0.16f, zb = Z - 0.095f, half = 0.615f;
    auto blanket_uv = [&](float u, float v, float* t) { t[0] = 2.0f * half * u; t[1] = (zb - zt) * v; };
    m.sheet(48, 46,
            [&](float u, float v) {
                const float s = (2.0f * u - 1.0f) * (half + 0.018f * noise2(v * 5.0f, u > 0.5f ? 2.0f : 6.0f, 54u));
                const float z = lerp(zt + 0.02f * (2.0f * u - 1.0f), zb + 0.012f * noise2(u * 5.0f, 1.0f, 55u), v);
                V3 p = lay(s, z, 0.019f + folds(s, z));
                // The foot: tucked down inside the end rail.
                const float over = smooth(zb - 0.05f, zb + 0.01f, z);
                p.y -= 0.050f * over * over;
                return p;
            },
            blanket_uv, {0, 1, 0}, 0.008f, 0.5f, kMatCloth);
    m.sheet(48, 12,
            [&](float u, float v) {
                // Turned back: out of the top edge, over in a soft roll, and down on itself.
                const float s = (2.0f * u - 1.0f) * (half - 0.012f), zc = zt + 0.02f * (2.0f * u - 1.0f);
                const float w = 0.20f + 0.014f * noise2(u * 4.0f, 3.0f, 56u), r = 0.013f, arc = 3.14159265f * r, t = v * (arc + w);
                const float z = t < arc ? zc - r * std::sin(t / r) : zc + (t - arc);
                const float up = t < arc ? r * (1.0f - std::cos(t / r)) : 2.0f * r * (1.0f - 0.30f * smooth(arc, arc + w, t));
                return lay(s, z, 0.019f + folds(s, z) + up);
            },
            [&](float u, float v, float* t) { t[0] = 2.0f * half * u; t[1] = -0.24f * v; }, {0, 1, 0}, 0.008f, 0.5f, kMatCloth);
    // THE PILLOW: a sack stuffed fat, drawn in at its corners, a seam round it.
    {
        const float pw = 0.315f, pd = 0.155f, zc = -hz + 0.185f;
        for (int side = -1; side <= 1; side += 2)
            m.sheet(24, 16,
                    [&](float u, float v) {
                        const float a = 2.0f * u - 1.0f, b = 2.0f * v - 1.0f;
                        const float fat = std::pow((std::max)(0.0f, 1.0f - a * a * a * a), 0.55f) * std::pow((std::max)(0.0f, 1.0f - b * b * b * b), 0.55f);
                        const float pinch = 1.0f - 0.07f * (1.0f - b * b) * std::fabs(a), pinch2 = 1.0f - 0.10f * (1.0f - a * a) * std::fabs(b);
                        const float x = a * pw * pinch + 0.02f, z = zc + b * pd * pinch2 + 0.05f * x;
                        const float pucker = 0.005f * noise2(a * 5.0f, b * 5.0f, 61u) + 0.004f * std::sin(26.0f * a) * smooth(0.55f, 1.0f, std::fabs(b)) * fat;
                        const float dent = 0.016f * std::exp(-5.0f * (a * a + b * b));
                        return V3{x, heap(0.0f, zc) + 0.058f + (side > 0 ? 0.060f - dent : -0.048f) * fat + pucker, z};
                    },
                    [&](float u, float v, float* t) { t[0] = 2.0f * pw * u; t[1] = 4.0f + 2.0f * pd * v; }, {0, float(side), 0}, 0.0f, 1.0f, kMatCloth);
        for (int i = 0; i < 9; ++i) m.straw({0.02f + pw * 0.95f, heap(0.0f, zc) + 0.058f, zc + m.rng.in(-0.07f, 0.09f)}, unit({1.0f, m.rng.in(-0.2f, 0.4f), m.rng.in(-0.5f, 0.5f)}), {0, 1, 0}, m.rng.in(0.04f, 0.08f), 0.04f, 0.015f);
    }
}

// AN OLIVE PRESS: a beam held down at one end between two posts, a stone hung from the
// other, and under it flat plaited bags of crushed olives on a stone bed, whose channel
// runs to a jar. A basket waiting its turn beside it.
void build_press(PieceDef& d) {
    const float X = 0.5f * d.w, Z = 0.5f * d.thickness, H = d.h;
    Maker m{d, Rng{0x0117Eu}, nullptr};
    const float bx = -0.26f, bed = 0.40f;            // the bed: where, and how high its top
    m.shade = [&](V3 p, V3 n) {
        const float dx = p.x - bx, r = std::sqrt(dx * dx + p.z * p.z);
        const float under = (1.0f - smooth(0.16f, 0.34f, r)) * (1.0f - smooth(0.24f, 0.30f, p.y));
        return lerp(1.0f, 0.42f, under) * (n.y < -0.5f ? 0.72f : 1.0f) * lerp(0.62f, 1.0f, smooth(-0.02f, 0.18f, p.y));
    };
    // Three stones, and the bed on them: a rim, a channel inside it, and a raised middle.
    for (int i = 0; i < 3; ++i) {
        const float a = kTau * (float(i) + 0.25f) / 3.0f;
        m.lump({bx + 0.19f * std::cos(a), 0.125f, 0.19f * std::sin(a)}, {0.135f, 0.165f, 0.125f}, kMatStone, m.rng.in(0.1f, 0.5f), 0.22f, 18, 11);
    }
    const float R = 0.335f;
    m.turned({bx, 0.0f, 0.0f}, {{0.0f, bed - 0.145f}, {R - 0.045f, bed - 0.145f}, {R - 0.006f, bed - 0.115f}, {R, bed - 0.04f}, {R - 0.008f, bed + 0.012f},
                                {R - 0.020f, bed + 0.020f}, {R - 0.050f, bed + 0.018f}, {R - 0.062f, bed - 0.014f}, {R - 0.088f, bed - 0.014f},
                                {R - 0.100f, bed + 0.002f}, {0.0f, bed + 0.004f}}, 40, kMatStone, 0.65f, 0.030f);
    // Its lip, out over the jar.
    m.lump({bx, bed - 0.030f, R + 0.010f}, {0.050f, 0.030f, 0.062f}, kMatStone, 0.62f, 0.10f, 14, 9);
    // The jar: open at the top, its inside dark.
    m.turned({bx, 0.0f, Z - 0.118f}, {{0.0f, 0.0f}, {0.056f, 0.0f}, {0.078f, 0.030f}, {0.103f, 0.100f}, {0.106f, 0.140f}, {0.090f, 0.200f}, {0.066f, 0.232f},
                                      {0.064f, 0.248f}, {0.080f, 0.264f}, {0.080f, 0.274f}, {0.068f, 0.274f}, {0.054f, 0.246f}, {0.056f, 0.222f}, {0.0f, 0.215f}},
             28, kMatClay, 0.5f, 0.012f);
    // The bags, each squeezed a little off the one under it.
    float y = bed + 0.004f;
    for (int i = 0; i < 5; ++i) {
        const float r = 0.205f + m.rng.in(-0.012f, 0.014f), h = 0.050f - 0.003f * float(i);
        m.turned({bx + m.rng.in(-0.012f, 0.012f), y, m.rng.in(-0.012f, 0.012f)},
                 {{0.0f, 0.0f}, {r - 0.022f, 0.0f}, {r - 0.004f, 0.25f * h}, {r, 0.5f * h}, {r - 0.004f, 0.75f * h}, {r - 0.022f, h}, {0.0f, h}},
                 30, kMatPlait, m.rng.in(0.1f, 0.9f), 0.035f);
        y += h - 0.003f;
    }
    // A board over them and a block on that, which the beam bears on.
    m.turned({bx, y, 0.0f}, {{0.0f, 0.0f}, {0.196f, 0.0f}, {0.200f, 0.006f}, {0.200f, 0.030f}, {0.194f, 0.036f}, {0.0f, 0.036f}}, 24, kMatHewn, 0.4f, 0.020f);
    y += 0.036f;
    m.pole({bx, y + 0.045f, -0.150f}, {bx, y + 0.045f, 0.150f}, 0.052f, 0.050f, kMatHewn, 0.0f, 12, 5);
    y += 0.094f;
    // The beam, rising from its pin to where the weight hangs.
    const float br = 0.064f, slope = 0.115f;
    auto beam = [&](float x) { return V3{x, y + br - 0.006f + slope * (x - bx), 0.0f}; };
    m.pole(beam(-X + 0.02f), beam(X - 0.02f), br, br * 0.84f, kMatBark, 0.006f, 13, 15);
    // Its posts, and the pin through them that will not let it up.
    const float px = -X + 0.155f, pz = 0.135f;
    for (int s = -1; s <= 1; s += 2) m.pole({px + 0.006f, -0.06f, float(s) * (pz + 0.012f)}, {px, H - 0.01f + m.rng.in(-0.02f, 0.015f), float(s) * pz}, 0.058f, 0.050f, kMatBark, 0.006f);
    const float pin = beam(px).y + br + 0.026f;
    m.pole({px, pin, -pz - 0.125f}, {px, pin + 0.006f, pz + 0.115f}, 0.028f, 0.025f, kMatHewn, 0.0f, 10, 6);
    m.pole({px, 0.155f, -pz - 0.095f}, {px, 0.155f, pz + 0.095f}, 0.030f, 0.027f, kMatBark, 0.004f, 10, 6);
    for (int s = -1; s <= 1; s += 2) m.wrap({px, pin - 0.075f, float(s) * pz}, {0, 1, 0}, 0.051f, 4);
    // The weight: a river stone roped twice round, slung from the beam.
    const float wx = X - 0.185f;
    const V3 top = beam(wx), stone = {wx, 0.345f, 0.0f}, sr = {0.148f, 0.172f, 0.135f};
    m.lump(stone, sr, kMatStone, 0.25f, 0.10f, 26, 16);
    for (int k = 0; k < 2; ++k) {
        std::vector<V3> p;
        const float ax = k ? 1.0f : 0.0f, az = k ? 0.0f : 1.0f, g = 0.008f;
        for (int i = 0; i <= 28; ++i) {
            const float ph = kTau * float(i) / 28.0f - 1.5707963f;
            p.push_back(stone + V3{ax * (1.05f * sr.x + g) * std::cos(ph), (1.05f * sr.y + g) * std::sin(ph), az * (1.05f * sr.z + g) * std::cos(ph)});
        }
        m.cord(p, 0.0085f);
    }
    const float knot = stone.y + 1.05f * sr.y + 0.010f;
    for (int s = -1; s <= 1; s += 2) m.cord({{wx, knot, 0.0f}, {wx + 0.004f * float(s), 0.5f * (knot + top.y), 0.030f * float(s)}, {wx, top.y, 0.062f * float(s)}}, 0.0080f);
    m.wrap({wx - 0.018f, top.y + 0.002f, 0.0f}, unit(beam(1.0f) - beam(0.0f)), br * 0.90f, 4, 0.0080f);
    m.wrap({wx, knot - 0.008f, 0.0f}, {0, 1, 0}, 0.016f, 4, 0.0065f);
    // The basket, heaped.
    const V3 bk = {0.285f, 0.0f, Z - 0.205f};
    m.turned(bk, {{0.0f, 0.0f}, {0.110f, 0.0f}, {0.124f, 0.014f}, {0.150f, 0.090f}, {0.160f, 0.168f}, {0.170f, 0.180f}, {0.160f, 0.192f}, {0.148f, 0.182f}, {0.142f, 0.130f}, {0.0f, 0.125f}},
             30, kMatPlait, 0.5f, 0.020f);
    for (int i = 0; i < 90; ++i) {
        const float a = m.rng.in(0.0f, kTau), r = 0.138f * std::sqrt(m.rng.next()), k = r / 0.138f;
        m.lump(bk + V3{r * std::cos(a), 0.158f + 0.050f * (1.0f - k * k) + m.rng.in(-0.006f, 0.004f), r * std::sin(a)},
               {m.rng.in(0.011f, 0.015f), m.rng.in(0.010f, 0.012f), m.rng.in(0.011f, 0.015f)}, kMatOlive, m.rng.next(), 0.0f, 8, 5);
    }
    for (int i = 0; i < 5; ++i)
        m.lump({bk.x + m.rng.in(-0.25f, 0.12f), 0.010f, bk.z + m.rng.in(-0.22f, 0.12f)}, {0.013f, 0.011f, 0.012f}, kMatOlive, m.rng.next(), 0.0f, 8, 5);
}

}  // namespace build
}  // namespace engine

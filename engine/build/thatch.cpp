#include "engine/build/thatch.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "engine/build/structures.h"

namespace engine {
namespace build {
namespace {

// WHAT A STRAW VERTEX SAYS (build.hlsl's straw_look): `mat` 4 the mattress,
// 6 a card of loose straw, 7 a hazel rod; `uv` metres (a card's: its number
// plus how far across it, and how far down it); `tan` the occlusion, the
// tone of its tuft and its GROUP.
constexpr float kMatStraw = 4.0f, kMatCard = 6.0f, kMatRod = 7.0f;

struct V3 { float x, y, z; };
V3 v3(const float* p) { return {p[0], p[1], p[2]}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float len(V3 a) { return std::sqrt(dot(a, a)); }
V3 unit(V3 a, V3 or_else) { const float l = len(a); return l > 1e-7f ? a * (1.0f / l) : or_else; }
float lerp(float a, float b, float t) { return a + (b - a) * t; }
float smooth(float e0, float e1, float x) {
    const float t = (std::min)(1.0f, (std::max)(0.0f, (x - e0) / (e1 - e0)));
    return t * t * (3.0f - 2.0f * t);
}

struct Rng {
    uint32_t s;
    float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
    float in(float a, float b) { return a + (b - a) * next(); }
};

// Value noise in -1..1.
float hash2(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ seed;
    h ^= h >> 13; h *= 0x5BD1E995u; h ^= h >> 15;
    return float(h & 0xFFFFFFu) / 8388607.5f - 1.0f;
}
float noise2(float x, float y, uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = int(fx), iy = int(fy);
    float u = x - fx, v = y - fy;
    u = u * u * (3.0f - 2.0f * u); v = v * v * (3.0f - 2.0f * v);
    return lerp(lerp(hash2(ix, iy, seed), hash2(ix + 1, iy, seed), u),
                lerp(hash2(ix, iy + 1, seed), hash2(ix + 1, iy + 1, seed), u), v);
}

struct P { V3 p; float u, v, ao, tone; };

// A GRID of rows x cols points, smooth-shaded by central differences. The
// sign of its normals is set where it starts, by `ref`, and kept -- an eave
// rolls right under. `flat0` / `flat1`: the axis to take out of the first
// and last column's normals, so a join shades as one surface; `row0`: the
// normal of the first row outright.
struct Grid {
    int R = 0, C = 0;
    std::vector<P> p;
    Grid(int r, int c) : R(r), C(c), p(size_t(r) * size_t(c)) {}
    P& at(int r, int c) { return p[size_t(r) * size_t(C) + size_t(c)]; }
};

void push(PieceDef& d, V3 p, V3 n, float u, float v, float ao, float tone, int group, float mat) {
    PieceDef::Vertex x = {};
    x.pos[0] = p.x; x.pos[1] = p.y; x.pos[2] = p.z;
    x.nrm[0] = n.x; x.nrm[1] = n.y; x.nrm[2] = n.z;
    x.mat = mat;
    x.tan[0] = ao; x.tan[1] = tone; x.tan[2] = float(group);
    x.uv[0] = u; x.uv[1] = v;
    d.draw_verts.push_back(x);
}

// Front faces are clockwise from outside (piece_table.cpp's add_box).
void tri(PieceDef& d, uint32_t a, uint32_t b, uint32_t c) {
    const PieceDef::Vertex &A = d.draw_verts[a], &B = d.draw_verts[b], &C = d.draw_verts[c];
    const V3 n = cross(v3(C.pos) - v3(A.pos), v3(B.pos) - v3(A.pos));
    if (dot(n, n) < 1e-16f) return;
    const V3 want = v3(A.nrm) + v3(B.nrm) + v3(C.nrm);
    d.draw_idx.push_back(a);
    if (dot(n, want) >= 0.0f) { d.draw_idx.push_back(b); d.draw_idx.push_back(c); }
    else { d.draw_idx.push_back(c); d.draw_idx.push_back(b); }
}

void emit(PieceDef& d, Grid& g, V3 ref, int group, const V3* flat0 = nullptr, const V3* flat1 = nullptr,
          const V3* row0 = nullptr, const V3* row1 = nullptr) {
    const uint32_t base = uint32_t(d.draw_verts.size());
    std::vector<V3> n(g.p.size());
    float sign = 0.0f;
    V3 last = ref;
    for (int r = 0; r < g.R; ++r)
        for (int c = 0; c < g.C; ++c) {
            const V3 dr = g.at((std::min)(r + 1, g.R - 1), c).p - g.at((std::max)(r - 1, 0), c).p;
            const V3 dc = g.at(r, (std::min)(c + 1, g.C - 1)).p - g.at(r, (std::max)(c - 1, 0)).p;
            V3 m = cross(dr, dc);
            if (dot(m, m) < 1e-14f) m = last * (sign == 0.0f ? 1.0f : sign);
            else if (sign == 0.0f) sign = dot(m, ref) >= 0.0f ? 1.0f : -1.0f;
            m = unit(m * (sign == 0.0f ? 1.0f : sign), ref);
            if (c == 0 && flat0) m = unit(m - *flat0 * dot(m, *flat0), ref);
            if (c == g.C - 1 && flat1) m = unit(m - *flat1 * dot(m, *flat1), ref);
            if (r == 0 && row0) m = *row0;
            if (r == g.R - 1 && row1) m = *row1;
            last = m;
            n[size_t(r) * size_t(g.C) + size_t(c)] = m;
        }
    for (size_t i = 0; i < g.p.size(); ++i)
        push(d, g.p[i].p, n[i], g.p[i].u, g.p[i].v, g.p[i].ao, g.p[i].tone, group, kMatStraw);
    for (int r = 0; r + 1 < g.R; ++r)
        for (int c = 0; c + 1 < g.C; ++c) {
            const uint32_t a = base + uint32_t(r * g.C + c), b = a + 1, e = a + uint32_t(g.C), f = e + 1;
            tri(d, a, b, f);
            tri(d, a, f, e);
        }
}

// A CARD OF LOOSE STRAW: three points down it, `w` wide along `side`, cut
// into strands in the pixel shader. `both` draws its back as well.
void card(PieceDef& d, Rng& rng, const V3 (&mid)[3], V3 side, float w, V3 n, float ao, float ground, int group,
          bool both) {
    const float id = std::floor(rng.next() * 400.0f);
    const float tone = ground + rng.in(-0.3f, 0.3f);      // the straw it lies on, near enough
    for (int face = 0; face < (both ? 2 : 1); ++face) {
        const uint32_t base = uint32_t(d.draw_verts.size());
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 2; ++c)
                push(d, mid[r] + side * ((float(c) - 0.5f) * w), n, id + 0.001f + 0.998f * float(c),
                     0.5f * float(r), lerp(ao, 1.0f, 0.4f * float(r)), tone, group, kMatCard);
        // Wound by the CARD's own face, not by the slope's normal it is lit by.
        for (int r = 0; r < 2; ++r) {
            const uint32_t a = base + uint32_t(r * 2), b = a + 1, e = a + 2, f = a + 3;
            const V3 fn = cross(v3(d.draw_verts[e].pos) - v3(d.draw_verts[a].pos),
                                v3(d.draw_verts[b].pos) - v3(d.draw_verts[a].pos));
            const bool fwd = (dot(fn, n) >= 0.0f) != (face == 1);
            const uint32_t t[6] = {a, fwd ? b : e, fwd ? e : b, b, fwd ? f : e, fwd ? e : f};
            for (uint32_t k : t) d.draw_idx.push_back(k);
        }
    }
}

// A hazel rod: a four-sided stick.
void rod(PieceDef& d, V3 a, V3 b, V3 up, float r, int group) {
    const V3 ax = unit(b - a, up), sd = unit(cross(ax, up), up), u2 = cross(sd, ax);
    const uint32_t base = uint32_t(d.draw_verts.size());
    for (int e = 0; e < 2; ++e)
        for (int k = 0; k < 4; ++k) {
            const V3 n = k == 0 ? sd : (k == 1 ? u2 : (k == 2 ? sd * -1.0f : u2 * -1.0f));
            push(d, (e ? b : a) + n * r, n, float(k) * r, e ? len(b - a) : 0.0f, 1.0f, 0.0f, group, kMatRod);
        }
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t p0 = base + k, p1 = base + (k + 1) % 4, q0 = p0 + 4, q1 = p1 + 4;
        tri(d, p0, p1, q1);
        tri(d, p0, q1, q0);
    }
}

// THE EAVE'S AND THE VERGE'S SECTION, out from the plate's edge: how far (a
// share of the reach), how much of the mattress's height is left, a little
// off it in metres, and the occlusion. Over the shoulder, down the cut face
// and back under.
struct Sec { float d, f, m, ao; };
const Sec kEaveSec[9] = {{0.0f, 1.0f, 0.0f, 1.0f},     {0.34f, 1.0f, -0.002f, 1.0f},
                         {0.62f, 1.0f, -0.014f, 1.0f}, {0.82f, 0.9f, -0.018f, 1.0f},
                         {0.95f, 0.68f, -0.01f, 0.95f}, {1.0f, 0.34f, 0.0f, 0.8f},
                         {0.95f, 0.06f, 0.0f, 0.6f},   {0.78f, 0.0f, -0.02f, 0.42f},
                         {0.0f, 0.0f, -0.045f, 0.3f}};

}  // namespace

void thatch_plane(PieceDef& d, const ThatchPlane& pl, const ThatchLook& k) {
    const V3 O = v3(pl.o), A = v3(pl.A), U = v3(pl.U), N = v3(pl.N);
    const float base_q = 0.74f * k.thickness, step = 0.24f * k.thickness;
    const int courses = (std::max)(1, int(pl.slen / k.course + 0.5f));
    const float e = pl.slen / float(courses);
    Rng rng = {k.seed};
    auto P3 = [&](float a, float s, float q) { return O + A * a + U * s + N * q; };
    auto lo = [&](float s) { return pl.lo0 + pl.lo1 * s; };
    auto hi = [&](float s) { return pl.hi0 + pl.hi1 * s; };
    // Nothing moves at an edge a neighbour may share.
    auto fade_a = [&](float a) {
        float f = 1.0f;
        if (pl.lo_edge) f *= smooth(0.0f, 0.16f, a - pl.lo0);
        if (pl.hi_edge) f *= smooth(0.0f, 0.16f, pl.hi0 - a);
        return f;
    };
    auto fade_s = [&](float s) { return smooth(0.0f, 0.12f, s) * smooth(0.0f, 0.12f, pl.slen - s); };
    auto wander = [&](float a, int c) {
        return fade_a(a) * (0.058f * noise2(a / 0.47f, float(c) * 7.3f, k.seed) +
                            0.026f * noise2(a / 0.13f, float(c) * 5.1f, k.seed + 1u));
    };
    auto lump = [&](float a, float s) {
        return fade_a(a) * fade_s(s) *
               (0.020f * noise2(a / 0.62f, s / 0.75f, k.seed + 2u) + 0.010f * noise2(a / 0.21f, s / 0.33f, k.seed + 3u) +
                0.007f * noise2(a / 0.085f, s / 0.2f, k.seed + 4u));
    };
    auto tone = [&](float a, float s) { return 0.8f * noise2(a / 0.11f, s / 0.5f, k.seed + 5u); };
    // The ROWS up the slope: s, height, occlusion, and which course line it
    // moves with (-1 none). A course's line is half way up its course, so a
    // piece begins and ends on the plain slope between two.
    struct Row { float s, q, ao; int line; };
    std::vector<Row> rows;
    const float mid_q = base_q + 0.5f * step;
    rows.push_back({0.0f, mid_q, 1.0f, -1});
    for (int c = 0; c < courses; ++c) {
        const float s = (float(c) + 0.5f) * e;
        rows.push_back({s - 0.07f, base_q + 0.16f * step, 0.92f, c});
        rows.push_back({s - 0.004f, base_q, 0.55f, c});
        rows.push_back({s - 0.014f, base_q + 0.55f * step, 0.8f, c});
        rows.push_back({s + 0.012f, base_q + 0.94f * step, 1.0f, c});
        rows.push_back({s + 0.06f, base_q + step, 1.0f, c});
        rows.push_back({float(c + 1) * e, mid_q, 1.0f, -1});
    }
    const int R = int(rows.size());
    // The slope of the profile half way up a course, where every piece begins
    // and ends: said once, so the eave, the core and the piece above agree. By
    // one-sided differences each side of the join had its own, and a straight
    // line showed across the roof.
    const V3 join = unit(N + U * (0.84f * step / (e - 0.13f)), N);
    const float widest = (std::max)(hi(0.0f) - lo(0.0f), hi(pl.slen) - lo(pl.slen));
    const int C = (std::max)(6, int(widest / 0.085f + 0.5f)) + 1;
    // --- the core
    {
        Grid g(R, C);
        for (int r = 0; r < R; ++r) {
            const Row& w = rows[size_t(r)];
            const float l = lo(w.s), h = (std::max)(l, hi(w.s));
            for (int c = 0; c < C; ++c) {
                const float a = lerp(l, h, float(c) / float(C - 1));
                const float s = w.s + (w.line >= 0 ? wander(a, w.line) : 0.0f);
                P& x = g.at(r, c);
                x.p = P3(a, s, w.q + lump(a, s));
                x.u = a;
                x.v = r == 0 ? 0.0f : g.at(r - 1, c).v - len(x.p - g.at(r - 1, c).p);
                x.ao = w.ao;
                x.tone = tone(a, s);
            }
        }
        emit(d, g, N, 0, pl.lo_edge ? &A : nullptr, pl.hi_edge ? &A : nullptr, &join, &join);
    }
    const int S = 9;
    // --- the eave: the same columns, out and down past the plate
    auto eave_out = [&](float a) {
        return kThatchEave * (1.0f + fade_a(a) * (0.10f * noise2(a / 0.3f, 3.0f, k.seed + 6u) +
                                                  0.05f * noise2(a / 0.1f, 9.0f, k.seed + 7u)));
    };
    if (pl.eave >= 0) {
        Grid g(S, C);
        for (int r = 0; r < S; ++r) {
            const Sec& z = kEaveSec[r];
            for (int c = 0; c < C; ++c) {
                const float t = float(c) / float(C - 1);
                const float a0 = lerp(lo(0.0f), hi(0.0f), t);
                const float s = -z.d * eave_out(a0);
                const float a = lerp(lo(s), hi(s), t);
                P& x = g.at(r, c);
                x.p = P3(a, s, z.f * mid_q + z.m);
                x.u = a;
                x.v = r == 0 ? 0.0f : g.at(r - 1, c).v + len(x.p - g.at(r - 1, c).p);
                x.ao = z.ao;
                x.tone = tone(a, s);
            }
        }
        emit(d, g, N, pl.eave, pl.lo_edge ? &A : nullptr, pl.hi_edge ? &A : nullptr, &join);
        // THE HANGING STRAW: rings of cards off the shoulder, the cut face
        // and the under edge, out along the slope and sinking.
        const float ring_d[3] = {0.66f, 0.93f, 0.90f}, ring_f[3] = {0.97f, 0.55f, 0.08f};
        for (int ring = 0; ring < 3; ++ring) {
            const float l = lo(-kThatchEave * ring_d[ring]), h = hi(-kThatchEave * ring_d[ring]);
            for (float a = l + rng.in(0.0f, 0.06f); a < h; a += rng.in(0.055f, 0.105f)) {
                const V3 out = unit(U * -1.0f + A * rng.in(-0.22f, 0.22f), U);
                const V3 down = {0.0f, -1.0f, 0.0f};
                const float L = rng.in(0.10f, 0.19f) * (ring == 0 ? 1.15f : 0.9f);
                const V3 p0 = P3(a, -ring_d[ring] * eave_out(a), ring_f[ring] * mid_q);
                const V3 p1 = p0 + out * (0.52f * L) + down * (0.12f * L);
                const V3 p2 = p1 + out * (0.36f * L) + down * (0.36f * L);
                const V3 m[3] = {p0, p1, p2};
                const V3 n = unit(N + U * (-0.35f * float(ring)) + A * rng.in(-0.3f, 0.3f), N);
                card(d, rng, m, A, rng.in(0.10f, 0.16f), n, ring == 0 ? 0.95f : (ring == 1 ? 0.75f : 0.5f),
                     tone(a, 0.0f), pl.eave, true);
            }
        }
    }
    // --- the verges: the same rows, out past the side
    for (int side = 0; side < 2; ++side) {
        const int grp = side ? pl.hi : pl.lo;
        if (grp < 0) continue;
        const float sg = side ? 1.0f : -1.0f, a0 = side ? pl.hi0 : pl.lo0;
        auto reach = [&](float s) {
            return kThatchVerge * (1.0f + fade_s(s) * (0.12f * noise2(s / 0.35f, 5.0f + sg, k.seed + 8u) +
                                                       0.06f * noise2(s / 0.11f, 2.0f + sg, k.seed + 9u)));
        };
        Grid g(R, S);
        for (int r = 0; r < R; ++r) {
            const Row& w = rows[size_t(r)];
            for (int c = 0; c < S; ++c) {
                const Sec& z = kEaveSec[c];
                P& x = g.at(r, c);
                x.p = P3(a0 + sg * z.d * reach(w.s), w.s, z.f * w.q + z.m);
                x.u = c == 0 ? a0 : g.at(r, c - 1).u + sg * len(x.p - g.at(r, c - 1).p);
                x.v = c > 0 ? g.at(r, 0).v : (r == 0 ? 0.0f : g.at(r - 1, 0).v - len(x.p - g.at(r - 1, 0).p));
                x.ao = z.ao * w.ao;
                x.tone = tone(a0 + 0.3f * sg * float(c), w.s);
            }
        }
        emit(d, g, N, grp, &A);
        for (float s = 0.1f; s < pl.slen; s += rng.in(0.10f, 0.18f)) {
            const int q = int(rng.next() * 3.0f);
            const float dd = q == 0 ? 0.7f : (q == 1 ? 0.92f : 0.97f), ff = q == 0 ? 0.95f : (q == 1 ? 0.7f : 0.35f);
            const V3 sdn = unit(U * -1.0f + A * (sg * rng.in(0.08f, 0.45f)), U);
            const float L = rng.in(0.10f, 0.18f);
            const V3 p0 = P3(a0 + sg * dd * kThatchVerge, s, ff * mid_q);
            const V3 m[3] = {p0, p0 + sdn * (0.5f * L) + N * 0.006f, p0 + sdn * L};
            const V3 n = unit(N * ff + A * (sg * (1.0f - 0.6f * ff)), N);
            card(d, rng, m, unit(cross(sdn, n), A), rng.in(0.06f, 0.10f), n, 0.9f, 0.0f, grp, true);
        }
        // --- where that side and the eave both end: the corner, swept
        const int cg = side ? pl.eave_hi : pl.eave_lo;
        if (cg < 0) continue;
        const int T = 7;
        Grid h(T, S);
        for (int r = 0; r < T; ++r) {
            const float ph = 1.5707963f * float(r) / float(T - 1);
            for (int c = 0; c < S; ++c) {
                const Sec& z = kEaveSec[c];
                P& x = h.at(r, c);
                x.p = P3(a0 + sg * z.d * kThatchVerge * std::cos(ph), -z.d * kThatchEave * std::sin(ph),
                         z.f * mid_q + z.m);
                x.u = a0 + sg * z.d * kThatchVerge * std::cos(ph);
                x.v = z.d * kThatchEave * std::sin(ph) + (1.0f - z.f) * mid_q;
                x.ao = z.ao;
                x.tone = 0.2f;
            }
        }
        emit(d, h, N, cg);
        for (int i = 0; i < 9; ++i) {
            const float ph = 1.5707963f * rng.next(), dd = rng.in(0.7f, 0.96f);
            const V3 dir = unit(A * (sg * 0.5f * std::cos(ph)) - U, U);
            const float L = rng.in(0.10f, 0.17f);
            const V3 p0 = P3(a0 + sg * dd * kThatchVerge * std::cos(ph), -dd * kThatchEave * std::sin(ph),
                             rng.in(0.2f, 0.95f) * mid_q);
            const V3 m[3] = {p0, p0 + dir * (0.5f * L), p0 + dir * (0.9f * L) + V3{0.0f, -0.3f * L, 0.0f}};
            card(d, rng, m, unit(cross(dir, N), A), rng.in(0.08f, 0.13f), N, 0.85f, 0.2f, cg, true);
        }
    }
    // --- the fraying: a fringe off every course's line, and stray tufts
    // lifted a little off the slope between.
    for (int c = 0; c < courses; ++c) {
        const float sl = (float(c) + 0.5f) * e;
        for (int pass = 0; pass < 2; ++pass) {
            const float s_at = pass == 0 ? sl : sl + 0.5f * e;
            const float l = lo(s_at), h = hi(s_at);
            for (float a = l + rng.in(0.0f, 0.06f); a < h;
                 a += pass == 0 ? rng.in(0.05f, 0.09f) : rng.in(0.16f, 0.5f)) {
                const float w = wander(a, c);
                const float L = pass == 0 ? rng.in(0.13f, 0.24f) : rng.in(0.12f, 0.20f);
                const V3 dir = unit(A * rng.in(-0.16f, 0.16f) - U, U);
                const float s0 = pass == 0 ? sl + w + rng.in(0.03f, 0.07f) : sl + e * rng.in(0.35f, 0.95f);
                if (s0 > pl.slen - 0.02f || s0 - L < -0.05f) continue;
                // The surface under a point `s` up this course or the one below.
                auto under = [&](float s) {
                    const float x = s - (sl + w);
                    const float t = x >= 0.0f ? x / e : 1.0f + x / e;
                    return base_q + step * (1.0f - (std::min)(1.0f, t)) + lump(a, s);
                };
                const float lift = pass == 0 ? 0.006f : 0.003f;
                const float s1 = s0 - 0.5f * L, s2 = s0 - L;
                const float q0 = under(s0) + lift;
                float q2 = under(s2) + rng.in(0.006f, 0.024f);
                float q1 = (std::max)(0.5f * (q0 + q2), under(s1) + 0.008f);
                const V3 p0 = P3(a, s0, q0);
                const V3 al = dir + U;                      // its lean along the eave
                const V3 m[3] = {p0, P3(a, s1, q1) + al * (0.5f * L), P3(a, s2, q2) + al * L};
                const V3 n = unit(N + A * rng.in(-0.14f, 0.14f) + U * rng.in(-0.08f, 0.08f), N);
                card(d, rng, m, unit(cross(dir, N), A), rng.in(0.10f, 0.17f), n, 1.0f, tone(a, s1), 0, false);
            }
        }
    }
}

void thatch_wrap(PieceDef& d, const ThatchWrap& w, const ThatchLook& k) {
    const V3 P0 = v3(w.P0), D = v3(w.D), N = v3(w.N), B = v3(w.B);
    // Down the plane, square to the line, away from the other half.
    V3 T = cross(N, D);
    if (dot(T, B) > 0.0f) T = T * -1.0f;
    const float cb = (std::max)(0.2f, dot(N, B));
    const float tb = std::sqrt((std::max)(0.0f, 1.0f - cb * cb)) / cb;
    const float base_q = 0.74f * k.thickness;
    const float top = k.thickness + 0.045f;                 // the block stands over the courses
    const float wide = 0.34f;
    Rng rng = {k.seed ^ 0xA511E9B3u};
    auto fade = [&](float a) { return smooth(0.0f, 0.12f, a) * smooth(0.0f, 0.12f, w.len - a); };
    // The SECTION from the peak down: how far (of the whole way), height,
    // occlusion; the peak rounded off along the bisector.
    struct Row { float x, q, ao; };
    const Row rows[11] = {{0.0f, top, 1.0f},          {0.07f, top, 1.0f},  {0.16f, top, 1.0f},
                          {0.30f, top, 1.0f},         {0.5f, top, 1.0f},   {0.74f, top, 1.0f},
                          {0.92f, top - 0.004f, 1.0f}, {0.99f, top - 0.022f, 1.0f}, {1.02f, lerp(top, base_q, 0.5f), 0.8f},
                          {1.0f, base_q + 0.01f, 0.5f}, {0.985f, base_q - 0.03f, 0.35f}};
    const int R = 11;
    auto point = [&](float a, int r, float f, float m) {
        const Row& z = rows[r];
        const float thin = w.sinks ? lerp(0.5f, 1.0f, smooth(-0.25f, 1.0f, a / w.len)) : 1.0f;
        const float q = z.q * f * thin + m;
        const float x0 = -q * tb;                           // where the two halves meet
        const float out = wide * (1.0f + fade(a) * (0.09f * noise2(a / 0.24f, 1.0f, k.seed + 20u) +
                                                    0.05f * noise2(a / 0.09f, 4.0f, k.seed + 21u)));
        const float x = lerp(x0, out * lerp(0.7f, 1.0f, thin), z.x);
        const float away = x - x0;
        const float bump = fade(a) * smooth(0.02f, 0.14f, away) * smooth(1.0f, 0.9f, z.x) *
                           0.012f * noise2(a / 0.2f, x / 0.2f, k.seed + 22u);
        const float drop = 0.055f * f * std::exp(-away / 0.075f);
        return P0 + D * a + T * x + N * (q + (z.x < 1.0f ? bump : 0.0f)) - B * drop;
    };
    const int C = (std::max)(4, int(w.len / 0.085f + 0.5f)) + 1;
    {
        Grid g(R, C);
        for (int r = 0; r < R; ++r)
            for (int c = 0; c < C; ++c) {
                const float a = w.len * float(c) / float(C - 1);
                P& x = g.at(r, c);
                x.p = point(a, r, 1.0f, 0.0f);
                x.u = a;
                x.v = r == 0 ? 0.0f : g.at(r - 1, c).v + len(x.p - g.at(r - 1, c).p);
                x.ao = rows[r].ao;
                x.tone = 0.25f + 0.6f * noise2(a / 0.1f, 0.3f * float(r), k.seed + 23u);
            }
        emit(d, g, N, w.group, &D, &D, &B);
    }
    // THE BACK of a slope with nothing on its other side, from the peak down
    // to the plate; where the other half stands it is inside the straw.
    if (w.back) {
        const V3 away = unit(cross(D, B), N);
        const V3 out = dot(away, N) < 0.0f ? away : away * -1.0f;
        Grid g(2, 3);
        const float a0 = w.end0 >= 0 ? -0.7f * w.ext0 : 0.0f, a1 = w.end1 >= 0 ? w.len + 0.7f * w.ext1 : w.len;
        for (int c = 0; c < 3; ++c) {
            const float a = lerp(a0, a1, 0.5f * float(c));
            const V3 pk = point(0.0f, 0, 1.0f, 0.0f) + D * a, ft = P0 + D * a - B * 0.05f;
            g.at(0, c) = {pk, a, 0.0f, 0.9f, 0.0f};
            g.at(1, c) = {ft, a, len(pk - ft), 0.6f, 0.0f};
        }
        emit(d, g, out, w.group);
    }
    // THE ENDS, rolled over as a verge is.
    for (int side = 0; side < 2; ++side) {
        const int grp = side ? w.end1 : w.end0;
        const float reach = side ? w.ext1 : w.ext0;
        if (grp < 0) continue;
        const float sg = side ? 1.0f : -1.0f, a0 = side ? w.len : 0.0f;
        Grid g(R, 9);
        for (int r = 0; r < R; ++r)
            for (int c = 0; c < 9; ++c) {
                const Sec& z = kEaveSec[c];
                P& x = g.at(r, c);
                x.p = point(a0, r, z.f, z.m) + D * (sg * z.d * reach);
                x.u = a0 + sg * z.d * reach;
                x.v = c == 0 ? (r == 0 ? 0.0f : g.at(r - 1, 0).v + len(x.p - g.at(r - 1, 0).p)) : g.at(r, 0).v;
                x.ao = z.ao * rows[r].ao;
                x.tone = 0.3f;
            }
        emit(d, g, N, grp, &D);
    }
    // Its cut edge frays over the slope.
    for (float a = rng.in(0.0f, 0.05f); a < w.len; a += rng.in(0.055f, 0.10f)) {
        const V3 dir = unit(T + D * rng.in(-0.16f, 0.16f), T);
        const float L = rng.in(0.09f, 0.16f);
        const V3 p0 = point(a, 6, 1.0f, 0.004f);
        const V3 m[3] = {p0, p0 + dir * (0.5f * L) - N * 0.012f, p0 + dir * L - N * (0.8f * (top - base_q) * 0.7f)};
        card(d, rng, m, unit(cross(dir, N), D), rng.in(0.09f, 0.14f), unit(N + D * rng.in(-0.25f, 0.25f), N), 1.0f,
             0.25f, w.group, false);
    }
    // THE RODS that pin it: two along it and a zigzag between.
    if (w.rods) {
        const V3 lift = N * 0.007f;
        auto on = [&](float a, float x) { return P0 + D * a + T * x + N * top + lift; };
        const float x0 = 0.075f, x1 = 0.255f, r = 0.0065f;
        rod(d, on(0.0f, x0), on(w.len, x0), N, r, w.group);
        rod(d, on(0.0f, x1), on(w.len, x1), N, r, w.group);
        const int n = (std::max)(1, int(w.len / 0.25f + 0.5f));
        const float g = w.len / float(n);
        for (int i = 0; i < n; ++i)
            rod(d, on(g * float(i), i & 1 ? x1 : x0), on(g * float(i + 1), i & 1 ? x0 : x1), N, 0.8f * r, w.group);
    }
}

uint32_t straw_groups(const PieceDef& d, uint32_t open) {
    uint32_t m = 0;
    for (size_t g = 0; g < d.straw_groups.size(); ++g) {
        const PieceDef::StrawGroup& s = d.straw_groups[g];
        if ((open & s.all) == s.all && (s.any == 0 || (open & s.any) != 0)) m |= 1u << g;
    }
    return m;
}

void find_straw_masks(const PieceTable& t, const std::vector<Placed>& placed, std::vector<uint16_t>& out) {
    out.assign(placed.size(), 0);
    // EVERY EDGE AS A POINT PER METRE of its plan, at the middles, so a 1 m
    // piece beside half of a 2 m one puts its point on one of the other's.
    struct Mark { V3 p, n; uint32_t piece; uint8_t kind; };
    std::vector<Mark> marks;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells;
    const float kCell = 0.25f, kNear = 0.03f;
    auto key = [](int x, int y, int z) {
        return (uint64_t(uint32_t(x) & 0x1FFFFFu) << 42) | (uint64_t(uint32_t(y) & 0x1FFFFFu) << 21) |
               uint64_t(uint32_t(z) & 0x1FFFFFu);
    };
    auto turn = [](const float q[4], V3 v) {
        const V3 u = {q[0], q[1], q[2]};
        const V3 c = cross(u, v) * 2.0f;
        return v + c * q[3] + cross(u, c);
    };
    struct Range { uint32_t first, count; };
    std::vector<Range> ranges;
    std::vector<uint32_t> range_at(placed.size(), 0xFFFFFFFFu);
    for (size_t i = 0; i < placed.size(); ++i) {
        const Placed& q = placed[i];
        const PieceDef& d = t[int(q.type)];
        if (d.roof_edges.empty()) continue;
        range_at[i] = uint32_t(ranges.size());
        for (const PieceDef::RoofEdge& e : d.roof_edges) {
            ranges.push_back({uint32_t(marks.size()), uint32_t(e.points)});
            for (int k = 0; k < e.points; ++k) {
                const float f = (float(k) + 0.5f) / float(e.points);
                const V3 m = v3(e.a) * (1.0f - f) + v3(e.b) * f;
                const V3 p = v3(q.pos) + turn(q.rot, m);
                cells[key(int(std::floor(p.x / kCell)), int(std::floor(p.y / kCell)), int(std::floor(p.z / kCell)))]
                    .push_back(uint32_t(marks.size()));
                marks.push_back({p, turn(q.rot, v3(e.n)), uint32_t(i), uint8_t(e.kind)});
            }
        }
    }
    auto carried_on = [&](const Mark& m) {
        const int lo[3] = {int(std::floor((m.p.x - kNear) / kCell)), int(std::floor((m.p.y - kNear) / kCell)),
                           int(std::floor((m.p.z - kNear) / kCell))};
        const int hi[3] = {int(std::floor((m.p.x + kNear) / kCell)), int(std::floor((m.p.y + kNear) / kCell)),
                           int(std::floor((m.p.z + kNear) / kCell))};
        for (int x = lo[0]; x <= hi[0]; ++x)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int z = lo[2]; z <= hi[2]; ++z) {
                    const auto it = cells.find(key(x, y, z));
                    if (it == cells.end()) continue;
                    for (uint32_t j : it->second) {
                        const Mark& o = marks[j];
                        if (o.piece == m.piece || len(o.p - m.p) > kNear) continue;
                        if (m.kind == PieceDef::RoofEdge::Side) {
                            if (o.kind == PieceDef::RoofEdge::Side && dot(o.n, m.n) > 0.99f) return true;
                            continue;
                        }
                        // An eave on a ridge, the same way down the hill: a
                        // slope that goes on, at this pitch or another.
                        if (o.kind == PieceDef::RoofEdge::Side || o.kind == m.kind) continue;
                        const V3 a = unit({o.n.x, 0.0f, o.n.z}, {1, 0, 0}), b = unit({m.n.x, 0.0f, m.n.z}, {0, 0, 1});
                        if (dot(a, b) > 0.95f) return true;
                    }
                }
        return false;
    };
    for (size_t i = 0; i < placed.size(); ++i) {
        if (range_at[i] == 0xFFFFFFFFu) continue;
        const PieceDef& d = t[int(placed[i].type)];
        uint32_t open = 0;
        for (size_t e = 0; e < d.roof_edges.size(); ++e) {
            const Range& r = ranges[range_at[i] + e];
            bool all = r.count > 0;
            for (uint32_t k = 0; k < r.count && all; ++k) all = carried_on(marks[r.first + k]);
            if (!all) open |= 1u << e;
        }
        out[i] = uint16_t(straw_groups(d, open));
    }
}

}  // namespace build
}  // namespace engine

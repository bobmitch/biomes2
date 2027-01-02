// ---------------------------------------------------------------------------
// The undergrowth's meshes (undergrowth.h): every plant built at startup from
// its row of archetypes.json and the baked cards.
//
// All of it is one primitive, a STRIP: a card carried along a bending line,
// two or three vertices across (three folds it along its middle, as a dock
// leaf or a frond is). What differs is where the strips start and which way
// they lean. A bush is LOBES -- a few overlapping balls at the ends of its
// stems -- with sprigs set evenly over their outside, because one ball of
// leaves is a topiary and a scatter of leaves has no surface.
//
// A leaf's normal here is mostly its CROWN's: the direction out of the lobe
// and the bush it stands on. Lit by its own card's normal a bush is a heap of
// flat plates; the pixel shader puts the card's detail back on top.
// ---------------------------------------------------------------------------
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/foliage/undergrowth.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace {

const float kPi = 3.14159265f;

struct V3 { float x, y, z; };
V3 v3(float x, float y, float z) { return {x, y, z}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float len(V3 a) { return std::sqrt(dot(a, a)); }
V3 norm(V3 a) { const float l = len(a); return l > 1e-6f ? a * (1.0f / l) : v3(0, 1, 0); }
float clamp01(float x) { return std::max(0.0f, std::min(1.0f, x)); }
float step3(float a, float b, float x) { const float t = clamp01((x - a) / (b - a)); return t * t * (3 - 2 * t); }

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    float uni() { return float(next() >> 40) / float(1u << 24); }
    float in(float a, float b) { return a + (b - a) * uni(); }
    V3 dir() {
        const float y = in(-1.0f, 1.0f), a = uni() * 2 * kPi, r = std::sqrt(std::max(0.0f, 1 - y * y));
        return v3(std::cos(a) * r, y, std::sin(a) * r);
    }
};

using Vertex = Undergrowth::Vertex;
using Mesh = Undergrowth::Mesh;

enum { kLeaf = 0, kWood = 1, kPetal = 2, kStalk = 3, kWeed = 4, kStipe = 5 };

// What one strip or tube is made of.
struct Look {
    float layer = -1.0f;
    float kind = kLeaf;
    float u0 = 0.0f, u1 = 1.0f, v0 = 0.0f, v1 = 1.0f;   // v0 at the tip
    float col[3] = {1, 1, 1};
    float phase = 0.0f;
};

// How a plant answers for a point of itself: its share of the open sky, how
// far it gives in the wind, and which way "out" is there.
struct Body {
    float height = 1.0f, flex = 0.1f;
    float foot_ao = 0.45f;                // at the ground; 1 by a third of the height
    float give(float y) const { const float t = clamp01(y / height); return flex * height * t * std::sqrt(t); }
    float sky(float y) const { return foot_ao + (1 - foot_ao) * step3(0.0f, 0.4f, y / height); }
};

uint32_t put(Mesh& m, V3 p, V3 n, float u, float v, const Look& k, float flex, float ao) {
    Vertex q = {{p.x, p.y, p.z}, {n.x, n.y, n.z}, {u, v}, {k.layer, flex, ao, k.kind},
                {k.col[0], k.col[1], k.col[2], k.phase}};
    m.v.push_back(q);
    return uint32_t(m.v.size() - 1);
}
void quad(Mesh& m, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    const uint32_t t[6] = {a, b, c, a, c, d};
    m.i.insert(m.i.end(), t, t + 6);
}

// A card along the line `at` (its foot first), `side` its half width at each
// point, `fold` how far its middle drops below its edges (a share of the half
// width; 0 leaves it flat, two across). `nrm` answers for each vertex.
template <class N>
void strip(Mesh& m, const std::vector<V3>& at, const std::vector<V3>& side, float fold, const Look& k, const Body& b, N nrm) {
    const int across = fold != 0.0f ? 3 : 2;
    uint32_t first = uint32_t(m.v.size());
    const int n = int(at.size());
    for (int i = 0; i < n; ++i) {
        const float t = float(i) / float(n - 1);
        const V3 up = norm(cross(side[size_t(i)], at[size_t(std::min(i + 1, n - 1))] - at[size_t(std::max(i - 1, 0))]));
        for (int a = 0; a < across; ++a) {
            const float s = across == 3 ? float(a) - 1.0f : float(a) * 2.0f - 1.0f;
            V3 p = at[size_t(i)] + side[size_t(i)] * s;
            if (across == 3 && a != 1) p = p + up * (std::fabs(fold) * len(side[size_t(i)]) * (fold > 0 ? 1.0f : -1.0f));
            put(m, p, nrm(p, up, s), k.u0 + (k.u1 - k.u0) * (0.5f + 0.5f * s), k.v1 + (k.v0 - k.v1) * t, k, b.give(p.y), b.sky(p.y));
        }
    }
    for (int i = 0; i + 1 < n; ++i)
        for (int a = 0; a + 1 < across; ++a) {
            const uint32_t q = first + uint32_t(i * across + a);
            quad(m, q, q + 1, q + 1 + uint32_t(across), q + uint32_t(across));
        }
}

// A round stem through `at`, `r0` to `r1`; uv in metres for the bark.
void tube(Mesh& m, const std::vector<V3>& at, float r0, float r1, int sides, const Look& k, const Body& b) {
    const int n = int(at.size());
    const uint32_t first = uint32_t(m.v.size());
    float along = 0.0f;
    V3 sx = v3(1, 0, 0);
    for (int i = 0; i < n; ++i) {
        const V3 d = norm(at[size_t(std::min(i + 1, n - 1))] - at[size_t(std::max(i - 1, 0))]);
        sx = norm(sx - d * dot(sx, d));
        const V3 sz = cross(d, sx);
        const float r = r0 + (r1 - r0) * float(i) / float(n - 1);
        if (i) along += len(at[size_t(i)] - at[size_t(i - 1)]);
        for (int s = 0; s <= sides; ++s) {
            const float a = 2 * kPi * float(s) / float(sides);
            const V3 o = sx * std::cos(a) + sz * std::sin(a);
            const V3 p = at[size_t(i)] + o * r;
            put(m, p, o, float(s) / float(sides) * std::max(0.12f, 2 * kPi * r0) * 2.0f, along * 2.0f, k, b.give(p.y), 0.75f * b.sky(p.y));
        }
    }
    for (int i = 0; i + 1 < n; ++i)
        for (int s = 0; s < sides; ++s) {
            const uint32_t q = first + uint32_t(i * (sides + 1) + s);
            quad(m, q, q + 1, q + uint32_t(sides) + 2, q + uint32_t(sides) + 1);
        }
}

// The line a leaf or a stalk takes from `p`: out along `az`, `a0` from
// upright at its foot and `a0 + a1` at its tip.
std::vector<V3> arch(V3 p, float az, float a0, float a1, float length, int segs) {
    std::vector<V3> r = {p};
    for (int i = 0; i < segs; ++i) {
        const float a = a0 + a1 * (float(i) + 0.5f) / float(segs);
        p = p + v3(std::cos(az) * std::sin(a), std::cos(a), std::sin(az) * std::sin(a)) * (length / float(segs));
        r.push_back(p);
    }
    return r;
}

// A whole leaf on such a line, `half` its half width.
void leaf(Mesh& m, V3 p, float az, float a0, float a1, float length, float half, int segs, float fold, const Look& k, const Body& b,
          float roll = 0.0f, float up = 0.6f) {
    const std::vector<V3> at = arch(p, az, a0, a1, length, segs);
    const V3 s0 = v3(-std::sin(az), 0, std::cos(az));
    std::vector<V3> side;
    for (size_t i = 0; i < at.size(); ++i) {
        const V3 d = norm(at[std::min(i + 1, at.size() - 1)] - at[i > 0 ? i - 1 : 0]);
        const V3 u = cross(s0, d);
        // A card carries its own outline; a weed has none, and is drawn to a tip.
        const float t = float(i) / float(at.size() - 1);
        const float w = k.kind == float(kWeed) ? std::max(0.10f, std::sqrt(std::max(0.0f, 1.0f - t * t * t * t))) * std::min(1.0f, 0.55f + 2.5f * t) : 1.0f;
        side.push_back((s0 * std::cos(roll) + u * std::sin(roll)) * (half * w));
    }
    strip(m, at, side, fold, k, b, [&](V3, V3 n, float s) {
        if (n.y < 0) n = n * -1.0f;
        return norm(n + v3(0, up, 0) + s0 * (0.25f * s));
    });
}

// A flower's head facing `n`: a cupped disc of `rings` x 8, or one card.
void head(Mesh& m, V3 c, V3 n, float r, float cup, bool fine, Look k, const Body& b, float spin) {
    k.kind = kPetal;
    n = norm(n);
    V3 x = norm(cross(n, std::fabs(n.y) < 0.95f ? v3(0, 1, 0) : v3(1, 0, 0)));
    const V3 z = cross(n, x);
    x = x * std::cos(spin) + z * std::sin(spin);
    const V3 y = cross(n, x);
    const float fx = b.give(c.y);
    if (!fine) {
        uint32_t q[4];
        for (int i = 0; i < 4; ++i) {
            const float u = (i == 1 || i == 2) ? 1.0f : -1.0f, v = i >= 2 ? 1.0f : -1.0f;
            q[i] = put(m, c + x * (u * r) + y * (v * r) + n * (cup * r * 0.6f), norm(n + v3(0, 0.3f, 0)), 0.5f + 0.5f * u, 0.5f - 0.5f * v, k, fx, 1.0f);
        }
        quad(m, q[0], q[1], q[2], q[3]);
        return;
    }
    const uint32_t mid = put(m, c, n, 0.5f, 0.5f, k, fx, 0.8f);
    uint32_t ring[2] = {0, 0};
    for (int g = 0; g < 2; ++g) {
        ring[g] = uint32_t(m.v.size());
        const float q = g ? 1.0f : 0.5f;
        for (int i = 0; i < 8; ++i) {
            const float a = 2 * kPi * float(i) / 8.0f;
            const V3 o = x * std::cos(a) + y * std::sin(a);
            // Past the unit circle at the rim: the octagon must hold the petals.
            const float w = g ? 1.06f : 0.5f;
            put(m, c + o * (r * w) + n * (cup * r * q * q), norm(n + o * (-1.1f * cup * q) + v3(0, 0.25f, 0)),
                0.5f + 0.5f * w * std::cos(a), 0.5f - 0.5f * w * std::sin(a), k, fx, g ? 1.0f : 0.9f);
        }
    }
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t j = (i + 1) % 8;
        const uint32_t t[3] = {mid, ring[0] + i, ring[0] + j};
        m.i.insert(m.i.end(), t, t + 3);
        quad(m, ring[0] + i, ring[1] + i, ring[1] + j, ring[0] + j);
    }
}

void colour(Look& k, float r, float g, float b) { k.col[0] = r; k.col[1] = g; k.col[2] = b; }

}  // namespace

void Undergrowth::build_model(int kind, int variant, int level, Mesh& m, Crown& crown) const {
    const Kind& K = kinds_[size_t(kind)];
    // Every level draws its STRUCTURE from the same rolls, so a bush keeps its
    // lobes and its stems as it comes nearer; only the sprigs are re-dealt.
    Rng rs(uint64_t(kind) * 7919ull + uint64_t(variant) * 104729ull + 17ull);
    Rng rng(uint64_t(kind) * 6151ull + uint64_t(variant) * 3079ull + uint64_t(level) * 1543ull + 5ull);
    const float H = nominal(kind);
    const bool fine = level == 0;
    Body b;
    b.height = H;
    b.flex = 0.35f * K.flex;
    std::vector<float> lay;
    for (const std::string& n : K.leaf) lay.push_back(float(layer(n)));
    if (lay.empty()) lay.push_back(0.0f);
    Look stalk;
    stalk.kind = kStalk;
    colour(stalk, 0.20f, 0.31f, 0.085f);
    crown = Crown{};
    const float az0 = rs.uni() * 2 * kPi;
    auto card = [&](Rng& r) {
        Look k;
        k.layer = lay[size_t(r.next() % lay.size())];
        k.phase = r.uni();
        const float t = r.in(0.86f, 1.14f);
        colour(k, t * r.in(0.94f, 1.06f), t, t * r.in(0.90f, 1.10f));
        return k;
    };
    auto stem = [&](V3 from, V3 to, float bow, float r0, float r1, int sides, int segs, const Look& k) {
        std::vector<V3> at;
        for (int i = 0; i <= segs; ++i) {
            const float t = float(i) / float(segs);
            V3 p = from + (to - from) * t;
            // Out low and up late, as a stem reaching for light goes.
            p.y += bow * std::sin(kPi * t) * -0.5f;
            at.push_back(p);
        }
        tube(m, at, r0, r1, sides, k, b);
    };

    switch (K.form) {
    case Form::Shrub: {
        const float R = 0.5f * K.width * H;
        b.flex = 0.10f * K.flex;
        struct Lobe { V3 c; float r; };
        std::vector<Lobe> lobes;
        lobes.push_back({v3(rs.in(-0.12f, 0.12f) * R, H * 0.66f, rs.in(-0.12f, 0.12f) * R), std::min(0.55f * R, 0.34f * H)});
        for (int i = 0; i < K.stems; ++i) {
            const float a = az0 + (float(i) + rs.in(-0.25f, 0.25f)) * 2 * kPi / float(K.stems);
            const float r = std::min(R * rs.in(0.38f, 0.58f), 0.40f * H);
            const float out = std::max(0.0f, R - r) * rs.in(0.80f, 1.12f);
            const float y = std::min(H - r * 0.95f, std::max(r * 0.70f, H * rs.in(0.24f, 0.70f)));
            lobes.push_back({v3(std::cos(a) * out, y, std::sin(a) * out), r});
        }
        crown.mid = 0.52f * H;
        crown.rad = R * 1.05f;
        crown.half = 0.54f * H;
        crown.dense = K.dense;
        // Stems, and at arm's length the shoots off them.
        Look wood;
        wood.layer = float(layer("bark"));
        wood.kind = kWood;
        colour(wood, 0.55f, 0.47f, 0.40f);
        if (level < 2)
            for (size_t i = 0; i < lobes.size(); ++i) {
                const V3 to = lobes[i].c + v3(0, 0.25f * lobes[i].r, 0);
                const V3 from = v3(to.x * 0.12f + rs.in(-0.03f, 0.03f) * R, -0.06f, to.z * 0.12f + rs.in(-0.03f, 0.03f) * R);
                const float r0 = 0.010f + 0.011f * H;
                stem(from, to, 0.25f * lobes[i].r, r0, r0 * 0.35f, fine ? 6 : 3, fine ? 5 : 2, wood);
                if (!fine) continue;
                for (int s = 0; s < 3; ++s) {
                    V3 d = rs.dir();
                    d.y = std::fabs(d.y) * 0.8f;
                    const V3 p = from + (to - from) * rs.in(0.45f, 0.85f);
                    stem(p, lobes[i].c + norm(d) * (0.85f * lobes[i].r), 0.05f, r0 * 0.42f, r0 * 0.15f, 4, 2, wood);
                }
            }
        // Sprigs, spread evenly over the outside of the lobes: each takes the
        // best of a handful of tries, the one furthest from those before it.
        const int want = level == 0 ? K.cards : level == 1 ? K.cards * 42 / 100 : std::max(9, K.cards * 17 / 100);
        const float grow = level == 0 ? 1.0f : level == 1 ? 1.45f : 2.05f;
        std::vector<V3> had;
        for (int n = 0; n < want; ++n) {
            V3 best = v3(0, 0, 0), bd = v3(0, 1, 0);
            float score = -1.0f;
            size_t bl = 0;
            for (int tries = 0; tries < 14; ++tries) {
                const size_t l = size_t(rng.next() % lobes.size());
                const V3 d = rng.dir();
                if (d.y < -0.85f) continue;
                const V3 p = lobes[l].c + d * (lobes[l].r * rng.in(0.62f, 1.0f));
                if (p.y < 0.05f * H) continue;
                bool inside = false;
                for (size_t o = 0; o < lobes.size() && !inside; ++o)
                    inside = o != l && len(p - lobes[o].c) < 0.70f * lobes[o].r;
                if (inside) continue;
                float near2 = 1e9f;
                for (const V3& q : had) near2 = std::min(near2, dot(p - q, p - q));
                if (near2 > score) { score = near2; best = p; bd = d; bl = l; }
            }
            if (score < 0.0f) continue;
            had.push_back(best);
            const Lobe& L = lobes[bl];
            const V3 mid = v3(0, crown.mid, 0);
            const V3 out = norm(best - mid);
            // It grows out of the lobe and towards the light; its face looks out.
            const V3 axis = norm(bd * 0.75f + out * 0.35f + v3(0, 0.55f, 0) + rng.dir() * 0.45f);
            V3 face = norm(bd * 0.8f + v3(0, 0.55f, 0) + rng.dir() * 0.55f);
            face = norm(face - axis * dot(face, axis));
            const V3 sd = cross(axis, face);
            const float s = K.card * grow * rng.in(0.80f, 1.18f);
            const V3 foot = best - axis * (0.45f * s);
            const Look k = card(rng);
            std::vector<V3> at, side;
            const int segs = level == 0 ? 2 : 1;
            V3 p = foot;
            for (int i = 0; i <= segs; ++i) {
                at.push_back(p);
                side.push_back(sd * (0.5f * s));
                const float bend = K.droop * (float(i) + 0.5f) / float(segs);
                p = p + norm(axis - face * bend * 0.6f - v3(0, 0.35f * bend, 0)) * (s / float(segs));
            }
            const float hid = clamp01(len(best - L.c) / L.r);
            const uint32_t v0 = uint32_t(m.v.size());
            strip(m, at, side, 0.0f, k, b, [&](V3 q, V3, float) {
                return norm((q - L.c) * (0.9f / L.r) + (q - mid) * (0.6f / R) + v3(0, 0.25f, 0));
            });
            for (size_t v = v0; v < m.v.size(); ++v) {
                Vertex& q = m.v[v];
                const float ex = q.pos[0] / crown.rad, ey = (q.pos[1] - crown.mid) / crown.half, ez = q.pos[2] / crown.rad;
                const float e = std::sqrt(ex * ex + ey * ey + ez * ez);
                q.mat[2] = (0.30f + 0.70f * step3(0.40f, 1.0f, e)) * (0.45f + 0.55f * step3(0.0f, 0.5f, q.pos[1] / H)) * (0.65f + 0.35f * hid);
            }
        }
        if (!K.flower.empty() && level < 2) {
            const int nf = level == 0 ? K.flowers : K.flowers * 6 / 10;
            for (int n = 0; n < nf; ++n) {
                const size_t l = size_t(rng.next() % lobes.size());
                V3 d = rng.dir();
                d.y = std::fabs(d.y) * 0.9f + 0.1f;
                d = norm(d);
                const V3 p = lobes[l].c + d * (lobes[l].r * 1.05f + 0.12f * K.card);
                bool inside = false;
                for (size_t o = 0; o < lobes.size() && !inside; ++o) inside = o != l && len(p - lobes[o].c) < 0.95f * lobes[o].r;
                if (inside) continue;
                Look k;
                k.layer = float(layer(K.flower));
                k.phase = rng.uni();
                head(m, p, norm(d + v3(0, 0.35f, 0) + rng.dir() * 0.3f), rng.in(0.036f, 0.050f) * (fine ? 1.0f : 1.35f), 0.30f, fine, k, b, rng.uni() * 6.28f);
            }
        }
        break;
    }
    case Form::Fern: {
        const int n = level == 0 ? K.cards : std::max(5, K.cards * 7 / 10);
        const int segs = level == 0 ? 7 : 3;
        b.foot_ao = 0.35f;
        for (int i = 0; i < n; ++i) {
            Look k = card(rs);
            const bool inner = i % 3 == 2;                     // young fronds stand up in the middle
            const float L = H * (inner ? rs.in(0.85f, 1.0f) : rs.in(1.05f, 1.35f));
            const float a = az0 + (float(i) + rs.in(-0.3f, 0.3f)) * 2.399963f;
            if (inner) colour(k, k.col[0] * 1.35f, k.col[1] * 1.22f, k.col[2] * 1.1f);
            leaf(m, v3(0.02f * std::cos(a), -0.02f, 0.02f * std::sin(a)), a, inner ? rs.in(0.12f, 0.30f) : rs.in(0.40f, 0.70f),
                 inner ? rs.in(0.5f, 0.9f) : rs.in(0.95f, 1.40f), L, 0.5f * L * K.width, segs, level == 0 ? 0.22f : 0.0f, k, b, rs.in(-0.25f, 0.25f));
        }
        break;
    }
    case Form::Rosette: {                                      // a dandelion: leaves flat on the ground, heads over them
        b.foot_ao = 0.55f;
        const int n = fine ? K.cards : K.cards / 2;
        for (int i = 0; i < n; ++i) {
            Look k = card(rs);
            const int third = int(rs.next() % 3);
            k.u0 = float(third) / 3.0f; k.u1 = float(third + 1) / 3.0f;
            const float a = az0 + float(i) * 2.399963f, L = K.card * rs.in(0.75f, 1.15f);
            leaf(m, v3(0, 0, 0), a, rs.in(0.55f, 1.0f), rs.in(0.5f, 0.8f), L, L * 0.17f, fine ? 4 : 2, fine ? 0.35f : 0.0f, k, b, rs.in(-0.2f, 0.2f));
        }
        for (int i = 0; i < K.flowers; ++i) {
            const float a = az0 + float(i) * 2.1f, L = H * rs.in(0.80f, 1.12f);
            const std::vector<V3> at = arch(v3(0, 0, 0), a, rs.in(0.0f, 0.25f), rs.in(-0.1f, 0.2f), L, fine ? 3 : 1);
            Look s = stalk;
            colour(s, 0.30f, 0.33f, 0.12f);
            tube(m, at, 0.0038f, 0.0032f, 3, s, b);
            Look k; k.layer = float(layer(K.flower)); k.phase = rs.uni();
            head(m, at.back(), v3(rs.in(-0.35f, 0.35f), 1, rs.in(-0.35f, 0.35f)), rs.in(0.026f, 0.034f), -0.22f, fine, k, b, a);
        }
        break;
    }
    case Form::Leafy: {                                        // dock: big folded leaves from one foot
        b.foot_ao = 0.40f;
        const int n = fine ? K.cards : std::max(4, K.cards * 2 / 3);
        for (int i = 0; i < n; ++i) {
            const Look k = card(rs);
            const float a = az0 + float(i) * 2.399963f, f = float(i) / float(std::max(n - 1, 1));
            const float L = H * rs.in(0.95f, 1.25f) * (1.15f - 0.25f * f);
            leaf(m, v3(0, -0.02f, 0), a, 0.95f - 0.70f * f + rs.in(-0.1f, 0.1f), rs.in(0.45f, 0.85f), L, L * 0.5f * K.width, fine ? 5 : 2,
                 fine ? 0.24f : 0.0f, k, b, rs.in(-0.25f, 0.25f));
        }
        break;
    }
    case Form::Cranesbill: {
        const int n = fine ? K.cards : K.cards * 6 / 10;
        const float spread = 0.5f * K.width * H;
        for (int i = 0; i < n; ++i) {
            Look k = card(rs);
            const float a = az0 + float(i) * 2.399963f, f = std::sqrt((float(i) + 0.5f) / float(n));
            const V3 top = v3(std::cos(a) * f * spread, H * rs.in(0.45f, 0.75f) * (1.0f - 0.35f * f), std::sin(a) * f * spread);
            if (fine) stem(v3(0, 0, 0), top, 0.05f, 0.0030f, 0.0022f, 3, 3, stalk);
            const float s = K.card * rs.in(0.38f, 0.60f) * (fine ? 1.0f : 1.25f);
            const V3 up = norm(v3(std::cos(a) * 0.45f * f, 1, std::sin(a) * 0.45f * f) + rs.dir() * 0.22f);
            const V3 x = norm(cross(up, v3(std::sin(a), 0, -std::cos(a)))), z = cross(up, x);
            // A shallow bowl of four triangles about the stalk.
            const uint32_t c = put(m, top, up, 0.5f, 0.5f, k, b.give(top.y), b.sky(top.y));
            uint32_t q[4];
            for (int e = 0; e < 4; ++e) {
                const float u = (e == 1 || e == 2) ? 1.0f : -1.0f, w = e >= 2 ? 1.0f : -1.0f;
                const V3 p = top + (x * u + z * w) * s + up * (0.22f * s);
                q[e] = put(m, p, norm(up - (x * u + z * w) * 0.22f), 0.5f + 0.5f * u, 0.5f - 0.5f * w, k, b.give(p.y), b.sky(p.y));
            }
            for (int e = 0; e < 4; ++e) {
                const uint32_t t[3] = {c, q[e], q[(e + 1) & 3]};
                m.i.insert(m.i.end(), t, t + 3);
            }
        }
        for (int i = 0; i < K.flowers; ++i) {
            const float a = az0 + 1.0f + float(i) * 2.399963f, f = std::sqrt((float(i) + 0.5f) / float(K.flowers)) * 0.8f;
            const V3 top = v3(std::cos(a) * f * spread, H * rs.in(0.80f, 1.0f), std::sin(a) * f * spread);
            stem(v3(top.x * 0.2f, 0.2f * H, top.z * 0.2f), top, 0.03f, 0.0024f, 0.0018f, 3, fine ? 3 : 1, stalk);
            Look k; k.layer = float(layer(K.flower)); k.phase = rs.uni();
            head(m, top, v3(std::cos(a) * 0.5f, 1, std::sin(a) * 0.5f) + rs.dir() * 0.4f, rs.in(0.024f, 0.031f) * (fine ? 1.0f : 1.3f), 0.35f, fine, k, b, a);
        }
        break;
    }
    case Form::Daisy:
    case Form::Poppy: {
        const bool poppy = K.form == Form::Poppy;
        const int n = fine ? K.cards : K.cards / 2;
        for (int i = 0; i < n; ++i) {
            Look k = card(rs);
            const int third = int(rs.next() % 3);
            k.u0 = float(third) / 3.0f; k.u1 = float(third + 1) / 3.0f;
            colour(k, k.col[0] * 0.55f, k.col[1] * 0.62f, k.col[2] * (poppy ? 1.1f : 0.7f));
            const float a = az0 + float(i) * 2.399963f, L = K.card * rs.in(0.6f, 1.1f);
            leaf(m, v3(rs.in(-0.03f, 0.03f), 0, rs.in(-0.03f, 0.03f)), a, rs.in(0.25f, 0.9f), rs.in(0.3f, 0.8f), L, L * 0.13f, fine ? 3 : 1, 0.0f, k, b, rs.in(-0.6f, 0.6f));
        }
        for (int i = 0; i < K.flowers; ++i) {
            const float a = az0 + float(i) * 2.399963f, L = H * rs.in(0.68f, 1.12f);
            const V3 from = v3(std::cos(a) * 0.05f, 0, std::sin(a) * 0.05f);
            const std::vector<V3> at = arch(from, a, rs.in(0.03f, 0.22f), rs.in(0.0f, 0.35f), L, fine ? 4 : 2);
            Look s = stalk;
            colour(s, 0.19f, 0.29f, 0.09f);
            tube(m, at, 0.0036f, 0.0024f, 3, s, b);
            Look k; k.layer = float(layer(K.flower)); k.phase = rs.uni();
            const float t = rs.in(0.90f, 1.10f);
            colour(k, t, t, t);
            const V3 n2 = poppy ? v3(std::cos(a) * 0.45f, 1, std::sin(a) * 0.45f) + rs.dir() * 0.35f
                                : v3(std::cos(a) * 0.55f, 1, std::sin(a) * 0.55f) + rs.dir() * 0.30f;
            head(m, at.back(), n2, poppy ? rs.in(0.042f, 0.056f) : rs.in(0.032f, 0.042f), poppy ? 0.62f : 0.10f, fine, k, b, a);
        }
        break;
    }
    case Form::Spire: {                                        // a foxglove
        b.foot_ao = 0.45f;
        const float L0 = K.card;
        const int n = fine ? K.cards : K.cards / 2;
        for (int i = 0; i < n; ++i) {
            Look k = card(rs);
            colour(k, k.col[0] * 0.72f, k.col[1] * 0.78f, k.col[2] * 0.9f);
            const float a = az0 + float(i) * 2.399963f, L = L0 * rs.in(0.8f, 1.15f);
            leaf(m, v3(0, 0, 0), a, rs.in(0.75f, 1.15f), rs.in(0.4f, 0.75f), L, L * 0.30f, fine ? 4 : 2, fine ? 0.25f : 0.0f, k, b, rs.in(-0.2f, 0.2f));
        }
        for (int i = 0; i < K.flowers; ++i) {
            const float a = az0 + float(i) * 2.2f, h = H * (i == 0 ? 1.0f : rs.in(0.62f, 0.85f));
            const V3 foot = v3(std::cos(a) * 0.05f * float(i), 0, std::sin(a) * 0.05f * float(i));
            const std::vector<V3> at = arch(foot, a, rs.in(0.0f, 0.08f), rs.in(0.0f, 0.14f), h, 4);
            tube(m, {at[0], at[1], at[2]}, 0.007f, 0.005f, fine ? 5 : 3, stalk, b);
            Look k; k.layer = float(layer(K.flower)); k.kind = kPetal;
            const int faces = fine ? 3 : 2;
            for (int f = 0; f < faces; ++f) {
                const float r = a + kPi * float(f) / float(faces);
                const V3 sd = v3(std::cos(r), 0, std::sin(r)) * (0.29f * h * 0.62f);
                std::vector<V3> line = {at[1] + (at[2] - at[1]) * 0.55f, at[3], at[4]};
                k.phase = rs.uni();
                strip(m, line, {sd, sd, sd}, 0.0f, k, b, [&](V3 p, V3, float s) {
                    const V3 c = v3(foot.x, p.y, foot.z);
                    (void)c;
                    return norm(sd * (s * 2.2f / std::max(len(sd), 1e-3f)) + v3(0, 0.5f, 0));
                });
            }
        }
        break;
    }
    case Form::SeedGrass: {
        b.foot_ao = 0.35f;
        const int n = fine ? K.cards : K.cards / 2;
        for (int i = 0; i < n; ++i) {
            Look k = card(rs);
            const int q = int(rs.next() & 3);
            k.u0 = 0.25f * float(q); k.u1 = 0.25f * float(q + 1);
            const float a = rs.uni() * 2 * kPi, L = H * rs.in(0.72f, 1.15f), d = 0.07f * std::sqrt(rs.uni());
            leaf(m, v3(std::cos(a) * d, -0.02f, std::sin(a) * d), a, rs.in(0.02f, 0.20f), rs.in(0.10f, 0.55f), L, L * (fine ? 0.125f : 0.16f), fine ? 4 : 2,
                 0.0f, k, b, rs.in(-1.5f, 1.5f), 0.8f);
        }
        if (fine) {                                            // its own blades, low
            Look k;
            k.layer = float(layer("blade"));
            for (int i = 0; i < 16; ++i) {
                k.phase = rs.uni();
                const float t = rs.in(0.8f, 1.2f);
                colour(k, 1.25f * t, 1.05f * t, 0.8f * t);
                const float a = rs.uni() * 2 * kPi, L = H * rs.in(0.35f, 0.65f), d = 0.06f * std::sqrt(rs.uni());
                leaf(m, v3(std::cos(a) * d, -0.02f, std::sin(a) * d), a, rs.in(0.05f, 0.35f), rs.in(0.5f, 1.2f), L, 0.0045f, 3, 0.0f, k, b, rs.in(-0.5f, 0.5f));
            }
        }
        break;
    }
    case Form::Heather: {                                      // a mound of upright sprigs
        const int n = level == 0 ? K.cards : K.cards * 45 / 100;
        const float R = 0.5f * K.width * H;
        b.flex = 0.12f * K.flex;
        for (int i = 0; i < n; ++i) {
            const Look k = card(rng);
            const float f = std::sqrt((float(i) + 0.5f) / float(n)), a = az0 + float(i) * 2.399963f;
            const float L = H * rng.in(0.75f, 1.05f) * (1.0f - 0.30f * f * f) * (fine ? 1.0f : 1.15f);
            const V3 p = v3(std::cos(a) * f * R, -0.03f, std::sin(a) * f * R);
            leaf(m, p, a, 0.10f + 0.50f * f, 0.15f, L, L * (fine ? 0.38f : 0.52f), fine ? 2 : 1, 0.0f, k, b, rng.in(-1.4f, 1.4f), 1.2f);
        }
        crown.mid = 0.35f * H; crown.rad = R * 1.2f; crown.half = 0.7f * H; crown.dense = K.dense;
        break;
    }
    // THE WEEDS: no card, a plain colour the shader draws the ribs and the
    // worn tips on (uv.x across, uv.y 0 at the tip).
    case Form::SeaGrass: {                                     // ribbons from one foot, leaning every way
        b.foot_ao = 0.30f;
        b.flex = 0.75f * K.flex;
        const int n = fine ? K.cards : std::max(7, K.cards * 40 / 100);
        for (int i = 0; i < n; ++i) {
            Look k;
            k.kind = kWeed;
            k.phase = rs.uni();
            const float t = rs.in(0.72f, 1.25f), old = rs.uni() < 0.18f ? rs.in(0.3f, 0.8f) : 0.0f;   // some browned
            colour(k, t * (1.0f + 1.1f * old), t * (1.0f - 0.10f * old), t * (1.0f - 0.35f * old));
            const float a = rs.uni() * 2 * kPi, d = 0.5f * K.width * std::sqrt(rs.uni()), L = H * rs.in(0.55f, 1.15f);
            leaf(m, v3(std::cos(a) * d, -0.03f, std::sin(a) * d), a + rs.in(-0.9f, 0.9f), rs.in(0.0f, 0.22f), rs.in(0.10f, 0.95f), L,
                 (fine ? 0.0062f : 0.0135f) * rs.in(0.8f, 1.2f), fine ? 7 : 3, 0.0f, k, b, rs.in(-0.8f, 0.8f), 0.9f);
        }
        break;
    }
    case Form::Wrack: {                                        // a brown bush of forking straps
        b.foot_ao = 0.35f;
        b.flex = 0.55f * K.flex;
        const int n = fine ? K.cards : std::max(5, K.cards * 55 / 100);
        for (int i = 0; i < n; ++i) {
            Look k;
            k.kind = kWeed;
            k.phase = rs.uni();
            const float t = rs.in(0.75f, 1.25f);
            colour(k, t * rs.in(0.9f, 1.15f), t, t * rs.in(0.8f, 1.1f));
            const float a = az0 + float(i) * 2.399963f, L = H * rs.in(0.65f, 1.10f), half = (fine ? 0.016f : 0.026f) * rs.in(0.8f, 1.2f);
            const float a0 = rs.in(0.10f, 0.55f), a1 = rs.in(0.2f, 0.7f);
            const std::vector<V3> at = arch(v3(0, -0.02f, 0), a, a0, a1, 0.5f * L, 3);
            leaf(m, v3(0, -0.02f, 0), a, a0, a1, 0.5f * L, half, fine ? 3 : 1, 0.0f, k, b, rs.in(-0.6f, 0.6f), 0.8f);
            const int forks = fine ? 3 : 2;
            for (int f = 0; f < forks; ++f) {
                const float fa = a + (float(f) - 0.5f * float(forks - 1)) * 0.75f + rs.in(-0.15f, 0.15f);
                k.phase = rs.uni();
                leaf(m, at.back(), fa, a0 + 0.6f * a1 + rs.in(-0.25f, 0.15f), rs.in(-0.3f, 0.4f), L * rs.in(0.38f, 0.60f), half * 0.85f, fine ? 3 : 2, 0.0f,
                     k, b, rs.in(-0.6f, 0.6f), 0.8f);
            }
        }
        break;
    }
    case Form::Kelp: {                                         // stipes to near the light, a strap at every joint
        b.foot_ao = 0.55f;
        b.flex = 0.30f * K.flex;
        const int stipes = std::max(1, K.stems);
        for (int i = 0; i < stipes; ++i) {
            const float a = az0 + (float(i) + rs.in(-0.3f, 0.3f)) * 2 * kPi / float(stipes), h = H * (i == 0 ? 1.0f : rs.in(0.55f, 0.95f));
            const V3 foot = v3(std::cos(a) * 0.10f, -0.05f, std::sin(a) * 0.10f);
            const int segs = fine ? 12 : 6;
            std::vector<V3> at;
            const float wob = rs.in(0.10f, 0.22f), ph = rs.uni() * 6.28f, out = rs.in(0.2f, 0.7f) * K.width;
            for (int s = 0; s <= segs; ++s) {
                const float t = float(s) / float(segs);
                at.push_back(foot + v3(std::cos(a) * out * t + wob * std::sin(4.0f * t + ph) * t, h * t, std::sin(a) * out * t + wob * std::cos(3.3f * t + ph) * t));
            }
            Look st;
            st.kind = kStipe;
            st.phase = rs.uni();
            colour(st, 0.72f, 0.66f, 0.55f);
            tube(m, at, 0.014f, 0.006f, fine ? 5 : 3, st, b);
            const int straps = std::max(4, K.cards * (fine ? 100 : 55) / (100 * stipes));
            for (int s = 0; s < straps; ++s) {
                // Bare low down, where there is no light to spend a leaf on.
                const float t = 0.16f + 0.84f * std::pow((float(s) + rs.in(0.0f, 0.8f)) / float(straps), 0.85f), q = std::min(t, 0.999f) * float(segs);
                const V3 p = at[size_t(q)] + (at[size_t(q) + 1] - at[size_t(q)]) * (q - std::floor(q));
                Look k;
                k.kind = kWeed;
                k.phase = rs.uni();
                const float c = rs.in(0.78f, 1.22f);
                colour(k, c * rs.in(0.92f, 1.12f), c, c * rs.in(0.85f, 1.1f));
                const float L = K.card * rs.in(0.70f, 1.20f) * (1.0f - 0.35f * t);
                leaf(m, p, a + float(s) * 2.399963f, rs.in(0.35f, 0.95f), rs.in(-0.55f, 0.55f), L, L * (fine ? 0.050f : 0.075f), fine ? 5 : 2, fine ? 0.25f : 0.0f, k, b,
                     rs.in(-0.9f, 0.9f), 0.7f);
            }
        }
        break;
    }
    case Form::Reed: {
        b.foot_ao = 0.4f;
        const int n = fine ? K.cards : K.cards * 6 / 10;
        for (int i = 0; i < n; ++i) {
            const Look k = card(rs);
            const float a = rs.uni() * 2 * kPi, d = 0.16f * std::sqrt(rs.uni()), L = H * rs.in(0.75f, 1.2f);
            leaf(m, v3(std::cos(a) * d, -0.15f, std::sin(a) * d), a, rs.in(0.0f, 0.12f), rs.in(0.10f, 0.75f), L, fine ? 0.011f : 0.017f, fine ? 6 : 3,
                 fine ? 0.5f : 0.0f, k, b, rs.in(-0.6f, 0.6f), 0.3f);
        }
        for (int i = 0; i < K.flowers; ++i) {                  // a cattail's brown club
            const float a = rs.uni() * 2 * kPi, d = 0.12f * std::sqrt(rs.uni()), L = H * rs.in(0.90f, 1.12f);
            const std::vector<V3> at = arch(v3(std::cos(a) * d, -0.15f, std::sin(a) * d), a, rs.in(0.0f, 0.06f), rs.in(0.0f, 0.12f), L, 5);
            tube(m, at, 0.005f, 0.003f, fine ? 5 : 3, stalk, b);
            Look club;
            club.kind = kStalk;
            colour(club, 0.105f, 0.045f, 0.020f);
            const V3 u = norm(at[5] - at[4]);
            const V3 c = at[4] + (at[5] - at[4]) * 0.15f;
            tube(m, {c, c + u * 0.012f, c + u * 0.075f, c + u * 0.138f, c + u * 0.150f}, 0.013f, 0.013f, fine ? 7 : 4, club, b);
        }
        break;
    }
    }
    // The least a kind's model says about its own size, for the swing and the cull.
    if (crown.rad <= 0.0f) {
        float r = 0.05f;
        for (const Vertex& v : m.v) r = std::max(r, std::sqrt(v.pos[0] * v.pos[0] + v.pos[2] * v.pos[2]));
        crown.mid = 0.5f * H;
        crown.half = 0.5f * H;
        crown.rad = r;
        crown.dense = 0.0f;
    }
}

}  // namespace engine

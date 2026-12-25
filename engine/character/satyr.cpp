#include "engine/character/satyr.h"

#include "engine/character/proc_body.h"
#include "engine/hair/groom.h"

#include <map>
#include <utility>

namespace engine {

namespace {

using namespace proc;

// character.hlsl's classes.
const uint32_t kCoat = 0, kHorn = 2, kHoof = 3, kWood = 6, kLeather = 9, kHairStandIn = 13, kEar = 14;

// Where the man ends: just over his waistband, which goes with the rest.
const float kWaist = 1.072f;

float len(V3 a) { return std::sqrt(dot(a, a)); }
V3 mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
V3 vec(const float p[3]) { return v3(p[0], p[1], p[2]); }

float smin(float a, float b, float k) {
    const float h = (std::max)(k - std::fabs(a - b), 0.0f) / k;
    return (std::min)(a, b) - h * h * k * 0.25f;
}

// A cone with round ends, near enough: the radius runs along the axis.
float cone(V3 p, V3 a, V3 b, float ra, float rb) {
    const V3 ab = b - a;
    const float t = clamp01(dot(p - a, ab) / (std::max)(dot(ab, ab), 1e-9f));
    return len(p - (a + ab * t)) - lerpf(ra, rb, t);
}
float ellipsoid(V3 p, V3 c, V3 r) {
    const V3 q = p - c;
    const float k0 = len(v3(q.x / r.x, q.y / r.y, q.z / r.z));
    const float k1 = len(v3(q.x / (r.x * r.x), q.y / (r.y * r.y), q.z / (r.z * r.z)));
    return k1 > 1e-6f ? k0 * (k0 - 1.0f) / k1 : -(std::min)(r.x, (std::min)(r.y, r.z));
}

struct Leg { V3 hip, knee, hock, fet, hoof; };

float haunches(V3 p, const Leg& L) {
    p.x = std::fabs(p.x);
    // The hips, and a collar that closes in on the waist just over the cut.
    float d = ellipsoid(p, v3(0, 0.985f, -0.024f), v3(0.176f, 0.140f, 0.128f));
    d = smin(d, ellipsoid(p, v3(0, 1.030f, -0.016f), v3(0.165f, 0.084f, 0.126f)), 0.05f);
    d = smin(d, cone(p, v3(0.082f, 0.945f, -0.078f), v3(0.092f, 0.89f, -0.058f), 0.092f, 0.082f), 0.05f);
    d = smin(d, cone(p, v3(0, 0.955f, 0.030f), v3(0, 0.885f, 0.022f), 0.075f, 0.050f), 0.06f);
    // Thigh: the bone's line, the quads in front and the hamstrings behind.
    const V3 top = v3(0.108f, 0.915f, -0.015f), midq = v3(0.130f, 0.775f, 0.052f);
    float leg = cone(p, top, midq, 0.104f, 0.082f);
    leg = smin(leg, cone(p, midq, L.knee + v3(0, 0.02f, -0.012f), 0.080f, 0.056f), 0.04f);
    leg = smin(leg, cone(p, v3(0.116f, 0.86f, -0.064f), v3(0.126f, 0.655f, 0.006f), 0.070f, 0.046f), 0.05f);
    leg = smin(leg, cone(p, L.knee + v3(0, 0.012f, 0.006f), L.knee + v3(0, -0.025f, -0.004f), 0.050f, 0.046f), 0.03f);
    // Shank: a calf high on it, then little but tendon to the hock.
    const V3 calf = mix(L.knee, L.hock, 0.36f) + v3(0, 0, -0.012f);
    leg = smin(leg, cone(p, L.knee + v3(0, -0.02f, -0.012f), calf, 0.048f, 0.050f), 0.03f);
    leg = smin(leg, cone(p, calf, L.hock + v3(0, 0.02f, 0.006f), 0.049f, 0.030f), 0.03f);
    leg = smin(leg, cone(p, L.hock + v3(0, 0.03f, -0.006f), L.hock + v3(0, -0.02f, -0.004f), 0.026f, 0.029f), 0.02f);
    // Cannon, fetlock, pastern.
    leg = smin(leg, cone(p, L.hock, mix(L.hock, L.fet, 0.5f), 0.031f, 0.0245f), 0.02f);
    leg = smin(leg, cone(p, mix(L.hock, L.fet, 0.5f), L.fet, 0.0245f, 0.031f), 0.02f);
    leg = smin(leg, cone(p, L.fet, mix(L.fet, L.hoof, 0.58f) + v3(0, 0, 0.004f), 0.031f, 0.034f), 0.02f);
    d = smin(d, leg, 0.045f);
    // A short tail, carried up.
    d = smin(d, cone(p, v3(0, 1.00f, -0.135f), v3(0, 1.045f, -0.205f), 0.026f, 0.018f), 0.03f);
    return smin(d, cone(p, v3(0, 1.045f, -0.205f), v3(0, 1.085f, -0.225f), 0.018f, 0.010f), 0.01f);
}

struct Skin { std::map<int, float> w; };

void set_skin(CharacterVertex& v, const Skin& s) {
    std::vector<std::pair<float, int> > o;
    for (const auto& k : s.w) if (k.second > 0.002f) o.push_back({k.second, k.first});
    std::sort(o.rbegin(), o.rend());
    if (o.size() > 4) o.resize(4);
    float sum = 0.0f;
    for (const auto& k : o) sum += k.first;
    int left = 255;
    for (int k = 0; k < 4; ++k) { v.joints[k] = 0; v.weights[k] = 0; }
    for (size_t k = 0; k < o.size(); ++k) {
        const int q = k + 1 == o.size() ? left : (std::min)(left, int(o[k].first / sum * 255.0f + 0.5f));
        v.joints[k] = uint8_t(o[k].second);
        v.weights[k] = uint8_t(q);
        left -= q;
    }
}

struct Maker {
    const SatyrBody& b;
    const CharacterModel& man;
    CharacterModel& m;
    Leg leg;
    std::vector<uint32_t> body;   // the man's skin, by vertex: what cords and straps lie on

    const CharacterVertex& nearest(V3 p) const {
        float best = 1e9f;
        uint32_t at = 0;
        for (uint32_t i : body) {
            const V3 d = vec(man.vertices[i].pos) - p;
            const float l = dot(d, d);
            if (l < best) { best = l; at = i; }
        }
        return man.vertices[at];
    }
    static void add_man(Skin& s, const CharacterVertex& v, float w) {
        for (int k = 0; k < 4; ++k) if (v.weights[k]) s.w[v.joints[k]] += w * float(v.weights[k]) / 255.0f;
    }
    // Out of the skin by `off`, by the plane of the nearest bit of it.
    V3 on_skin(V3 p, float off) const {
        for (int k = 0; k < 3; ++k) {
            const CharacterVertex& v = nearest(p);
            const V3 n = norm(vec(v.nrm));
            p = p + n * (off - dot(p - vec(v.pos), n));
        }
        return p;
    }

    void torso() {
        std::vector<int> to(man.vertices.size(), -1);
        std::vector<uint8_t> hair;
        hair::sculpted_hair(man, hair);
        for (size_t t = 0; t < man.indices.size() / 3; ++t) {
            const uint32_t* ix = &man.indices[t * 3];
            float low = 1e9f;
            for (int k = 0; k < 3; ++k) low = (std::min)(low, man.vertices[ix[k]].pos[1]);
            const bool hand = std::fabs(man.vertices[ix[0]].pos[0]) > 0.3f;
            if (hair[t] || (low < kWaist && !hand)) continue;
            for (int k = 0; k < 3; ++k) {
                if (to[ix[k]] < 0) {
                    to[ix[k]] = int(m.vertices.size());
                    m.vertices.push_back(man.vertices[ix[k]]);
                }
                m.indices.push_back(uint32_t(to[ix[k]]));
            }
        }
    }

    void look_of(V3 p, CharacterVertex& v) const {
        // Dark down the front of the thigh and the shin, redder below the
        // knee, dark again over the hoof; in patches, as a goat's coat is.
        const float n = vnoise(v3(p.x * 14.0f + 3.0f, p.y * 9.0f, p.z * 14.0f));
        const float ax = std::fabs(p.x);
        float c[3], d[3];
        mix3(b.coat, b.shank, smooth(0.70f, 0.50f, p.y), c);
        float dark = smooth(0.00f, 0.09f, p.z) * smooth(0.98f, 0.88f, p.y) * smooth(0.52f, 0.66f, p.y) * smooth(0.18f, 0.12f, ax) * 0.8f;
        dark = (std::max)(dark, 0.75f * smooth(0.34f, 0.12f, p.y));
        dark = (std::max)(dark, 0.6f * smooth(0.06f, 0.0f, ax) * smooth(0.02f, 0.07f, p.z));
        dark = clamp01(dark * (0.45f + 1.1f * n));
        mix3(c, b.dark, dark, d);
        const float tone = 0.86f + 0.28f * vnoise(v3(p.x * 31.0f, p.y * 17.0f + 9.0f, p.z * 31.0f));
        for (float& x : d) x = clamp01(x * tone);
        v.material = pack(kCoat, d);
        v.uv[0] = 0.55f;     // what the strands leave showing, and all there is far off
        v.uv[1] = -1.0f;
    }

    Skin leg_skin(V3 p) const {
        const float side = p.x >= 0.0f ? 1.0f : -1.0f;
        const char* sd = side > 0.0f ? "_l" : "_r";
        auto J = [&](const char* n) { return man.find((std::string(n) + sd).c_str()); };
        V3 q = p;
        q.x *= side;
        // Past a joint, by the plane that halves its bend.
        auto past = [&](V3 at, V3 in, V3 out, float soft) {
            return smooth(-soft, soft, dot(q - at, norm(norm(in) + norm(out))));
        };
        const float hip = smooth(-0.075f, 0.075f, dot(q - v3(0.095f, 0.915f, 0), norm(v3(0.5f, -1, 0))));
        const float knee = past(leg.knee, leg.knee - leg.hip, leg.hock - leg.knee, 0.05f);
        const float hock = past(leg.hock, leg.hock - leg.knee, leg.fet - leg.hock, 0.035f) * knee;
        const float fet = past(leg.fet, leg.fet - leg.hock, leg.hoof - leg.fet, 0.025f) * hock;
        Skin s;
        s.w[man.find("pelvis")] += 1.0f - hip;
        s.w[J("thigh")] += hip * (1.0f - knee);
        s.w[J("calf")] += hip * (knee - hock);
        s.w[J("foot")] += hip * (hock - fet);
        s.w[J("ball")] += hip * fet;
        // The collar goes with the skin it closes on.
        const float up = smooth(0.985f, 1.05f, p.y) * smooth(-0.17f, -0.13f, p.z);
        if (up > 0.0f) {
            for (auto& k : s.w) k.second *= 1.0f - up;
            add_man(s, nearest(p), up);
        }
        return s;
    }

    // SURFACE NETS over the haunches' distance field.
    void hide() {
        const float h = 0.0085f;
        const V3 lo = v3(-0.255f, 0.035f, -0.27f), hi = v3(0.255f, 1.14f, 0.19f);
        const int nx = int((hi.x - lo.x) / h) + 1, ny = int((hi.y - lo.y) / h) + 1, nz = int((hi.z - lo.z) / h) + 1;
        std::vector<float> d(size_t(nx) * ny * nz);
        auto id = [&](int x, int y, int z) { return (size_t(z) * ny + y) * nx + x; };
        auto at = [&](float x, float y, float z) { return v3(lo.x + x * h, lo.y + y * h, lo.z + z * h); };
        for (int z = 0; z < nz; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x) d[id(x, y, z)] = haunches(at(float(x), float(y), float(z)), leg);
        std::vector<int> cell(d.size(), -1);
        for (int z = 0; z + 1 < nz; ++z)
            for (int y = 0; y + 1 < ny; ++y)
                for (int x = 0; x + 1 < nx; ++x) {
                    float c[8];
                    int in = 0;
                    for (int k = 0; k < 8; ++k) {
                        c[k] = d[id(x + (k & 1), y + ((k >> 1) & 1), z + (k >> 2))];
                        in += c[k] < 0.0f;
                    }
                    if (in == 0 || in == 8) continue;
                    V3 s = v3(0, 0, 0);
                    int n = 0;
                    for (int a = 0; a < 8; ++a)
                        for (int e = 1; e < 8; e <<= 1) {
                            const int o = a | e;
                            if (o == a || (c[a] < 0.0f) == (c[o] < 0.0f)) continue;
                            const float t = c[a] / (c[a] - c[o]);
                            const V3 pa = v3(float(a & 1), float((a >> 1) & 1), float(a >> 2));
                            const V3 po = v3(float(o & 1), float((o >> 1) & 1), float(o >> 2));
                            s = s + mix(pa, po, t);
                            ++n;
                        }
                    s = s * (1.0f / float(n));
                    V3 p = at(float(x) + s.x, float(y) + s.y, float(z) + s.z);
                    const float e = 0.004f;
                    auto D = [&](V3 q) { return haunches(q, leg); };
                    const V3 g = norm(v3(D(p + v3(e, 0, 0)) - D(p - v3(e, 0, 0)), D(p + v3(0, e, 0)) - D(p - v3(0, e, 0)),
                                         D(p + v3(0, 0, e)) - D(p - v3(0, 0, e))));
                    p = p - g * D(p);
                    CharacterVertex v = {};
                    v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
                    v.nrm[0] = g.x; v.nrm[1] = g.y; v.nrm[2] = g.z;
                    look_of(p, v);
                    set_skin(v, leg_skin(p));
                    cell[id(x, y, z)] = int(m.vertices.size());
                    m.vertices.push_back(v);
                }
        auto quad = [&](int a, int b2, int c, int e) {
            if (a < 0 || b2 < 0 || c < 0 || e < 0) return;
            const uint32_t q[4] = {uint32_t(a), uint32_t(b2), uint32_t(c), uint32_t(e)};
            const V3 p0 = vec(m.vertices[q[0]].pos), p1 = vec(m.vertices[q[1]].pos), p2 = vec(m.vertices[q[2]].pos);
            const bool ok = dot(cross(p1 - p0, p2 - p0), vec(m.vertices[q[0]].nrm)) > 0.0f;
            const int o[2][6] = {{0, 2, 1, 0, 3, 2}, {0, 1, 2, 0, 2, 3}};
            for (int k = 0; k < 6; ++k) m.indices.push_back(q[o[ok ? 1 : 0][k]]);
        };
        for (int z = 1; z + 1 < nz; ++z)
            for (int y = 1; y + 1 < ny; ++y)
                for (int x = 1; x + 1 < nx; ++x) {
                    const bool s = d[id(x, y, z)] < 0.0f;
                    if (s != (d[id(x + 1, y, z)] < 0.0f))
                        quad(cell[id(x, y - 1, z - 1)], cell[id(x, y, z - 1)], cell[id(x, y, z)], cell[id(x, y - 1, z)]);
                    if (s != (d[id(x, y + 1, z)] < 0.0f))
                        quad(cell[id(x - 1, y, z - 1)], cell[id(x, y, z - 1)], cell[id(x, y, z)], cell[id(x - 1, y, z)]);
                    if (s != (d[id(x, y, z + 1)] < 0.0f))
                        quad(cell[id(x - 1, y - 1, z)], cell[id(x, y - 1, z)], cell[id(x, y, z)], cell[id(x - 1, y, z)]);
                }
    }

    typedef Builder::Ring Ring;
    typedef Builder::Look Look;

    static Look plain(uint32_t cls, const float c[3], float u = 0.0f) {
        Look l;
        l.cls = cls;
        std::memcpy(l.rgb, c, sizeof l.rgb);
        l.u = u;
        return l;
    }

    // Everything since `from` moves with one thing's skinning.
    void bind_from(size_t from, const CharacterVertex& like) {
        for (size_t i = from; i < m.vertices.size(); ++i) {
            std::memcpy(m.vertices[i].joints, like.joints, 4);
            std::memcpy(m.vertices[i].weights, like.weights, 4);
        }
    }

    // CLOVEN: two claws a foot, a D in plan, longer at the toe, a slit between.
    void hooves(Builder& B) {
        for (int s = 0; s < 2; ++s) {
            const float side = s == 0 ? 1.0f : -1.0f;
            const int ball = man.find(s == 0 ? "ball_l" : "ball_r");
            for (int claw = -1; claw <= 1; claw += 2) {
                std::vector<Ring> r;
                const float y[6] = {0.066f, 0.052f, 0.036f, 0.018f, 0.004f, 0.0f};
                const float w[6] = {0.0165f, 0.0195f, 0.0205f, 0.0215f, 0.0220f, 0.0205f};
                const float l[6] = {0.026f, 0.034f, 0.040f, 0.046f, 0.050f, 0.048f};
                for (int k = 0; k < 6; ++k) {
                    Ring g;
                    const float f = 1.0f - y[k] / 0.066f;
                    g.c = v3(side * leg.hoof.x + float(claw) * (w[k] + 0.0022f), y[k], leg.hoof.z + 0.002f + 0.016f * f);
                    g.u = v3(1, 0, 0);
                    g.v = v3(0, 0, 1);    // u x v is down: the way it runs
                    g.ru = w[k];
                    g.rv = l[k];
                    g.j0 = g.j1 = ball;
                    r.push_back(g);
                }
                B.tube(r, 16, [&](int, float ca, float sa, V3) {
                    Look k = plain(kHoof, b.hoof);
                    // Flat on the side of the slit, drawn to a point at the toe.
                    const float in = clamp01(-ca * float(claw));
                    k.push = 1.0f - 0.10f * in - 0.05f * clamp01(-sa);
                    return k;
                }, true, true);
            }
            for (int claw = -1; claw <= 1; claw += 2) {      // the dewclaws, behind
                std::vector<Ring> r;
                for (int k = 0; k < 3; ++k) {
                    Ring g;
                    g.c = v3(side * leg.fet.x + float(claw) * 0.017f, leg.fet.y - 0.006f - 0.010f * float(k), leg.fet.z - 0.026f - 0.005f * float(k));
                    g.u = v3(1, 0, 0);
                    g.v = v3(0, 0, 1);
                    g.ru = 0.0085f - 0.0022f * float(k);
                    g.rv = 0.0090f - 0.0022f * float(k);
                    g.j0 = g.j1 = ball;
                    r.push_back(g);
                }
                B.tube(r, 8, [&](int, float, float, V3) { return plain(kHoof, b.hoof); }, true, true);
            }
        }
    }

    // Up off the brow, over and out, the tips turning up again.
    void horns(Builder& B) {
        const int head = man.find("Head");
        const int n = 56, ridges = 24;
        for (int s = 0; s < 2; ++s) {
            const float side = s == 0 ? 1.0f : -1.0f;
            const V3 key[5] = {v3(0.10f, 1.0f, 0.10f), v3(0.34f, 0.92f, -0.28f), v3(0.82f, 0.42f, -0.52f), v3(1.0f, -0.10f, -0.26f),
                               v3(0.92f, 0.34f, 0.02f)};
            std::vector<Ring> r;
            V3 p = v3(0.044f, 1.762f, 0.052f);
            for (int i = 0; i <= n; ++i) {
                const float t = float(i) / float(n), x = t * 4.0f;
                const int k = (std::min)(int(x), 3);
                const float f = smooth(0.0f, 1.0f, x - float(k));
                V3 d = norm(mix(key[k], key[k + 1], f));
                if (i > 0) p = p + d * (b.horns / float(n));
                Ring g;
                g.c = v3(p.x * side, p.y, p.z);
                const V3 dd = v3(d.x * side, d.y, d.z);
                Builder::frame(dd, v3(0, 0, 1), g.u, g.v);
                const float taper = std::pow(1.0f - t, 0.75f);
                const float ridge = 1.0f + 0.045f * (0.5f + 0.5f * std::sin(t * float(ridges) * 6.2831853f)) * (1.0f - t);
                g.ru = (std::max)(b.horn_r * 1.18f * taper * ridge, 0.0022f);
                g.rv = (std::max)(b.horn_r * 0.90f * taper * ridge, 0.0018f);
                g.j0 = g.j1 = head;
                r.push_back(g);
            }
            B.tube(r, 14, [&](int i, float, float, V3) {
                const float t = float(i) / float(n);
                Look k = plain(kHorn, b.horn, t * float(ridges));
                for (float& c : k.rgb) c *= lerpf(1.0f, 0.62f, smooth(0.45f, 1.0f, t)) * lerpf(0.8f, 1.0f, smooth(0.0f, 0.12f, t));
                return k;
            }, true, true);
        }
    }

    // A goat's ear: a leaf, folded to a gutter, out to the side and drooping.
    void ears() {
        const int head = man.find("Head");
        const int n = 16, a = 11;
        for (int s = 0; s < 2; ++s) {
            const float side = s == 0 ? 1.0f : -1.0f;
            const V3 run = norm(v3(side, 0.10f, -0.16f));
            const V3 up = norm(v3(-0.10f * side, 1.0f, 0.12f) - run * dot(v3(-0.10f * side, 1.0f, 0.12f), run));
            const V3 front = side > 0.0f ? cross(run, up) * -1.0f : cross(run, up);
            const V3 root = v3(side * 0.080f, 1.700f, -0.006f);
            for (int face = 0; face < 2; ++face) {
                const uint32_t base = uint32_t(m.vertices.size());
                for (int i = 0; i <= n; ++i)
                    for (int k = 0; k < a; ++k) {
                        const float t = float(i) / float(n), x = float(k) / float(a - 1) * 2.0f - 1.0f;
                        const float w = 0.0300f * std::pow(std::sin(3.14159f * (0.16f + 0.84f * std::pow(t, 0.80f))), 0.8f);
                        const float cup = 0.018f * x * x * (1.0f - 0.6f * t);
                        const V3 p = root + run * (b.ear * t) + up * (x * w - 0.020f * t * t) + front * (cup - (face ? 0.0032f : 0.0f) * (1.0f - x * x));
                        CharacterVertex v = {};
                        v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
                        v.joints[0] = uint8_t(head);
                        v.weights[0] = 255;
                        float c[3], brown[3];
                        mix3(b.skin, b.coat, 0.55f, brown);
                        if (face) std::memcpy(c, brown, sizeof c);
                        else mix3(b.skin, brown, smooth(0.45f, 1.0f, std::fabs(x)), c);
                        v.uv[1] = -1.0f;
                        v.material = pack(kEar, c);
                        m.vertices.push_back(v);
                    }
                for (int i = 0; i < n; ++i)
                    for (int k = 0; k + 1 < a; ++k) {
                        uint32_t q[4] = {base + uint32_t(i * a + k), base + uint32_t((i + 1) * a + k), base + uint32_t((i + 1) * a + k + 1),
                                         base + uint32_t(i * a + k + 1)};
                        const V3 p0 = vec(m.vertices[q[0]].pos), p1 = vec(m.vertices[q[1]].pos), p2 = vec(m.vertices[q[2]].pos);
                        if ((dot(cross(p1 - p0, p2 - p0), front) > 0.0f) == (face == 1)) std::swap(q[1], q[3]);
                        const uint32_t o[6] = {q[0], q[1], q[2], q[0], q[2], q[3]};
                        m.indices.insert(m.indices.end(), o, o + 6);
                    }
            }
        }
    }

    // A band or a cord along the skin through these points.
    void strap(Builder& B, const std::vector<V3>& pts, float ru, float rv, const float c[3], float off) {
        std::vector<V3> p;
        const int per = 10;
        for (size_t i = 0; i + 1 < pts.size(); ++i)
            for (int k = 0; k < per; ++k) {
                // Catmull-Rom.
                const V3 a = pts[i ? i - 1 : 0], q = pts[i], r = pts[i + 1], e = pts[(std::min)(i + 2, pts.size() - 1)];
                const float t = float(k) / float(per);
                p.push_back((q * 2.0f + (r - a) * t + (a * 2.0f - q * 5.0f + r * 4.0f - e) * (t * t) + (q * 3.0f - a - r * 3.0f + e) * (t * t * t)) * 0.5f);
            }
        p.push_back(pts.back());
        for (V3& q : p) q = on_skin(q, off);
        for (int pass = 0; pass < 3; ++pass)
            for (size_t i = 1; i + 1 < p.size(); ++i) p[i] = (p[i - 1] + p[i] * 2.0f + p[i + 1]) * 0.25f;
        std::vector<Ring> r;
        std::vector<const CharacterVertex*> like;
        for (size_t i = 0; i < p.size(); ++i) {
            const V3 d = norm(p[(std::min)(i + 1, p.size() - 1)] - p[i ? i - 1 : 0]);
            const CharacterVertex& v = nearest(p[i]);
            Ring g;
            g.c = p[i];
            // v is out of the skin: the band lies flat.
            const V3 n = norm(vec(v.nrm) - d * dot(vec(v.nrm), d));
            g.v = n;
            g.u = cross(n, d);
            g.ru = ru;
            g.rv = rv;
            r.push_back(g);
            like.push_back(&v);
        }
        const size_t from = m.vertices.size();
        const int sides = 8;
        B.tube(r, sides, [&](int, float, float, V3) { return plain(kLeather, c, 0.5f); }, false, false);
        for (size_t i = from; i < m.vertices.size(); ++i) {
            const CharacterVertex& v = *like[(i - from) / size_t(sides)];
            std::memcpy(m.vertices[i].joints, v.joints, 4);
            std::memcpy(m.vertices[i].weights, v.weights, 4);
        }
    }

    void pipes(Builder& B) {
        const float cane[3] = {0.72f, 0.55f, 0.31f}, cord[3] = {0.24f, 0.13f, 0.08f};
        const V3 at = on_skin(v3(0, 1.325f, 0.14f), 0.017f);
        const size_t from = m.vertices.size();
        const int n = 7;
        for (int i = 0; i < n; ++i) {
            const float x = (float(i) - 3.0f) * 0.0165f;
            const float l = 0.155f - 0.014f * float(i);
            std::vector<Ring> r;
            // The mouth is open: down the inside and back over the lip.
            const float y[6] = {-0.012f, -0.001f, 0.0f, 0.012f, l - 0.006f, l};
            const float w[6] = {0.0052f, 0.0056f, 0.0078f, 0.0080f, 0.0080f, 0.0074f};
            for (int k = 0; k < 6; ++k) {
                Ring g;
                const float down = k == 0 ? 0.012f : (std::max)(y[k], 0.0f);
                g.c = v3(x, at.y - down, at.z);
                g.u = v3(1, 0, 0);
                g.v = v3(0, 0, 1);
                g.ru = g.rv = w[k];
                r.push_back(g);
            }
            const float tone = 0.88f + 0.2f * vnoise(v3(float(i) * 3.7f, 1.0f, 2.0f));
            B.tube(r, 10, [&](int k, float, float, V3) {
                Look q = plain(kWood, cane);
                for (float& c : q.rgb) c *= tone * (k <= 1 ? 0.25f : 1.0f);
                return q;
            }, true, true);
        }
        for (float dy : {0.026f, 0.062f}) {                    // bound twice
            std::vector<Ring> r;
            for (int k = 0; k <= 12; ++k) {
                Ring g;
                const float x = (float(k) / 12.0f - 0.5f) * 0.122f;
                g.c = v3(x, at.y - dy + 0.0015f * std::sin(float(k) * 2.1f), at.z);
                g.u = v3(0, 0, -1);
                g.v = v3(0, 1, 0);
                g.ru = 0.0105f;
                g.rv = 0.0055f;
                r.push_back(g);
            }
            B.tube(r, 8, [&](int, float, float, V3) { return plain(kLeather, cord, 0.5f); }, true, true);
        }
        bind_from(from, nearest(at));
        for (float s : {1.0f, -1.0f})
            strap(B, {v3(s * 0.048f, 1.318f, 0.14f), v3(s * 0.060f, 1.40f, 0.12f), v3(s * 0.070f, 1.485f, 0.07f), v3(s * 0.062f, 1.530f, 0.0f),
                      v3(s * 0.034f, 1.535f, -0.08f), v3(0.0f, 1.530f, -0.10f)}, 0.0026f, 0.0026f, cord, 0.003f);
    }

    void satchel(Builder& B) {
        const float hide[3] = {0.30f, 0.17f, 0.10f}, flap[3] = {0.36f, 0.21f, 0.12f};
        const V3 bag = v3(-0.222f, 0.985f, -0.030f);
        strap(B, {v3(-0.165f, 1.085f, 0.010f), v3(-0.110f, 1.170f, 0.095f), v3(-0.030f, 1.290f, 0.13f), v3(0.050f, 1.405f, 0.12f),
                  v3(0.095f, 1.500f, 0.04f), v3(0.100f, 1.515f, -0.03f), v3(0.080f, 1.440f, -0.11f), v3(0.010f, 1.300f, -0.13f),
                  v3(-0.080f, 1.170f, -0.11f), v3(-0.160f, 1.085f, -0.050f)}, 0.0135f, 0.0028f, hide, 0.003f);
        const size_t from = m.vertices.size();
        for (int part = 0; part < 2; ++part) {
            std::vector<Ring> r;
            const int n = part ? 9 : 14;
            for (int i = 0; i <= n; ++i) {
                const float t = float(i) / float(n);
                Ring g;
                const float round = std::pow((std::max)(0.0f, 1.0f - std::pow(std::fabs(2.0f * t - 1.0f), part ? 8.0f : 5.0f)), 0.25f);
                g.c = v3(bag.x - (part ? 0.004f : 0.0f), bag.y + 0.082f - t * (part ? 0.085f : 0.165f), bag.z);
                g.u = v3(1, 0, 0);
                g.v = v3(0, 0, 1);
                g.ru = (part ? 0.0385f : 0.033f + 0.007f * t) * (0.25f + 0.75f * round);
                g.rv = (part ? 0.0800f : 0.076f) * (0.55f + 0.45f * round);
                r.push_back(g);
            }
            B.tube(r, 20, [&](int, float ca, float sa, V3) {
                Look k = plain(kLeather, part ? flap : hide, 0.5f);
                // Squared off: a bag, not a sausage.
                k.push = std::pow(std::pow(std::fabs(ca), 3.5f) + std::pow(std::fabs(sa), 3.5f), -1.0f / 3.5f);
                return k;
            }, true, true);
        }
        CharacterVertex hip = {};
        hip.joints[0] = uint8_t(man.find("pelvis"));
        hip.weights[0] = 255;
        bind_from(from, hip);
    }

    // What is drawn where the strands are not: the kit's own hair, and a beard.
    void stand_ins(Builder& B) {
        std::vector<uint8_t> hair;
        hair::sculpted_hair(man, hair);
        std::vector<int> to(man.vertices.size(), -1);
        for (size_t t = 0; t < hair.size(); ++t) {
            if (!hair[t]) continue;
            for (int k = 0; k < 3; ++k) {
                const uint32_t i = man.indices[t * 3 + size_t(k)];
                if (to[i] < 0) { to[i] = int(m.vertices.size()); m.vertices.push_back(man.vertices[i]); }
                m.indices.push_back(uint32_t(to[i]));
            }
        }
        const float c[3] = {0.16f, 0.11f, 0.08f};
        const int head = man.find("Head");
        std::vector<Ring> r;
        const float y[7] = {1.632f, 1.624f, 1.608f, 1.590f, 1.572f, 1.557f, 1.546f};
        const float z[7] = {0.072f, 0.070f, 0.068f, 0.070f, 0.075f, 0.080f, 0.084f};
        const float w[7] = {0.040f, 0.052f, 0.053f, 0.046f, 0.036f, 0.024f, 0.012f};
        const float l[7] = {0.034f, 0.042f, 0.046f, 0.042f, 0.032f, 0.020f, 0.008f};
        for (int k = 0; k < 7; ++k) {
            Ring g;
            g.c = v3(0, y[k], z[k]);
            g.u = v3(1, 0, 0);
            g.v = v3(0, 0, 1);
            g.ru = w[k];
            g.rv = l[k];
            g.j0 = g.j1 = head;
            r.push_back(g);
        }
        B.tube(r, 14, [&](int, float, float, V3 p) {
            Look k = plain(kHairStandIn, c, 0.6f);
            k.push = 0.92f + 0.16f * vnoise(v3(p.x * 60.0f, p.y * 25.0f, p.z * 60.0f));
            return k;
        }, true, true);
    }
};

}  // namespace

bool build_satyr(const SatyrBody& b, const CharacterModel& man, CharacterModel& out, std::string& error) {
    out = CharacterModel();
    for (const char* n : {"pelvis", "Head", "thigh_l", "calf_l", "foot_l", "ball_l", "thigh_r", "calf_r", "foot_r", "ball_r"})
        if (man.find(n) < 0) { error = std::string("the character has no joint ") + n; return false; }
    out.joints = man.joints;
    out.materials = man.materials;
    std::memcpy(out.root, man.root, sizeof out.root);
    out.height = man.height;

    Leg L;
    L.hip = vec(man.joints[size_t(man.find("thigh_l"))].rest_p);
    L.knee = v3(0.126f, 0.605f, 0.086f);
    L.hock = v3(0.120f, 0.345f, -0.128f);
    L.fet = v3(0.118f, 0.108f, -0.052f);
    L.hoof = v3(0.118f, 0.0f, -0.018f);
    // The leg joints' BIND is the goat's: pure translations, as proc_body.h's
    // are. Their rest pose stays the man's, which is what the clips pose.
    const V3 at[4] = {L.hip, L.knee, L.hock, L.fet};
    const char* name[4] = {"thigh", "calf", "foot", "ball"};
    for (int s = 0; s < 2; ++s)
        for (int k = 0; k < 4; ++k) {
            CharacterJoint& J = out.joints[size_t(man.find((std::string(name[k]) + (s ? "_r" : "_l")).c_str()))];
            const float ib[12] = {1, 0, 0, s ? at[k].x : -at[k].x, 0, 1, 0, -at[k].y, 0, 0, 1, -at[k].z};
            std::memcpy(J.inv_bind, ib, sizeof ib);
        }
    CharacterModel::Digitigrade& D = out.digi;
    D.on = true;
    const V3 put[5] = {L.hip, L.knee, L.hock, L.fet, L.hoof};
    float* to[5] = {D.hip, D.knee, D.hock, D.fetlock, D.hoof};
    for (int k = 0; k < 5; ++k) { to[k][0] = put[k].x; to[k][1] = put[k].y; to[k][2] = put[k].z; }

    Maker M = {b, man, out, L, {}};
    for (size_t i = 0; i < man.vertices.size(); ++i)
        if (man.materials[man.vertices[i].material & 0xFFFFu].name.find("Superhero") != std::string::npos)
            M.body.push_back(uint32_t(i));
    if (M.body.empty()) { error = "the character has no skin"; return false; }
    Builder B(out);
    M.torso();
    M.hide();
    // The tubes' normals from their faces, each part's own.
    const size_t v0 = out.vertices.size(), i0 = out.indices.size();
    M.hooves(B);
    M.horns(B);
    M.ears();
    if (b.pipes) M.pipes(B);
    if (b.satchel) M.satchel(B);
    out.bald = uint32_t(out.indices.size());
    const size_t v1 = out.vertices.size();
    M.stand_ins(B);
    std::vector<V3> acc(out.vertices.size());
    for (size_t i = i0; i + 2 < out.indices.size(); i += 3) {
        const uint32_t* q = &out.indices[i];
        const V3 a = vec(out.vertices[q[0]].pos), f = cross(vec(out.vertices[q[1]].pos) - a, vec(out.vertices[q[2]].pos) - a);
        for (int k = 0; k < 3; ++k) acc[q[k]] = acc[q[k]] + f;
    }
    for (size_t i = v0; i < out.vertices.size(); ++i) {
        CharacterVertex& v = out.vertices[i];
        if (i >= v1 && (v.material & kProcMaterialBit) == 0u) continue;   // the kit's hair has its own
        const V3 n = norm(acc[i]);
        v.nrm[0] = n.x; v.nrm[1] = n.y; v.nrm[2] = n.z;
    }
    // The scalp's shade is this body's own groom's to say (bits 16-23).
    for (CharacterVertex& v : out.vertices) if ((v.material & kProcMaterialBit) == 0u) v.material &= 0xFFFFu;
    return true;
}

}  // namespace engine

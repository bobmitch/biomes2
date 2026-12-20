#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/props/forage.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"
#include "engine/render/wind.h"
#include "worldgen/assign/json_lite.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace engine {

namespace {

const char* kShader = "engine/render/shaders/forage.hlsl";
const float kPi = 3.14159265f;
const double kDay = 86400.0;

std::string hr_text(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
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
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)))) return nullptr;
    return r;
}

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
};

uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

void frustum_planes(const float m[16], float out[6][4]) {
    float c[4][4];
    for (int k = 0; k < 4; ++k) for (int r = 0; r < 4; ++r) c[k][r] = m[r * 4 + k];
    for (int k = 0; k < 4; ++k) {
        out[0][k] = c[3][k] + c[0][k];
        out[1][k] = c[3][k] - c[0][k];
        out[2][k] = c[3][k] + c[1][k];
        out[3][k] = c[3][k] - c[1][k];
        out[4][k] = c[2][k];
        out[5][k] = c[3][k] - c[2][k];
    }
    for (int p = 0; p < 6; ++p) {
        const float l = std::sqrt(out[p][0] * out[p][0] + out[p][1] * out[p][1] + out[p][2] * out[p][2]);
        if (l > 0.0f) for (int k = 0; k < 4; ++k) out[p][k] /= l;
    }
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

struct V3 { float x, y, z; };
V3 v3(float x, float y, float z) { V3 r = {x, y, z}; return r; }
V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 norm(V3 a) {
    const float l = std::sqrt(dot(a, a));
    return l > 1e-9f ? a * (1.0f / l) : v3(0, 1, 0);
}

}  // namespace

Forage::Forage() {}
Forage::~Forage() { shutdown(); }

bool Forage::load_config(const char* path, std::string& error) {
    species_.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (!root.has("forage")) return true;
        const jsonlite::Array& sp = root.at("forage").array("species");
        for (size_t i = 0; i < sp.size(); ++i) {
            const jsonlite::Value& e = sp[i];
            Species s;
            s.name = e.string("name");
            s.item = e.has("item") ? e.string("item") : s.name;
            if (e.has("yield")) {
                const jsonlite::Array& y = e.array("yield");
                if (y.size() != 2) throw std::runtime_error(s.name + ".yield wants [min, max]");
                s.yield_min = std::max(1, int(y[0].num));
                s.yield_max = std::max(s.yield_min, int(y[1].num));
            }
            if (e.has("regrow_days")) s.regrow_days = float(e.number("regrow_days"));
            if (e.has("form")) {
                const std::string f = e.string("form");
                if (f == "plant") s.form = Form::Plant;
                else if (f == "sapling") s.form = Form::Sapling;
                else if (f == "branch") s.form = Form::Branch;
                else if (f == "stone") s.form = Form::Stone;
                else throw std::runtime_error(s.name + ".form is plant, sapling, branch or stone, not " + f);
            }
            if (e.has("strikes")) s.strikes = int(e.number("strikes"));
            // A sapling is struck and nothing else is: a struck plant picked
            // with E would be two ways to empty one thing.
            if ((s.form == Form::Sapling) != (s.strikes > 0))
                throw std::runtime_error(s.name + ": a sapling needs strikes >= 1, and only a sapling may have them");
            if (s.strikes > 32) throw std::runtime_error(s.name + ".strikes is at most 32");
            if (e.has("look")) {
                const jsonlite::Value& l = e.at("look");
                if (l.has("size")) s.size = float(l.number("size"));
                auto col = [&](const char* k, float* out) {
                    if (!l.has(k)) return;
                    const jsonlite::Array& c = l.array(k);
                    if (c.size() != 3) throw std::runtime_error(s.name + ".look." + k + " wants three numbers");
                    for (int q = 0; q < 3; ++q) out[q] = float(c[size_t(q)].num);
                };
                col("leaf", s.leaf);
                col("berry", s.berry);
                col("flower", s.flower);
                col("bark", s.bark);
                col("stone", s.stone);
            }
            species_.push_back(s);
        }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json forage: ") + e.what();
        return false;
    }
    return true;
}

// A strawberry-like plant, about 0.6 m across at scale 1, its foot at the
// origin: a rosette of trifoliate leaves on arching stalks (kLeaves), berries
// hanging at the rim with their green calyx (kBerries), and white flowers on
// stalks in their place while the plant grows back (kFlowers). Every index
// absolute (CLAUDE.md: SV_VertexID and the base vertex). Normals of flat
// pieces point up; the pixel shader turns them to the eye.
void Forage::build_models(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
    if (sp.form == Form::Sapling) { build_sapling(sp, vtx, idx); return; }
    if (sp.form == Form::Branch) { build_branch(sp, vtx, idx); return; }
    if (sp.form == Form::Stone) { build_stone(sp, vtx, idx); return; }
    float leaf[3], berry[3], flower[3];
    for (int k = 0; k < 3; ++k) {
        leaf[k] = srgb_to_linear(sp.leaf[k]);
        berry[k] = srgb_to_linear(sp.berry[k]);
        flower[k] = srgb_to_linear(sp.flower[k]);
    }
    const float stalk[3] = {leaf[0] * 1.1f + 0.01f, leaf[1] * 1.05f + 0.01f, leaf[2] * 0.7f};
    const float calyx[3] = {leaf[0] * 1.15f, leaf[1] * 1.2f, leaf[2] * 0.9f};
    const float middle[3] = {0.80f, 0.55f, 0.05f};

    auto add = [&](V3 p, V3 n, float u, float v, float kind, const float* c) {
        Vertex x;
        x.pos[0] = p.x; x.pos[1] = p.y; x.pos[2] = p.z;
        x.nrm[0] = n.x; x.nrm[1] = n.y; x.nrm[2] = n.z;
        x.uv[0] = u; x.uv[1] = v;
        x.kind = kind;
        x.col[0] = c[0]; x.col[1] = c[1]; x.col[2] = c[2];
        vtx.push_back(x);
        return uint32_t(vtx.size() - 1);
    };
    auto tri = [&](uint32_t a, uint32_t b, uint32_t c) { idx.push_back(a); idx.push_back(b); idx.push_back(c); };
    // Normals of the vertices from v0 on, from the faces from i0 on, up.
    auto smooth = [&](size_t v0, size_t i0) {
        std::vector<V3> acc(vtx.size() - v0, v3(0, 0, 0));
        for (size_t t = i0; t + 2 < idx.size(); t += 3) {
            const uint32_t a = idx[t], b = idx[t + 1], c = idx[t + 2];
            const V3 pa = v3(vtx[a].pos[0], vtx[a].pos[1], vtx[a].pos[2]);
            const V3 pb = v3(vtx[b].pos[0], vtx[b].pos[1], vtx[b].pos[2]);
            const V3 pc = v3(vtx[c].pos[0], vtx[c].pos[1], vtx[c].pos[2]);
            V3 n = cross(pb - pa, pc - pa);
            if (n.y < 0.0f) n = n * -1.0f;
            acc[a - v0] = acc[a - v0] + n;
            acc[b - v0] = acc[b - v0] + n;
            acc[c - v0] = acc[c - v0] + n;
        }
        for (size_t k = 0; k < acc.size(); ++k) {
            const V3 n = norm(acc[k]);
            vtx[v0 + k].nrm[0] = n.x; vtx[v0 + k].nrm[1] = n.y; vtx[v0 + k].nrm[2] = n.z;
        }
    };
    // A flat ribbon along a path, its width level across the path.
    auto ribbon = [&](const std::vector<V3>& path, float w0, float w1, const float* c) {
        const size_t v0 = vtx.size(), i0 = idx.size();
        for (size_t k = 0; k < path.size(); ++k) {
            const V3 t = norm(path[std::min(k + 1, path.size() - 1)] - path[k > 0 ? k - 1 : 0]);
            V3 side = cross(t, v3(0, 1, 0));
            if (dot(side, side) < 1e-6f) side = v3(1, 0, 0);
            side = norm(side);
            const float f = float(k) / float(path.size() - 1);
            const float w = 0.5f * (w0 + (w1 - w0) * f);
            add(path[k] - side * w, v3(0, 1, 0), -1.0f, f, 1.0f, c);
            add(path[k] + side * w, v3(0, 1, 0), 1.0f, f, 1.0f, c);
        }
        for (size_t k = 0; k + 1 < path.size(); ++k) {
            const uint32_t a = uint32_t(v0 + 2 * k);
            tri(a, a + 1, a + 3);
            tri(a, a + 3, a + 2);
        }
        smooth(v0, i0);
    };
    auto bezier = [&](V3 a, V3 b, V3 c, int n) {
        std::vector<V3> p;
        for (int k = 0; k <= n; ++k) {
            const float t = float(k) / float(n);
            p.push_back(a * ((1 - t) * (1 - t)) + b * (2 * (1 - t) * t) + c * (t * t));
        }
        return p;
    };
    // A leaflet: a grid along `dir`, three across, its edges folded up and
    // every other row narrower (the teeth). uv = (across -1..1, along 0..1).
    auto leaflet = [&](V3 base, V3 dir, float len, float wid, Rng& rng) {
        const size_t v0 = vtx.size(), i0 = idx.size();
        const V3 side = norm(cross(v3(0, 1, 0), dir));
        const int R = 7;
        const float fold = 0.22f * wid, droop = rng.in(0.01f, 0.03f);
        for (int r = 0; r <= R; ++r) {
            const float t = float(r) / float(R);
            float w = wid * 0.5f * std::pow(std::max(0.0f, std::sin(kPi * (0.08f + 0.92f * t))), 0.7f);
            if (r % 2 == 1) w *= 0.86f;
            const V3 mid = base + dir * (len * t) + v3(0, -droop * t * t, 0);
            for (int c = -1; c <= 1; ++c) {
                const float lift = c != 0 ? fold * (w / (0.5f * wid)) : 0.0f;
                add(mid + side * (w * float(c)) + v3(0, lift, 0), v3(0, 1, 0), float(c), t, 0.0f, leaf);
            }
        }
        for (int r = 0; r < R; ++r) {
            const uint32_t a = uint32_t(v0 + 3 * r);
            for (uint32_t c = 0; c < 2; ++c) {
                tri(a + c, a + 3 + c, a + 4 + c);
                tri(a + c, a + 4 + c, a + 1 + c);
            }
        }
        smooth(v0, i0);
    };
    // A berry hanging from `top` along `axis`: rings round a conical body
    // with rounded shoulders, its normals outward, uv = (around, along).
    auto berry_body = [&](V3 top, V3 axis, float len, float rad) {
        const size_t v0 = vtx.size();
        V3 a1 = cross(axis, v3(1, 0, 0));
        if (dot(a1, a1) < 1e-6f) a1 = v3(0, 0, 1);
        a1 = norm(a1);
        const V3 a2 = norm(cross(axis, a1));
        const int S = 10, Rr = 8;
        add(top, axis * -1.0f, 0.0f, 0.0f, 2.0f, berry);
        for (int r = 1; r <= Rr; ++r) {
            const float t = float(r) / float(Rr);
            const float shoulder = std::min(1.0f, 0.55f + 3.0f * t);
            const float rr = rad * shoulder * std::pow(std::max(0.0f, 1.0f - std::pow(t, 1.7f)), 0.6f) + 1e-4f;
            for (int s = 0; s < S; ++s) {
                const float ang = 2.0f * kPi * float(s) / float(S);
                const V3 o = a1 * (std::cos(ang) * rr) + a2 * (std::sin(ang) * rr);
                add(top + axis * (len * t) + o, norm(o + axis * (0.6f * (t - 0.5f) * rad)), float(s) / float(S), t, 2.0f, berry);
            }
        }
        for (int s = 0; s < S; ++s) tri(uint32_t(v0), uint32_t(v0 + 1 + s), uint32_t(v0 + 1 + (s + 1) % S));
        for (int r = 0; r + 1 < Rr; ++r) {
            const uint32_t a = uint32_t(v0 + 1 + r * S), b = a + uint32_t(S);
            for (int s = 0; s < S; ++s) {
                const uint32_t s1 = uint32_t((s + 1) % S);
                tri(a + uint32_t(s), b + uint32_t(s), b + s1);
                tri(a + uint32_t(s), b + s1, a + s1);
            }
        }
    };
    // n pointed leaves in a star round `at`, square to `axis`, their tips
    // bent back by `flare`: a berry's sepals, a flower's petals.
    auto star = [&](V3 at, V3 axis, float r, int n, float kind, const float* c, float flare, Rng& rng) {
        V3 a1 = cross(axis, v3(1, 0, 0));
        if (dot(a1, a1) < 1e-6f) a1 = v3(0, 0, 1);
        a1 = norm(a1);
        const V3 a2 = norm(cross(axis, a1));
        const float off = rng.in(0.0f, 2.0f * kPi);
        const float wide = kind > 3.5f ? 0.55f : 0.30f;
        const size_t v0 = vtx.size(), i0 = idx.size();
        for (int k = 0; k < n; ++k) {
            const float ang = off + 2.0f * kPi * float(k) / float(n);
            const V3 d = a1 * std::cos(ang) + a2 * std::sin(ang);
            const V3 s = a1 * -std::sin(ang) + a2 * std::cos(ang);
            const uint32_t b = add(at, axis, 0, 0, kind, c);
            const V3 mid = at + d * (r * 0.55f) + axis * (-flare * r * 0.4f);
            const uint32_t l = add(mid - s * (r * wide), axis, -1, 0.55f, kind, c);
            const uint32_t q = add(mid + s * (r * wide), axis, 1, 0.55f, kind, c);
            const uint32_t t = add(at + d * r + axis * (-flare * r), axis, 0, 1, kind, c);
            tri(b, l, t);
            tri(b, t, q);
        }
        smooth(v0, i0);
    };

    for (int var = 0; var < kVariants; ++var) {
        Rng rng(0x5354524157ull * uint64_t(var + 1) ^ uint64_t(std::hash<std::string>()(sp.name)));
        // --- leaves ---
        Model m;
        m.first = uint32_t(idx.size());
        const int nl = 7 + var;
        float leaf_ang[12];
        for (int k = 0; k < nl; ++k) {
            const float a = 2.0f * kPi * (float(k) + rng.in(-0.25f, 0.25f)) / float(nl);
            leaf_ang[k] = a;
            const V3 out = v3(std::cos(a), 0, std::sin(a));
            const float rp = rng.in(0.07f, 0.13f), hp = rng.in(0.13f, 0.21f);
            const V3 tip = out * rp + v3(0, hp, 0);
            ribbon(bezier(v3(0, 0, 0), out * (0.15f * rp) + v3(0, hp * 0.9f, 0), tip, 5), 0.010f, 0.006f, stalk);
            // Three leaflets: the middle one straight out, the side ones turned.
            const float pitch = rng.in(-0.35f, -0.05f);
            for (int q = -1; q <= 1; ++q) {
                const float b = a + float(q) * rng.in(0.65f, 0.85f);
                const V3 d = norm(v3(std::cos(b), pitch + (q != 0 ? -0.08f : 0.0f), std::sin(b)));
                const float len = (q == 0 ? 0.105f : 0.092f) * rng.in(0.9f, 1.1f);
                leaflet(tip, d, len, len * 0.68f, rng);
            }
        }
        m.count = uint32_t(idx.size()) - m.first;
        models_.push_back(m);

        // --- berries, at the rim between the leaves ---
        Model mb;
        mb.first = uint32_t(idx.size());
        const int nb = 5 + int(rng.uni() * 3.0f);
        std::vector<V3> spots;
        for (int k = 0; k < nb; ++k) {
            const float a = leaf_ang[k % nl] + kPi / float(nl) + rng.in(-0.2f, 0.2f);
            const V3 out = v3(std::cos(a), 0, std::sin(a));
            const float rb = rng.in(0.14f, 0.22f), hb = rng.in(0.07f, 0.12f);
            const V3 top = out * rb + v3(0, hb, 0);
            spots.push_back(top);
            ribbon(bezier(v3(0, 0.01f, 0), out * (0.45f * rb) + v3(0, hb + 0.07f, 0), top, 5), 0.006f, 0.004f, stalk);
            const V3 axis = norm(out * rng.in(0.4f, 0.8f) + v3(0, -1, 0));
            const float len = rng.in(0.042f, 0.056f);
            berry_body(top, axis, len, len * rng.in(0.42f, 0.5f));
            star(top + axis * 0.004f, axis, len * 0.55f, 5, 3.0f, calyx, 0.6f, rng);
        }
        mb.count = uint32_t(idx.size()) - mb.first;
        models_.push_back(mb);

        // --- flowers, while it grows back ---
        Model mf;
        mf.first = uint32_t(idx.size());
        for (size_t k = 0; k < spots.size() && k < 4; ++k) {
            const V3 top = spots[k] + v3(0, 0.05f, 0);
            const V3 out = norm(v3(spots[k].x, 0, spots[k].z));
            ribbon(bezier(v3(0, 0.01f, 0), out * 0.05f + v3(0, top.y + 0.05f, 0), top, 5), 0.005f, 0.004f, stalk);
            const V3 face = norm(out * 0.5f + v3(0, 1, 0));
            star(top, face, 0.034f, 5, 4.0f, flower, -0.15f, rng);
            star(top + face * 0.004f, face, 0.011f, 6, 5.0f, middle, 0.0f, rng);
        }
        mf.count = uint32_t(idx.size()) - mf.first;
        models_.push_back(mf);
    }
}

// The shared pieces of the woody forms: a tapered tube of bark along a path
// (kind 6, uv = around, along in nominal metres), and a single leaf. Both
// forms are modelled with their characteristic size -- a sapling's height,
// a branch's length -- at 0.6 at scale 1, the strawberry's own convention,
// so scale_of serves every species.
namespace {

struct Woody {
    std::vector<Forage::Vertex>* v;
    std::vector<uint32_t>* idx;
    uint32_t add(V3 p, V3 n, float u, float w, float kind, const float* c) {
        Forage::Vertex x;
        x.pos[0] = p.x; x.pos[1] = p.y; x.pos[2] = p.z;
        x.nrm[0] = n.x; x.nrm[1] = n.y; x.nrm[2] = n.z;
        x.uv[0] = u; x.uv[1] = w;
        x.kind = kind;
        x.col[0] = c[0]; x.col[1] = c[1]; x.col[2] = c[2];
        v->push_back(x);
        return uint32_t(v->size() - 1);
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) { idx->push_back(a); idx->push_back(b); idx->push_back(c); }
    // A tube from r0 to r1 along `path`, `sides` round, its normals radial;
    // `caps` closes both ends (a branch's broken butt shows).
    // The ring has a SEAM column (sides + 1, the last at u = 1) so a texture
    // wrapped round it does not run backwards across the last face, and the
    // kind's fraction is the radius there (nominal metres; forage.hlsl wraps
    // the bark scan by it).
    void tube(const std::vector<V3>& path, float r0, float r1, int sides, const float* c, bool caps) {
        const size_t v0 = v->size();
        const int cols = sides + 1;
        float along = 0.0f;
        for (size_t k = 0; k < path.size(); ++k) {
            if (k > 0) along += std::sqrt(dot(path[k] - path[k - 1], path[k] - path[k - 1]));
            const V3 t = norm(path[std::min(k + 1, path.size() - 1)] - path[k > 0 ? k - 1 : 0]);
            V3 a1 = cross(t, v3(0, 1, 0));
            if (dot(a1, a1) < 1e-6f) a1 = cross(t, v3(1, 0, 0));
            a1 = norm(a1);
            const V3 a2 = norm(cross(t, a1));
            const float f = float(k) / float(path.size() - 1);
            const float r = r0 + (r1 - r0) * f;
            for (int s = 0; s < cols; ++s) {
                const float ang = 2.0f * kPi * float(s) / float(sides);
                const V3 o = a1 * std::cos(ang) + a2 * std::sin(ang);
                add(path[k] + o * r, o, float(s) / float(sides), along, 6.0f + std::min(r, 0.4f), c);
            }
        }
        for (size_t k = 0; k + 1 < path.size(); ++k) {
            const uint32_t a = uint32_t(v0 + k * size_t(cols)), b = a + uint32_t(cols);
            for (int s = 0; s < sides; ++s) {
                const uint32_t s1 = uint32_t(s + 1);
                tri(a + uint32_t(s), b + uint32_t(s), b + s1);
                tri(a + uint32_t(s), b + s1, a + s1);
            }
        }
        if (!caps) return;
        for (int e = 0; e < 2; ++e) {
            const size_t k = e == 0 ? 0 : path.size() - 1;
            const V3 t = norm(path[e == 0 ? 1 : k] - path[e == 0 ? 0 : k - 1]) * (e == 0 ? -1.0f : 1.0f);
            // The cut end is paler wood.
            const float wood[3] = {c[0] * 1.9f + 0.05f, c[1] * 1.8f + 0.04f, c[2] * 1.5f + 0.02f};
            const uint32_t mid = add(path[k], t, 0.5f, 0.0f, 6.0f, wood);
            const uint32_t ring = uint32_t(v0 + k * size_t(cols));
            const size_t r0i = v->size();
            for (int s = 0; s < sides; ++s) {
                const Forage::Vertex& q = (*v)[ring + uint32_t(s)];
                add(v3(q.pos[0], q.pos[1], q.pos[2]), t, 0.5f, 0.0f, 6.0f, wood);
            }
            for (int s = 0; s < sides; ++s)
                tri(mid, uint32_t(r0i + size_t(s)), uint32_t(r0i + size_t((s + 1) % sides)));
        }
    }
    // A leaf along `dir` from `base`: an ellipse three across, folded a
    // little at its midrib (kind 0, uv as the strawberry's leaflets). Kind 8
    // is a sapling's: OVATE -- widest a third of the way out, drawn to a
    // point -- and bent down along its length, as a real leaf hangs; the
    // shader cuts its teeth and draws its veins.
    void leaf(V3 base, V3 dir, float len, float wid, const float* c, float kind = 0.0f) {
        const size_t v0 = v->size();
        V3 side = cross(v3(0, 1, 0), dir);
        if (dot(side, side) < 1e-6f) side = v3(1, 0, 0);
        side = norm(side);
        const V3 up = norm(cross(dir, side));
        const bool ovate = kind > 7.5f;
        const int R = ovate ? 7 : 5;
        for (int r = 0; r <= R; ++r) {
            const float t = float(r) / float(R);
            float w;
            V3 mid = base + dir * (len * t);
            if (ovate) {
                // sin(pi t^0.7): the widest point a third of the way out.
                w = wid * 0.5f * std::max(0.0f, std::sin(kPi * std::pow(0.04f + 0.96f * t, 0.7f)));
                mid = mid - v3(0, 1, 0) * (0.12f * len * t * t);   // it hangs
            } else {
                w = wid * 0.5f * std::sqrt(std::max(0.0f, std::sin(kPi * (0.06f + 0.94f * t))));
            }
            for (int q = -1; q <= 1; ++q)
                add(mid + side * (w * float(q)) + up * (q != 0 ? 0.15f * w : 0.0f), up, float(q), t, kind, c);
        }
        for (int r = 0; r < R; ++r) {
            const uint32_t a = uint32_t(v0 + 3 * size_t(r));
            for (uint32_t q = 0; q < 2; ++q) {
                tri(a + q, a + 3 + q, a + 4 + q);
                tri(a + q, a + 4 + q, a + 1 + q);
            }
        }
    }
};

V3 quad_bezier(V3 a, V3 b, V3 c, float t) {
    return a * ((1 - t) * (1 - t)) + b * (2 * (1 - t) * t) + c * (t * t);
}

std::vector<V3> bezier_path(V3 a, V3 b, V3 c, int n) {
    std::vector<V3> p;
    for (int k = 0; k <= n; ++k) p.push_back(quad_bezier(a, b, c, float(k) / float(n)));
    return p;
}

}  // namespace

// A sapling, 0.6 tall at scale 1 (about 2.2 m in the world): a thin leaning
// stem, a handful of side shoots going up and out with leaves along them,
// and a tuft at the top. All of it is one part, drawn while it stands; a
// stripped sapling is gone (its other two parts are empty).
void Forage::build_sapling(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
    float leaf[3], bark[3];
    for (int k = 0; k < 3; ++k) {
        leaf[k] = srgb_to_linear(sp.leaf[k]);
        bark[k] = srgb_to_linear(sp.bark[k]);
    }
    Woody w = {&vtx, &idx};
    // One leaf's colour: each its own shade, a few yellowing, as on any
    // young tree -- the plant's tint goes over all of them in the shader.
    auto leaf_col = [&](Rng& rng, float* c) {
        const float k = rng.in(0.82f, 1.12f);
        const float yel = rng.uni() < 0.12f ? rng.in(0.15f, 0.45f) : 0.0f;
        c[0] = leaf[0] * k * (1.0f + 1.6f * yel);
        c[1] = leaf[1] * k * (1.0f + 0.35f * yel);
        c[2] = leaf[2] * k * (1.0f - 0.5f * yel);
    };
    // Leaves alternate along a shoot, hanging off it to either side, the
    // biggest a little past its middle and small at its tip.
    auto leaves_along = [&](Rng& rng, V3 a, V3 b, V3 c, int nl, float size, V3 out) {
        const V3 side = norm(cross(v3(0, 1, 0), out));
        for (int l = 0; l < nl; ++l) {
            const float u = 0.25f + 0.75f * float(l) / float(std::max(1, nl - 1));
            const V3 p = quad_bezier(a, b, c, u);
            const float sgn = (l & 1) ? 1.0f : -1.0f;
            const V3 d = norm(out * rng.in(0.45f, 0.8f) + side * (sgn * rng.in(0.6f, 0.9f)) +
                              v3(0, rng.in(-0.05f, 0.35f), 0));
            const float k = 0.65f + 0.55f * std::sin(kPi * std::min(1.0f, u * 1.15f));
            const float ll = size * k * rng.in(0.85f, 1.1f);
            float col[3];
            leaf_col(rng, col);
            w.leaf(p, d, ll, ll * rng.in(0.5f, 0.6f), col, 8.0f);
        }
    };
    for (int var = 0; var < kVariants; ++var) {
        Rng rng(0x534150ull * uint64_t(var + 1) ^ uint64_t(std::hash<std::string>()(sp.name)));
        Model m;
        m.first = uint32_t(idx.size());
        // The leader: a slight S as it finds the light, thickening into a
        // small flare where it meets the ground.
        const V3 lean = v3(rng.in(-0.045f, 0.045f), 0.0f, rng.in(-0.045f, 0.045f));
        const V3 kink = v3(rng.in(-0.02f, 0.02f), 0.0f, rng.in(-0.02f, 0.02f));
        const V3 s0 = v3(0, -0.01f, 0), s1 = lean * 0.2f + kink + v3(0, 0.3f, 0), s2 = lean + v3(0, 0.6f, 0);
        w.tube(bezier_path(s0, s1, s2, 9), 0.0085f, 0.0012f, 7, bark, false);
        w.tube(bezier_path(v3(0, -0.012f, 0), v3(0, 0.0f, 0), v3(0, 0.02f, 0), 3), 0.0125f, 0.0088f, 7, bark,
               false);
        // Side shoots in a loose spiral, going up and out, longest low down;
        // the bigger ones fork once.
        const int nb = 6 + var;
        for (int b = 0; b < nb; ++b) {
            const float t = 0.32f + 0.55f * (float(b) + rng.in(0.0f, 0.7f)) / float(nb);
            const V3 at = quad_bezier(s0, s1, s2, t);
            const float az = 2.39996f * float(b) + rng.in(-0.4f, 0.4f);   // the golden angle round the stem
            const V3 out = v3(std::cos(az), 0, std::sin(az));
            const float len = rng.in(0.09f, 0.15f) * (1.3f - 0.75f * t);
            const V3 mid = at + out * (0.5f * len) + v3(0, 0.12f * len, 0);
            const V3 end = at + out * len + v3(0, len * rng.in(0.3f, 0.7f), 0);
            w.tube(bezier_path(at, mid, end, 5), 0.0028f, 0.0007f, 5, bark, false);
            leaves_along(rng, at, mid, end, 6 + int(rng.uni() * 3.0f), 0.058f, out);
            if (len > 0.10f && rng.uni() < 0.8f) {
                // A twig off it, its own few leaves.
                const V3 fa = quad_bezier(at, mid, end, 0.55f);
                const float az2 = az + (rng.uni() < 0.5f ? 0.7f : -0.7f);
                const V3 o2 = v3(std::cos(az2), 0, std::sin(az2));
                const float l2 = len * rng.in(0.35f, 0.5f);
                const V3 e2 = fa + o2 * l2 + v3(0, l2 * 0.5f, 0);
                const V3 m2 = fa + o2 * (0.5f * l2) + v3(0, 0.1f * l2, 0);
                w.tube(bezier_path(fa, m2, e2, 3), 0.0014f, 0.0005f, 4, bark, false);
                leaves_along(rng, fa, m2, e2, 4, 0.048f, o2);
            }
        }
        // Leaves straight off the upper leader, and the leading tuft.
        leaves_along(rng, quad_bezier(s0, s1, s2, 0.55f), quad_bezier(s0, s1, s2, 0.78f), s2, 7, 0.052f,
                     norm(lean + v3(0.3f, 0, 0.1f)));
        for (int l = 0; l < 6; ++l) {
            const float az = 2.0f * kPi * float(l) / 6.0f + rng.in(-0.3f, 0.3f);
            const V3 d = norm(v3(std::cos(az), rng.in(0.35f, 0.8f), std::sin(az)));
            float col[3];
            leaf_col(rng, col);
            const float ll = rng.in(0.032f, 0.044f);
            w.leaf(s2 - v3(0, rng.in(0.005f, 0.03f), 0), d, ll, ll * 0.55f, col, 8.0f);
        }
        m.count = uint32_t(idx.size()) - m.first;
        models_.push_back(m);
        Model none = {uint32_t(idx.size()), 0};
        models_.push_back(none);   // kBerries
        models_.push_back(none);   // kFlowers
    }
}

// A fallen branch, 0.6 long at scale 1 (about 1.3 m): a crooked stick lying
// on the ground along x, thick at its broken butt (-x), a few twigs off it,
// and some dead leaves still on them. One part; a picked branch is gone
// until it is "replaced" -- another falls -- regrow_days later.
void Forage::build_branch(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
    float leaf[3], bark[3];
    for (int k = 0; k < 3; ++k) {
        leaf[k] = srgb_to_linear(sp.leaf[k]);
        bark[k] = srgb_to_linear(sp.bark[k]);
    }
    Woody w = {&vtx, &idx};
    const float r0 = 0.012f, r1 = 0.0045f;
    for (int var = 0; var < kVariants; ++var) {
        Rng rng(0x4252414eull * uint64_t(var + 1) ^ uint64_t(std::hash<std::string>()(sp.name)));
        Model m;
        m.first = uint32_t(idx.size());
        const V3 a = v3(-0.3f, 0, rng.in(-0.03f, 0.03f));
        const V3 b = v3(0.0f, 0, rng.in(-0.07f, 0.07f));
        const V3 c = v3(0.3f, 0, rng.in(-0.04f, 0.04f));
        std::vector<V3> path = bezier_path(a, b, c, 9);
        // Lying on the ground: each ring's centre a radius up, a little crooked.
        for (size_t k = 0; k < path.size(); ++k) {
            const float f = float(k) / float(path.size() - 1);
            path[k].y = r0 + (r1 - r0) * f + rng.in(0.0f, 0.002f);
        }
        w.tube(path, r0, r1, 7, bark, true);
        const int nt = 2 + (var % 2);
        for (int t = 0; t < nt; ++t) {
            const float u = 0.25f + 0.55f * (float(t) + rng.in(0.0f, 0.6f)) / float(nt);
            V3 at = quad_bezier(a, b, c, u);
            at.y = r0 + (r1 - r0) * u;
            const float sgn = (t & 1) ? 1.0f : -1.0f;
            const V3 out = norm(v3(rng.in(0.5f, 1.0f), 0, sgn * rng.in(0.6f, 1.0f)));
            const float len = rng.in(0.07f, 0.13f);
            const V3 end = at + out * len + v3(0, rng.in(0.005f, 0.03f), 0);
            w.tube(bezier_path(at, at + out * (0.5f * len), end, 3), 0.0035f, 0.001f, 5, bark, false);
            for (int l = 0; l < 2; ++l) {
                const float az = rng.in(0.0f, 2.0f * kPi);
                const V3 d = norm(v3(std::cos(az), -0.05f, std::sin(az)));
                w.leaf(end + v3(0, -0.6f * (end.y - 0.004f), 0), d, rng.in(0.025f, 0.034f), 0.015f, leaf);
            }
        }
        m.count = uint32_t(idx.size()) - m.first;
        models_.push_back(m);
        Model none = {uint32_t(idx.size()), 0};
        models_.push_back(none);
        models_.push_back(none);
    }
}

// A loose stone, 0.6 across at scale 1 (the strawberry's convention, so
// scale_of serves it; at size 0.4 it is 34-48 cm, bigger than a real pebble
// so it reads from a few metres off, and the grass is kept off a ring well
// past it (clear_tops) or a meadow's half metre of sward hides it whole): an icosphere flattened to about half
// its width, its vertices pushed in and out, then cut by a few random planes
// into facets as layer 9's boulders are, and drawn FLAT-shaded (every
// triangle its own three vertices), which is what makes it read as stone
// rather than as a lump of clay. Its foot sits a little under the ground.
// One part; picked, it is gone for good.
void Forage::build_stone(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
    float col[3];
    for (int k = 0; k < 3; ++k) col[k] = srgb_to_linear(sp.stone[k]);
    // An icosahedron subdivided twice: 320 faces.
    const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;
    std::vector<V3> p0 = {v3(-1, t, 0), v3(1, t, 0), v3(-1, -t, 0), v3(1, -t, 0), v3(0, -1, t), v3(0, 1, t),
                          v3(0, -1, -t), v3(0, 1, -t), v3(t, 0, -1), v3(t, 0, 1), v3(-t, 0, -1), v3(-t, 0, 1)};
    std::vector<uint32_t> f0 = {0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4, 11, 10, 2,
                                10, 7, 6, 7, 1, 8, 3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9, 4, 9, 5,
                                2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1};
    for (V3& q : p0) q = norm(q);
    for (int level = 0; level < 2; ++level) {
        std::vector<uint32_t> f1;
        std::unordered_map<uint64_t, uint32_t> mid;
        auto midpoint = [&](uint32_t a, uint32_t b) {
            const uint64_t key = a < b ? (uint64_t(a) << 32) | b : (uint64_t(b) << 32) | a;
            const auto it = mid.find(key);
            if (it != mid.end()) return it->second;
            p0.push_back(norm(p0[a] + p0[b]));
            const uint32_t m = uint32_t(p0.size() - 1);
            mid[key] = m;
            return m;
        };
        for (size_t k = 0; k < f0.size(); k += 3) {
            const uint32_t a = f0[k], b = f0[k + 1], c = f0[k + 2];
            const uint32_t ab = midpoint(a, b), bc = midpoint(b, c), ca = midpoint(c, a);
            const uint32_t tri[12] = {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca};
            f1.insert(f1.end(), tri, tri + 12);
        }
        f0.swap(f1);
    }
    for (int var = 0; var < kVariants; ++var) {
        Rng rng(0x53544f4eull * uint64_t(var + 7) ^ uint64_t(std::hash<std::string>()(sp.name)));
        // The overall shape: wider one way than the other, flat-ish.
        const float sx = rng.in(0.85f, 1.15f), sz = rng.in(0.70f, 1.0f), sy = rng.in(0.42f, 0.58f);
        // Lumps: a few random directions pushed out or in.
        V3 lump_d[5];
        float lump_a[5];
        for (int l = 0; l < 5; ++l) {
            lump_d[l] = norm(v3(rng.in(-1, 1), rng.in(-0.6f, 1.0f), rng.in(-1, 1)));
            lump_a[l] = rng.in(-0.10f, 0.14f);
        }
        // Facets: planes that slice off a little of the side they face.
        V3 cut_n[6];
        float cut_d[6];
        for (int c = 0; c < 6; ++c) {
            cut_n[c] = norm(v3(rng.in(-1, 1), rng.in(-0.3f, 1.0f), rng.in(-1, 1)));
            cut_d[c] = rng.in(0.78f, 0.92f);
        }
        std::vector<V3> p(p0.size());
        for (size_t k = 0; k < p0.size(); ++k) {
            V3 q = p0[k];
            float r = 1.0f;
            for (int l = 0; l < 5; ++l) {
                const float d = std::max(0.0f, dot(q, lump_d[l]));
                r += lump_a[l] * d * d * d;
            }
            q = q * r;
            for (int c = 0; c < 6; ++c) {
                const float over = dot(q, cut_n[c]) - cut_d[c];
                if (over > 0.0f) q = q - cut_n[c] * over;
            }
            p[k] = v3(q.x * sx * 0.3f, q.y * sy * 0.3f, q.z * sz * 0.3f);
        }
        // Its lowest point a fifth of its height under the ground.
        float lo = 1e30f, hi = -1e30f;
        for (const V3& q : p) { lo = std::min(lo, q.y); hi = std::max(hi, q.y); }
        const float drop = lo + 0.2f * (hi - lo);
        Model m;
        m.first = uint32_t(idx.size());
        for (size_t k = 0; k < f0.size(); k += 3) {
            V3 a = p[f0[k]], b = p[f0[k + 1]], c = p[f0[k + 2]];
            a.y -= drop; b.y -= drop; c.y -= drop;
            if (a.y < -0.02f && b.y < -0.02f && c.y < -0.02f) continue;   // buried: never seen
            const V3 n = norm(cross(b - a, c - a));
            const V3 q3[3] = {a, b, c};
            for (int e = 0; e < 3; ++e) {
                Vertex x;
                x.pos[0] = q3[e].x; x.pos[1] = q3[e].y; x.pos[2] = q3[e].z;
                x.nrm[0] = n.x; x.nrm[1] = n.y; x.nrm[2] = n.z;
                // uv: the vertex's own place on the stone, for the shader's mottle.
                x.uv[0] = q3[e].x * 9.0f + q3[e].y * 4.0f;
                x.uv[1] = q3[e].z * 9.0f - q3[e].y * 5.0f;
                x.kind = 7.0f;
                x.col[0] = col[0]; x.col[1] = col[1]; x.col[2] = col[2];
                vtx.push_back(x);
                idx.push_back(uint32_t(vtx.size() - 1));
            }
        }
        m.count = uint32_t(idx.size()) - m.first;
        models_.push_back(m);
        Model none = {uint32_t(idx.size()), 0};
        models_.push_back(none);
        models_.push_back(none);
    }
}

bool Forage::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
                  const char* archetypes_path, std::string& error) {
    if (!load_config(archetypes_path, error)) return false;
    if (species_.empty()) return true;   // nothing to forage: not ready, nothing drawn
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    models_.clear();
    for (const Species& s : species_) build_models(s, verts, idx);

    const UINT64 vbytes = verts.size() * sizeof(Vertex), ibytes = idx.size() * 4;
    vb_ = buffer(device, vbytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ib_ = buffer(device, ibytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ComPtr<ID3D12Resource> up = buffer(device, vbytes + ibytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!vb_ || !ib_ || !up) { error = "forage mesh buffers"; return false; }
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
        if (SUCCEEDED(hr)) hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));
        if (SUCCEEDED(hr)) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (FAILED(hr)) { error = hr_text("forage upload setup", hr); return false; }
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
        inst_[f] = buffer(device, UINT64(kMaxDrawn) * sizeof(ForageGpu), D3D12_HEAP_TYPE_UPLOAD,
                          D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!inst_[f]) { error = "forage instance buffer"; return false; }
        inst_[f]->Map(0, nullptr, reinterpret_cast<void**>(&inst_cpu_[f]));
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kShader, "vs_forage", "vs_5_1", vs, error)) return false;
    if (!compile_shader(kShader, "ps_forage", "ps_5_1", ps, error)) return false;
    const D3D12_INPUT_ELEMENT_DESC layout[5] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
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
    if (FAILED(hr)) { error = hr_text("CreateGraphicsPipelineState (forage)", hr); return false; }
    ready_ = true;
    return true;
}

void Forage::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (std::thread& t : threads_) t.join();
    threads_.clear();
}

void Forage::set_world(const worldgen::SeedWorld* w, const worldgen::WorldParams* wp,
                       const worldgen::ArchetypeTable* table) {
    shutdown();
    world_ = w;
    wp_ = wp;
    table_ = table;
    tiles_.clear();
    plants_.clear();
    picked_.clear();
    struck_.clear();
    queue_.clear();
    done_.clear();
    in_flight_.clear();
    last_cx_ = last_cz_ = 1 << 30;
    stop_ = false;
    if (world_ && table_ && table_->forage.present && !table_->forage.species.empty())
        threads_.push_back(std::thread(&Forage::worker, this));
}

void Forage::worker() {
    for (;;) {
        TileKey k;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            k = queue_.front();
            queue_.pop_front();
            in_flight_.insert(k);
        }
        std::vector<worldgen::ForageInstance> out;
        // Each species' cells whose ORIGIN lies in the tile: one tile owns each.
        const float x0 = k.x * kTileM, x1 = x0 + kTileM, z0 = k.z * kTileM, z1 = z0 + kTileM;
        for (size_t s = 0; s < table_->forage.species.size(); ++s) {
            const float c = table_->forage.species[s].cell;
            const int i0 = int(std::ceil(x0 / c)), i1 = int(std::ceil(x1 / c));
            const int j0 = int(std::ceil(z0 / c)), j1 = int(std::ceil(z1 / c));
            if (i1 > i0 && j1 > j0) worldgen::forage_in_cells(*world_, *wp_, *table_, int(s), i0, j0, i1, j1, out);
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            in_flight_.erase(k);
            done_.push_back(std::make_pair(k, std::move(out)));
        }
    }
}

bool Forage::update(float x, float z, bool settle, const BoxFn& on_new) {
    if (threads_.empty()) return false;
    bool changed = false;
    for (int pass = 0; pass < 4000; ++pass) {
        const int cx = int(std::floor(x / kTileM)), cz = int(std::floor(z / kTileM));
        const int reach = int(std::ceil(kStreamRadius / kTileM)) + 1;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& d : done_) {
                if (on_new) {
                    for (const worldgen::ForageInstance& f : d.second) {
                        const float lo[3] = {f.x - 1.0f, f.y - 2.0f, f.z - 1.0f};
                        const float hi[3] = {f.x + 1.0f, f.y + 2.0f, f.z + 1.0f};
                        on_new(lo, hi);
                    }
                }
                tiles_[d.first] = std::move(d.second);
                changed = true;
            }
            done_.clear();
        }
        if (cx != last_cx_ || cz != last_cz_) {
            last_cx_ = cx;
            last_cz_ = cz;
            std::vector<std::pair<float, TileKey> > want;
            for (int j = cz - reach; j <= cz + reach; ++j) {
                for (int i = cx - reach; i <= cx + reach; ++i) {
                    const float tx = (i + 0.5f) * kTileM - x, tz = (j + 0.5f) * kTileM - z;
                    const float d = std::sqrt(tx * tx + tz * tz) - 0.7072f * kTileM;
                    if (d > kStreamRadius) continue;
                    TileKey k = {i, j};
                    if (tiles_.count(k)) continue;
                    want.push_back(std::make_pair(d, k));
                }
            }
            std::sort(want.begin(), want.end(), [](const std::pair<float, TileKey>& a, const std::pair<float, TileKey>& b) {
                return a.first < b.first;
            });
            {
                std::lock_guard<std::mutex> lk(mu_);
                queue_.clear();
                for (const auto& w : want)
                    if (!in_flight_.count(w.second)) queue_.push_back(w.second);
            }
            cv_.notify_all();
            for (auto it = tiles_.begin(); it != tiles_.end();) {
                const float tx = (it->first.x + 0.5f) * kTileM - x, tz = (it->first.z + 0.5f) * kTileM - z;
                if (std::sqrt(tx * tx + tz * tz) > kStreamRadius + 2.2f * kTileM) {
                    it = tiles_.erase(it);
                    changed = true;
                } else {
                    ++it;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            settled_ = queue_.empty() && in_flight_.empty() && done_.empty();
        }
        if (!settle || settled_) break;
        Sleep(2);
    }
    if (changed) rebuild();
    return changed;
}

void Forage::rebuild() {
    plants_.clear();
    for (const auto& t : tiles_) plants_.insert(plants_.end(), t.second.begin(), t.second.end());
}

float Forage::scale_of(const worldgen::ForageInstance& f) const {
    const float s = f.species < species_.size() ? species_[f.species].size : 0.6f;
    return (0.85f + 0.35f * f.size01) * s / 0.6f;
}

// Where E aims on a plant: a strawberry's leaves, a branch lying on the
// ground, a sapling's stem at about its middle.
float Forage::pick_height(const worldgen::ForageInstance& f) const {
    switch (form_of(f)) {
    case Form::Branch: return 0.012f * scale_of(f);
    case Form::Stone: return 0.08f * scale_of(f);
    case Form::Sapling: return 0.3f * scale_of(f);
    default: return 0.12f * scale_of(f);
    }
}

bool Forage::ripe(uint32_t id, double now) const {
    const auto it = picked_.find(id);
    if (it == picked_.end()) return true;
    const int s = int(id >> 28);
    const float days = s < int(species_.size()) ? species_[size_t(s)].regrow_days : 3.0f;
    if (days <= 0.0f) return false;   // used up for good
    return now - it->second >= double(days) * kDay;
}

double Forage::ripe_at(uint32_t id) const {
    const auto it = picked_.find(id);
    if (it == picked_.end()) return 0.0;
    const int s = int(id >> 28);
    const float days = s < int(species_.size()) ? species_[size_t(s)].regrow_days : 3.0f;
    if (days <= 0.0f) return 1.0e300;
    return it->second + double(days) * kDay;
}

// How a plant bends this frame (ForageGpu::sway): the wind where it
// stands -- the weather's gust field, the field the grass and the trees
// bend in -- as a LEAN downwind growing with the square of the speed and a
// slower SWING about it, plus a struck sapling's SHAKE, a damped
// oscillation the way the blow drove it. Fallen branches and stones are
// rigid. Displacement of the crown in world metres; the shader bends each
// vertex by the square of its height over the model's.
void Forage::plant_sway(const worldgen::ForageInstance& f, float out[4]) {
    const Form fm = form_of(f);
    out[0] = out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = (fm == Form::Sapling || fm == Form::Branch) ? float(scan_row_) : -1.0f;
    if (fm == Form::Branch || fm == Form::Stone) return;
    const bool sap = fm == Form::Sapling;
    const float H = sap ? 0.6f : 0.2f;                    // nominal model height
    const float h = H * scale_of(f);                      // metres
    const float t = wind_t_;
    const float g = wind_gust_at(f.x, f.z, wind_v_[0], wind_v_[1], wind_v_[3], wind_drift_[0], wind_drift_[1], t);
    const float U = wind_v_[2] * g;
    const uint64_t hh = mix64(uint64_t(f.id) * 0x51ull);
    const float ph = float(hh & 0xFFFF) / 65535.0f * 6.2832f;
    const float ph2 = float((hh >> 16) & 0xFFFF) / 65535.0f * 6.2832f;
    const float lean = std::min(0.0016f * U * U, 0.3f) * h;
    const float hz = sap ? 1.3f : 2.4f;                   // a small thing swings faster
    const float swing = (0.25f * lean + 0.010f * h * U) * std::sin(6.2832f * hz * t + ph);
    const float flutter = 0.004f * h * U * std::sin(6.2832f * 3.7f * t + ph2);
    const float k = sap ? 1.0f : 0.6f;
    const float along = k * (lean + swing), across = k * (0.4f * swing * std::sin(ph2) + flutter);
    out[0] = wind_v_[0] * along - wind_v_[1] * across;
    out[1] = wind_v_[1] * along + wind_v_[0] * across;
    if (sap) {
        const auto it = shakes_.find(f.id);
        if (it != shakes_.end()) {
            const float dt = t - it->second.t0;
            if (dt < 0.0f || dt > 3.0f) {
                shakes_.erase(it);
            } else {
                // A whip, not a wobble: out fast the way it was hit, back
                // through, a few smaller swings, gone in two seconds.
                const float a = 0.22f * h * std::exp(-dt / 0.55f) * std::sin(6.2832f * 2.2f * dt);
                out[0] += it->second.dx * a;
                out[1] += it->second.dz * a;
            }
        }
    }
    out[2] = H;
}

void Forage::prepare(UINT frame, const float cam[3], const float view_proj[16], double now) {
    groups_[frame].clear();
    drawn_ = 0;
    if (!ready_ || plants_.empty()) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    // Which plants are in view, once.
    std::vector<const worldgen::ForageInstance*> vis;
    std::vector<char> ripe_v;
    for (const worldgen::ForageInstance& f : plants_) {
        const float dx = f.x - cam[0], dz = f.z - cam[2];
        if (dx * dx + dz * dz > kDrawDist * kDrawDist) continue;
        const float r = 0.5f * scale_of(f);
        const float cy = f.y + (form_of(f) == Form::Sapling ? 0.3f * scale_of(f) : 0.15f);
        bool in = true;
        for (int p = 0; p < 6 && in; ++p)
            if (planes[p][0] * f.x + planes[p][1] * cy + planes[p][2] * f.z + planes[p][3] < -r) in = false;
        if (!in) continue;
        vis.push_back(&f);
        ripe_v.push_back(ripe(f.id, now) ? 1 : 0);
    }
    ForageGpu* out = inst_cpu_[frame];
    size_t n = 0;
    std::unordered_map<uint64_t, std::pair<float, float>> sway_now;
    sway_now.reserve(vis.size());
    for (uint32_t m = 0; m < uint32_t(models_.size()); ++m) {
        const int species = int(m) / (kVariants * kParts);
        const int variant = (int(m) / kParts) % kVariants;
        const int part = int(m) % kParts;
        const size_t first = n;
        for (size_t k = 0; k < vis.size() && n < kMaxDrawn; ++k) {
            const worldgen::ForageInstance& f = *vis[k];
            if (int(f.species) != species || int(f.variant) % kVariants != variant) continue;
            if (part == kBerries && !ripe_v[k]) continue;
            if (part == kFlowers && ripe_v[k]) continue;
            // A branch picked or a sapling stripped is simply not there.
            if (part == kLeaves && !ripe_v[k] && species_[size_t(species)].form != Form::Plant) continue;
            ForageGpu g = {};
            g.pos[0] = f.x; g.pos[1] = f.y - 0.01f; g.pos[2] = f.z;
            g.scale = scale_of(f);
            const float yaw = f.yaw01 * 2.0f * kPi;
            g.rot[0] = 0.0f; g.rot[1] = std::sin(0.5f * yaw); g.rot[2] = 0.0f; g.rot[3] = std::cos(0.5f * yaw);
            // Each plant its own green, a little.
            const uint64_t h = mix64(f.id);
            const float t = float(h & 0xFFFF) / 65535.0f, u = float((h >> 16) & 0xFFFF) / 65535.0f;
            g.tint[0] = 0.85f + 0.35f * t;
            g.tint[1] = 0.90f + 0.20f * u;
            g.tint[2] = 0.80f + 0.30f * (1.0f - t);
            g.fade = kDrawDist;
            plant_sway(f, g.sway);
            // Where it bent last frame (motion vectors); new in view, where
            // it bends now.
            const auto was = prev_sway_.find(f.id);
            g.prev_sway[0] = was != prev_sway_.end() ? was->second.first : g.sway[0];
            g.prev_sway[1] = was != prev_sway_.end() ? was->second.second : g.sway[1];
            sway_now[f.id] = {g.sway[0], g.sway[1]};
            out[n++] = g;
        }
        if (n > first) groups_[frame].push_back(Group{m, uint32_t(first), uint32_t(n - first)});
    }
    prev_sway_.swap(sway_now);
    drawn_ = n;
}

void Forage::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    if (!ready_ || groups_[frame].empty()) return;
    cmd->SetPipelineState(pso_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
    const D3D12_GPU_VIRTUAL_ADDRESS va = inst_[frame]->GetGPUVirtualAddress();
    for (const Group& g : groups_[frame]) {
        const Model& m = models_[g.model];
        if (m.count == 0) continue;
        cmd->SetGraphicsRootShaderResourceView(1, va + UINT64(g.first) * sizeof(ForageGpu));
        cmd->DrawIndexedInstanced(m.count, g.count, m.first, 0, 0);
    }
}

bool Forage::aim(const float eye[3], const float dir[3], const float hand[3], float reach, float occluder,
                 double now, Hit& out) const {
    float best = 1e30f;
    for (const worldgen::ForageInstance& f : plants_) {
        const float c[3] = {f.x, f.y + pick_height(f), f.z};
        float hand2 = 0.0f;
        for (int k = 0; k < 3; ++k) hand2 += (c[k] - hand[k]) * (c[k] - hand[k]);
        if (hand2 > reach * reach) continue;
        const float t = (c[0] - eye[0]) * dir[0] + (c[1] - eye[1]) * dir[1] + (c[2] - eye[2]) * dir[2];
        // The plant sits on the ground the ray meets: allow a little past it.
        if (t <= 0.0f || t > occluder + 0.5f) continue;
        float perp2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const float q = c[k] - (eye[k] + dir[k] * t);
            perp2 += q * q;
        }
        // A sapling is struck, never picked (aim_strike).
        if (form_of(f) == Form::Sapling) continue;
        const float tol = (form_of(f) == Form::Branch ? 0.22f : form_of(f) == Form::Stone ? 0.36f : 0.32f) * scale_of(f);
        if (perp2 > tol * tol) continue;
        if (!ripe(f.id, now)) continue;
        const float score = t + 3.0f * std::sqrt(perp2);
        if (score < best) {
            best = score;
            out.id = f.id;
            out.species = f.species;
            out.pos[0] = c[0]; out.pos[1] = c[1]; out.pos[2] = c[2];
            out.dist = t;
        }
    }
    return best < 1e29f;
}

int Forage::pick(uint32_t id, double now) {
    if (!ripe(id, now)) return 0;
    for (const worldgen::ForageInstance& f : plants_) {
        if (f.id != id) continue;
        if (f.species >= species_.size()) return 0;
        const Species& s = species_[f.species];
        if (s.strikes > 0) return 0;
        picked_[id] = now;
        const int span = s.yield_max - s.yield_min + 1;
        return s.yield_min + int(mix64(uint64_t(id) * 0x9E37ull) % uint64_t(span));
    }
    return 0;
}

bool Forage::aim_strike(const float eye[3], const float dir[3], const float hand[3], float reach,
                        float occluder, double now, Hit& out) const {
    float best = 1e30f;
    for (const worldgen::ForageInstance& f : plants_) {
        if (form_of(f) != Form::Sapling || !ripe(f.id, now)) continue;
        const float sc = scale_of(f);
        const float h = 0.6f * sc;
        // Quick reject: the stem's foot is further than the reach plus its height.
        const float fx = f.x - hand[0], fz = f.z - hand[2];
        if (fx * fx + fz * fz > (reach + 0.5f) * (reach + 0.5f)) continue;
        // The ray against the stem, a vertical segment from the foot to the
        // crown: the closest approach between the two lines, the ray's
        // parameter clamped to [0, occluder + 0.5] and the stem's to [0, h].
        const float w0[3] = {eye[0] - f.x, eye[1] - f.y, eye[2] - f.z};
        const float b = dir[1];                     // dir . up
        const float d = w0[0] * dir[0] + w0[1] * dir[1] + w0[2] * dir[2];
        const float e = w0[1];                      // w0 . up
        const float den = 1.0f - b * b;
        // Unclamped, the stem's height nearest the ray; clamped to the stem,
        // the ray's point nearest that height, clamped to the ray; and the
        // stem's height nearest THAT, which settles it for a segment and a ray.
        float y = den > 1e-6f ? (e - b * d) / den : 0.5f * h;
        y = std::max(0.0f, std::min(h, y));
        float t = std::max(0.0f, std::min(occluder + 0.5f, y * b - d));
        y = std::max(0.0f, std::min(h, e + b * t));
        const float px = eye[0] + dir[0] * t - f.x, py = eye[1] + dir[1] * t - (f.y + y), pz = eye[2] + dir[2] * t - f.z;
        const float perp = std::sqrt(px * px + py * py + pz * pz);
        // The crown is wide and the stem thin: more forgiving up in the leaves.
        const float tol = (0.06f + 0.2f * (y / h)) * sc;
        if (perp > tol) continue;
        const float hx = f.x - hand[0], hy = f.y + y - hand[1], hz = f.z - hand[2];
        if (hx * hx + hy * hy + hz * hz > reach * reach) continue;
        const float score = t + 3.0f * perp;
        if (score < best) {
            best = score;
            out.id = f.id;
            out.species = f.species;
            out.pos[0] = f.x; out.pos[1] = f.y + y; out.pos[2] = f.z;
            out.dist = t;
        }
    }
    return best < 1e29f;
}

void Forage::strike_shapes(const float p[3], float radius, double now, std::vector<StrikeShape>& out) const {
    for (const worldgen::ForageInstance& f : plants_) {
        if (form_of(f) != Form::Sapling || !ripe(f.id, now)) continue;
        const float fx = f.x - p[0], fz = f.z - p[2];
        if (fx * fx + fz * fz > (radius + 0.5f) * (radius + 0.5f)) continue;
        const float sc = scale_of(f);
        StrikeShape s;
        s.id = f.id;
        s.species = f.species;
        s.foot[0] = f.x; s.foot[1] = f.y; s.foot[2] = f.z;
        s.height = 0.6f * sc;          // aim_strike's stem
        s.stem_r = 0.06f * sc;         // ... and its tolerance, thin at the foot
        s.crown_r = 0.2f * sc;         // ... and wide up in the leaves
        out.push_back(s);
    }
}

Forage::Strike Forage::strike(uint32_t id, double now, float push_x, float push_z) {
    Strike r;
    if (!ripe(id, now)) return r;
    {
        const float l = std::sqrt(push_x * push_x + push_z * push_z);
        Shake sh = {wind_t_, l > 1e-4f ? push_x / l : 1.0f, l > 1e-4f ? push_z / l : 0.0f};
        shakes_[id] = sh;
    }
    for (const worldgen::ForageInstance& f : plants_) {
        if (f.id != id) continue;
        if (f.species >= species_.size()) return r;
        const Species& s = species_[f.species];
        if (s.strikes <= 0) return r;
        int& n = struck_[id];
        ++n;
        r.blows = n;
        r.strikes = s.strikes;
        const int span = s.yield_max - s.yield_min + 1;
        r.gives = s.yield_min + int(mix64(uint64_t(id) * 0x9E37ull + uint64_t(n)) % uint64_t(span));
        r.pos[0] = f.x; r.pos[1] = f.y; r.pos[2] = f.z;
        r.height = 0.6f * scale_of(f);
        if (n >= s.strikes) {
            struck_.erase(id);
            picked_[id] = now;
            r.gone = true;
        }
        return r;
    }
    return r;
}

int Forage::blows_taken(uint32_t id) const {
    const auto it = struck_.find(id);
    return it == struck_.end() ? 0 : it->second;
}

void Forage::clear_tops(int sx0, int sz0, float* tops) const {
    const float x0 = float(sx0) * 0.5f, z0 = float(sz0) * 0.5f;
    const float r = kClearRadius + 0.25f;
    for (const worldgen::ForageInstance& f : plants_) {
        // The grass kept off a plant's foot goes with its size; a sapling
        // only at its stem, a branch along its length.
        const Form fm = form_of(f);
        const float k = fm == Form::Sapling ? 0.12f : fm == Form::Branch ? 0.34f : fm == Form::Stone ? 1.3f : r;
        const float rr = k * scale_of(f);
        if (f.x < x0 - rr || f.x > x0 + 16.0f + rr || f.z < z0 - rr || f.z > z0 + 16.0f + rr) continue;
        const int hx0 = std::max(0, int(std::floor((f.x - rr - x0) * 2.0f)));
        const int hx1 = std::min(31, int(std::floor((f.x + rr - x0) * 2.0f)));
        const int hz0 = std::max(0, int(std::floor((f.z - rr - z0) * 2.0f)));
        const int hz1 = std::min(31, int(std::floor((f.z + rr - z0) * 2.0f)));
        for (int hz = hz0; hz <= hz1; ++hz)
            for (int hx = hx0; hx <= hx1; ++hx) {
                const float cx = x0 + (float(hx) + 0.5f) * 0.5f - f.x, cz = z0 + (float(hz) + 0.5f) * 0.5f - f.z;
                if (cx * cx + cz * cz <= rr * rr) tops[hz * 32 + hx] = 1.0e30f;
            }
    }
}

bool Forage::nearest(const float p[3], bool ripe_only, double now, worldgen::ForageInstance& out) const {
    float bd = 1e30f;
    for (const worldgen::ForageInstance& f : plants_) {
        if (ripe_only && !ripe(f.id, now)) continue;
        const float dx = f.x - p[0], dz = f.z - p[2];
        const float d = dx * dx + dz * dz;
        if (d < bd) { bd = d; out = f; }
    }
    return bd < 1e29f;
}

bool Forage::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    // FRG2: the picks, then the saplings struck but not yet stripped.
    const char magic[4] = {'F', 'R', 'G', '2'};
    const uint32_t n = uint32_t(picked_.size());
    std::fwrite(magic, 1, 4, f);
    std::fwrite(&field_id, 8, 1, f);
    std::fwrite(&n, 4, 1, f);
    for (const auto& p : picked_) {
        std::fwrite(&p.first, 4, 1, f);
        std::fwrite(&p.second, 8, 1, f);
    }
    const uint32_t ns = uint32_t(struck_.size());
    std::fwrite(&ns, 4, 1, f);
    for (const auto& p : struck_) {
        const int32_t blows = p.second;
        std::fwrite(&p.first, 4, 1, f);
        std::fwrite(&blows, 4, 1, f);
    }
    std::fclose(f);
    return true;
}

bool Forage::load(const char* path, uint64_t field_id, std::string& error) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { error = std::string("no ") + path; return false; }
    char magic[4] = {};
    uint64_t fid = 0;
    uint32_t n = 0;
    bool ok = std::fread(magic, 1, 4, f) == 4 &&
              (std::memcmp(magic, "FRG1", 4) == 0 || std::memcmp(magic, "FRG2", 4) == 0) &&
              std::fread(&fid, 8, 1, f) == 1 && std::fread(&n, 4, 1, f) == 1;
    const bool v2 = ok && magic[3] == '2';
    if (ok && fid != field_id) {
        error = std::string(path) + " is another world's";
        ok = false;
    }
    if (ok) {
        picked_.clear();
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t id = 0;
            double t = 0.0;
            if (std::fread(&id, 4, 1, f) != 1 || std::fread(&t, 8, 1, f) != 1) break;
            picked_[id] = t;
        }
        struck_.clear();
        uint32_t ns = 0;
        if (v2 && std::fread(&ns, 4, 1, f) == 1) {
            for (uint32_t i = 0; i < ns; ++i) {
                uint32_t id = 0;
                int32_t blows = 0;
                if (std::fread(&id, 4, 1, f) != 1 || std::fread(&blows, 4, 1, f) != 1) break;
                struck_[id] = blows;
            }
        }
    } else if (error.empty()) {
        error = std::string(path) + " is not a forage save";
    }
    std::fclose(f);
    return ok;
}

}  // namespace engine

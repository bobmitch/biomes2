#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/props/forage_renderer.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"
#include "engine/render/wind.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const char* kShader = "engine/render/shaders/forage.hlsl";
const float kPi = 3.14159265f;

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

void ForageRenderer::build_models(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
    if (sp.form == Form::Sapling) { build_sapling(sp, vtx, idx); return; }
    if (sp.form == Form::Branch) { build_branch(sp, vtx, idx); return; }
    if (sp.form == Form::Stone) { build_stone(sp, vtx, idx); return; }
    if (sp.form == Form::Sponge) { build_sponge(sp, vtx, idx); return; }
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
    std::vector<ForageRenderer::Vertex>* v;
    std::vector<uint32_t>* idx;
    uint32_t add(V3 p, V3 n, float u, float w, float kind, const float* c) {
        ForageRenderer::Vertex x;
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
                const ForageRenderer::Vertex& q = (*v)[ring + uint32_t(s)];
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
void ForageRenderer::build_sapling(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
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
void ForageRenderer::build_branch(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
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
void ForageRenderer::build_stone(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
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

// A bath sponge, 0.6 across at scale 1: a few soft lobes run together on one
// foot, each with the wide mouths it breathes out through (the shader cuts the
// small pores). Ripe it is the whole of it (kBerries); cut, the stub it grows
// again from (kFlowers). Shrink-wrapped: an icosphere drawn in from outside on
// to the lobes' own smooth distance, its normals that distance's gradient.
void ForageRenderer::build_sponge(const Species& sp, std::vector<Vertex>& vtx, std::vector<uint32_t>& idx) {
    float col[3];
    for (int k = 0; k < 3; ++k) col[k] = srgb_to_linear(sp.sponge[k]);
    std::vector<V3> dirs;
    std::vector<uint32_t> faces;
    {
        // A cube's faces, each a grid, pushed out to a sphere: even enough here.
        const int N = 22;
        for (int f = 0; f < 6; ++f) {
            const uint32_t first = uint32_t(dirs.size());
            for (int a = 0; a <= N; ++a)
                for (int b = 0; b <= N; ++b) {
                    const float u = std::tan((2.0f * float(a) / float(N) - 1.0f) * kPi / 4), v = std::tan((2.0f * float(b) / float(N) - 1.0f) * kPi / 4);
                    const V3 p = f == 0 ? v3(1, u, v) : f == 1 ? v3(-1, v, u) : f == 2 ? v3(v, 1, u) : f == 3 ? v3(u, -1, v) : f == 4 ? v3(u, v, 1) : v3(v, u, -1);
                    dirs.push_back(norm(p));
                }
            for (int a = 0; a < N; ++a)
                for (int b = 0; b < N; ++b) {
                    const uint32_t q = first + uint32_t(a * (N + 1) + b), r = q + uint32_t(N + 1);
                    const uint32_t t[6] = {q, r, r + 1, q, r + 1, q + 1};
                    faces.insert(faces.end(), t, t + 6);
                }
        }
    }
    for (int var = 0; var < kVariants; ++var) {
        Rng rng(0x53504f4eull * uint64_t(var + 3) ^ uint64_t(std::hash<std::string>()(sp.name)));
        struct Ball { V3 c; float r; };
        std::vector<Ball> lobes, mouths;
        const int n = 4 + var;
        const float turn = rng.in(0.0f, 2.0f * kPi);
        lobes.push_back({v3(0, 0.13f, 0), 0.125f});
        for (int k = 0; k < n; ++k) {
            const float a = turn + 2.0f * kPi * (float(k) + rng.in(-0.2f, 0.2f)) / float(n);
            const float r = rng.in(0.070f, 0.118f), out = rng.in(0.15f, 0.205f);
            lobes.push_back({v3(std::cos(a) * out, rng.in(0.07f, 0.25f), std::sin(a) * out), r});
        }
        const V3 mid = v3(0, 0.13f, 0);
        for (const Ball& b : lobes) {
            // A mouth or two on top of each, looking up and out.
            const int m = b.r > 0.11f ? 2 : 1;
            for (int k = 0; k < m; ++k) {
                const V3 d = norm(norm(b.c - mid) * 0.5f + v3(rng.in(-0.6f, 0.6f), rng.in(0.7f, 1.2f), rng.in(-0.6f, 0.6f)));
                mouths.push_back({b.c + d * (b.r * 1.02f), rng.in(0.022f, 0.040f)});
            }
        }
        auto bump = [](V3 p) {
            return 0.009f * std::sin(p.x * 41.0f + 1.3f * std::sin(p.y * 33.0f)) * std::sin(p.z * 37.0f + 1.1f * std::sin(p.x * 29.0f)) +
                   0.003f * std::sin(p.y * 83.0f + p.x * 61.0f) * std::sin(p.z * 79.0f - p.y * 47.0f);
        };
        // `cut`: the stub, the same foot taken down to a low pale pad.
        auto dist = [&](V3 p, bool cut) {
            float e = 0.0f;
            const V3 q = cut ? v3(p.x * 1.5f, p.y * 3.6f, p.z * 1.5f) : p;
            for (const Ball& b : lobes) { const V3 d = q - b.c; e += std::exp(-52.0f * (std::sqrt(dot(d, d)) - b.r)); }
            float s = -std::log(std::max(e, 1e-30f)) / 52.0f + bump(q);
            if (!cut)
                for (const Ball& m : mouths) {
                    const V3 d = q - m.c;
                    const float h = m.r - std::sqrt(dot(d, d)), k = 0.012f;      // cut out, its lip rounded
                    const float t = std::max(k - std::fabs(s - h), 0.0f) / k;
                    s = std::max(s, h) + t * t * k * 0.25f;
                }
            return s;
        };
        for (int part = 0; part < kParts; ++part) {
            Model m;
            m.first = uint32_t(idx.size());
            if (part != kLeaves) {
                const bool cut = part == kFlowers;
                const V3 from = cut ? v3(0, 0.035f, 0) : mid;
                const uint32_t base = uint32_t(vtx.size());
                for (const V3& d : dirs) {
                    float r = 0.42f;
                    for (int s = 0; s < 60 && r > 0.01f; ++s) {
                        const float q = dist(from + d * r, cut);
                        if (q < 0.0004f) break;
                        r -= 0.6f * q * (cut ? 0.35f : 1.0f);
                    }
                    const V3 p = from + d * r;
                    const float e = 0.003f;
                    const V3 g = norm(v3(dist(p + v3(e, 0, 0), cut) - dist(p - v3(e, 0, 0), cut), dist(p + v3(0, e, 0), cut) - dist(p - v3(0, e, 0), cut),
                                         dist(p + v3(0, 0, e), cut) - dist(p - v3(0, 0, e), cut)));
                    // Dark down a mouth and under the lobes, where no light gets.
                    float open = 1.0f;
                    if (!cut)
                        for (const Ball& b : mouths) { const V3 o = p - b.c; open = std::min(open, 0.16f + 0.84f * std::min(1.0f, std::max(0.0f, (std::sqrt(dot(o, o)) - 0.75f * b.r) / (0.55f * b.r)))); }
                    open *= 0.45f + 0.55f * std::min(1.0f, std::max(0.0f, p.y / 0.12f));
                    Vertex x;
                    x.pos[0] = p.x; x.pos[1] = p.y - 0.01f; x.pos[2] = p.z;
                    x.nrm[0] = g.x; x.nrm[1] = g.y; x.nrm[2] = g.z;
                    x.uv[0] = open; x.uv[1] = cut ? 1.0f : 0.0f;
                    x.kind = 9.0f;
                    for (int k = 0; k < 3; ++k) x.col[k] = cut ? 0.5f * col[k] + 0.10f : col[k];
                    vtx.push_back(x);
                }
                for (uint32_t i : faces) idx.push_back(base + i);
            }
            m.count = uint32_t(idx.size()) - m.first;
            models_.push_back(m);
        }
    }
}

bool ForageRenderer::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12RootSignature* mesh_root,
                  const Forage& plants, std::string& error) {
    if (plants.species_count() == 0) return true;   // nothing to forage: not ready, nothing drawn
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;
    models_.clear();
    for (int s = 0; s < plants.species_count(); ++s) build_models(plants.species(s), verts, idx);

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

// How a plant bends this frame (ForageGpu::sway): the wind where it
// stands -- the weather's gust field, the field the grass and the trees
// bend in -- as a LEAN downwind growing with the square of the speed and a
// slower SWING about it, plus a struck sapling's SHAKE, a damped
// oscillation the way the blow drove it. Fallen branches and stones are
// rigid. Displacement of the crown in world metres; the shader bends each
// vertex by the square of its height over the model's.
void ForageRenderer::plant_sway(const Forage& plants, const worldgen::ForageInstance& f, float out[4]) {
    const Form fm = plants.form_of(f);
    out[0] = out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = (fm == Form::Sapling || fm == Form::Branch) ? float(scan_row_) : -1.0f;
    if (fm == Form::Branch || fm == Form::Stone || fm == Form::Sponge) return;
    const bool sap = fm == Form::Sapling;
    const float H = sap ? 0.6f : 0.2f;                    // nominal model height
    const float h = H * plants.scale_of(f);                      // metres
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

void ForageRenderer::prepare(UINT frame, const Forage& plants, const float cam[3], const float view_proj[16], double now) {
    groups_[frame].clear();
    drawn_ = 0;
    if (!ready_ || plants.plants().empty()) return;
    float planes[6][4];
    frustum_planes(view_proj, planes);
    // Which plants are in view, once.
    std::vector<const worldgen::ForageInstance*> vis;
    std::vector<char> ripe_v;
    for (const worldgen::ForageInstance& f : plants.plants()) {
        const float dx = f.x - cam[0], dz = f.z - cam[2];
        if (dx * dx + dz * dz > kDrawDist * kDrawDist) continue;
        const float r = 0.5f * plants.scale_of(f);
        const float cy = f.y + (plants.form_of(f) == Form::Sapling ? 0.3f * plants.scale_of(f) : 0.15f);
        bool in = true;
        for (int p = 0; p < 6 && in; ++p)
            if (planes[p][0] * f.x + planes[p][1] * cy + planes[p][2] * f.z + planes[p][3] < -r) in = false;
        if (!in) continue;
        vis.push_back(&f);
        ripe_v.push_back(plants.ripe(f.id, now) ? 1 : 0);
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
            if (part == kLeaves && !ripe_v[k] && plants.species(species).form != Form::Plant) continue;
            ForageGpu g = {};
            g.pos[0] = f.x; g.pos[1] = f.y - 0.01f; g.pos[2] = f.z;
            g.scale = plants.scale_of(f);
            const float yaw = f.yaw01 * 2.0f * kPi;
            g.rot[0] = 0.0f; g.rot[1] = std::sin(0.5f * yaw); g.rot[2] = 0.0f; g.rot[3] = std::cos(0.5f * yaw);
            // Each plant its own green, a little.
            const uint64_t h = mix64(f.id);
            const float t = float(h & 0xFFFF) / 65535.0f, u = float((h >> 16) & 0xFFFF) / 65535.0f;
            g.tint[0] = 0.85f + 0.35f * t;
            g.tint[1] = 0.90f + 0.20f * u;
            g.tint[2] = 0.80f + 0.30f * (1.0f - t);
            g.fade = kDrawDist;
            plant_sway(plants, f, g.sway);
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

void ForageRenderer::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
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

}  // namespace engine

#include "engine/hair/groom.h"

#include "engine/hair/hair_bsdf.h"

#include <unordered_map>
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>

namespace engine {
namespace hair {

namespace {

const float kPi = 3.14159265f;

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 v3(float x, float y, float z) { V3 r; r.x = x; r.y = y; r.z = z; return r; }
inline V3 v3(const float* p) { return v3(p[0], p[1], p[2]); }
inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 norm(V3 a) { const float l = len(a); return l > 1e-9f ? a * (1.0f / l) : v3(0, 1, 0); }
inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float smooth(float a, float b, float x) { const float t = clamp01((x - a) / (b - a)); return t * t * (3 - 2 * t); }
inline V3 mix(V3 a, V3 b, float t) { return a + (b - a) * t; }

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 0xD1B54A32D192ED03ull) { next(); }
    uint32_t next() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return uint32_t((s * 0x2545F4914F6CDD1Dull) >> 32);
    }
    float f() { return float(next() >> 8) * (1.0f / 16777216.0f); }   // [0, 1)
    float s1() { return f() * 2.0f - 1.0f; }
};

void parallel(int n, const std::function<void(int, int)>& fn) {
    const int hw = (std::max)(1, int(std::thread::hardware_concurrency()) - 1);
    const int threads = (std::min)(hw, (std::max)(1, n));
    if (threads <= 1) { fn(0, n); return; }
    std::vector<std::thread> t;
    std::atomic<int> at(0);
    const int step = (std::max)(1, n / (threads * 6));
    for (int k = 0; k < threads; ++k)
        t.emplace_back([&] {
            for (;;) {
                const int a = at.fetch_add(step);
                if (a >= n) return;
                fn(a, (std::min)(n, a + step));
            }
        });
    for (std::thread& x : t) x.join();
}

// The point of triangle abc nearest p, as barycentrics (Ericson).
V3 closest(V3 p, V3 a, V3 b, V3 c, float w[3]) {
    const V3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) { w[0] = 1; w[1] = w[2] = 0; return a; }
    const V3 bp = p - b;
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) { w[1] = 1; w[0] = w[2] = 0; return b; }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { const float v = d1 / (d1 - d3); w[0] = 1 - v; w[1] = v; w[2] = 0; return a + ab * v; }
    const V3 cp = p - c;
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) { w[2] = 1; w[0] = w[1] = 0; return c; }
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { const float v = d2 / (d2 - d6); w[0] = 1 - v; w[2] = v; w[1] = 0; return a + ac * v; }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const float v = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        w[0] = 0; w[1] = 1 - v; w[2] = v;
        return b + (c - b) * v;
    }
    const float den = 1.0f / (va + vb + vc), v = vb * den, u = vc * den;
    w[0] = 1 - v - u; w[1] = v; w[2] = u;
    return a + ab * v + ac * u;
}

// The distance to `tris` over a box: exact within a band of the surface, then
// swept outward from it (which is all a push-out or a march ever reads).
void bake_sdf(const std::vector<CharacterVertex>& verts, const std::vector<uint32_t>& indices, const std::vector<uint32_t>& tris, const float centre[3], float half,
              float cell, Sdf& s) {
    const int n = int(std::ceil(2.0f * half / cell)) + 1;
    s.nx = s.ny = s.nz = n;
    s.cell = cell;
    for (int k = 0; k < 3; ++k) s.lo[k] = centre[k] - half;
    const float kFar = 1e6f;
    s.d.assign(size_t(n) * n * n, kFar);
    const int band = 4;
    parallel(n, [&](int z0, int z1) {
        for (uint32_t t : tris) {
            const CharacterVertex& A = verts[indices[t * 3]];
            const CharacterVertex& B = verts[indices[t * 3 + 1]];
            const CharacterVertex& C = verts[indices[t * 3 + 2]];
            int lo[3], hi[3];
            for (int k = 0; k < 3; ++k) {
                const float a = (std::min)(A.pos[k], (std::min)(B.pos[k], C.pos[k]));
                const float b = (std::max)(A.pos[k], (std::max)(B.pos[k], C.pos[k]));
                lo[k] = (std::max)(0, int(std::floor((a - s.lo[k]) / cell)) - band);
                hi[k] = (std::min)(n - 1, int(std::ceil((b - s.lo[k]) / cell)) + band);
            }
            lo[2] = (std::max)(lo[2], z0);
            hi[2] = (std::min)(hi[2], z1 - 1);
            const V3 a = v3(A.pos), b = v3(B.pos), c = v3(C.pos);
            for (int z = lo[2]; z <= hi[2]; ++z)
                for (int y = lo[1]; y <= hi[1]; ++y)
                    for (int x = lo[0]; x <= hi[0]; ++x) {
                        const V3 p = v3(s.lo[0] + float(x) * cell, s.lo[1] + float(y) * cell, s.lo[2] + float(z) * cell);
                        float w[3];
                        const V3 q = closest(p, a, b, c, w);
                        const float dist = len(p - q);
                        float& out = s.d[(size_t(z) * n + y) * n + x];
                        if (dist >= std::fabs(out)) continue;
                        // Inside or out by the SMOOTH normal at the nearest point.
                        const V3 nn = v3(A.nrm) * w[0] + v3(B.nrm) * w[1] + v3(C.nrm) * w[2];
                        out = dot(p - q, nn) < 0.0f ? -dist : dist;
                    }
        }
    });
    // Outward: each unknown takes a known neighbour's distance and side, plus a
    // step. Eight sweeps of a 6-neighbour chamfer.
    const int step[3] = {1, n, n * n};
    std::vector<uint8_t> known(s.d.size());
    for (size_t i = 0; i < s.d.size(); ++i) known[i] = s.d[i] < kFar * 0.5f;
    for (int pass = 0; pass < 4; ++pass) {
        const bool fwd = (pass & 1) == 0;
        for (int zi = 0; zi < n; ++zi)
            for (int yi = 0; yi < n; ++yi)
                for (int xi = 0; xi < n; ++xi) {
                    const int c[3] = {fwd ? xi : n - 1 - xi, fwd ? yi : n - 1 - yi, fwd ? zi : n - 1 - zi};
                    const size_t i = (size_t(c[2]) * n + c[1]) * n + c[0];
                    if (known[i]) continue;
                    float best = s.d[i];
                    for (int k = 0; k < 3; ++k)
                        for (int sg = -1; sg <= 1; sg += 2) {
                            if (c[k] + sg < 0 || c[k] + sg >= n) continue;
                            const float q = s.d[size_t(ptrdiff_t(i) + sg * ptrdiff_t(step[k]))];
                            if (std::fabs(q) > kFar * 0.5f) continue;
                            const float v = q < 0.0f ? q - cell : q + cell;
                            if (std::fabs(v) < std::fabs(best)) best = v;
                        }
                    s.d[i] = best;
                }
    }
}

int find_joint(const CharacterModel& m, const std::string& n) {
    for (size_t j = 0; j < m.joints.size(); ++j) if (m.joints[j].name == n) return int(j);
    return -1;
}

// A joint's place in bind space: its inverse bind undone.
V3 bind_pos(const CharacterJoint& J) {
    // inv_bind = [R | t] with a uniform scale: p = -R^-1 t, by Cramer.
    const float* m = J.inv_bind;
    const V3 r0 = v3(m[0], m[1], m[2]), r1 = v3(m[4], m[5], m[6]), r2 = v3(m[8], m[9], m[10]);
    const V3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
    const float det = dot(r0, c0);
    const V3 t = v3(m[3], m[7], m[11]);
    return (c0 * t.x + c1 * t.y + c2 * t.z) * (-1.0f / (std::fabs(det) > 1e-12f ? det : 1.0f));
}

// The procedural classes (character.hlsl): 13 stands in for strands far off, and
// nothing grows on horn, hoof, leather, wood or an ear.
bool hair_material(const CharacterModel& m, uint32_t mat) {
    if ((mat & 0x80000000u) != 0u) return ((mat >> 24) & 0x7Fu) == 13u;
    const uint32_t k = mat & 0xFFFFu;
    return k < m.materials.size() && m.materials[k].name.find("Hair") != std::string::npos;
}
bool bare(uint32_t mat) {
    const uint32_t c = (mat >> 24) & 0x7Fu;
    return (mat & 0x80000000u) != 0u && c != 0u && c != 1u;
}
bool eye_material(const CharacterModel& m, uint32_t mat) {
    if ((mat & 0x80000000u) != 0u) return ((mat >> 24) & 0x7Fu) == 4u;
    const uint32_t k = mat & 0xFFFFu;
    return k < m.materials.size() && m.materials[k].name.find("Eye") != std::string::npos;
}

int main_joint(const CharacterVertex& v) {
    int b = 0;
    for (int k = 1; k < 4; ++k) if (v.weights[k] > v.weights[b]) b = k;
    return v.joints[b];
}

// Signed distance (m, about) from a point of the (azimuth, height) chart to a
// region's edge, positive inside. A degree is taken as the arc it is on a skull.
float region_edge(const std::vector<std::pair<float, float> >& poly, float phi, float y) {
    const float k = 0.0014f;   // metres a degree, at an 8 cm radius
    bool in = false;
    float best = 1e9f;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const float xi = poly[i].first * k, yi = poly[i].second, xj = poly[j].first * k, yj = poly[j].second;
        const float px = phi * k;
        if ((yi > y) != (yj > y) && px < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
        // The chart is folded at the middle of the face and of the nape: those
        // edges are not edges.
        if ((poly[i].first <= 0.01f && poly[j].first <= 0.01f) ||
            (poly[i].first >= 179.9f && poly[j].first >= 179.9f)) continue;
        const float dx = xj - xi, dy = yj - yi;
        const float t = clamp01(((px - xi) * dx + (y - yi) * dy) / (dx * dx + dy * dy + 1e-12f));
        const float ex = px - xi - dx * t, ey = y - yi - dy * t;
        best = (std::min)(best, std::sqrt(ex * ex + ey * ey));
    }
    return in ? best : -best;
}

float inside(const PartDef& P, const std::set<int>& joints, const CharacterVertex* tri[3], V3 p, V3 n, V3 c) {
    if (!P.region.empty()) {
        const V3 r = p - c;
        const float phi = std::atan2(std::fabs(r.x), r.z) * 180.0f / kPi;
        return region_edge(P.region, phi, r.y);
    }
    if (!joints.empty() && tri && !joints.count(main_joint(*tri[0])) && !joints.count(main_joint(*tri[1])) &&
        !joints.count(main_joint(*tri[2])))
        return -1.0f;
    if (!P.band_all && (P.band_up >= 0.0f ? n.y < P.band_up : n.y > P.band_up)) return -1.0f;
    if (p.z < P.band_z0 || p.z > P.band_z1) return -1.0f;
    return (std::min)(P.band_x - std::fabs(p.x), (std::min)(p.y - c.y - P.band_y0, P.band_y1 - (p.y - c.y)));
}

// ---- the table ------------------------------------------------------------------

void only(const jsonlite::Value& v, const char* what, std::initializer_list<const char*> keys) {
    for (const auto& kv : v.obj) {
        if (!kv.first.empty() && kv.first[0] == '_') continue;
        bool ok = false;
        for (const char* k : keys) ok = ok || kv.first == k;
        if (!ok) throw std::runtime_error(std::string(what) + ": unknown key '" + kv.first + "'");
    }
}

void num(const jsonlite::Value& v, const char* key, float& out, float lo, float hi) {
    if (!v.has(key)) return;
    out = float(v.number(key));
    if (!(out >= lo && out <= hi)) throw std::runtime_error(std::string(key) + " is out of range");
}
void inum(const jsonlite::Value& v, const char* key, int& out, int lo, int hi) {
    float f = float(out);
    num(v, key, f, float(lo), float(hi));
    out = int(f + 0.5f);
}
void vec3(const jsonlite::Value& v, const char* key, float out[3]) {
    if (!v.has(key)) return;
    const jsonlite::Array& a = v.array(key);
    if (a.size() != 3) throw std::runtime_error(std::string(key) + " is [x, y, z]");
    for (int k = 0; k < 3; ++k) out[k] = float(a[size_t(k)].num);
}
void pairs(const jsonlite::Value& v, const char* key, std::vector<std::pair<float, float> >& out) {
    if (!v.has(key)) return;
    out.clear();
    for (const jsonlite::Value& e : v.array(key)) {
        if (e.arr.size() != 2) throw std::runtime_error(std::string(key) + " is a list of pairs");
        out.push_back(std::make_pair(float(e.arr[0].num), float(e.arr[1].num)));
    }
}
float to_linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

PartDef read_part(const jsonlite::Value& v) {
    PartDef p;
    p.name = v.string("name");
    only(v, p.name.c_str(), {"name", "strands", "region", "joints", "band", "edge", "length", "top_length",
                             "length_var", "part_x", "comb", "front_back", "lift", "fall", "turn", "volume",
                             "clumps", "clump", "locks", "lock", "mess", "stray", "wave", "wave_len", "wave_build",
                             "curl", "frizz", "fly"});
    inum(v, "strands", p.strands, 16, 65000);
    pairs(v, "region", p.region);
    if (!p.region.empty() && p.region.size() < 3) throw std::runtime_error(p.name + ": region needs three corners");
    if (v.has("joints")) for (const jsonlite::Value& e : v.array("joints")) p.joints.push_back(e.str);
    if (v.has("band")) {
        const jsonlite::Value& b = v.at("band");
        only(b, "band", {"x", "up", "z0", "z1", "y0", "y1", "all"});
        num(b, "y0", p.band_y0, -10.0f, 10.0f);
        num(b, "y1", p.band_y1, -10.0f, 10.0f);
        if (b.has("all")) p.band_all = b.boolean("all");
        num(b, "x", p.band_x, 0.001f, 1.0f);
        num(b, "up", p.band_up, -1.0f, 1.0f);
        num(b, "z0", p.band_z0, -10.0f, 10.0f);
        num(b, "z1", p.band_z1, -10.0f, 10.0f);
    }
    if (p.region.empty() == (p.band_x <= 0.0f)) throw std::runtime_error(p.name + ": a region or a band, one of them");
    num(v, "edge", p.edge, 0.0f, 0.1f);
    if (v.has("length") && v.at("length").type == jsonlite::Value::Number)
        p.length.assign(1, std::make_pair(0.0f, float(v.number("length"))));
    else
        pairs(v, "length", p.length);
    if (p.length.empty()) throw std::runtime_error(p.name + ": no length");
    for (const auto& k : p.length) if (!(k.second > 0.002f && k.second < 2.0f)) throw std::runtime_error(p.name + ": length is out of range");
    num(v, "top_length", p.top_length, 0.0f, 2.0f);
    num(v, "length_var", p.length_var, 0.0f, 0.9f);
    if (v.has("part_x")) { p.parted = true; num(v, "part_x", p.part_x, -1.0f, 1.0f); }
    if (v.has("comb")) {
        const jsonlite::Value& c = v.at("comb");
        only(c, "comb", {"side", "back", "fwd", "down"});
        p.comb_side = p.comb_back = p.comb_fwd = p.comb_down = 0.0f;
        num(c, "side", p.comb_side, -5.0f, 5.0f);
        num(c, "back", p.comb_back, -5.0f, 5.0f);
        num(c, "fwd", p.comb_fwd, -5.0f, 5.0f);
        num(c, "down", p.comb_down, -5.0f, 5.0f);
    }
    num(v, "front_back", p.front_back, 0.0f, 10.0f);
    num(v, "lift", p.lift, 0.0f, 5.0f);
    num(v, "fall", p.fall, 0.001f, 5.0f);
    num(v, "turn", p.turn, 1.0f, 500.0f);
    num(v, "volume", p.volume, 0.0f, 0.3f);
    num(v, "clumps", p.clumps, 0.0f, 5000.0f);
    num(v, "clump", p.clump, 0.0f, 1.0f);
    num(v, "locks", p.locks, 0.0f, 1000.0f);
    num(v, "lock", p.lock, 0.0f, 1.0f);
    num(v, "mess", p.mess, 0.0f, 1.5f);
    num(v, "stray", p.stray, 0.0f, 1.0f);
    num(v, "wave_build", p.wave_build, 0.0f, 1.0f);
    num(v, "wave", p.wave, 0.0f, 0.1f);
    num(v, "wave_len", p.wave_len, 0.005f, 1.0f);
    num(v, "curl", p.curl, 0.0f, 1.0f);
    num(v, "frizz", p.frizz, 0.0f, 0.05f);
    num(v, "fly", p.fly, 0.0f, 1.0f);
    return p;
}

}  // namespace

float curve_at(const Curve& c, float x) {
    if (c.empty()) return 0.0f;
    if (x <= c.front().first) return c.front().second;
    for (size_t i = 1; i < c.size(); ++i)
        if (x <= c[i].first) {
            const float t = (x - c[i - 1].first) / (std::max)(c[i].first - c[i - 1].first, 1e-6f);
            return c[i - 1].second + (c[i].second - c[i - 1].second) * t;
        }
    return c.back().second;
}

int HairTable::find(const std::string& id) const {
    for (size_t i = 0; i < grooms.size(); ++i) if (grooms[i].id == id) return int(i);
    return -1;
}

bool HairTable::load(const char* path, std::string& error) {
    HairTable t;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        only(root, "hair.json", {"grooms", "player"});
        for (const jsonlite::Value& v : root.array("grooms")) {
            GroomDef g;
            g.id = v.string("id");
            only(v, g.id.c_str(), {"id", "joint", "centre", "extent", "points", "guides", "parts", "look", "physics", "pelt"});
            if (v.has("pelt")) g.pelt = v.boolean("pelt");
            if (t.find(g.id) >= 0) throw std::runtime_error("two grooms called " + g.id);
            if (v.has("joint")) g.joint = v.string("joint");
            vec3(v, "centre", g.centre);
            num(v, "extent", g.extent, 0.02f, 1.5f);
            inum(v, "points", g.points, 4, 33);
            inum(v, "guides", g.guides, 8, 4096);
            for (const jsonlite::Value& p : v.array("parts")) g.parts.push_back(read_part(p));
            if (g.parts.empty()) throw std::runtime_error(g.id + ": no parts");
            if (v.has("look")) {
                const jsonlite::Value& l = v.at("look");
                only(l, "look", {"colour", "colour_var", "grey", "roughness", "gloss", "shift_deg", "strand_um", "tip"});
                if (l.has("colour")) {
                    const std::string s = l.string("colour");
                    if (s.size() != 7 || s[0] != '#') throw std::runtime_error(g.id + ": colour is #rrggbb");
                    for (int k = 0; k < 3; ++k)
                        g.colour[k] = to_linear(float(std::stoi(s.substr(size_t(1 + 2 * k), 2), nullptr, 16)) / 255.0f);
                }
                num(l, "colour_var", g.colour_var, 0.0f, 1.0f);
                num(l, "grey", g.grey, 0.0f, 1.0f);
                num(l, "roughness", g.roughness, 0.1f, 1.0f);
                num(l, "gloss", g.gloss, 0.0f, 3.0f);
                num(l, "shift_deg", g.shift_deg, -10.0f, 10.0f);
                num(l, "strand_um", g.strand_um, 10.0f, 5000.0f);
                num(l, "tip", g.tip, 0.0f, 1.0f);
            }
            if (v.has("physics")) {
                const jsonlite::Value& p = v.at("physics");
                only(p, "physics", {"stiff_root", "stiff_tip", "stiff_fade", "bend", "drag", "friction", "gravity"});
                num(p, "stiff_root", g.stiff_root, 0.0f, 2000.0f);
                num(p, "stiff_tip", g.stiff_tip, 0.0f, 2000.0f);
                num(p, "stiff_fade", g.stiff_fade, 0.01f, 10.0f);
                num(p, "bend", g.bend, 0.0f, 2000.0f);
                num(p, "drag", g.drag, 0.0f, 200.0f);
                num(p, "friction", g.friction, 0.0f, 1.0f);
                num(p, "gravity", g.gravity, 0.0f, 3.0f);
            }
            t.grooms.push_back(g);
        }
        if (root.has("player"))
            for (const auto& kv : root.at("player").obj) {
                if (!kv.first.empty() && kv.first[0] == '_') continue;
                if (t.find(kv.second.str) < 0) throw std::runtime_error("player." + kv.first + ": no groom " + kv.second.str);
                t.player.push_back(std::make_pair(kv.first, kv.second.str));
            }
    } catch (const std::exception& ex) {
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    *this = t;
    return true;
}

float Sdf::at(const float p[3], float grad[3]) const {
    if (nx < 2) { if (grad) { grad[0] = grad[2] = 0; grad[1] = 1; } return 1e3f; }
    float f[3];
    int i[3];
    const int n[3] = {nx, ny, nz};
    float off = 0.0f;
    for (int k = 0; k < 3; ++k) {
        float x = (p[k] - lo[k]) / cell;
        const float c = (std::min)((std::max)(x, 0.0f), float(n[k] - 1) - 1e-3f);
        off += (x - c) * (x - c);
        i[k] = int(c);
        f[k] = c - float(i[k]);
    }
    auto D = [&](int dx, int dy, int dz) { return d[(size_t(i[2] + dz) * ny + (i[1] + dy)) * nx + (i[0] + dx)]; };
    const float a00 = D(0, 0, 0), a10 = D(1, 0, 0), a01 = D(0, 1, 0), a11 = D(1, 1, 0);
    const float b00 = D(0, 0, 1), b10 = D(1, 0, 1), b01 = D(0, 1, 1), b11 = D(1, 1, 1);
    auto L = [](float a, float b, float t) { return a + (b - a) * t; };
    const float lo2 = L(L(a00, a10, f[0]), L(a01, a11, f[0]), f[1]), hi2 = L(L(b00, b10, f[0]), L(b01, b11, f[0]), f[1]);
    if (grad) {
        grad[0] = L(L(a10 - a00, a11 - a01, f[1]), L(b10 - b00, b11 - b01, f[1]), f[2]);
        grad[1] = L(L(a01 - a00, a11 - a10, f[0]), L(b01 - b00, b11 - b10, f[0]), f[2]);
        grad[2] = hi2 - lo2;
        const float g = std::sqrt(grad[0] * grad[0] + grad[1] * grad[1] + grad[2] * grad[2]);
        for (int k = 0; k < 3; ++k) grad[k] = g > 1e-9f ? grad[k] / g : (k == 1 ? 1.0f : 0.0f);
    }
    return L(lo2, hi2, f[2]) + std::sqrt(off) * cell;
}

bool add_surface(const CharacterModel& body, const CharacterModel& worn, const std::string& head, BodySurface& out,
                 std::string& error, bool nothing_rigid) {
    const int hj = find_joint(body, head);
    if (hj < 0) { error = "no joint " + head; return false; }
    std::vector<uint8_t> under(body.joints.size(), 0);
    for (size_t j = 0; j < body.joints.size(); ++j)
        under[j] = !nothing_rigid && (int(j) == hj || (body.joints[j].parent >= 0 && under[size_t(body.joints[j].parent)]));
    std::vector<int> to(worn.joints.size(), -1);
    for (size_t j = 0; j < worn.joints.size(); ++j) to[j] = &worn == &body ? int(j) : find_joint(body, worn.joints[j].name);
    // A point every 8 mm: half a cell of the field on a head's box.
    struct Tri { uint32_t t; float area; };
    std::vector<Tri> tris;
    double sum = 0.0;
    for (size_t t = 0; t < worn.indices.size() / 3; ++t) {
        const CharacterVertex& a = worn.vertices[worn.indices[t * 3]];
        if (hair_material(worn, a.material) || eye_material(worn, a.material)) continue;
        const V3 p = v3(a.pos), q = v3(worn.vertices[worn.indices[t * 3 + 1]].pos), r = v3(worn.vertices[worn.indices[t * 3 + 2]].pos);
        const float area = 0.5f * len(cross(q - p, r - p));
        tris.push_back({uint32_t(t), area});
        sum += area;
    }
    const size_t first = out.points.size();
    const size_t room = BodySurface::kMost - (std::min)(BodySurface::kMost, out.points.size());
    const double each = (std::max)(0.008 * 0.008, sum / double((std::max)(room, size_t(1))) * 1.02);
    double owed = 0.5;
    uint32_t seq = 0;
    for (const Tri& T : tris) {
        owed += double(T.area) / each;
        const CharacterVertex* v[3];
        for (int k = 0; k < 3; ++k) v[k] = &worn.vertices[worn.indices[T.t * 3 + size_t(k)]];
        const V3 face = cross(v3(v[1]->pos) - v3(v[0]->pos), v3(v[2]->pos) - v3(v[0]->pos));
        for (; owed >= 1.0 && out.points.size() < BodySurface::kMost; owed -= 1.0) {
            // R2's sequence, folded into the triangle.
            float a = std::fmod(0.5f + 0.7548777f * float(seq % 4096u), 1.0f), b = std::fmod(0.5f + 0.5698403f * float(seq % 4096u), 1.0f);
            ++seq;
            if (a + b > 1.0f) { a = 1.0f - a; b = 1.0f - b; }
            const float w[3] = {1.0f - a - b, a, b};
            V3 p = v3(0, 0, 0), n = v3(0, 0, 0);
            std::map<int, float> joints;
            for (int k = 0; k < 3; ++k) {
                p = p + v3(v[k]->pos) * w[k];
                n = n + v3(v[k]->nrm) * w[k];
                for (int q = 0; q < 4; ++q)
                    if (v[k]->weights[q]) joints[to[v[k]->joints[q]]] += w[k] * float(v[k]->weights[q]) / 255.0f;
            }
            if (joints.count(-1)) { error = "a garment is skinned to a joint the body has not got"; return false; }
            // The smooth way out, unless the mesh has an edge there.
            const V3 f = dot(face, n) < 0.0f ? face * -1.0f : face;
            if (dot(f, n) < 0.5f * len(f) * len(n)) n = f;
            n = n * (1.0f / (std::max)(len(n), 1e-9f));
            std::vector<std::pair<float, int> > js;
            float up = 0.0f, total = 0.0f;
            for (const auto& j : joints) { js.push_back({j.second, j.first}); if (under[size_t(j.first)]) up += j.second; }
            std::sort(js.rbegin(), js.rend());
            if (js.size() > 4) js.resize(4);
            for (const auto& j : js) total += j.first;
            BodySurface::Point P = {};
            P.p[0] = p.x; P.p[1] = p.y; P.p[2] = p.z;
            const float nn[3] = {n.x, n.y, n.z};
            for (int k = 0; k < 3; ++k) P.n |= uint32_t((nn[k] * 0.5f + 0.5f) * 1023.0f + 0.5f) << (10 * k);
            if (up > 0.5f && &worn == &body) P.n |= 1u << 30;
            int left = 255;
            for (size_t k = 0; k < js.size(); ++k) {
                const int q = k + 1 == js.size() ? left : (std::min)(left, int(js[k].first / total * 255.0f + 0.5f));
                left -= q;
                P.joints |= uint32_t(js[k].second) << (8 * k);
                P.weights |= uint32_t(q) << (8 * k);
            }
            out.points.push_back(P);
        }
    }
    if (first == 0) return true;
    // WHAT IT COVERS IS NOT THERE ANY MORE. A hair between cloth and skin is nearer
    // the skin, whose word is that it is outside: it would lie there for good. So a
    // point within 8 cm under the new surface goes.
    const float bin = 0.02f, deep = 0.08f;
    auto key = [&](float x, float y, float z) {
        auto q = [&](float a) { return uint64_t(int64_t(std::floor(a / bin)) + (1 << 20)); };
        return q(x) | q(y) << 21 | q(z) << 42;
    };
    std::unordered_map<uint64_t, std::vector<uint32_t> > under_it;
    for (size_t i = 0; i < first; ++i) under_it[key(out.points[i].p[0], out.points[i].p[1], out.points[i].p[2])].push_back(uint32_t(i));
    std::vector<uint8_t> gone(first, 0);
    for (size_t g = first; g < out.points.size(); ++g) {
        const BodySurface::Point& G = out.points[g];
        const V3 p = v3(G.p), n = v3(float(G.n & 1023u) / 511.5f - 1.0f, float((G.n >> 10) & 1023u) / 511.5f - 1.0f,
                                     float((G.n >> 20) & 1023u) / 511.5f - 1.0f);
        for (float d = 0.0f; d < deep + bin; d += bin) {
            const V3 c = p - n * d;
            for (int k = 0; k < 27; ++k) {
                const auto it = under_it.find(key(c.x + bin * float(k % 3 - 1), c.y + bin * float(k / 3 % 3 - 1), c.z + bin * float(k / 9 - 1)));
                if (it == under_it.end()) continue;
                for (uint32_t i : it->second) {
                    const V3 e = v3(out.points[i].p) - p;
                    const float up = dot(e, n);
                    if (up < 0.0f && up > -deep && len(e - n * up) < 0.012f) gone[i] = 1;
                }
            }
        }
    }
    size_t to_ = 0;
    for (size_t i = 0; i < out.points.size(); ++i) if (i >= first || !gone[i]) out.points[to_++] = out.points[i];
    out.points.resize(to_);
    return true;
}

// The body as it is DRAWN, for a test to ask: `bones` 3 x 4 rows a joint, model to
// world, the field's box round a world point and in metres from it.
void posed_field(const CharacterModel& m, const float* bones, const float at[3], float half, float cell, Sdf& out) {
    std::vector<CharacterVertex> v = m.vertices;
    parallel(int(v.size()), [&](int a, int b) {
        for (int i = a; i < b; ++i) {
            const CharacterVertex& s = m.vertices[size_t(i)];
            for (int r = 0; r < 3; ++r) {
                float p = 0.0f, n = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const float* M = bones + size_t(s.joints[k]) * 12 + r * 4;
                    const float w = float(s.weights[k]) / 255.0f;
                    p += w * (M[0] * s.pos[0] + M[1] * s.pos[1] + M[2] * s.pos[2] + (M[3] - at[r]));
                    n += w * (M[0] * s.nrm[0] + M[1] * s.nrm[1] + M[2] * s.nrm[2]);
                }
                v[size_t(i)].pos[r] = p;
                v[size_t(i)].nrm[r] = n;
            }
        }
    });
    std::vector<uint32_t> tris;
    for (size_t t = 0; t < m.indices.size() / 3; ++t) {
        const uint32_t mat = m.vertices[m.indices[t * 3]].material;
        if (!hair_material(m, mat) && !eye_material(m, mat)) tris.push_back(uint32_t(t));
    }
    const float o[3] = {0, 0, 0};
    bake_sdf(v, m.indices, tris, o, half, cell, out);
}

void sculpted_hair(const CharacterModel& m, std::vector<uint8_t>& tri) {
    const size_t nt = m.indices.size() / 3;
    tri.assign(nt, 0);
    std::vector<int> up(m.vertices.size());
    for (size_t i = 0; i < up.size(); ++i) up[i] = int(i);
    std::function<int(int)> root = [&](int a) { while (up[size_t(a)] != a) { up[size_t(a)] = up[size_t(up[size_t(a)])]; a = up[size_t(a)]; } return a; };
    std::map<std::vector<int>, int> weld;
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        if (!hair_material(m, m.vertices[i].material)) continue;
        const float* p = m.vertices[i].pos;
        const std::vector<int> key = {int(std::lround(p[0] * 1e5f)), int(std::lround(p[1] * 1e5f)), int(std::lround(p[2] * 1e5f))};
        const auto it = weld.find(key);
        if (it == weld.end()) weld[key] = int(i);
        else up[size_t(root(int(i)))] = root(it->second);
    }
    for (size_t t = 0; t < nt; ++t) {
        const uint32_t* ix = &m.indices[t * 3];
        if (!hair_material(m, m.vertices[ix[0]].material)) continue;
        up[size_t(root(int(ix[1])))] = root(int(ix[0]));
        up[size_t(root(int(ix[2])))] = root(int(ix[0]));
    }
    std::map<int, std::pair<float, float> > y;
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        if (!hair_material(m, m.vertices[i].material)) continue;
        const float v = m.vertices[i].pos[1];
        auto it = y.find(root(int(i)));
        if (it == y.end()) y[root(int(i))] = std::make_pair(v, v);
        else { it->second.first = (std::min)(it->second.first, v); it->second.second = (std::max)(it->second.second, v); }
    }
    for (size_t t = 0; t < nt; ++t) {
        const uint32_t a = m.indices[t * 3];
        if (!hair_material(m, m.vertices[a].material)) continue;
        const std::pair<float, float>& r = y[root(int(a))];
        if (r.second - r.first > 0.03f) tri[t] = 1;
    }
}

void scalp_cover(const GroomDef& def, const CharacterModel& m, std::vector<uint8_t>& cover) {
    cover.assign(m.vertices.size(), 0);
    const int hj = find_joint(m, def.joint);
    if (hj < 0) return;
    const V3 c = bind_pos(m.joints[size_t(hj)]) + v3(def.centre);
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        const CharacterVertex& v = m.vertices[i];
        if (hair_material(m, v.material) || eye_material(m, v.material) || main_joint(v) != hj) continue;
        float best = 0.0f;
        for (const PartDef& P : def.parts) {
            if (P.region.empty()) continue;
            best = (std::max)(best, smooth(-0.004f, 0.008f, inside(P, std::set<int>(), nullptr, v3(v.pos), v3(v.nrm), c)));
        }
        cover[i] = uint8_t(best * 255.0f + 0.5f);
    }
}

void groom_optics(const GroomDef& def, GroomMesh& out) {
    // The colour a mass of hair shows to the absorption that makes it (Chiang
    // et al. 2016, equation 9, at an azimuthal roughness of 0.3).
    for (int k = 0; k < 3; ++k) {
        const float c = (std::min)((std::max)(def.colour[k], 0.002f), 0.95f);
        const float l = std::log(c) / 5.888f;
        out.sigma[k] = l * l;
    }
    // What a hair passes FORWARD and sends BACK of light met square on, the
    // eye's direction averaged by reciprocity: the lobes over each half of the
    // sphere.
    const float beta = def.roughness * def.roughness, sm = 1.0f - def.roughness;
    const float shift = def.shift_deg * kPi / 180.0f;
    float f[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    const int nt = 64, np = 128;
    for (int i = 0; i < nt; ++i) {
        const float th = -0.5f * kPi + (float(i) + 0.5f) * kPi / float(nt);
        for (int j = 0; j < np; ++j) {
            const float ph = (float(j) + 0.5f) * 2.0f * kPi / float(np);
            const HbLobes l = hb_lobes(std::sin(th), 0.0f, std::cos(ph), beta, 0.0f, shift, sm);
            const float dw = std::cos(th) * std::cos(th) * (kPi / float(nt)) * (2.0f * kPi / float(np));
            for (int k = 0; k < 3; ++k) (std::cos(ph) < 0.0f ? f : b)[k] += hb_channel(l, out.sigma[k]) * dw;
        }
    }
    for (int k = 0; k < 3; ++k) {
        const float s = (std::max)(1.0f, (f[k] + b[k]) / 0.98f);
        out.a_f[k] = f[k] / s;
        out.a_b[k] = b[k] / s;
    }
}

bool build_groom(const GroomDef& def, const CharacterModel& m, GroomMesh& out, std::string& error) {
    const auto t0 = std::chrono::steady_clock::now();
    out = GroomMesh();
    const int hj = find_joint(m, def.joint);
    if (hj < 0) { error = def.id + ": the model has no joint " + def.joint; return false; }
    const V3 C = bind_pos(m.joints[size_t(hj)]) + v3(def.centre);
    const float cc[3] = {C.x, C.y, C.z};
    std::memcpy(out.centre, cc, sizeof cc);

    // ---- the skin: every triangle near the groom that is not hair or eye ------
    const size_t nt = m.indices.size() / 3;
    std::vector<uint32_t> skin, rigid;
    // What moves with the groom's joint: itself and anything parented under it.
    std::vector<uint8_t> under(m.joints.size(), 0);
    for (size_t j = 0; j < m.joints.size(); ++j)
        under[j] = int(j) == hj || (m.joints[j].parent >= 0 && under[size_t(m.joints[j].parent)]);
    for (size_t t = 0; t < nt; ++t) {
        const CharacterVertex* v[3] = {&m.vertices[m.indices[t * 3]], &m.vertices[m.indices[t * 3 + 1]],
                                       &m.vertices[m.indices[t * 3 + 2]]};
        if (hair_material(m, v[0]->material) || eye_material(m, v[0]->material)) continue;
        bool near = false;
        for (int k = 0; k < 3; ++k) near = near || len(v3(v[k]->pos) - C) < def.extent * 1.8f;
        if (!near) continue;
        skin.push_back(uint32_t(t));
        int w = 0;
        for (int k = 0; k < 3; ++k) for (int q = 0; q < 4; ++q) if (under[v[k]->joints[q]]) w += v[k]->weights[q];
        if (w > 382) rigid.push_back(uint32_t(t));   // over half its weight
    }
    if (skin.empty()) { error = def.id + ": no skin near " + def.joint; return false; }
    Sdf body;   // everything, as it stands in the bind pose: what the strands are grown round
    const float cell = def.extent / 45.0f;       // a pelt lies on limbs: grown round them at half that
    bake_sdf(m.vertices, m.indices, skin, cc, def.extent, def.pelt ? 0.5f * cell : cell, body);
    if (def.pelt) {
        // Nowhere near anything: a small box of open air.
        out.sdf.nx = out.sdf.ny = out.sdf.nz = 2;
        out.sdf.cell = 0.01f;
        for (int k = 0; k < 3; ++k) out.sdf.lo[k] = cc[k];
        out.sdf.d.assign(8, 1.0f);
    } else {
        bake_sdf(m.vertices, m.indices, rigid.empty() ? skin : rigid, cc, def.extent, cell, out.sdf);
    }

    // ---- roots ------------------------------------------------------------------
    struct Root { V3 p, n; uint8_t j[4], w[4]; float phi, y, edge; int part; };
    std::vector<Root> roots;
    std::vector<int> part_first;
    for (size_t pi = 0; pi < def.parts.size(); ++pi) {
        const PartDef& P = def.parts[pi];
        part_first.push_back(int(roots.size()));
        std::set<int> js;
        for (const std::string& n : P.joints) {
            const int j = find_joint(m, n);
            if (j < 0) { error = def.id + "." + P.name + ": the model has no joint " + n; return false; }
            js.insert(j);
        }
        // Triangles that may hold a root, by area.
        std::vector<uint32_t> cand;
        std::vector<double> acc;
        double sum = 0.0;
        for (uint32_t t : skin) {
            const CharacterVertex* v[3] = {&m.vertices[m.indices[t * 3]], &m.vertices[m.indices[t * 3 + 1]],
                                           &m.vertices[m.indices[t * 3 + 2]]};
            if (bare(v[0]->material)) continue;
            bool any = false;
            for (int k = 0; k < 3; ++k)
                any = any || inside(P, js, v, v3(v[k]->pos), v3(v[k]->nrm), C) > -0.03f;
            if (!any) continue;
            sum += 0.5 * double(len(cross(v3(v[1]->pos) - v3(v[0]->pos), v3(v[2]->pos) - v3(v[0]->pos))));
            cand.push_back(t);
            acc.push_back(sum);
        }
        if (cand.empty()) { error = def.id + "." + P.name + ": its region holds no skin"; return false; }
        Rng r(0x4A17 + pi * 7919);
        int made = 0;
        for (int tries = 0; made < P.strands && tries < P.strands * 60; ++tries) {
            const double u = double(r.f()) * sum;
            const size_t ci = size_t(std::lower_bound(acc.begin(), acc.end(), u) - acc.begin());
            const uint32_t t = cand[(std::min)(ci, cand.size() - 1)];
            const CharacterVertex* v[3] = {&m.vertices[m.indices[t * 3]], &m.vertices[m.indices[t * 3 + 1]],
                                           &m.vertices[m.indices[t * 3 + 2]]};
            float a = r.f(), b = r.f();
            if (a + b > 1.0f) { a = 1.0f - a; b = 1.0f - b; }
            const float w[3] = {1.0f - a - b, a, b};
            Root R;
            R.p = v3(v[0]->pos) * w[0] + v3(v[1]->pos) * w[1] + v3(v[2]->pos) * w[2];
            R.n = norm(v3(v[0]->nrm) * w[0] + v3(v[1]->nrm) * w[1] + v3(v[2]->nrm) * w[2]);
            const float e = inside(P, js, v, R.p, R.n, C) + P.edge * r.s1();
            if (e <= 0.0f) continue;
            R.edge = e;
            const V3 rel = R.p - C;
            R.phi = std::atan2(std::fabs(rel.x), rel.z) * 180.0f / kPi;
            R.y = rel.y;
            R.part = int(pi);
            // The nearest corner's skinning: on a skull they are all the same.
            const int big = w[0] >= w[1] && w[0] >= w[2] ? 0 : (w[1] >= w[2] ? 1 : 2);
            std::memcpy(R.j, v[big]->joints, 4);
            std::memcpy(R.w, v[big]->weights, 4);
            roots.push_back(R);
            ++made;
        }
    }
    part_first.push_back(int(roots.size()));
    const int N = int(roots.size()), P = def.points;
    if (N < 16 || N > 65535 || N * P >= (1 << 22)) { error = def.id + ": too few or too many strands"; return false; }

    // ---- growth -------------------------------------------------------------------
    // The curve a root's hair lies along, before clumps, waves and frizz.
    // A TUFT: the hair of a centimetre of scalp, which does things together.
    auto tuft = [&](const Root& R, float cell) {
        const V3 q = (R.p - C) * (1.0f / cell);
        return uint64_t(int(std::floor(q.x)) + 512) * 73856093ull ^ uint64_t(int(std::floor(q.y)) + 512) * 19349663ull ^
               uint64_t(int(std::floor(q.z)) + 512) * 83492791ull;
    };
    auto strayed = [&](const Root& R) {
        const PartDef& D = def.parts[size_t(R.part)];
        if (D.stray <= 0.0f) return false;
        Rng r(tuft(R, 0.008f) + 71u);
        return r.f() < D.stray * smooth(0.02f, 0.06f, R.p.z - C.z);
    };
    auto grow = [&](const Root& R, uint64_t seed, std::vector<V3>& pts) -> float {
        const PartDef& D = def.parts[size_t(R.part)];
        Rng r(seed);
        // How high on the region: the crown's hair lies over everything else's.
        float lo = 1e9f, hi = -1e9f;
        for (const auto& k : D.region) { lo = (std::min)(lo, k.second); hi = (std::max)(hi, k.second); }
        const float up = D.region.empty() ? 0.5f : smooth(lo, (std::min)(hi, 0.085f), R.y);
        float L = curve_at(D.length, R.phi);
        if (D.top_length > 0.0f) L += (D.top_length - L) * smooth(0.35f, 1.0f, up);
        L *= 1.0f + D.length_var * r.s1();
        // ... lying flatter beside a parting, or the head has two humps.
        const float by_part = D.parted ? 0.35f + 0.65f * smooth(0.0f, 0.035f, std::fabs(R.p.x - C.x - D.part_x)) : 1.0f;
        const float off = 0.0015f + D.volume * by_part * (0.12f + 0.88f * up) * (0.45f + 0.55f * r.f());
        const float side = R.p.x - C.x >= (D.parted ? D.part_x : 0.0f) ? 1.0f : -1.0f;
        const float front = smooth(0.0f, 0.075f, R.p.z - C.z);
        const V3 X = v3(1, 0, 0), Y = v3(0, 1, 0), Z = v3(0, 0, 1);
        // A parting runs from the brow to the crown. Behind it the hair falls
        // back and down from the whorl, sideways only as far as it is round the
        // side -- combed apart all the way down, it bares the nape.
        const float at_back = D.parted ? smooth(0.0f, -0.055f, R.p.z - C.z) : 1.0f;
        const float sd = side + (std::min)((std::max)((R.p.x - C.x) / 0.08f, -1.0f), 1.0f) * at_back - side * at_back;
        const bool away = strayed(R);
        V3 comb = X * (sd * D.comb_side) - Z * (D.comb_back + D.front_back * front) + Z * D.comb_fwd - Y * D.comb_down;
        float fall = D.fall;
        if (away) {
            // Forward off the hairline and down past the eye or the cheekbone.
            Rng rt(tuft(R, 0.008f) + 5u);
            comb = X * (side * (0.25f + 0.9f * rt.f())) + Z * (0.7f + 0.5f * rt.f()) - Y * 0.3f;
            fall *= 0.45f + 0.35f * rt.f();
            L *= 0.6f + 0.35f * rt.f();
        } else if (D.mess > 0.0f) {
            Rng rt(tuft(R, 0.013f) + 29u);
            const float an = D.mess * rt.s1(), cs = std::cos(an), sn = std::sin(an);
            const V3 k = R.n;
            comb = comb * cs + cross(k, comb) * sn + k * (dot(k, comb) * (1.0f - cs));
            fall *= 1.0f + 0.4f * rt.s1();
            L *= 1.0f + 0.12f * rt.s1();
        }
        V3 flat = comb - R.n * dot(comb, R.n);
        V3 dir = norm(R.n * D.lift + norm(flat));
        const int steps = 72;
        const float ds = L / float(steps);
        V3 p = R.p;
        std::vector<V3> fine(size_t(steps) + 1);
        fine[0] = p;
        for (int i = 1; i <= steps; ++i) {
            const float l = ds * float(i);
            const float g = smooth(0.0f, 1.0f, l / fall);
            V3 want = comb * (1.0f - g) - Y * (0.35f + 1.4f * g);
            // Hair that would hang over the face goes round it.
            const V3 rel = p - C;
            if (!away && !D.region.empty() && D.comb_fwd <= 0.0f && rel.z > 0.025f && rel.y < 0.05f && std::fabs(rel.x) < 0.075f)
                want = want + X * (side * 1.6f) - Z * 0.5f;
            dir = norm(dir + (norm(want) - dir) * clamp01(D.turn * ds));
            V3 q = p + dir * ds;
            float gr[3];
            const float qf[3] = {q.x, q.y, q.z};
            const float dist = body.at(qf, gr);
            const float keep = off * smooth(0.0f, 0.03f, l) + 0.0008f;
            if (dist < keep) q = q + v3(gr) * (keep - dist);
            const V3 mv = q - p;
            if (len(mv) > 1e-7f) dir = norm(mv);
            p = p + dir * ds;
            fine[size_t(i)] = p;
        }
        pts.resize(size_t(P));
        for (int i = 0; i < P; ++i) {
            const float s = float(i) * float(steps) / float(P - 1);
            const int a = (std::min)(int(s), steps - 1);
            pts[size_t(i)] = mix(fine[size_t(a)], fine[size_t(a) + 1], s - float(a));
        }
        return L;
    };

    std::vector<V3> pos(size_t(N) * P);
    std::vector<V3> clean(size_t(N) * P);
    // Every strand's own clean curve first: the clumps' centres and the guides
    // are strands like any other.
    parallel(N, [&](int a, int b) {
        std::vector<V3> pts;
        for (int s = a; s < b; ++s) {
            grow(roots[size_t(s)], uint64_t(s) * 31u + 7u, pts);
            std::memcpy(&clean[size_t(s) * P], pts.data(), size_t(P) * sizeof(V3));
        }
    });
    // A strand's shape as the search below sees it: root, middle, tip.
    auto key = [&](int s, V3 k[3]) {
        k[0] = clean[size_t(s) * P] * 1.6f;
        k[1] = clean[size_t(s) * P + size_t(P) / 2];
        k[2] = clean[size_t(s) * P + size_t(P) - 1] * 0.8f;
    };
    auto far2 = [](const V3 a[3], const V3 b[3]) {
        float d = 0.0f;
        for (int i = 0; i < 3; ++i) { const V3 e = a[i] - b[i]; d += dot(e, e); }
        return d;
    };
    // Clumps: the first `clumps` strands of a part are its centres, and a strand
    // belongs to the one whose shape is nearest its own.
    parallel(N, [&](int a, int b) {
        for (int s = a; s < b; ++s) {
            const Root& R = roots[size_t(s)];
            const PartDef& D = def.parts[size_t(R.part)];
            const int first = part_first[size_t(R.part)], n = part_first[size_t(R.part) + 1] - first;
            const int nc = (std::min)(int(D.clumps), n);
            Rng r(uint64_t(s) * 977u + 13u);
            int c = s;
            if (nc > 0) {
                V3 ks[3];
                key(s, ks);
                float best = 1e9f;
                const bool mine = strayed(R);
                for (int k = first; k < first + nc; ++k) {
                    if (strayed(roots[size_t(k)]) != mine) continue;
                    V3 kk[3];
                    key(k, kk);
                    const float d = far2(ks, kk);
                    if (d < best) { best = d; c = k; }
                }
            }
            const bool loner = r.f() < D.fly;
            const float pull = loner ? 0.1f : D.clump * (0.7f + 0.6f * r.f());
            // The lock its clump goes with, whole: the first of the clumps' centres.
            int h = c;
            const int nl = (std::min)(int(D.locks), nc);
            const bool away = strayed(R);
            if (nl > 0 && !away) {
                V3 kc[3];
                key(c, kc);
                float best = 1e9f;
                for (int k = first; k < first + nl; ++k) {
                    if (strayed(roots[size_t(k)])) continue;
                    V3 kk[3];
                    key(k, kk);
                    const float d = far2(kc, kk);
                    if (d < best) { best = d; h = k; }
                }
            }
            const float gather = nl > 0 && !away ? D.lock * (loner ? 0.2f : 1.0f) : 0.0f;
            Rng rc(uint64_t(h) * 131u + 5u);
            // Neighbouring locks wave nearly in step: with a phase each to itself
            // the highlight broke into spots like a hide's.
            const V3 cr = roots[size_t(h)].p - C;
            const float phase = 34.0f * cr.x + 19.0f * cr.y + 29.0f * cr.z + rc.f() * 1.7f + r.s1() * (loner ? 3.0f : (nl > 0 ? 0.18f : 0.4f));
            const float lam = D.wave_len * (0.85f + 0.3f * rc.f());
            const float amp = D.wave * (0.6f + 0.8f * rc.f());
            const V3 fz = v3(r.s1(), r.s1(), r.s1()), fz2 = v3(r.s1(), r.s1(), r.s1());
            const float fk = D.frizz * (loner ? 3.5f : 1.0f);
            // A WAVE BELONGS TO THE LOCK. Where a point is along the lock's own
            // middle says how far that point is moved and which way, so the whole
            // lock bends together. By each strand's own length neighbours crossed
            // one another, and long waves read as crimped fur.
            const V3* mid = &clean[size_t(h) * P];
            float hl[33] = {0.0f};
            for (int i = 1; i < P; ++i) hl[i] = hl[i - 1] + len(mid[i] - mid[i - 1]);
            float l = 0.0f;
            for (int i = 0; i < P; ++i) {
                const float t = float(i) / float(P - 1);
                const V3 own = clean[size_t(s) * P + i], ctr = clean[size_t(c) * P + i];
                if (i > 0) l += len(own - clean[size_t(s) * P + i - 1]);
                V3 p = mix(own, ctr, clamp01(pull) * std::pow(t, 0.8f));
                // Closest two thirds of the way down, and open again at the ends.
                if (gather > 0.0f) p = mix(p, clean[size_t(h) * P + i], gather * smooth(0.05f, 0.65f, t) * (1.0f - 0.35f * smooth(0.7f, 1.0f, t)));
                float at = 0.0f, near2 = 1e9f;
                V3 on = mid[0];
                for (int k = 0; k + 1 < P; ++k) {
                    const V3 e = mid[k + 1] - mid[k];
                    // The last segment runs on, for a strand longer than its lock's.
                    float u = dot(p - mid[k], e) / (std::max)(dot(e, e), 1e-12f);
                    u = (std::max)(u, 0.0f);
                    if (k + 2 < P) u = (std::min)(u, 1.0f);
                    const V3 q = mid[k] + e * u, d = p - q;
                    if (dot(d, d) < near2) { near2 = dot(d, d); at = float(k) + u; on = q; }
                }
                // Its direction, turned smoothly from point to point.
                const int k0 = (std::min)(int(at), P - 2);
                const float ku = clamp01(at - float(k0));
                auto dir_at = [&](int k) { return norm(mid[(std::min)(k + 1, P - 1)] - mid[(std::max)(k - 1, 0)]); };
                const V3 tg = norm(mix(dir_at(k0), dir_at(k0 + 1), ku));
                const float along = hl[k0] + (hl[k0 + 1] - hl[k0]) * (at - float(k0));
                const V3 rad = on - C;
                const V3 b1 = norm(cross(tg, norm(rad))), b2 = cross(b1, tg);
                const float w = amp * smooth(0.0f, 0.05f, l) * (1.0f - D.wave_build * (1.0f - std::pow(t, 1.4f)));
                const float an = 6.2831853f * along / lam + phase;
                p = p + b1 * (w * std::sin(an)) + b2 * (w * D.curl * std::cos(an));
                p = p + (fz * std::sin(5.0f * t + 6.0f * fz2.x) + fz2 * std::sin(11.0f * t + 6.0f * fz.x)) * (fk * t);
                if (i == 0) p = own;
                else {
                    float g[3];
                    const float q[3] = {p.x, p.y, p.z};
                    const float d = body.at(q, g);
                    if (d < 0.0012f) p = p + v3(g) * (0.0012f - d);
                }
                pos[size_t(s) * P + i] = p;
            }
        }
    });

    // ---- random order, so any prefix is the whole head thinned (decision 8) ------
    std::vector<int> order(static_cast<size_t>(N));
    for (int i = 0; i < N; ++i) order[size_t(i)] = i;
    {
        Rng r(20261224);
        for (int i = N - 1; i > 0; --i) std::swap(order[size_t(i)], order[size_t(r.next() % uint32_t(i + 1))]);
    }

    // ---- guides: clean curves, spread over the parts by their share of the hair ---
    std::vector<int> guide;
    std::vector<int> guide_part;
    const int G = (std::min)(def.guides, N / 4);
    for (int i = 0; i < G; ++i) guide.push_back(order[size_t(i)]);
    // A part too small to have been given one still needs three.
    for (size_t pi = 0; pi + 1 < part_first.size(); ++pi) {
        int have = 0;
        for (int g : guide) have += roots[size_t(g)].part == int(pi);
        for (int k = 0; have < 3 && k < part_first[pi + 1] - part_first[pi]; ++k, ++have) guide.push_back(part_first[pi] + k);
    }
    const int NG = int(guide.size());

    // ---- the skinning palette -------------------------------------------------------
    std::map<int, int> pal;
    pal[hj] = 0;
    out.palette.push_back(hj);
    auto joint_of = [&](int j) {
        auto it = pal.find(j);
        if (it != pal.end()) return it->second;
        // No room: it moves with the nearest thing above it that has one.
        if (out.palette.size() >= 16) {
            for (int a = m.joints[size_t(j)].parent; a >= 0; a = m.joints[size_t(a)].parent) {
                const auto up = pal.find(a);
                if (up != pal.end()) return pal[j] = up->second;
            }
            return 0;
        }
        const int k = int(out.palette.size());
        out.palette.push_back(j);
        pal[j] = k;
        return k;
    };
    // The joints that carry the most of it first: a pelt reaches past sixteen.
    {
        std::vector<std::pair<double, int> > load(m.joints.size());
        for (size_t j = 0; j < load.size(); ++j) load[j] = std::make_pair(0.0, int(j));
        for (const Root& R : roots) for (int k = 0; k < 4; ++k) load[R.j[k]].first += R.w[k];
        std::sort(load.rbegin(), load.rend());
        for (const auto& l : load) if (l.first > 0.0) joint_of(l.second);
    }
    auto pack_skin = [&](const Root& R, uint32_t o[2]) {
        o[0] = o[1] = 0;
        for (int k = 0; k < 4; ++k) {
            o[0] |= uint32_t(R.w[k] ? joint_of(R.j[k]) : 0) << (8 * k);
            o[1] |= uint32_t(R.w[k]) << (8 * k);
        }
    };

    out.strands = N;
    out.points = P;
    out.guides = NG;
    out.guide_rest.resize(size_t(NG) * P * 4);
    out.guide_info.resize(size_t(NG) * 2);
    for (int g = 0; g < NG; ++g) {
        const int s = guide[size_t(g)];
        for (int i = 0; i < P; ++i) {
            const V3 p = clean[size_t(s) * P + i];
            float* o = &out.guide_rest[(size_t(g) * P + i) * 4];
            o[0] = p.x; o[1] = p.y; o[2] = p.z;
            o[3] = i + 1 < P ? len(clean[size_t(s) * P + i + 1] - p) : 0.0f;
        }
        pack_skin(roots[size_t(s)], &out.guide_info[size_t(g) * 2]);
    }

    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (const V3& p : pos) {
        const float q[3] = {p.x, p.y, p.z};
        for (int k = 0; k < 3; ++k) { lo[k] = (std::min)(lo[k], q[k]); hi[k] = (std::max)(hi[k], q[k]); }
    }
    out.size = 0.0f;
    for (int k = 0; k < 3; ++k) { out.lo[k] = lo[k]; out.size = (std::max)(out.size, hi[k] - lo[k]); }
    out.size += 1e-4f;
    out.radius = 0.0f;
    for (const V3& p : pos) out.radius = (std::max)(out.radius, len(p - C));

    out.rest.resize(size_t(N) * P * 2);
    out.info.resize(size_t(N) * 4);
    for (int i = 0; i < N; ++i) pack_skin(roots[size_t(order[size_t(i)])], &out.info[size_t(i) * 4 + 2]);
    parallel(N, [&](int a, int b) {
        for (int i = a; i < b; ++i) {
            const int s = order[size_t(i)];
            for (int k = 0; k < P; ++k) {
                const V3 p = pos[size_t(s) * P + k];
                auto q = [&](float v, float l) { return uint32_t(clamp01((v - l) / out.size) * 65535.0f + 0.5f); };
                const float t = float(k) / float(P - 1);
                const float w = 1.0f + (def.tip - 1.0f) * smooth(0.35f, 1.0f, t);
                uint32_t* o = &out.rest[(size_t(i) * P + k) * 2];
                o[0] = q(p.x, out.lo[0]) | q(p.y, out.lo[1]) << 16;
                o[1] = q(p.z, out.lo[2]) | uint32_t(clamp01(w) * 65535.0f + 0.5f) << 16;
            }
            // The three guides of its own part whose rest shape is nearest.
            V3 ks[3];
            key(s, ks);
            float bd[3] = {1e9f, 1e9f, 1e9f};
            int bi[3] = {0, 0, 0};
            for (int g = 0; g < NG; ++g) {
                if (roots[size_t(guide[size_t(g)])].part != roots[size_t(s)].part) continue;
                V3 kg[3];
                key(guide[size_t(g)], kg);
                float d = far2(ks, kg);
                // Across a pelt the nearest guide may be on the other leg, or past
                // a joint: one skinned as this strand is, first.
                if (def.pelt) {
                    const Root &a = roots[size_t(s)], &b = roots[size_t(guide[size_t(g)])];
                    float same = 0.0f;
                    for (int x = 0; x < 4; ++x)
                        for (int y = 0; y < 4; ++y)
                            if (a.j[x] == b.j[y] && a.w[x] && b.w[y]) same += float((std::min)(a.w[x], b.w[y])) / 255.0f;
                    d += 0.02f * (1.0f - same) * (1.0f - same);
                }
                if (d >= bd[2]) continue;
                int at = 2;
                while (at > 0 && d < bd[at - 1]) { bd[at] = bd[at - 1]; bi[at] = bi[at - 1]; --at; }
                bd[at] = d;
                bi[at] = g;
            }
            float w[3], sum = 0.0f;
            for (int k = 0; k < 3; ++k) { w[k] = 1.0f / (bd[k] + 2e-5f); sum += w[k]; }
            const uint32_t w0 = uint32_t(w[0] / sum * 255.0f + 0.5f), w1 = uint32_t(w[1] / sum * 255.0f + 0.5f);
            uint32_t* o = &out.info[size_t(i) * 4];
            o[0] = uint32_t(bi[0]) | uint32_t(bi[1]) << 16;
            o[1] = uint32_t(bi[2]) | w0 << 16 | (std::min)(w1, 255u - w0) << 24;
        }
    });

    groom_optics(def, out);
    out.build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    double total = 0.0;
    for (int s = 0; s < N; ++s)
        for (int i = 1; i < P; ++i) total += double(len(pos[size_t(s) * P + i] - pos[size_t(s) * P + i - 1]));
    char b[320];
    std::snprintf(b, sizeof b, "%s: %d strands of %d points, %d guides, %zu joints, mean length %.1f cm, radius %.2f m; "
                               "a hair passes on %.2f %.2f %.2f and sends back %.3f %.3f %.3f; grown in %.0f ms",
                  def.id.c_str(), N, P, NG, out.palette.size(), 100.0 * total / N, out.radius, out.a_f[0], out.a_f[1],
                  out.a_f[2], out.a_b[0], out.a_b[1], out.a_b[2], out.build_ms);
    out.note = b;
    return true;
}

}  // namespace hair
}  // namespace engine

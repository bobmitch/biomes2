#include "engine/character/bird.h"

#include "engine/character/proc_body.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace engine {

using namespace proc;

namespace {

// Feather rows a metre: what the shader's scallop pattern is counted in.
const float kBodyRows = 26.0f, kWingRows = 16.0f, kBars = 26.0f;

// Packed classes (character.hlsl): skin, hoof (keratin), eye, feather.
const uint32_t kSkin = 1u, kKeratin = 3u, kEye = 4u;

void read_rgb(const jsonlite::Value& v, const char* key, float out[3]) {
    if (!v.has(key)) return;
    const std::string s = v.string(key);
    if (s.size() != 7 || s[0] != '#') throw std::runtime_error(std::string("body.") + key + " is #rrggbb");
    for (int k = 0; k < 3; ++k) out[k] = float(std::stoi(s.substr(size_t(1 + 2 * k), 2), nullptr, 16)) / 255.0f;
}

}  // namespace

bool load_bird_body(const char* path, BirdBody& b, float& scale, std::string& error) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.has("scale")) scale = float(root.number("scale"));
        if (!(scale > 0.1f && scale < 10.0f)) throw std::runtime_error("scale is in (0.1, 10)");
        if (!root.has("body")) return true;
        const jsonlite::Value& v = root.at("body");
        struct N { const char* k; float* p; float lo, hi; };
        const N nums[] = {{"span", &b.span, 0.5f, 6.0f},   {"length", &b.length, 0.2f, 3.0f},
                          {"body_r", &b.body_r, 0.03f, 0.5f}, {"head_r", &b.head_r, 0.01f, 0.3f},
                          {"beak", &b.beak, 0.01f, 0.3f},   {"tail", &b.tail, 0.05f, 1.5f},
                          {"tail_w", &b.tail_w, 0.05f, 1.5f}, {"leg", &b.leg, 0.1f, 1.5f},
                          {"chord", &b.chord, 0.1f, 1.5f}};
        for (const N& n : nums)
            if (v.has(n.k)) {
                *n.p = float(v.number(n.k));
                if (!(*n.p >= n.lo && *n.p <= n.hi))
                    throw std::runtime_error(std::string("body.") + n.k + " is out of range");
            }
        if (v.has("primaries")) {
            b.primaries = int(v.number("primaries"));
            if (b.primaries < 3 || b.primaries > 10) throw std::runtime_error("body.primaries is 3..10");
        }
        if (v.has("colours")) {
            const jsonlite::Value& c = v.at("colours");
            read_rgb(c, "body", b.body_c);
            read_rgb(c, "nape", b.nape);
            read_rgb(c, "flight", b.flight);
            read_rgb(c, "bar", b.bar);
            read_rgb(c, "tail", b.tail_c);
            read_rgb(c, "legs", b.legs_c);
            read_rgb(c, "cere", b.cere);
            read_rgb(c, "beak", b.beak_c);
            read_rgb(c, "talon", b.talon);
            read_rgb(c, "eye", b.eye);
        }
    } catch (const std::exception& ex) {
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    return true;
}

// ---- the body -------------------------------------------------------------------

void build_bird(const BirdBody& b, CharacterModel& out, BirdRig& rig) {
    out = CharacterModel();
    Builder B(out);
    const V3 X = v3(1, 0, 0), Y = v3(0, 1, 0), Z = v3(0, 0, 1);
    const float py = b.leg + 0.02f;          // the pelvis, standing
    const float half = 0.5f * b.span;
    // Along the body (z, +forward): the tail's end, the rump, the pelvis,
    // the chest, the neck, the head; the beak's tip is `length` from the
    // tail's end.
    const float z_tail_end = -0.5f * b.length + 0.04f;
    const float z_rump = z_tail_end + b.tail;
    const float z_head = z_tail_end + b.length - b.beak - b.head_r * 1.2f;

    // ---- the skeleton ------------------------------------------------------------
    const int root = B.joint("root", -1, v3(0, 0, 0));
    const int pelvis = B.joint("pelvis", root, v3(0, py, z_rump + 0.12f));
    const int chest = B.joint("chest", pelvis, v3(0, py + 0.02f, z_rump + 0.30f));
    const V3 pn = v3(0, py + 0.06f, z_head - 0.08f);
    const int neck = B.joint("neck", chest, pn);
    const V3 ph = v3(0, py + 0.10f, z_head);
    const int head = B.joint("head", neck, ph);
    const V3 pj = ph + v3(0, -0.018f, b.head_r * 1.0f);
    const int jaw = B.joint("jaw", head, pj);
    const int tail = B.joint("tail", pelvis, v3(0, py + 0.01f, z_rump));
    int wing[2][3];
    V3 wp[2][3];
    for (int s = 0; s < 2; ++s) {
        const float sx = s == 0 ? 1.0f : -1.0f;
        const float zc = z_rump + 0.33f;
        wp[s][0] = v3(sx * b.body_r * 0.7f, py + 0.06f, zc);
        wp[s][1] = v3(sx * half * 0.31f, py + 0.06f, zc - 0.02f);
        wp[s][2] = v3(sx * half * 0.55f, py + 0.06f, zc - 0.01f);
        static const char* kNames[2][3] = {{"shoulder_l", "elbow_l", "wrist_l"}, {"shoulder_r", "elbow_r", "wrist_r"}};
        int parent = chest;
        for (int k = 0; k < 3; ++k) {
            wing[s][k] = B.joint(kNames[s][k], parent, wp[s][k]);
            parent = wing[s][k];
        }
    }
    int leg[2][3];
    V3 lp[2][3];
    for (int s = 0; s < 2; ++s) {
        const float sx = s == 0 ? 1.0f : -1.0f;
        lp[s][0] = v3(sx * 0.06f, py - 0.02f, z_rump + 0.16f);
        lp[s][1] = v3(sx * 0.065f, b.leg * 0.45f, z_rump + 0.19f);
        lp[s][2] = v3(sx * 0.065f, 0.025f, z_rump + 0.21f);
        static const char* kNames[2][3] = {{"hip_l", "ankle_l", "foot_l"}, {"hip_r", "ankle_r", "foot_r"}};
        int parent = pelvis;
        for (int k = 0; k < 3; ++k) {
            leg[s][k] = B.joint(kNames[s][k], parent, lp[s][k]);
            parent = leg[s][k];
        }
    }
    rig.root = root; rig.pelvis = pelvis; rig.chest = chest; rig.neck = neck; rig.head = head; rig.jaw = jaw;
    rig.tail = tail;
    for (int s = 0; s < 2; ++s)
        for (int k = 0; k < 3; ++k) { rig.wing[s][k] = wing[s][k]; rig.leg[s][k] = leg[s][k]; }
    rig.pelvis_y = py;

    auto feather = [&](const float rgb[3], float rows, float bars) {
        Builder::Look lk;
        lk.cls = kBirdFeather;
        std::memcpy(lk.rgb, rgb, sizeof lk.rgb);
        lk.u = rows;
        lk.v = bars;
        return lk;
    };

    // ---- the body: rump to neck, along +z ---------------------------------------------
    {
        struct K { float z, y, rx, ry; };
        const float r = b.body_r;
        const K ks[] = {{z_rump - 0.03f, py + 0.02f, r * 0.30f, r * 0.25f},
                        {z_rump + 0.05f, py + 0.00f, r * 0.62f, r * 0.62f},
                        {z_rump + 0.15f, py - 0.01f, r * 0.90f, r * 0.92f},
                        {z_rump + 0.26f, py + 0.00f, r * 1.00f, r * 1.00f},
                        {z_rump + 0.35f, py + 0.02f, r * 0.92f, r * 0.95f},
                        {z_head - 0.13f, py + 0.05f, r * 0.62f, r * 0.68f},
                        {z_head - 0.05f, py + 0.08f, b.head_r * 1.05f, b.head_r * 1.15f}};
        const int nk = int(sizeof ks / sizeof ks[0]);
        std::vector<Builder::Ring> rings;
        for (int i = 0; i < nk; ++i) {
            Builder::Ring rg;
            rg.c = v3(0, ks[i].y, ks[i].z);
            const V3 d = norm(v3(0, ks[std::min(i + 1, nk - 1)].y - ks[std::max(i - 1, 0)].y,
                                 ks[std::min(i + 1, nk - 1)].z - ks[std::max(i - 1, 0)].z));
            Builder::frame(d, X, rg.u, rg.v);
            rg.ru = ks[i].rx;
            rg.rv = ks[i].ry;
            const float z = ks[i].z;
            if (z < z_rump + 0.12f) { rg.j0 = tail; rg.j1 = pelvis; rg.w1 = smooth(z_rump - 0.03f, z_rump + 0.12f, z); }
            else if (z < z_rump + 0.30f) { rg.j0 = pelvis; rg.j1 = chest; rg.w1 = smooth(z_rump + 0.12f, z_rump + 0.30f, z); }
            else { rg.j0 = chest; rg.j1 = neck; rg.w1 = smooth(z_rump + 0.30f, z_head - 0.05f, z); }
            rings.push_back(rg);
        }
        B.tube(rings, 20, [&](int i, float, float sa, V3 p) {
            // Golden over the nape, darker brown below, a little paler
            // under the breast.
            const float nape = smooth(z_head - 0.20f, z_head - 0.06f, ks[i].z) * smooth(-0.3f, 0.5f, sa);
            float rgb[3];
            mix3(b.body_c, b.nape, nape, rgb);
            Builder::Look lk = feather(rgb, (p.z - z_tail_end) * kBodyRows, -1.0f);
            lk.push = 1.0f + 0.035f * (vnoise(p * 30.0f) - 0.5f);
            return lk;
        }, true, false);
    }

    // ---- the head: neck to the face, then the beak and the eyes -------------------------
    {
        std::vector<Builder::Ring> rings;
        const int n = 8;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1);
            Builder::Ring rg;
            const float z = lerpf(z_head - 0.07f, z_head + b.head_r * 1.15f, t);
            rg.c = v3(0, ph.y - 0.004f * t, z);
            Builder::frame(Z, X, rg.u, rg.v);
            const float round = std::pow(std::sin(kPi * (0.08f + 0.84f * t)), 0.35f);
            rg.ru = b.head_r * lerpf(1.02f, 0.80f, t) * (t < 0.5f ? 1.0f : round);
            rg.rv = b.head_r * lerpf(1.15f, 0.85f, t) * (t < 0.5f ? 1.0f : round);
            rg.j0 = neck; rg.j1 = head; rg.w1 = smooth(0.0f, 0.35f, t);
            rings.push_back(rg);
        }
        B.tube(rings, 16, [&](int i, float, float sa, V3 p) {
            const float t = float(i) / 7.0f;
            // The crown and nape gold, the face behind the beak darker.
            const float g = smooth(0.85f, 0.2f, t) * smooth(-0.6f, 0.4f, sa) + 0.25f * smooth(0.2f, 0.9f, sa);
            float rgb[3];
            mix3(b.body_c, b.nape, clamp01(g), rgb);
            return feather(rgb, (p.z - z_tail_end) * kBodyRows * 1.6f, -1.0f);
        }, false, true);

        // The upper mandible: from the cere, hooked down at its tip.
        const V3 b0 = v3(0, ph.y - 0.004f, z_head + b.head_r * 0.80f);
        std::vector<Builder::Ring> br;
        const int nb = 9;
        std::vector<V3> path(nb);
        for (int i = 0; i < nb; ++i) {
            const float t = float(i) / float(nb - 1);
            path[size_t(i)] = b0 + v3(0, -0.45f * b.beak * t * t * t + 0.05f * b.beak * t, b.beak * (t - 0.25f * t * t * t));
        }
        for (int i = 0; i < nb; ++i) {
            const float t = float(i) / float(nb - 1);
            Builder::Ring rg;
            rg.c = path[size_t(i)];
            const V3 d = norm(path[size_t(std::min(i + 1, nb - 1))] - path[size_t(std::max(i - 1, 0))]);
            Builder::frame(d, X, rg.u, rg.v);
            const float rr = b.head_r * 0.42f * lerpf(1.0f, 0.12f, t);
            rg.ru = rr * 0.75f;
            rg.rv = rr;
            rg.j0 = rg.j1 = head;
            br.push_back(rg);
        }
        B.tube(br, 10, [&](int i, float, float, V3) {
            Builder::Look lk;
            const bool cere = i < 3;
            lk.cls = cere ? kSkin : kKeratin;
            std::memcpy(lk.rgb, cere ? b.cere : b.beak_c, sizeof lk.rgb);
            return lk;
        }, false, true);
        // The lower mandible, on the jaw: what opens when it speaks.
        std::vector<Builder::Ring> lr;
        for (int i = 0; i < 5; ++i) {
            const float t = float(i) / 4.0f;
            Builder::Ring rg;
            rg.c = pj + v3(0, -0.006f * t, b.beak * 0.62f * t);
            Builder::frame(Z, X, rg.u, rg.v);
            const float rr = b.head_r * 0.30f * lerpf(1.0f, 0.2f, t);
            rg.ru = rr * 0.8f;
            rg.rv = rr * 0.55f;
            rg.j0 = rg.j1 = jaw;
            lr.push_back(rg);
        }
        B.tube(lr, 8, [&](int, float, float, V3) {
            Builder::Look lk;
            lk.cls = kKeratin;
            std::memcpy(lk.rgb, b.beak_c, sizeof lk.rgb);
            return lk;
        }, true, true);
        // The eyes: either side, under a brow, a golden-brown iris.
        for (int s = 0; s < 2; ++s) {
            const float sx = s == 0 ? 1.0f : -1.0f;
            const V3 c = ph + v3(sx * b.head_r * 0.80f, b.head_r * 0.18f, b.head_r * 0.45f);
            const float er = b.head_r * 0.24f;
            std::vector<Builder::Ring> er_rings;
            for (int i = 0; i < 5; ++i) {
                const float a = kPi * (0.08f + 0.84f * float(i) / 4.0f);
                Builder::Ring rg;
                rg.c = c + X * (sx * -std::cos(a) * er * 0.6f);
                Builder::frame(X * sx, Z, rg.u, rg.v);
                rg.ru = rg.rv = std::sin(a) * er;
                rg.j0 = rg.j1 = head;
                er_rings.push_back(rg);
            }
            B.tube(er_rings, 10, [&](int, float, float, V3) {
                Builder::Look lk;
                lk.cls = kEye;
                std::memcpy(lk.rgb, b.eye, sizeof lk.rgb);
                return lk;
            }, true, true);
        }
    }

    // ---- the wings: a flattened, skinned surface out to the hand, then the
    // fingered primaries -------------------------------------------------------------
    for (int s = 0; s < 2; ++s) {
        const float sx = s == 0 ? 1.0f : -1.0f;
        const V3 out_d = X * sx;
        const float lead = wp[s][0].z + 0.04f;        // the leading edge's z
        struct K { float x, chord, thick; int j0, j1; float w1; };
        const float xe = std::fabs(wp[s][1].x), xw = std::fabs(wp[s][2].x), xh = half * 0.80f;
        const K ks[] = {{b.body_r * 0.35f, b.chord * 0.75f, 0.030f, chest, wing[s][0], 0.6f},
                        {std::fabs(wp[s][0].x) + 0.03f, b.chord * 0.85f, 0.028f, wing[s][0], wing[s][0], 0.0f},
                        {xe * 0.7f, b.chord * 0.92f, 0.024f, wing[s][0], wing[s][1], 0.2f},
                        {xe, b.chord * 0.95f, 0.022f, wing[s][0], wing[s][1], 0.5f},
                        {lerpf(xe, xw, 0.5f), b.chord * 1.0f, 0.020f, wing[s][1], wing[s][1], 0.0f},
                        {xw, b.chord * 1.0f, 0.018f, wing[s][1], wing[s][2], 0.5f},
                        {lerpf(xw, xh, 0.55f), b.chord * 0.92f, 0.014f, wing[s][2], wing[s][2], 0.0f},
                        {xh, b.chord * 0.78f, 0.010f, wing[s][2], wing[s][2], 0.0f}};
        const int nk = int(sizeof ks / sizeof ks[0]);
        std::vector<Builder::Ring> rings;
        for (int i = 0; i < nk; ++i) {
            Builder::Ring rg;
            // The bone runs near the leading edge; the feathers trail behind.
            rg.c = v3(sx * ks[i].x, wp[s][0].y - 0.004f * float(i), lead - 0.5f * ks[i].chord);
            Builder::frame(out_d, Z, rg.u, rg.v);
            rg.ru = 0.5f * ks[i].chord;
            rg.rv = ks[i].thick;
            rg.j0 = ks[i].j0; rg.j1 = ks[i].j1; rg.w1 = ks[i].w1;
            rings.push_back(rg);
        }
        B.tube(rings, 18, [&](int i, float ca, float, V3 p) {
            // ca is the place along the chord: +1 the leading edge, -1 the
            // trailing. Coverts in rows over the front, the flight
            // feathers (dark, barred grey) over the back, the line between
            // them wavering a little.
            const float back = smooth(0.15f, -0.35f, ca + 0.08f * (vnoise(p * 17.0f) - 0.5f));
            float rgb[3];
            mix3(b.body_c, b.flight, back, rgb);
            if (i <= 1) mix3(rgb, b.body_c, 0.5f, rgb);
            Builder::Look lk = back > 0.5f ? feather(rgb, std::fabs(p.x) * 22.0f, (lead - p.z) * kBars)
                                           : feather(rgb, (p.z - (lead - b.chord)) * kWingRows, -1.0f);
            return lk;
        }, false, true);

        // The primaries: fingers fanned from the hand, their tips spread.
        const int np = b.primaries;
        for (int f = 0; f < np; ++f) {
            const float k = float(f) / float(np - 1);
            const float ang = (6.0f + 52.0f * k) * kPi / 180.0f;     // back from straight out
            const V3 d = norm(out_d * std::cos(ang) - Z * std::sin(ang) + Y * 0.02f);
            const float len = (half - xh) * lerpf(1.35f, 1.05f, k) + 0.06f;
            const V3 base = v3(sx * (xh - 0.10f), wp[s][0].y - 0.03f + 0.002f * float(f),
                               lead - 0.03f - k * ks[nk - 1].chord * 0.85f);
            std::vector<Builder::Ring> fr;
            const int nr = 6;
            for (int i = 0; i < nr; ++i) {
                const float t = float(i) / float(nr - 1);
                Builder::Ring rg;
                // A slight upward curl at the tip, as a soaring eagle's.
                rg.c = base + d * (len * t) + Y * (0.04f * t * t);
                Builder::frame(d, Y, rg.u, rg.v);
                rg.ru = 0.005f;
                rg.rv = 0.032f * lerpf(1.0f, 0.55f, t * t) * (t > 0.92f ? 0.6f : 1.0f);
                rg.j0 = rg.j1 = wing[s][2];
                fr.push_back(rg);
            }
            B.tube(fr, 8, [&](int, float, float, V3 p) {
                return feather(b.flight, 0.5f, std::sqrt(dot(p - base, p - base)) * kBars);
            }, true, true);
        }
    }

    // ---- the tail: a fan behind the rump ----------------------------------------------
    {
        std::vector<Builder::Ring> rings;
        const int n = 7;
        const V3 d = v3(0, -0.04f, -1.0f);
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1);
            Builder::Ring rg;
            rg.c = v3(0, py + 0.02f - 0.03f * t, z_rump + 0.02f - (b.tail + 0.02f) * t);
            Builder::frame(norm(d), X, rg.u, rg.v);
            rg.ru = lerpf(b.body_r * 0.35f, 0.5f * b.tail_w, std::sqrt(t)) * (t > 0.85f ? lerpf(1.0f, 0.85f, (t - 0.85f) / 0.15f) : 1.0f);
            rg.rv = lerpf(0.03f, 0.008f, t);
            rg.j0 = pelvis; rg.j1 = tail; rg.w1 = smooth(0.0f, 0.25f, t);
            rings.push_back(rg);
        }
        B.tube(rings, 14, [&](int, float, float, V3 p) {
            return feather(b.tail_c, std::fabs(p.x) * 24.0f, (z_rump - p.z) * kBars * 0.8f);
        }, false, true);
    }

    // ---- the legs: feathered to the toes, then yellow toes and black talons --------------
    for (int s = 0; s < 2; ++s) {
        std::vector<Builder::Ring> rings;
        const float rad[3] = {0.055f, 0.034f, 0.022f};
        for (int k = 0; k < 2; ++k)
            for (int i = 0; i < 4; ++i) {
                if (k > 0 && i == 0) continue;
                const float t = float(i) / 3.0f;
                Builder::Ring rg;
                rg.c = lp[s][k] + (lp[s][k + 1] - lp[s][k]) * t;
                Builder::frame(norm(lp[s][k + 1] - lp[s][k]), Z, rg.u, rg.v);
                rg.ru = rg.rv = lerpf(rad[k], rad[k + 1], t) * (k == 0 ? 1.0f + 0.25f * std::sin(kPi * t) : 1.0f);
                if (k == 0 && i == 0) rg.c = rg.c + v3(0, 0.04f, 0);
                rg.j0 = k == 0 ? pelvis : leg[s][0];
                rg.j1 = leg[s][k];
                rg.w1 = k == 0 ? smooth(0.0f, 0.3f, t) : 1.0f;
                if (k == 1) { rg.j0 = leg[s][1]; rg.j1 = leg[s][1]; rg.w1 = 0.0f; }
                rings.push_back(rg);
            }
        B.tube(rings, 10, [&](int, float, float, V3 p) {
            return feather(b.legs_c, p.y * 40.0f, -1.0f);
        }, false, true);
        // Toes: three forward, one back, each a yellow tube ending in a talon.
        const float toe_ang[4] = {-0.45f, 0.0f, 0.45f, kPi};
        for (int t = 0; t < 4; ++t) {
            const float a = toe_ang[t];
            const V3 d = norm(v3(std::sin(a) * (s == 0 ? 1.0f : -1.0f), 0.0f, std::cos(a)));
            const float len = t == 3 ? 0.045f : 0.065f;
            std::vector<Builder::Ring> tr;
            for (int i = 0; i < 4; ++i) {
                const float u = float(i) / 3.0f;
                Builder::Ring rg;
                rg.c = lp[s][2] + d * (len * u) + v3(0, -0.012f * u, 0);
                Builder::frame(d, Y, rg.u, rg.v);
                rg.ru = rg.rv = 0.011f * lerpf(1.0f, 0.75f, u);
                rg.j0 = rg.j1 = leg[s][2];
                tr.push_back(rg);
            }
            B.tube(tr, 6, [&](int, float, float, V3) {
                Builder::Look lk;
                lk.cls = kSkin;
                std::memcpy(lk.rgb, b.cere, sizeof lk.rgb);
                return lk;
            }, false, false);
            std::vector<Builder::Ring> cr;
            const V3 c0 = lp[s][2] + d * len + v3(0, -0.012f, 0);
            for (int i = 0; i < 4; ++i) {
                const float u = float(i) / 3.0f;
                Builder::Ring rg;
                rg.c = c0 + d * (0.022f * u) + v3(0, -0.016f * u * u, 0);
                Builder::frame(norm(d + v3(0, -0.6f * u, 0)), Y, rg.u, rg.v);
                rg.ru = rg.rv = 0.0085f * lerpf(1.0f, 0.15f, u);
                rg.j0 = rg.j1 = leg[s][2];
                cr.push_back(rg);
            }
            B.tube(cr, 6, [&](int, float, float, V3) {
                Builder::Look lk;
                lk.cls = kKeratin;
                std::memcpy(lk.rgb, b.talon, sizeof lk.rgb);
                return lk;
            }, false, true);
        }
    }

    B.normals();
    float top = 0.0f;
    for (const CharacterVertex& v : out.vertices) top = std::max(top, v.pos[1]);
    out.height = top;
    rig.height = top;
    CharacterMaterial mat;
    mat.name = "procedural";
    out.materials.push_back(mat);
}

// ---- the animator ---------------------------------------------------------------

const char* BirdAnimator::pose_name(int p) {
    static const char* kNames[kPoses] = {"perch", "soar", "flap", "glide", "flare", "takeoff"};
    return p >= 0 && p < kPoses ? kNames[p] : "?";
}

int BirdAnimator::pose_from(const std::string& name) {
    for (int p = 0; p < kPoses; ++p)
        if (name == pose_name(p)) return p;
    return -1;
}

void BirdAnimator::bind(const CharacterModel* m, const BirdRig& rig) {
    model_ = m;
    rig_ = rig;
    pelvis_y_ = rig.pelvis_y;
    const size_t n = m ? m->joints.size() : 0;
    local_q_.assign(n * 4, 0.0f);
    for (size_t j = 0; j < n; ++j) local_q_[j * 4 + 3] = 1.0f;
    global_m_.assign(n * 12, 0.0f);
    update(0.0f, pose_, false);
}

void BirdAnimator::snap(int pose) {
    if (pose < 0 || pose >= kPoses) return;
    pose_ = pose;
    pose_t_ = 0.0f;
    for (int p = 0; p < kPoses; ++p) w_[p] = p == pose ? 1.0f : 0.0f;
}

// A pose as angles (radians) about the model's axes; the wing's are the
// LEFT wing's, mirrored for the right. Signs, with every bind the identity:
// +x tips what points forward DOWN and what points back UP; +z lifts the
// left wing; +y swings the left wing BACK.
BirdAnimator::Params BirdAnimator::pose_params(int pose) const {
    Params p;
    p.chord = 1.0f;
    const float ph = flap_;
    switch (pose) {
        case kPerch: {
            // Upright on its feet, the wings folded along its sides.
            p.body_pitch = -0.80f;
            // Tipped up about the pelvis with the legs turned back under it,
            // the feet come up 3.3 cm (model metres): down again, so the
            // talons are on the ground (--guide-test F measures it).
            p.root_y = -0.033f;
            p.hip_x = 0.80f;            // the legs back under it
            p.ankle_x = -0.10f;
            p.foot_x = 0.10f;
            p.neck_x = 0.55f;           // the head level again
            p.head_x = 0.25f;
            p.tail_x = -0.25f;
            // FOLDED: the wing's chord rolled UP first (twist, leading edge
            // on top) so the wing lies flat against the flank, then swept
            // back along the body -- swept without the roll, the chord stood
            // out sideways like a cape. The forearm and the hand fold within
            // the wing's own plane (about its normal, local y).
            p.sh_x = -1.35f; p.sh_y = 1.35f; p.sh_z = -0.50f;
            p.el_y = -2.75f; p.el_z = 0.0f;
            p.wr_y = 2.75f; p.wr_z = 0.0f;
            p.chord = 0.32f;
            break;
        }
        case kSoar: {
            p.body_pitch = 0.04f;
            p.hip_x = 1.35f; p.ankle_x = 0.75f; p.foot_x = 0.5f;   // the feet tucked under the tail
            p.sh_z = 0.15f; p.sh_y = -0.05f; p.wr_z = 0.05f;
            p.neck_x = 0.08f;
            break;
        }
        case kGlide: {
            p.body_pitch = 0.10f;
            p.hip_x = 1.35f; p.ankle_x = 0.75f; p.foot_x = 0.5f;
            p.sh_z = 0.02f; p.sh_y = 0.38f; p.el_y = -0.15f; p.wr_y = 0.30f; p.wr_z = -0.10f;
            p.neck_x = 0.10f;
            break;
        }
        case kFlap:
        case kTakeoff: {
            // A downstroke over 55% of the beat, wings straight and twisted
            // leading edge down; the upstroke folds the hand back and up.
            const bool to = pose == kTakeoff;
            const float amp = to ? 1.25f : 1.0f;
            const float down = ph < 0.55f ? ph / 0.55f : 1.0f - (ph - 0.55f) / 0.45f;   // 0 top, 1 bottom
            const float e = 0.5f - 0.5f * std::cos(kPi * down);
            const bool up = ph >= 0.55f;
            p.sh_z = amp * lerpf(0.80f, -0.55f, e);
            p.sh_x = up ? 0.20f : -0.12f;
            p.sh_y = up ? 0.20f : -0.08f;
            const float fold = up ? std::sin(kPi * (ph - 0.55f) / 0.45f) : 0.0f;
            p.el_y = -0.45f * fold;
            p.wr_y = 0.75f * fold;
            p.wr_z = -0.25f * fold + 0.10f * (1.0f - e);
            p.tail_x = to ? -0.35f : -0.05f;
            p.body_pitch = to ? -0.55f : 0.0f;
            p.hip_x = to ? 0.35f : 1.30f;
            p.ankle_x = to ? 0.10f : 0.70f;
            p.foot_x = to ? 0.0f : 0.5f;
            p.neck_x = to ? 0.40f : 0.05f;
            p.root_y = 0.025f * std::sin(2.0f * kPi * ph) * amp;
            break;
        }
        case kFlare: {
            // Braking to land: the body up, the wings forward and raised and
            // twisted leading edge UP, the tail fanned down, the feet out.
            p.body_pitch = -1.05f;
            p.sh_y = -0.40f; p.sh_z = 0.55f; p.sh_x = -0.55f;
            p.el_y = 0.10f; p.wr_y = 0.15f; p.wr_z = 0.25f;
            p.tail_x = -0.55f;
            p.hip_x = 0.20f; p.ankle_x = 0.35f; p.foot_x = -0.3f;
            p.neck_x = 0.70f; p.head_x = 0.30f;
            break;
        }
        default: break;
    }
    return p;
}

void BirdAnimator::update(float dt, int pose, bool talking) {
    if (!model_) return;
    dt = dt > 0.0f ? (dt < 0.25f ? dt : 0.25f) : 0.0f;
    clock_ += dt;
    if (pose >= 0 && pose < kPoses && pose != pose_) { pose_ = pose; pose_t_ = 0.0f; }
    pose_t_ += dt;
    // The cross-fade: a third of a second, a little quicker into a flare.
    const float rate = pose_ == kFlare ? 5.0f : 3.2f;
    float sum = 0.0f;
    for (int p = 0; p < kPoses; ++p) {
        const float target = p == pose_ ? 1.0f : 0.0f;
        w_[p] += (target - w_[p]) * clamp01(dt * rate);
        sum += w_[p];
    }
    if (sum > 1e-4f) for (float& w : w_) w /= sum;
    // The beat runs while any flapping pose has weight; a takeoff beats
    // faster and harder.
    const float hz = flap_hz_ * (1.0f + 0.3f * w_[kTakeoff]);
    if (w_[kFlap] + w_[kTakeoff] > 0.01f) {
        flap_ += hz * dt;
        flap_ -= std::floor(flap_);
    }

    Params P;
    for (int p = 0; p < kPoses; ++p) {
        if (w_[p] < 1e-4f) continue;
        const Params q = pose_params(p);
        const float w = w_[p];
        P.body_pitch += w * q.body_pitch; P.root_y += w * q.root_y;
        P.sh_x += w * q.sh_x; P.sh_y += w * q.sh_y; P.sh_z += w * q.sh_z;
        P.el_y += w * q.el_y; P.el_z += w * q.el_z; P.wr_y += w * q.wr_y; P.wr_z += w * q.wr_z;
        P.tail_x += w * q.tail_x; P.hip_x += w * q.hip_x; P.ankle_x += w * q.ankle_x; P.foot_x += w * q.foot_x;
        P.neck_x += w * q.neck_x; P.head_x += w * q.head_x;
        P.chord += w * q.chord;
    }
    chord_s_ = P.chord > 0.05f ? P.chord : 0.05f;
    // A takeoff crouches first, for a quarter of a second.
    if (pose_ == kTakeoff && pose_t_ < 0.35f) {
        const float c = std::sin(kPi * pose_t_ / 0.35f);
        P.root_y -= 0.08f * c;
        P.ankle_x += 0.5f * c;
        P.hip_x -= 0.3f * c;
    }

    // Perched, the head turns in quick steps and holds (an eagle looks about
    // by turning its head, not its eyes), and talking it faces front.
    const float perch = w_[kPerch];
    look_next_ -= dt;
    if (look_next_ <= 0.0f) {
        const float r = vnoise(v3(clock_ * 3.1f, 0.5f, 1.7f));
        head_yaw_to_ = talking ? 0.0f : (r - 0.5f) * 1.6f;
        look_next_ = 1.2f + 2.0f * vnoise(v3(clock_ * 1.7f, 4.2f, 0.3f));
    }
    if (talking) head_yaw_to_ = 0.0f;
    head_yaw_now_ += (head_yaw_to_ * perch - head_yaw_now_) * clamp01(dt * 12.0f);
    // The beak works on each word: about four syllables a second, the jaw
    // dropping and closing, the head nodding a little with it.
    float jaw_t = 0.0f, nod = 0.0f;
    if (talking) {
        talk_t_ += dt;
        const float syl = std::fabs(std::sin(talk_t_ * kPi * 4.2f)) * (0.6f + 0.4f * vnoise(v3(talk_t_ * 2.0f, 0, 0)));
        jaw_t = 0.32f * syl;
        nod = 0.06f * std::sin(talk_t_ * kPi * 2.1f);
    }
    jaw_now_ += (jaw_t - jaw_now_) * clamp01(dt * 25.0f);

    for (size_t j = 0; j < model_->joints.size(); ++j) {
        local_q_[j * 4 + 0] = local_q_[j * 4 + 1] = local_q_[j * 4 + 2] = 0.0f;
        local_q_[j * 4 + 3] = 1.0f;
    }
    float q[4], a[4], bq[4], c[4];
    auto set = [&](int j, const float r[4]) { std::memcpy(&local_q_[size_t(j) * 4], r, sizeof(float) * 4); };
    root_off_[0] = root_off_[2] = 0.0f;
    root_off_[1] = P.root_y;
    qaxis(1, 0, 0, P.body_pitch, q);
    set(rig_.pelvis, q);
    qaxis(1, 0, 0, P.tail_x, q);
    set(rig_.tail, q);
    qaxis(1, 0, 0, P.neck_x + nod, q);
    set(rig_.neck, q);
    qaxis(0, 1, 0, head_yaw_now_, a);
    qaxis(1, 0, 0, P.head_x, bq);
    qmul(a, bq, q);
    set(rig_.head, q);
    qaxis(1, 0, 0, jaw_now_, q);
    set(rig_.jaw, q);
    for (int s = 0; s < 2; ++s) {
        const float m = s == 0 ? 1.0f : -1.0f;   // the right wing mirrors y and z
        // The shoulder: sweep about y, then dihedral about z, then twist.
        qaxis(0, 1, 0, m * P.sh_y, a);
        qaxis(0, 0, 1, m * P.sh_z, bq);
        qmul(a, bq, c);
        qaxis(1, 0, 0, P.sh_x, a);
        qmul(c, a, q);
        set(rig_.wing[s][0], q);
        qaxis(0, 1, 0, m * P.el_y, a);
        qaxis(0, 0, 1, m * P.el_z, bq);
        qmul(a, bq, q);
        set(rig_.wing[s][1], q);
        qaxis(0, 1, 0, m * P.wr_y, a);
        qaxis(0, 0, 1, m * P.wr_z, bq);
        qmul(a, bq, q);
        set(rig_.wing[s][2], q);
        qaxis(1, 0, 0, P.hip_x, q);
        set(rig_.leg[s][0], q);
        qaxis(1, 0, 0, P.ankle_x, q);
        set(rig_.leg[s][1], q);
        qaxis(1, 0, 0, P.foot_x, q);
        set(rig_.leg[s][2], q);
    }
    finish_globals();
}

void BirdAnimator::finish_globals() {
    if (!model_) return;
    const CharacterModel& M = *model_;
    std::vector<float> gq(M.joints.size() * 4), gp(M.joints.size() * 3);
    for (size_t j = 0; j < M.joints.size(); ++j) {
        const CharacterJoint& J = M.joints[j];
        float* q = &gq[j * 4];
        float* p = &gp[j * 3];
        if (J.parent < 0) {
            std::memcpy(q, &local_q_[j * 4], sizeof(float) * 4);
            for (int k = 0; k < 3; ++k) p[k] = J.t[k] + root_off_[k];
        } else {
            const size_t pj = size_t(J.parent);
            qmul(&gq[pj * 4], &local_q_[j * 4], q);
            float m[9];
            q_to_mat(&gq[pj * 4], m);
            for (int k = 0; k < 3; ++k)
                p[k] = gp[pj * 3 + k] + m[k * 3 + 0] * J.t[0] + m[k * 3 + 1] * J.t[1] + m[k * 3 + 2] * J.t[2];
        }
        float r[9];
        q_to_mat(q, r);
        // A wing joint narrows the wing across its chord (local z) when it
        // folds: the skinning matrix only, never the joints' own places.
        bool wing = false;
        for (int s = 0; s < 2; ++s)
            for (int k = 0; k < 3; ++k) wing = wing || int(j) == rig_.wing[s][k];
        if (wing && chord_s_ < 0.999f)
            for (int row = 0; row < 3; ++row) r[row * 3 + 2] *= chord_s_;
        float* g = &global_m_[j * 12];
        for (int row = 0; row < 3; ++row) {
            g[row * 4 + 0] = r[row * 3 + 0];
            g[row * 4 + 1] = r[row * 3 + 1];
            g[row * 4 + 2] = r[row * 3 + 2];
            g[row * 4 + 3] = p[row];
        }
    }
}

bool BirdAnimator::joint_pos(int j, float out[3]) const {
    if (!model_ || j < 0 || size_t(j) >= model_->joints.size()) return false;
    const float* g = &global_m_[size_t(j) * 12];
    out[0] = g[3];
    out[1] = g[7];
    out[2] = g[11];
    return true;
}

void BirdAnimator::skin(const float origin[3], float yaw, float pitch, float roll, std::vector<float>& out) const {
    if (!model_) { out.clear(); return; }
    const CharacterModel& M = *model_;
    out.resize(M.joints.size() * 12);
    // World = T(origin) Ry(yaw) T(pivot) Rx(pitch) Rz(roll) T(-pivot) S(scale),
    // the pivot the pelvis at rest so a flying bird banks about its middle.
    float qy[4], qx[4], qz[4], t1[4], qr[4];
    qaxis(0, 1, 0, yaw, qy);
    qaxis(1, 0, 0, pitch, qx);
    qaxis(0, 0, 1, roll, qz);
    qmul(qy, qx, t1);
    qmul(t1, qz, qr);
    float R[9], Ry[9];
    q_to_mat(qr, R);
    q_to_mat(qy, Ry);
    const float k = scale_;
    const float piv = pelvis_y_ * k;
    // T(origin) Ry T(0, piv, 0) Rpr T(0, -piv, 0): the translation is
    // origin + Ry (0, piv, 0) - R (0, piv, 0).
    const float tr[3] = {origin[0] + Ry[1] * piv - R[1] * piv, origin[1] + Ry[4] * piv - R[4] * piv,
                         origin[2] + Ry[7] * piv - R[7] * piv};
    const float W[12] = {R[0] * k, R[1] * k, R[2] * k, tr[0], R[3] * k, R[4] * k, R[5] * k, tr[1],
                         R[6] * k, R[7] * k, R[8] * k, tr[2]};
    for (size_t j = 0; j < M.joints.size(); ++j) {
        const float* G = &global_m_[j * 12];
        const float* Bm = M.joints[j].inv_bind;
        float GB[12];
        for (int r = 0; r < 3; ++r)
            for (int kk = 0; kk < 4; ++kk)
                GB[r * 4 + kk] = G[r * 4 + 0] * Bm[0 * 4 + kk] + G[r * 4 + 1] * Bm[1 * 4 + kk] +
                                 G[r * 4 + 2] * Bm[2 * 4 + kk] + (kk == 3 ? G[r * 4 + 3] : 0.0f);
        float* o = &out[j * 12];
        for (int r = 0; r < 3; ++r)
            for (int kk = 0; kk < 4; ++kk)
                o[r * 4 + kk] = W[r * 4 + 0] * GB[0 * 4 + kk] + W[r * 4 + 1] * GB[1 * 4 + kk] +
                                W[r * 4 + 2] * GB[2 * 4 + kk] + (kk == 3 ? W[r * 4 + 3] : 0.0f);
    }
}

}  // namespace engine

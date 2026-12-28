#include "engine/player/swing_volume.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine {
namespace player {

namespace {

float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// The entry of a ray into a sphere, < 0 for a miss (inside is the caller's).
float ray_sphere(const float o[3], const float d[3], const float c[3], float r) {
    const float oc[3] = {o[0] - c[0], o[1] - c[1], o[2] - c[2]};
    const float b = dot3(d, oc);
    const float cc = dot3(oc, oc) - r * r;
    const float h = b * b - cc;
    if (h < 0.0f) return -1.0f;
    return -b - std::sqrt(h);
}

// Squared distance from p to the segment a-b.
float point_seg2(const float p[3], const float a[3], const float b[3]) {
    const float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    const float l2 = dot3(ab, ab);
    float u = l2 > 1e-12f ? dot3(ap, ab) / l2 : 0.0f;
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    const float q[3] = {ap[0] - ab[0] * u, ap[1] - ab[1] * u, ap[2] - ab[2] * u};
    return dot3(q, q);
}

}  // namespace

float ray_capsule(const float o[3], const float d[3], const float a[3], const float b[3], float r) {
    if (point_seg2(o, a, b) <= r * r) return 0.0f;
    float best = -1.0f;
    auto keep = [&](float t) {
        if (t >= 0.0f && (best < 0.0f || t < best)) best = t;
    };
    // The cylinder between the end caps (Quilez's capsule intersection).
    const float ba[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float baba = dot3(ba, ba);
    if (baba > 1e-10f) {
        const float oa[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
        const float bard = dot3(ba, d), baoa = dot3(ba, oa), rdoa = dot3(d, oa), oaoa = dot3(oa, oa);
        const float A = baba - bard * bard;
        const float B = baba * rdoa - baoa * bard;
        const float C = baba * oaoa - baoa * baoa - r * r * baba;
        if (A > 1e-10f) {
            const float h = B * B - A * C;
            if (h >= 0.0f) {
                const float t = (-B - std::sqrt(h)) / A;
                const float y = baoa + t * bard;
                if (y > 0.0f && y < baba) keep(t);
            }
        }
    }
    keep(ray_sphere(o, d, a, r));
    keep(ray_sphere(o, d, b, r));
    return best;
}

float ray_box(const float o[3], const float d[3], const float lo[3], const float hi[3]) {
    float t0 = 0.0f, t1 = 1e30f;
    for (int k = 0; k < 3; ++k) {
        if (std::fabs(d[k]) < 1e-8f) {
            if (o[k] < lo[k] || o[k] > hi[k]) return -1.0f;
            continue;
        }
        float a = (lo[k] - o[k]) / d[k], b = (hi[k] - o[k]) / d[k];
        if (a > b) std::swap(a, b);
        t0 = (std::max)(t0, a);
        t1 = (std::min)(t1, b);
        if (t0 > t1) return -1.0f;
    }
    return t0;
}

float ray_tris(const float o[3], const float d[3], const float* tris, size_t n) {
    float best = -1.0f;
    for (size_t i = 0; i < n; ++i) {
        const float* a = tris + i * 9;
        const float* b = a + 3;
        const float* c = a + 6;
        // Moller-Trumbore, both windings.
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
        const float det = dot3(e1, p);
        if (std::fabs(det) < 1e-12f) continue;
        const float id = 1.0f / det;
        const float s[3] = {o[0] - a[0], o[1] - a[1], o[2] - a[2]};
        const float u = dot3(s, p) * id;
        if (u < 0.0f || u > 1.0f) continue;
        const float q[3] = {s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
        const float w = dot3(d, q) * id;
        if (w < 0.0f || u + w > 1.0f) continue;
        const float t = dot3(e2, q) * id;
        if (t >= 0.0f && (best < 0.0f || t < best)) best = t;
    }
    return best;
}

void swing_rays(const SwingVolume& v, std::vector<float>& dirs, std::vector<float>& off) {
    dirs.clear();
    off.clear();
    const float* d = v.dir;
    dirs.insert(dirs.end(), d, d + 3);   // the centre, exactly the view
    off.push_back(0.0f);
    const float kDeg = 0.017453293f;
    const float h = (std::max)(0.0f, v.arc_deg) * kDeg;
    const float vv = (std::max)(0.0f, v.arc_v_deg) * kDeg;
    if ((h <= 0.0f && vv <= 0.0f) || v.reach <= 0.0f) return;
    // Spaced so two neighbouring rays, swollen to the head's radius,
    // overlap at full reach: nothing can sit between them.
    const float step = (std::max)(0.01f, 1.7f * v.head_r / v.reach);
    const int nh = int(std::ceil(0.5f * h / step));
    const float down = vv * (2.0f / 3.0f), up = vv - down;
    const int nd = int(std::ceil(down / step)), nu = int(std::ceil(up / step));
    const float sh = nh > 0 ? 0.5f * h / float(nh) : 0.0f;
    const float sd = nd > 0 ? down / float(nd) : 0.0f;
    const float su = nu > 0 ? up / float(nu) : 0.0f;
    const float yaw0 = std::atan2(d[0], d[2]);
    const float p0 = std::asin((std::max)(-1.0f, (std::min)(1.0f, d[1])));
    struct R { float off, x, y, z; };
    std::vector<R> rs;
    for (int j = -nd; j <= nu; ++j) {
        const float po = j < 0 ? float(j) * sd : float(j) * su;
        float p = p0 + po;
        p = (std::max)(-1.55f, (std::min)(1.55f, p));
        for (int i = -nh; i <= nh; ++i) {
            if (i == 0 && j == 0) continue;
            const float yo = float(i) * sh;
            const float y = yaw0 + yo;
            const float cp = std::cos(p);
            rs.push_back({std::sqrt(yo * yo + po * po), cp * std::sin(y), std::sin(p), cp * std::cos(y)});
        }
    }
    std::stable_sort(rs.begin(), rs.end(), [](const R& a, const R& b) { return a.off < b.off; });
    for (const R& r : rs) {
        dirs.push_back(r.x);
        dirs.push_back(r.y);
        dirs.push_back(r.z);
        off.push_back(r.off);
    }
}

std::vector<SwingHit> sweep(const SwingVolume& v, const std::vector<SwingShape>& shapes, const SwingClear& clear) {
    std::vector<SwingHit> out;
    if (shapes.empty()) return out;
    std::vector<float> dirs, offs;
    swing_rays(v, dirs, offs);
    const int nrays = int(offs.size());
    // Per owner, the rays that reached it, in the order tried (nearest the
    // centre first, since the rays are).
    struct Cand { int ray; float t; };
    std::vector<uint32_t> owners;
    std::vector<std::vector<Cand>> cands;
    auto slot = [&](uint32_t owner) -> std::vector<Cand>& {
        for (size_t i = 0; i < owners.size(); ++i)
            if (owners[i] == owner) return cands[i];
        owners.push_back(owner);
        cands.emplace_back();
        return cands.back();
    };
    const float hr = (std::max)(0.0f, v.head_r);
    bool have_centre = false;
    uint32_t centre_owner = 0;
    struct E { float t; size_t s; };
    std::vector<E> along;
    for (int r = 0; r < nrays; ++r) {
        const float* d = &dirs[size_t(r) * 3];
        along.clear();
        for (size_t s = 0; s < shapes.size(); ++s) {
            const SwingShape& sh = shapes[s];
            float t;
            if (sh.box) {
                const float lo[3] = {sh.lo[0] - hr, sh.lo[1] - hr, sh.lo[2] - hr};
                const float hi[3] = {sh.hi[0] + hr, sh.hi[1] + hr, sh.hi[2] + hr};
                t = ray_box(v.origin, d, lo, hi);
                if (t >= 0.0f && sh.tris) t = ray_tris(v.origin, d, sh.tris, sh.ntris);
            } else {
                t = ray_capsule(v.origin, d, sh.a, sh.b, sh.r + hr);
            }
            if (t < 0.0f || t > v.reach) continue;
            along.push_back({t, s});
        }
        if (along.empty()) continue;
        std::sort(along.begin(), along.end(), [](const E& a, const E& b) { return a.t < b.t; });
        if (r == 0) {
            have_centre = true;
            centre_owner = shapes[along[0].s].owner;
        }
        std::vector<uint32_t> seen;
        for (const E& e : along) {
            const SwingShape& sh = shapes[e.s];
            if (std::find(seen.begin(), seen.end(), sh.owner) == seen.end()) {
                seen.push_back(sh.owner);
                std::vector<Cand>& c = slot(sh.owner);
                if (c.size() < 6) c.push_back({r, e.t});
            }
            if (sh.solid) break;
        }
    }
    for (size_t i = 0; i < owners.size(); ++i) {
        for (const Cand& c : cands[i]) {
            const float* d = &dirs[size_t(c.ray) * 3];
            const float p[3] = {v.origin[0] + d[0] * c.t, v.origin[1] + d[1] * c.t, v.origin[2] + d[2] * c.t};
            if (clear && !clear(v.origin, p)) continue;
            SwingHit h;
            h.owner = owners[i];
            h.ray = c.ray;
            h.t = c.t;
            for (int k = 0; k < 3; ++k) h.point[k] = p[k];
            h.off = offs[size_t(c.ray)];
            h.centre_first = have_centre && c.ray == 0 && owners[i] == centre_owner;
            out.push_back(h);
            break;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const SwingHit& a, const SwingHit& b) {
        return a.off < b.off || (a.off == b.off && a.t < b.t);
    });
    return out;
}

}  // namespace player
}  // namespace engine

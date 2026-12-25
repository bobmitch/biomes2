#include "engine/character/ragdoll.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace engine {

namespace {

// 3 x 4 rows with an implied (0 0 0 1) under them.
void mul34(const float* A, const float* B, float* out) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = A[r * 4 + 0] * B[0 * 4 + c] + A[r * 4 + 1] * B[1 * 4 + c] +
                             A[r * 4 + 2] * B[2 * 4 + c] + (c == 3 ? A[r * 4 + 3] : 0.0f);
}

void apply34(const float* M, const float p[3], float out[3]) {
    for (int r = 0; r < 3; ++r) out[r] = M[r * 4 + 0] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3];
}

// A rigid frame's inverse: [R | t]^-1 = [R^T | -R^T t].
void inv_rigid(const float* M, float* out) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out[r * 4 + c] = M[c * 4 + r];
    for (int r = 0; r < 3; ++r)
        out[r * 4 + 3] = -(out[r * 4 + 0] * M[3] + out[r * 4 + 1] * M[7] + out[r * 4 + 2] * M[11]);
}

// Where a joint is in its model at bind: the inverse bind's inverse,
// applied to the origin. The general inverse, since a pack's inverse
// binds may carry a scale.
void bind_pos(const CharacterJoint& J, float out[3]) {
    const float* M = J.inv_bind;
    const float a = M[0], b = M[1], c = M[2], d = M[4], e = M[5], f = M[6], g = M[8], h = M[9], i = M[10];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::fabs(det) < 1e-12f) { out[0] = J.rest_p[0]; out[1] = J.rest_p[1]; out[2] = J.rest_p[2]; return; }
    const float inv[9] = {(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                          (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                          (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    const float t[3] = {M[3], M[7], M[11]};
    for (int r = 0; r < 3; ++r) out[r] = -(inv[r * 3 + 0] * t[0] + inv[r * 3 + 1] * t[1] + inv[r * 3 + 2] * t[2]);
}

// The quaternion turning +Y onto unit `d` by the shortest arc.
void quat_y_to(const float d[3], float q[4]) {
    const float dot = d[1];
    if (dot < -0.9999f) { q[0] = 1.0f; q[1] = q[2] = 0.0f; q[3] = 0.0f; return; }
    // cross((0,1,0), d) = (d.z, 0, -d.x)
    q[0] = d[2]; q[1] = 0.0f; q[2] = -d[0]; q[3] = 1.0f + dot;
    const float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; ++k) q[k] /= l;
}

// Every joint rides on its nearest ancestor that carries a part (the
// first part if none does), and a part hangs off the part its joint's
// parent rides on.
bool finish(const CharacterModel& m, RagdollDef& d) {
    const size_t nj = m.joints.size();
    std::vector<int> own(nj, -1);
    for (size_t p = 0; p < d.parts.size(); ++p) {
        const int j = d.parts[p].joint;
        if (j < 0 || size_t(j) >= nj) return false;
        own[size_t(j)] = int(p);
    }
    d.part_of.assign(nj, 0);
    for (size_t j = 0; j < nj; ++j) {
        int k = int(j);
        while (k >= 0 && own[size_t(k)] < 0) k = m.joints[size_t(k)].parent;
        d.part_of[j] = k >= 0 ? own[size_t(k)] : 0;
    }
    for (size_t p = 0; p < d.parts.size(); ++p) {
        RagdollDef::Part& P = d.parts[p];
        if (p == 0) { P.parent = -1; continue; }
        const int pj = m.joints[size_t(P.joint)].parent;
        P.parent = pj >= 0 ? d.part_of[size_t(pj)] : 0;
        if (P.parent >= int(p)) return false;     // parents first
    }
    return true;
}

}  // namespace

void frame_from_pose(const float pos[3], const float q[4], float o[12]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    o[0] = 1 - 2 * (y * y + z * z); o[1] = 2 * (x * y - z * w);     o[2] = 2 * (x * z + y * w);     o[3] = pos[0];
    o[4] = 2 * (x * y + z * w);     o[5] = 1 - 2 * (x * x + z * z); o[6] = 2 * (y * z - x * w);     o[7] = pos[1];
    o[8] = 2 * (x * z - y * w);     o[9] = 2 * (y * z + x * w);     o[10] = 1 - 2 * (x * x + y * y); o[11] = pos[2];
}

bool ragdoll_def_quadruped(const CharacterModel& m, const QuadRig& rig, const QuadBody& b, RagdollDef& out) {
    out = RagdollDef();
    const float wool = 1.0f + 0.30f * b.fleece;
    // The barrel's radius is the hit capsule's (quadruped.cpp), and it runs
    // past the hips and the chest by most of it, as the rump and breast do.
    const float rb = b.girth * wool * 0.5f * (1.0f + b.depth);
    RagdollDef::Part torso;
    torso.joint = rig.hips;
    torso.end = rig.chest;
    torso.before = torso.after = 0.8f * rb;
    torso.radius = rb;
    torso.torso = true;
    out.parts.push_back(torso);
    RagdollDef::Part neck;
    neck.joint = rig.neck;
    neck.end = rig.head;
    neck.radius = b.neck_r * wool;
    neck.cone_deg = 35.0f;
    neck.twist_deg = 15.0f;
    out.parts.push_back(neck);
    RagdollDef::Part head;
    head.joint = rig.head;
    head.reach = b.head * 0.8f;
    head.radius = b.head_r * 1.1f;
    head.cone_deg = 35.0f;
    head.twist_deg = 15.0f;
    out.parts.push_back(head);
    for (int l = 0; l < 4; ++l) {
        // Upper (wool on it), lower, cannon -- and the hoof rides on the cannon.
        const float rr[3] = {b.leg_r * 1.5f * wool, b.leg_r * 1.15f, b.leg_r};
        const float cone[3] = {40.0f, 55.0f, 40.0f};
        for (int s = 0; s < 3; ++s) {
            RagdollDef::Part p;
            p.joint = rig.leg[l][s];
            p.end = rig.leg[l][s + 1];
            p.radius = rr[s];
            p.cone_deg = cone[s];
            p.twist_deg = 10.0f;
            out.parts.push_back(p);
        }
    }
    // Wool is mostly air: a fleeced barrel is half as dense as a bare one.
    out.density = 1000.0f / (wool * wool * wool) * 0.6f;
    if (!finish(m, out)) { out = RagdollDef(); return false; }
    return true;
}

bool ragdoll_def_humanoid(const CharacterModel& m, RagdollDef& out) {
    out = RagdollDef();
    auto add = [&](const char* j, const char* e, float r, float cone, float twist, float reach = 0.0f) {
        RagdollDef::Part p;
        p.joint = m.find(j);
        p.end = e ? m.find(e) : -1;
        p.reach = reach;
        p.radius = r;
        p.cone_deg = cone;
        p.twist_deg = twist;
        if (p.joint < 0 || (e && p.end < 0)) return false;
        out.parts.push_back(p);
        return true;
    };
    bool ok = add("pelvis", "spine_02", 0.13f, 0.0f, 0.0f);
    ok = ok && add("spine_02", "neck_01", 0.14f, 30.0f, 20.0f);
    if (ok) out.parts[0].torso = out.parts[1].torso = true;
    ok = ok && add("Head", nullptr, 0.10f, 40.0f, 30.0f, 0.12f);
    for (const char* side : {"_l", "_r"}) {
        const std::string sd(side);
        const std::string ua = "upperarm" + sd, la = "lowerarm" + sd, hd = "hand" + sd;
        const std::string th = "thigh" + sd, ca = "calf" + sd, ft = "foot" + sd;
        ok = ok && add(ua.c_str(), la.c_str(), 0.05f, 70.0f, 30.0f);
        ok = ok && add(la.c_str(), hd.c_str(), 0.042f, 60.0f, 20.0f);
        ok = ok && add(th.c_str(), ca.c_str(), 0.075f, 50.0f, 15.0f);
        ok = ok && add(ca.c_str(), ft.c_str(), 0.055f, 60.0f, 10.0f);
        // A goat's cannon, from the hock to the fetlock.
        if (m.digi.on) ok = ok && add(ft.c_str(), ("ball" + sd).c_str(), 0.032f, 45.0f, 10.0f);
    }
    if (!ok || !finish(m, out)) { out = RagdollDef(); return false; }
    return true;
}

void ragdoll_parts_from_skin(const RagdollDef& d, const CharacterModel& m, const float* skin, float scale,
                             std::vector<PhysicsWorld::RagdollPart>& parts, std::vector<float>& frames) {
    parts.assign(d.parts.size(), PhysicsWorld::RagdollPart());
    frames.assign(d.parts.size() * 12, 0.0f);
    auto world = [&](int j, float o[3]) {
        float bp[3];
        bind_pos(m.joints[size_t(j)], bp);
        apply34(skin + size_t(j) * 12, bp, o);
    };
    for (size_t i = 0; i < d.parts.size(); ++i) {
        const RagdollDef::Part& P = d.parts[i];
        float a[3], b[3];
        world(P.joint, a);
        if (P.end >= 0) {
            world(P.end, b);
        } else {
            // Out past the joint along its parent's bone.
            const int pj = m.joints[size_t(P.joint)].parent;
            float pa[3] = {a[0], a[1] - 1.0f, a[2]};
            if (pj >= 0) world(pj, pa);
            float u[3] = {a[0] - pa[0], a[1] - pa[1], a[2] - pa[2]};
            const float l = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
            if (l < 1e-5f) { u[0] = 0.0f; u[1] = 1.0f; u[2] = 0.0f; } else for (float& v : u) v /= l;
            for (int k = 0; k < 3; ++k) b[k] = a[k] + u[k] * P.reach * scale;
        }
        float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        float len = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        if (len < 1e-5f) { u[0] = 0.0f; u[1] = 1.0f; u[2] = 0.0f; len = 0.0f; } else for (float& v : u) v /= len;
        float a2[3], b2[3];
        for (int k = 0; k < 3; ++k) {
            a2[k] = a[k] - u[k] * P.before * scale;
            b2[k] = b[k] + u[k] * P.after * scale;
        }
        PhysicsWorld::RagdollPart& R = parts[i];
        R.parent = P.parent;
        for (int k = 0; k < 3; ++k) {
            R.pos[k] = 0.5f * (a2[k] + b2[k]);
            R.joint[k] = a[k];
            R.twist[k] = u[k];
        }
        quat_y_to(u, R.rot);
        R.radius = P.radius * scale;
        // The cylinder runs joint centre to joint centre; its caps round
        // out past each by the radius, as a limb's flesh does.
        R.half = 0.5f * (len + (P.before + P.after) * scale);
        R.cone_deg = P.cone_deg;
        R.twist_deg = P.twist_deg;
        frame_from_pose(R.pos, R.rot, &frames[i * 12]);
    }
}

void ragdoll_bind(const RagdollDef& d, const float* skin, const std::vector<float>& frames,
                  std::vector<float>& keep) {
    const size_t nj = d.part_of.size();
    keep.assign(nj * 12, 0.0f);
    std::vector<float> inv(frames.size());
    for (size_t p = 0; p * 12 < frames.size(); ++p) inv_rigid(&frames[p * 12], &inv[p * 12]);
    for (size_t j = 0; j < nj; ++j)
        mul34(&inv[size_t(d.part_of[j]) * 12], skin + j * 12, &keep[j * 12]);
}

void ragdoll_skin(const RagdollDef& d, const std::vector<float>& keep, const float* frames_now,
                  std::vector<float>& out, const float* local) {
    const size_t nj = d.part_of.size(), np = d.parts.size();
    out.resize(nj * 12);
    std::vector<float> m;
    const float* frames = frames_now;
    if (local) {
        // Each part's frame times its local 3 x 3, translation kept: the
        // swell scales a part about its own middle.
        m.assign(np * 12, 0.0f);
        for (size_t p = 0; p < np; ++p) {
            const float* L = local + p * 9;
            const float Lx[12] = {L[0], L[1], L[2], 0.0f, L[3], L[4], L[5], 0.0f, L[6], L[7], L[8], 0.0f};
            mul34(frames_now + p * 12, Lx, &m[p * 12]);
        }
        frames = m.data();
    }
    for (size_t j = 0; j < nj; ++j) mul34(frames + size_t(d.part_of[j]) * 12, &keep[j * 12], &out[j * 12]);
}

}  // namespace engine

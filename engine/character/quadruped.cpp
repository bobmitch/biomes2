#include "engine/character/quadruped.h"
#include "engine/character/proc_body.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {

using namespace proc;

void build_quadruped(const QuadBody& b, CharacterModel& out, QuadRig& rig) {
    out = CharacterModel();
    Builder B(out);
    const float L = b.length, H = b.height, g = b.girth, dp = b.depth, f = b.fleece;
    const float wool = 1.0f + 0.30f * f;          // the barrel's radius with its fleece
    const float yt = H - g * dp;                  // the barrel's axis
    const V3 X = v3(1, 0, 0), Y = v3(0, 1, 0), Z = v3(0, 0, 1);

    // ---- the skeleton --------------------------------------------------------
    const int root = B.joint("root", -1, v3(0, 0, 0));
    const int hips = B.joint("hips", root, v3(0, yt, -L * 0.5f));
    const int spine = B.joint("spine", hips, v3(0, yt + 0.01f, 0));
    const int chest = B.joint("chest", spine, v3(0, yt + 0.02f, L * 0.5f));
    const float na = 55.0f * kPi / 180.0f;
    const V3 dn = v3(0, std::sin(na), std::cos(na));
    const V3 n0 = v3(0, yt + g * dp * 0.45f, L * 0.5f + g * 0.35f);
    const V3 n1 = n0 + dn * b.neck;
    const int neck = B.joint("neck", chest, n0);
    const int head = B.joint("head", neck, n1);
    const float ha = 38.0f * kPi / 180.0f;
    const V3 dh = v3(0, -std::sin(ha), std::cos(ha));
    V3 hu, hv;
    Builder::frame(dh, X, hu, hv);   // hu = X, hv = the head's own up
    int ear[2];
    V3 ear_base[2];
    for (int s = 0; s < 2; ++s) {
        const float sx = s == 0 ? 1.0f : -1.0f;
        ear_base[s] = n1 + dh * (b.head * 0.02f) + X * (sx * b.head_r * 0.75f) + hv * (b.head_r * 0.45f);
        ear[s] = B.joint(s == 0 ? "ear_l" : "ear_r", head, ear_base[s]);
    }
    const V3 t0 = v3(0, yt + g * dp * 0.45f, -L * 0.5f - g * 0.85f);
    const int tail = B.joint("tail", hips, t0);
    int leg[4][4];
    V3 lp[4][4];
    for (int l = 0; l < 4; ++l) {
        const bool front = l < 2;
        const float sx = (l & 1) ? -1.0f : 1.0f;
        if (front) {
            const float x = sx * g * 0.60f, z = L * 0.5f;
            lp[l][0] = v3(x, yt - g * dp * 0.15f, z);
            lp[l][1] = v3(x, H * 0.52f, z + 0.02f);
            lp[l][2] = v3(x, H * 0.26f, z + 0.01f);
            lp[l][3] = v3(x, 0.035f, z + 0.02f);
        } else {
            const float x = sx * g * 0.56f, z = -L * 0.5f;
            lp[l][0] = v3(x, yt - g * dp * 0.10f, z);
            lp[l][1] = v3(x, H * 0.50f, z + 0.07f);
            lp[l][2] = v3(x, H * 0.29f, z - 0.07f);
            lp[l][3] = v3(x, 0.035f, z - 0.03f);
        }
        static const char* kNames[4][4] = {{"fl_upper", "fl_lower", "fl_cannon", "fl_hoof"},
                                           {"fr_upper", "fr_lower", "fr_cannon", "fr_hoof"},
                                           {"hl_upper", "hl_lower", "hl_cannon", "hl_hoof"},
                                           {"hr_upper", "hr_lower", "hr_cannon", "hr_hoof"}};
        int parent = front ? chest : hips;
        for (int k = 0; k < 4; ++k) {
            leg[l][k] = B.joint(kNames[l][k], parent, lp[l][k]);
            parent = leg[l][k];
        }
    }
    rig.root = root; rig.hips = hips; rig.spine = spine; rig.chest = chest; rig.neck = neck; rig.head = head;
    rig.ear[0] = ear[0]; rig.ear[1] = ear[1]; rig.tail = tail;
    for (int l = 0; l < 4; ++l)
        for (int k = 0; k < 4; ++k) rig.leg[l][k] = leg[l][k];
    rig.leg_len = H;
    rig.girth = g;
    rig.pivot = 0.5f * (lp[0][0].y + lp[2][0].y) - lp[0][3].y;

    // ---- the barrel ------------------------------------------------------------
    {
        std::vector<Builder::Ring> rings;
        const int n = 22;
        const float z0 = -L * 0.5f - g * 0.95f, z1 = L * 0.5f + g * 0.75f;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1);
            const float prof = std::pow(std::sin(kPi * (0.04f + 0.92f * t)), 0.42f);
            Builder::Ring r;
            const float z = lerpf(z0, z1, t);
            r.c = v3(0, yt + 0.02f * t, z);
            r.u = X;
            r.v = Y;
            r.ru = g * prof * wool;
            r.rv = g * dp * prof * (1.0f + 0.08f * t) * wool;
            if (z < 0.0f) {
                r.j0 = hips; r.j1 = spine; r.w1 = smooth(-L * 0.5f, 0.0f, z);
            } else {
                r.j0 = spine; r.j1 = chest; r.w1 = smooth(0.0f, L * 0.5f, z);
            }
            rings.push_back(r);
        }
        B.tube(rings, 28, [&](int i, float ca, float sa, V3 p) {
            Builder::Look lk;
            lk.cls = kQuadCoat;
            lk.u = f;
            const float t = float(i) / 21.0f;
            // Under it: the belly.
            mix3(b.coat, b.belly, smooth(-0.35f, -0.75f, sa), lk.rgb);
            // The saddle: an oval on each flank as a smooth FIELD in v,
            // > 0 inside; the shader thresholds it per pixel (its colour
            // is the body's tint record, QuadAnimator's caller).
            // The smaller of two fields, never their product: two negatives
            // multiply to a positive, which drew a stripe along the spine.
            const float fx = (t - 0.5f) / 0.17f, fy = (sa - 0.1f) / 0.34f;
            lk.v = b.saddle > 0.0f ? std::min(1.0f - (fx * fx + fy * fy), (std::fabs(ca) - 0.5f) * 2.5f) * b.saddle
                                   : -1.0f;
            // Fleece in lumps, a few centimetres across.
            lk.push = 1.0f + f * 0.09f * (vnoise(p * 11.0f) - 0.5f) * 2.0f;
            return lk;
        }, true, true);
    }

    // ---- the neck --------------------------------------------------------------
    {
        std::vector<Builder::Ring> rings;
        const int n = 8;
        V3 u, v;
        Builder::frame(dn, X, u, v);
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1);
            Builder::Ring r;
            r.c = n0 + dn * (lerpf(-0.35f, 1.05f, t) * b.neck) + v3(0, 0, -0.04f) * (1.0f - t);
            r.u = u;
            r.v = v;
            // It starts inside the barrel, a little fuller than the neck
            // itself, so the join is a blend and not a flap.
            const float base = lerpf(b.neck_r * 1.55f, b.neck_r, smooth(0.0f, 0.5f, t));
            const float wl = 1.0f + 0.45f * f * (1.0f - smooth(0.6f, 1.0f, t));
            r.ru = base * wl;
            r.rv = base * 1.05f * wl;
            if (t < 0.25f) {
                r.j0 = chest; r.j1 = neck; r.w1 = smooth(0.0f, 0.25f, t);
            } else {
                r.j0 = neck; r.j1 = head; r.w1 = smooth(0.78f, 1.0f, t);
            }
            rings.push_back(r);
        }
        B.tube(rings, 16, [&](int i, float, float sa, V3 p) {
            Builder::Look lk;
            lk.cls = kQuadCoat;
            const float t = float(i) / 7.0f;
            lk.u = f * (1.0f - smooth(0.7f, 1.0f, t));
            mix3(b.coat, b.belly, smooth(-0.4f, -0.8f, sa) * 0.7f, lk.rgb);
            lk.push = 1.0f + f * 0.07f * (vnoise(p * 12.0f) - 0.5f) * 2.0f;
            return lk;
        }, false, false);
    }

    // ---- the head ---------------------------------------------------------------
    {
        std::vector<Builder::Ring> rings;
        const int n = 10;
        const V3 h0 = n1 - dh * (b.head_r * 0.9f);
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1);
            const float round = std::pow(std::sin(kPi * (0.05f + 0.9f * t)), 0.22f);
            Builder::Ring r;
            r.c = h0 + dh * (t * (b.head + b.head_r * 0.9f)) + hv * (-0.15f * b.head_r * t);
            r.u = hu;
            r.v = hv;
            const float rr = b.head_r * lerpf(1.0f, 0.74f, t * t) * round;
            r.ru = rr * 0.85f;
            r.rv = rr * 1.05f;
            r.j0 = r.j1 = head;
            r.w1 = 0.0f;
            rings.push_back(r);
        }
        const bool bare = f > 0.3f;   // a sheep's face is bare skin; a goat's is hair
        B.tube(rings, 16, [&](int i, float, float, V3) {
            Builder::Look lk;
            lk.cls = bare ? kQuadSkin : kQuadCoat;
            lk.u = bare ? 0.0f : 0.05f;
            const float t = float(i) / 9.0f;
            mix3(b.face, b.muzzle, smooth(0.55f, 0.8f, t), lk.rgb);
            return lk;
        }, true, true);
        // Eyes: dark and glossy, either side of the skull.
        for (int s = 0; s < 2; ++s) {
            const float sx = s == 0 ? 1.0f : -1.0f;
            const V3 c = n1 + dh * (b.head * 0.18f) + X * (sx * b.head_r * 0.78f) + hv * (b.head_r * 0.32f);
            const float er = b.head_r * 0.17f;
            std::vector<Builder::Ring> er_rings;
            for (int i = 0; i < 5; ++i) {
                const float a = kPi * (0.08f + 0.84f * float(i) / 4.0f);
                Builder::Ring r;
                r.c = c + X * (sx * -std::cos(a) * er);
                V3 u, v;
                Builder::frame(X * sx, dh, u, v);
                r.u = u;
                r.v = v;
                r.ru = r.rv = std::sin(a) * er;
                r.j0 = r.j1 = head;
                er_rings.push_back(r);
            }
            B.tube(er_rings, 10, [&](int, float, float, V3) {
                Builder::Look lk;
                lk.cls = kQuadEye;
                std::memcpy(lk.rgb, b.eye, sizeof lk.rgb);
                return lk;
            }, true, true);
        }
    }

    // ---- ears and tail ------------------------------------------------------------
    for (int s = 0; s < 2; ++s) {
        const float sx = s == 0 ? 1.0f : -1.0f;
        const V3 de = norm(X * sx + hv * 0.15f - dh * 0.35f);
        V3 u, v;
        Builder::frame(de, dh, u, v);
        std::vector<Builder::Ring> rings;
        for (int i = 0; i < 5; ++i) {
            const float t = float(i) / 4.0f;
            Builder::Ring r;
            r.c = ear_base[s] + de * (t * b.ear);
            r.u = u;
            r.v = v;
            const float w = b.ear * 0.32f * std::pow(std::sin(kPi * (0.15f + 0.8f * t)), 0.6f);
            r.ru = w;
            r.rv = w * 0.22f;
            r.j0 = head; r.j1 = ear[s]; r.w1 = smooth(0.0f, 0.3f, t);
            rings.push_back(r);
        }
        B.tube(rings, 10, [&](int, float, float, V3) {
            Builder::Look lk;
            lk.cls = f > 0.3f ? kQuadSkin : kQuadCoat;
            std::memcpy(lk.rgb, b.face, sizeof lk.rgb);
            return lk;
        }, false, true);
    }
    {
        const V3 dt = norm(v3(0, -0.8f, -0.6f));
        V3 u, v;
        Builder::frame(dt, X, u, v);
        std::vector<Builder::Ring> rings;
        const float tr = g * (0.14f + 0.12f * f);
        for (int i = 0; i < 6; ++i) {
            const float t = float(i) / 5.0f;
            Builder::Ring r;
            r.c = t0 + dt * (lerpf(-0.3f, 1.0f, t) * b.tail);
            r.u = u;
            r.v = v;
            r.ru = r.rv = tr * lerpf(1.0f, 0.55f, t);
            r.j0 = hips; r.j1 = tail; r.w1 = smooth(0.0f, 0.3f, t);
            rings.push_back(r);
        }
        B.tube(rings, 10, [&](int, float, float, V3 p) {
            Builder::Look lk;
            lk.cls = kQuadCoat;
            lk.u = f;
            std::memcpy(lk.rgb, b.coat, sizeof lk.rgb);
            lk.push = 1.0f + f * 0.12f * (vnoise(p * 14.0f) - 0.5f) * 2.0f;
            return lk;
        }, false, true);
    }

    // ---- legs -------------------------------------------------------------------------
    for (int l = 0; l < 4; ++l) {
        const bool front = l < 2;
        const int body_joint = front ? chest : hips;
        std::vector<Builder::Ring> rings;
        // Down the chain upper -> lower -> cannon -> hoof joint, four rings
        // a segment; each ring belongs to its segment's TOP joint, shared
        // half with the one above at the joint itself.
        const float rad[4] = {b.leg_r * 2.1f, b.leg_r * 1.05f, b.leg_r * 0.72f, b.leg_r * 0.66f};
        const int per = 4;
        for (int k = 0; k < 3; ++k) {
            for (int i = 0; i < per; ++i) {
                if (k > 0 && i == 0) continue;   // the joint's ring was the last of the segment above
                const float t = float(i) / float(per - 1);
                const V3 a = lp[l][k], c = lp[l][k + 1];
                Builder::Ring r;
                r.c = a + (c - a) * t;
                const V3 d = norm(c - a);
                Builder::frame(d, X, r.u, r.v);
                const float wl = 1.0f + 0.7f * f * (k == 0 ? (1.0f - 0.5f * t) : 0.0f);
                const float rr = lerpf(rad[k], rad[k + 1], t) * wl;
                // The top ring sits inside the barrel, a little fuller.
                r.ru = rr * (k == 0 && i == 0 ? 1.25f : 1.0f);
                r.rv = rr * (front ? 1.0f : 1.15f);
                const int jt = leg[l][k];
                const int jp = k == 0 ? body_joint : leg[l][k - 1];
                if (t < 0.5f) {
                    r.j0 = jp; r.j1 = jt; r.w1 = 0.5f + 0.5f * smooth(0.0f, 0.35f, t);
                } else {
                    r.j0 = jt; r.j1 = leg[l][k + 1]; r.w1 = 0.5f * smooth(0.75f, 1.0f, t);
                }
                if (k == 0 && i == 0) { r.c = r.c + v3(0, g * 0.15f, 0); }
                rings.push_back(r);
            }
        }
        const float knee_y = lp[l][1].y;
        B.tube(rings, 12, [&](int, float, float, V3 p) {
            Builder::Look lk;
            const float up = smooth(knee_y - 0.06f, knee_y + 0.05f, p.y);   // 1 above the knee
            const bool bare = f > 0.3f && up < 0.5f;
            lk.cls = bare ? kQuadSkin : kQuadCoat;
            lk.u = f * up;
            mix3(b.legs, b.coat, up, lk.rgb);
            lk.push = 1.0f + f * up * 0.10f * (vnoise(p * 12.0f) - 0.5f) * 2.0f;
            return lk;
        }, false, false);
        // The hoof: from the hoof joint to the ground, a little forward.
        {
            std::vector<Builder::Ring> hr;
            const V3 top = lp[l][3] + v3(0, 0.04f, 0);
            for (int i = 0; i < 3; ++i) {
                const float t = float(i) / 2.0f;
                Builder::Ring r;
                r.c = top + v3(0, -0.075f * t, 0.012f * t);
                r.u = X;
                r.v = v3(0, 0, -1);   // X x -Z = +Y: the tube runs DOWN
                r.ru = b.leg_r * lerpf(0.75f, 1.0f, t);
                r.rv = b.leg_r * lerpf(0.8f, 1.15f, t);
                r.j0 = r.j1 = leg[l][3];
                hr.push_back(r);
            }
            // Down the hoof is -Y, so the frame must have u x v = -Y.
            for (Builder::Ring& r : hr) { r.u = X; r.v = Z; }   // X x Z = -Y
            B.tube(hr, 10, [&](int, float, float, V3) {
                Builder::Look lk;
                lk.cls = kQuadHoof;
                std::memcpy(lk.rgb, b.hoof, sizeof lk.rgb);
                return lk;
            }, false, true);
        }
    }

    // ---- horns: a ram's curl, up, back, down and forward past the ear ----------------
    if (b.horns > 0.0f) {
        for (int s = 0; s < 2; ++s) {
            const float sx = s == 0 ? 1.0f : -1.0f;
            const V3 base = n1 + hv * (b.head_r * 0.7f) + X * (sx * b.head_r * 0.42f) - dh * (b.head_r * 0.15f);
            const float phi0 = 0.25f * kPi, span = 1.45f * kPi;
            const float R0 = b.horns / (span * 0.82f);
            const V3 c = base - (Z * std::cos(phi0) + Y * std::sin(phi0)) * R0;
            std::vector<Builder::Ring> rings;
            const int n = 20;
            std::vector<V3> path(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                const float t = float(i) / float(n - 1);
                const float phi = phi0 + span * t;
                const float R = R0 * (1.0f - 0.35f * t);
                path[size_t(i)] = c + (Z * std::cos(phi) + Y * std::sin(phi)) * R + X * (sx * (0.02f + 0.22f * t) * b.horns);
            }
            for (int i = 0; i < n; ++i) {
                const float t = float(i) / float(n - 1);
                const V3 d = norm(path[size_t(std::min(i + 1, n - 1))] - path[size_t(std::max(i - 1, 0))]);
                Builder::Ring r;
                r.c = path[size_t(i)];
                Builder::frame(d, X, r.u, r.v);
                r.ru = b.horn_r * (1.0f - 0.82f * t);
                r.rv = r.ru * 0.82f;
                r.j0 = r.j1 = head;
                rings.push_back(r);
            }
            const float len = b.horns;
            B.tube(rings, 12, [&](int i, float, float, V3) {
                Builder::Look lk;
                lk.cls = kQuadHorn;
                std::memcpy(lk.rgb, b.horn, sizeof lk.rgb);
                lk.u = float(i) / float(n - 1) * len / 0.022f;   // a ridge every 2.2 cm
                return lk;
            }, true, true);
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

// ---- the animator -------------------------------------------------------------

void QuadAnimator::bind(const CharacterModel* m, const QuadRig& rig) {
    model_ = m;
    rig_ = rig;
    const size_t n = m ? m->joints.size() : 0;
    local_q_.assign(n * 4, 0.0f);
    for (size_t j = 0; j < n; ++j) local_q_[j * 4 + 3] = 1.0f;
    global_m_.assign(n * 12, 0.0f);
    finish_globals();
}

void QuadAnimator::trigger_action(float windup, float leap) {
    if (dead()) return;
    action_t_ = 0.0f;
    action_windup_ = windup > 0.05f ? windup : 0.05f;
    action_leap_ = leap < 0.05f ? 0.05f : (leap > 0.8f * action_windup_ ? 0.8f * action_windup_ : leap);
}

void QuadAnimator::die() {
    if (dead_t_ < 0.0f) dead_t_ = 0.0f;
}

// One leg: `hip` turns the whole leg about the lateral axis (+ the foot
// back), `knee` folds it as a foot lifts.
void QuadAnimator::pose_leg(int l, float hip, float knee) {
    const bool front = l < 2;
    float q[4];
    auto set = [&](int j, float a) {
        qaxis(1, 0, 0, a, q);
        std::memcpy(&local_q_[size_t(j) * 4], q, sizeof q);
    };
    if (front) {
        set(rig_.leg[l][0], hip);   // the WHOLE sweep: a smaller one skates
        set(rig_.leg[l][1], -knee * 0.35f);   // the forearm forward ...
        set(rig_.leg[l][2], knee * 1.25f);    // ... the carpus folds the foot back and up
        set(rig_.leg[l][3], knee * 0.3f);
    } else {
        set(rig_.leg[l][0], hip);
        set(rig_.leg[l][1], -knee * 0.55f);   // the stifle forward ...
        set(rig_.leg[l][2], knee * 1.1f);     // ... the hock back
        set(rig_.leg[l][3], knee * 0.25f);
    }
}

void QuadAnimator::update(const LocomotionInput& in, int hint) {
    if (!model_) return;
    const float dt = in.dt > 0.0f ? (in.dt < 0.25f ? in.dt : 0.25f) : 0.0f;
    clock_ += dt;
    for (size_t j = 0; j < model_->joints.size(); ++j) {
        local_q_[j * 4 + 0] = local_q_[j * 4 + 1] = local_q_[j * 4 + 2] = 0.0f;
        local_q_[j * 4 + 3] = 1.0f;
    }
    root_off_[0] = root_off_[1] = root_off_[2] = 0.0f;
    root_roll_ = 0.0f;
    float q[4], a[4], b[4];
    auto set = [&](int j, const float r[4]) { std::memcpy(&local_q_[size_t(j) * 4], r, sizeof(float) * 4); };

    // ---- dead: roll onto its side, legs slack, head down ------------------------
    if (dead_t_ >= 0.0f) {
        dead_t_ += dt;
        const float k = smooth(0.0f, 0.9f, dead_t_);
        root_roll_ = 1.42f * k;
        // Lying on its flank, the barrel rests on the ground.
        root_off_[1] = rig_.girth * 1.05f * std::sin(root_roll_);
        for (int l = 0; l < 4; ++l) pose_leg(l, (l < 2 ? -0.35f : 0.35f) * k, 0.5f * k);
        qaxis(1, 0, 0, 0.7f * k, q);
        set(rig_.neck, q);
        qaxis(1, 0, 0, 0.4f * k, q);
        set(rig_.head, q);
        finish_globals();
        return;
    }

    // ---- the gait -------------------------------------------------------------------
    const float Lg = rig_.leg_len;
    const float speed = in.speed / scale_;   // in the model's own metres
    const float fr = speed * speed / (9.81f * Lg);
    int want = gait_;
    if (gait_ == 0 && fr > 0.38f) want = 1;
    if (gait_ == 1 && fr < 0.30f) want = 0;
    if (gait_ == 1 && fr > 1.7f) want = 2;
    if (gait_ == 2 && fr < 1.3f) want = 1;
    gait_ = want;
    for (int g = 0; g < 3; ++g) {
        const float target = g == gait_ ? 1.0f : 0.0f;
        gait_w_[g] += (target - gait_w_[g]) * clamp01(dt * 5.0f);
    }
    static const float kStride[3] = {1.15f, 1.6f, 2.7f};
    static const float kDuty[3] = {0.66f, 0.48f, 0.38f};
    // Per leg: FL, FR, HL, HR.
    static const float kOff[3][4] = {{0.25f, 0.75f, 0.0f, 0.5f}, {0.0f, 0.5f, 0.5f, 0.0f}, {0.5f, 0.6f, 0.0f, 0.1f}};
    float stride = 0.0f;
    for (int g = 0; g < 3; ++g) stride += gait_w_[g] * kStride[g] * Lg;
    phase_ += speed * dt / (stride > 1e-3f ? stride : 1.0f);
    phase_ -= std::floor(phase_);
    const float mv = smooth(0.05f, 0.35f, speed);
    still_t_ = speed < 0.1f ? still_t_ + dt : 0.0f;

    float gait_leg[4][2];
    for (int l = 0; l < 4; ++l) {
        float hip = 0.0f, knee = 0.0f;
        for (int g = 0; g < 3; ++g) {
            if (gait_w_[g] < 1e-3f) continue;
            const float beta = kDuty[g];
            const float S = kStride[g] * Lg;
            // A planted hoof sweeps pivot x 2 sin A while the body goes
            // beta x S: equal, or it skates.
            const float sw = 0.5f * beta * S / (rig_.pivot > 0.05f ? rig_.pivot : 0.05f);
            float A = std::asin(sw < 0.58f ? sw : 0.58f);
            float ph = phase_ + kOff[g][l];
            ph -= std::floor(ph);
            float h, k;
            if (ph < beta) {
                const float s = ph / beta;
                h = -A + 2.0f * A * s;
                k = 0.0f;
            } else {
                const float s = (ph - beta) / (1.0f - beta);
                const float e = 0.5f - 0.5f * std::cos(kPi * s);
                h = A - 2.0f * A * e;
                k = std::sin(kPi * s) * (0.55f + 0.45f * float(g));
            }
            hip += gait_w_[g] * h;
            knee += gait_w_[g] * k;
        }
        pose_leg(l, hip * mv, knee * mv);
        gait_leg[l][0] = hip * mv;
        gait_leg[l][1] = knee * mv;
    }
    // The body: a bob twice a stride at the walk and trot, a rock fore and
    // aft at the gallop.
    const float bob2 = std::cos(4.0f * kPi * phase_), bob1 = std::sin(2.0f * kPi * phase_);
    root_off_[1] = mv * Lg * (0.012f * (gait_w_[0] + gait_w_[1]) * bob2 + 0.035f * gait_w_[2] * bob1);
    {
        const float rock = 0.10f * gait_w_[2] * mv * bob1;
        qaxis(1, 0, 0, rock, q);
        set(rig_.hips, q);
        qaxis(1, 0, 0, -rock * 1.6f, q);
        set(rig_.chest, q);
    }

    // ---- the head and neck -------------------------------------------------------
    float neck_t = 0.0f, head_t = 0.0f, yaw_t = 0.0f;
    if (mv > 0.2f) {
        neck_t = 0.12f * gait_w_[1] + 0.32f * gait_w_[2];
    } else if (hint == kGraze && still_t_ > 1.0f) {
        // Down to the grass for a while, up to look about, down again.
        const float cyc = std::fmod(clock_ + float(model_->joints.size()) * 0.37f, 10.0f);
        if (cyc < 7.0f) {
            neck_t = 1.15f;
            head_t = 0.45f + 0.05f * std::sin(clock_ * 9.0f);   // chewing
        } else {
            yaw_t = 0.35f * std::sin(clock_ * 0.9f);
        }
    } else if (hint == kAlert) {
        neck_t = -0.22f;
        head_t = -0.08f;
    } else {
        yaw_t = 0.25f * std::sin(clock_ * 0.37f) * std::sin(clock_ * 0.61f + 1.0f);
    }
    // Its blow: up on its hind legs, forelegs folded and chin tucked, and down
    // with everything as the windup ends.
    bool rearing = false;
    float hop = 0.0f;
    if (action_t_ >= 0.0f) {
        action_t_ += dt;
        const float t = action_t_, W = action_windup_, up_s = W - action_leap_;
        if (t < W + 0.6f) {
            rearing = true;
            const float up = smooth(0.0f, (std::min)(0.8f * up_s, 0.32f), t);   // up at once, then held there
            const float fall = clamp01((t - up_s) / action_leap_), down = fall * fall;
            const float hit = t < W ? 0.0f : 1.0f - smooth(0.0f, 0.45f, t - W);   // the ground giving it back
            const float w = smooth(0.0f, 0.12f, t) * (1.0f - smooth(W + 0.3f, W + 0.6f, t));
            const float pitch = 1.0f * up * (1.0f - down);
            hop = 0.30f * Lg * std::sin(kPi * fall);
            qaxis(1, 0, 0, -pitch, q);
            set(rig_.hips, q);
            qaxis(1, 0, 0, -0.18f * up * (1.0f - down) + 0.10f * hit, q);
            set(rig_.chest, q);
            const float tuck = up * (1.0f - down);
            for (int l = 0; l < 4; ++l) {
                // The hind legs stay under it as the barrel goes up over them;
                // the forelegs paw, one a little higher, and reach out to land.
                const float side = (l & 1) ? 1.0f : 0.8f;
                const float hip = l >= 2 ? 0.92f * pitch + 0.35f * std::sin(kPi * fall) - 0.10f * hit
                                         : -0.55f * tuck * side - 0.35f * std::sin(kPi * fall);
                const float knee = l >= 2 ? 0.22f * tuck + 0.30f * hit : 1.05f * tuck * side + 0.38f * hit;
                pose_leg(l, lerpf(gait_leg[l][0], hip, w), lerpf(gait_leg[l][1], knee, w));
            }
            neck_t = lerpf(0.30f * up, 0.55f, down) * (t < W ? 1.0f : hit);
            head_t = lerpf(0.55f * up, 0.60f, down) * (t < W ? 1.0f : hit);
            root_off_[1] *= 1.0f - w;
        } else {
            action_t_ = -1.0f;
        }
        yaw_t = 0.0f;
    }
    // Staggered: the head flung up (or down, struck from behind), the barrel
    // rocked away from the blow and over to one side, the legs braced out.
    if (stagger_ >= 0.0f) {
        const float k = smooth(0.0f, 0.16f, stagger_) * (1.0f - smooth(0.45f, 1.0f, stagger_));
        const float way = stagger_fore_ ? -1.0f : 1.0f;
        neck_t = -0.75f * way * k;
        head_t = -0.45f * way * k;
        yaw_t = 0.5f * k * std::sin(stagger_ * 9.0f);
        root_off_[2] = -0.30f * way * Lg * k;
        root_off_[1] = -0.10f * Lg * k;
        root_roll_ = 0.22f * k * std::sin(1.2f + stagger_ * 7.0f);
        for (int l = 0; l < 4; ++l) pose_leg(l, ((l < 2 ? -0.42f : 0.10f) * way - 0.05f) * k, 0.30f * k);
    }
    const float ease = clamp01(dt * (stagger_ >= 0.0f ? 16.0f : action_t_ >= 0.0f ? 18.0f : 2.5f));
    neck_now_ += (neck_t - neck_now_) * ease;
    head_now_ += (head_t - head_now_) * ease;
    qaxis(0, 1, 0, yaw_t, a);
    qaxis(1, 0, 0, neck_now_, b);
    qmul(a, b, q);
    set(rig_.neck, q);
    qaxis(1, 0, 0, head_now_, q);
    set(rig_.head, q);
    // Ears twitch now and then; the tail swishes.
    for (int s = 0; s < 2; ++s) {
        const float tw = std::pow(std::max(0.0f, std::sin(clock_ * 1.3f + float(s) * 2.1f)), 24.0f);
        qaxis(0, 0, 1, (s == 0 ? 1.0f : -1.0f) * 0.4f * tw, q);
        set(rig_.ear[s], q);
    }
    qaxis(0, 1, 0, 0.35f * std::sin(clock_ * 2.7f) * (1.0f - mv) + 0.1f * mv, q);
    set(rig_.tail, q);
    finish_globals();
    if (rearing) {
        // Stood on whichever hoof is lowest, the hind ones where they were.
        float low = 1e9f, back = 0.0f;
        for (int l = 0; l < 4; ++l) {
            const float* g = &global_m_[size_t(rig_.leg[l][3]) * 12];
            const float* r = model_->joints[size_t(rig_.leg[l][3])].rest_p;
            low = (std::min)(low, g[7] - r[1]);
            if (l >= 2) back += 0.5f * (g[11] - r[2]);
        }
        root_off_[1] += hop - low;
        root_off_[2] -= back * (1.0f - clamp01((action_t_ - action_windup_) / 0.3f));
        finish_globals();
    }
}

void QuadAnimator::finish_globals() {
    if (!model_) return;
    const CharacterModel& M = *model_;
    std::vector<float> gq(M.joints.size() * 4), gp(M.joints.size() * 3);
    for (size_t j = 0; j < M.joints.size(); ++j) {
        const CharacterJoint& J = M.joints[j];
        float* q = &gq[j * 4];
        float* p = &gp[j * 3];
        if (J.parent < 0) {
            float r[4];
            qaxis(0, 0, 1, root_roll_, r);
            qmul(r, &local_q_[j * 4], q);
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
        float* g = &global_m_[j * 12];
        for (int row = 0; row < 3; ++row) {
            g[row * 4 + 0] = r[row * 3 + 0];
            g[row * 4 + 1] = r[row * 3 + 1];
            g[row * 4 + 2] = r[row * 3 + 2];
            g[row * 4 + 3] = p[row];
        }
    }
}

bool QuadAnimator::hoof_pos(int leg, float out[3]) const {
    if (!model_ || leg < 0 || leg > 3) return false;
    const float* g = &global_m_[size_t(rig_.leg[leg][3]) * 12];
    out[0] = g[3];
    out[1] = g[7];
    out[2] = g[11];
    return true;
}

void QuadAnimator::skin(const float feet[3], float yaw, std::vector<float>& out) const {
    if (!model_) { out.clear(); return; }
    const CharacterModel& M = *model_;
    out.resize(M.joints.size() * 12);
    const float k = scale_;
    const float c = std::cos(yaw) * k, s = std::sin(yaw) * k;
    const float W[12] = {c, 0, s, feet[0], 0, k, 0, feet[1], -s, 0, c, feet[2]};
    for (size_t j = 0; j < M.joints.size(); ++j) {
        const float* G = &global_m_[j * 12];
        const float* B = M.joints[j].inv_bind;
        float GB[12];
        for (int r = 0; r < 3; ++r)
            for (int kk = 0; kk < 4; ++kk)
                GB[r * 4 + kk] = G[r * 4 + 0] * B[0 * 4 + kk] + G[r * 4 + 1] * B[1 * 4 + kk] +
                                 G[r * 4 + 2] * B[2 * 4 + kk] + (kk == 3 ? G[r * 4 + 3] : 0.0f);
        float* o = &out[j * 12];
        for (int r = 0; r < 3; ++r)
            for (int kk = 0; kk < 4; ++kk)
                o[r * 4 + kk] = W[r * 4 + 0] * GB[0 * 4 + kk] + W[r * 4 + 1] * GB[1 * 4 + kk] +
                                W[r * 4 + 2] * GB[2 * 4 + kk] + (kk == 3 ? W[r * 4 + 3] : 0.0f);
    }
}


// ---- the hit shape ---------------------------------------------------------
namespace {

// The five points the hit capsules run between, in MODEL metres: hips,
// chest, the neck's base, the head's base, the muzzle. The rest pose is
// build_quadruped's own arithmetic.
void quad_rest_points(const QuadBody& b, float p[5][3]) {
    const float L = b.length, H = b.height, g = b.girth, dp = b.depth;
    const float yt = H - g * dp;
    const float na = 55.0f * kPi / 180.0f, ha = 38.0f * kPi / 180.0f;
    const float n0[3] = {0.0f, yt + g * dp * 0.45f, L * 0.5f + g * 0.35f};
    const float n1[3] = {0.0f, n0[1] + std::sin(na) * b.neck, n0[2] + std::cos(na) * b.neck};
    const float pts[5][3] = {{0.0f, yt, -L * 0.5f},
                             {0.0f, yt + 0.02f, L * 0.5f},
                             {n0[0], n0[1], n0[2]},
                             {n1[0], n1[1], n1[2]},
                             {n1[0], n1[1] - std::sin(ha) * b.head, n1[2] + std::cos(ha) * b.head}};
    std::memcpy(p, pts, sizeof pts);
}

int quad_capsules_from(const QuadBody& b, const float p[5][3], float scale, const float feet[3], float yaw,
                       QuadHitCapsule out[3]) {
    const float wool = 1.0f + 0.30f * b.fleece;
    const float k = scale > 0.05f ? scale : 1.0f;
    const float c = std::cos(yaw), s = std::sin(yaw);
    auto world = [&](const float m[3], float o[3]) {
        o[0] = feet[0] + k * (c * m[0] + s * m[2]);
        o[1] = feet[1] + k * m[1];
        o[2] = feet[2] + k * (-s * m[0] + c * m[2]);
    };
    // The barrel: past each joint by most of its own radius, since the
    // rump and the breast round out beyond the hips and the shoulders.
    const float rb = b.girth * wool * 0.5f * (1.0f + b.depth);
    float ax[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
    const float al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    if (al > 1e-5f) for (float& v : ax) v /= al;
    const float ext = 0.8f * rb;
    const float rump[3] = {p[0][0] - ax[0] * ext, p[0][1] - ax[1] * ext, p[0][2] - ax[2] * ext};
    const float breast[3] = {p[1][0] + ax[0] * ext, p[1][1] + ax[1] * ext, p[1][2] + ax[2] * ext};
    world(rump, out[0].a);
    world(breast, out[0].b);
    out[0].r = k * rb;
    world(p[2], out[1].a);
    world(p[3], out[1].b);
    out[1].r = k * b.neck_r * wool;
    world(p[3], out[2].a);
    world(p[4], out[2].b);
    out[2].r = k * b.head_r * 1.1f;
    return 3;
}

}  // namespace

int quad_hit_capsules(const QuadBody& b, float scale, const float feet[3], float yaw, QuadHitCapsule out[3]) {
    float p[5][3];
    quad_rest_points(b, p);
    return quad_capsules_from(b, p, scale, feet, yaw, out);
}

int QuadAnimator::hit_capsules(const QuadBody& b, const float feet[3], float yaw, QuadHitCapsule out[3]) const {
    if (!model_ || global_m_.empty()) return quad_hit_capsules(b, scale_, feet, yaw, out);
    float p[5][3];
    const int js[4] = {rig_.hips, rig_.chest, rig_.neck, rig_.head};
    for (int i = 0; i < 4; ++i) {
        const float* g = &global_m_[size_t(js[i]) * 12];
        p[i][0] = g[3]; p[i][1] = g[7]; p[i][2] = g[11];
    }
    // The muzzle: the skull's rest direction turned by the head joint's
    // own rotation (every bind is the identity, so it turns rest-model
    // directions straight into posed ones).
    const float ha = 38.0f * kPi / 180.0f;
    const float dh[3] = {0.0f, -std::sin(ha) * b.head, std::cos(ha) * b.head};
    const float* g = &global_m_[size_t(rig_.head) * 12];
    for (int r = 0; r < 3; ++r)
        p[4][r] = p[3][r] + g[r * 4 + 0] * dh[0] + g[r * 4 + 1] * dh[1] + g[r * 4 + 2] * dh[2];
    return quad_capsules_from(b, p, scale_, feet, yaw, out);
}

}  // namespace engine
